// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MassEnemyNetworkSubsystem.generated.h"

class AMassEnemyNetworkActor;
class UWorld;

/**
 * Creates and owns the server-side network anchor for the Mass enemy simulation.
 * The anchor is replicated by Unreal Engine to connected clients.
 */
UCLASS()
class MASS_API UMassEnemyNetworkSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	/** Returns the network actor for this world, if it has been created. */
	AMassEnemyNetworkActor* GetNetworkActor() const;

private:
	TWeakObjectPtr<AMassEnemyNetworkActor> NetworkActor;
};
