// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "MassEntityTraitBase.h"
#include "MassDeterministicEnemyTrait.generated.h"

/**
 * Adds the deterministic lockstep fragment to a Mass entity template.
 * Add this trait only to the distant-enemy template, not nearby or attacker templates.
 */
UCLASS(EditInlineNew, CollapseCategories, meta = (DisplayName = "Deterministic Enemy"))
class MASS_API UMassDeterministicEnemyTrait : public UMassEntityTraitBase
{
	GENERATED_BODY()

protected:
	virtual void BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const override;
};
