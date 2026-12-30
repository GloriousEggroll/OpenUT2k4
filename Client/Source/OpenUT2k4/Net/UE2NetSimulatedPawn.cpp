#include "UE2NetSimulatedPawn.h"

#include "UE2NetScriptMovement.h"
#include "../ArenaDamage.h"
#include "../ArenaUE2World.h"
#include "../ArenaWorldZones.h"
#include "CollisionQueryParams.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "PhysicsEngine/PhysicsSettings.h"

namespace UE2NetSimulatedPawnLocal
{
	/** So far below its feet one who walks still finds the floor (the trace itself reaches a tenth farther). */
	constexpr double WalkReach = 25.0;
	/** The same for one who lands. */
	constexpr double LandReach = 8.0;
	/** What is no steeper is a floor (the normal's Z). */
	constexpr double MinFloorZ = 0.7;
	/** It gets over what is no higher. */
	constexpr double StepUp = 37.0;
	/** Between two words of the server it falls with that share of the gravity. */
	constexpr double GravityShare = 0.5;
	/** Who walks over an edge falls at once as fast as after that time (s). */
	constexpr double EdgeTime = 0.15;
	/** Slower than that is at rest (units/s). */
	constexpr double RestSpeed = 1.0;
	/** One that moves is that much higher than the server says. */
	const FVector Lift(0.0, 0.0, 2.0);
	/** Nearer than that it is put where it belongs; from farther away it takes half of the way. */
	constexpr double Near = 4.0;
}

bool FUE2NetSimulatedPawn::Feel(const UWorld& World, FOthers Others, const FVector& From, const FVector& To, double& OutFree, FVector& OutNormal, AActor** OutWho) const
{
	constexpr double S = ArenaUE2World::Scale;
	FHitResult Hit;
	bool bMet = ArenaDamage::TraceBox(&World, From * S, To * S, Half * S, FCollisionQueryParams(SCENE_QUERY_STAT(UE2NetSimulatedPawn), false), Hit, false, bVehicle);
	if (bMet)
	{
		OutFree = Hit.Distance / S;
		OutNormal = Hit.ImpactNormal;
	}
	if (FMet Met; Others(From * S, To * S, Half * S, Met) && (!bMet || Met.Way / S < OutFree))
	{
		bMet = true;
		OutFree = Met.Way / S;
		OutNormal = Met.Normal;
		if (OutWho)
		{
			*OutWho = Met.Who;
		}
	}
	else if (bMet && OutWho)
	{
		*OutWho = Hit.GetActor();
	}
	return bMet;
}

bool FUE2NetSimulatedPawn::FindFloor(const UWorld& World, FOthers Others, double Reach)
{
	double Free = 0.0;
	FVector Normal;
	AActor* Who = nullptr;
	if (!Feel(World, Others, Place, Place - FVector(0.0, 0.0, Reach), Free, Normal, &Who) || Normal.Z < UE2NetSimulatedPawnLocal::MinFloorZ)
	{
		return false;
	}
	if (Base.Get() != Who)
	{
		Base = Who;
		BasePlace = Who ? Who->GetActorLocation() / ArenaUE2World::Scale : FVector::ZeroVector;
	}
	return true;
}

void FUE2NetSimulatedPawn::Walk(const UWorld& World, FOthers Others, const FVector& Way)
{
	using namespace UE2NetSimulatedPawnLocal;
	const auto Feels = [&](const FVector& From, const FVector& To, double& OutFree, FVector& OutNormal) { return Feel(World, Others, From, To, OutFree, OutNormal); };
	FVector Normal, Other;
	const double Gone = UE2NetScriptMovement::Push(Feels, Place, Way, Normal);
	if (Gone >= 1.0)
	{
		return;
	}
	const FVector Rest = Way * (1.0 - Gone);
	if (Normal.Z >= MinFloorZ)
	{
		UE2NetScriptMovement::Push(Feels, Place, Rest - Normal * (Rest | Normal), Other); // (up a slope)
		return;
	}
	UE2NetScriptMovement::Push(Feels, Place, FVector(0.0, 0.0, StepUp), Other);
	UE2NetScriptMovement::Slide(Feels, Place, Rest, [](const FVector&) { return true; });
	UE2NetScriptMovement::Push(Feels, Place, FVector(0.0, 0.0, -StepUp), Other);
}

