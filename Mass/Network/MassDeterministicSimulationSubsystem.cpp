// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicSimulationSubsystem.h"

#include "Stats/Stats.h"

namespace
{
	constexpr int32 HordeSeparationRadiusMM = 1000;
	constexpr int32 HordeSpatialCellSizeMM = 1000;
	constexpr int32 HordePlayerStopRadiusMM = 1500;

	using FHordeSpatialGrid = TMap<FIntPoint, TArray<int32>>;

	FIntPoint GetHordeSpatialCell(const FIntVector& Position)
	{
		return FIntPoint(
			FMath::FloorToInt(static_cast<double>(Position.X) / HordeSpatialCellSizeMM),
			FMath::FloorToInt(static_cast<double>(Position.Y) / HordeSpatialCellSizeMM));
	}

	void BuildHordeSpatialGrid(
		const TArray<FIntVector>& Positions,
		FHordeSpatialGrid& OutGrid)
	{
		OutGrid.Reset();
		for (int32 Index = 0; Index < Positions.Num(); ++Index)
		{
			OutGrid.FindOrAdd(GetHordeSpatialCell(Positions[Index])).Add(Index);
		}
	}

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
		if (Command.NetworkID == 0)
		{
			// Each enemy deterministically chooses the nearer replicated player target.
			for (FMassDeterministicEnemyState& Enemy : Enemies)
			{
				if (Command.bUseSecondaryTarget)
				{
					const int64 PrimaryX = static_cast<int64>(Command.TargetMM.X) - Enemy.PositionMM.X;
					const int64 PrimaryY = static_cast<int64>(Command.TargetMM.Y) - Enemy.PositionMM.Y;
					const int64 SecondaryX = static_cast<int64>(Command.SecondaryTargetMM.X) - Enemy.PositionMM.X;
					const int64 SecondaryY = static_cast<int64>(Command.SecondaryTargetMM.Y) - Enemy.PositionMM.Y;
					const int64 PrimaryDistance = PrimaryX * PrimaryX + PrimaryY * PrimaryY;
					const int64 SecondaryDistance = SecondaryX * SecondaryX + SecondaryY * SecondaryY;
					Enemy.TargetMM = SecondaryDistance < PrimaryDistance
						? Command.SecondaryTargetMM : Command.TargetMM;
				}
				else
				{
					Enemy.TargetMM = Command.TargetMM;
				}
			}
		}
		else if (EnemyIndex != INDEX_NONE)
		{
			Enemies[EnemyIndex].TargetMM = Command.TargetMM;
		}
		PendingCommands.RemoveAt(CommandIndex, 1, EAllowShrinking::No);
	}

	// Build a deterministic 2D spatial hash. Each agent only inspects its
	// neighboring cells instead of comparing against all 9,950 other agents.
	TArray<FIntVector> CurrentPositions;
	TArray<FIntVector> NextPositions;
	CurrentPositions.Reserve(Enemies.Num());
	NextPositions.Reserve(Enemies.Num());
	for (const FMassDeterministicEnemyState& Enemy : Enemies)
	{
		CurrentPositions.Add(Enemy.PositionMM);
		NextPositions.Add(Enemy.PositionMM);
	}

	FHordeSpatialGrid SpatialGrid;
	BuildHordeSpatialGrid(CurrentPositions, SpatialGrid);

	const int64 SeparationRadiusSquared =
		static_cast<int64>(HordeSeparationRadiusMM) * HordeSeparationRadiusMM;
	const int64 PlayerStopRadiusSquared =
		static_cast<int64>(HordePlayerStopRadiusMM) * HordePlayerStopRadiusMM;

	for (int32 Index = 0; Index < Enemies.Num(); ++Index)
	{
		const FMassDeterministicEnemyState& Enemy = Enemies[Index];
		if (Enemy.SpeedMMPerSecond <= 0)
		{
			continue;
		}

		const FIntVector& Position = CurrentPositions[Index];
		const int64 TargetDeltaX = static_cast<int64>(Enemy.TargetMM.X) - Position.X;
		const int64 TargetDeltaY = static_cast<int64>(Enemy.TargetMM.Y) - Position.Y;
		const uint64 TargetDistanceSquared =
			static_cast<uint64>(TargetDeltaX * TargetDeltaX) +
			static_cast<uint64>(TargetDeltaY * TargetDeltaY);
		const uint64 TargetDistance = IntegerSquareRoot(TargetDistanceSquared);

		int64 DesiredX = 0;
		int64 DesiredY = 0;
		if (TargetDistanceSquared > static_cast<uint64>(PlayerStopRadiusSquared) &&
			TargetDistance > 0)
		{
			DesiredX = (TargetDeltaX * 1000) / static_cast<int64>(TargetDistance);
			DesiredY = (TargetDeltaY * 1000) / static_cast<int64>(TargetDistance);
		}

		// Separation steers away from nearby agents. A stronger weight makes
		// avoiding a close neighbor more important than moving directly forward.
		int64 SeparationX = 0;
		int64 SeparationY = 0;
		const FIntPoint Cell = GetHordeSpatialCell(Position);
		for (int32 CellY = -1; CellY <= 1; ++CellY)
		{
			for (int32 CellX = -1; CellX <= 1; ++CellX)
			{
				const TArray<int32>* Neighbors =
					SpatialGrid.Find(FIntPoint(Cell.X + CellX, Cell.Y + CellY));
				if (!Neighbors)
				{
					continue;
				}

				for (const int32 OtherIndex : *Neighbors)
				{
					if (OtherIndex == Index)
					{
						continue;
					}

					const FIntVector& OtherPosition = CurrentPositions[OtherIndex];
					const int64 AwayX = static_cast<int64>(Position.X) - OtherPosition.X;
					const int64 AwayY = static_cast<int64>(Position.Y) - OtherPosition.Y;
					const int64 DistanceSquared = AwayX * AwayX + AwayY * AwayY;
					if (DistanceSquared >= SeparationRadiusSquared)
					{
						continue;
					}

					if (DistanceSquared == 0)
					{
						// Stable opposite directions for entities at exactly the same point.
						const uint32 PairHash = Enemy.NetworkID ^
							(Enemies[OtherIndex].NetworkID * 2654435761u);
						const int32 Sign = Enemy.NetworkID < Enemies[OtherIndex].NetworkID ? 1 : -1;
						if ((PairHash & 1u) == 0)
						{
							SeparationX += Sign * 1000;
						}
						else
						{
							SeparationY += Sign * 1000;
						}
						continue;
					}

					const uint64 Distance = IntegerSquareRoot(
						static_cast<uint64>(DistanceSquared));
					if (Distance == 0)
					{
						continue;
					}

					const int64 Overlap = HordeSeparationRadiusMM -
						static_cast<int64>(Distance);
					SeparationX += (AwayX * Overlap) / static_cast<int64>(Distance);
					SeparationY += (AwayY * Overlap) / static_cast<int64>(Distance);
				}
			}
		}

		DesiredX += SeparationX * 3;
		DesiredY += SeparationY * 3;
		const uint64 DesiredLengthSquared =
			static_cast<uint64>(DesiredX * DesiredX) +
			static_cast<uint64>(DesiredY * DesiredY);
		if (DesiredLengthSquared == 0)
		{
			continue;
		}

		const uint64 DesiredLength = IntegerSquareRoot(DesiredLengthSquared);
		if (DesiredLength == 0)
		{
			continue;
		}

		const int64 StepMM = FMath::Max(1, Enemy.SpeedMMPerSecond / SimulationRate);
		NextPositions[Index].X += static_cast<int32>(
			(DesiredX * StepMM) / static_cast<int64>(DesiredLength));
		NextPositions[Index].Y += static_cast<int32>(
			(DesiredY * StepMM) / static_cast<int64>(DesiredLength));
	}

	// Resolve any remaining overlaps after steering. Two stable passes are
	// inexpensive with the spatial hash and prevent agents crossing through one another.
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		BuildHordeSpatialGrid(NextPositions, SpatialGrid);
		for (int32 Index = 0; Index < NextPositions.Num(); ++Index)
		{
			const FIntPoint Cell = GetHordeSpatialCell(NextPositions[Index]);
			for (int32 CellY = -1; CellY <= 1; ++CellY)
			{
				for (int32 CellX = -1; CellX <= 1; ++CellX)
				{
					const TArray<int32>* Neighbors =
						SpatialGrid.Find(FIntPoint(Cell.X + CellX, Cell.Y + CellY));
					if (!Neighbors)
					{
						continue;
					}

					for (const int32 OtherIndex : *Neighbors)
					{
						if (OtherIndex <= Index)
						{
							continue;
						}

						const int64 DeltaX = static_cast<int64>(NextPositions[Index].X) -
							NextPositions[OtherIndex].X;
						const int64 DeltaY = static_cast<int64>(NextPositions[Index].Y) -
							NextPositions[OtherIndex].Y;
						const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
						if (DistanceSquared >= SeparationRadiusSquared)
						{
							continue;
						}

						if (DistanceSquared == 0)
						{
							const uint32 PairHash = Enemies[Index].NetworkID ^
								(Enemies[OtherIndex].NetworkID * 2654435761u);
							const int32 Sign = (PairHash & 1u) == 0 ? 1 : -1;
							NextPositions[Index].X += Sign * 500;
							NextPositions[OtherIndex].X -= Sign * 500;
							continue;
						}

						const uint64 Distance = IntegerSquareRoot(
							static_cast<uint64>(DistanceSquared));
						if (Distance == 0)
						{
							continue;
						}

						const int64 Overlap = HordeSeparationRadiusMM -
							static_cast<int64>(Distance);
						const int64 FirstCorrection = (Overlap + 1) / 2;
						const int64 SecondCorrection = Overlap / 2;
						NextPositions[Index].X += static_cast<int32>(
							(DeltaX * FirstCorrection) / static_cast<int64>(Distance));
						NextPositions[Index].Y += static_cast<int32>(
							(DeltaY * FirstCorrection) / static_cast<int64>(Distance));
						NextPositions[OtherIndex].X -= static_cast<int32>(
							(DeltaX * SecondCorrection) / static_cast<int64>(Distance));
						NextPositions[OtherIndex].Y -= static_cast<int32>(
							(DeltaY * SecondCorrection) / static_cast<int64>(Distance));
					}
				}
			}
		}
	}

	for (int32 Index = 0; Index < Enemies.Num(); ++Index)
	{
		Enemies[Index].PositionMM = NextPositions[Index];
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
	if (Command.Sequence == 0 ||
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
