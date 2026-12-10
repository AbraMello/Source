// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MassEnemyNetworkActor.generated.h"

UCLASS()
class MASS_API AMassEnemyNetworkActor : public AActor
{
	GENERATED_BODY()

public:
	AMassEnemyNetworkActor();

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mass|Network")
	int32 ServerSessionId = 0;

	/** Authoritative fixed-step simulation tick. Replicated to every client. */
	UPROPERTY(ReplicatedUsing = OnRep_ServerSimulationTick, BlueprintReadOnly, Category = "Mass|Network")
	int64 ServerSimulationTick = 0;

	/** Server checksum sampled periodically for client-side divergence detection. */
	UPROPERTY(ReplicatedUsing = OnRep_ServerStateChecksum, BlueprintReadOnly, Category = "Mass|Network")
	int64 ServerStateChecksum = 0;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mass|Network")
	int64 ServerChecksumTick = 0;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UFUNCTION()
	void OnRep_ServerSimulationTick();

	UFUNCTION()
	void OnRep_ServerStateChecksum();

	void CheckLocalStateAgainstServer();

	void ApplyAuthoritativeTick();

private:
	double TickAccumulatorSeconds = 0.0;
	double ChecksumAccumulatorSeconds = 0.0;
	int64 LastComparedChecksumTick = -1;
	static constexpr double FixedStepSeconds = 0.05;

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
};
