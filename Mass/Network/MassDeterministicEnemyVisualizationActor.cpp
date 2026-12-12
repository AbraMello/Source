// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicEnemyVisualizationActor.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "MassDeterministicSimulationSubsystem.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr int32 HostTargetGroup = 0;
	constexpr int32 ClientTargetGroup = 1;
	constexpr int32 UntargetedGroup = 2;

	UInstancedStaticMeshComponent* GetGroupComponent(
		const int32 Group,
		UInstancedStaticMeshComponent* HostComponent,
		UInstancedStaticMeshComponent* ClientComponent,
		UInstancedStaticMeshComponent* UntargetedComponent)
	{
		switch (Group)
		{
		case HostTargetGroup:
			return HostComponent;
		case ClientTargetGroup:
			return ClientComponent;
		default:
			return UntargetedComponent;
		}
	}
}

AMassDeterministicEnemyVisualizationActor::AMassDeterministicEnemyVisualizationActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	bReplicates = false;
	SetReplicateMovement(false);

	EnemyInstances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("HostCubeInstances"));
	SetRootComponent(EnemyInstances);

	ClientEnemyInstances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("ClientSphereInstances"));
	ClientEnemyInstances->SetupAttachment(EnemyInstances);

	UntargetedEnemyInstances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("UntargetedTriangleInstances"));
	UntargetedEnemyInstances->SetupAttachment(EnemyInstances);

	const auto ConfigureInstances = [](UInstancedStaticMeshComponent* Component)
	{
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(false);
		Component->SetCastShadow(false);
		Component->SetNumCustomDataFloats(0);
	};

	ConfigureInstances(EnemyInstances);
	ConfigureInstances(ClientEnemyInstances);
	ConfigureInstances(UntargetedEnemyInstances);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(
		TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeMesh.Succeeded())
	{
		EnemyInstances->SetStaticMesh(CubeMesh.Object);
	}

	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereMesh(
		TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	if (SphereMesh.Succeeded())
	{
		ClientEnemyInstances->SetStaticMesh(SphereMesh.Object);
	}

	static ConstructorHelpers::FObjectFinder<UStaticMesh> ConeMesh(
		TEXT("/Engine/BasicShapes/Cone.Cone"));
	if (ConeMesh.Succeeded())
	{
		UntargetedEnemyInstances->SetStaticMesh(ConeMesh.Object);
	}

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> BasicShapeMaterial(
		TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (BasicShapeMaterial.Succeeded())
	{
		HostMaterial = UMaterialInstanceDynamic::Create(BasicShapeMaterial.Object, this);
		ClientMaterial = UMaterialInstanceDynamic::Create(BasicShapeMaterial.Object, this);
		UntargetedMaterial = UMaterialInstanceDynamic::Create(BasicShapeMaterial.Object, this);

		if (HostMaterial)
		{
			HostMaterial->SetVectorParameterValue(TEXT("Color"), FLinearColor(1.0f, 0.05f, 0.05f, 1.0f));
			EnemyInstances->SetMaterial(0, HostMaterial);
		}
		if (ClientMaterial)
		{
			ClientMaterial->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.05f, 0.25f, 1.0f, 1.0f));
			ClientEnemyInstances->SetMaterial(0, ClientMaterial);
		}
		if (UntargetedMaterial)
		{
			UntargetedMaterial->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.05f, 1.0f, 0.15f, 1.0f));
			UntargetedEnemyInstances->SetMaterial(0, UntargetedMaterial);
		}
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

	if (!EnemyInstances || !ClientEnemyInstances || !UntargetedEnemyInstances ||
		!EnemyInstances->GetStaticMesh() || !ClientEnemyInstances->GetStaticMesh() ||
		!UntargetedEnemyInstances->GetStaticMesh())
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
		if (InstanceNetworkIDs.Num() > 0)
		{
			RebuildInstances(States);
		}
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

		const int32 TargetPlayerIndex = Simulation->GetEnemyTargetPlayerIndex(State.PositionMM);
		const int32 CurrentGroup = TargetPlayerIndex == 0
			? HostTargetGroup
			: TargetPlayerIndex == 1
				? ClientTargetGroup
				: UntargetedGroup;

		if (InstanceGroups[Index] != CurrentGroup)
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
		UInstancedStaticMeshComponent* GroupComponent = GetGroupComponent(
			CurrentGroup, EnemyInstances, ClientEnemyInstances, UntargetedEnemyInstances);
		GroupComponent->UpdateInstanceTransform(
			GroupInstanceIndices[Index], InstanceTransform, false, false, true);

		LastPositionsMM[Index] = State.PositionMM;
		bAnyTransformChanged = true;
	}

	if (bAnyTransformChanged)
	{
		EnemyInstances->MarkRenderStateDirty();
		ClientEnemyInstances->MarkRenderStateDirty();
		UntargetedEnemyInstances->MarkRenderStateDirty();
	}
}

