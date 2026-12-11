// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicSimulationSubsystem.h"

#include "Stats/Stats.h"

namespace
{
	uint64 IntegerSquareRoot(uint64 Value)
	{
		uint64 Result = 0;
		uint64 Bit = uint64(1) << 62;
		while (Bit > Value) Bit >>= 2;
		while (Bit != 0)
		{
			if (Value >= Result + Bit)
			{
				Value -= Result + Bit;
				Result = (Result >> 1) + Bit;
			}
			else
			{
				Result >>= 1;
			}
			Bit >>= 2;
		}
		return Result;
	}

	uint64 HashUInt32(uint64 Hash, uint32 Value)
	{
		for (int32 ByteIndex = 0; ByteIndex < 4; ++ByteIndex)
		{
			Hash ^= static_cast<uint8>((Value >> (ByteIndex * 8)) & 0xff);
			Hash *= 1099511628211ull;
		}
		return Hash;
	}

	uint64 HashInt32(uint64 Hash, int32 Value)
	{
		return HashUInt32(Hash, static_cast<uint32>(Value));
	}
}

void UMassDeterministicSimulationSubsystem::Tick(float DeltaTime)
{
	if (bWaitingForInitialSnapshot || bSimulationPaused)
	{
		return;
	}

	if (bUseAuthoritativeClock)
	{
		// Never let clients free-run. They only execute ticks acknowledged by the server.
		const UWorld* World = GetWorld();
		const bool bClientHasAllCommands =
			!World || World->GetNetMode() != NM_Client ||
			ReceivedCommandSequence >= RequiredCommandSequence;

		while (SimulationTick < AuthoritativeTick && bClientHasAllCommands)
		{
			SimulateOneTick();
		}
		return;
	}

	// A client must wait for the replicated server clock; it must never free-run
	// while waiting for the network anchor or its first replication update.
	if (const UWorld* World = GetWorld())
	{
		if (World->GetNetMode() == NM_Client)
		{
			return;
		}
	}

	// Standalone fallback: use a local fixed clock when no network anchor exists.
	if (DeltaTime <= 0.0f)
	{
		return;
	}

	AccumulatedTimeSeconds += static_cast<double>(DeltaTime);
	constexpr double FixedStepSeconds = static_cast<double>(FixedStepMilliseconds) / 1000.0;
	while (AccumulatedTimeSeconds >= FixedStepSeconds)
	{
		SimulateOneTick();
		AccumulatedTimeSeconds -= FixedStepSeconds;
	}
}

TStatId UMassDeterministicSimulationSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMassDeterministicSimulationSubsystem, STATGROUP_Tickables);
}

bool UMassDeterministicSimulationSubsystem::IsTickable() const
{
	const UWorld* World = GetWorld();
	return World && World->IsGameWorld();
}

uint32 UMassDeterministicSimulationSubsystem::AllocateNetworkID()
{
	if (NextNetworkID == 0 || NextNetworkID == MAX_uint32)
	{
		UE_LOG(LogTemp, Fatal, TEXT("MASS LOCKSTEP: NetworkID space exhausted"));
		return 0;
	}
	return NextNetworkID++;
}

bool UMassDeterministicSimulationSubsystem::RegisterEnemy(uint32 NetworkID, const FIntVector& InitialPositionMM, const FIntVector& TargetMM, int32 SpeedMMPerSecond)
{
	if (NetworkID == 0) return false;

	NextNetworkID = FMath::Max(NextNetworkID, NetworkID + 1);
	const int32 ExistingIndex = FindEnemyIndex(NetworkID);
	if (ExistingIndex != INDEX_NONE)
	{
		FMassDeterministicEnemyState& Existing = Enemies[ExistingIndex];
		Existing.PositionMM = InitialPositionMM;
		Existing.TargetMM = TargetMM;
		Existing.SpeedMMPerSecond = FMath::Max(0, SpeedMMPerSecond);
		return true;
	}

	FMassDeterministicEnemyState& NewEnemy = Enemies.AddDefaulted_GetRef();
	NewEnemy.NetworkID = NetworkID;
	NewEnemy.PositionMM = InitialPositionMM;
	NewEnemy.TargetMM = TargetMM;
	NewEnemy.SpeedMMPerSecond = FMath::Max(0, SpeedMMPerSecond);
	SortEnemies();
	return true;
}

