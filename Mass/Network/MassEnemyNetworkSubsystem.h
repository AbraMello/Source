// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "MassEnemyNetworkSubsystem.generated.h"

class AMassEnemyNetworkActor;
class UWorld;

/**
 * Creates and owns the server-side network anchor for the Mass enemy simulation.
 * The anchor is replicated by Unreal Engine to connected clients.
 */
UCLASS()
class MASS_API UMassEnemyNetworkSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Returns the network actor for this game instance, if its world has started. */
	AMassEnemyNetworkActor* GetNetworkActor() const;

private:
	void HandleWorldBeginPlay(UWorld* World);

	TWeakObjectPtr<AMassEnemyNetworkActor> NetworkActor;
	FDelegateHandle WorldBeginPlayHandle;
};
