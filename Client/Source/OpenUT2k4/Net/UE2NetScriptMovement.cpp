#include "UE2NetScriptMovement.h"

#include "../ArenaDamage.h"
#include "../ArenaUE2World.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptCore.h"
#include "../UScript/UScriptRuntime.h"
#include "CollisionQueryParams.h"
#include "Engine/World.h"

namespace UE2NetScriptMovementLocal
{
	// EPhysics
	constexpr uint8 PHYS_None = 0;
	constexpr uint8 PHYS_Walking = 1;
	constexpr uint8 PHYS_Falling = 2;
	constexpr uint8 PHYS_Rotating = 5;
	constexpr uint8 PHYS_Projectile = 6;
	constexpr uint8 PHYS_MovingBrush = 8;
	/** Mover.MoverGlideType. */
	constexpr uint8 MV_GlideByTime = 1;
	/** What is no steeper is a floor (the normal's Z). */
	constexpr double MinFloorZ = 0.7;
	/** Steps that are no higher are walked up and down (units). */
	constexpr double StepHeight = 35.0;

	using USValues::Put;
	using USValues::Read;
	using USValues::ReadAt;

	FVector ToVector(const FUSVector& V)
	{
		return FVector(V.X, V.Y, V.Z);
	}

	/** One axis of a rotator on its way to Desired, by at most Step. */
	int32 TurnTo(int32 From, int32 Desired, int32 Step)
	{
		const int32 Way = int16(uint16(Desired - From));
		return FMath::Abs(Way) <= Step ? Desired : From + (Way > 0 ? Step : -Step);
	}

	/** bFixedRotationDir, bRotateToDesired. */
	void Turn(FUSObject* A, float DeltaSeconds, FUSEngineProps& P)
	{
		const FUSRotator Rate = Read<FUSRotator>(A, TEXT("RotationRate"));
		if (Rate.Pitch == 0 && Rate.Yaw == 0 && Rate.Roll == 0)
		{
			return;
		}
		const auto Step = [DeltaSeconds](int32 PerSecond) { return FMath::RoundToInt32(PerSecond * DeltaSeconds); };
		FUSRotator R = P.Rotation.Get<FUSRotator>(A);
		if (Read<uint32>(A, TEXT("bRotateToDesired")) != 0)
		{
			const FUSRotator Desired = Read<FUSRotator>(A, TEXT("DesiredRotation"));
			R.Pitch = TurnTo(R.Pitch, Desired.Pitch, FMath::Abs(Step(Rate.Pitch)));
			R.Yaw = TurnTo(R.Yaw, Desired.Yaw, FMath::Abs(Step(Rate.Yaw)));
			R.Roll = TurnTo(R.Roll, Desired.Roll, FMath::Abs(Step(Rate.Roll)));
		}
		else if (Read<uint32>(A, TEXT("bFixedRotationDir")) != 0)
		{
			R.Pitch += Step(Rate.Pitch);
			R.Yaw += Step(Rate.Yaw);
			R.Roll += Step(Rate.Roll);
		}
		P.Rotation.Set<FUSRotator>(A, R);
	}

	/** A Mover on its way to its next key (Mover.InterpolateTo), smoothly or not. Its angles don't take the short way round. */
	void GoToKey(FUSObject* A, float DeltaSeconds, FUSEngineProps& P)
	{
		if (Read<uint32>(A, TEXT("bInterpolating")) == 0)
		{
			return;
		}
		const float Way = FMath::Min(Read<float>(A, TEXT("PhysAlpha")) + Read<float>(A, TEXT("PhysRate")) * DeltaSeconds, 1.f);
		const float Share = Read<uint8>(A, TEXT("MoverGlideType")) == MV_GlideByTime ? FMath::SmoothStep(0.f, 1.f, Way) : Way;
		const int32 Key = Read<uint8>(A, TEXT("KeyNum"));
		const FVector From = ToVector(Read<FUSVector>(A, TEXT("OldPos")));
		const FVector To = ToVector(Read<FUSVector>(A, TEXT("BasePos"))) + ToVector(ReadAt<FUSVector>(A, TEXT("KeyPos"), Key));
		const FUSRotator Old = Read<FUSRotator>(A, TEXT("OldRot")), Base = Read<FUSRotator>(A, TEXT("BaseRot")), Turned = ReadAt<FUSRotator>(A, TEXT("KeyRot"), Key);
		const auto Angle = [Share](int32 Start, int32 Goal) { return Start + FMath::RoundToInt32(double(Goal - Start) * Share); };
		P.Location.Set<FUSVector>(A, FUSVector(FMath::Lerp(From, To, double(Share))));
		P.Rotation.Set<FUSRotator>(A, FUSRotator(Angle(Old.Pitch, Base.Pitch + Turned.Pitch), Angle(Old.Yaw, Base.Yaw + Turned.Yaw), Angle(Old.Roll, Base.Roll + Turned.Roll)));
		Put<float>(A, TEXT("PhysAlpha"), Way);
		if (Way >= 1.f)
		{
			Put<uint32>(A, TEXT("bInterpolating"), 0u);
			USActors::CallEvent(A, TEXT("KeyFrameReached"));
		}
	}

