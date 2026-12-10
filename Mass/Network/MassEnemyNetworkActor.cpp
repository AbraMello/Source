// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassEnemyNetworkActor.h"

#include "MassDeterministicSimulationSubsystem.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"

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

		PublishInitialSnapshot();
		ForceNetUpdate();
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
	TryApplyInitialSnapshot();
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
				TEXT("MASS LOCKSTEP CLIENT SNAPSHOT STATUS: Generation=%d AppliedGeneration=%d ItemsReceived=%d Expected=%d SnapshotTick=%lld SnapshotChecksum=%lld ServerTick=%lld ServerChecksumTick=%lld"),
				InitialSnapshotGeneration,
				LastAppliedSnapshotGeneration,
				InitialSnapshot.Items.Num(),
				InitialSnapshotEnemyCount,
				InitialSnapshotTick,
				InitialSnapshotChecksum,
				ServerSimulationTick,
				ServerChecksumTick);
		}
		TryApplyInitialSnapshot();
		ProcessReplicatedCommands();
		ApplyAuthoritativeTick();
		CheckLocalStateAgainstServer();
		return;
	}

	if (DeltaSeconds <= 0.0f)
	{
		return;
	}

	TickAccumulatorSeconds += static_cast<double>(DeltaSeconds);
	ChecksumAccumulatorSeconds += static_cast<double>(DeltaSeconds);

	while (TickAccumulatorSeconds >= FixedStepSeconds)
	{
		++ServerSimulationTick;
		TickAccumulatorSeconds -= FixedStepSeconds;
		ApplyAuthoritativeTick();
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
			}
		}

		ForceNetUpdate();
	}
}

