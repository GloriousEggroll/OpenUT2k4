#pragma once

#include "CoreMinimal.h"

class UWorld;
struct FUSObject;

/**
 * Moves the actors a mod's client-side code spawned (Docs/UE2Net.md "Mod client-side code") as their Physics do in UT2004:
 * PHYS_Projectile, PHYS_Falling, PHYS_Flying and PHYS_Rotating. The level stops what collides with it (bCollideWorld), and script is told:
 * HitWall, Landed. Players do not stop it: whom a shot hits is for the server to say.
 *
 * PHYS_MovingBrush: a Mover on its way to its next key (Mover.InterpolateTo), KeyFrameReached when it is there. Only filmed scenes
 * run a mover's script (ArenaCinematic.h); in a match movers are native (ArenaMover.h).
 *
 * PHYS_Trailer is FUE2NetScriptVisuals's, once what it follows has moved.
 */
namespace UE2NetScriptMovement
{
	/**
	 * One frame. World: where the level's collision is. Level: the LevelInfo. bThrough: nothing stops it, whoever asks for that looks
	 * himself what is in its way (AUE2NetProjectile).
	 */
	void Move(FUSObject* Actor, float DeltaSeconds, const UWorld* World, FUSObject* Level, bool bThrough = false);

	/** PHYS_Projectile, PHYS_Falling: how fast it goes after that time. Returns how fast it was on the way, units per second. */
	FVector Speed(FUSObject* Actor, float DeltaSeconds, FUSObject* Level);
	/** PHYS_MovingBrush of one that is on its way. bOutArrived: it is there now, and nobody has been told. */
	void ToKey(FUSObject* Mover, float DeltaSeconds, bool& bOutArrived);
	/** bFixedRotationDir, bRotateToDesired: it turns by its RotationRate. */
	void Turn(FUSObject* Actor, float DeltaSeconds);

	/**
	 * A pawn flies (PHYS_Flying): its Acceleration turns it and makes it faster, up to its AirSpeed, and the air holds it back. The level lets
	 * it go along what is in its way.
	 */
	void Fly(FUSObject* Pawn, float DeltaSeconds, const UWorld& World, FUSObject* Level);
	/** Pawn.MinFlySpeed: no slower than that (Fly sees to it). */
	void HoldSpeed(FUSObject& Pawn);

	/** What a pawn feels in its way from one place to another: how far it gets there, and which way that faces. False: nothing. In units. */
	using FFeel = TFunctionRef<bool(const FVector& From, const FVector& To, double& OutFree, FVector& OutNormal)>;
	/**
	 * A pawn's move (ULevel::MoveActor): it feels what is in its way 2 units farther ahead, and stops as much before it. Which part of the way that was.
	 */
	double Push(FFeel Feel, FVector& Place, const FVector& Way, FVector& OutNormal);
	/**
	 * Such a move that goes on along what it meets, and then along the edge that this makes with something else. Meets(its normal) says each time
	 * whether it goes on. False: it met nothing, or it has ended.
	 */
	bool Slide(FFeel Feel, FVector& Place, const FVector& Way, TFunctionRef<bool(const FVector& Normal)> Meets);

	/** A pawn flies where others have a say in it: what it feels, and who is told that it has met something (it may be gone after that). */
	void Fly(FUSObject* Pawn, float DeltaSeconds, FFeel Feel, TFunctionRef<void(const FVector& Normal)> Tell);
}
