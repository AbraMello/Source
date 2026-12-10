// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "MassEntityTypes.h"
#include "MassDeterministicEnemyFragment.generated.h"

/**
 * Add this fragment only to distant enemies controlled by deterministic lockstep.
 * Positions are stored in the Mass transform in centimeters and converted to
 * integer millimeters at the simulation boundary.
 */
USTRUCT()
struct MASS_API FMassDeterministicEnemyFragment : public FMassFragment
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Mass|Deterministic")
	uint32 NetworkID = 0;

	UPROPERTY(EditAnywhere, Category = "Mass|Deterministic")
	int32 SpeedMMPerSecond = 0;

	UPROPERTY(EditAnywhere, Category = "Mass|Deterministic")
	FIntVector TargetMM = FIntVector::ZeroValue;

	/** Immutable quantized spawn location used to match independently-created client Mass entities. */
	UPROPERTY()
	FIntVector SpawnPositionMM = FIntVector::ZeroValue;

	UPROPERTY()
	bool bHasSpawnKey = false;

	UPROPERTY()
	bool bRegisteredWithSimulation = false;
};
