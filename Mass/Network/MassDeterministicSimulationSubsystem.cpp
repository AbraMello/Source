// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicSimulationSubsystem.h"

#include "Stats/Stats.h"
#include "Engine/World.h"
#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"

namespace
{
	constexpr int32 HordeSeparationRadiusMM = 2500;
	constexpr int32 HordeBoidsNeighborRadiusMM = 5000;
	constexpr int32 HordeSpatialCellSizeMM = 5000;
	constexpr int32 HordePlayerExclusionRadiusMM = 5000;

	using FHordeSpatialGrid = TMap<FIntPoint, TArray<int32>>;

	FIntPoint GetHordeSpatialCell(const FIntVector& Position)
	{
		return FIntPoint(
			FMath::FloorToInt(static_cast<double>(Position.X) / HordeSpatialCellSizeMM),
			FMath::FloorToInt(static_cast<double>(Position.Y) / HordeSpatialCellSizeMM));
	}

	void BuildHordeSpatialGrid(
		const TArray<FIntVector>& Positions,
		FHordeSpatialGrid& OutGrid)
	{
		OutGrid.Reset();
		for (int32 Index = 0; Index < Positions.Num(); ++Index)
		{
			OutGrid.FindOrAdd(GetHordeSpatialCell(Positions[Index])).Add(Index);
		}
	}

	uint64 IntegerSquareRoot(uint64 Value)
	{
		uint64 Result = 0;
		uint64 Bit = uint64(1) << 62;
		while (Bit > Value) Bit >>= 2;
		while (Bit != 0)
		{
			if (Value >= Result + Bit)
			{
				Value -= Result + Bit;
				Result = (Result >> 1) + Bit;
			}
			else
			{
				Result >>= 1;
			}
			Bit >>= 2;
		}
		return Result;
	}

	uint64 HashUInt32(uint64 Hash, uint32 Value)
	{
		for (int32 ByteIndex = 0; ByteIndex < 4; ++ByteIndex)
		{
			Hash ^= static_cast<uint8>((Value >> (ByteIndex * 8)) & 0xff);
			Hash *= 1099511628211ull;
		}
		return Hash;
	}

	uint64 HashInt32(uint64 Hash, int32 Value)
	{
		return HashUInt32(Hash, static_cast<uint32>(Value));
	}
}

void UMassDeterministicSimulationSubsystem::Tick(float DeltaTime)
{
	if (bWaitingForInitialSnapshot || bSimulationPaused)
	{
		return;
	}

	if (bUseAuthoritativeClock)
	{
		// Never let clients free-run. They only execute ticks acknowledged by the server.
		const UWorld* World = GetWorld();
		const bool bClientHasAllCommands =
			!World || World->GetNetMode() != NM_Client ||
			ReceivedCommandSequence >= RequiredCommandSequence;

		while (SimulationTick < AuthoritativeTick && bClientHasAllCommands)
		{
			SimulateOneTick();
		}
		return;
	}

	// A client must wait for the replicated server clock; it must never free-run
	// while waiting for the network anchor or its first replication update.
	if (const UWorld* World = GetWorld())
	{
		if (World->GetNetMode() == NM_Client)
		{
			return;
		}
	}

	// Standalone fallback: use a local fixed clock when no network anchor exists.
	if (DeltaTime <= 0.0f)
	{
		return;
	}

	AccumulatedTimeSeconds += static_cast<double>(DeltaTime);
	constexpr double FixedStepSeconds = static_cast<double>(FixedStepMilliseconds) / 1000.0;
	while (AccumulatedTimeSeconds >= FixedStepSeconds)
	{
		SimulateOneTick();
		AccumulatedTimeSeconds -= FixedStepSeconds;
	}
}

TStatId UMassDeterministicSimulationSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMassDeterministicSimulationSubsystem, STATGROUP_Tickables);
}

bool UMassDeterministicSimulationSubsystem::IsTickable() const
{
	const UWorld* World = GetWorld();
	return World && World->IsGameWorld();
}

uint32 UMassDeterministicSimulationSubsystem::AllocateNetworkID()
{
	if (NextNetworkID == 0 || NextNetworkID == MAX_uint32)
	{
		UE_LOG(LogTemp, Fatal, TEXT("MASS LOCKSTEP: NetworkID space exhausted"));
		return 0;
	}
	return NextNetworkID++;
}

bool UMassDeterministicSimulationSubsystem::RegisterEnemy(uint32 NetworkID, const FIntVector& InitialPositionMM, const FIntVector& TargetMM, int32 SpeedMMPerSecond)
{
	if (NetworkID == 0) return false;

	NextNetworkID = FMath::Max(NextNetworkID, NetworkID + 1);
	const int32 ExistingIndex = FindEnemyIndex(NetworkID);
	if (ExistingIndex != INDEX_NONE)
	{
		FMassDeterministicEnemyState& Existing = Enemies[ExistingIndex];
		Existing.PositionMM = InitialPositionMM;
		Existing.TargetMM = TargetMM;
		Existing.SpeedMMPerSecond = FMath::Max(0, SpeedMMPerSecond);
		Existing.VelocityMMPerSecond = FIntVector::ZeroValue;
		return true;
	}

	FMassDeterministicEnemyState& NewEnemy = Enemies.AddDefaulted_GetRef();
	NewEnemy.NetworkID = NetworkID;
	NewEnemy.PositionMM = InitialPositionMM;
	NewEnemy.TargetMM = TargetMM;
	NewEnemy.SpeedMMPerSecond = FMath::Max(0, SpeedMMPerSecond);
	NewEnemy.VelocityMMPerSecond = FIntVector::ZeroValue;
	SortEnemies();
	return true;
}

