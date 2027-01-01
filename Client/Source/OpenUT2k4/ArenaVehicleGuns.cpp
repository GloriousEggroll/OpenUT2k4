#include "ArenaVehicleGuns.h"
#include "OpenUT2k4.h"
#include "ArenaProjectile.h"
#include "ArenaSPData.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"

namespace ArenaVehicleGunsLocal
{
	using ArenaUE2World::Scale;
	constexpr float Degrees = 360.f / 65536.f;

	FString Text(const FString& Class, const TCHAR* Name, int32 Index = 0)
	{
		const FString Value = ArenaSP::GetStockValue(Class, Name, Index);
		return Value == TEXT("None") ? FString() : Value;
	}

	float Number(const FString& Class, const TCHAR* Name, float Default)
	{
		const FString Value = Text(Class, Name);
		return Value.IsEmpty() ? Default : FCString::Atof(*Value);
	}

	bool Flag(const FString& Class, const TCHAR* Name)
	{
		return Text(Class, Name).ToBool();
	}

	FName Bone(const FString& Class, const TCHAR* Name)
	{
		const FString Value = Text(Class, Name);
		return Value.IsEmpty() ? FName() : FName(*Value);
	}

	/** A vector; what its text leaves out is 0. */
	FVector Vector(const FString& Class, const TCHAR* Name)
	{
		const FString Value = Text(Class, Name);
		return FVector(FCString::Atod(*ArenaSP::StructField(Value, TEXT("X"))), FCString::Atod(*ArenaSP::StructField(Value, TEXT("Y"))), FCString::Atod(*ArenaSP::StructField(Value, TEXT("Z"))));
	}

	/** Projectile.GetRange, and that of ONSPlasmaProjectile (UE2 units). */
	double GetRange(const FString& Projectile)
	{
		const double Life = Number(Projectile, TEXT("LifeSpan"), 0.f), Speed = Number(Projectile, TEXT("Speed"), 0.f), Most = Number(Projectile, TEXT("MaxSpeed"), 0.f);
		if (Life <= 0.0)
		{
			return 15000.0;
		}
		if (!ArenaSP::IsKindOf(Projectile, TEXT("Onslaught.ONSPlasmaProjectile")))
		{
			return Most * Life;
		}
		const double Thrust = Number(Projectile, TEXT("AccelerationMagnitude"), 0.f);
		if (Thrust == 0.0)
		{
			return Speed * Life;
		}
		const double Takes = (Most - Speed) / Thrust;
		return 0.5 * Thrust * Takes * Takes + Speed * Takes + Most * (Life - Takes);
	}

