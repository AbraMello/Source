// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassRuntimeNavigationSubsystem.h"

#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Stats/Stats.h"

void UMassRuntimeNavigationSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	if (!InWorld.IsGameWorld())
	{
		return;
	}

	// A client must never build its own copy: differences in loaded geometry,
	// collision cooking, or streaming state could break deterministic lockstep.
	if (InWorld.GetNetMode() == NM_Client)
	{
		UE_LOG(LogTemp, Display,
			TEXT("MASS NAVIGATION: Client waiting for authoritative runtime grid data."));
		return;
	}

	BeginRuntimeGeneration(InWorld);
}

void UMassRuntimeNavigationSubsystem::BeginRuntimeGeneration(UWorld& World)
{
	if (bGenerationStarted)
	{
		return;
	}
	bGenerationStarted = true;

	WorldGeometryBounds = FBox(ForceInit);
	int32 StaticCollisionComponents = 0;

	for (TActorIterator<AActor> ActorIt(&World); ActorIt; ++ActorIt)
	{
		AActor* Actor = *ActorIt;
		if (!IsValid(Actor))
		{
			continue;
		}

		TInlineComponentArray<UPrimitiveComponent*> Components;
		Actor->GetComponents(Components);
		for (UPrimitiveComponent* Component : Components)
		{
			if (!IsValid(Component) ||
				Component->Mobility != EComponentMobility::Static ||
				Component->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
			{
				continue;
			}

			const FBox ComponentBounds = Component->Bounds.GetBox();
			if (!ComponentBounds.IsValid)
			{
				continue;
			}

			WorldGeometryBounds += ComponentBounds;
			++StaticCollisionComponents;
		}
	}

	if (!WorldGeometryBounds.IsValid || StaticCollisionComponents == 0)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("MASS NAVIGATION: No loaded static collision geometry found; runtime grid was not generated."));
		return;
	}

	CellSizeMM = InitialCellSizeMM;
	const double WidthCM = FMath::Max(1.0, static_cast<double>(WorldGeometryBounds.Max.X - WorldGeometryBounds.Min.X));
	const double HeightCM = FMath::Max(1.0, static_cast<double>(WorldGeometryBounds.Max.Y - WorldGeometryBounds.Min.Y));

	auto CalculateDimensions = [this, WidthCM, HeightCM](int32 InCellSizeMM)
	{
		const double CellSizeCM = static_cast<double>(InCellSizeMM) / 10.0;
		GridWidth = FMath::Max(1, FMath::CeilToInt(WidthCM / CellSizeCM));
		GridHeight = FMath::Max(1, FMath::CeilToInt(HeightCM / CellSizeCM));
	};

	CalculateDimensions(CellSizeMM);
	while (static_cast<int64>(GridWidth) * GridHeight > MaxGridCells &&
		CellSizeMM < MAX_int32 / 2)
	{
		CellSizeMM *= 2;
		CalculateDimensions(CellSizeMM);
	}

	const int64 TotalCells = static_cast<int64>(GridWidth) * GridHeight;
	if (TotalCells <= 0 || TotalCells > MaxGridCells)
	{
		UE_LOG(LogTemp, Error,
			TEXT("MASS NAVIGATION: Could not fit detected world bounds into the grid cell budget."));
		return;
	}

	GridOrigin = FVector(WorldGeometryBounds.Min.X, WorldGeometryBounds.Min.Y, WorldGeometryBounds.Min.Z);
	Cells.Reset(static_cast<int32>(TotalCells));
	Cells.AddDefaulted(static_cast<int32>(TotalCells));
	NextCellIndex = 0;

	UE_LOG(LogTemp, Display,
		TEXT("MASS NAVIGATION: Runtime generation started. StaticComponents=%d BoundsMin=%s BoundsMax=%s Grid=%dx%d CellSize=%dcm Cells=%lld"),
		StaticCollisionComponents,
		*WorldGeometryBounds.Min.ToString(),
		*WorldGeometryBounds.Max.ToString(),
		GridWidth,
		GridHeight,
		CellSizeMM / 10,
		TotalCells);
}

void UMassRuntimeNavigationSubsystem::Tick(float DeltaTime)
{
	if (bReady || !bGenerationStarted || Cells.IsEmpty())
	{
		return;
	}

	UWorld* World = GetWorld();
	if (!World || World->GetNetMode() == NM_Client)
	{
		return;
	}

	ProcessGenerationBatch(*World);
}

