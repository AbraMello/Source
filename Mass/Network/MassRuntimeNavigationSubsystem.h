// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MassRuntimeNavigationSubsystem.generated.h"

/** Quantized result for one runtime-sampled navigation cell. */
USTRUCT()
struct MASS_API FMassRuntimeNavigationCell
{
	GENERATED_BODY()

	UPROPERTY()
	int32 GroundZMM = 0;

	UPROPERTY()
	bool bWalkable = false;
};

/**
 * Builds a coarse navigation grid from loaded static world geometry at runtime.
 * The server is the only authority that generates this data; clients must receive
 * the resulting cells from the network layer before using them for lockstep.
 */
UCLASS()
class MASS_API UMassRuntimeNavigationSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickable() const override;

	bool IsReady() const { return bReady; }
	bool InstallAuthoritativeGrid(int32 InWidth, int32 InHeight, int32 InCellSizeMM,
		const FIntVector& InOriginMM, const TArray<FMassRuntimeNavigationCell>& InCells);
	int32 GetGridWidth() const { return GridWidth; }
	int32 GetGridHeight() const { return GridHeight; }
	int32 GetCellSizeMM() const { return CellSizeMM; }
	const FVector& GetGridOrigin() const { return GridOrigin; }
	const TArray<FMassRuntimeNavigationCell>& GetCells() const { return Cells; }

	bool GetCell(int32 X, int32 Y, FMassRuntimeNavigationCell& OutCell) const;
	bool GetCellAtWorldPosition(const FIntVector& PositionMM,
		FMassRuntimeNavigationCell& OutCell, FIntPoint* OutCellCoordinates = nullptr) const;

private:
	void BeginRuntimeGeneration(UWorld& World);
	void ProcessGenerationBatch(UWorld& World);

	FBox WorldGeometryBounds = FBox(ForceInit);
	FVector GridOrigin = FVector::ZeroVector;
	TArray<FMassRuntimeNavigationCell> Cells;
	int32 GridWidth = 0;
	int32 GridHeight = 0;
	int32 CellSizeMM = 2000;
	int32 NextCellIndex = 0;
	bool bGenerationStarted = false;
	bool bReady = false;

	static constexpr int32 MaxGridCells = 65536;
	static constexpr int32 CellsPerFrame = 512;
	static constexpr int32 InitialCellSizeMM = 2000;
	static constexpr int32 AgentCapsuleRadiusCM = 35;
	static constexpr int32 AgentCapsuleHalfHeightCM = 85;
	static constexpr float MinimumWalkableNormalZ = 0.70710678f;
};
