#pragma once

#include "CoreMinimal.h"

class AArenaBotController;
class UWorld;
struct FArenaBotObjective;

/**
 * Where a map's author wants its goals to be defended from: UT2004's defence points (UnrealScriptedSequence), which each goal
 * claims by their tag (GameObjective.DefenseScriptTags). A defender takes one of them for itself, the most important ones first,
 * goes there, looks where the point looks, and after a while takes another (SquadAI.SetDefenseScriptFor, Bot's state Scripting).
 */
class OPENUT2K4_API FArenaDefense
{
public:
	struct FPoint
	{
		FString Name, Tag;
		/** With what this place is best defended (WeaponPreference). */
		FString Weapon;
		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		int32 Priority = 0;
		/** From here one snipes, and stays where one is for that. */
		bool bSniping = false;
		/** Whoever has it keeps it. */
		bool bStays = false;
		/** One goes on at once from here. */
		bool bRoams = false;
		bool bNotInVehicle = false;
		/** The next one who looks for a point passes this one over. */
		bool bAvoid = false;
		/** Until then nobody tries again to go there: there was no way. */
		double NoWayUntil = 0.0;
		TWeakObjectPtr<const AArenaBotController> User;
	};
	/** What there is to defend, and the tag of its points. */
	struct FGoal
	{
		FVector Location = FVector::ZeroVector;
		FString Tag;
	};

	/** Those of the map that is being played there, null: it has none. */
	static FArenaDefense* Get(const UWorld* World);
	static void Load(const UWorld* World, TArray<FPoint>&& Points, TArray<FGoal>&& Goals);

	/**
	 * Which of the points of the goal there a bot defends now (Out: as something to do for it). False: that goal has none, or the bot
	 * can go to none of them.
	 */
	bool Choose(AArenaBotController& Bot, const FVector& Goal, FArenaBotObjective& Out);
	const FPoint* GetPoint(int32 Index) const { return Points.IsValidIndex(Index) ? &Points[Index] : nullptr; }

private:
	bool IsBetter(int32 Index, int32 Than, const AArenaBotController& Bot, TMap<int32, float>& NumChecked);

	TArray<FPoint> Points;
	TArray<FGoal> Goals;
};