void UMassDeterministicSimulationSubsystem::RegisterEnemies(
	const TArray<FMassDeterministicEnemyState>& NewEnemies)
{
	if (NewEnemies.IsEmpty())
	{
		return;
	}

	TArray<FMassDeterministicEnemyState> Additions;
	Additions.Reserve(NewEnemies.Num());
	TSet<uint32> AddedIDs;
	AddedIDs.Reserve(NewEnemies.Num());

	// Existing data remains sorted throughout this pass, so binary lookup is valid.
	for (const FMassDeterministicEnemyState& NewEnemy : NewEnemies)
	{
		if (NewEnemy.NetworkID == 0)
		{
			continue;
		}

		NextNetworkID = FMath::Max(NextNetworkID, NewEnemy.NetworkID + 1);
		const int32 ExistingIndex = FindEnemyIndex(NewEnemy.NetworkID);
		if (ExistingIndex != INDEX_NONE)
		{
			Enemies[ExistingIndex] = NewEnemy;
		}
		else if (!AddedIDs.Contains(NewEnemy.NetworkID))
		{
			AddedIDs.Add(NewEnemy.NetworkID);
			Additions.Add(NewEnemy);
		}
	}

	if (!Additions.IsEmpty())
	{
		Enemies.Append(Additions);
		SortEnemies();
	}
}

int64 UMassDeterministicSimulationSubsystem::GetEnemyNearestPlayerDistanceSquared(
	const FIntVector& EnemyPositionMM) const
{
	int64 ClosestDistanceSquared = MAX_int64;
	if (bHasPrimaryPlayerPosition)
	{
		const int64 DeltaX = static_cast<int64>(EnemyPositionMM.X) - PrimaryPlayerPositionMM.X;
		const int64 DeltaY = static_cast<int64>(EnemyPositionMM.Y) - PrimaryPlayerPositionMM.Y;
		ClosestDistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
	}
	if (bHasSecondaryPlayerPosition)
	{
		const int64 DeltaX = static_cast<int64>(EnemyPositionMM.X) - SecondaryPlayerPositionMM.X;
		const int64 DeltaY = static_cast<int64>(EnemyPositionMM.Y) - SecondaryPlayerPositionMM.Y;
		const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
		ClosestDistanceSquared = FMath::Min(ClosestDistanceSquared, DistanceSquared);
	}
	return ClosestDistanceSquared;
}

bool UMassDeterministicSimulationSubsystem::FindNetworkIDForSpawnKey(
	const FIntVector& SpawnPositionMM, const TSet<uint32>& ClaimedIDs,
	uint32& OutNetworkID) const
{
	for (const FMassDeterministicEnemyState& Enemy : Enemies)
	{
		if (!ClaimedIDs.Contains(Enemy.NetworkID) &&
			Enemy.SpawnPositionMM == SpawnPositionMM)
		{
			OutNetworkID = Enemy.NetworkID;
			return true;
		}
	}
	return false;
}

bool UMassDeterministicSimulationSubsystem::SetEnemyTarget(uint32 NetworkID, const FIntVector& NewTargetMM)
{
	const int32 Index = FindEnemyIndex(NetworkID);
	if (Index == INDEX_NONE) return false;
	Enemies[Index].TargetMM = NewTargetMM;
	return true;
}

bool UMassDeterministicSimulationSubsystem::UnregisterEnemy(uint32 NetworkID)
{
	const int32 Index = FindEnemyIndex(NetworkID);
	if (Index == INDEX_NONE) return false;
	Enemies.RemoveAt(Index, 1, EAllowShrinking::No);
	return true;
}

bool UMassDeterministicSimulationSubsystem::GetEnemyPosition(uint32 NetworkID, FIntVector& OutPositionMM) const
{
	const int32 Index = FindEnemyIndex(NetworkID);
	if (Index == INDEX_NONE) return false;
	OutPositionMM = Enemies[Index].PositionMM;
	return true;
}

int32 UMassDeterministicSimulationSubsystem::GetEnemyTargetPlayerIndex(
	const FIntVector& EnemyPositionMM) const
{
	if (!bHasPrimaryPlayerPosition && !bHasSecondaryPlayerPosition)
	{
		return INDEX_NONE;
	}

	int32 ClosestPlayerIndex = INDEX_NONE;
	int64 ClosestDistanceSquared = MAX_int64;

	if (bHasPrimaryPlayerPosition)
	{
		const int64 DeltaX = static_cast<int64>(EnemyPositionMM.X) - PrimaryPlayerPositionMM.X;
		const int64 DeltaY = static_cast<int64>(EnemyPositionMM.Y) - PrimaryPlayerPositionMM.Y;
		ClosestDistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
		ClosestPlayerIndex = 0;
	}

	if (bHasSecondaryPlayerPosition)
	{
		const int64 DeltaX = static_cast<int64>(EnemyPositionMM.X) - SecondaryPlayerPositionMM.X;
		const int64 DeltaY = static_cast<int64>(EnemyPositionMM.Y) - SecondaryPlayerPositionMM.Y;
		const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
		if (DistanceSquared < ClosestDistanceSquared)
		{
			ClosestDistanceSquared = DistanceSquared;
			ClosestPlayerIndex = 1;
		}
	}

	return ClosestPlayerIndex;
}

