#pragma once

#include "CoreMinimal.h"

class AActor;
class UPrimitiveComponent;
class UWorld;

/**
 * UE2's PHYS_Falling for what somebody has dropped or thrown away: a weapon, a flag (measured with weapon pickups in UT2004).
 *
 * It falls like everything else (ArenaWorldZones::NewFallVelocity) and turns by RotationRate all the while (bFixedRotationDir). Its
 * cylinder counts as a box. Along what is too steep it goes on, and on the first floor (the normal's Z from 0.7) it stops at once.
 */
struct FArenaFalling
{
	/** The actor's Location (cm), its Velocity (cm/s). */
	FVector Place = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;
	FRotator Turn = FRotator::ZeroRotator;
	/** RotationRate, degrees per second. */
	FRotator Spin = FRotator::ZeroRotator;
	/** CollisionRadius and CollisionHeight (cm). */
	double Radius = 0.0, HalfHeight = 0.0;

	struct FFloor
	{
		FVector Normal = FVector::UpVector;
		TWeakObjectPtr<UPrimitiveComponent> On;
	};

	/** One frame. The floor that it has come to, if it has. */
	TOptional<FFloor> Fall(const UWorld& World, double DeltaSeconds);
	/** Whether it fits there. */
	bool Fits(const UWorld& World, const FVector& At) const;

	/** Actor.bOrientOnSlope: how something that looks Yaw lies on that floor. The yaw itself stays as it is. */
	static FRotator LieOn(const FVector& Normal, double Yaw);
};
