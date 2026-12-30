#include "ArenaFalling.h"

#include "ArenaUE2World.h"
#include "ArenaWorldZones.h"
#include "CollisionQueryParams.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "Net/UE2NetScriptMovement.h"

namespace ArenaFallingLocal
{
	/** What is no steeper is a floor (the normal's Z). */
	constexpr double MinFloorZ = 0.7;

	/** bCollideWorld: the level and what moves in it, nobody who plays there. */
	const FCollisionResponseParams& OfLevel()
	{
		static const FCollisionResponseParams Its = []
		{
			FCollisionResponseParams R(ECR_Block);
			for (const ECollisionChannel Body : { ECC_Pawn, ECC_Vehicle, ECC_PhysicsBody })
			{
				R.CollisionResponse.SetResponse(Body, ECR_Ignore);
			}
			return R;
		}();
		return Its;
	}

	FCollisionShape BoxOf(const FArenaFalling& It)
	{
		return FCollisionShape::MakeBox(FVector(It.Radius, It.Radius, It.HalfHeight));
	}
}

bool FArenaFalling::Fits(const UWorld& World, const FVector& At) const
{
	return !World.OverlapBlockingTestByChannel(At, FQuat::Identity, ECC_WorldStatic, ArenaFallingLocal::BoxOf(*this),
		FCollisionQueryParams(SCENE_QUERY_STAT(ArenaFallingFits), false), ArenaFallingLocal::OfLevel());
}

TOptional<FArenaFalling::FFloor> FArenaFalling::Fall(const UWorld& World, double DeltaSeconds)
{
	if (DeltaSeconds <= 0.0)
	{
		return {};
	}
	const FVector Before = Velocity, From = Place;
	Velocity = ArenaWorldZones::NewFallVelocity(&World, Place, Velocity, 1.f, float(DeltaSeconds), EArenaFalls::Limited);
	Turn = (Turn + Spin * DeltaSeconds).GetNormalized();

	TWeakObjectPtr<UPrimitiveComponent> Met;
	const auto Feel = [&](const FVector& Start, const FVector& End, double& OutFree, FVector& OutNormal)
	{
		FHitResult Hit;
		if (!World.SweepSingleByChannel(Hit, Start * ArenaUE2World::Scale, End * ArenaUE2World::Scale, FQuat::Identity, ECC_WorldStatic, ArenaFallingLocal::BoxOf(*this),
			FCollisionQueryParams(SCENE_QUERY_STAT(ArenaFalling), false), ArenaFallingLocal::OfLevel()) || Hit.bStartPenetrating)
		{
			return false; // (made partly inside of something it gets out)
		}
		OutFree = Hit.Distance / ArenaUE2World::Scale;
		OutNormal = Hit.ImpactNormal;
		Met = Hit.GetComponent();
		return true;
	};
	TOptional<FFloor> Floor;
	FVector At = Place / ArenaUE2World::Scale;
	const bool bSlid = UE2NetScriptMovement::Slide(Feel, At, (Before + Velocity) * (0.5 * DeltaSeconds / ArenaUE2World::Scale), [&](const FVector& Normal)
	{
		if (Normal.Z >= ArenaFallingLocal::MinFloorZ)
		{
			Floor = FFloor{ Normal, Met };
		}
		return !Floor.IsSet();
	});
	Place = At * ArenaUE2World::Scale;
	if (Floor)
	{
		Velocity = FVector::ZeroVector;
	}
	else if (bSlid)
	{
		// (as fast as it has really gone)
		Velocity = (Place - From) * (2.0 / DeltaSeconds) - Before;
	}
	return Floor;
}

FRotator FArenaFalling::LieOn(const FVector& Normal, double Yaw)
{
	const FVector Ahead = FRotator(0.0, Yaw, 0.0).Vector();
	const FVector Along = (Ahead - Normal * (Ahead | Normal)).GetSafeNormal();
	return FRotator(FMath::RadiansToDegrees(FMath::Asin(Along.Z)), Yaw, -FMath::RadiansToDegrees(FMath::Asin((Normal ^ Along).Z)));
}
