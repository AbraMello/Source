// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MassEnemyNetworkSubsystem.generated.h"

class AMassEnemyNetworkActor;

/**
 * Creates and owns the server-side network anchor for this world.
 * The anchor is replicated by Unreal Engine to connected clients.
 */
UCLASS()
class MASS_API UMassEnemyNetworkSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Called by the world when gameplay begins. */
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	/** Returns this world's network actor, if it has been created. */
	AMassEnemyNetworkActor* GetNetworkActor() const;

private:
	TWeakObjectPtr<AMassEnemyNetworkActor> NetworkActor;
};
