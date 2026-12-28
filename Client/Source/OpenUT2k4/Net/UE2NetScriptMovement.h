#pragma once

#include "CoreMinimal.h"

class UWorld;
struct FUSObject;

/**
 * Moves the actors a mod's client-side code spawned (Docs/UE2Net.md "Mod client-side code") as their Physics do in UT2004:
 * PHYS_Projectile, PHYS_Falling and PHYS_Rotating. The level stops what collides with it (bCollideWorld), and script is told:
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
}
