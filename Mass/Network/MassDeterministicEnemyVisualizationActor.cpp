// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicEnemyVisualizationActor.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr int32 ServerGroup = 0;
	constexpr int32 ClientGroup = 1;
	constexpr int32 NearGroup = 2;
	constexpr int32 IdleGroup = 3;
	constexpr int32 NearEnemyCount = 100;

	UInstancedStaticMeshComponent* GetGroupComponent(int32 Group,
		UInstancedStaticMeshComponent* Server, UInstancedStaticMeshComponent* Client,
		UInstancedStaticMeshComponent* Near, UInstancedStaticMeshComponent* Idle)
	{
		switch (Group)
		{
		case ServerGroup: return Server;
		case ClientGroup: return Client;
		case NearGroup: return Near;
		default: return Idle;
		}
	}
}

AMassDeterministicEnemyVisualizationActor::AMassDeterministicEnemyVisualizationActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	bReplicates = false;
	SetReplicateMovement(false);

	ServerEnemyInstances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("ServerCubeInstances"));
	SetRootComponent(ServerEnemyInstances);
	ClientEnemyInstances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("ClientCircleInstances"));
	ClientEnemyInstances->SetupAttachment(ServerEnemyInstances);
	NearEnemyInstances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("NearTriangleInstances"));
	NearEnemyInstances->SetupAttachment(ServerEnemyInstances);
	IdleEnemyInstances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("IdleTubeInstances"));
	IdleEnemyInstances->SetupAttachment(ServerEnemyInstances);

	const auto Configure = [](UInstancedStaticMeshComponent* Component)
	{
		Component->SetMobility(EComponentMobility::Movable);
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetGenerateOverlapEvents(false);
		Component->SetCanEverAffectNavigation(false);
		Component->SetCastShadow(false);
	};
	Configure(ServerEnemyInstances);
	Configure(ClientEnemyInstances);
	Configure(NearEnemyInstances);
	Configure(IdleEnemyInstances);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cone(TEXT("/Engine/BasicShapes/Cone.Cone"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	if (Cube.Succeeded()) ServerEnemyInstances->SetStaticMesh(Cube.Object);
	if (Sphere.Succeeded()) ClientEnemyInstances->SetStaticMesh(Sphere.Object);
	if (Cone.Succeeded()) NearEnemyInstances->SetStaticMesh(Cone.Object);
	if (Cylinder.Succeeded()) IdleEnemyInstances->SetStaticMesh(Cylinder.Object);

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> BaseMaterial(
		TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (BaseMaterial.Succeeded())
	{
		const auto SetColor = [this](TObjectPtr<UMaterialInstanceDynamic>& Material,
			UInstancedStaticMeshComponent* Component, const FLinearColor& Color)
		{
			Material = UMaterialInstanceDynamic::Create(BaseMaterial.Object, this);
			if (Material)
			{
				Material->SetVectorParameterValue(TEXT("Color"), Color);
				Component->SetMaterial(0, Material);
			}
		};
		SetColor(ServerMaterial, ServerEnemyInstances, FLinearColor(1.0f, 0.05f, 0.05f, 1.0f));
		SetColor(ClientMaterial, ClientEnemyInstances, FLinearColor(0.05f, 0.25f, 1.0f, 1.0f));
		SetColor(NearMaterial, NearEnemyInstances, FLinearColor(1.0f, 0.75f, 0.05f, 1.0f));
		SetColor(IdleMaterial, IdleEnemyInstances, FLinearColor(0.45f, 0.45f, 0.45f, 1.0f));
	}
}

void AMassDeterministicEnemyVisualizationActor::BuildGroups(
	const TArray<FMassDeterministicEnemyState>& States,
	UMassDeterministicSimulationSubsystem* Simulation, TArray<int32>& OutGroups) const
{
	OutGroups.SetNum(States.Num());
	TArray<TPair<int64, int32>> Distances;
	Distances.Reserve(States.Num());

	for (int32 Index = 0; Index < States.Num(); ++Index)
	{
		const int32 Target = Simulation->GetEnemyTargetPlayerIndex(States[Index].PositionMM);
		OutGroups[Index] = Target == 0 ? ServerGroup : Target == 1 ? ClientGroup : IdleGroup;
		const int64 Distance = Simulation->GetEnemyNearestPlayerDistanceSquared(States[Index].PositionMM);
		if (Distance != MAX_int64) Distances.Emplace(Distance, Index);
	}

	Distances.Sort([](const TPair<int64, int32>& A, const TPair<int64, int32>& B)
	{
		return A.Key == B.Key ? A.Value < B.Value : A.Key < B.Key;
	});

	const int32 Count = FMath::Min(NearEnemyCount, Distances.Num());
	for (int32 Index = 0; Index < Count; ++Index)
	{
		OutGroups[Distances[Index].Value] = NearGroup;
	}
}

void AMassDeterministicEnemyVisualizationActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!ServerEnemyInstances || !ClientEnemyInstances || !NearEnemyInstances || !IdleEnemyInstances ||
		!ServerEnemyInstances->GetStaticMesh() || !ClientEnemyInstances->GetStaticMesh() ||
		!NearEnemyInstances->GetStaticMesh() || !IdleEnemyInstances->GetStaticMesh()) return;

	UWorld* World = GetWorld();
	UMassDeterministicSimulationSubsystem* Simulation =
		World ? World->GetSubsystem<UMassDeterministicSimulationSubsystem>() : nullptr;
	if (!Simulation) return;

	const uint64 CurrentTick = Simulation->GetSimulationTick();
	if (CurrentTick != LastObservedSimulationTick)
	{
		LastObservedSimulationTick = CurrentTick;
		TimeSinceSimulationUpdate = 0.0;
	}
	else
	{
		TimeSinceSimulationUpdate += FMath::Max(0.0, static_cast<double>(DeltaSeconds));
	}

	TArray<FMassDeterministicEnemyState> States;
	Simulation->CopyState(States);
	TArray<int32> CurrentGroups;
	BuildGroups(States, Simulation, CurrentGroups);

	bool bRebuild = InstanceNetworkIDs.Num() != States.Num();
	if (!bRebuild)
	{
		for (int32 Index = 0; Index < States.Num(); ++Index)
		{
			if (InstanceNetworkIDs[Index] != States[Index].NetworkID)
			{
				bRebuild = true;
				break;
			}
		}
	}
	if (bRebuild)
	{
		RebuildInstances(States, CurrentGroups);
	}
	else
	{
		UpdateInstanceGroups(States, CurrentGroups);
	}

	constexpr double MaxExtrapolationSeconds =
		static_cast<double>(UMassDeterministicSimulationSubsystem::FixedStepMilliseconds) / 1000.0;
	const double ExtrapolationSeconds = FMath::Min(TimeSinceSimulationUpdate, MaxExtrapolationSeconds);

	for (int32 Index = 0; Index < States.Num(); ++Index)
	{
		const FMassDeterministicEnemyState& State = States[Index];
		const FVector Location(
			(static_cast<double>(State.PositionMM.X) + State.VelocityMMPerSecond.X * ExtrapolationSeconds) / 10.0,
			(static_cast<double>(State.PositionMM.Y) + State.VelocityMMPerSecond.Y * ExtrapolationSeconds) / 10.0,
			(static_cast<double>(State.PositionMM.Z) + State.VelocityMMPerSecond.Z * ExtrapolationSeconds) / 10.0 + 100.0);
		const FTransform Transform(FRotator::ZeroRotator, Location, FVector(1.0));
		GetGroupComponent(InstanceGroups[Index], ServerEnemyInstances, ClientEnemyInstances,
			NearEnemyInstances, IdleEnemyInstances)->UpdateInstanceTransform(
			GroupInstanceIndices[Index], Transform, false, false, false);
	}

	ServerEnemyInstances->MarkRenderStateDirty();
	ClientEnemyInstances->MarkRenderStateDirty();
	NearEnemyInstances->MarkRenderStateDirty();
	IdleEnemyInstances->MarkRenderStateDirty();
}