void UMassDeterministicSimulationSubsystem::RegisterEnemies(
	const TArray<FMassDeterministicEnemyState>& NewEnemies)
{
	if (NewEnemies.IsEmpty())
	{
		return;
	}

	TArray<FMassDeterministicEnemyState> Additions;
	Additions.Reserve(NewEnemies.Num());
	TSet<uint32> AddedIDs;
	AddedIDs.Reserve(NewEnemies.Num());

	// Existing data remains sorted throughout this pass, so binary lookup is valid.
	for (const FMassDeterministicEnemyState& NewEnemy : NewEnemies)
	{
		if (NewEnemy.NetworkID == 0)
		{
			continue;
		}

		NextNetworkID = FMath::Max(NextNetworkID, NewEnemy.NetworkID + 1);
		const int32 ExistingIndex = FindEnemyIndex(NewEnemy.NetworkID);
		if (ExistingIndex != INDEX_NONE)
		{
			Enemies[ExistingIndex] = NewEnemy;
		}
		else if (!AddedIDs.Contains(NewEnemy.NetworkID))
		{
			AddedIDs.Add(NewEnemy.NetworkID);
			Additions.Add(NewEnemy);
		}
	}

	if (!Additions.IsEmpty())
	{
		Enemies.Append(Additions);
		SortEnemies();
	}
}

bool UMassDeterministicSimulationSubsystem::FindNetworkIDForSpawnKey(
	const FIntVector& SpawnPositionMM, const TSet<uint32>& ClaimedIDs,
	uint32& OutNetworkID) const
{
	for (const FMassDeterministicEnemyState& Enemy : Enemies)
	{
		if (!ClaimedIDs.Contains(Enemy.NetworkID) &&
			Enemy.SpawnPositionMM == SpawnPositionMM)
		{
			OutNetworkID = Enemy.NetworkID;
			return true;
		}
	}
	return false;
}

bool UMassDeterministicSimulationSubsystem::SetEnemyTarget(uint32 NetworkID, const FIntVector& NewTargetMM)
{
	const int32 Index = FindEnemyIndex(NetworkID);
	if (Index == INDEX_NONE) return false;
	Enemies[Index].TargetMM = NewTargetMM;
	return true;
}

bool UMassDeterministicSimulationSubsystem::UnregisterEnemy(uint32 NetworkID)
{
	const int32 Index = FindEnemyIndex(NetworkID);
	if (Index == INDEX_NONE) return false;
	Enemies.RemoveAt(Index, 1, EAllowShrinking::No);
	return true;
}

bool UMassDeterministicSimulationSubsystem::GetEnemyPosition(uint32 NetworkID, FIntVector& OutPositionMM) const
{
	const int32 Index = FindEnemyIndex(NetworkID);
	if (Index == INDEX_NONE) return false;
	OutPositionMM = Enemies[Index].PositionMM;
	return true;
}

