// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicEnemyTrait.h"

#include "MassEntityTemplateRegistry.h"

#include "MassDeterministicEnemyFragment.h"

void UMassDeterministicEnemyTrait::BuildTemplate(
	FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const
{
	BuildContext.AddFragment<FMassDeterministicEnemyFragment>();
}