void UMassRuntimeNavigationSubsystem::ProcessGenerationBatch(UWorld& World)
{
	const int32 TotalCells = Cells.Num();
	const int32 EndIndex = FMath::Min(NextCellIndex + CellsPerFrame, TotalCells);

	FCollisionQueryParams TraceParams(SCENE_QUERY_STAT(MassRuntimeNavigation), false);
	TraceParams.bReturnPhysicalMaterial = false;

	const float CellSizeCM = static_cast<float>(CellSizeMM) / 10.0f;
	const float TraceTopZ = WorldGeometryBounds.Max.Z + 1000.0f;
	const float TraceBottomZ = WorldGeometryBounds.Min.Z - 1000.0f;

	for (; NextCellIndex < EndIndex; ++NextCellIndex)
	{
		const int32 CellX = NextCellIndex % GridWidth;
		const int32 CellY = NextCellIndex / GridWidth;

		const float SampleX = static_cast<float>(GridOrigin.X) + (CellX + 0.5f) * CellSizeCM;
		const float SampleY = static_cast<float>(GridOrigin.Y) + (CellY + 0.5f) * CellSizeCM;
		const FVector TraceStart(SampleX, SampleY, TraceTopZ);
		const FVector TraceEnd(SampleX, SampleY, TraceBottomZ);

		FHitResult GroundHit;
		if (!World.LineTraceSingleByChannel(
			GroundHit, TraceStart, TraceEnd, ECC_WorldStatic, TraceParams))
		{
			continue;
		}

		if (GroundHit.ImpactNormal.Z < MinimumWalkableNormalZ)
		{
			continue;
		}

		// Leave a small gap above the floor so the ground itself does not count
		// as an obstruction. Static walls and solid props still block the test.
		const FVector CapsuleCenter =
			GroundHit.ImpactPoint + FVector(0.0f, 0.0f, AgentCapsuleHalfHeightCM + 5.0f);
		const FCollisionShape AgentShape = FCollisionShape::MakeCapsule(
			static_cast<float>(AgentCapsuleRadiusCM),
			static_cast<float>(AgentCapsuleHalfHeightCM));

		if (World.OverlapBlockingTestByChannel(
			CapsuleCenter, FQuat::Identity, ECC_WorldStatic, AgentShape, TraceParams))
		{
			continue;
		}

		FMassRuntimeNavigationCell& Cell = Cells[NextCellIndex];
		Cell.GroundZMM = FMath::RoundToInt(GroundHit.ImpactPoint.Z * 10.0f);
		Cell.bWalkable = true;
	}

	if (NextCellIndex >= TotalCells)
	{
		bReady = true;
		int32 WalkableCells = 0;
		for (const FMassRuntimeNavigationCell& Cell : Cells)
		{
			WalkableCells += Cell.bWalkable ? 1 : 0;
		}

		UE_LOG(LogTemp, Display,
			TEXT("MASS NAVIGATION: Runtime grid generation complete. Grid=%dx%d Cells=%d Walkable=%d Blocked=%d CellSize=%dcm. Grid generation finished on the authority."),
			GridWidth,
			GridHeight,
			TotalCells,
			WalkableCells,
			TotalCells - WalkableCells,
			CellSizeMM / 10);
	}
}

bool UMassRuntimeNavigationSubsystem::InstallAuthoritativeGrid(
	int32 InWidth,
	int32 InHeight,
	int32 InCellSizeMM,
	const FIntVector& InOriginMM,
	const TArray<FMassRuntimeNavigationCell>& InCells)
{
	const int64 ExpectedCellCount = static_cast<int64>(InWidth) * static_cast<int64>(InHeight);

	if (InWidth <= 0 || InHeight <= 0 ||
		InCellSizeMM <= 0 ||
		ExpectedCellCount <= 0 ||
		ExpectedCellCount > MaxGridCells ||
		InCells.Num() != ExpectedCellCount)
	{
		UE_LOG(LogTemp, Error,
			TEXT("MASS NAVIGATION: Rejected authoritative grid. Width=%d Height=%d CellSizeMM=%d Cells=%d."),
			InWidth, InHeight, InCellSizeMM, InCells.Num());
		return false;
	}

	// Clients install the exact server-generated cells. Convert the transmitted
	// millimeter origin back to Unreal centimeters without resampling the world.
	GridWidth = InWidth;
	GridHeight = InHeight;
	CellSizeMM = InCellSizeMM;
	GridOrigin = FVector(
		static_cast<double>(InOriginMM.X) / 10.0,
		static_cast<double>(InOriginMM.Y) / 10.0,
		static_cast<double>(InOriginMM.Z) / 10.0);
	Cells = InCells;
	NextCellIndex = Cells.Num();
	bGenerationStarted = true;
	bReady = true;

	int32 WalkableCells = 0;
	for (const FMassRuntimeNavigationCell& Cell : Cells)
	{
		WalkableCells += Cell.bWalkable ? 1 : 0;
	}

	UE_LOG(LogTemp, Display,
		TEXT("MASS NAVIGATION: Authoritative grid installed. Grid=%dx%d Cells=%d Walkable=%d Blocked=%d CellSize=%dcm."),
		GridWidth,
		GridHeight,
		Cells.Num(),
		WalkableCells,
		Cells.Num() - WalkableCells,
		CellSizeMM / 10);

	return true;
}

bool UMassRuntimeNavigationSubsystem::GetCell(
	int32 X, int32 Y, FMassRuntimeNavigationCell& OutCell) const
{
	if (!bReady || X < 0 || Y < 0 || X >= GridWidth || Y >= GridHeight)
	{
		return false;
	}

	const int32 Index = Y * GridWidth + X;
	if (!Cells.IsValidIndex(Index))
	{
		return false;
	}

	OutCell = Cells[Index];
	return true;
}

bool UMassRuntimeNavigationSubsystem::GetCellAtWorldPosition(
	const FIntVector& PositionMM,
	FMassRuntimeNavigationCell& OutCell,
	FIntPoint* OutCellCoordinates) const
{
	if (!bReady || CellSizeMM <= 0)
	{
		return false;
	}

	const double WorldX = static_cast<double>(PositionMM.X) / 10.0;
	const double WorldY = static_cast<double>(PositionMM.Y) / 10.0;
	const int32 CellX = FMath::FloorToInt((WorldX - GridOrigin.X) / (static_cast<double>(CellSizeMM) / 10.0));
	const int32 CellY = FMath::FloorToInt((WorldY - GridOrigin.Y) / (static_cast<double>(CellSizeMM) / 10.0));

	if (!GetCell(CellX, CellY, OutCell))
	{
		return false;
	}

	if (OutCellCoordinates)
	{
		*OutCellCoordinates = FIntPoint(CellX, CellY);
	}
	return true;
}

TStatId UMassRuntimeNavigationSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMassRuntimeNavigationSubsystem, STATGROUP_Tickables);
}

bool UMassRuntimeNavigationSubsystem::IsTickable() const
{
	const UWorld* World = GetWorld();
	return World && World->IsGameWorld() && !bReady;
}
