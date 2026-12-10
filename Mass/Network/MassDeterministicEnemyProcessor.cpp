// Copyright Epic Games, Inc. All Rights Reserved.

#include "MassDeterministicEnemyProcessor.h"

#include "MassCommonFragments.h"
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
	EntityQuery.AddRequirement<FMassTransformFragment>(EMassFragmentAccess::ReadWrite);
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
	bool bRegisteredAnyEntities = false;

	EntityQuery.ForEachEntityChunk(EntityManager, Context,
		[Simulation, bIsAuthority, &bRegisteredAnyEntities](FMassExecutionContext& ChunkContext)
		{
			const TArrayView<FMassDeterministicEnemyFragment> EnemyFragments =
				ChunkContext.GetMutableFragmentView<FMassDeterministicEnemyFragment>();
			const TArrayView<FMassTransformFragment> TransformFragments =
				ChunkContext.GetMutableFragmentView<FMassTransformFragment>();

			for (int32 Index = 0; Index < ChunkContext.GetNumEntities(); ++Index)
			{
				FMassDeterministicEnemyFragment& Enemy = EnemyFragments[Index];
				FMassTransformFragment& TransformFragment = TransformFragments[Index];

				if (Enemy.NetworkID == 0)
				{
					continue;
				}

				FVector Position = TransformFragment.GetMutableTransform().GetLocation();
				const FIntVector PositionMM(
					FMath::RoundToInt(Position.X * 10.0),
					FMath::RoundToInt(Position.Y * 10.0),
					FMath::RoundToInt(Position.Z * 10.0));

				if (!Enemy.bRegisteredWithSimulation)
				{
					if (bIsAuthority)
					{
						bRegisteredAnyEntities |= Simulation->RegisterEnemy(
							Enemy.NetworkID, PositionMM, Enemy.TargetMM, Enemy.SpeedMMPerSecond);
					}
					Enemy.bRegisteredWithSimulation = true;
				}

				FIntVector SimulatedPositionMM;
				if (Simulation->GetEnemyPosition(Enemy.NetworkID, SimulatedPositionMM))
				{
					TransformFragment.GetMutableTransform().SetLocation(FVector(
						static_cast<double>(SimulatedPositionMM.X) / 10.0,
						static_cast<double>(SimulatedPositionMM.Y) / 10.0,
						static_cast<double>(SimulatedPositionMM.Z) / 10.0));
				}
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