void UMassDeterministicSimulationSubsystem::SimulateOneTick()
{
	if (bSimulationPaused || bWaitingForInitialSnapshot)
	{
		return;
	}

	const uint64 NextTick = SimulationTick + 1;
	for (int32 CommandIndex = 0; CommandIndex < PendingCommands.Num();)
	{
		const FMassDeterministicTargetCommand& Command = PendingCommands[CommandIndex];
		if (Command.ExecuteTick > static_cast<int64>(NextTick))
		{
			break;
		}

		const int32 EnemyIndex = FindEnemyIndex(Command.NetworkID);
		if (Command.NetworkID == 0)
		{
			// Keep both replicated player positions. Each enemy chases the nearer
			// player while outside the safety radius and avoids players up close.
			PrimaryPlayerPositionMM = Command.TargetMM;
			bHasPrimaryPlayerPosition = true;
			bHasSecondaryPlayerPosition = Command.bUseSecondaryTarget;
			if (Command.bUseSecondaryTarget)
			{
				SecondaryPlayerPositionMM = Command.SecondaryTargetMM;
			}
		}
		else if (EnemyIndex != INDEX_NONE)
		{
			Enemies[EnemyIndex].TargetMM = Command.TargetMM;
		}
		PendingCommands.RemoveAt(CommandIndex, 1, EAllowShrinking::No);
	}

	// Build a deterministic 2D spatial hash. Each agent only inspects its
	// neighboring cells instead of comparing against all 9,950 other agents.
	TArray<FIntVector> CurrentPositions;
	TArray<FIntVector> CurrentVelocities;
	TArray<FIntVector> NextPositions;
	CurrentPositions.Reserve(Enemies.Num());
	CurrentVelocities.Reserve(Enemies.Num());
	NextPositions.Reserve(Enemies.Num());
	for (const FMassDeterministicEnemyState& Enemy : Enemies)
	{
		CurrentPositions.Add(Enemy.PositionMM);
		CurrentVelocities.Add(Enemy.VelocityMMPerSecond);
		NextPositions.Add(Enemy.PositionMM);
	}

	FHordeSpatialGrid SpatialGrid;
	BuildHordeSpatialGrid(CurrentPositions, SpatialGrid);

	const int64 SeparationRadiusSquared =
		static_cast<int64>(HordeSeparationRadiusMM) * HordeSeparationRadiusMM;
	const int64 NeighborRadiusSquared =
		static_cast<int64>(HordeBoidsNeighborRadiusMM) * HordeBoidsNeighborRadiusMM;

	UWorld* World = GetWorld();
	FCollisionQueryParams EnvironmentQueryParams(SCENE_QUERY_STAT(MassLockstepEnvironment), false);
	constexpr double MillimetersPerCentimeter = 10.0;
	constexpr double GroundTraceAboveCentimeters = 300.0;
	constexpr double GroundTraceBelowCentimeters = 1000.0;
	constexpr double WallSweepRadiusCentimeters = 30.0;
	constexpr double WallSweepCenterHeightCentimeters = 50.0;
	constexpr float MinimumWalkableGroundNormalZ = 0.5f;

	// Deterministic Boids: nearest-player seeking, close-range avoidance,
	// separation, alignment and cohesion.
	// All calculations use integer millimeters and stable NetworkID iteration order.
	for (int32 Index = 0; Index < Enemies.Num(); ++Index)
	{
		FMassDeterministicEnemyState& Enemy = Enemies[Index];
		if (Enemy.SpeedMMPerSecond <= 0)
		{
			Enemy.VelocityMMPerSecond = FIntVector::ZeroValue;
			continue;
		}

		const FIntVector Position = CurrentPositions[Index];

		// Chase the nearest player outside 5m. Inside 5m, steer away.
		// The hard exclusion boundary below also protects against overshoot.
		int64 AvoidanceX = 0;
		int64 AvoidanceY = 0;
		int64 SeekX = 0;
		int64 SeekY = 0;
		int64 ClosestPlayerDeltaX = 0;
		int64 ClosestPlayerDeltaY = 0;
		int64 ClosestPlayerDistanceSquared = MAX_int64;
		if (bHasPrimaryPlayerPosition)
		{
			const int64 DeltaX = static_cast<int64>(Position.X) - PrimaryPlayerPositionMM.X;
			const int64 DeltaY = static_cast<int64>(Position.Y) - PrimaryPlayerPositionMM.Y;
			const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
			if (DistanceSquared < ClosestPlayerDistanceSquared)
			{
				ClosestPlayerDistanceSquared = DistanceSquared;
				ClosestPlayerDeltaX = DeltaX;
				ClosestPlayerDeltaY = DeltaY;
			}
		}
		if (bHasSecondaryPlayerPosition)
		{
			const int64 DeltaX = static_cast<int64>(Position.X) - SecondaryPlayerPositionMM.X;
			const int64 DeltaY = static_cast<int64>(Position.Y) - SecondaryPlayerPositionMM.Y;
			const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
			if (DistanceSquared < ClosestPlayerDistanceSquared)
			{
				ClosestPlayerDistanceSquared = DistanceSquared;
				ClosestPlayerDeltaX = DeltaX;
				ClosestPlayerDeltaY = DeltaY;
			}
		}
		if (ClosestPlayerDistanceSquared != MAX_int64)
		{
			const uint64 Distance = IntegerSquareRoot(static_cast<uint64>(ClosestPlayerDistanceSquared));
			if (Distance > 0)
			{
				const int64 DirectionX = (ClosestPlayerDeltaX * 1000) / static_cast<int64>(Distance);
				const int64 DirectionY = (ClosestPlayerDeltaY * 1000) / static_cast<int64>(Distance);
				// Blend chase and avoidance smoothly across a 2m band around 5m.
				// This prevents the desired direction flipping abruptly at the boundary.
				const int64 DistanceFromBoundary = FMath::Abs(
					static_cast<int64>(Distance) - HordePlayerExclusionRadiusMM);
				const int64 PlayerSteeringStrength = FMath::Clamp<int64>(
					DistanceFromBoundary / 2, 0, 1000);
				if (Distance >= HordePlayerExclusionRadiusMM)
				{
					SeekX = (-DirectionX * PlayerSteeringStrength) / 1000;
					SeekY = (-DirectionY * PlayerSteeringStrength) / 1000;
				}
				else
				{
					AvoidanceX = (DirectionX * PlayerSteeringStrength) / 1000;
					AvoidanceY = (DirectionY * PlayerSteeringStrength) / 1000;
				}
			}
			else
			{
				AvoidanceX = (Enemy.NetworkID & 1u) == 0 ? 1000 : -1000;
			}
		}

		int64 SeparationX = 0;
		int64 SeparationY = 0;
		int64 AlignmentX = 0;
		int64 AlignmentY = 0;
		int64 CohesionX = 0;
		int64 CohesionY = 0;
		int32 NeighborCount = 0;

		const FIntPoint Cell = GetHordeSpatialCell(Position);
		for (int32 CellY = -1; CellY <= 1; ++CellY)
		{
			for (int32 CellX = -1; CellX <= 1; ++CellX)
			{
				const TArray<int32>* Neighbors =
					SpatialGrid.Find(FIntPoint(Cell.X + CellX, Cell.Y + CellY));
				if (!Neighbors) continue;

				for (const int32 OtherIndex : *Neighbors)
				{
					if (OtherIndex == Index) continue;
					const FIntVector& OtherPosition = CurrentPositions[OtherIndex];
					const int64 DeltaX = static_cast<int64>(OtherPosition.X) - Position.X;
					const int64 DeltaY = static_cast<int64>(OtherPosition.Y) - Position.Y;
					const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
					if (DistanceSquared > NeighborRadiusSquared) continue;

					++NeighborCount;
					CohesionX += OtherPosition.X;
					CohesionY += OtherPosition.Y;
					AlignmentX += CurrentVelocities[OtherIndex].X;
					AlignmentY += CurrentVelocities[OtherIndex].Y;

					if (DistanceSquared < SeparationRadiusSquared)
					{
						if (DistanceSquared == 0)
						{
							const int32 Sign = Enemy.NetworkID < Enemies[OtherIndex].NetworkID ? 1 : -1;
							const uint32 PairHash = Enemy.NetworkID ^
								(Enemies[OtherIndex].NetworkID * 2654435761u);
							if ((PairHash & 1u) == 0) SeparationX += Sign * 1000;
							else SeparationY += Sign * 1000;
						}
						else
						{
							const uint64 Distance = IntegerSquareRoot(static_cast<uint64>(DistanceSquared));
						if (Distance > 0)
						{
							const int64 Overlap = HordeSeparationRadiusMM - static_cast<int64>(Distance);
							SeparationX -= (DeltaX * Overlap) / static_cast<int64>(Distance);
							SeparationY -= (DeltaY * Overlap) / static_cast<int64>(Distance);
						}
					}
				}
			}
			}
		}

		if (NeighborCount > 0)
		{
			const int64 AverageX = CohesionX / NeighborCount;
			const int64 AverageY = CohesionY / NeighborCount;
			const int64 CohesionDeltaX = AverageX - Position.X;
			const int64 CohesionDeltaY = AverageY - Position.Y;
			const uint64 CohesionLength = IntegerSquareRoot(
				static_cast<uint64>(CohesionDeltaX * CohesionDeltaX + CohesionDeltaY * CohesionDeltaY));
			if (CohesionLength > 0)
			{
				CohesionX = (CohesionDeltaX * 1000) / static_cast<int64>(CohesionLength);
				CohesionY = (CohesionDeltaY * 1000) / static_cast<int64>(CohesionLength);
			}
			else
			{
				CohesionX = 0;
				CohesionY = 0;
			}
			AlignmentX = (AlignmentX / NeighborCount) - CurrentVelocities[Index].X;
			AlignmentY = (AlignmentY / NeighborCount) - CurrentVelocities[Index].Y;
			const uint64 AlignmentLength = IntegerSquareRoot(
				static_cast<uint64>(AlignmentX * AlignmentX + AlignmentY * AlignmentY));
			if (AlignmentLength > 0)
			{
				AlignmentX = (AlignmentX * 1000) / static_cast<int64>(AlignmentLength);
				AlignmentY = (AlignmentY * 1000) / static_cast<int64>(AlignmentLength);
			}
		}

		// Player avoidance and close-contact separation dominate; alignment and
		// cohesion keep the horde moving as a coordinated crowd.
		// Keep agents spread over a wider area. Separation is stronger than
		// cohesion so the horde does not collapse into a tight clump.
		int64 SteeringX = SeekX * 3 + AvoidanceX * 6 + SeparationX * 8 + AlignmentX + CohesionX / 3;
		int64 SteeringY = SeekY * 3 + AvoidanceY * 6 + SeparationY * 8 + AlignmentY + CohesionY / 3;
		const uint64 SteeringLength = IntegerSquareRoot(
			static_cast<uint64>(SteeringX * SteeringX + SteeringY * SteeringY));
		if (SteeringLength == 0)
		{
			Enemy.VelocityMMPerSecond = FIntVector::ZeroValue;
			continue;
		}

		const int32 MovementSpeedMMPerSecond = Enemy.SpeedMMPerSecond;

		const int64 DesiredVelocityX =
			(SteeringX * MovementSpeedMMPerSecond) / static_cast<int64>(SteeringLength);
		const int64 DesiredVelocityY =
			(SteeringY * MovementSpeedMMPerSecond) / static_cast<int64>(SteeringLength);

		// Smooth acceleration and turning over several fixed ticks. Keep the
		// blended speed instead of normalizing it back to full speed every tick;
		// this lets agents slow down naturally as they reach the 5m boundary.
		int64 VelocityX =
			(static_cast<int64>(Enemy.VelocityMMPerSecond.X) * 7 + DesiredVelocityX) / 8;
		int64 VelocityY =
			(static_cast<int64>(Enemy.VelocityMMPerSecond.Y) * 7 + DesiredVelocityY) / 8;

		// Do not teleport an enemy back onto the 5m circle. Instead, remove
		// only the inward part of its velocity when its next step would cross
		// that circle. This keeps movement continuous while preserving the
		// five-meter stopping distance for stationary players.
		auto RemoveInwardPlayerVelocity = [&](const FIntVector& PlayerPosition)
		{
			const int64 DeltaX = static_cast<int64>(Position.X) - PlayerPosition.X;
			const int64 DeltaY = static_cast<int64>(Position.Y) - PlayerPosition.Y;
			const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
			const uint64 Distance = IntegerSquareRoot(static_cast<uint64>(DistanceSquared));
			if (Distance == 0)
			{
				return;
			}

			const int64 MaxStepMM = FMath::Max<int64>(1, Enemy.SpeedMMPerSecond / SimulationRate);
			const int64 BoundaryWithStep = HordePlayerExclusionRadiusMM + MaxStepMM;
			if (Distance > static_cast<uint64>(BoundaryWithStep))
			{
				return;
			}

			const int64 RadialVelocity = VelocityX * DeltaX + VelocityY * DeltaY;
			if (RadialVelocity < 0)
			{
				VelocityX -= (RadialVelocity * DeltaX) / static_cast<int64>(DistanceSquared);
				VelocityY -= (RadialVelocity * DeltaY) / static_cast<int64>(DistanceSquared);
			}
		};
		if (bHasPrimaryPlayerPosition)
		{
			RemoveInwardPlayerVelocity(PrimaryPlayerPositionMM);
		}
		if (bHasSecondaryPlayerPosition)
		{
			RemoveInwardPlayerVelocity(SecondaryPlayerPositionMM);
		}

		const int64 StepX = VelocityX / SimulationRate;
		const int64 StepY = VelocityY / SimulationRate;
		const int64 ProposedX = static_cast<int64>(Position.X) + StepX;
		const int64 ProposedY = static_cast<int64>(Position.Y) + StepY;

		// World collision is queried against static geometry only. Every peer
		// runs the same fixed-tick query and quantizes the result back to mm,
		// keeping the lockstep state integer-based.
		FVector StartLocation(
			static_cast<double>(Position.X) / MillimetersPerCentimeter,
			static_cast<double>(Position.Y) / MillimetersPerCentimeter,
			static_cast<double>(Position.Z) / MillimetersPerCentimeter);
		FVector EndLocation(
			static_cast<double>(ProposedX) / MillimetersPerCentimeter,
			static_cast<double>(ProposedY) / MillimetersPerCentimeter,
			StartLocation.Z);

		if (World)
		{
			// Find the destination floor first. The wall sweep follows the ramp's
			// height so an uphill surface is not mistaken for a vertical wall.
			auto FindWalkableGround = [&](const FVector& Candidate, double& OutGroundZ)
			{
				const FVector GroundStart(
					Candidate.X, Candidate.Y,
					StartLocation.Z + GroundTraceAboveCentimeters);
				const FVector GroundEnd(
					Candidate.X, Candidate.Y,
					StartLocation.Z - GroundTraceBelowCentimeters);
				FHitResult GroundHit;
				if (!World->LineTraceSingleByChannel(
					GroundHit, GroundStart, GroundEnd, ECC_WorldStatic, EnvironmentQueryParams) ||
					GroundHit.ImpactNormal.Z < MinimumWalkableGroundNormalZ)
				{
					return false;
				}
				OutGroundZ = GroundHit.ImpactPoint.Z;
				return true;
			};

			double DestinationGroundZ = StartLocation.Z;
			if (!FindWalkableGround(EndLocation, DestinationGroundZ))
			{
				EndLocation = StartLocation;
				VelocityX = 0;
				VelocityY = 0;
			}
			else
			{
				EndLocation.Z = DestinationGroundZ;
				const FVector SweepStart = StartLocation +
					FVector(0.0, 0.0, WallSweepCenterHeightCentimeters);
				const FVector SweepEnd = EndLocation +
					FVector(0.0, 0.0, WallSweepCenterHeightCentimeters);
				const FCollisionShape WallShape =
					FCollisionShape::MakeSphere(WallSweepRadiusCentimeters);
				FHitResult WallHit;

				if (World->SweepSingleByChannel(
					WallHit, SweepStart, SweepEnd, FQuat::Identity,
					ECC_WorldStatic, WallShape, EnvironmentQueryParams))
				{
					const FVector MoveDelta = SweepEnd - SweepStart;
					FVector SlideDelta = MoveDelta;
					const FVector WallNormal(WallHit.ImpactNormal.X, WallHit.ImpactNormal.Y, 0.0);
					const double IntoWall = FVector::DotProduct(MoveDelta, WallNormal);
					if (IntoWall < 0.0)
					{
						SlideDelta -= WallNormal * IntoWall;
					}

					if (SlideDelta.IsNearlyZero())
					{
						EndLocation = StartLocation;
						VelocityX = 0;
						VelocityY = 0;
					}
					else
					{
						FHitResult SlideHit;
						const FVector SlideEnd = SweepStart + SlideDelta;
						if (World->SweepSingleByChannel(
							SlideHit, SweepStart, SlideEnd, FQuat::Identity,
							ECC_WorldStatic, WallShape, EnvironmentQueryParams))
						{
							EndLocation = SlideHit.Location -
								FVector(0.0, 0.0, WallSweepCenterHeightCentimeters);
						}
						else
						{
							EndLocation = SlideEnd -
								FVector(0.0, 0.0, WallSweepCenterHeightCentimeters);
						}

						// The slide may have changed X/Y, so resample its floor height.
						double SlideGroundZ = StartLocation.Z;
						if (FindWalkableGround(EndLocation, SlideGroundZ))
						{
							EndLocation.Z = SlideGroundZ;
						}
						else
						{
							EndLocation = StartLocation;
							VelocityX = 0;
							VelocityY = 0;
						}
					}
				}

				VelocityX = FMath::RoundToInt64(
					(EndLocation.X - StartLocation.X) * MillimetersPerCentimeter * SimulationRate);
				VelocityY = FMath::RoundToInt64(
					(EndLocation.Y - StartLocation.Y) * MillimetersPerCentimeter * SimulationRate);
			}
		}
		Enemy.VelocityMMPerSecond = FIntVector(
			static_cast<int32>(VelocityX), static_cast<int32>(VelocityY), 0);
		NextPositions[Index].X = FMath::RoundToInt(
			EndLocation.X * MillimetersPerCentimeter);
		NextPositions[Index].Y = FMath::RoundToInt(
			EndLocation.Y * MillimetersPerCentimeter);
		NextPositions[Index].Z = FMath::RoundToInt(
			EndLocation.Z * MillimetersPerCentimeter);
	}

	// Resolve overlaps with a grid-based Jacobi pass. Every pair reads from
	// the same frozen position snapshot; corrections are accumulated and only
	// applied after all pairs have been evaluated. This prevents pair order
	// from changing the input used by later collision checks.
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		const TArray<FIntVector> PassPositions = NextPositions;
		BuildHordeSpatialGrid(PassPositions, SpatialGrid);

		TArray<FIntVector> AccumulatedCorrections;
		AccumulatedCorrections.Init(FIntVector::ZeroValue, PassPositions.Num());

		for (int32 Index = 0; Index < PassPositions.Num(); ++Index)
		{
			const FIntPoint Cell = GetHordeSpatialCell(PassPositions[Index]);
			for (int32 CellY = -1; CellY <= 1; ++CellY)
			{
				for (int32 CellX = -1; CellX <= 1; ++CellX)
				{
					const TArray<int32>* Neighbors =
						SpatialGrid.Find(FIntPoint(Cell.X + CellX, Cell.Y + CellY));
					if (!Neighbors)
					{
						continue;
					}

					for (const int32 OtherIndex : *Neighbors)
					{
						// Each pair is processed exactly once, in stable enemy order.
						if (OtherIndex <= Index)
						{
							continue;
						}

						const int64 DeltaX = static_cast<int64>(PassPositions[Index].X) -
							PassPositions[OtherIndex].X;
						const int64 DeltaY = static_cast<int64>(PassPositions[Index].Y) -
							PassPositions[OtherIndex].Y;
						const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
						if (DistanceSquared >= SeparationRadiusSquared)
						{
							continue;
						}

						int64 FirstCorrectionX = 0;
						int64 FirstCorrectionY = 0;
						int64 SecondCorrectionX = 0;
						int64 SecondCorrectionY = 0;

						if (DistanceSquared == 0)
						{
							const uint32 PairHash = Enemies[Index].NetworkID ^
								(Enemies[OtherIndex].NetworkID * 2654435761u);
							const int32 Sign = (PairHash & 1u) == 0 ? 1 : -1;
							FirstCorrectionX = Sign * 500;
							SecondCorrectionX = -FirstCorrectionX;
						}
						else
						{
							const uint64 Distance = IntegerSquareRoot(
								static_cast<uint64>(DistanceSquared));
							if (Distance == 0)
							{
								continue;
							}

							const int64 Overlap = HordeSeparationRadiusMM -
								static_cast<int64>(Distance);
							const int64 FirstCorrection = (Overlap + 1) / 2;
							const int64 SecondCorrection = Overlap / 2;

							FirstCorrectionX =
								(DeltaX * FirstCorrection) / static_cast<int64>(Distance);
							FirstCorrectionY =
								(DeltaY * FirstCorrection) / static_cast<int64>(Distance);
							SecondCorrectionX =
								-(DeltaX * SecondCorrection) / static_cast<int64>(Distance);
							SecondCorrectionY =
								-(DeltaY * SecondCorrection) / static_cast<int64>(Distance);
						}

						AccumulatedCorrections[Index].X += static_cast<int32>(FirstCorrectionX);
						AccumulatedCorrections[Index].Y += static_cast<int32>(FirstCorrectionY);
						AccumulatedCorrections[OtherIndex].X += static_cast<int32>(SecondCorrectionX);
						AccumulatedCorrections[OtherIndex].Y += static_cast<int32>(SecondCorrectionY);
					}
				}
			}
		}

		// Apply all pair corrections together after the pass has finished.
		for (int32 Index = 0; Index < NextPositions.Num(); ++Index)
		{
			NextPositions[Index].X += AccumulatedCorrections[Index].X;
			NextPositions[Index].Y += AccumulatedCorrections[Index].Y;
		}
	}

	// Enforce the player safety radius after crowd separation. Steering alone
	// cannot stop a moving player from entering an enemy's position, because
	// player movement is owned by the Character/Pawn and is not part of this
	// deterministic enemy simulation. Correct only enemies that are inside
	// the five-meter radius, then keep their position outside that boundary.
	auto EnforcePlayerSafetyRadius = [&](FIntVector& EnemyPosition, uint32 NetworkID,
		const FIntVector& PlayerPosition)
	{
		int64 DeltaX = static_cast<int64>(EnemyPosition.X) - PlayerPosition.X;
		int64 DeltaY = static_cast<int64>(EnemyPosition.Y) - PlayerPosition.Y;
		const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
		const int64 RadiusSquared =
			static_cast<int64>(HordePlayerExclusionRadiusMM) * HordePlayerExclusionRadiusMM;
		if (DistanceSquared >= RadiusSquared)
		{
			return;
		}

		uint64 Distance = IntegerSquareRoot(static_cast<uint64>(DistanceSquared));
		if (Distance == 0)
		{
			// Stable fallback direction for an exact position overlap.
			DeltaX = (NetworkID & 1u) == 0 ? 1000 : -1000;
			DeltaY = 0;
			Distance = 1000;
		}

		EnemyPosition.X = PlayerPosition.X + static_cast<int32>(
			(DeltaX * HordePlayerExclusionRadiusMM) / static_cast<int64>(Distance));
		EnemyPosition.Y = PlayerPosition.Y + static_cast<int32>(
			(DeltaY * HordePlayerExclusionRadiusMM) / static_cast<int64>(Distance));
	};

	auto RemoveInwardVelocityAtPlayer = [](FIntVector& Velocity, const FIntVector& EnemyPosition,
		const FIntVector& PlayerPosition)
	{
		const int64 DeltaX = static_cast<int64>(EnemyPosition.X) - PlayerPosition.X;
		const int64 DeltaY = static_cast<int64>(EnemyPosition.Y) - PlayerPosition.Y;
		const int64 DistanceSquared = DeltaX * DeltaX + DeltaY * DeltaY;
		if (DistanceSquared == 0)
		{
			Velocity.X = 0;
			Velocity.Y = 0;
			return;
		}

		const int64 RadialVelocity =
			static_cast<int64>(Velocity.X) * DeltaX + static_cast<int64>(Velocity.Y) * DeltaY;
		if (RadialVelocity < 0)
		{
			Velocity.X -= static_cast<int32>((RadialVelocity * DeltaX) / DistanceSquared);
			Velocity.Y -= static_cast<int32>((RadialVelocity * DeltaY) / DistanceSquared);
		}
	};

	for (int32 Index = 0; Index < Enemies.Num(); ++Index)
	{
		FMassDeterministicEnemyState& Enemy = Enemies[Index];

		// Resolve the safety boundary after crowd separation, then also remove
		// any remaining inward velocity. Correcting position without correcting
		// velocity makes an enemy push into the boundary again on every tick.
		if (bHasPrimaryPlayerPosition)
		{
			EnforcePlayerSafetyRadius(
				NextPositions[Index], Enemy.NetworkID, PrimaryPlayerPositionMM);
			RemoveInwardVelocityAtPlayer(
				Enemy.VelocityMMPerSecond, NextPositions[Index], PrimaryPlayerPositionMM);
		}
		if (bHasSecondaryPlayerPosition)
		{
			EnforcePlayerSafetyRadius(
				NextPositions[Index], Enemy.NetworkID, SecondaryPlayerPositionMM);
			RemoveInwardVelocityAtPlayer(
				Enemy.VelocityMMPerSecond, NextPositions[Index], SecondaryPlayerPositionMM);
		}

		Enemy.PositionMM = NextPositions[Index];
	}
	++SimulationTick;
	RecordChecksumHistory();
}