void AMassEnemyNetworkActor::QueueTargetChange(int32 NetworkID, const FIntVector& NewTargetMM)
{
	if (!HasAuthority() || NetworkID <= 0)
	{
		return;
	}

	++NextCommandSequence;
	if (NextCommandSequence == 0)
	{
		++NextCommandSequence;
	}

	FMassDeterministicTargetCommand Command;
	Command.ExecuteTick = ServerSimulationTick + 1;
	Command.Sequence = NextCommandSequence;
	ServerCommandSequence = NextCommandSequence;
	Command.NetworkID = static_cast<uint32>(NetworkID);
	Command.TargetMM = NewTargetMM;

	FMassDeterministicTargetCommandItem& Item = TargetCommands.Items.AddDefaulted_GetRef();
	Item.Command = Command;
	TargetCommands.MarkItemDirty(Item);

	if (UWorld* World = GetWorld())
	{
		if (UMassDeterministicSimulationSubsystem* Simulation =
			World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
		{
			Simulation->EnqueueTargetCommand(Command);
		}
	}

	ForceNetUpdate();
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
	if (HasAuthority())
	{
		PublishInitialSnapshot();
		ForceNetUpdate();
	}
}

void AMassEnemyNetworkActor::PublishInitialSnapshot()
{
	if (!HasAuthority())
	{
		return;
	}

	if (UWorld* World = GetWorld())
	{
		if (UMassDeterministicSimulationSubsystem* Simulation =
			World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
		{
			TArray<FMassDeterministicEnemyState> States;
			Simulation->CopyState(States);

			// The network actor can begin play before the Mass spawner and processor.
			// Never publish an empty generation: clients could accept it as their
			// initial state before the real 9,950-enemy snapshot is ready.
			if (States.IsEmpty())
			{
				UE_LOG(LogTemp, Display,
					TEXT("MASS LOCKSTEP SERVER SNAPSHOT DEFERRED: simulation has no registered enemies yet."));
				return;
			}

			InitialSnapshot.SetStates(States);
			InitialSnapshotTick = static_cast<int64>(Simulation->GetSimulationTick());
			InitialSnapshotCommandSequence = ServerCommandSequence;
			InitialSnapshotEnemyCount = States.Num();
			InitialSnapshotChecksum = static_cast<int64>(Simulation->GetStateChecksum());

			++InitialSnapshotGeneration;
			if (InitialSnapshotGeneration <= 0)
			{
				InitialSnapshotGeneration = 1;
			}

			UE_LOG(LogTemp, Display,
				TEXT("MASS LOCKSTEP SERVER SNAPSHOT PUBLISHED: Generation=%d Enemies=%d Tick=%lld Checksum=%lld"),
				InitialSnapshotGeneration,
				InitialSnapshotEnemyCount,
				InitialSnapshotTick,
				InitialSnapshotChecksum);
		}
	}
}

void AMassEnemyNetworkActor::TryApplyInitialSnapshot()
{
	if (HasAuthority() || InitialSnapshotGeneration <= LastAppliedSnapshotGeneration)
	{
		return;
	}

	// A zero count is the uninitialized/early-startup state, never a valid
	// initial snapshot for this simulation.
	if (InitialSnapshotEnemyCount <= 0 || InitialSnapshot.Items.Num() != InitialSnapshotEnemyCount)
	{
		return;
	}

	if (UWorld* World = GetWorld())
	{
		if (UMassDeterministicSimulationSubsystem* Simulation =
			World->GetSubsystem<UMassDeterministicSimulationSubsystem>())
		{
			TArray<FMassDeterministicEnemyState> States;
			InitialSnapshot.CopyStates(States);

			if (!Simulation->ApplyInitialSnapshot(
				States, static_cast<uint64>(FMath::Max<int64>(0, InitialSnapshotTick))))
			{
				UE_LOG(LogTemp, Error, TEXT("MASS LOCKSTEP INITIAL SNAPSHOT REJECTED"));
				return;
			}

			const int64 LocalSnapshotChecksum =
				static_cast<int64>(Simulation->GetStateChecksum());

			if (LocalSnapshotChecksum != InitialSnapshotChecksum)
			{
				UE_LOG(LogTemp, Error,
					TEXT("MASS LOCKSTEP SNAPSHOT CHECKSUM MISMATCH: Generation=%d Local=%lld Server=%lld"),
					InitialSnapshotGeneration, LocalSnapshotChecksum, InitialSnapshotChecksum);

				// Do not release the simulation clock with a corrupted/incomplete snapshot.
				LastAppliedSnapshotGeneration = InitialSnapshotGeneration;
				Simulation->WaitForInitialSnapshot();
				return;
			}

			LastAppliedSnapshotGeneration = InitialSnapshotGeneration;
			LastReceivedCommandSequence = FMath::Max(
				LastReceivedCommandSequence, InitialSnapshotCommandSequence);
			ApplyAuthoritativeTick();

			UE_LOG(LogTemp, Log,
				TEXT("MASS LOCKSTEP INITIAL SNAPSHOT APPLIED: Generation=%d Enemies=%d Tick=%lld Checksum=%lld"),
				InitialSnapshotGeneration, States.Num(), InitialSnapshotTick, InitialSnapshotChecksum);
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
			const uint64 LocalTick = Simulation->GetSimulationTick();
			// Zero is the default replicated value, not a published checksum.
			// The server publishes its first real checksum after one second (tick 20).
			if (ServerChecksumTick <= 0 || ServerChecksumTick <= LastComparedChecksumTick)
			{
				return;
			}
			if (LocalTick != static_cast<uint64>(FMath::Max<int64>(0, ServerChecksumTick)))
			{
				return;
			}

			LastComparedChecksumTick = ServerChecksumTick;
			const int64 LocalChecksum = static_cast<int64>(Simulation->GetStateChecksum());
			if (LocalChecksum != ServerStateChecksum)
			{
				UE_LOG(LogTemp, Error,
					TEXT("MASS LOCKSTEP CHECKSUM MISMATCH: LocalTick=%llu ServerTick=%lld Local=%lld Server=%lld. Simulation paused; refresh the server snapshot to resync."),
					static_cast<unsigned long long>(LocalTick),
					ServerChecksumTick,
					LocalChecksum,
					ServerStateChecksum);
				Simulation->WaitForInitialSnapshot();
			}
			else
			{
				UE_LOG(LogTemp, Verbose,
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
			if (!HasAuthority())
			{
				Simulation->SetCommandSequenceWatermark(
					LastReceivedCommandSequence, ServerCommandSequence);
			}
			Simulation->SetAuthoritativeTick(ServerSimulationTick);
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
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshot);
	DOREPLIFETIME(AMassEnemyNetworkActor, TargetCommands);
	DOREPLIFETIME(AMassEnemyNetworkActor, ServerCommandSequence);
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshotCommandSequence);
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshotTick);
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshotGeneration);
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshotEnemyCount);
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshotChecksum);
}