void FUE2NetSimulatedPawn::Move(const UWorld& World, float DeltaSeconds, FOthers Others)
{
	using namespace UE2NetSimulatedPawnLocal;
	if (const AActor* const On = Base.Get())
	{
		const FVector Now = On->GetActorLocation() / ArenaUE2World::Scale;
		Place += Now - BasePlace;
		BasePlace = Now;
	}
	const UArenaWorldZoneSubsystem* const Zones = World.GetSubsystem<UArenaWorldZoneSubsystem>();
	if (AArenaPhysicsVolume* const Now = Zones ? Zones->GetPhysicsVolumeAt(Place * ArenaUE2World::Scale) : nullptr; !bLooked || Now != Around.Get())
	{
		Volume = bLooked ? Now : nullptr;
		Around = Now;
		bLooked = true;
	}
	if (!bGravity)
	{
		Physics = Volume.IsValid() && Volume->bWaterVolume ? PHYS_Swimming : PHYS_Flying;
	}
	else if (Physics == PHYS_Swimming || Physics == PHYS_Flying || Physics == PHYS_None)
	{
		Physics = FindFloor(World, Others, WalkReach) ? PHYS_Walking : PHYS_Falling;
	}

	// the server says that it neither falls nor rises: it walks, if a floor is within its reach
	if (Physics == PHYS_Falling && Velocity.Z == 0.0)
	{
		Physics = PHYS_Walking;
	}

	const FVector Way = Velocity * DeltaSeconds;
	if (Way.IsZero() && (bResting || !bGravity))
	{
		return;
	}
	// PhysicsVolume.Gravity (ours is told as a share of our world's)
	const double Gravity = ArenaUE2World::UE2DefaultGravity * (Volume.IsValid() ? Volume->GetGravityZ() : World.GetGravityZ()) / UPhysicsSettings::Get()->DefaultGravityZ;
	if (Physics == PHYS_Walking && (bResting || Velocity.Z <= 0.0))
	{
		Walk(World, Others, Way);
		if (!bResting && !FindFloor(World, Others, WalkReach))
		{
			Physics = PHYS_Falling;
			Velocity.Z = (Velocity.Z == 0.0 ? Gravity * EdgeTime : Velocity.Z) + Gravity * GravityShare * DeltaSeconds;
		}
		return;
	}
	const auto Feels = [&](const FVector& From, const FVector& To, double& OutFree, FVector& OutNormal) { return Feel(World, Others, From, To, OutFree, OutNormal); };
	UE2NetScriptMovement::Slide(Feels, Place, Way, [](const FVector&) { return true; });
	if (Physics == PHYS_Swimming || Physics == PHYS_Flying)
	{
		return;
	}
	Physics = PHYS_Falling;
	Base = nullptr;
	Velocity.Z += bResting ? 0.0 : Gravity * GravityShare * DeltaSeconds;
	if (Velocity.Z < 0.0 && FindFloor(World, Others, LandReach))
	{
		Physics = PHYS_Walking;
		Velocity.Z = 0.0;
	}
}

void FUE2NetSimulatedPawn::Take(const UWorld& World, const FVector* Told, const FVector* Speed, bool bFirst)
{
	using namespace UE2NetSimulatedPawnLocal;
	Velocity = Speed ? *Speed : Velocity;
	if (!Told)
	{
		return;
	}
	Base = nullptr;
	const FVector Goal = *Told + Lift;
	bResting = Velocity.SizeSquared() <= FMath::Square(RestSpeed) + UE_KINDA_SMALL_NUMBER
		|| (!bFirst && !ArenaDamage::FitsBox(&World, Goal * ArenaUE2World::Scale, Half * ArenaUE2World::Scale, bVehicle));
	if (bFirst || bResting)
	{
		Place = *Told;
		return;
	}
	const FVector Off = Goal - Place;
	const double Far = Off.Size();
	Place = Far < Near ? Goal : Goal - Off * FMath::Min(0.5, Half.X / Far);
}

void FUE2NetSimulatedPawn::TakeOn(AActor& On, const FVector& Offset, const FVector* Speed)
{
	Velocity = Speed ? *Speed : Velocity;
	bResting = Velocity.SizeSquared() <= FMath::Square(UE2NetSimulatedPawnLocal::RestSpeed) + UE_KINDA_SMALL_NUMBER;
	Base = &On;
	BasePlace = On.GetActorLocation() / ArenaUE2World::Scale;
	Place = BasePlace + Offset;
}
