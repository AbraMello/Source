// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassEnemyNetworkActor.h"

#include "Net/UnrealNetwork.h"

AMassEnemyNetworkActor::AMassEnemyNetworkActor()
{
	PrimaryActorTick.bCanEverTick = false;

	bReplicates = true;
	bAlwaysRelevant = true;
	bNetLoadOnClient = false;
	SetReplicateMovement(false);

	NetUpdateFrequency = 10.0f;
	MinNetUpdateFrequency = 2.0f;
}

void AMassEnemyNetworkActor::BeginPlay()
{
	Super::BeginPlay();

	if (HasAuthority())
	{
		ServerSessionId = static_cast<uint32>(FGuid::NewGuid().A);
		if (ServerSessionId == 0)
		{
			ServerSessionId = 1;
		}

		ForceNetUpdate();
	}
}

void AMassEnemyNetworkActor::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(AMassEnemyNetworkActor, ServerSessionId);
}
