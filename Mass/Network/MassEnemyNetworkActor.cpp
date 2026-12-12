// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassEnemyNetworkActor.h"

#include "MassDeterministicSimulationSubsystem.h"
#include "MassRuntimeNavigationSubsystem.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Net/UnrealNetwork.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"

namespace
{
	void HandleMassLockstepPauseCommand(const TArray<FString>& Args, UWorld* World)
	{
		if (!World || Args.Num() != 1)
		{
			UE_LOG(LogTemp, Display,
				TEXT("Usage: Mass.Lockstep.Pause 1 (pause) or Mass.Lockstep.Pause 0 (resume)"));
			return;
		}

		const FString Value = Args[0];
		const bool bPauseValue = Value.Equals(TEXT("1")) ||
			Value.Equals(TEXT("true"), ESearchCase::IgnoreCase) ||
			Value.Equals(TEXT("pause"), ESearchCase::IgnoreCase);
		const bool bResumeValue = Value.Equals(TEXT("0")) ||
			Value.Equals(TEXT("false"), ESearchCase::IgnoreCase) ||
			Value.Equals(TEXT("resume"), ESearchCase::IgnoreCase);
		if (!bPauseValue && !bResumeValue)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("MASS LOCKSTEP: Use Mass.Lockstep.Pause 1 or Mass.Lockstep.Pause 0"));
			return;
		}

		for (TActorIterator<AMassEnemyNetworkActor> It(World); It; ++It)
		{
			if (It->HasAuthority())
			{
				It->SetLockstepPaused(bPauseValue);
				return;
			}
		}

		UE_LOG(LogTemp, Warning,
			TEXT("MASS LOCKSTEP: No authoritative MassEnemyNetworkActor found in this world."));
	}

	void HandleMassLockstepMoveTestCommand(const TArray<FString>& Args, UWorld* World)
	{
		if (!World || !Args.IsEmpty())
		{
			UE_LOG(LogTemp, Display, TEXT("Usage: Mass.Lockstep.MoveTest"));
			return;
		}

		for (TActorIterator<AMassEnemyNetworkActor> It(World); It; ++It)
		{
			if (It->HasAuthority())
			{
				It->StartMovementTest();
				return;
			}
		}

		UE_LOG(LogTemp, Warning,
			TEXT("MASS LOCKSTEP MOVE TEST: No authoritative MassEnemyNetworkActor found."));
	}

	FAutoConsoleCommandWithWorldAndArgs MassLockstepMoveTestCommand(
		TEXT("Mass.Lockstep.MoveTest"),
		TEXT("Starts the deterministic ten-enemy movement test after initial synchronization."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleMassLockstepMoveTestCommand));

	FAutoConsoleCommandWithWorldAndArgs MassLockstepPauseCommand(
		TEXT("Mass.Lockstep.Pause"),
		TEXT("Pause/resume the server-authoritative deterministic Mass simulation. Usage: Mass.Lockstep.Pause 1|0"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleMassLockstepPauseCommand));
}

AMassEnemyNetworkActor::AMassEnemyNetworkActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	bReplicates = true;
	bAlwaysRelevant = true;
	bNetLoadOnClient = false;
	SetReplicateMovement(false);

	SetNetUpdateFrequency(20.0f);
	SetMinNetUpdateFrequency(10.0f);
}

