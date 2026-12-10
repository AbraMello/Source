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
		ForceNetUpdate();
	}

	ApplyAuthoritativeTick();
}

void AMassEnemyNetworkActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!HasAuthority())
	{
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

	// Publish a checksum once per second rather than sending it every simulation tick.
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
				// Compare only the exact sampled tick; never compare states from different ticks.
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
}
