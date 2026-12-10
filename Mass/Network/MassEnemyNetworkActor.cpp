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
		TryApplyInitialSnapshot();
		ProcessReplicatedCommands();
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
			for (const FMassDeterministicTargetCommandItem& Item : TargetCommands.Items)
			{
				Simulation->EnqueueTargetCommand(Item.Command);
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

			InitialSnapshot.SetStates(States);
			InitialSnapshotTick = static_cast<int64>(Simulation->GetSimulationTick());
			InitialSnapshotEnemyCount = States.Num();
			InitialSnapshotChecksum = static_cast<int64>(Simulation->GetStateChecksum());

			++InitialSnapshotGeneration;
			if (InitialSnapshotGeneration <= 0)
			{
				InitialSnapshotGeneration = 1;
			}
		}
	}
}

void AMassEnemyNetworkActor::TryApplyInitialSnapshot()
{
	if (HasAuthority() || InitialSnapshotGeneration <= LastAppliedSnapshotGeneration)
	{
		return;
	}

	if (InitialSnapshot.Items.Num() != InitialSnapshotEnemyCount)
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
			ApplyAuthoritativeTick();

			UE_LOG(LogTemp, Log,
				TEXT("MASS LOCKSTEP INITIAL SNAPSHOT APPLIED: Generation=%d Enemies=%d Tick=%lld Checksum=%lld"),
				InitialSnapshotGeneration, States.Num(), InitialSnapshotTick, InitialSnapshotChecksum);
		}
	}
}

void AMassEnemyNetworkActor::OnRep_ServerSimulationTick()
{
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
			if (ServerChecksumTick <= LastComparedChecksumTick)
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
					TEXT("MASS LOCKSTEP CHECKSUM MISMATCH: LocalTick=%llu ServerTick=%lld Local=%lld Server=%lld"),
					static_cast<unsigned long long>(LocalTick),
					ServerChecksumTick,
					LocalChecksum,
					ServerStateChecksum);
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
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshotTick);
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshotGeneration);
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshotEnemyCount);
	DOREPLIFETIME(AMassEnemyNetworkActor, InitialSnapshotChecksum);
}
