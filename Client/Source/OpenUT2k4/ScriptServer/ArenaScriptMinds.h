#pragma once

#include "CoreMinimal.h"
#include "../UScript/UScriptCore.h"

#if OPENUT2K4_USCRIPT_ENABLED

class FUSServerGame;

/**
 * What UT2004's engine does for those the computer leads (AIController: bots, monsters) in the script game server: it walks them where their
 * script wants them (MoveTo, MoveToward and the other latent functions), finds ways over the map's navigation points, and tells them whom they
 * see and hear. Measured in the original with a mutator that puts one through its paces (Docs/UnrealScript.md "Script game server").
 */
class FArenaScriptMinds
{
public:
	explicit FArenaScriptMinds(FUSServerGame& InServer) : Server(InServer) {}

	// ---- the actions a controller's state code waits for; the numbers are those that InLatentExecution is asked about ----
	enum : int32 { MoveTo = 501, MoveToward = 503, FinishRotation = 509, WaitToSeeEnemy = 511, WaitForLanding = 528 };
	/** Controller.MoveTo, MoveToward. False: there is nothing to wait for. */
	bool Begin(FUSObject& Mind, const FVector& Place, FUSObject* Target, FUSObject* View, float Offset, bool bStrafe, bool bWalk);
	/** It is on its way somewhere. */
	/** Throttle and steering of a vehicle, for the move its driver makes or while it stands. */
	void Drive(FUSObject& Mind, FUSObject& Vehicle, float DeltaSeconds);
	static bool IsMoving(const FUSObject& Mind);
	/** One frame of it. True: it is over, and the state code goes on. */
	bool IsOver(FUSObject& Mind, int32 Action, float DeltaSeconds);

	/** Before the controller's Tick event. */
	void Before(FUSObject& Mind, float DeltaSeconds);
	/** Once its state code has run: whom it sees. */
	void Look(FUSObject& Mind, float DeltaSeconds);
	/** A pawn that the computer leads turns to what its controller looks at. */
	void Turn(FUSObject& Pawn, FUSObject& Mind, float DeltaSeconds);
	/** A space fighter of a bot leans into its turn. Was: its speed before this frame. */
	void Bank(FUSObject& Pawn, const FVector& Was, float DeltaSeconds) const;
	/** It has run into a wall, and its controller wouldn't have it: around it, or that was it. */
	/** It has walked into a vehicle that stands in its way: aside, and on from there. */
	void MeetsVehicle(FUSObject& Mind, const FUSObject& Vehicle);
	void MeetsWall(FUSObject& Mind, const FVector& Normal);
	/** Actor.MakeNoise. */
	void Noise(FUSObject& Maker, float Loudness);
	void Forget(const FUSObject& Actor)
	{
		Lives.Remove(&Actor);
		if (Of.Contains(&Actor))
		{
			Nodes.Reset();
			Specs.Reset();
			Of.Reset();
		}
	}

	// ---- what the script asks ----
	bool SeesAny(FUSObject& Mind, FUSObject& Other);
	bool CanSee(FUSObject& Mind, FUSObject& Other);
	/** Controller.PickWallAdjust: it jumps over what is in its way, or goes to one side first. */
	bool PickWallAdjust(FUSObject& Mind, const FVector& Normal);
	/** Controller.EAdjustJump. */
	FVector AdjustJump(FUSObject& Mind, float BaseZ, float Speed) const;
	/** Actor.SuggestFallVelocity. */
	static FVector SuggestFall(const FVector& To, const FVector& From, float MaxZ, float MaxSpeed, double Gravity);
	/** Controller.PickTarget (bAny: PickAnyTarget): who is nearest to where one aims. */
	FUSObject* PickTarget(FUSObject& Mind, float& Aim, float& Distance, const FVector& Way, const FVector& From, float Range, bool bAny);

