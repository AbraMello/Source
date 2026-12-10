// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MassEnemyNetworkActor.generated.h"

/**
 * Server-owned network anchor for the Mass enemy simulation.
 * This actor is spawned by UMassEnemyNetworkSubsystem and replicated to clients.
 */
UCLASS()
class MASS_API AMassEnemyNetworkActor : public AActor
{
	GENERATED_BODY()

public:
	AMassEnemyNetworkActor();

	/** Changes whenever a new server session creates this network actor. */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mass|Network")
	uint32 ServerSessionId = 0;

protected:
	virtual void BeginPlay() override;

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
};