void UMassDeterministicSimulationSubsystem::SimulateOneTick()
{
	if (bSimulationPaused || bWaitingForInitialSnapshot)
	{
		return;
	}

	const uint64 NextTick = SimulationTick + 1;
	for (int32 CommandIndex = 0; CommandIndex < PendingCommands.Num();)
	{
		const FMassDeterministicTargetCommand& Command = PendingCommands[CommandIndex];
		if (Command.ExecuteTick > static_cast<int64>(NextTick))
		{
			break;
		}

		const int32 EnemyIndex = FindEnemyIndex(Command.NetworkID);
		if (EnemyIndex != INDEX_NONE)
		{
			Enemies[EnemyIndex].TargetMM = Command.TargetMM;
		}
		PendingCommands.RemoveAt(CommandIndex, 1, EAllowShrinking::No);
	}

	for (FMassDeterministicEnemyState& Enemy : Enemies)
	{
		if (Enemy.SpeedMMPerSecond <= 0) continue;

		const int64 DeltaX = static_cast<int64>(Enemy.TargetMM.X) - Enemy.PositionMM.X;
		const int64 DeltaY = static_cast<int64>(Enemy.TargetMM.Y) - Enemy.PositionMM.Y;
		const int64 DeltaZ = static_cast<int64>(Enemy.TargetMM.Z) - Enemy.PositionMM.Z;
		const uint64 DistanceSquared =
			static_cast<uint64>(DeltaX * DeltaX) +
			static_cast<uint64>(DeltaY * DeltaY) +
			static_cast<uint64>(DeltaZ * DeltaZ);

		if (DistanceSquared == 0) continue;
		const uint64 Distance = IntegerSquareRoot(DistanceSquared);
		if (Distance == 0) continue;

		const int64 StepMM = Enemy.SpeedMMPerSecond / SimulationRate;
		if (StepMM <= 0) continue;
		if (Distance <= static_cast<uint64>(StepMM))
		{
			Enemy.PositionMM = Enemy.TargetMM;
			continue;
		}

		Enemy.PositionMM.X += static_cast<int32>((DeltaX * StepMM) / static_cast<int64>(Distance));
		Enemy.PositionMM.Y += static_cast<int32>((DeltaY * StepMM) / static_cast<int64>(Distance));
		Enemy.PositionMM.Z += static_cast<int32>((DeltaZ * StepMM) / static_cast<int64>(Distance));
	}
	++SimulationTick;
	RecordChecksumHistory();
}

void UMassDeterministicSimulationSubsystem::SetAuthoritativeTick(int64 NewAuthoritativeTick)
{
	bUseAuthoritativeClock = true;
	AuthoritativeTick = static_cast<uint64>(FMath::Max<int64>(0, NewAuthoritativeTick));
}

void UMassDeterministicSimulationSubsystem::SetCommandSequenceWatermark(
	uint32 ReceivedSequence, uint32 RequiredSequence)
{
	ReceivedCommandSequence = FMath::Max(ReceivedCommandSequence, ReceivedSequence);
	RequiredCommandSequence = FMath::Max(RequiredCommandSequence, RequiredSequence);
}

void UMassDeterministicSimulationSubsystem::EnqueueTargetCommand(
	const FMassDeterministicTargetCommand& Command)
{
	if (Command.NetworkID == 0 || Command.Sequence == 0 ||
		Command.ExecuteTick <= static_cast<int64>(SimulationTick))
	{
		return;
	}

	for (const FMassDeterministicTargetCommand& Existing : PendingCommands)
	{
		if (Existing.Sequence == Command.Sequence)
		{
			return;
		}
	}

	PendingCommands.Add(Command);
	PendingCommands.Sort([](const FMassDeterministicTargetCommand& A, const FMassDeterministicTargetCommand& B)
	{
		if (A.ExecuteTick != B.ExecuteTick)
		{
			return A.ExecuteTick < B.ExecuteTick;
		}
		return A.Sequence < B.Sequence;
	});
}

void UMassDeterministicSimulationSubsystem::WaitForInitialSnapshot()
{
	bWaitingForInitialSnapshot = true;
}

bool UMassDeterministicSimulationSubsystem::ApplyInitialSnapshot(
	const TArray<FMassDeterministicEnemyState>& Snapshot, uint64 SnapshotTick)
{
	TArray<FMassDeterministicEnemyState> ValidatedSnapshot;
	ValidatedSnapshot.Reserve(Snapshot.Num());

	for (const FMassDeterministicEnemyState& State : Snapshot)
	{
		if (State.NetworkID == 0)
		{
			return false;
		}
		ValidatedSnapshot.Add(State);
	}

	ValidatedSnapshot.Sort([](const FMassDeterministicEnemyState& A, const FMassDeterministicEnemyState& B)
	{
		return A.NetworkID < B.NetworkID;
	});

	for (int32 Index = 1; Index < ValidatedSnapshot.Num(); ++Index)
	{
		if (ValidatedSnapshot[Index - 1].NetworkID == ValidatedSnapshot[Index].NetworkID)
		{
			return false;
		}
	}

	Enemies = MoveTemp(ValidatedSnapshot);
	NextNetworkID = 1;
	for (const FMassDeterministicEnemyState& State : Enemies)
	{
		if (State.NetworkID >= NextNetworkID && State.NetworkID != MAX_uint32)
		{
			NextNetworkID = State.NetworkID + 1;
		}
	}
	PendingCommands.Reset();
	RecentChecksums.Reset();
	RecentChecksumTicks.Reset();
	SimulationTick = SnapshotTick;
	AuthoritativeTick = SnapshotTick;
	AccumulatedTimeSeconds = 0.0;
	bUseAuthoritativeClock = true;
	bWaitingForInitialSnapshot = false;
	RecordChecksumHistory();
	return true;
}

