// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MassDeterministicSimulationSubsystem.h"
#include "MassDeterministicEnemyVisualizationActor.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;

/** Local-only visualization for deterministic Mass enemies. */
UCLASS()
class MASS_API AMassDeterministicEnemyVisualizationActor : public AActor
{
	GENERATED_BODY()

public:
	AMassDeterministicEnemyVisualizationActor();
	virtual void Tick(float DeltaSeconds) override;

private:
	UPROPERTY(VisibleAnywhere, Category="Mass Visualization")
	TObjectPtr<UInstancedStaticMeshComponent> ServerEnemyInstances;

	UPROPERTY(VisibleAnywhere, Category="Mass Visualization")
	TObjectPtr<UInstancedStaticMeshComponent> ClientEnemyInstances;

	UPROPERTY(VisibleAnywhere, Category="Mass Visualization")
	TObjectPtr<UInstancedStaticMeshComponent> NearEnemyInstances;

	UPROPERTY(VisibleAnywhere, Category="Mass Visualization")
	TObjectPtr<UInstancedStaticMeshComponent> IdleEnemyInstances;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> ServerMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> ClientMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> NearMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> IdleMaterial;

	TArray<uint32> InstanceNetworkIDs;
	TArray<int32> InstanceGroups;
	TArray<int32> GroupInstanceIndices;
	TArray<int32> GroupStateIndices[4];
	uint64 LastObservedSimulationTick = MAX_uint64;
	double TimeSinceSimulationUpdate = 0.0;

	void BuildGroups(const TArray<FMassDeterministicEnemyState>& States,
		UMassDeterministicSimulationSubsystem* Simulation, TArray<int32>& OutGroups) const;
	void RebuildInstances(const TArray<FMassDeterministicEnemyState>& States,
		const TArray<int32>& Groups);
	void UpdateInstanceGroups(const TArray<FMassDeterministicEnemyState>& States,
		const TArray<int32>& Groups);
};
