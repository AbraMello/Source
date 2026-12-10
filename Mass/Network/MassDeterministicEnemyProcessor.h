// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "MassProcessor.h"
#include "MassDeterministicEnemyProcessor.generated.h"

UCLASS()
class MASS_API UMassDeterministicEnemyProcessor : public UMassProcessor
{
	GENERATED_BODY()

public:
	UMassDeterministicEnemyProcessor();

protected:
	virtual void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
	virtual void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
	FMassEntityQuery EntityQuery;
	bool bHasLoggedRegistration = false;
};