void UMassDeterministicSimulationSubsystem::CopyState(TArray<FMassDeterministicEnemyState>& OutSnapshot) const
{
	OutSnapshot = Enemies;
}

bool UMassDeterministicSimulationSubsystem::GetStateChecksumAtTick(
	uint64 Tick, uint64& OutChecksum) const
{
	if (const uint64* FoundChecksum = RecentChecksums.Find(Tick))
	{
		OutChecksum = *FoundChecksum;
		return true;
	}
	return false;
}

void UMassDeterministicSimulationSubsystem::RecordChecksumHistory()
{
	RecentChecksums.Add(SimulationTick, GetStateChecksum());
	RecentChecksumTicks.Add(SimulationTick);
	constexpr int32 MaxChecksumHistory = 64;
	while (RecentChecksumTicks.Num() > MaxChecksumHistory)
	{
		const uint64 OldestTick = RecentChecksumTicks[0];
		RecentChecksumTicks.RemoveAt(0, 1, EAllowShrinking::No);
		RecentChecksums.Remove(OldestTick);
	}
}

uint64 UMassDeterministicSimulationSubsystem::GetStateChecksum() const
{
	constexpr uint64 FNVOffsetBasis = 14695981039346656037ull;
	uint64 Hash = FNVOffsetBasis;
	Hash = HashUInt32(Hash, static_cast<uint32>(SimulationTick & 0xffffffffull));
	Hash = HashUInt32(Hash, static_cast<uint32>(SimulationTick >> 32));
	Hash = HashUInt32(Hash, static_cast<uint32>(Enemies.Num()));

	for (const FMassDeterministicEnemyState& Enemy : Enemies)
	{
		Hash = HashUInt32(Hash, Enemy.NetworkID);
		Hash = HashInt32(Hash, Enemy.PositionMM.X);
		Hash = HashInt32(Hash, Enemy.PositionMM.Y);
		Hash = HashInt32(Hash, Enemy.PositionMM.Z);
		Hash = HashInt32(Hash, Enemy.TargetMM.X);
		Hash = HashInt32(Hash, Enemy.TargetMM.Y);
		Hash = HashInt32(Hash, Enemy.TargetMM.Z);
		Hash = HashInt32(Hash, Enemy.SpawnPositionMM.X);
		Hash = HashInt32(Hash, Enemy.SpawnPositionMM.Y);
		Hash = HashInt32(Hash, Enemy.SpawnPositionMM.Z);
		Hash = HashInt32(Hash, Enemy.SpeedMMPerSecond);
	}
	return Hash;
}

int32 UMassDeterministicSimulationSubsystem::FindEnemyIndex(uint32 NetworkID) const
{
	int32 First = 0;
	int32 Last = Enemies.Num() - 1;

	while (First <= Last)
	{
		const int32 Middle = First + ((Last - First) / 2);
		const uint32 MiddleID = Enemies[Middle].NetworkID;

		if (MiddleID == NetworkID)
		{
			return Middle;
		}
		if (MiddleID < NetworkID)
		{
			First = Middle + 1;
		}
		else
		{
			Last = Middle - 1;
		}
	}

	return INDEX_NONE;
}

void UMassDeterministicSimulationSubsystem::SortEnemies()
{
	Enemies.Sort([](const FMassDeterministicEnemyState& A, const FMassDeterministicEnemyState& B)
	{
		return A.NetworkID < B.NetworkID;
	});
}
