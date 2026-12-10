// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MassDeterministicSimulationSubsystem.generated.h"

struct MASS_API FMassDeterministicEnemyState
{
	uint32 NetworkID = 0;
	FIntVector PositionMM = FIntVector::ZeroValue;
	FIntVector TargetMM = FIntVector::ZeroValue;
	int32 SpeedMMPerSecond = 0;
};

/** Fixed-step integer simulation. In networked games its clock is driven by the server anchor. */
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

	bool RegisterEnemy(uint32 NetworkID, const FIntVector& InitialPositionMM, const FIntVector& TargetMM, int32 SpeedMMPerSecond);
	bool SetEnemyTarget(uint32 NetworkID, const FIntVector& NewTargetMM);
	bool UnregisterEnemy(uint32 NetworkID);
	bool GetEnemyPosition(uint32 NetworkID, FIntVector& OutPositionMM) const;

	void SimulateOneTick();

	/** Enable server-clock mode and advance only until this replicated authoritative tick. */
	void SetAuthoritativeTick(int64 NewAuthoritativeTick);

	uint64 GetStateChecksum() const;
	uint64 GetSimulationTick() const { return SimulationTick; }
	int32 GetEnemyCount() const { return Enemies.Num(); }

private:
	int32 FindEnemyIndex(uint32 NetworkID) const;
	void SortEnemies();

	TArray<FMassDeterministicEnemyState> Enemies;
	double AccumulatedTimeSeconds = 0.0;
	uint64 SimulationTick = 0;
	uint64 AuthoritativeTick = 0;
	bool bUseAuthoritativeClock = false;
};
