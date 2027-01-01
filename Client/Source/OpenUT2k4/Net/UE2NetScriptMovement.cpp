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
	constexpr uint8 PHYS_Flying = 4;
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
	void TurnActor(FUSObject* A, float DeltaSeconds, FUSEngineProps& P)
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
	/** True: it is there. */
	bool GoToKey(FUSObject* A, float DeltaSeconds, const FUSEngineProps& P)
	{
		if (Read<uint32>(A, TEXT("bInterpolating")) == 0)
		{
			return false;
		}
		const float Way = FMath::Min(Read<float>(A, TEXT("PhysAlpha")) + Read<float>(A, TEXT("PhysRate")) * DeltaSeconds, 1.f);
		const float Share = Read<uint8>(A, TEXT("MoverGlideType")) == MV_GlideByTime ? FMath::SmoothStep(0.f, 1.f, Way) : Way;
		const int32 Key = Read<uint8>(A, TEXT("KeyNum"));
		const FVector From = ToVector(Read<FUSVector>(A, TEXT("OldPos")));
		const FVector To = ToVector(Read<FUSVector>(A, TEXT("BasePos"))) + ToVector(ReadAt<FUSVector>(A, TEXT("KeyPos"), Key));
		const FUSRotator Old = Read<FUSRotator>(A, TEXT("OldRot")), Base = Read<FUSRotator>(A, TEXT("BaseRot")), Turned = ReadAt<FUSRotator>(A, TEXT("KeyRot"), Key);
		const auto Angle = [Share](int32 Start, int32 Goal) { return Start + FMath::RoundToInt32(double(Goal - Start) * Share); };
		if (!P.Base.Get<FUSObject*>(A)) // (measured in UT2004's opening: one that rides on something stays where that takes it, its keys go by all the same)
		{
			P.Location.Set<FUSVector>(A, FUSVector(FMath::Lerp(From, To, double(Share))));
			P.Rotation.Set<FUSRotator>(A, FUSRotator(Angle(Old.Pitch, Base.Pitch + Turned.Pitch), Angle(Old.Yaw, Base.Yaw + Turned.Yaw), Angle(Old.Roll, Base.Roll + Turned.Roll)));
		}
		Put<float>(A, TEXT("PhysAlpha"), Way);
		return Way >= 1.f;
	}

	/** bCollideWorld: the level and its movers, but nobody who is in it. A dead body doesn't hold up what flies out of it. */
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

	/** What is in its way in the level (cm), as far as it has a size. */
	bool Trace(FUSObject* A, const UWorld& World, const FVector& From, const FVector& To, const FUSEngineProps& P, FHitResult& Hit)
	{
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(UE2NetScriptMovement), false);
		const double Radius = P.CollisionRadius.Get<float>(A), Height = P.CollisionHeight.Get<float>(A);
		if (Radius > 0.0 && Height > 0.0)
		{
			const FCollisionShape Box = FCollisionShape::MakeBox(FVector(Radius, Radius, Height) * ArenaUE2World::Scale);
			const bool bHit = World.SweepSingleByChannel(Hit, From, To, FQuat::Identity, ECC_WorldStatic, Box, Query, OfLevel());
			if (!bHit || !Hit.bStartPenetrating)
			{
				return bHit;
			}
			// (it was made partly inside of something)
			return World.LineTraceSingleByChannel(Hit, From, To, ECC_WorldStatic, Query, OfLevel());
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

namespace UE2NetScriptMovementLocal
{
	FUSVector ToScript(const FVector& V)
	{
		return FUSVector(float(V.X), float(V.Y), float(V.Z));
	}
}

double UE2NetScriptMovement::Push(FFeel Feel, FVector& Place, const FVector& Way, FVector& OutNormal)
{
	constexpr double Ahead = 2.0;
	const double Length = Way.Size();
	if (Length < UE_KINDA_SMALL_NUMBER)
	{
		return 1.0;
	}
	const FVector Dir = Way / Length;
	double Free = 0.0;
	if (!Feel(Place, Place + Dir * (Length + Ahead), Free, OutNormal))
	{
		Place += Way;
		return 1.0;
	}
	Free = FMath::Clamp(Free - Ahead, 0.0, Length);
	Place += Dir * Free;
	return Free / Length;
}

bool UE2NetScriptMovement::Slide(FFeel Feel, FVector& Place, const FVector& Way, TFunctionRef<bool(const FVector&)> Meets)
{
	FVector Wall, Other;
	const double Gone = Push(Feel, Place, Way, Wall);
	if (Gone >= 1.0 || !Meets(Wall))
	{
		return false;
	}
	FVector Rest = (Way - Wall * (Way | Wall)) * (1.0 - Gone);
	if ((Rest | Way) < 0.0)
	{
		return true;
	}
	const double Slid = Push(Feel, Place, Rest, Other);
	if (Slid >= 1.0)
	{
		return true;
	}
	if (!Meets(Other))
	{
		return false;
	}
	const FVector Edge = (Wall ^ Other).GetSafeNormal();
	Rest = (Wall | Other) <= 0.0 ? Edge * (Rest | Edge) * (1.0 - Slid) : (Rest - Other * (Rest | Other)) * (1.0 - Slid);
	if ((Rest | Way) > 0.0)
	{
		Push(Feel, Place, Rest, Other);
	}
	return true;
}

void UE2NetScriptMovement::HoldSpeed(FUSObject& Pawn)
{
	using namespace UE2NetScriptMovementLocal;
	const FVector Speed = ToVector(USProps().Velocity.Get<FUSVector>(&Pawn));
	if (const double Least = Read<float>(&Pawn, TEXT("MinFlySpeed")); Speed.SizeSquared() < FMath::Square(Least))
	{
		USProps().Velocity.Set<FUSVector>(&Pawn, ToScript(Speed.GetSafeNormal() * Least));
	}
}

void UE2NetScriptMovement::Fly(FUSObject* A, float DeltaSeconds, const UWorld& World, FUSObject* Level)
{
	using namespace UE2NetScriptMovementLocal;
	const FUSEngineProps& P = USProps();
	const FVector Half(P.CollisionRadius.Get<float>(A), P.CollisionRadius.Get<float>(A), P.CollisionHeight.Get<float>(A));
	const FString Asker = A->Class ? A->Class->GetPathName() : FString();
	Fly(A, DeltaSeconds, [&](const FVector& Here, const FVector& There, double& OutFree, FVector& OutNormal)
	{
		constexpr double S = ArenaUE2World::Scale;
		FHitResult Hit;
		if (!ArenaDamage::TraceBox(&World, Here * S, There * S, Half * S, FCollisionQueryParams(SCENE_QUERY_STAT(UE2NetScriptPush), false), Hit, false, Asker))
		{
			return false;
		}
		OutFree = Hit.Distance / S;
		OutNormal = Hit.ImpactNormal;
		return true;
	}, [&](const FVector& Normal)
	{
		if (FUSFunction* const HitWall = USVM::FindFunction(A, FName(TEXT("HitWall"))))
		{
			FUSParms(HitWall).Vector(ToScript(Normal)).Object(Level).Call(A);
		}
	});
}

void UE2NetScriptMovement::Fly(FUSObject* A, float DeltaSeconds, FFeel Feel, TFunctionRef<void(const FVector&)> Tell)
{
	using namespace UE2NetScriptMovementLocal;
	FUSEngineProps& P = USProps();
	// (measured: it is rounded to what a client can tell its server, tenths of a unit, towards 0)
	FVector Thrust = ToVector(P.Acceleration.Get<FUSVector>(A));
	Thrust = FVector(FMath::TruncToDouble(Thrust.X * 10.0), FMath::TruncToDouble(Thrust.Y * 10.0), FMath::TruncToDouble(Thrust.Z * 10.0)) * 0.1;
	P.Acceleration.Set<FUSVector>(A, ToScript(Thrust));

	// calcVelocity as physFlying calls it: half of the volume's FluidFriction (UArenaCharacterMovement::CalcVelocity)
	FUSObject* const Volume = P.PhysicsVolume.Get<FUSObject*>(A);
	const double Drag = FMath::Min(DeltaSeconds * 0.5 * (Volume ? Read<float>(Volume, TEXT("FluidFriction"), 0.3f) : 0.3f), 1.0);
	FVector Speed = ToVector(P.Velocity.Get<FUSVector>(A));
	Speed -= (Speed - Thrust.GetSafeNormal() * Speed.Size()) * Drag;
	// (measured on flying monsters: who is led by the computer goes only as fast as it is told to, in the air as on the ground)
	static const FName Player(TEXT("PlayerController"));
	const FUSObject* const Controller = Read<FUSObject*>(A, TEXT("Controller"));
	const bool bLed = Controller && !Controller->IsA(Player);
	const float Share = bLed ? FMath::Clamp(Read<float>(A, TEXT("DesiredSpeed"), 1.f), 0.f, 1.f) : 1.f;
	Speed = (Speed * (1.0 - Drag) + Thrust * DeltaSeconds).GetClampedToMaxSize(Read<float>(A, TEXT("AirSpeed")) * Share);
	// (Pawn.MinFlySpeed, measured on AS-MotherShip: what the computer flies is never slower. 38,000 frames within 0.1 units/s)
	if (const double Least = bLed ? Read<float>(A, TEXT("MinFlySpeed"), 0.f) : 0.0; Speed.SizeSquared() < FMath::Square(Least) && !Speed.IsNearlyZero())
	{
		Speed = Speed.GetSafeNormal() * Least;
	}
	P.Velocity.Set<FUSVector>(A, ToScript(Speed));
	HoldSpeed(*A);
	Speed = ToVector(P.Velocity.Get<FUSVector>(A));

	const FVector From = ToVector(P.Location.Get<FUSVector>(A)), Way = Speed * DeltaSeconds;
	if (Read<uint32>(A, TEXT("bCollideWorld"), 1u) == 0)
	{
		P.Location.Set<FUSVector>(A, ToScript(From + Way));
		return;
	}
	FVector Place = From;
	const bool bAlong = Slide(Feel, Place, Way, [&](const FVector& Normal)
	{
		P.Location.Set<FUSVector>(A, ToScript(Place));
		Tell(Normal);
		return !A->IsPendingKill() && P.Physics.Get<uint8>(A) == PHYS_Flying;
	});
	if (!A->IsPendingKill() && P.Physics.Get<uint8>(A) == PHYS_Flying)
	{
		P.Location.Set<FUSVector>(A, ToScript(Place));
		if (bAlong)
		{
			P.Velocity.Set<FUSVector>(A, ToScript((Place - From) / DeltaSeconds));
		}
	}
}

FVector UE2NetScriptMovement::Speed(FUSObject* A, float DeltaSeconds, FUSObject* Level)
{
	using namespace UE2NetScriptMovementLocal;
	const FUSEngineProps& P = USProps();
	const uint8 Physics = P.Physics.Get<uint8>(A);
	// (units per second; "How things fall" in Docs/UE2Net.md)
	const bool bBounces = Read<uint32>(A, TEXT("bBounce")) != 0;
	const FVector Before = ToVector(P.Velocity.Get<FUSVector>(A));
	const FVector Acceleration = ToVector(P.Acceleration.Get<FUSVector>(A));
	FVector Fast = Before + Acceleration * DeltaSeconds;
	double Limit = 0.0;
	if (Physics == PHYS_Falling)
	{
		FUSObject* const Volume = P.PhysicsVolume.Get<FUSObject*>(A);
		FUSObject* const Usual = Level ? P.PhysicsVolume.Get<FUSObject*>(Level) : nullptr;
		const FVector Pull = ToVector(Volume ? P.Gravity.Get<FUSVector>(Volume) : FUSVector(0.f, 0.f, -950.f));
		const bool bWater = Volume && Read<uint32>(Volume, TEXT("bWaterVolume")) != 0;
		const bool bOwnGravity = Volume && Usual && Volume != Usual && Pull.Z != ToVector(P.Gravity.Get<FUSVector>(Usual)).Z;
		const double Friction = (bWater ? 2.0 : bOwnGravity ? 1.0 : 0.0) * (bBounces ? 0.5 : 1.0) * Read<float>(Volume, TEXT("FluidFriction"), 0.f);
		const bool bHalf = bBounces || (bOwnGravity && !bWater && A->IsA(FName(TEXT("Pawn"))));
		Fast = Before * (1.0 - FMath::Min(Friction * DeltaSeconds, 1.0)) + (Pull + Acceleration) * (bHalf ? 0.5 * DeltaSeconds : DeltaSeconds);
		Limit = bBounces || Read<uint32>(A, TEXT("bIgnoreTerminalVelocity")) != 0 ? 0.0 : Read<float>(Volume, TEXT("TerminalVelocity"), 2500.f);
	}
	else if (!Acceleration.IsZero())
	{
		// (measured in UT2004: what is no Projectile gets no faster than its acceleration is large)
		Limit = A->IsA(FName(TEXT("Projectile"))) ? Read<float>(A, TEXT("MaxSpeed")) : Acceleration.Size();
	}
	const FVector Step = (Before + Fast) * 0.5; // (the limit is for what it ends with)
	if (Limit > 0.0 && Fast.SizeSquared() > FMath::Square(Limit))
	{
		Fast = Fast.GetSafeNormal() * Limit;
	}
	P.Velocity.Set<FUSVector>(A, ToScript(Fast));
	if (Read<uint32>(A, TEXT("bOrientToVelocity")) != 0 && !Fast.IsNearlyZero())
	{
		P.Rotation.Set<FUSRotator>(A, USUnits::ToUE2(Fast.Rotation()));
	}
	return Physics == PHYS_Falling ? Step : Fast;
}

void UE2NetScriptMovement::ToKey(FUSObject* A, float DeltaSeconds, bool& bOutArrived)
{
	bOutArrived = UE2NetScriptMovementLocal::GoToKey(A, DeltaSeconds, USProps());
}

void UE2NetScriptMovement::Turn(FUSObject* A, float DeltaSeconds)
{
	UE2NetScriptMovementLocal::TurnActor(A, DeltaSeconds, USProps());
}

void UE2NetScriptMovement::Move(FUSObject* A, float DeltaSeconds, const UWorld* World, FUSObject* Level, bool bThrough)
{
	using namespace UE2NetScriptMovementLocal;
	FUSEngineProps& P = USProps();
	const uint8 Physics = P.Physics.Get<uint8>(A);
	if (Physics == PHYS_MovingBrush && DeltaSeconds > 0.f)
	{
		if (GoToKey(A, DeltaSeconds, P))
		{
			Put<uint32>(A, TEXT("bInterpolating"), 0u);
			USActors::CallEvent(A, TEXT("KeyFrameReached"));
		}
		return;
	}
	const bool bFlies = Physics == PHYS_Flying && A->IsA(FName(TEXT("Pawn"))); // (nobody else does)
	if (!World || DeltaSeconds <= 0.f || (!bFlies && Physics != PHYS_Rotating && Physics != PHYS_Projectile && Physics != PHYS_Falling && Physics != PHYS_Walking))
	{
		return;
	}
	if (bFlies)
	{
		// (measured in UT2004: a fighter that is shot down asks for a spin, but nothing turns a pawn without a controller)
		Fly(A, DeltaSeconds, *World, Level);
		return;
	}
	Turn(A, DeltaSeconds);
	if (Physics == PHYS_Walking)
	{
		Walk(A, DeltaSeconds, *World, P);
	}
	if (Physics == PHYS_Rotating || Physics == PHYS_Walking)
	{
		return;
	}

	const bool bBounces = Read<uint32>(A, TEXT("bBounce")) != 0;
	const FVector Step = Speed(A, DeltaSeconds, Level);
	const auto SetSpeed = [A, &P](const FVector& V) { P.Velocity.Set<FUSVector>(A, FUSVector(float(V.X), float(V.Y), float(V.Z))); };

	// ---- how far ----
	const FVector From = USUnits::FromUE2(P.Location.Get<FUSVector>(A));
	const FVector To = From + Step * (DeltaSeconds * ArenaUE2World::Scale);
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
