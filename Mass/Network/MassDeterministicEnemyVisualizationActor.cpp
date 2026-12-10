// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicEnemyVisualizationActor.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "MassDeterministicSimulationSubsystem.h"
#include "UObject/ConstructorHelpers.h"

AMassDeterministicEnemyVisualizationActor::AMassDeterministicEnemyVisualizationActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	bReplicates = false;
	SetReplicateMovement(false);

	EnemyInstances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("EnemyInstances"));
	SetRootComponent(EnemyInstances);
	EnemyInstances->SetMobility(EComponentMobility::Movable);
	EnemyInstances->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	EnemyInstances->SetGenerateOverlapEvents(false);
	EnemyInstances->SetCanEverAffectNavigation(false);
	EnemyInstances->SetCastShadow(false);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(
		TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeMesh.Succeeded())
	{
		EnemyInstances->SetStaticMesh(CubeMesh.Object);
	}
}

void AMassDeterministicEnemyVisualizationActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	UpdateAccumulator += DeltaSeconds;
	if (UpdateAccumulator < 0.05)
	{
		return;
	}
	UpdateAccumulator = 0.0;

	if (!EnemyInstances || !EnemyInstances->GetStaticMesh())
	{
		return;
	}

	UWorld* World = GetWorld();
	UMassDeterministicSimulationSubsystem* Simulation =
		World ? World->GetSubsystem<UMassDeterministicSimulationSubsystem>() : nullptr;
	if (!Simulation)
	{
		return;
	}

	TArray<FMassDeterministicEnemyState> States;
	Simulation->CopyState(States);
	if (States.IsEmpty())
	{
		return;
	}

	if (InstanceNetworkIDs.Num() != States.Num())
	{
		RebuildInstances(States);
		return;
	}

	bool bAnyTransformChanged = false;
	for (int32 Index = 0; Index < States.Num(); ++Index)
	{
		const FMassDeterministicEnemyState& State = States[Index];
		if (InstanceNetworkIDs[Index] != State.NetworkID)
		{
			RebuildInstances(States);
			return;
		}

		if (LastPositionsMM[Index] == State.PositionMM)
		{
			continue;
		}

		const FVector Location(
			static_cast<double>(State.PositionMM.X) / 10.0,
			static_cast<double>(State.PositionMM.Y) / 10.0,
			static_cast<double>(State.PositionMM.Z) / 10.0 + 100.0);

		const FTransform InstanceTransform(FRotator::ZeroRotator, Location, FVector(1.0));
		EnemyInstances->UpdateInstanceTransform(Index, InstanceTransform, false, false, true);
		LastPositionsMM[Index] = State.PositionMM;
		bAnyTransformChanged = true;
	}

	if (bAnyTransformChanged)
	{
		EnemyInstances->MarkRenderStateDirty();
	}
}

void AMassDeterministicEnemyVisualizationActor::RebuildInstances(
	const TArray<FMassDeterministicEnemyState>& States)
{
	EnemyInstances->ClearInstances();
	InstanceNetworkIDs.Reset(States.Num());
	LastPositionsMM.Reset(States.Num());

	for (const FMassDeterministicEnemyState& State : States)
	{
		const FVector Location(
			static_cast<double>(State.PositionMM.X) / 10.0,
			static_cast<double>(State.PositionMM.Y) / 10.0,
			static_cast<double>(State.PositionMM.Z) / 10.0);

		const FVector VisibleLocation = Location + FVector(0.0, 0.0, 100.0);
		const FTransform InstanceTransform(FRotator::ZeroRotator, VisibleLocation, FVector(1.0));
		EnemyInstances->AddInstance(InstanceTransform);
		InstanceNetworkIDs.Add(State.NetworkID);
		LastPositionsMM.Add(State.PositionMM);
	}

	EnemyInstances->MarkRenderStateDirty();
	EnemyInstances->UpdateBounds();

	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP VISUALIZATION READY: Instances=%d Mesh=%s ActorLocation=%s FirstLocation=%s ComponentVisible=%d Bounds=%s"),
		States.Num(),
		*GetNameSafe(EnemyInstances->GetStaticMesh()),
		*GetActorLocation().ToString(),
		States.IsEmpty() ? TEXT("None") : *FVector(States[0].PositionMM.X / 10.0, States[0].PositionMM.Y / 10.0, States[0].PositionMM.Z / 10.0 + 100.0).ToString(),
		EnemyInstances->IsVisible() ? 1 : 0,
		*EnemyInstances->Bounds.GetBox().ToString());
}
