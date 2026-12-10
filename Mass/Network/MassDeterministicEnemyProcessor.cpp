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
	bool bRegisteredAnyEntities = false;

	// Collect all new entities first, then perform one sorted bulk insertion.
	EntityQuery.ForEachEntityChunk(Context,
		[Simulation, bIsAuthority, &NewEnemyStates, &bRegisteredAnyEntities]
		(FMassExecutionContext& ChunkContext)
		{
			const TArrayView<FMassDeterministicEnemyFragment> EnemyFragments =
				ChunkContext.GetMutableFragmentView<FMassDeterministicEnemyFragment>();
			const TArrayView<FTransformFragment> TransformFragments =
				ChunkContext.GetMutableFragmentView<FTransformFragment>();

			for (int32 Index = 0; Index < ChunkContext.GetNumEntities(); ++Index)
			{
				FMassDeterministicEnemyFragment& Enemy = EnemyFragments[Index];
				if (Enemy.NetworkID == 0 && bIsAuthority)
				{
					Enemy.NetworkID = Simulation->AllocateNetworkID();
				}
				if (Enemy.NetworkID == 0 || Enemy.bRegisteredWithSimulation)
				{
					continue;
				}

				if (bIsAuthority)
				{
					const FVector Position = TransformFragments[Index].GetTransform().GetLocation();
					FMassDeterministicEnemyState& State = NewEnemyStates.AddDefaulted_GetRef();
					State.NetworkID = Enemy.NetworkID;
					State.PositionMM = FIntVector(
						FMath::RoundToInt(Position.X * 10.0),
						FMath::RoundToInt(Position.Y * 10.0),
						FMath::RoundToInt(Position.Z * 10.0));
					State.TargetMM = Enemy.TargetMM;
					State.SpeedMMPerSecond = Enemy.SpeedMMPerSecond;
					bRegisteredAnyEntities = true;
				}

				Enemy.bRegisteredWithSimulation = true;
			}
		});

	if (bIsAuthority && !NewEnemyStates.IsEmpty())
	{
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
}
