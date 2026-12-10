// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassEnemyNetworkSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "MassEnemyNetworkActor.h"

void UMassEnemyNetworkSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	UWorld* World = &InWorld;
	if (!World->IsGameWorld())
	{
		return;
	}

	// Clients never create the authoritative network actor.
	if (World->GetNetMode() == NM_Client)
	{
		return;
	}

	// Avoid creating a second network actor if one already exists in this world.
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
