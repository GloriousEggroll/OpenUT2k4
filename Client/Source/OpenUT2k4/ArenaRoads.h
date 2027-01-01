#pragma once

#include "CoreMinimal.h"

class AArenaBlockedPath;
class UWorld;

/** Where a bot drives. */
struct FArenaDriveGoal
{
	FVector Place = FVector::ZeroVector;
	/** The point of the roads that is meant (GameObjective.VehiclePath), INDEX_NONE: just that place. */
	int32 Point = INDEX_NONE;
	/** What stands there. */
	TWeakObjectPtr<const AActor> At;
	/** There it gets out and goes on on foot; it may leave a vehicle that is about to blow up (not SquadAI.NeverBail). */
	bool bGetOut = false, bMayBail = false;
};

/**
 * The ways that a map's author has laid for bots: UT2004's navigation points and the ReachSpecs between them, which UnrealEd has measured:
 * how wide and high something may be to go there, and how. Bots on foot have a graph of our own (AArenaNavGraph), but it knows nothing of
 * width: vehicles go by these. Read from the map's own file when it is loaded. Lengths in here are UT2004's units, places are cm.
 */
class OPENUT2K4_API FArenaRoads
{
public:
	/** ReachSpec.reachFlags. */
	enum EHow : int32 { Walk = 1, Fly = 2, Swim = 4, Jump = 8, Door = 16, Special = 32, Ladder = 64, Proscribed = 128, Forced = 256, PlayerOnly = 512 };

	struct FWay
	{
		int32 To = INDEX_NONE;
		int32 Distance = 0;
		float Radius = 0.f, Height = 0.f;
		int32 How = 0;
	};
	struct FPoint
	{
		FString Name;
		/** What kind of point it is ("RedShootSpot"). */
		FString Class;
		FVector Location = FVector::ZeroVector;
		float Radius = 40.f, Height = 43.f;
		/** NavigationPoint.ExtraCost: the author would rather have them go elsewhere. */
		int32 ExtraCost = 0;
		/** Nobody goes there (bBlocked); with a gate that changes. */
		bool bBlocked = false;
		TWeakObjectPtr<const AArenaBlockedPath> Gate;
		TArray<FWay> Ways;
		bool IsBlocked() const;
	};
	/** How big somebody is (CollisionRadius, CollisionHeight). */
	struct FBody
	{
		float Radius = 0.f, Height = 0.f;
		/** A player on foot, who also swims and climbs; else a vehicle on the ground. */
		bool bWalks = false;
	};

	/** Those of the map that is being played there, null: it has none. */
	static const FArenaRoads* Get(const UWorld* World);
	/** The file of a map (.ut2), in UT2004's own folder or among what the player has added; empty: there is none. */
	static FString FindMapFile(const FString& Map);
	/** Reads the ways between these points from the map's file. */
	static void Load(const UWorld* World, const FString& Map, TArray<FPoint>&& Points);

	int32 Find(const FString& Name) const;
	/** The point nearest to a place, within so many cm. */
	int32 FindAt(const FVector& Place, double Within) const;
	const TArray<FPoint>& GetPoints() const { return Points; }
	const FPoint* GetPoint(int32 Index) const { return Points.IsValidIndex(Index) ? &Points[Index] : nullptr; }
	/**
	 * The way to a point (INDEX_NONE: to that place) for such a body: the places to go to one after the other, the last one included.
	 * At: what stands there, which doesn't count as in the way. False: there is none that is wide enough.
	 */
	bool FindWay(const AActor& Who, const FBody& Body, int32 Goal, const FVector& Place, const AActor* At, TArray<FVector>& Out) const;
	/** Pawn.ReachedDestination: their cylinders touch. */
	bool HasReached(const FVector& Where, const FBody& Body, int32 Goal) const;

private:
	TArray<FPoint> Points;
	TMap<FString, int32> Names;
};