	FArenaVehicleGun ReadGun(const FString& Class)
	{
		FArenaVehicleGun Out;
		Out.Class = Class;
		const auto Is = [&Class](const TCHAR* Kind) { return ArenaSP::IsKindOf(Class, Kind); };
		Out.Kind = Is(TEXT("Onslaught.ONSRVWebLauncher")) ? FArenaVehicleGun::EKind::Web
			: Is(TEXT("Onslaught.ONSPRVSideGun")) ? FArenaVehicleGun::EKind::Mines
			: Is(TEXT("Onslaught.ONSPRVRearGun")) ? FArenaVehicleGun::EKind::Charged
			: Is(TEXT("Onslaught.ONSAttackCraftGun")) ? FArenaVehicleGun::EKind::Missiles
			: Is(TEXT("OnslaughtBP.ONSDualACSideGun")) ? FArenaVehicleGun::EKind::Volley
			: Is(TEXT("OnslaughtBP.ONSDualACGatlingGun")) ? FArenaVehicleGun::EKind::Decoys
			: Is(TEXT("OnslaughtBP.ONSShockTankCannon")) ? FArenaVehicleGun::EKind::Shield
			: Is(TEXT("OnslaughtFull.ONSMASRocketPack")) ? FArenaVehicleGun::EKind::Hunters
			: Is(TEXT("OnslaughtFull.ONSMASCannon")) ? FArenaVehicleGun::EKind::Implosion
			: Is(TEXT("OnslaughtFull.ONSHoverTank_IonPlasma_Weapon")) ? FArenaVehicleGun::EKind::Ion
			: Is(TEXT("OnslaughtBP.ONSArtilleryCannon")) ? FArenaVehicleGun::EKind::Mortar
			: Is(TEXT("OnslaughtBP.ONSArtillerySideGun")) ? FArenaVehicleGun::EKind::Mines : FArenaVehicleGun::EKind::Plain;
		FString Package, Name;
		if (Text(Class, TEXT("Mesh")).Split(TEXT("."), &Package, &Name))
		{
			Out.Mesh = FString::Printf(TEXT("SkeletalMeshes/%s/%s"), *Package, *Name.Replace(TEXT("."), TEXT("_")));
		}
		Out.Scale = Number(Class, TEXT("DrawScale"), 1.f);
		Out.YawBone = Bone(Class, TEXT("YawBone"));
		Out.PitchBone = Bone(Class, TEXT("PitchBone"));
		Out.FireBone = Bone(Class, TEXT("WeaponFireAttachmentBone"));
		Out.RiderBone = Bone(Class, TEXT("GunnerAttachmentBone"));
		const auto Turned = [](float Units) { return FRotator::NormalizeAxis(FMath::Fmod(Units, 65536.f) * Degrees); };
		const float YawFrom = Number(Class, TEXT("YawStartConstraint"), 0.f), YawTo = Number(Class, TEXT("YawEndConstraint"), 65535.f);
		const int32 Room = FMath::RoundToInt(YawTo - YawFrom) & 65535;
		Out.bLimitYaw = Room > 0 && Room < 65535;
		Out.YawFrom = Turned(YawFrom);
		Out.YawTo = Turned(YawTo);
		Out.PitchMost = Turned(Number(Class, TEXT("PitchUpLimit"), 18000.f));
		Out.PitchLeast = Turned(Number(Class, TEXT("PitchDownLimit"), 49153.f));
		Out.TurnRate = Number(Class, TEXT("RotationsPerSecond"), 0.75f) * 360.f;
		Out.bTurnsAtOnce = Flag(Class, TEXT("bInstantRotation"));
		Out.AimLock = Number(Class, TEXT("FireIntervalAimLock"), 0.f);
		Out.FireOffset = Number(Class, TEXT("WeaponFireOffset"), 0.f) * Scale;
		Out.DualOffset = Number(Class, TEXT("DualFireOffset"), 0.f) * Scale;
		Out.bOffsetTrace = Flag(Class, TEXT("bDoOffsetTrace"));
		Out.bInstant = Flag(Class, TEXT("bInstantFire"));
		Out.bShotsAim = Flag(Class, TEXT("bDualIndependantTargeting"));
		Out.Interval[0] = FMath::Max(Number(Class, TEXT("FireInterval"), 0.5f), 0.01f);
		Out.Interval[1] = Number(Class, TEXT("AltFireInterval"), 0.f);
		Out.Interval[1] = Out.Interval[1] > 0.01f ? Out.Interval[1] : Out.Interval[0]; // (PostBeginPlay)
		Out.Spread = Number(Class, TEXT("Spread"), 0.f);
		Out.DamageLeast = Number(Class, TEXT("DamageMin"), 6.f);
		Out.DamageMost = Number(Class, TEXT("DamageMax"), 6.f);
		Out.Range = Number(Class, TEXT("TraceRange"), 10000.f) * Scale;
		Out.Momentum = Number(Class, TEXT("Momentum"), 1.f) / 100.f * Scale; // (what it does to a player, who weighs 100)
		Out.DamageType = Text(Class, TEXT("DamageType"));
		Out.Projectile[0] = Text(Class, TEXT("ProjectileClass"));
		Out.Projectile[1] = Text(Class, TEXT("AltFireProjectileClass"));
		for (int32 i = 0; i < 2; ++i)
		{
			Out.TeamProjectile[i] = Text(Class, TEXT("TeamProjectileClasses"), i);
		}
		Out.AimRange = Out.bInstant ? Out.Range : (Out.Projectile[0].IsEmpty() ? 10000.0 : GetRange(Out.Projectile[0])) * Scale;
		if (Out.Kind == FArenaVehicleGun::EKind::Web)
		{
			Out.AimRange = 6000.0 * Scale; // (MaxRange)
			Out.FewestShots = Number(Class, TEXT("MinProjectiles"), 3.f);
			Out.MostShots = Number(Class, TEXT("MaxProjectiles"), 7.f);
			Out.Fan = Number(Class, TEXT("SpreadAngle"), 10.f);
			Out.InheritsVelocity = Number(Class, TEXT("InheritVelocityScale"), 0.f);
		}
		Out.MostHold = Number(Class, TEXT("MaxHoldTime"), 0.f);
		Out.LeastShare = Number(Class, TEXT("MinDamageScale"), 0.f);
		Out.LeastAim = Number(Class, TEXT("MinAim"), 1.f);
		Out.MostLoaded = int32(Number(Class, TEXT("MaxShotCount"), 0.f));
		Out.MostShield = Number(Class, TEXT("MaxShieldHealth"), 0.f);
		Out.FirstShield = Number(Class, TEXT("CurrentShieldHealth"), 0.f);
		Out.ShieldComesBack = Number(Class, TEXT("ShieldRechargeRate"), 0.f);
		Out.ShieldWaits = Number(Class, TEXT("MaxDelayTime"), 0.f);
		Out.BlastRadius = Number(Class, Out.Kind == FArenaVehicleGun::EKind::Ion ? TEXT("ShockRadius") : TEXT("DamageRadius"), 0.f) * Scale;
		Out.WaveSpeed = Number(Class, TEXT("ShockMomentum"), 0.f) * Scale;
		if (Out.Kind == FArenaVehicleGun::EKind::Hunters)
		{
			Out.LeastAim = Number(Class, TEXT("LockAim"), 1.f);
			Out.Range = Number(Class, TEXT("MaxLockRange"), 0.f) * Scale;
		}
		if (Out.Kind == FArenaVehicleGun::EKind::Mortar)
		{
			Out.LeastSpeed = Number(Class, TEXT("MinSpeed"), 0.f) * Scale;
			Out.MostSpeed = Number(Class, TEXT("MaxSpeed"), 0.f) * Scale;
			Out.SpeedError = Number(Class, TEXT("TrajectoryErrorFactor"), 0.f) * Scale;
			Out.FlightStep = FMath::Max(Number(Class, TEXT("TargetPredictionTimeStep"), 0.3f), 0.01f);
			Out.SplitsAt = Number(Class, TEXT("ExplodePointInTrajectory"), 0.8f);
			Out.CameraWait = Number(Class, TEXT("CameraLaunchWait"), 5.f);
			Out.FireAnimRate = 3.5f; // (FlashMuzzleFlash)
		}
		else if (Out.Kind == FArenaVehicleGun::EKind::Ion)
		{
			Out.FireAnimRate = 0.5f;
		}
		Out.bShowsCharge = Flag(Class, TEXT("bShowChargingBar"));
		for (int32 i = 0; i < 2; ++i)
		{
			Out.bOnRelease[i] = ArenaSP::StructField(Text(Class, TEXT("AIInfo"), i), TEXT("bFireOnRelease")).ToBool();
		}
		Out.Shake = FArenaViewShake(Vector(Class, TEXT("ShakeRotMag")), Vector(Class, TEXT("ShakeRotRate")), Number(Class, TEXT("ShakeRotTime"), 0.f),
			Vector(Class, TEXT("ShakeOffsetMag")), Vector(Class, TEXT("ShakeOffsetRate")), Number(Class, TEXT("ShakeOffsetTime"), 0.f));
		return Out;
	}