void AMassEnemyNetworkActor::BeginPlay()
{
	Super::BeginPlay();

	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP NETWORK ACTOR BEGIN PLAY: Authority=%d NetMode=%d Role=%d RemoteRole=%d"),
		HasAuthority() ? 1 : 0,
		GetWorld() ? static_cast<int32>(GetWorld()->GetNetMode()) : -1,
		static_cast<int32>(GetLocalRole()),
		static_cast<int32>(GetRemoteRole()));

	if (HasAuthority())
	{
		ServerSessionId = static_cast<int32>(FGuid::NewGuid().A & 0x7fffffff);
		if (ServerSessionId == 0)
		{
			ServerSessionId = 1;
		}
		if (UWorld* World = GetWorld())
		{
			if (UMassDeterministicSimulationSubsystem* Simulation =
				World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
			{
				Simulation->SetSimulationPaused(true);
			}
		}
	}
	else if (UWorld* World = GetWorld())
	{
		if (UMassDeterministicSimulationSubsystem* Simulation =
			World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
		{
			Simulation->WaitForInitialSnapshot();
		}
	}

	ApplyAuthoritativeTick();
}

void AMassEnemyNetworkActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!HasAuthority())
	{
		SnapshotDiagnosticAccumulatorSeconds += static_cast<double>(DeltaSeconds);
		if (SnapshotDiagnosticAccumulatorSeconds >= 2.0)
		{
			SnapshotDiagnosticAccumulatorSeconds -= 2.0;
			UE_LOG(LogTemp, Display,
				TEXT("MASS LOCKSTEP CLIENT SNAPSHOT STATUS: Generation=%d AppliedGeneration=%d ItemsReceived=%d Expected=%d NextChunk=%d/%d SnapshotTick=%lld ServerTick=%lld"),
				ServerSnapshotGeneration,
				LastAppliedSnapshotGeneration,
				ClientSnapshotAssembly.Num(),
				PendingSnapshotEnemyCount,
				ExpectedClientChunkIndex,
				PendingSnapshotChunkCount,
				PendingSnapshotTick,
				ServerSimulationTick);

			if (LastAppliedSnapshotGeneration > 0)
			{
				if (UWorld* World = GetWorld())
				{
					if (UMassDeterministicSimulationSubsystem* Simulation =
						World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
					{
						uint64 ChecksumAtServerTick = 0;
						const bool bHasHistoricalChecksum = ServerChecksumTick >= 0 &&
							Simulation->GetStateChecksumAtTick(
								static_cast<uint64>(ServerChecksumTick), ChecksumAtServerTick);
						UE_LOG(LogTemp, Display,
							TEXT("MASS LOCKSTEP CLIENT SYNC: LocalTick=%llu ServerTick=%lld ChecksumTick=%lld HistoricalChecksumAvailable=%d LocalChecksumAtServerTick=%llu ServerChecksum=%lld ReceivedCommands=%u RequiredCommands=%u"),
							static_cast<unsigned long long>(Simulation->GetSimulationTick()),
							ServerSimulationTick,
							ServerChecksumTick,
							bHasHistoricalChecksum ? 1 : 0,
							static_cast<unsigned long long>(ChecksumAtServerTick),
							ServerStateChecksum,
							LastReceivedCommandSequence,
							ServerCommandSequence);
					}
				}
			}
		}

		ProcessReplicatedCommands();
		ApplyAuthoritativeTick();
		CheckLocalStateAgainstServer();
		return;
	}

	if (DeltaSeconds <= 0.0f)
	{
		return;
	}

	// Deliver the exact server-generated grid before sending the enemy snapshot.
	if (!bNavigationTransferCompleted)
	{
		UWorld* World = GetWorld();
		UMassRuntimeNavigationSubsystem* Navigation = World
			? World->GetSubsystem<UMassRuntimeNavigationSubsystem>()
			: nullptr;
		UMassDeterministicSimulationSubsystem* Simulation = World
			? World->GetSubsystem<UMassDeterministicSimulationSubsystem>()
			: nullptr;

		if (!Navigation || !Navigation->IsReady() || !Simulation)
		{
			return;
		}

		if (!bNavigationTransferStarted)
		{
			const TArray<FMassRuntimeNavigationCell>& Cells = Navigation->GetCells();
			if (Cells.IsEmpty())
			{
				UE_LOG(LogTemp, Error, TEXT("MASS NAVIGATION: Authority generated an empty grid; lockstep remains paused."));
				return;
			}

			bNavigationTransferStarted = true;
			bNavigationTransferActive = true;
			++NavigationGeneration;
			NextNavigationChunkIndex = 0;
			PendingNavigationChunkCount = (Cells.Num() + NavigationChunkSize - 1) / NavigationChunkSize;
			NavigationSendAccumulatorSeconds = NavigationChunkIntervalSeconds;
			NavigationPostSendDelaySeconds = 2.0;
			Simulation->SetSimulationPaused(true);

			UE_LOG(LogTemp, Display,
				TEXT("MASS NAVIGATION NETWORK: Transfer queued. Generation=%d Cells=%d Chunks=%d ChunkSize=%d"),
				NavigationGeneration, Cells.Num(), PendingNavigationChunkCount, NavigationChunkSize);
		}

		if (bNavigationTransferActive)
		{
			NavigationSendAccumulatorSeconds += static_cast<double>(DeltaSeconds);
			if (NavigationSendAccumulatorSeconds >= NavigationChunkIntervalSeconds &&
				NextNavigationChunkIndex < PendingNavigationChunkCount)
			{
				NavigationSendAccumulatorSeconds -= NavigationChunkIntervalSeconds;
				SendNextNavigationChunk();
			}

			if (NextNavigationChunkIndex >= PendingNavigationChunkCount)
			{
				NavigationPostSendDelaySeconds -= static_cast<double>(DeltaSeconds);
				if (NavigationPostSendDelaySeconds <= 0.0)
				{
					bNavigationTransferActive = false;
					bNavigationTransferCompleted = true;
					UE_LOG(LogTemp, Display,
						TEXT("MASS NAVIGATION NETWORK: All grid chunks sent. Starting initial enemy snapshot."));
					RefreshInitialSnapshot();
				}
			}
		}
		return;
	}

	if (!bInitialSnapshotTransferActive)
	{
		UpdateHordeTarget(DeltaSeconds);
	}
	ChecksumAccumulatorSeconds += static_cast<double>(DeltaSeconds);

	// The simulation subsystem owns the server clock. Publishing an independent
	// actor clock can get ahead of the actual simulation under load and makes
	// server/client checksum comparisons use different ticks.
	if (UWorld* World = GetWorld())
	{
		if (UMassDeterministicSimulationSubsystem* Simulation =
			World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
		{
			ServerSimulationTick = static_cast<int64>(Simulation->GetSimulationTick());
		}
	}

	if (ChecksumAccumulatorSeconds >= 1.0)
	{
		ChecksumAccumulatorSeconds -= 1.0;

		if (UWorld* World = GetWorld())
		{
			if (UMassDeterministicSimulationSubsystem* Simulation =
				World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
			{
				ServerStateChecksum = static_cast<int64>(Simulation->GetStateChecksum());
				ServerChecksumTick = static_cast<int64>(Simulation->GetSimulationTick());

				UE_LOG(LogTemp, Display,
					TEXT("MASS LOCKSTEP SERVER SYNC: ClockTick=%lld SimulationTick=%lld Enemies=%d Checksum=%lld Commands=%u"),
					ServerSimulationTick,
					ServerChecksumTick,
					Simulation->GetEnemyCount(),
					ServerStateChecksum,
					ServerCommandSequence);
			}
		}

		ForceNetUpdate();
	}

	if (!ServerSnapshotStates.IsEmpty() &&
		NextServerChunkIndex < (ServerSnapshotStates.Num() + SnapshotChunkSize - 1) / SnapshotChunkSize)
	{
		if (SnapshotStartDelaySeconds > 0.0)
		{
			SnapshotStartDelaySeconds -= static_cast<double>(DeltaSeconds);
			if (SnapshotStartDelaySeconds <= 0.0)
			{
				SnapshotSendAccumulatorSeconds = SnapshotChunkIntervalSeconds;
			}
		}
		else
		{
			SnapshotSendAccumulatorSeconds += static_cast<double>(DeltaSeconds);
		}

		if (SnapshotSendAccumulatorSeconds >= SnapshotChunkIntervalSeconds)
		{
			SnapshotSendAccumulatorSeconds -= SnapshotChunkIntervalSeconds;
			SendNextSnapshotChunk();
		}
	}

	// Keep the authoritative simulation at the snapshot tick until every chunk
	// has been sent, then allow clients time to assemble and apply the snapshot.
	if (bInitialSnapshotTransferActive &&
		NextServerChunkIndex >= (ServerSnapshotStates.Num() + SnapshotChunkSize - 1) / SnapshotChunkSize)
	{
		SnapshotPostSendDelaySeconds -= static_cast<double>(DeltaSeconds);
		if (SnapshotPostSendDelaySeconds <= 0.0)
		{
			if (UWorld* World = GetWorld())
			{
				if (UMassDeterministicSimulationSubsystem* Simulation =
					World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
				{
					Simulation->SetSimulationPaused(false);
				}
			}

			bInitialSnapshotTransferActive = false;
			ForceNetUpdate();
			UE_LOG(LogTemp, Display,
				TEXT("MASS LOCKSTEP INITIAL SNAPSHOT TRANSFER COMPLETE: Simulation resumed at Tick=%lld"),
				ServerSimulationTick);
		}
	}
}

void AMassEnemyNetworkActor::QueueTargetChange(int32 NetworkID, const FIntVector& NewTargetMM,
	const FIntVector& SecondaryTargetMM, bool bUseSecondaryTarget)
{
	// NetworkID zero is reserved for a broadcast target update to the entire horde.
	if (!HasAuthority() || NetworkID < 0)
	{
		return;
	}

	UMassDeterministicSimulationSubsystem* Simulation = nullptr;
	if (UWorld* World = GetWorld())
	{
		Simulation = World->GetSubsystem<UMassDeterministicSimulationSubsystem>();
	}

	const uint64 CurrentSimulationTick = Simulation
		? Simulation->GetSimulationTick()
		: static_cast<uint64>(FMath::Max<int64>(0, ServerSimulationTick));

	++NextCommandSequence;
	if (NextCommandSequence == 0)
	{
		++NextCommandSequence;
	}

	FMassDeterministicTargetCommand Command;
	// Keep a short four-tick lead. Clients already wait for the command sequence,
	// so a one-second delay only makes player tracking visibly lag behind.
	Command.ExecuteTick = static_cast<int64>(CurrentSimulationTick + 4);
	Command.Sequence = NextCommandSequence;
	ServerCommandSequence = NextCommandSequence;
	Command.NetworkID = static_cast<uint32>(NetworkID);
	Command.TargetMM = NewTargetMM;
	Command.SecondaryTargetMM = SecondaryTargetMM;
	Command.bUseSecondaryTarget = bUseSecondaryTarget;

	FMassDeterministicTargetCommandItem& Item = TargetCommands.Items.AddDefaulted_GetRef();
	Item.Command = Command;
	TargetCommands.MarkItemDirty(Item);

	if (Simulation)
	{
		Simulation->EnqueueTargetCommand(Command);
	}

	ForceNetUpdate();
}

void AMassEnemyNetworkActor::UpdateHordeTarget(float DeltaSeconds)
{
	if (!HasAuthority() || DeltaSeconds <= 0.0f)
	{
		return;
	}

	HordeTargetAccumulatorSeconds += static_cast<double>(DeltaSeconds);
	if (HordeTargetAccumulatorSeconds < 0.10)
	{
		return;
	}
	HordeTargetAccumulatorSeconds -= 0.10;

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	UMassDeterministicSimulationSubsystem* Simulation =
		World->GetSubsystem<UMassDeterministicSimulationSubsystem>();
	if (!Simulation || !bNavigationTransferCompleted || Simulation->GetEnemyCount() == 0 || ServerSnapshotGeneration <= 0)
	{
		// Do not queue target commands before the first snapshot has captured
		// the registered entities and their initial state.
		return;
	}

	TArray<FVector> PlayerLocations;
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* PlayerController = It->Get();
		APawn* PlayerPawn = PlayerController ? PlayerController->GetPawn() : nullptr;
		if (PlayerPawn)
		{
			PlayerLocations.Add(PlayerPawn->GetActorLocation());
		}
	}
	if (PlayerLocations.IsEmpty())
	{
		return;
	}

	// Stable controller iteration order; each enemy chooses the nearer of the two players.
	const FVector& PrimaryLocation = PlayerLocations[0];
	const FIntVector NewTargetMM(
		FMath::RoundToInt(PrimaryLocation.X * 10.0),
		FMath::RoundToInt(PrimaryLocation.Y * 10.0),
		0);
	const bool bUseSecondaryTarget = PlayerLocations.Num() > 1;
	const FVector& SecondaryLocation = bUseSecondaryTarget ? PlayerLocations[1] : PrimaryLocation;
	const FIntVector SecondaryTargetMM(
		FMath::RoundToInt(SecondaryLocation.X * 10.0),
		FMath::RoundToInt(SecondaryLocation.Y * 10.0),
		0);

	if (LastQueuedHordeTargetMM.X != MAX_int32)
	{
		const int64 PrimaryDeltaX = static_cast<int64>(NewTargetMM.X) - LastQueuedHordeTargetMM.X;
		const int64 PrimaryDeltaY = static_cast<int64>(NewTargetMM.Y) - LastQueuedHordeTargetMM.Y;
		const int64 SecondaryDeltaX =
			static_cast<int64>(SecondaryTargetMM.X) - LastQueuedSecondaryHordeTargetMM.X;
		const int64 SecondaryDeltaY =
			static_cast<int64>(SecondaryTargetMM.Y) - LastQueuedSecondaryHordeTargetMM.Y;
		const bool bPrimaryMoved =
			PrimaryDeltaX * PrimaryDeltaX + PrimaryDeltaY * PrimaryDeltaY >= 100 * 100;
		const bool bSecondaryMoved =
			SecondaryDeltaX * SecondaryDeltaX + SecondaryDeltaY * SecondaryDeltaY >= 100 * 100;
		if (!bPrimaryMoved && !bSecondaryMoved &&
			bUseSecondaryTarget == bLastQueuedHordeTargetUsedSecondary)
		{
			return;
		}
	}

	QueueTargetChange(0, NewTargetMM, SecondaryTargetMM, bUseSecondaryTarget);
	LastQueuedHordeTargetMM = NewTargetMM;
	LastQueuedSecondaryHordeTargetMM = SecondaryTargetMM;
	bLastQueuedHordeTargetUsedSecondary = bUseSecondaryTarget;
}

void AMassEnemyNetworkActor::StartMovementTest()
{
	if (!HasAuthority() || bMovementTestStarted)
	{
		return;
	}

	UWorld* World = GetWorld();
	UMassDeterministicSimulationSubsystem* Simulation = World
		? World->GetSubsystem<UMassDeterministicSimulationSubsystem>()
		: nullptr;
	if (!Simulation || Simulation->GetEnemyCount() < 10)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("MASS LOCKSTEP MOVE TEST: Simulation is not ready or has fewer than 10 enemies."));
		return;
	}

	TSet<uint32> ClaimedIDs;
	int32 QueuedCommands = 0;
	for (int32 Index = 0; Index < 10; ++Index)
	{
		const FIntVector SpawnPositionMM(Index * 2500, 0, 0);
		uint32 NetworkID = 0;
		if (!Simulation->FindNetworkIDForSpawnKey(SpawnPositionMM, ClaimedIDs, NetworkID))
		{
			UE_LOG(LogTemp, Error,
				TEXT("MASS LOCKSTEP MOVE TEST: Could not find enemy spawn key %s."),
				*SpawnPositionMM.ToString());
			continue;
		}

		ClaimedIDs.Add(NetworkID);
		FIntVector TargetMM = SpawnPositionMM;
		TargetMM.X += 5000;
		QueueTargetChange(static_cast<int32>(NetworkID), TargetMM, FIntVector::ZeroValue, false);
		++QueuedCommands;
	}

	if (QueuedCommands == 10)
	{
		bMovementTestStarted = true;
	}

	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP MOVE TEST STARTED: Queued=%d/10 StartTick=%lld"),
		QueuedCommands,
		static_cast<int64>(Simulation->GetSimulationTick()));
}

