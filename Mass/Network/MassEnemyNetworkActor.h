// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Net/Serialization/FastArraySerializer.h"
#include "MassDeterministicSimulationSubsystem.h"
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

/** One bounded, independently replicated piece of the initial deterministic state. */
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

	UPROPERTY(Replicated)
	FMassDeterministicTargetCommandArray TargetCommands;

	UPROPERTY(Replicated)
	uint32 ServerCommandSequence = 0;

	UPROPERTY(ReplicatedUsing = OnRep_InitialSnapshotChunk, BlueprintReadOnly, Category = "Mass|Network")
	FMassDeterministicSnapshotChunk InitialSnapshotChunk;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnRep_ServerSimulationTick();

	UFUNCTION()
	void OnRep_ServerStateChecksum();

	UFUNCTION()
	void OnRep_InitialSnapshotChunk();

	UFUNCTION(Server, Reliable)
	void ServerAckSnapshotChunk(int32 Generation, int32 ChunkIndex);

	void CheckLocalStateAgainstServer();
	void ApplyAuthoritativeTick();
	void ProcessReplicatedCommands();
	void SendCurrentSnapshotChunk();
	void TryFinishInitialSnapshot();

public:
	UFUNCTION(BlueprintCallable, Category = "Mass|Network")
	void RefreshInitialSnapshot();

	UFUNCTION(BlueprintCallable, Category = "Mass|Network")
	void QueueTargetChange(int32 NetworkID, const FIntVector& NewTargetMM);

private:
	double TickAccumulatorSeconds = 0.0;
	double ChecksumAccumulatorSeconds = 0.0;
	double SnapshotDiagnosticAccumulatorSeconds = 0.0;
	int64 LastComparedChecksumTick = -1;
	int32 LastAppliedSnapshotGeneration = 0;
	int32 ExpectedClientChunkIndex = 0;
	uint32 NextCommandSequence = 0;
	uint32 LastReceivedCommandSequence = 0;
	TArray<FMassDeterministicEnemyState> ServerSnapshotStates;
	TArray<FMassDeterministicEnemyState> ClientSnapshotAssembly;
	int64 PendingSnapshotTick = 0;
	int64 PendingSnapshotChecksum = 0;
	uint32 PendingSnapshotCommandSequence = 0;
	int32 ServerAcknowledgedChunkIndex = INDEX_NONE;
	static constexpr int32 SnapshotChunkSize = 128;
	static constexpr double FixedStepSeconds = 0.05;

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
};
