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

USTRUCT()
struct FMassDeterministicEnemySnapshotItem : public FFastArraySerializerItem
{
	GENERATED_BODY()

	UPROPERTY()
	FMassDeterministicEnemyState State;
};

USTRUCT()
struct FMassDeterministicEnemySnapshot : public FFastArraySerializer
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<FMassDeterministicEnemySnapshotItem> Items;

	bool NetDeltaSerialize(FNetDeltaSerializeInfo& DeltaParms)
	{
		return FFastArraySerializer::FastArrayDeltaSerialize<
			FMassDeterministicEnemySnapshotItem,
			FMassDeterministicEnemySnapshot>(Items, DeltaParms, *this);
	}

	void Reset()
	{
		Items.Reset();
	}

	void SetStates(const TArray<FMassDeterministicEnemyState>& States)
	{
		Items.Reset(States.Num());
		for (const FMassDeterministicEnemyState& State : States)
		{
			FMassDeterministicEnemySnapshotItem& Item = Items.AddDefaulted_GetRef();
			Item.State = State;
			MarkItemDirty(Item);
		}
		MarkArrayDirty();
	}

	void CopyStates(TArray<FMassDeterministicEnemyState>& OutStates) const
	{
		OutStates.Reset(Items.Num());
		for (const FMassDeterministicEnemySnapshotItem& Item : Items)
		{
			OutStates.Add(Item.State);
		}
	}
};

template<>
struct TStructOpsTypeTraits<FMassDeterministicEnemySnapshot>
	: public TStructOpsTypeTraitsBase2<FMassDeterministicEnemySnapshot>
{
	enum { WithNetDeltaSerializer = true };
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

	/** Fast Array lets Unreal replicate the initial state as delta-serialized records. */
	UPROPERTY(Replicated)
	FMassDeterministicEnemySnapshot InitialSnapshot;

	UPROPERTY(Replicated)
	FMassDeterministicTargetCommandArray TargetCommands;

	UPROPERTY(Replicated)
	uint32 ServerCommandSequence = 0;

	UPROPERTY(Replicated)
	uint32 InitialSnapshotCommandSequence = 0;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mass|Network")
	int64 InitialSnapshotTick = 0;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mass|Network")
	int32 InitialSnapshotGeneration = 0;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mass|Network")
	int32 InitialSnapshotEnemyCount = 0;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mass|Network")
	int64 InitialSnapshotChecksum = 0;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnRep_ServerSimulationTick();

	UFUNCTION()
	void OnRep_ServerStateChecksum();

	void CheckLocalStateAgainstServer();
	void ApplyAuthoritativeTick();
	void TryApplyInitialSnapshot();
	void PublishInitialSnapshot();
	void ProcessReplicatedCommands();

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
	uint32 NextCommandSequence = 0;
	uint32 LastReceivedCommandSequence = 0;
	static constexpr double FixedStepSeconds = 0.05;

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
};