void UMassDeterministicSimulationSubsystem::SetAuthoritativeTick(int64 NewAuthoritativeTick)
{
	bUseAuthoritativeClock = true;
	AuthoritativeTick = static_cast<uint64>(FMath::Max<int64>(0, NewAuthoritativeTick));
}

void UMassDeterministicSimulationSubsystem::SetCommandSequenceWatermark(
	uint32 ReceivedSequence, uint32 RequiredSequence)
{
	ReceivedCommandSequence = FMath::Max(ReceivedCommandSequence, ReceivedSequence);
	RequiredCommandSequence = FMath::Max(RequiredCommandSequence, RequiredSequence);
}

void UMassDeterministicSimulationSubsystem::EnqueueTargetCommand(
	const FMassDeterministicTargetCommand& Command)
{
	if (Command.Sequence == 0 ||
		Command.ExecuteTick <= static_cast<int64>(SimulationTick))
	{
		return;
	}

	for (const FMassDeterministicTargetCommand& Existing : PendingCommands)
	{
		if (Existing.Sequence == Command.Sequence)
		{
			return;
		}
	}

	PendingCommands.Add(Command);
	PendingCommands.Sort([](const FMassDeterministicTargetCommand& A, const FMassDeterministicTargetCommand& B)
	{
		if (A.ExecuteTick != B.ExecuteTick)
		{
			return A.ExecuteTick < B.ExecuteTick;
		}
		return A.Sequence < B.Sequence;
	});
}