void AMassEnemyNetworkActor::ProcessReplicatedCommands()
{
	if (HasAuthority())
	{
		return;
	}

	if (UWorld* World = GetWorld())
	{
		if (UMassDeterministicSimulationSubsystem* Simulation =
			World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
		{
			TArray<const FMassDeterministicTargetCommand*> SortedCommands;
			SortedCommands.Reserve(TargetCommands.Items.Num());
			for (const FMassDeterministicTargetCommandItem& Item : TargetCommands.Items)
			{
				SortedCommands.Add(&Item.Command);
			}
			SortedCommands.Sort([](const FMassDeterministicTargetCommand& A,
				const FMassDeterministicTargetCommand& B)
			{
				return A.Sequence < B.Sequence;
			});

			for (const FMassDeterministicTargetCommand* Command : SortedCommands)
			{
				if (!Command || Command->Sequence <= LastReceivedCommandSequence)
				{
					continue;
				}
				if (Command->Sequence != LastReceivedCommandSequence + 1)
				{
					break;
				}

				Simulation->EnqueueTargetCommand(*Command);
				LastReceivedCommandSequence = Command->Sequence;
			}
		}
	}
}

void AMassEnemyNetworkActor::RefreshInitialSnapshot()
{
	if (!HasAuthority() || !bNavigationTransferCompleted)
	{
		return;
	}

	UWorld* World = GetWorld();
	UMassDeterministicSimulationSubsystem* Simulation = World
		? World->GetSubsystem<UMassDeterministicSimulationSubsystem>()
		: nullptr;
	if (!Simulation)
	{
		return;
	}

	TArray<FMassDeterministicEnemyState> States;
	Simulation->CopyState(States);
	if (States.IsEmpty())
	{
		UE_LOG(LogTemp, Display,
			TEXT("MASS LOCKSTEP SERVER SNAPSHOT DEFERRED: simulation has no registered enemies yet."));
		return;
	}

	ServerSnapshotStates = MoveTemp(States);
	++ServerSnapshotGeneration;

	// Do not let the server advance beyond the snapshot while reliable chunks
	// are in flight. Otherwise clients can receive an old tick-zero snapshot
	// after the server has already executed movement commands.
	bInitialSnapshotTransferActive = true;
	SnapshotPostSendDelaySeconds = 5.0;
	Simulation->SetSimulationPaused(true);
	if (ServerSnapshotGeneration <= 0)
	{
		ServerSnapshotGeneration = 1;
	}

	PendingSnapshotTick = static_cast<int64>(Simulation->GetSimulationTick());
	PendingSnapshotCommandSequence = ServerCommandSequence;
	PendingSnapshotChecksum = static_cast<int64>(Simulation->GetStateChecksum());
	PendingSnapshotEnemyCount = ServerSnapshotStates.Num();
	PendingSnapshotChunkCount =
		(PendingSnapshotEnemyCount + SnapshotChunkSize - 1) / SnapshotChunkSize;

	NextServerChunkIndex = 0;
	SnapshotStartDelaySeconds = 1.5;
	SnapshotSendAccumulatorSeconds = 0.0;

	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP SERVER SNAPSHOT QUEUED: Generation=%d Enemies=%d Chunks=%d ChunkSize=%d Tick=%lld Checksum=%lld"),
		ServerSnapshotGeneration,
		PendingSnapshotEnemyCount,
		PendingSnapshotChunkCount,
		SnapshotChunkSize,
		PendingSnapshotTick,
		PendingSnapshotChecksum);

	ForceNetUpdate();
}