	// ---- ways (ArenaScriptPaths.cpp) ----
	/** Whether the pawn gets there by itself, straight on. Goal: who is there, who doesn't count as in the way. */
	bool CanReach(FUSObject& Pawn, const FVector& Place, const FUSObject* Goal);
	/** Whether their cylinders meet. */
	static bool Touches(const FUSObject& Pawn, const FUSObject& Point);
	bool ActorReachable(FUSObject& Mind, FUSObject& Goal);
	FUSObject* FindPathTo(FUSObject& Mind, const FVector& Place);
	FUSObject* FindPathToward(FUSObject& Mind, FUSObject& Goal, bool bDetours);
	FUSObject* FindPathToIntercept(FUSObject& Mind, FUSObject& Whom, FUSObject* Goal, bool bDetours);
	FUSObject* FindPathTowardNearest(FUSObject& Mind, const FUSClass& Kind, bool bDetours);
	FUSObject* FindRandomDest(FUSObject& Mind);
	FUSObject* FindBestInventory(FUSObject& Mind, float& Weight);
	FUSObject* FindBestSuperPickup(FUSObject& Mind, float MaxDistance);
	/** Controller.CanMakePathTo: the way to that one and the one after it in one go. */
	bool CanJoinPaths(FUSObject& Mind, FUSObject& Next);
	/** NavigationPoint.SetBaseDistance: how far all the others are from this one. */
	void MeasureFrom(FUSObject& Node, int32 Team);

private:
	struct FSpec
	{
		FUSObject* Its = nullptr;
		int32 To = INDEX_NONE;
		int32 Distance = 0, Radius = 0, Height = 0, Flags = 0, Landing = 0;
		bool bForced = false;
	};
	struct FNode
	{
		FUSObject* Its = nullptr;
		FVector At = FVector::ZeroVector;
		int32 First = 0, Num = 0;
		bool bSpecialForced = false;
		/** A FlyingPathNode's own size: who flies is there anywhere in it. Else 0. */
		float Wide = 0.f, High = 0.f;
	};
	/** What a pawn can do, and what it asks for. */
	struct FBody
	{
		FUSObject* Pawn = nullptr;
		float Radius = 0.f, Height = 0.f, MaxFall = 0.f;
		/** ReachSpec.reachFlags it is up to. */
		int32 Able = 0;
	};
	struct FSearch
	{
		TArray<int32> Weight, Before, Spec;
		int32 Start = INDEX_NONE;
		/** It isn't at its first point yet. */
		int32 Lead = 0;
	};
	struct FLife
	{
		/** Seconds until the next look at the others, and at the enemy. */
		float ToLook = 0.f, ToWatch = 0.f;
		/** Seconds since it left the ground. */
		float Falls = 0.f;
		bool bToldFalls = false;
		/** The move's last pick of a way around. */
		bool bLeft = false;
		/** Of a driver: it goes backwards, it is near the ground, and when it looks around next. */
		bool bBacks = false, bLow = false;
		float NextLookOut = 0.f;
	};
	void ReadNodes();
	FBody BodyOf(FUSObject& Pawn) const;
	int32 FindAnchor(FUSObject& Mind, FUSObject& Pawn);
	int32 NodeNear(const FVector& Place, const FUSObject* Whom);
	int32 NodeOf(FUSObject& Goal);
	/** All ways from where it stands. */
	bool Search(FUSObject& Mind, FSearch& Out);
	/** Controller.RouteCache and the others. Returns where to go first. */
	FUSObject* TakeRoute(FUSObject& Mind, const FSearch& Search, int32 Goal, bool bDetours);

	bool HasArrived(FUSObject& Mind, FUSObject& Pawn, int32 Action) const;
	void Steer(FUSObject& Mind, FUSObject& Pawn, int32 Action, float DeltaSeconds);
	void Weave(FUSObject& Mind, FUSObject& Pawn, FVector& InOutWay, float DeltaSeconds);
	/** How long a move of so many units may take. */
	float TimeFor(FUSObject& Pawn, double Distance, bool bWalk) const;

	FUSServerGame& Server;
	TArray<FNode> Nodes;
	TArray<FSpec> Specs;
	TMap<const FUSObject*, int32> Of;
	TMap<const FUSObject*, FLife> Lives;
};

#endif // OPENUT2K4_USCRIPT_ENABLED