void UMassDeterministicSimulationSubsystem::WaitForInitialSnapshot()
{
	bWaitingForInitialSnapshot = true;
}

bool UMassDeterministicSimulationSubsystem::ApplyInitialSnapshot(
	const TArray<FMassDeterministicEnemyState>& Snapshot, uint64 SnapshotTick)
{
	TArray<FMassDeterministicEnemyState> ValidatedSnapshot;
	ValidatedSnapshot.Reserve(Snapshot.Num());

	for (const FMassDeterministicEnemyState& State : Snapshot)
	{
		if (State.NetworkID == 0)
		{
			return false;
		}
		ValidatedSnapshot.Add(State);
	}

	ValidatedSnapshot.Sort([](const FMassDeterministicEnemyState& A, const FMassDeterministicEnemyState& B)
	{
		return A.NetworkID < B.NetworkID;
	});

	for (int32 Index = 1; Index < ValidatedSnapshot.Num(); ++Index)
	{
		if (ValidatedSnapshot[Index - 1].NetworkID == ValidatedSnapshot[Index].NetworkID)
		{
			return false;
		}
	}

	Enemies = MoveTemp(ValidatedSnapshot);
	NextNetworkID = 1;
	for (const FMassDeterministicEnemyState& State : Enemies)
	{
		if (State.NetworkID >= NextNetworkID && State.NetworkID != MAX_uint32)
		{
			NextNetworkID = State.NetworkID + 1;
		}
	}
	PendingCommands.Reset();
	RecentChecksums.Reset();
	RecentChecksumTicks.Reset();
	SimulationTick = SnapshotTick;
	AuthoritativeTick = SnapshotTick;
	AccumulatedTimeSeconds = 0.0;
	bUseAuthoritativeClock = true;
	bWaitingForInitialSnapshot = false;
	RecordChecksumHistory();
	return true;
}