void AMassEnemyNetworkActor::SendNextNavigationChunk()
{
	if (!HasAuthority() || !bNavigationTransferActive)
	{
		return;
	}

	UWorld* World = GetWorld();
	UMassRuntimeNavigationSubsystem* Navigation = World
		? World->GetSubsystem<UMassRuntimeNavigationSubsystem>()
		: nullptr;
	if (!Navigation || !Navigation->IsReady())
	{
		return;
	}

	const TArray<FMassRuntimeNavigationCell>& Cells = Navigation->GetCells();
	const int32 StartIndex = NextNavigationChunkIndex * NavigationChunkSize;
	const int32 EndIndex = FMath::Min(StartIndex + NavigationChunkSize, Cells.Num());
	if (StartIndex < 0 || StartIndex >= EndIndex)
	{
		return;
	}

	FMassRuntimeNavigationChunk Chunk;
	Chunk.Generation = NavigationGeneration;
	Chunk.ChunkIndex = NextNavigationChunkIndex;
	Chunk.ChunkCount = PendingNavigationChunkCount;
	Chunk.GridWidth = Navigation->GetGridWidth();
	Chunk.GridHeight = Navigation->GetGridHeight();
	Chunk.CellSizeMM = Navigation->GetCellSizeMM();
	const FVector Origin = Navigation->GetGridOrigin();
	Chunk.GridOriginMM = FIntVector(
		FMath::RoundToInt(Origin.X * 10.0),
		FMath::RoundToInt(Origin.Y * 10.0),
		FMath::RoundToInt(Origin.Z * 10.0));
	Chunk.Cells.Reserve(EndIndex - StartIndex);
	for (int32 Index = StartIndex; Index < EndIndex; ++Index)
	{
		Chunk.Cells.Add(Cells[Index]);
	}

	MulticastReceiveNavigationChunk(Chunk);
	++NextNavigationChunkIndex;
}

