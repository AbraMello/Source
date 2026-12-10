// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MassDeterministicSimulationSubsystem.h"
#include "MassDeterministicEnemyVisualizationActor.generated.h"

class UInstancedStaticMeshComponent;

/**
 * Local-only visualization for deterministic Mass enemies.
 * No enemy Actors are created or replicated individually.
 */
UCLASS()
class MASS_API AMassDeterministicEnemyVisualizationActor : public AActor
{
	GENERATED_BODY()

public:
	AMassDeterministicEnemyVisualizationActor();

	virtual void Tick(float DeltaSeconds) override;

private:
	UPROPERTY(VisibleAnywhere, Category="Mass Visualization")
	TObjectPtr<UInstancedStaticMeshComponent> EnemyInstances;

	TArray<uint32> InstanceNetworkIDs;
	TArray<FIntVector> LastPositionsMM;
	double UpdateAccumulator = 0.0;

	void RebuildInstances(const TArray<FMassDeterministicEnemyState>& States);
};