	/** What is in its way in the level (cm), as far as it has a size. */
	bool Trace(FUSObject* A, const UWorld& World, const FVector& From, const FVector& To, const FUSEngineProps& P, FHitResult& Hit)
	{
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(UE2NetScriptMovement), false);
		const double Radius = P.CollisionRadius.Get<float>(A), Height = P.CollisionHeight.Get<float>(A);
		if (Radius > 0.0 && Height > 0.0)
		{
			const FCollisionShape Box = FCollisionShape::MakeBox(FVector(Radius, Radius, Height) * ArenaUE2World::Scale);
			const bool bHit = World.SweepSingleByChannel(Hit, From, To, FQuat::Identity, ECC_WorldStatic, Box, Query);
			if (!bHit || !Hit.bStartPenetrating)
			{
				return bHit;
			}
			// (it was made partly inside of something)
			return World.LineTraceSingleByChannel(Hit, From, To, ECC_WorldStatic, Query);
		}
		return ArenaDamage::TraceLevel(&World, From, To, Query, Hit);
	}

	/** A mine runs: as fast as its script says, along the floor and as high above it as it is. Over an edge it falls. */
	void Walk(FUSObject* A, float DeltaSeconds, const UWorld& World, FUSEngineProps& P)
	{
		const FVector Way = ToVector(P.Velocity.Get<FUSVector>(A)) * FVector(DeltaSeconds, DeltaSeconds, 0.0) * ArenaUE2World::Scale;
		if (Way.IsNearlyZero())
		{
			return;
		}
		const FVector From = USUnits::FromUE2(P.Location.Get<FUSVector>(A)), Up(0.0, 0.0, StepHeight * ArenaUE2World::Scale);
		const auto FindFloor = [&](const FVector& Place, FHitResult& Floor)
		{
			return Trace(A, World, Place + Up, Place - Up, P, Floor) && Floor.ImpactNormal.Z >= MinFloorZ;
		};
		FHitResult Wall, Here, There;
		FVector To = From + Way;
		if (Trace(A, World, From + Up, To + Up, P, Wall) && !Wall.bStartPenetrating)
		{
			To = Wall.Location - Up - Way.GetSafeNormal() * 0.1;
		}
		if (!FindFloor(To, There))
		{
			P.Physics.Set<uint8>(A, PHYS_Falling);
		}
		else if (FindFloor(From, Here))
		{
			To.Z += There.Location.Z - Here.Location.Z;
		}
		P.Location.Set<FUSVector>(A, USUnits::ToUE2(To));
	}
}