void UMassDeterministicSimulationSubsystem::CopyState(TArray<FMassDeterministicEnemyState>& OutSnapshot) const
{
	OutSnapshot = Enemies;
}

bool UMassDeterministicSimulationSubsystem::GetStateChecksumAtTick(
	uint64 Tick, uint64& OutChecksum) const
{
	if (const uint64* FoundChecksum = RecentChecksums.Find(Tick))
	{
		OutChecksum = *FoundChecksum;
		return true;
	}
	return false;
}

void UMassDeterministicSimulationSubsystem::RecordChecksumHistory()
{
	RecentChecksums.Add(SimulationTick, GetStateChecksum());
	RecentChecksumTicks.Add(SimulationTick);
	constexpr int32 MaxChecksumHistory = 64;
	while (RecentChecksumTicks.Num() > MaxChecksumHistory)
	{
		const uint64 OldestTick = RecentChecksumTicks[0];
		RecentChecksumTicks.RemoveAt(0, 1, EAllowShrinking::No);
		RecentChecksums.Remove(OldestTick);
	}
}

uint64 UMassDeterministicSimulationSubsystem::GetStateChecksum() const
{
	constexpr uint64 FNVOffsetBasis = 14695981039346656037ull;
	uint64 Hash = FNVOffsetBasis;
	Hash = HashUInt32(Hash, static_cast<uint32>(SimulationTick & 0xffffffffull));
	Hash = HashUInt32(Hash, static_cast<uint32>(SimulationTick >> 32));
	Hash = HashUInt32(Hash, static_cast<uint32>(Enemies.Num()));

	for (const FMassDeterministicEnemyState& Enemy : Enemies)
	{
		Hash = HashUInt32(Hash, Enemy.NetworkID);
		Hash = HashInt32(Hash, Enemy.PositionMM.X);
		Hash = HashInt32(Hash, Enemy.PositionMM.Y);
		Hash = HashInt32(Hash, Enemy.PositionMM.Z);
		Hash = HashInt32(Hash, Enemy.TargetMM.X);
		Hash = HashInt32(Hash, Enemy.TargetMM.Y);
		Hash = HashInt32(Hash, Enemy.TargetMM.Z);
		Hash = HashInt32(Hash, Enemy.SpawnPositionMM.X);
		Hash = HashInt32(Hash, Enemy.SpawnPositionMM.Y);
		Hash = HashInt32(Hash, Enemy.SpawnPositionMM.Z);
		Hash = HashInt32(Hash, Enemy.SpeedMMPerSecond);
		Hash = HashInt32(Hash, Enemy.VelocityMMPerSecond.X);
		Hash = HashInt32(Hash, Enemy.VelocityMMPerSecond.Y);
		Hash = HashInt32(Hash, Enemy.VelocityMMPerSecond.Z);
	}
	return Hash;
}

int32 UMassDeterministicSimulationSubsystem::FindEnemyIndex(uint32 NetworkID) const
{
	int32 First = 0;
	int32 Last = Enemies.Num() - 1;

	while (First <= Last)
	{
		const int32 Middle = First + ((Last - First) / 2);
		const uint32 MiddleID = Enemies[Middle].NetworkID;

		if (MiddleID == NetworkID)
		{
			return Middle;
		}
		if (MiddleID < NetworkID)
		{
			First = Middle + 1;
		}
		else
		{
			Last = Middle - 1;
		}
	}

	return INDEX_NONE;
}

void UMassDeterministicSimulationSubsystem::SortEnemies()
{
	Enemies.Sort([](const FMassDeterministicEnemyState& A, const FMassDeterministicEnemyState& B)
	{
		return A.NetworkID < B.NetworkID;
	});
}
