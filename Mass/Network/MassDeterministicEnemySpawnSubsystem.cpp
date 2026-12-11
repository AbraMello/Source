// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicEnemySpawnSubsystem.h"

#include "MassEntityBuilder.h"
#include "MassEntitySubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassDeterministicEnemyFragment.h"
#include "MassDeterministicEnemyVisualizationActor.h"

namespace
{
	// A fixed grid gives every peer the exact same, unique spawn key for each
	// entity. Positions are centimeters, matching Unreal's world units.
	constexpr int32 GridWidth = 100;
	constexpr double GridSpacingCentimeters = 250.0;
	constexpr double GridOriginXCentimeters = 0.0;
	constexpr double GridOriginYCentimeters = 0.0;
	constexpr double SpawnHeightCentimeters = 0.0;

// First movement test: configure a small group, but wait for a host command to move them.
constexpr int32 MovingTestEnemyCount = 10;
constexpr int32 MovingTestSpeedMMPerSecond = 1000;
constexpr int32 MovingTestDistanceMM = 5000;
}

void UMassDeterministicEnemySpawnSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	if (!InWorld.IsGameWorld())
	{
		return;
	}

	SpawnDistantEnemies(InWorld);

	// Dedicated servers keep simulation state only; clients and listen hosts render locally.
	if (InWorld.GetNetMode() != NM_DedicatedServer)
	{
		InWorld.SpawnActor<AMassDeterministicEnemyVisualizationActor>();
	}
}

void UMassDeterministicEnemySpawnSubsystem::SpawnDistantEnemies(UWorld& World)
{
	if (bHasSpawned)
	{
		return;
	}

	UMassEntitySubsystem* MassSubsystem = World.GetSubsystem<UMassEntitySubsystem>();
	if (!MassSubsystem)
	{
		UE_LOG(LogTemp, Error,
			TEXT("MASS LOCKSTEP SPAWN: UMassEntitySubsystem is unavailable; distant enemies were not created."));
		return;
	}

	FMassEntityManager& EntityManager = MassSubsystem->GetMutableEntityManager();

	// Use the same archetype and deterministic spawn sequence on server and clients.
	UE::Mass::FEntityBuilder Builder(EntityManager);

	for (int32 Index = 0; Index < DefaultEnemyCount; ++Index)
	{
		const int32 GridX = Index % GridWidth;
		const int32 GridY = Index / GridWidth;

		const FVector SpawnLocation(
			GridOriginXCentimeters + static_cast<double>(GridX) * GridSpacingCentimeters,
			GridOriginYCentimeters + static_cast<double>(GridY) * GridSpacingCentimeters,
			SpawnHeightCentimeters);

		const FTransform SpawnTransform(FRotator::ZeroRotator, SpawnLocation, FVector::OneVector);

		FTransformFragment& TransformFragment = Builder.GetOrCreate<FTransformFragment>();
		TransformFragment.GetMutableTransform() = SpawnTransform;

		FMassDeterministicEnemyFragment& Enemy =
			Builder.GetOrCreate<FMassDeterministicEnemyFragment>();

		Enemy.NetworkID = 0;
		Enemy.SpawnPositionMM = FIntVector(
			FMath::RoundToInt(SpawnLocation.X * 10.0),
			FMath::RoundToInt(SpawnLocation.Y * 10.0),
			FMath::RoundToInt(SpawnLocation.Z * 10.0));

		// All enemies begin stationary at their spawn positions. The first ten
		// have movement speed configured, but receive their movement targets
		// only when the host runs Mass.Lockstep.MoveTest after client sync.
		Enemy.SpeedMMPerSecond = Index < MovingTestEnemyCount
			? MovingTestSpeedMMPerSecond
			: 0;
		Enemy.TargetMM = Enemy.SpawnPositionMM;
		Enemy.bHasSpawnKey = true;
		Enemy.bRegisteredWithSimulation = false;

		Builder.CommitAndReprepare();
	}

	bHasSpawned = true;

	const int32 GridRows = (DefaultEnemyCount + GridWidth - 1) / GridWidth;

	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP SPAWN COMPLETE: Created=%d MovingTestEnemies=%d TestSpeed=%dmm/s TestDistance=%dmm NetMode=%d Grid=%dx%d Spacing=%.0fcm"),
		DefaultEnemyCount,
		MovingTestEnemyCount,
		MovingTestSpeedMMPerSecond,
		MovingTestDistanceMM,
		static_cast<int32>(World.GetNetMode()),
		GridWidth,
		GridRows,
		GridSpacingCentimeters);
}