	FArenaVehicleSeat ReadSeat(const FString& Class)
	{
		FArenaVehicleSeat Out;
		Out.Class = Class;
		Out.bOtherMode = Flag(Class, TEXT("bHasAltFire"));
		// (AltFire of these three: PlayerController.ToggleZoom, ToggleZoomWithMax)
		Out.MostZoom = ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSHoverTank")) && !ArenaSP::IsKindOf(Class, TEXT("OnslaughtFull.ONSHoverTank_IonPlasma")) ? 0.5f
			: ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSStationaryWeaponPawn")) || ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSPRVRearGunPawn")) || ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSTankSecondaryTurretPawn")) ? 0.9f : 0.f;
		Out.CameraLookAt = Vector(Class, TEXT("TPCamLookat")) * Scale;
		Out.CameraAbove = Vector(Class, TEXT("TPCamWorldOffset")) * Scale;
		Out.CameraDistance = Number(Class, TEXT("TPCamDistance"), 600.f) * Scale;
		// (ApplyFireImpulse)
		Out.Recoil[0] = Flag(Class, TEXT("bHasFireImpulse")) ? Vector(Class, TEXT("FireImpulse")) : FVector::ZeroVector;
		Out.Recoil[1] = Flag(Class, TEXT("bHasAltFireImpulse")) ? Vector(Class, TEXT("AltFireImpulse")) : FVector::ZeroVector;
		Out.DriverDamage = Number(Class, TEXT("DriverDamageMult"), 1.f);
		Out.Entry = Vector(Class, TEXT("EntryPosition")) * Scale;
		Out.EntryRadius = Number(Class, TEXT("EntryRadius"), 100.f) * Scale;
		return Out;
	}

	bool ReadArms(const FString& Class, FArenaVehicleArms& Out)
	{
		if (Text(Class, TEXT("HealthMax")).IsEmpty())
		{
			return false; // (there is no such class, or none yet)
		}
		Out.Seats.Add(ReadSeat(Class));
		const auto NameIn = [](const FString& Item, const TCHAR* Key)
		{
			FString Value = ArenaSP::StructField(Item, Key), Path;
			if (Value.Split(TEXT("'"), nullptr, &Path))
			{
				Path.Split(TEXT("'"), &Value, nullptr); // (Class'Onslaught.ONSRVWebLauncher')
			}
			return Value == TEXT("None") ? FString() : Value;
		};
		if (const FString Own = Text(Class, TEXT("GunClass")); !Own.IsEmpty() && ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSStationaryWeaponPawn")))
		{
			Out.Seats[0].Gun = Out.Guns.Num();
			Out.Guns.Add(ReadGun(Own));
		}
		for (const FString& Item : ArenaSP::GetStockArray(Class, TEXT("DriverWeapons")))
		{
			if (const FString Gun = NameIn(Item, TEXT("WeaponClass")); !Gun.IsEmpty())
			{
				(Out.Seats[0].Gun == INDEX_NONE ? Out.Seats[0].Gun : Out.Seats[0].SecondGun) = Out.Guns.Num();
				FArenaVehicleGun& Its = Out.Guns.Add_GetRef(ReadGun(Gun));
				Its.At = FName(*NameIn(Item, TEXT("WeaponBone")));
			}
		}
		for (const FString& Item : ArenaSP::GetStockArray(Class, TEXT("PassengerWeapons")))
		{
			if (const FString Pawn = NameIn(Item, TEXT("WeaponPawnClass")); !Pawn.IsEmpty())
			{
				FArenaVehicleSeat& Seat = Out.Seats.Add_GetRef(ReadSeat(Pawn));
				Seat.At = FName(*NameIn(Item, TEXT("WeaponBone")));
				if (const FString Gun = Text(Pawn, TEXT("GunClass")); !Gun.IsEmpty())
				{
					Seat.Gun = Out.Guns.Num();
					FArenaVehicleGun& Its = Out.Guns.Add_GetRef(ReadGun(Gun));
					Its.At = Seat.At;
					Its.Seat = Out.Seats.Num() - 1;
				}
			}
		}
		for (const FArenaVehicleGun& Gun : Out.Guns)
		{
			UE_LOG(LogOpenUT2k4, Verbose, TEXT("Vehicle guns: %s seat %d: %s (%s) on %s, every %.2f / %.2f s, %s, pitch %.1f..%.1f, yaw %s %.1f..%.1f, %.0f deg/s%s, aims %.0f cm, shoots '%s' '%s', damage %.0f..%.0f %s"),
				*Class, Gun.Seat, *Gun.Class, *Gun.Mesh, *Gun.At.ToString(), Gun.Interval[0], Gun.Interval[1], Gun.bInstant ? TEXT("instant") : TEXT("projectile"), Gun.PitchLeast, Gun.PitchMost,
				Gun.bLimitYaw ? TEXT("limited") : TEXT("free"), Gun.YawFrom, Gun.YawTo, Gun.TurnRate, Gun.bTurnsAtOnce ? TEXT(" (at once)") : TEXT(""), Gun.AimRange, *Gun.GetProjectile(0, 1),
				*Gun.GetProjectile(1, 1), Gun.DamageLeast, Gun.DamageMost, *Gun.DamageType);
		}
		return true;
	}
}

