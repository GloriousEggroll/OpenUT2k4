#pragma once

#include "CoreMinimal.h"

class AActor;
class AController;
class APawn;
struct FHitResult;

/**
 * What a link beam does for as long as it is held, in every frame (LinkFire.ModeTick), in a game of our own: it takes hold of a team mate
 * who has a link gun, too, or of a vehicle or a turret of its own team, bends to it and stays with it until that is out of reach. It feeds
 * the one and mends the other, builds and mends power nodes, and hurts everything else.
 */
struct OPENUT2K4_API FArenaLinkFire
{
	/** Who holds it, and how, in one frame. */
	struct FHolder
	{
		const APawn* Pawn = nullptr;
		AController* Controller = nullptr;
		int32 Team = INDEX_NONE;
		/** (cm) Where it starts, which way its holder looks and where he shoots. */
		FVector Start = FVector::ZeroVector, Looks = FVector::ForwardVector, Aim = FVector::ForwardVector;
		/** TraceRange (cm) and Damage while nobody feeds it; what it does to vehicles as a share of that. */
		double Range = 0.0;
		int32 Damage = 0;
		float OnVehicles = 1.f;
		/** 2: he has double damage, and mends twice as much, too. */
		int32 Times = 1;
	};
	/** What stops a shot from its start to there. */
	using FTrace = TFunctionRef<bool(const FVector& End, FHitResult& Out)>;
	/** It does that much damage to what it meets. */
	using FHurt = TFunctionRef<void(const FHitResult& Hit, const FVector& Way, float Damage)>;

	/** bShot: a frame in which it does something to what it meets. False: that costs no ammunition, for there was nothing to mend. */
	bool Tick(const FHolder& Holder, float DeltaSeconds, bool bShot, FTrace Trace, FHurt Hurt);
	/** It is held no longer. */
	void LetGo();
	/** LockedPawn. */
	APawn* GetLinked() const { return Linked.Get(); }

	/** Where it ends, and whether something is there. */
	FVector End = FVector::ZeroVector;
	FVector Normal = FVector::ZeroVector;
	bool bHitSomething = false;
	/** (LinkBeamEffect.bLockedOn) Its last shot met something that is no part of the level. */
	bool bLockedOn = false;
	/** It links, or what it meets can be mended: it has the colour of its team. */
	bool bOfTeam = false;

	/** How many link beams feed the link gun of that pawn, with those that feed them (LinkGun.Links). */
	static int32 GetLinks(const APawn& Of);
	/** Where a beam ends that has hold of it, and up to where it must not be farther away than the beam reaches: half the height of its eyes above its place. */
	static FVector GetHold(const AActor& Its);
	/** Actor.TeamLink: a vehicle, a turret or a power node of that team that can be mended. */
	static bool CanMend(const AActor& Actor, int32 Team);
	/** Vehicle.HealDamage, ONSPowerCore.HealDamage. False: there was nothing to mend. */
	static bool Mend(AActor& Actor, int32 Amount, AController* Healer);

private:
	TWeakObjectPtr<APawn> Linked;
	float BreakTime = 0.f;
};