void AMassEnemyNetworkActor::MulticastReceiveNavigationChunk_Implementation(
	const FMassRuntimeNavigationChunk& Chunk)
{
	if (HasAuthority() || Chunk.Generation <= 0 || Chunk.ChunkCount <= 0 ||
		Chunk.ChunkIndex < 0 || Chunk.ChunkIndex >= Chunk.ChunkCount)
	{
		return;
	}

	if (Chunk.Generation > NavigationGeneration)
	{
		NavigationGeneration = Chunk.Generation;
		ExpectedClientNavigationChunkIndex = 0;
		PendingNavigationChunkCount = Chunk.ChunkCount;
		PendingNavigationGridWidth = Chunk.GridWidth;
		PendingNavigationGridHeight = Chunk.GridHeight;
		PendingNavigationCellSizeMM = Chunk.CellSizeMM;
		PendingNavigationGridOriginMM = Chunk.GridOriginMM;
		ClientNavigationAssembly.Reset();
		ClientNavigationAssembly.Reserve(Chunk.GridWidth * Chunk.GridHeight);
	}

	if (Chunk.Generation != NavigationGeneration ||
		Chunk.ChunkIndex != ExpectedClientNavigationChunkIndex ||
		Chunk.ChunkCount != PendingNavigationChunkCount ||
		Chunk.GridWidth != PendingNavigationGridWidth ||
		Chunk.GridHeight != PendingNavigationGridHeight ||
		Chunk.CellSizeMM != PendingNavigationCellSizeMM ||
		Chunk.GridOriginMM != PendingNavigationGridOriginMM)
	{
		UE_LOG(LogTemp, Error,
			TEXT("MASS NAVIGATION NETWORK: Rejected inconsistent chunk. Generation=%d Chunk=%d Expected=%d"),
			Chunk.Generation, Chunk.ChunkIndex, ExpectedClientNavigationChunkIndex);
		return;
	}

	ClientNavigationAssembly.Append(Chunk.Cells);
	++ExpectedClientNavigationChunkIndex;

	if (ExpectedClientNavigationChunkIndex == PendingNavigationChunkCount)
	{
		UWorld* World = GetWorld();
		UMassRuntimeNavigationSubsystem* Navigation = World
			? World->GetSubsystem<UMassRuntimeNavigationSubsystem>()
			: nullptr;
		if (!Navigation || !Navigation->InstallAuthoritativeGrid(
			PendingNavigationGridWidth,
			PendingNavigationGridHeight,
			PendingNavigationCellSizeMM,
			PendingNavigationGridOriginMM,
			ClientNavigationAssembly))
		{
			UE_LOG(LogTemp, Error, TEXT("MASS NAVIGATION NETWORK: Client failed to install authoritative grid."));
			return;
		}

		UE_LOG(LogTemp, Display,
			TEXT("MASS NAVIGATION NETWORK: Client received complete grid. Generation=%d Chunks=%d Cells=%d"),
			NavigationGeneration, PendingNavigationChunkCount, ClientNavigationAssembly.Num());
	}
}

