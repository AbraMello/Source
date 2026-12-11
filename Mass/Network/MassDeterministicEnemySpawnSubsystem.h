// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MassDeterministicEnemySpawnSubsystem.generated.h"

/**
 * Creates the distant lockstep crowd directly in Mass at runtime.
 * No Mass Entity Config asset, Mass Spawner actor, or Blueprint is required.
 *
 * Every network peer creates the same deterministic grid. The immutable spawn
 * positions are unique and are used by the lockstep processor to map client
 * entities to the server's NetworkIDs after the initial snapshot arrives.
 */
UCLASS()
class MASS_API UMassDeterministicEnemySpawnSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	/** Number of distant Mass enemies created on each network peer. */
	static constexpr int32 DefaultEnemyCount = 1000;

private:
	void SpawnDistantEnemies(UWorld& World);

	bool bHasSpawned = false;
};
