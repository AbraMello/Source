// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MassDeterministicSimulationSubsystem.generated.h"

/**
 * Integer-only state for one enemy in the deterministic simulation.
 * Positions are stored in millimeters to avoid floating-point movement drift.
 */
struct MASS_API FMassDeterministicEnemyState
{
	uint32 NetworkID = 0;
	FIntVector PositionMM = FIntVector::ZeroValue;
	FIntVector TargetMM = FIntVector::ZeroValue;
	int32 SpeedMMPerSecond = 0;
};

/**
 * Stage 1 deterministic simulation.
 *
 * Runs at a fixed 20 Hz. Enemies are always processed in ascending NetworkID
 * order. This subsystem does not perform networking yet; it provides the
 * deterministic simulation and checksum that the lockstep layer will use.
 */
UCLASS()
class MASS_API UMassDeterministicSimulationSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static constexpr int32 SimulationRate = 20;
	static constexpr int32 FixedStepMilliseconds = 1000 / SimulationRate;

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickable() const override;

	/** Register an enemy, or replace its state if NetworkID is already registered. */
	bool RegisterEnemy(
		uint32 NetworkID,
		const FIntVector& InitialPositionMM,
		const FIntVector& TargetMM,
		int32 SpeedMMPerSecond);

	/** Change the destination for an existing enemy. */
	bool SetEnemyTarget(uint32 NetworkID, const FIntVector& NewTargetMM);

	/** Remove an enemy from the deterministic simulation. */
	bool UnregisterEnemy(uint32 NetworkID);

	/** Read the current integer position of an enemy. */
	bool GetEnemyPosition(uint32 NetworkID, FIntVector& OutPositionMM) const;

	/** Execute exactly one deterministic simulation tick. */
	void SimulateOneTick();

	/** Hash of the tick counter and all registered enemy states, in NetworkID order. */
	uint64 GetStateChecksum() const;

	uint64 GetSimulationTick() const { return SimulationTick; }
	int32 GetEnemyCount() const { return Enemies.Num(); }

private:
	int32 FindEnemyIndex(uint32 NetworkID) const;
	void SortEnemies();

	TArray<FMassDeterministicEnemyState> Enemies;
	double AccumulatedTimeSeconds = 0.0;
	uint64 SimulationTick = 0;
};