FString FArenaVehicleGun::GetProjectile(int32 Mode, int32 Team) const
{
	const FString& OfTeam = TeamProjectile[Team == 1 ? 1 : 0];
	return Mode == 0 && !OfTeam.IsEmpty() ? OfTeam : Projectile[Mode == 1 ? 1 : 0];
}

const FArenaVehicleArms& ArenaVehicleGuns::Get(const FString& Class)
{
	// (in a node of its own each: who has one keeps it)
	static TMap<FString, TUniquePtr<FArenaVehicleArms>> Known;
	if (const TUniquePtr<FArenaVehicleArms>* const Found = Known.Find(Class))
	{
		return **Found;
	}
	TUniquePtr<FArenaVehicleArms> New = MakeUnique<FArenaVehicleArms>();
	if (!ArenaVehicleGunsLocal::ReadArms(Class, *New))
	{
		static const FArenaVehicleArms None;
		return None;
	}
	return *Known.Add(Class, MoveTemp(New));
}

void ArenaVehicleGuns::Turn(const FArenaVehicleGun& Gun, FArenaVehicleGunState& State, const FTransform& At, const FVector& From, const FVector& Target, double Now, float DeltaSeconds)
{
	const FVector Way = At.InverseTransformVectorNoScale(Target - From);
	if (Way.SizeSquared() < 1.0)
	{
		return;
	}
	// ONSWeapon.CurrentAim, as measured with the guns of all stock vehicles (AUE2NetVehicle::TurnGun): yaw and pitch go there each on its
	// own, and stop at their limits. Those of the pitch tilt with the vehicle
	const double FreeYaw = FMath::RadiansToDegrees(FMath::Atan2(Way.Y, Way.X)), FreePitch = FMath::RadiansToDegrees(FMath::Atan2(Way.Z, Way.Size2D()));
	const double Yaw = Gun.bLimitYaw ? FMath::Clamp(FreeYaw, double(Gun.YawFrom), double(Gun.YawTo)) : FreeYaw;
	const double Tilt = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(At.TransformVectorNoScale(FRotator(0.0, Yaw, 0.0).Vector()).Z, -1.0, 1.0)));
	const double Pitch = FMath::Clamp(FreePitch, Gun.PitchLeast + Tilt, Gun.PitchMost + Tilt);
	if (Now >= State.Turns)
	{
		const double Step = Gun.bTurnsAtOnce ? 360.0 : Gun.TurnRate * double(DeltaSeconds);
		const double Rest = Gun.bLimitYaw ? Yaw - State.Yaw : FRotator::NormalizeAxis(Yaw - State.Yaw);
		State.Yaw = FRotator::NormalizeAxis(State.Yaw + FMath::Clamp(Rest, -Step, Step));
		State.Pitch += FMath::Clamp(Pitch - State.Pitch, -Step, Step);
	}
	State.bOnTarget = FMath::Abs(FRotator::NormalizeAxis(FreeYaw - State.Yaw)) < 0.02 && FMath::Abs(FreePitch - State.Pitch) < 0.02;
}

