#include "ArenaDefense.h"
#include "OpenUT2k4.h"
#include "ArenaBotController.h"
#include "ArenaGameRules.h"
#include "ArenaUE2World.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"

namespace ArenaDefenseLocal
{
	/** Action_WaitForTimer of the points as UnrealEd makes them. */
	constexpr float Pause = 3.f;
	/** How likely one stays after that for as long again (SquadAI.SetDefenseScriptFor). */
	constexpr float Again = 0.85f;

	TMap<TWeakObjectPtr<const UWorld>, TUniquePtr<FArenaDefense>>& All()
	{
		static TMap<TWeakObjectPtr<const UWorld>, TUniquePtr<FArenaDefense>> Them;
		return Them;
	}
}
using namespace ArenaDefenseLocal;

FArenaDefense* FArenaDefense::Get(const UWorld* World)
{
	const TUniquePtr<FArenaDefense>* const Its = All().Find(World);
	return Its ? Its->Get() : nullptr;
}

void FArenaDefense::Load(const UWorld* World, TArray<FPoint>&& Points, TArray<FGoal>&& Goals)
{
	for (auto It = All().CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid() || It.Key() == World)
		{
			It.RemoveCurrent();
		}
	}
	if (Points.IsEmpty() || Goals.IsEmpty())
	{
		return;
	}
	TUniquePtr<FArenaDefense> New = MakeUnique<FArenaDefense>();
	New->Points = MoveTemp(Points);
	New->Goals = MoveTemp(Goals);
	UE_LOG(LogOpenUT2k4, Log, TEXT("Defense: %d points for %d goals"), New->Points.Num(), New->Goals.Num());
	All().Add(World, MoveTemp(New));
}

bool FArenaDefense::IsBetter(int32 Index, int32 Than, const AArenaBotController& Bot, TMap<int32, float>& NumChecked)
{
	// UnrealScriptedSequence.HigherPriorityThan
	FPoint& Its = Points[Index];
	NumChecked.Add(Index, 1.f);
	if (Its.bAvoid)
	{
		Its.bAvoid = false;
		return false;
	}
	if ((Its.bNotInVehicle && !Bot.GetArenaPawn()) || Bot.GetWorld()->GetTimeSeconds() < Its.NoWayUntil)
	{
		return false;
	}
	if (const AArenaBotController* const User = Its.User.Get(); User && User != &Bot && User->GetTeam() == Bot.GetTeam() && User->GetDefensePoint() == Index)
	{
		return false;
	}
	if (Than == INDEX_NONE || Points[Than].Priority < Its.Priority)
	{
		return true;
	}
	if (Points[Than].Priority > Its.Priority)
	{
		return false;
	}
	if (Bot.IsFavoriteWeaponUE2(Its.Weapon))
	{
		return true;
	}
	return FMath::FRand() < 1.f / ++NumChecked.FindOrAdd(Than);
}

bool FArenaDefense::Choose(AArenaBotController& Bot, const FVector& Goal, FArenaBotObjective& Out)
{
	const FGoal* Its = nullptr;
	for (const FGoal& One : Goals)
	{
		if (FVector::Dist(One.Location, Goal) < 600.0 && (!Its || FVector::Dist(One.Location, Goal) < FVector::Dist(Its->Location, Goal)))
		{
			Its = &One;
		}
	}
	if (!Its)
	{
		return false;
	}
	int32 Now = Bot.GetDefensePoint();
	if (Points.IsValidIndex(Now) && Points[Now].Tag != Its->Tag)
	{
		Points[Now].User = nullptr;
		Now = INDEX_NONE;
	}
	const bool bThere = Now != INDEX_NONE && Bot.HasReachedGoal() && Bot.GetGoalLocation().Equals(Points[Now].Location, 1.0);
	bool bKeep = Now != INDEX_NONE && !(Points[Now].bNotInVehicle && !Bot.GetArenaPawn());
	if (bKeep && !bThere)
	{
		bKeep = !(Bot.HasNoPath() && Bot.GetGoalLocation().Equals(Points[Now].Location, 1.0));
		if (!bKeep)
		{
			UE_LOG(LogOpenUT2k4, Verbose, TEXT("Defense: %s has no way to %s"), *Bot.GetName(), *Points[Now].Name);
			Points[Now].NoWayUntil = Bot.GetWorld()->GetTimeSeconds() + 60.0;
		}
	}
	else if (bKeep)
	{
		bKeep = !Points[Now].bRoams && (Points[Now].bStays || Bot.GetEnemy() || !Bot.HasStayed() || FMath::FRand() < Again);
		if (bKeep && Bot.HasStayed())
		{
			Bot.StayOn();
		}
	}
	if (!bKeep)
	{
		if (Now != INDEX_NONE)
		{
			Points[Now].bAvoid = true;
			Points[Now].User = nullptr;
		}
		Now = INDEX_NONE;
		TMap<int32, float> NumChecked;
		for (int32 i = 0; i < Points.Num(); ++i)
		{
			if (Points[i].Tag == Its->Tag && IsBetter(i, Now, Bot, NumChecked))
			{
				Now = i;
			}
		}
	}
	if (Now != Bot.GetDefensePoint() && Now != INDEX_NONE)
	{
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Defense: %s goes to %s of %s%s"), *Bot.GetName(), *Points[Now].Name, *Its->Tag, Points[Now].bSniping ? TEXT(" to snipe") : TEXT(""));
	}
	Bot.SetDefensePoint(Now);
	if (Now == INDEX_NONE)
	{
		return false;
	}
	FPoint& Mine = Points[Now];
	Mine.User = &Bot;
	Out.Location = Mine.Location;
	Out.Stay = Mine.bRoams ? 0.f : Pause;
	Out.Face = Mine.Rotation;
	Out.bCompleteOnReach = true;
	return true;
}