void UE2NetScriptMovement::Move(FUSObject* A, float DeltaSeconds, const UWorld* World, FUSObject* Level, bool bThrough)
{
	using namespace UE2NetScriptMovementLocal;
	FUSEngineProps& P = USProps();
	const uint8 Physics = P.Physics.Get<uint8>(A);
	if (Physics == PHYS_MovingBrush && DeltaSeconds > 0.f)
	{
		GoToKey(A, DeltaSeconds, P);
		return;
	}
	if (!World || DeltaSeconds <= 0.f || (Physics != PHYS_Rotating && Physics != PHYS_Projectile && Physics != PHYS_Falling && Physics != PHYS_Walking))
	{
		return;
	}
	Turn(A, DeltaSeconds, P);
	if (Physics == PHYS_Walking)
	{
		Walk(A, DeltaSeconds, *World, P);
	}
	if (Physics == PHYS_Rotating || Physics == PHYS_Walking)
	{
		return;
	}

	// ---- how fast (units per second; what bounces falls with half the gravity) ----
	const bool bBounces = Read<uint32>(A, TEXT("bBounce")) != 0;
	const FVector Before = ToVector(P.Velocity.Get<FUSVector>(A));
	const FVector Acceleration = ToVector(P.Acceleration.Get<FUSVector>(A));
	FVector Speed = Before + Acceleration * DeltaSeconds;
	double Limit = 0.0;
	if (Physics == PHYS_Falling)
	{
		FUSObject* Volume = P.PhysicsVolume.Get<FUSObject*>(A);
		Speed += ToVector(Volume ? P.Gravity.Get<FUSVector>(Volume) : FUSVector(0.f, 0.f, -950.f)) * (bBounces ? 0.5 * DeltaSeconds : DeltaSeconds);
		Limit = Read<uint32>(A, TEXT("bIgnoreTerminalVelocity")) != 0 ? 0.0 : Read<float>(Volume, TEXT("TerminalVelocity"), 2500.f);
	}
	else if (!Acceleration.IsZero())
	{
		// (measured in UT2004: what is no Projectile gets no faster than its acceleration is large)
		Limit = A->IsA(FName(TEXT("Projectile"))) ? Read<float>(A, TEXT("MaxSpeed")) : Acceleration.Size();
	}
	if (Limit > 0.0 && Speed.SizeSquared() > FMath::Square(Limit))
	{
		Speed = Speed.GetSafeNormal() * Limit;
	}
	const auto SetSpeed = [A, &P](const FVector& V) { P.Velocity.Set<FUSVector>(A, FUSVector(float(V.X), float(V.Y), float(V.Z))); };
	SetSpeed(Speed);
	if (Read<uint32>(A, TEXT("bOrientToVelocity")) != 0 && !Speed.IsNearlyZero())
	{
		P.Rotation.Set<FUSRotator>(A, USUnits::ToUE2(Speed.Rotation()));
	}

	// ---- how far ----
	const FVector From = USUnits::FromUE2(P.Location.Get<FUSVector>(A));
	const FVector To = From + (Physics == PHYS_Falling ? (Before + Speed) * 0.5 : Speed) * (DeltaSeconds * ArenaUE2World::Scale);
	FHitResult Hit;
	if (bThrough || Read<uint32>(A, TEXT("bCollideWorld")) == 0 || From.Equals(To, UE_KINDA_SMALL_NUMBER) || !Trace(A, *World, From, To, P, Hit))
	{
		P.Location.Set<FUSVector>(A, USUnits::ToUE2(To));
		return;
	}
	P.Location.Set<FUSVector>(A, USUnits::ToUE2(Hit.Location + Hit.ImpactNormal * 0.5));
	const FUSVector Normal(float(Hit.ImpactNormal.X), float(Hit.ImpactNormal.Y), float(Hit.ImpactNormal.Z));
	const auto Tell = [A](const TCHAR* Event) { return USVM::FindFunction(A, FName(Event)); };
	if (Physics == PHYS_Falling && !bBounces && Hit.ImpactNormal.Z >= MinFloorZ)
	{
		if (FUSFunction* Landed = Tell(TEXT("Landed")))
		{
			FUSParms(Landed).Vector(Normal).Call(A);
		}
		if (!A->IsPendingKill() && P.Physics.Get<uint8>(A) == PHYS_Falling)
		{
			P.Physics.Set<uint8>(A, PHYS_None);
			SetSpeed(FVector::ZeroVector);
		}
		return;
	}
	if (FUSFunction* HitWall = Tell(TEXT("HitWall")))
	{
		FUSParms(HitWall).Vector(Normal).Object(Level).Call(A);
	}
	if (!bBounces && !A->IsPendingKill() && P.Physics.Get<uint8>(A) == Physics)
	{
		// along the wall from here
		const FVector Now = ToVector(P.Velocity.Get<FUSVector>(A));
		if (const double Into = Now | Hit.ImpactNormal; Into < 0.0)
		{
			SetSpeed(Now - Into * Hit.ImpactNormal);
		}
	}
}