void AMassDeterministicEnemyVisualizationActor::UpdateInstanceGroups(
	const TArray<FMassDeterministicEnemyState>& States, const TArray<int32>& Groups)
{
	for (int32 StateIndex = 0; StateIndex < States.Num(); ++StateIndex)
	{
		const int32 OldGroup = InstanceGroups[StateIndex];
		const int32 NewGroup = Groups[StateIndex];
		if (OldGroup == NewGroup)
		{
			continue;
		}

		UInstancedStaticMeshComponent* OldComponent = GetGroupComponent(
			OldGroup, ServerEnemyInstances, ClientEnemyInstances, NearEnemyInstances, IdleEnemyInstances);
		TArray<int32>& OldGroupStates = GroupStateIndices[OldGroup];
		const int32 RemoveIndex = GroupInstanceIndices[StateIndex];
		const int32 LastInstanceIndex = OldGroupStates.Num() - 1;
		const int32 LastStateIndex = OldGroupStates[LastInstanceIndex];

		OldComponent->RemoveInstance(RemoveIndex);
		if (RemoveIndex != LastInstanceIndex)
		{
			OldGroupStates[RemoveIndex] = LastStateIndex;
			GroupInstanceIndices[LastStateIndex] = RemoveIndex;
		}
		OldGroupStates.RemoveAt(LastInstanceIndex, 1, EAllowShrinking::No);

		const FMassDeterministicEnemyState& State = States[StateIndex];
		const FVector Location(State.PositionMM.X / 10.0, State.PositionMM.Y / 10.0,
			State.PositionMM.Z / 10.0 + 100.0);
		const FTransform Transform(FRotator::ZeroRotator, Location, FVector(1.0));
		const int32 NewInstanceIndex = GetGroupComponent(
			NewGroup, ServerEnemyInstances, ClientEnemyInstances, NearEnemyInstances, IdleEnemyInstances)
			->AddInstance(Transform);

		GroupStateIndices[NewGroup].Add(StateIndex);
		GroupInstanceIndices[StateIndex] = NewInstanceIndex;
		InstanceGroups[StateIndex] = NewGroup;
	}
}

