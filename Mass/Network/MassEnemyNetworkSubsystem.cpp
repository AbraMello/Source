// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassEnemyNetworkSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "MassEnemyNetworkActor.h"

void UMassEnemyNetworkSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	UWorld* World = &InWorld;
	if (!IsValid(World) || !World->IsGameWorld())
	{
		return;
	}

	// Clients never create the authoritative network actor.
	if (World->GetNetMode() == NM_Client)
	{
		return;
	}

	// Reuse an actor already placed or created in this world.
	for (TActorIterator<AMassEnemyNetworkActor> It(World); It; ++It)
	{
		NetworkActor = *It;
		return;
	}

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	NetworkActor = World->SpawnActor<AMassEnemyNetworkActor>(
		AMassEnemyNetworkActor::StaticClass(),
		FVector::ZeroVector,
		FRotator::ZeroRotator,
		SpawnParameters);
}

AMassEnemyNetworkActor* UMassEnemyNetworkSubsystem::GetNetworkActor() const
{
	return NetworkActor.Get();
}