void AMassEnemyNetworkActor::SendNextSnapshotChunk()
{
	if (!HasAuthority() || ServerSnapshotStates.IsEmpty() ||
		NextServerChunkIndex >= PendingSnapshotChunkCount)
	{
		return;
	}

	FMassDeterministicSnapshotChunk Chunk;
	Chunk.Generation = ServerSnapshotGeneration;
	Chunk.ChunkIndex = NextServerChunkIndex;
	Chunk.ChunkCount = PendingSnapshotChunkCount;
	Chunk.TotalEnemyCount = PendingSnapshotEnemyCount;
	Chunk.SnapshotTick = PendingSnapshotTick;
	Chunk.SnapshotChecksum = PendingSnapshotChecksum;
	Chunk.CommandSequence = PendingSnapshotCommandSequence;

	const int32 StartIndex = NextServerChunkIndex * SnapshotChunkSize;
	const int32 EndIndex = FMath::Min(StartIndex + SnapshotChunkSize, ServerSnapshotStates.Num());
	Chunk.States.Reserve(EndIndex - StartIndex);
	for (int32 Index = StartIndex; Index < EndIndex; ++Index)
	{
		Chunk.States.Add(ServerSnapshotStates[Index]);
	}

	MulticastReceiveSnapshotChunk(Chunk);

	UE_LOG(LogTemp, Verbose,
		TEXT("MASS LOCKSTEP SERVER SNAPSHOT CHUNK SENT: Generation=%d Chunk=%d/%d Entries=%d"),
		Chunk.Generation, Chunk.ChunkIndex + 1, Chunk.ChunkCount, Chunk.States.Num());

	++NextServerChunkIndex;
}

