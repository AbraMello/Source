// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MassDeterministicSimulationSubsystem.generated.h"

USTRUCT()
struct MASS_API FMassDeterministicTargetCommand
{
	GENERATED_BODY()

	UPROPERTY()
	int64 ExecuteTick = 0;

	UPROPERTY()
	uint32 Sequence = 0;

	UPROPERTY()
	uint32 NetworkID = 0;

	UPROPERTY()
	FIntVector TargetMM = FIntVector::ZeroValue;

	UPROPERTY()
	FIntVector SecondaryTargetMM = FIntVector::ZeroValue;

	UPROPERTY()
	bool bUseSecondaryTarget = false;
};

USTRUCT()
struct MASS_API FMassDeterministicEnemyState
{
	GENERATED_BODY()

	UPROPERTY()
	uint32 NetworkID = 0;

	UPROPERTY()
	FIntVector PositionMM = FIntVector::ZeroValue;

	UPROPERTY()
	FIntVector TargetMM = FIntVector::ZeroValue;

	UPROPERTY()
	FIntVector SpawnPositionMM = FIntVector::ZeroValue;

	UPROPERTY()
	int32 SpeedMMPerSecond = 0;

	UPROPERTY()
	FIntVector VelocityMMPerSecond = FIntVector::ZeroValue;

	// Deterministic crowd-correction monitor. Included in snapshots and checksums.
	UPROPERTY()
	int32 FlickerCorrectionStreak = 0;

	UPROPERTY()
	int32 FlickerSlowdownTicks = 0;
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

	uint32 AllocateNetworkID();
	bool RegisterEnemy(uint32 NetworkID, const FIntVector& InitialPositionMM, const FIntVector& TargetMM, int32 SpeedMMPerSecond);
	void RegisterEnemies(const TArray<FMassDeterministicEnemyState>& NewEnemies);
	/** NetworkID zero applies the target to every horde entity at the command's execute tick. */
	bool SetEnemyTarget(uint32 NetworkID, const FIntVector& NewTargetMM);
	bool UnregisterEnemy(uint32 NetworkID);
	bool GetEnemyPosition(uint32 NetworkID, FIntVector& OutPositionMM) const;
	/** Returns 0 for the nearest primary player, 1 for the nearest secondary player, or INDEX_NONE when no player position is known. */
	int32 GetEnemyTargetPlayerIndex(const FIntVector& EnemyPositionMM) const;
	/** Squared millimeter distance to the nearest known player, or MAX_int64 if none is known. */
	int64 GetEnemyNearestPlayerDistanceSquared(const FIntVector& EnemyPositionMM) const;
	bool FindNetworkIDForSpawnKey(const FIntVector& SpawnPositionMM, const TSet<uint32>& ClaimedIDs, uint32& OutNetworkID) const;

	void SimulateOneTick();
	void SetSimulationPaused(bool bPaused) { bSimulationPaused = bPaused; }
	bool IsSimulationPaused() const { return bSimulationPaused; }
	void SetAuthoritativeTick(int64 NewAuthoritativeTick);
	void SetCommandSequenceWatermark(uint32 ReceivedSequence, uint32 RequiredSequence);
	void EnqueueTargetCommand(const FMassDeterministicTargetCommand& Command);

	/** Client remains paused until the complete initial state has been installed. */
	void WaitForInitialSnapshot();
	bool ApplyInitialSnapshot(const TArray<FMassDeterministicEnemyState>& Snapshot, uint64 SnapshotTick);
	void CopyState(TArray<FMassDeterministicEnemyState>& OutSnapshot) const;
	bool HasInitialSnapshot() const { return !bWaitingForInitialSnapshot; }

	uint64 GetStateChecksum() const;
	bool GetStateChecksumAtTick(uint64 Tick, uint64& OutChecksum) const;
	uint64 GetSimulationTick() const { return SimulationTick; }
	int32 GetEnemyCount() const { return Enemies.Num(); }

private:
	int32 FindEnemyIndex(uint32 NetworkID) const;
	void SortEnemies();
	void RecordChecksumHistory();

	TArray<FMassDeterministicEnemyState> Enemies;
	TArray<FMassDeterministicTargetCommand> PendingCommands;
	FIntVector PrimaryPlayerPositionMM = FIntVector::ZeroValue;
	FIntVector SecondaryPlayerPositionMM = FIntVector::ZeroValue;
	bool bHasPrimaryPlayerPosition = false;
	bool bHasSecondaryPlayerPosition = false;
	TMap<uint64, uint64> RecentChecksums;
	TArray<uint64> RecentChecksumTicks;
	double AccumulatedTimeSeconds = 0.0;
	uint64 SimulationTick = 0;
	uint64 AuthoritativeTick = 0;
	uint32 ReceivedCommandSequence = 0;
	uint32 RequiredCommandSequence = 0;
	uint32 NextNetworkID = 1;
	bool bUseAuthoritativeClock = false;
	bool bWaitingForInitialSnapshot = false;
	bool bSimulationPaused = false;
};
