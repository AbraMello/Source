// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Net/Serialization/FastArraySerializer.h"
#include "MassDeterministicSimulationSubsystem.h"
#include "MassRuntimeNavigationSubsystem.h"
#include "MassEnemyNetworkActor.generated.h"

USTRUCT()
struct FMassDeterministicTargetCommandItem : public FFastArraySerializerItem
{
	GENERATED_BODY()

	UPROPERTY()
	FMassDeterministicTargetCommand Command;
};

USTRUCT()
struct FMassDeterministicTargetCommandArray : public FFastArraySerializer
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<FMassDeterministicTargetCommandItem> Items;

	bool NetDeltaSerialize(FNetDeltaSerializeInfo& DeltaParms)
	{
		return FFastArraySerializer::FastArrayDeltaSerialize<
			FMassDeterministicTargetCommandItem,
			FMassDeterministicTargetCommandArray>(Items, DeltaParms, *this);
	}
};

template<>
struct TStructOpsTypeTraits<FMassDeterministicTargetCommandArray>
	: public TStructOpsTypeTraitsBase2<FMassDeterministicTargetCommandArray>
{
	enum { WithNetDeltaSerializer = true };
};

/** One bounded, reliable multicast packet from the initial deterministic snapshot. */
USTRUCT()
struct FMassDeterministicSnapshotChunk
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Generation = 0;

	UPROPERTY()
	int32 ChunkIndex = INDEX_NONE;

	UPROPERTY()
	int32 ChunkCount = 0;

	UPROPERTY()
	int32 TotalEnemyCount = 0;

	UPROPERTY()
	int64 SnapshotTick = 0;

	UPROPERTY()
	int64 SnapshotChecksum = 0;

	UPROPERTY()
	uint32 CommandSequence = 0;

	UPROPERTY()
	TArray<FMassDeterministicEnemyState> States;
};


/** One bounded reliable packet containing part of the server-generated navigation grid. */
USTRUCT()
struct FMassRuntimeNavigationChunk
{
	GENERATED_BODY()

	UPROPERTY()
	int32 Generation = 0;

	UPROPERTY()
	int32 ChunkIndex = INDEX_NONE;

	UPROPERTY()
	int32 ChunkCount = 0;

	UPROPERTY()
	int32 GridWidth = 0;

	UPROPERTY()
	int32 GridHeight = 0;

	UPROPERTY()
	int32 CellSizeMM = 0;

	UPROPERTY()
	FIntVector GridOriginMM = FIntVector::ZeroValue;

	UPROPERTY()
	TArray<FMassRuntimeNavigationCell> Cells;
};

UCLASS()
class MASS_API AMassEnemyNetworkActor : public AActor
{
	GENERATED_BODY()

public:
	AMassEnemyNetworkActor();

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mass|Network")
	int32 ServerSessionId = 0;

	UPROPERTY(ReplicatedUsing = OnRep_ServerSimulationTick, BlueprintReadOnly, Category = "Mass|Network")
	int64 ServerSimulationTick = 0;

	UPROPERTY(ReplicatedUsing = OnRep_ServerStateChecksum, BlueprintReadOnly, Category = "Mass|Network")
	int64 ServerStateChecksum = 0;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mass|Network")
	int64 ServerChecksumTick = 0;

	// Replicated pause state shared by the listen server and every connected client.
	UPROPERTY(ReplicatedUsing = OnRep_ServerSimulationPaused, BlueprintReadOnly, Category = "Mass|Network")
	bool bServerSimulationPaused = false;

	UPROPERTY(Replicated)
	FMassDeterministicTargetCommandArray TargetCommands;

	UPROPERTY(Replicated)
	uint32 ServerCommandSequence = 0;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnRep_ServerSimulationTick();

	UFUNCTION()
	void OnRep_ServerStateChecksum();

	UFUNCTION()
	void OnRep_ServerSimulationPaused();

	UFUNCTION(NetMulticast, Reliable)
	void MulticastReceiveNavigationChunk(const FMassRuntimeNavigationChunk& Chunk);