void AMassEnemyNetworkActor::MulticastReceiveSnapshotChunk_Implementation(
	const FMassDeterministicSnapshotChunk& Chunk)
{
	// The server sends the reliable multicast; only remote clients assemble it.
	if (HasAuthority() || Chunk.Generation <= LastAppliedSnapshotGeneration ||
		Chunk.Generation <= 0 || Chunk.ChunkCount <= 0 ||
		Chunk.ChunkIndex < 0 || Chunk.ChunkIndex >= Chunk.ChunkCount)
	{
		return;
	}

	if (Chunk.Generation > ServerSnapshotGeneration)
	{
		ServerSnapshotGeneration = Chunk.Generation;
		ExpectedClientChunkIndex = 0;
		ClientSnapshotAssembly.Reset();
		PendingSnapshotEnemyCount = Chunk.TotalEnemyCount;
		PendingSnapshotChunkCount = Chunk.ChunkCount;
		PendingSnapshotTick = Chunk.SnapshotTick;
		PendingSnapshotChecksum = Chunk.SnapshotChecksum;
		PendingSnapshotCommandSequence = Chunk.CommandSequence;
	}

	if (Chunk.Generation != ServerSnapshotGeneration)
	{
		return;
	}

	// Reliable multicast RPCs are ordered. Ignore duplicates; do not accept gaps.
	if (Chunk.ChunkIndex < ExpectedClientChunkIndex)
	{
		return;
	}
	if (Chunk.ChunkIndex != ExpectedClientChunkIndex)
	{
		UE_LOG(LogTemp, Error,
			TEXT("MASS LOCKSTEP SNAPSHOT CHUNK ORDER ERROR: Expected=%d Received=%d"),
			ExpectedClientChunkIndex, Chunk.ChunkIndex);
		return;
	}

	ClientSnapshotAssembly.Append(Chunk.States);
	++ExpectedClientChunkIndex;

	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP CLIENT SNAPSHOT CHUNK RECEIVED: Generation=%d Chunk=%d/%d Entries=%d TotalReceived=%d/%d"),
		Chunk.Generation,
		Chunk.ChunkIndex + 1,
		Chunk.ChunkCount,
		Chunk.States.Num(),
		ClientSnapshotAssembly.Num(),
		PendingSnapshotEnemyCount);

	if (ExpectedClientChunkIndex == PendingSnapshotChunkCount)
	{
		TryFinishInitialSnapshot(Chunk);
	}
}

