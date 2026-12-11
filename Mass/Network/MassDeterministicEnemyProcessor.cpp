// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicEnemyProcessor.h"

#include "Mass/EntityFragments.h"
#include "MassExecutionContext.h"
#include "MassDeterministicEnemyFragment.h"
#include "MassDeterministicSimulationSubsystem.h"
#include "MassEnemyNetworkSubsystem.h"
#include "MassEnemyNetworkActor.h"
#include "Engine/World.h"

UMassDeterministicEnemyProcessor::UMassDeterministicEnemyProcessor()
	: EntityQuery(*this)
{
	bAutoRegisterWithProcessingPhases = true;
	ProcessingPhase = EMassProcessingPhase::PrePhysics;
	ExecutionFlags = (int32)EProcessorExecutionFlags::All;
}

void UMassDeterministicEnemyProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
	EntityQuery.AddRequirement<FMassDeterministicEnemyFragment>(EMassFragmentAccess::ReadWrite);
	EntityQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadWrite);
}

void UMassDeterministicEnemyProcessor::Execute(
	FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
	UWorld* World = Context.GetWorld();
	if (!World)
	{
		return;
	}

	UMassDeterministicSimulationSubsystem* Simulation =
		World->GetSubsystem<UMassDeterministicSimulationSubsystem>();
	if (!Simulation)
	{
		return;
	}

	const bool bIsAuthority = World->GetNetMode() != NM_Client;
	TArray<FMassDeterministicEnemyState> NewEnemyStates;
	TSet<uint32> ClaimedNetworkIDs;
	bool bRegisteredAnyEntities = false;
	int32 AssignedNetworkIDs = 0;
	int32 UnmatchedEntities = 0;

	// Collect all new entities first, then perform one sorted bulk insertion.
	EntityQuery.ForEachEntityChunk(Context,
		[Simulation, bIsAuthority, &NewEnemyStates, &ClaimedNetworkIDs,
			&bRegisteredAnyEntities, &AssignedNetworkIDs, &UnmatchedEntities]
		(FMassExecutionContext& ChunkContext)
		{
			const TArrayView<FMassDeterministicEnemyFragment> EnemyFragments =
				ChunkContext.GetMutableFragmentView<FMassDeterministicEnemyFragment>();
			const TArrayView<FTransformFragment> TransformFragments =
				ChunkContext.GetMutableFragmentView<FTransformFragment>();

			for (int32 Index = 0; Index < ChunkContext.GetNumEntities(); ++Index)
			{
				FMassDeterministicEnemyFragment& Enemy = EnemyFragments[Index];
				if (!Enemy.bHasSpawnKey)
				{
					const FVector SpawnPosition = TransformFragments[Index].GetTransform().GetLocation();
					Enemy.SpawnPositionMM = FIntVector(
						FMath::RoundToInt(SpawnPosition.X * 10.0),
						FMath::RoundToInt(SpawnPosition.Y * 10.0),
						FMath::RoundToInt(SpawnPosition.Z * 10.0));
					Enemy.bHasSpawnKey = true;
				}

				if (Enemy.NetworkID == 0 && bIsAuthority)
				{
					Enemy.NetworkID = Simulation->AllocateNetworkID();
				}
				if (Enemy.NetworkID == 0 && !bIsAuthority && Simulation->HasInitialSnapshot())
				{
					Simulation->FindNetworkIDForSpawnKey(
						Enemy.SpawnPositionMM, ClaimedNetworkIDs, Enemy.NetworkID);
				}

				if (Enemy.NetworkID != 0)
				{
					ClaimedNetworkIDs.Add(Enemy.NetworkID);
					++AssignedNetworkIDs;
				}
				else if (!bIsAuthority && Simulation->HasInitialSnapshot())
				{
					++UnmatchedEntities;
				}

				if (Enemy.NetworkID == 0 || Enemy.bRegisteredWithSimulation)
				{
					continue;
				}

				if (bIsAuthority)
				{
					// SpawnPositionMM is the authoritative deterministic spawn coordinate.
					// Do not derive initial simulation state from an uninitialized Mass transform.
					FMassDeterministicEnemyState& State = NewEnemyStates.AddDefaulted_GetRef();
					State.NetworkID = Enemy.NetworkID;
					State.PositionMM = Enemy.SpawnPositionMM;
					State.TargetMM = Enemy.TargetMM;
					State.SpawnPositionMM = Enemy.SpawnPositionMM;
					State.SpeedMMPerSecond = Enemy.SpeedMMPerSecond;
					bRegisteredAnyEntities = true;
				}

				Enemy.bRegisteredWithSimulation = true;
			}
		});

	if (bIsAuthority && !NewEnemyStates.IsEmpty())
	{
		TSet<FIntVector> UniqueSpawnPositions;
		UniqueSpawnPositions.Reserve(NewEnemyStates.Num());
		FIntVector MinPosition = NewEnemyStates[0].PositionMM;
		FIntVector MaxPosition = NewEnemyStates[0].PositionMM;
		for (const FMassDeterministicEnemyState& State : NewEnemyStates)
		{
			UniqueSpawnPositions.Add(State.PositionMM);
			MinPosition.X = FMath::Min(MinPosition.X, State.PositionMM.X);
			MinPosition.Y = FMath::Min(MinPosition.Y, State.PositionMM.Y);
			MinPosition.Z = FMath::Min(MinPosition.Z, State.PositionMM.Z);
			MaxPosition.X = FMath::Max(MaxPosition.X, State.PositionMM.X);
			MaxPosition.Y = FMath::Max(MaxPosition.Y, State.PositionMM.Y);
			MaxPosition.Z = FMath::Max(MaxPosition.Z, State.PositionMM.Z);
		}

		UE_LOG(LogTemp, Display,
			TEXT("MASS LOCKSTEP SPAWN KEY CHECK: Registered=%d UniquePositions=%d MinMM=%s MaxMM=%s FirstMM=%s LastMM=%s"),
			NewEnemyStates.Num(), UniqueSpawnPositions.Num(),
			*MinPosition.ToString(), *MaxPosition.ToString(),
			*NewEnemyStates[0].PositionMM.ToString(),
			*NewEnemyStates.Last().PositionMM.ToString());

		Simulation->RegisterEnemies(NewEnemyStates);
	}

	// Read the deterministic positions back into the Mass transforms.
	EntityQuery.ForEachEntityChunk(Context,
		[Simulation](FMassExecutionContext& ChunkContext)
		{
			const TArrayView<FMassDeterministicEnemyFragment> EnemyFragments =
				ChunkContext.GetMutableFragmentView<FMassDeterministicEnemyFragment>();
			const TArrayView<FTransformFragment> TransformFragments =
				ChunkContext.GetMutableFragmentView<FTransformFragment>();

			for (int32 Index = 0; Index < ChunkContext.GetNumEntities(); ++Index)
			{
				const FMassDeterministicEnemyFragment& Enemy = EnemyFragments[Index];
				if (Enemy.NetworkID == 0)
				{
					continue;
				}

				FIntVector SimulatedPositionMM;
				if (!Simulation->GetEnemyPosition(Enemy.NetworkID, SimulatedPositionMM))
				{
					continue;
				}

				TransformFragments[Index].GetMutableTransform().SetLocation(FVector(
					static_cast<double>(SimulatedPositionMM.X) / 10.0,
					static_cast<double>(SimulatedPositionMM.Y) / 10.0,
					static_cast<double>(SimulatedPositionMM.Z) / 10.0));
			}
		});

	if (bIsAuthority && bRegisteredAnyEntities)
	{
		if (UMassEnemyNetworkSubsystem* NetworkSubsystem =
			World->GetSubsystem<UMassEnemyNetworkSubsystem>())
		{
			if (AMassEnemyNetworkActor* NetworkActor = NetworkSubsystem->GetNetworkActor())
			{
				NetworkActor->RefreshInitialSnapshot();
			}
		}
	}

	if (!bHasLoggedRegistration &&
		((bIsAuthority && !NewEnemyStates.IsEmpty()) || (!bIsAuthority && AssignedNetworkIDs > 0)))
	{
		UE_LOG(LogTemp, Display,
			TEXT("MASS LOCKSTEP PROCESSOR ACTIVE: NetMode=%d AssignedIDs=%d NewlyRegistered=%d SimulationEnemies=%d Unmatched=%d"),
			static_cast<int32>(World->GetNetMode()),
			AssignedNetworkIDs,
			NewEnemyStates.Num(),
			Simulation->GetEnemyCount(),
			UnmatchedEntities);
		bHasLoggedRegistration = true;
	}
}