	UFUNCTION(NetMulticast, Reliable)
	void MulticastReceiveSnapshotChunk(const FMassDeterministicSnapshotChunk& Chunk);

	void CheckLocalStateAgainstServer();
	void ApplyAuthoritativeTick();
	void ProcessReplicatedCommands();
	void UpdateHordeTarget(float DeltaSeconds);
	void SendNextSnapshotChunk();
	void SendNextNavigationChunk();
	void TryFinishInitialSnapshot(const FMassDeterministicSnapshotChunk& FinalChunk);

public:
	UFUNCTION(BlueprintCallable, Category = "Mass|Network")
	void RefreshInitialSnapshot();

	UFUNCTION(BlueprintCallable, Category = "Mass|Network")
	void QueueTargetChange(int32 NetworkID, const FIntVector& NewTargetMM,
		const FIntVector& SecondaryTargetMM, bool bUseSecondaryTarget);

	UFUNCTION(BlueprintCallable, Category = "Mass|Network")
	void SetLockstepPaused(bool bPaused);

	/** Starts the ten-enemy movement test after clients have completed the initial snapshot. */
	void StartMovementTest();

private:
	double TickAccumulatorSeconds = 0.0;
	double ChecksumAccumulatorSeconds = 0.0;
	double SnapshotDiagnosticAccumulatorSeconds = 0.0;
	double SnapshotSendAccumulatorSeconds = 0.0;
	double HordeTargetAccumulatorSeconds = 0.0;
	FIntVector LastQueuedHordeTargetMM = FIntVector(MAX_int32, MAX_int32, MAX_int32);
	FIntVector LastQueuedSecondaryHordeTargetMM = FIntVector(MAX_int32, MAX_int32, MAX_int32);
	bool bLastQueuedHordeTargetUsedSecondary = false;
	int64 LastComparedChecksumTick = -1;
	int32 LastAppliedSnapshotGeneration = 0;
	int32 ExpectedClientChunkIndex = 0;
	int32 ServerSnapshotGeneration = 0;
	int32 NextServerChunkIndex = 0;
	int32 NavigationGeneration = 0;
	int32 NextNavigationChunkIndex = 0;
	int32 ExpectedClientNavigationChunkIndex = 0;
	int32 PendingNavigationChunkCount = 0;
	int32 PendingNavigationGridWidth = 0;
	int32 PendingNavigationGridHeight = 0;
	int32 PendingNavigationCellSizeMM = 0;
	FIntVector PendingNavigationGridOriginMM = FIntVector::ZeroValue;
	bool bNavigationTransferStarted = false;
	bool bNavigationTransferActive = false;
	bool bNavigationTransferCompleted = false;
	double NavigationSendAccumulatorSeconds = 0.0;
	double NavigationPostSendDelaySeconds = 2.0;
	TArray<FMassRuntimeNavigationCell> ClientNavigationAssembly;
	double SnapshotStartDelaySeconds = 0.0;
	double SnapshotPostSendDelaySeconds = 0.0;
	uint32 NextCommandSequence = 0;
	bool bInitialSnapshotTransferActive = false;
	uint32 LastReceivedCommandSequence = 0;
	bool bMovementTestStarted = false;
	TArray<FMassDeterministicEnemyState> ServerSnapshotStates;
	TArray<FMassDeterministicEnemyState> ClientSnapshotAssembly;
	int64 PendingSnapshotTick = 0;
	int64 PendingSnapshotChecksum = 0;
	uint32 PendingSnapshotCommandSequence = 0;
	int32 PendingSnapshotEnemyCount = 0;
	int32 PendingSnapshotChunkCount = 0;
	static constexpr int32 SnapshotChunkSize = 128;
	static constexpr int32 NavigationChunkSize = 1024;
	static constexpr double NavigationChunkIntervalSeconds = 0.05;
	static constexpr double SnapshotChunkIntervalSeconds = 0.10;
	static constexpr double FixedStepSeconds = 0.05;

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
};