void AMassDeterministicEnemyVisualizationActor::RebuildInstances(
	const TArray<FMassDeterministicEnemyState>& States, const TArray<int32>& Groups)
{
	ServerEnemyInstances->ClearInstances();
	ClientEnemyInstances->ClearInstances();
	NearEnemyInstances->ClearInstances();
	IdleEnemyInstances->ClearInstances();
	InstanceNetworkIDs.Reset(States.Num());
	InstanceGroups.Reset(States.Num());
	GroupInstanceIndices.Reset(States.Num());
	for (TArray<int32>& GroupIndices : GroupStateIndices)
	{
		GroupIndices.Reset();
	}

	for (int32 Index = 0; Index < States.Num(); ++Index)
	{
		const FMassDeterministicEnemyState& State = States[Index];
		const int32 Group = Groups[Index];
		const FVector Location(State.PositionMM.X / 10.0, State.PositionMM.Y / 10.0,
			State.PositionMM.Z / 10.0 + 100.0);
		const FTransform Transform(FRotator::ZeroRotator, Location, FVector(1.0));
		const int32 InstanceIndex = GetGroupComponent(Group, ServerEnemyInstances, ClientEnemyInstances,
			NearEnemyInstances, IdleEnemyInstances)->AddInstance(Transform);
		InstanceNetworkIDs.Add(State.NetworkID);
		InstanceGroups.Add(Group);
		GroupInstanceIndices.Add(InstanceIndex);
		GroupStateIndices[Group].Add(Index);
	}

	ServerEnemyInstances->MarkRenderStateDirty();
	ClientEnemyInstances->MarkRenderStateDirty();
	NearEnemyInstances->MarkRenderStateDirty();
	IdleEnemyInstances->MarkRenderStateDirty();
	ServerEnemyInstances->UpdateBounds();
	ClientEnemyInstances->UpdateBounds();
	NearEnemyInstances->UpdateBounds();
	IdleEnemyInstances->UpdateBounds();

	UE_LOG(LogTemp, Display,
		TEXT("MASS LOCKSTEP VISUALIZATION READY: Total=%d ServerCubes=%d ClientSpheres=%d NearTriangles=%d IdleTubes=%d"),
		States.Num(), ServerEnemyInstances->GetInstanceCount(), ClientEnemyInstances->GetInstanceCount(),
		NearEnemyInstances->GetInstanceCount(), IdleEnemyInstances->GetInstanceCount());
}