const FArenaProjectileParams* ArenaVehicleGuns::ReadProjectile(const FString& Class)
{
	static TMap<FString, TUniquePtr<FArenaProjectileParams>> Known;
	if (const TUniquePtr<FArenaProjectileParams>* const Found = Known.Find(Class))
	{
		return Found->Get();
	}
	TUniquePtr<FArenaProjectileParams> New = MakeUnique<FArenaProjectileParams>();
	if (Class.IsEmpty() || !AArenaProjectile::ReadClass(Class, *New))
	{
		return nullptr;
	}
	const auto Number = [&Class](const TCHAR* Name) { return FCString::Atof(*ArenaSP::GetStockValue(Class, Name)); };
	if (ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSSkyMine")))
	{
		New->Kind = EArenaProjKind::ShockBall;
		New->bComboCore = New->bProjTarget = true;
		New->ComboDamage = Number(TEXT("ComboDamage"));
		New->ComboRadius = Number(TEXT("ComboRadius")) * ArenaUE2World::Scale;
		New->ComboMomentum = Number(TEXT("ComboMomentumTransfer")) / 100.f * ArenaUE2World::Scale;
		New->ComboAmmoCost = int32(Number(TEXT("ComboAmmoCost")));
		New->ComboType = TEXT("Onslaught.DamTypePRVCombo");
		New->ComboBy = ArenaSP::GetStockValue(Class, TEXT("ComboDamageType"));
		New->ChainReach = Number(TEXT("MaxChainReactionDist")) * ArenaUE2World::Scale;
		New->ChainDelay = Number(TEXT("ChainReactionDelay"));
	}
	else if (ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSAttackCraftMissle")))
	{
		New->Kind = EArenaProjKind::Rocket;
		New->SteerShare = 0.7f;
		New->bBlastInside = true;
	}
	else if (ArenaSP::IsKindOf(Class, TEXT("OnslaughtFull.ONSMASRocketProjectile")))
	{
		New->Kind = EArenaProjKind::Rocket;
		New->SteerShare = 0.75f;
	}
	else if (ArenaSP::IsKindOf(Class, TEXT("OnslaughtBP.ONSShockTankProjectile")))
	{
		New->Kind = EArenaProjKind::ShockBall;
		New->bComboCore = New->bProjTarget = true;
		New->ComboDamage = Number(TEXT("ComboDamage"));
		New->ComboRadius = Number(TEXT("ComboRadius")) * ArenaUE2World::Scale;
		New->ComboMomentum = Number(TEXT("ComboMomentumTransfer")) / 100.f * ArenaUE2World::Scale;
		New->ComboAmmoCost = int32(Number(TEXT("ComboAmmoCost")));
		New->ComboType = TEXT("OnslaughtBP.DamTypeShockTankShockBall");
	}
	else if (ArenaSP::IsKindOf(Class, TEXT("OnslaughtBP.ONSMortarShell")))
	{
		New->GravityScale = ArenaTuning::GravityScale;
		New->bNoTerminalVelocity = New->bProjTarget = true;
		New->LifeSpan = New->LifeSpan > 0.f ? New->LifeSpan : 36000.f; // (the camera's: as long as it likes)
	}
	else if (ArenaSP::IsKindOf(Class, TEXT("OnslaughtBP.ONSDecoy")))
	{
		New->GravityScale = ArenaTuning::BounceGravityScale;
		New->bNoTerminalVelocity = true;
	}
	return Known.Add(Class, MoveTemp(New)).Get();
}
