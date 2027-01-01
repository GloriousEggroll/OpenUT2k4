#pragma once

#include "CoreMinimal.h"
#include "ArenaKarmaDrive.h"

class UBoxComponent;
struct FArenaKarmaShape;
struct FArenaVehicleRules;
struct FCollisionQueryParams;

/**
 * A vehicle in our physics that moves by the rules of UT2004 (ArenaKarmaDrive.h): the body is a box, with others welded to it, and what is worked
 * out there becomes its speed and spin; what it runs into is up to the physics. Used by the vehicles of our own games and by those of the script
 * game server. Forces, places and speeds that are handed over are UT2004's; MeshOffset (from the box to the origin of the mesh) is in cm.
 */
namespace ArenaKarmaHull
{
	/**
	 * KarmaParams.KFriction. Measured on a vehicle on its back with six values of it: a floor holds it with half of that, whatever the floor is (Karma
	 * takes the middle of both, and a floor has none). (Not measured: two vehicles against each other, which may have the whole of it.)
	 */
	OPENUT2K4_API void SetFriction(class UPhysicalMaterial& Surface, float Friction);
	/** The other boxes, and its surface. */
	OPENUT2K4_API void AddParts(UBoxComponent& Body, const TArray<FBox>& Hull, const FArenaVehicleRules& Rules);
	/** What a static mesh is for Karma, in place of the box, which shrinks to nothing within it. After AddParts. */
	OPENUT2K4_API void AddShape(UBoxComponent& Body, const FArenaKarmaShape& Shape, const FVector& Scale, const FVector& MeshOffset);
	/** From now on it moves; its mass, where that is, and how hard it is to turn. */
	OPENUT2K4_API void Weigh(UBoxComponent& Body, const FArenaVehicleRules& Rules, const FVector& MeshOffset);

	struct FPull
	{
		FVector Gravity = FVector::ZeroVector, Force = FVector::ZeroVector, Torque = FVector::ZeroVector;
	};
	/** One frame. Spins: how far each wheel has turned (degrees), if anybody wants to know. */
	OPENUT2K4_API void Step(UBoxComponent& Body, const FArenaVehicleRules& Rules, ArenaKarma::FVehicle& Solver, const FVector& MeshOffset, const ArenaKarma::FInput& Drive,
		const FPull& Pull, const FCollisionQueryParams& Query, float DeltaSeconds, TArray<float>* Spins = nullptr);
	/**
	 * Actor.KAddImpulse. At: cm in the world; null: its middle.
	 * (it waits for the next step, whose springs and tyres answer to it at once: measured on an SPMA's shot. One that had moved the body for a step
	 * by itself before they did pressed the springs together and threw it up)
	 */
	OPENUT2K4_API void Push(const UBoxComponent& Body, const FArenaVehicleRules& Rules, ArenaKarma::FVehicle& Solver, const FVector& Impulse, const FVector* At);

	/**
	 * Whether a body that nobody drives falls asleep, after a step from Was to Velocity and Spin (what the physics engine has them as). Measured with 96
	 * vehicles let fall on slopes: at once when it is slower than 7 UU/s and 0.03 rad/s and hardly gets faster or slower, whatever pulls at it.
	 * (Some cars of the original creep on at such a speed for some seconds before they do: not copied)
	 */
	OPENUT2K4_API bool Dozes(const FVector& Was, const FVector& Velocity, const FVector& Spin, double TimeScale, float DeltaSeconds);
}
