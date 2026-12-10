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

	if (!HasAuthority() || DeltaSeconds <= 0.0f)
	{
		return;
	}

	TickAccumulatorSeconds += static_cast<double>(DeltaSeconds);
	while (TickAccumulatorSeconds >= FixedStepSeconds)
	{
		++ServerSimulationTick;
		TickAccumulatorSeconds -= FixedStepSeconds;
		ApplyAuthoritativeTick();
		ForceNetUpdate();
	}
}

void AMassEnemyNetworkActor::OnRep_ServerSimulationTick()
{
	ApplyAuthoritativeTick();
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
}