void AMassEnemyNetworkActor::TryFinishInitialSnapshot(
	const FMassDeterministicSnapshotChunk& FinalChunk)
{
	if (ClientSnapshotAssembly.Num() != PendingSnapshotEnemyCount)
	{
		UE_LOG(LogTemp, Error,
			TEXT("MASS LOCKSTEP SNAPSHOT COUNT ERROR: Received=%d Expected=%d"),
			ClientSnapshotAssembly.Num(), PendingSnapshotEnemyCount);
		return;
	}

	if (UWorld* World = GetWorld())
	{
		if (UMassDeterministicSimulationSubsystem* Simulation =
			World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
		{
			if (!Simulation->ApplyInitialSnapshot(
				ClientSnapshotAssembly,
				static_cast<uint64>(FMath::Max<int64>(0, PendingSnapshotTick))))
			{
				UE_LOG(LogTemp, Error, TEXT("MASS LOCKSTEP INITIAL SNAPSHOT REJECTED"));
				return;
			}

			const int64 LocalChecksum = static_cast<int64>(Simulation->GetStateChecksum());
			if (LocalChecksum != PendingSnapshotChecksum)
			{
				UE_LOG(LogTemp, Error,
					TEXT("MASS LOCKSTEP SNAPSHOT CHECKSUM MISMATCH: Generation=%d Local=%lld Server=%lld"),
					ServerSnapshotGeneration, LocalChecksum, PendingSnapshotChecksum);
				Simulation->WaitForInitialSnapshot();
				return;
			}

			LastAppliedSnapshotGeneration = ServerSnapshotGeneration;
			LastReceivedCommandSequence = FMath::Max(
				LastReceivedCommandSequence, PendingSnapshotCommandSequence);
			ApplyAuthoritativeTick();

			UE_LOG(LogTemp, Display,
				TEXT("MASS LOCKSTEP INITIAL SNAPSHOT APPLIED: Generation=%d Enemies=%d Chunks=%d Tick=%lld Checksum=%lld"),
				ServerSnapshotGeneration,
				ClientSnapshotAssembly.Num(),
				PendingSnapshotChunkCount,
				PendingSnapshotTick,
				PendingSnapshotChecksum);
		}
	}
}

void AMassEnemyNetworkActor::OnRep_ServerSimulationTick()
{
	ProcessReplicatedCommands();
	ApplyAuthoritativeTick();
}

void AMassEnemyNetworkActor::OnRep_ServerStateChecksum()
{
	CheckLocalStateAgainstServer();
}

void AMassEnemyNetworkActor::OnRep_ServerSimulationPaused()
{
	ApplyAuthoritativeTick();
	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP PAUSE STATE RECEIVED: Paused=%d Tick=%lld"),
		bServerSimulationPaused ? 1 : 0,
		ServerSimulationTick);
}

void AMassEnemyNetworkActor::SetLockstepPaused(bool bPaused)
{
	if (!HasAuthority() || bServerSimulationPaused == bPaused)
	{
		return;
	}

	bServerSimulationPaused = bPaused;
	ApplyAuthoritativeTick();
	ForceNetUpdate();

	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP PAUSE STATE CHANGED: Paused=%d Tick=%lld"),
		bServerSimulationPaused ? 1 : 0,
		ServerSimulationTick);
}

void AMassEnemyNetworkActor::CheckLocalStateAgainstServer()
{
	if (HasAuthority())
	{
		return;
	}

	if (UWorld* World = GetWorld())
	{
		if (UMassDeterministicSimulationSubsystem* Simulation =
			World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
		{
			if (ServerChecksumTick <= 0 || ServerChecksumTick <= LastComparedChecksumTick)
			{
				return;
			}

			uint64 HistoricalChecksum = 0;
			if (!Simulation->GetStateChecksumAtTick(
				static_cast<uint64>(ServerChecksumTick), HistoricalChecksum))
			{
				return;
			}

			LastComparedChecksumTick = ServerChecksumTick;
			const int64 LocalChecksum = static_cast<int64>(HistoricalChecksum);
			if (LocalChecksum != ServerStateChecksum)
			{
				UE_LOG(LogTemp, Error,
					TEXT("MASS LOCKSTEP CHECKSUM MISMATCH: ChecksumTick=%lld CurrentLocalTick=%llu Local=%lld Server=%lld. Simulation paused."),
					ServerChecksumTick,
					static_cast<unsigned long long>(Simulation->GetSimulationTick()),
					LocalChecksum,
					ServerStateChecksum);
				Simulation->WaitForInitialSnapshot();
			}
			else
			{
				UE_LOG(LogTemp, Display,
					TEXT("MASS LOCKSTEP CHECKSUM OK: Tick=%lld Checksum=%lld"),
					ServerChecksumTick,
					ServerStateChecksum);
			}
		}
	}
}

void AMassEnemyNetworkActor::ApplyAuthoritativeTick()
{
	if (UWorld* World = GetWorld())
	{
		if (UMassDeterministicSimulationSubsystem* Simulation =
			World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
		{
			Simulation->SetSimulationPaused(bServerSimulationPaused);
			if (!HasAuthority())
			{
				Simulation->SetCommandSequenceWatermark(
					LastReceivedCommandSequence, ServerCommandSequence);
				Simulation->SetAuthoritativeTick(ServerSimulationTick);
			}
		}
	}
}

void AMassEnemyNetworkActor::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(AMassEnemyNetworkActor, ServerSessionId);
	DOREPLIFETIME(AMassEnemyNetworkActor, ServerSimulationTick);
	DOREPLIFETIME(AMassEnemyNetworkActor, ServerStateChecksum);
	DOREPLIFETIME(AMassEnemyNetworkActor, ServerChecksumTick);
	DOREPLIFETIME(AMassEnemyNetworkActor, TargetCommands);
	DOREPLIFETIME(AMassEnemyNetworkActor, ServerCommandSequence);
	DOREPLIFETIME(AMassEnemyNetworkActor, bServerSimulationPaused);
}