void AMassDeterministicEnemyVisualizationActor::RebuildInstances(
	const TArray<FMassDeterministicEnemyState>& States)
{
	EnemyInstances->ClearInstances();
	ClientEnemyInstances->ClearInstances();
	UntargetedEnemyInstances->ClearInstances();

	InstanceNetworkIDs.Reset(States.Num());
	LastPositionsMM.Reset(States.Num());
	InstanceGroups.Reset(States.Num());
	GroupInstanceIndices.Reset(States.Num());

	UMassDeterministicSimulationSubsystem* Simulation = GetWorld()
		? GetWorld()->GetSubsystem<UMassDeterministicSimulationSubsystem>()
		: nullptr;

	for (const FMassDeterministicEnemyState& State : States)
	{
		const int32 TargetPlayerIndex = Simulation
			? Simulation->GetEnemyTargetPlayerIndex(State.PositionMM)
			: INDEX_NONE;

		const int32 Group = TargetPlayerIndex == 0
			? HostTargetGroup
			: TargetPlayerIndex == 1
				? ClientTargetGroup
				: UntargetedGroup;

		const FVector Location(
			static_cast<double>(State.PositionMM.X) / 10.0,
			static_cast<double>(State.PositionMM.Y) / 10.0,
			static_cast<double>(State.PositionMM.Z) / 10.0 + 100.0);

		const FTransform InstanceTransform(FRotator::ZeroRotator, Location, FVector(1.0));
		UInstancedStaticMeshComponent* GroupComponent = GetGroupComponent(
			Group, EnemyInstances, ClientEnemyInstances, UntargetedEnemyInstances);
		const int32 GroupInstanceIndex = GroupComponent->AddInstance(InstanceTransform);

		InstanceNetworkIDs.Add(State.NetworkID);
		LastPositionsMM.Add(State.PositionMM);
		InstanceGroups.Add(Group);
		GroupInstanceIndices.Add(GroupInstanceIndex);
	}

	EnemyInstances->MarkRenderStateDirty();
	ClientEnemyInstances->MarkRenderStateDirty();
	UntargetedEnemyInstances->MarkRenderStateDirty();
	EnemyInstances->UpdateBounds();
	ClientEnemyInstances->UpdateBounds();
	UntargetedEnemyInstances->UpdateBounds();

	if (States.IsEmpty())
	{
		return;
	}

	FIntVector MinPosition = States[0].PositionMM;
	FIntVector MaxPosition = States[0].PositionMM;
	TSet<FIntVector> UniquePositions;
	UniquePositions.Reserve(States.Num());
	for (const FMassDeterministicEnemyState& State : States)
	{
		MinPosition.X = FMath::Min(MinPosition.X, State.PositionMM.X);
		MinPosition.Y = FMath::Min(MinPosition.Y, State.PositionMM.Y);
		MinPosition.Z = FMath::Min(MinPosition.Z, State.PositionMM.Z);
		MaxPosition.X = FMath::Max(MaxPosition.X, State.PositionMM.X);
		MaxPosition.Y = FMath::Max(MaxPosition.Y, State.PositionMM.Y);
		MaxPosition.Z = FMath::Max(MaxPosition.Z, State.PositionMM.Z);
		UniquePositions.Add(State.PositionMM);
	}

	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP VISUALIZATION READY: Instances=%d Cubes=%d Spheres=%d Triangles=%d UniquePositions=%d MinMM=%s MaxMM=%s FirstMM=%s MiddleMM=%s LastMM=%s ActorLocation=%s"),
		States.Num(),
		EnemyInstances->GetInstanceCount(),
		ClientEnemyInstances->GetInstanceCount(),
		UntargetedEnemyInstances->GetInstanceCount(),
		UniquePositions.Num(),
		*MinPosition.ToString(),
		*MaxPosition.ToString(),
		*States[0].PositionMM.ToString(),
		*States[States.Num() / 2].PositionMM.ToString(),
		*States.Last().PositionMM.ToString(),
		*GetActorLocation().ToString());
}
