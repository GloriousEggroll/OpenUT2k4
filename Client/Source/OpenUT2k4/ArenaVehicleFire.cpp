// The guns of our own vehicles: who sits there aims, charges and shoots them as UT2004's classes do (ONSWeapon and its kin, ONSRV).
#include "ArenaONS_Vehicle.h"
#include "OpenUT2k4.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaBotController.h"
#include "ArenaCharacter.h"
#include "ArenaCommands.h"
#include "ArenaDamage.h"
#include "ArenaGameState.h"
#include "ArenaHitBoxes.h"
#include "ArenaPlayerController.h"
#include "ArenaProjectile.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaScriptEffects.h"
#include "ArenaSounds.h"
#include "ArenaSPData.h"
#include "ArenaUE2World.h"
#include "ArenaVehicleShots.h"
#include "ArenaViewShake.h"
#include "ArenaWebProjectile.h"
#include "Components/BoxComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Net/UE2ServerWorld.h"

namespace ArenaVehicleFireLocal
{
	using EKind = FArenaVehicleGun::EKind;
	using EFires = UArenaScriptEffects::EFires;

	bool IsPlaying(const UWorld& World)
	{
		const AArenaGameState* const State = World.GetGameState<AArenaGameState>();
		return !State || State->IsPlaying();
	}

	bool Is(const AActor& Vehicle, const TCHAR* Class)
	{
		return ArenaSP::IsKindOf(UArenaScriptEffects::GetClassOf(Vehicle), Class);
	}

	double GetRadius(const AActor& Actor)
	{
		return FCString::Atod(*ArenaSP::GetStockValue(UArenaScriptEffects::GetClassOf(Actor), TEXT("CollisionRadius"))) * ArenaUE2World::Scale;
	}

	/** What a missile follows (ONSAttackCraftGun): what flies, or hovers above the ground. */
	bool IsHunted(const AActor* Target)
	{
		const AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(Target);
		return Vehicle && !Vehicle->IsDestroyedVehicle() && (Vehicle->GetSpec().Mode == EArenaONS_DriveMode::Flyer || Vehicle->GetSpec().Mode == EArenaONS_DriveMode::Hover);
	}
}
using namespace ArenaVehicleFireLocal;

const FArenaVehicleArms& AArenaONS_Vehicle::GetArms() const
{
	const ArenaArtVehicles::FVehicleArt* const Art = UsesArtModel() ? ArenaArtVehicles::Find(VehicleType) : nullptr;
	const FArenaVehicleArms* const Own = Art ? &ArenaVehicleGuns::Get(Art->UE2Class) : nullptr;
	return Own && Own->Seats.Num() ? *Own : GetSpec().Arms;
}

FTransform AArenaONS_Vehicle::GetGunFrame(int32 Gun) const
{
	const USceneComponent* Its = ArtRig.GetGun(Gun);
	Its = Its ? Its : VisualRoot.Get();
	return Its ? FTransform(Its->GetComponentQuat(), Its->GetComponentLocation()) : GetActorTransform();
}

FVector AArenaONS_Vehicle::GetGunAim(int32 Gun) const
{
	const FArenaVehicleGunState* const State = GetGunState(Gun);
	return GetGunFrame(Gun).TransformVectorNoScale(State ? FRotator(State->Pitch, State->Yaw, 0.0).Vector() : FVector::ForwardVector);
}

FVector AArenaONS_Vehicle::GetFirePlace(int32 Gun) const
{
	const UPoseableMeshComponent* const Its = ArtRig.GetGun(Gun);
	if (Its && GetArms().Guns.IsValidIndex(Gun))
	{
		const FName Bone = ArenaRuntimeSkeletal::FindBone(*Its, GetArms().Guns[Gun].FireBone);
		return Bone.IsNone() ? Its->GetComponentLocation() : Its->GetSocketLocation(Bone);
	}
	const USceneComponent* const Barrel = GetArms().Guns.IsValidIndex(Gun) && GetArms().Guns[Gun].Seat > 0 ? RearBarrelRoot.Get() : VehicleType == EArenaONS_VehicleType::Bulwark ? BarrelRoot.Get() : VisualRoot.Get();
	return Barrel->GetComponentLocation();
}

float AArenaONS_Vehicle::GetCharge(int32 Gun) const
{
	const FArenaVehicleGunState* const State = GetGunState(Gun);
	const float Most = State ? GetArms().Guns[Gun].MostHold : 0.f;
	if (State && GetArms().Guns[Gun].Kind == EKind::Shield)
	{
		return FMath::Clamp(State->Shield / FMath::Max(GetArms().Guns[Gun].MostShield, 1.f), 0.f, 0.999f);
	}
	if (State && GetArms().Guns[Gun].Kind == EKind::Mortar)
	{
		return FMath::Clamp(1.f - float(State->Ready - GetWorld()->GetTimeSeconds()) / GetArms().Guns[Gun].Interval[0], 0.f, 1.f);
	}
	return State && State->bHeld && Most > 0.f ? FMath::Clamp(float(GetWorld()->GetTimeSeconds() - State->Since) / Most, 0.f, 1.f) : 0.f;
}

bool AArenaONS_Vehicle::IsOnTarget(int32 Seat) const
{
	const FArenaVehicleGunState* const State = GetGunState(GetGunOf(Seat));
	return State && State->bOnTarget;
}

void AArenaONS_Vehicle::RunSeat(int32 Seat, AController* By, bool bFire, bool bAltFire, const FVector& AimPoint, float DeltaSeconds)
{
	const FArenaVehicleArms& Arms = GetArms();
	if (!Arms.Seats.IsValidIndex(Seat) || !Buttons.IsValidIndex(Seat))
	{
		return;
	}
	const FArenaVehicleSeat& Its = Arms.Seats[Seat];
	FButtons& Held = Buttons[Seat];
	AArenaPlayerController* const Player = Cast<AArenaPlayerController>(By);
	if (Its.MostZoom > 0.f && Player && Player->IsLocalController() && bAltFire != Held.bAltFire)
	{
		// (AltFire of ONSHoverTank, ONSPRVRearGunPawn, ONSTankSecondaryTurretPawn)
		if (bAltFire)
		{
			Player->PressZoom(Its.MostZoom);
		}
		else
		{
			Player->ReleaseZoom();
		}
	}
	if (Seat == 0)
	{
		SetBlades(bAltFire && Is(*this, TEXT("Onslaught.ONSRV")));
		// ONSPRV.VehicleFire: its driver has no gun, both buttons are the horn
		if (By && !By->IsA<AArenaBotController>() && Its.Gun == INDEX_NONE && ((bFire && !Held.bFire) || (bAltFire && !Held.bAltFire)) && Is(*this, TEXT("Onslaught.ONSPRV")))
		{
			ArenaCommands::SoundHorn(*this, 0);
		}
	}
	const bool bMay = IsPlaying(*GetWorld());
	FPull Pull;
	Pull.bFire = bFire && bMay;
	Pull.bAlt = bAltFire && bMay;
	Pull.bFireNow = bFire && !Held.bFire && bMay;
	Pull.bAltNow = bAltFire && !Held.bAltFire && bMay;
	Pull.bAltLet = !bAltFire && Held.bAltFire;
	Held.bFire = bFire;
	Held.bAltFire = bAltFire;
	const int32 GunIndex = GetGunOf(Seat);
	if (!Guns.IsValidIndex(GunIndex))
	{
		return;
	}
	const FArenaVehicleGun& Gun = Arms.Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	const double Now = GetWorld()->GetTimeSeconds();
	ArenaVehicleGuns::Turn(Gun, State, GetGunFrame(GunIndex), GetFirePlace(GunIndex), GetSpecialAim(GunIndex, By, AimPoint), Now, DeltaSeconds);
	if (RunSpecial(Seat, GunIndex, By, Pull, AimPoint, DeltaSeconds))
	{
		return;
	}
	const int32 Mode = Pull.bFire ? 0 : Pull.bAlt && Its.bOtherMode ? 1 : -1;
	if (Mode != State.Mode)
	{
		if (State.Mode >= 0)
		{
			CeaseFire(GunIndex, By);
		}
		State.Mode = Mode;
	}
	if (Mode >= 0 && Now >= State.Ready)
	{
		FireGun(GunIndex, Mode, By, AimPoint);
	}
	if (State.bHeld && !State.bFull && Now - State.Since >= Gun.MostHold)
	{
		State.bFull = true;
		ShowGun(GunIndex, EFires::Charged, By);
	}
}

void AArenaONS_Vehicle::RestSeat(int32 Seat)
{
	if (Buttons.IsValidIndex(Seat))
	{
		Buttons[Seat] = FButtons();
	}
	if (Seat == 0)
	{
		SetBlades(false);
	}
	if (const int32 Gun = GetGunOf(Seat); Guns.IsValidIndex(Gun))
	{
		RestSpecial(Gun);
		CeaseFire(Gun);
		Guns[Gun].Mode = -1;
		Guns[Gun].bOnTarget = false;
	}
}

void AArenaONS_Vehicle::FireGun(int32 GunIndex, int32 Mode, AController* By, const FVector& AimPoint)
{
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	const double Now = GetWorld()->GetTimeSeconds();
	// ONSWeapon.AttemptFire
	State.Ready = Now + Gun.Interval[Mode];
	State.Turns = Now + Gun.Interval[Mode] * Gun.AimLock;
	if (Gun.IsHeld())
	{
		if (!State.bHeld)
		{
			State.bHeld = true;
			++State.Charges;
			State.bFull = false;
			State.Since = Now;
			ShowGun(GunIndex, EFires::Charge, By);
		}
		return;
	}
	FVector Way = GetGunAim(GunIndex);
	const FVector From = GetFirePlace(GunIndex) + Way.Rotation().RotateVector(FVector(Gun.FireOffset, Gun.DualOffset * State.Side, 0.0));
	State.Side = -State.Side;
	if (Gun.bShotsAim)
	{
		Way = (AimPoint - From).GetSafeNormal(UE_SMALL_NUMBER, Way);
	}
	FButtons& Held = Buttons[Gun.Seat];
	const bool bBeam = Gun.Kind == EKind::Mines && Mode == 1;
	if (bBeam)
	{
		// ONSPRVSideGun.AdjustAim, AltFire: at the one of its own mines that is nearest to where it points
		const AArenaProjectile* Best = Held.Mine.Get();
		double BestAim = Gun.LeastAim;
		if (State.Mines.IsValid() && !Best)
		{
			for (const TWeakObjectPtr<AArenaProjectile>& Mine : *State.Mines)
			{
				if (const double Aim = Mine.IsValid() ? (Mine->GetActorLocation() - From).GetSafeNormal() | Way : -1.0; Aim > BestAim)
				{
					Best = Mine.Get();
					BestAim = Aim;
				}
			}
		}
		Way = Best ? (Best->GetActorLocation() - From).GetSafeNormal() : Way;
		Held.Mine.Reset();
		Held.bSetOff = false;
	}
	if (Gun.Spread > 0.f)
	{
		Way = (Way + FMath::VRand() * FMath::FRand() * Gun.Spread).GetSafeNormal();
	}
	State.bFires = true;
	if (Gun.Kind == EKind::Implosion)
	{
		ShootImplosion(GunIndex, By, From, Way);
	}
	else if (Gun.IsInstant(Mode))
	{
		const FHitResult Shot = TraceGun(GunIndex, By, From, Way);
		ShowGun(GunIndex, Mode == 1 ? EFires::AltShot : EFires::Shot, By, Way, &Shot);
		if (bBeam)
		{
			UArenaScriptEffects::FActor Beam;
			Beam.Class = ArenaSP::GetStockValue(Gun.Class, TEXT("BeamEffectClass"));
			Beam.Location = From;
			Beam.Rotation = Way.Rotation();
			UArenaScriptEffects::FCall AimAt;
			AimAt.Function = TEXT("AimAt");
			const bool bWorld = Shot.bBlockingHit && !Cast<APawn>(Shot.GetActor()) && !Cast<AArenaProjectile>(Shot.GetActor());
			AimAt.Vectors = { (Shot.bBlockingHit ? FVector(Shot.ImpactPoint) : FVector(Shot.TraceEnd)) / ArenaUE2World::Scale, bWorld ? FVector(Shot.ImpactNormal) : FVector::ZeroVector };
			if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this))
			{
				Effects->Spawn(Beam, MakeConstArrayView(&AimAt, 1));
			}
			UE2ServerHooks::Beam(*this, Beam.Class, From, Way.Rotation(), TEXT("mSpawnVecA"), AimAt.Vectors[0], 1.f);
		}
		else if (Gun.Kind == EKind::Decoys || (Shot.bBlockingHit && !Cast<ACharacter>(Shot.GetActor())))
		{
			ShowGun(GunIndex, EFires::Hit, By, Way, &Shot); // (players bleed: that belongs to the damage; ONSDualACGatlingGun: its beam)
		}
	}
	else if (AArenaProjectile* const Shot = ShootProjectile(GunIndex, Mode, By, From, Way))
	{
		ShowGun(GunIndex, Mode == 1 ? EFires::AltShot : EFires::Shot, By, Way);
		if (Gun.Kind == EKind::Mines && By && By->IsA<AArenaBotController>())
		{
			// SetComboTarget
			const AArenaONS_VehicleSeat* const Seat = GetSeatPawn(Gun.Seat);
			Held.Mine = Shot;
			Held.MineFor = Seat ? Seat->AITarget : AITarget;
		}
	}
	ArenaViewShake::WeaponShakeView(By, Gun.Shake);
	Recoil(GunIndex, Mode, From, Way);
}

void AArenaONS_Vehicle::CeaseFire(int32 GunIndex, AController* By)
{
	if (!Guns.IsValidIndex(GunIndex))
	{
		return;
	}
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	if (State.bHeld)
	{
		State.bHeld = false;
		const float Share = Gun.MostHold > 0.f ? FMath::Clamp(float(GetWorld()->GetTimeSeconds() - State.Since) / Gun.MostHold, 0.f, 1.f) : 1.f;
		if (!By || bWrecked)
		{
			ShowGun(GunIndex, EFires::Stop); // (he is gone)
			return;
		}
		const FVector Way = GetGunAim(GunIndex);
		const FVector From = GetFirePlace(GunIndex) + Way.Rotation().RotateVector(FVector(Gun.FireOffset, Gun.DualOffset * State.Side, 0.0));
		State.Ready = GetWorld()->GetTimeSeconds() + Gun.Interval[0];
		if (Gun.Kind == EKind::Web)
		{
			AArenaWebProjectile::Launch(*this, Gun, *By, From, Way, int32(Gun.FewestShots + (Gun.MostShots - Gun.FewestShots) * Share));
			ShowGun(GunIndex, EFires::Release, By, Way);
		}
		else
		{
			const float Part = FMath::Max(Share, Gun.LeastShare);
			const FHitResult Shot = TraceGun(GunIndex, By, From, Way, Part);
			ShowGun(GunIndex, EFires::Release, By, Way, &Shot, 2.f - Part);
			// ONSPRVRearGun.SpawnBeamEffect
			const FVector End = (Shot.bBlockingHit ? FVector(Shot.ImpactPoint) : FVector(Shot.TraceEnd)) / ArenaUE2World::Scale;
			UArenaScriptEffects::FActor Beam;
			Beam.Class = ArenaSP::GetStockValue(Gun.Class, TEXT("BeamEffectClass"));
			Beam.Location = From;
			Beam.Rotation = Way.Rotation();
			Beam.Values.Emplace(TEXT("HitLocation"), FString::Printf(TEXT("(X=%f,Y=%f,Z=%f)"), End.X, End.Y, End.Z));
			UArenaScriptEffects::FCall Calls[2];
			Calls[0].Function = TEXT("SetDrawScale");
			Calls[0].Numbers = { Part };
			Calls[1].Function = TEXT("SetupBeam");
			if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this))
			{
				Effects->Spawn(Beam, Calls);
			}
			UE2ServerHooks::Beam(*this, Beam.Class, From, Way.Rotation(), TEXT("HitLocation"), End, Part);
			if (Shot.bBlockingHit && !Cast<ACharacter>(Shot.GetActor()))
			{
				ShowGun(GunIndex, EFires::Hit, By, Way, &Shot);
			}
		}
		ArenaViewShake::WeaponShakeView(By, Gun.Shake);
	}
	else if (State.bFires)
	{
		ShowGun(GunIndex, EFires::Stop);
	}
	State.bFires = false;
}

FVector AArenaONS_Vehicle::GetShotStart(const FVector& From, const FVector& Way, const FVector2D* Size) const
{
	// (TraceThisActor, from outside back to the muzzle)
	const FVector Out = From + Way * GetRadius(*this) * 1.5;
	FVector Start = Size ? From + Way * Size->X * 1.1 : From;
	double Nearest = TNumericLimits<double>::Max();
	const FCollisionShape Shape = Size ? FCollisionShape::MakeBox(FVector(Size->X, Size->X, Size->Y).ComponentMax(FVector(0.1))) : FCollisionShape();
	for (UBoxComponent* const Part : HitBoxes)
	{
		FHitResult Hit;
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleMuzzle), false);
		if (Part && (Size ? Part->SweepComponent(Hit, Out, From, FQuat::Identity, Shape) : Part->LineTraceComponent(Hit, Out, From, Query)) && !Hit.bStartPenetrating && Hit.Distance < Nearest)
		{
			Nearest = Hit.Distance;
			Start = Size ? FVector(Hit.Location) : FVector(Hit.ImpactPoint);
		}
	}
	return Start;
}

FHitResult AArenaONS_Vehicle::TraceGun(int32 GunIndex, AController* By, const FVector& From, const FVector& Way, float Share)
{
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	UWorld* const World = GetWorld();
	const FVector Start = Gun.bOffsetTrace ? GetShotStart(From, Way, nullptr) : From;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleGun), false, this);
	AddIgnoredActors(Query);
	FHitResult Hit;
	if (!ArenaDamage::TraceShot(World, Start, Start + Way * Gun.Range, Query, Hit))
	{
		Hit.TraceEnd = Start + Way * Gun.Range;
		return Hit;
	}
	const AArenaCharacter* const Rider = GetSeatCharacter(Gun.Seat);
	if (AArenaProjectile* const Mine = Cast<AArenaProjectile>(Hit.GetActor()))
	{
		if (Mine->GetParams().bComboCore && Mine->GetParams().ComboBy == Gun.DamageType)
		{
			Mine->TriggerCombo(By, true);
		}
		else
		{
			Mine->TakeProjectileDamage(By, false);
		}
	}
	else if (AActor* const Victim = Hit.GetActor(); Victim && !(Victim->IsA<AArenaONS_PowerNode>() && Is(*this, TEXT("Onslaught.ONSStationaryWeaponPawn")))) // (ONSManualGun.TraceFire)
	{
		const int32 Least = int32(Gun.DamageLeast * Share), Most = int32(Gun.DamageMost * Share);
		FArenaHitInfo Info;
		Info.WeaponName = GetVehicleName();
		Info.DamageType = Gun.DamageType;
		Info.HitLocation = Hit.ImpactPoint;
		Info.Momentum = Way * Gun.Momentum * Share;
		ArenaDamage::ApplyDamage(Victim, float(Least + (Most > Least ? FMath::RandHelper(Most - Least) : 0)) * (Rider ? Rider->GetDamageScale() : 1.f), By, this, Info);
	}
	return Hit;
}

AArenaProjectile* AArenaONS_Vehicle::ShootProjectile(int32 GunIndex, int32 Mode, AController* By, const FVector& From, const FVector& Way)
{
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	const FString Class = Gun.GetProjectile(Mode, Team);
	FArenaProjectileParams Params;
	FVector2D Size = FVector2D::ZeroVector;
	if (const FArenaProjectileParams* const Known = ArenaVehicleGuns::ReadProjectile(Class))
	{
		Params = *Known;
		Size = FVector2D(Known->CollisionRadius, FCString::Atod(*ArenaSP::GetStockValue(Class, TEXT("CollisionHeight"))) * ArenaUE2World::Scale);
	}
	Params.WeaponName = GetVehicleName();
	if (Gun.Kind == EKind::Hunters)
	{
		Params.SeekTarget = FindHunted(GunIndex, By, From, Way);
	}
	if (Gun.Kind == EKind::Missiles && Mode == 1)
	{
		// ONSAttackCraftGun.AltFire
		const auto Sees = [this](const AActor& Other)
		{
			FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleMissile), false, this);
			Query.AddIgnoredActor(&Other);
			return !GetWorld()->LineTraceTestByObjectType(GetActorLocation(), Other.GetActorLocation(), FCollisionObjectQueryParams(ECC_WorldStatic), Query);
		};
		if (By && By->IsA<AArenaBotController>())
		{
			AActor* const Its = AITarget.Get();
			Params.SeekTarget = IsHunted(Its) && Sees(*Its) ? Its : nullptr;
		}
		else
		{
			double BestAim = Gun.LeastAim;
			for (TActorIterator<AArenaONS_Vehicle> It(GetWorld()); It; ++It)
			{
				const double Aim = (It->GetActorLocation() - From).GetSafeNormal() | Way;
				if (*It != this && It->GetTeam() != Team && IsHunted(*It) && Aim > BestAim && Sees(**It))
				{
					Params.SeekTarget = *It;
					BestAim = Aim;
				}
			}
		}
	}
	const FTransform Place(Way.Rotation(), Gun.bOffsetTrace ? GetShotStart(From, Way, &Size) : From);
	const TSubclassOf<AArenaProjectile> Kind = Gun.Kind == EKind::Shield ? AArenaTankBall::StaticClass() : Gun.Kind == EKind::Decoys ? AArenaDecoy::StaticClass() : AArenaProjectile::StaticClass();
	AArenaProjectile* const Shot = GetWorld()->SpawnActorDeferred<AArenaProjectile>(Kind, Place, this, this, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (Shot)
	{
		const AArenaCharacter* const Rider = GetSeatCharacter(Gun.Seat);
		Shot->Init(Params, By, Rider ? Rider->GetDamageScale() : 1.f);
		if (Gun.Kind == EKind::Mines)
		{
			State.Mines = State.Mines.IsValid() ? State.Mines : MakeShared<TArray<TWeakObjectPtr<AArenaProjectile>>>();
			State.Mines->RemoveAll([](const TWeakObjectPtr<AArenaProjectile>& Mine) { return !Mine.IsValid(); });
			State.Mines->Add(Shot);
			Shot->LaidMines = State.Mines;
		}
		Shot->FinishSpawning(Place);
	}
	return Shot;
}

void AArenaONS_Vehicle::Recoil(int32 GunIndex, int32 Mode, const FVector& From, const FVector& Way)
{
	const FArenaVehicleSeat& Its = GetArms().Seats[GetArms().Guns[GunIndex].Seat];
	if (!Its.Recoil[Mode].IsZero())
	{
		Push(Way.Rotation().RotateVector(Its.Recoil[Mode]), From);
	}
}

bool AArenaONS_Vehicle::ShowGun(int32 GunIndex, UArenaScriptEffects::EFires What, AController* By, const FVector& Direction, const FHitResult* Shot, float Pitch)
{
	if (Guns.IsValidIndex(GunIndex))
	{
		// (FlashMuzzleFlash, TraceFire, CeaseFire)
		FArenaVehicleGunState& Its = Guns[GunIndex];
		if (What == EFires::Shot || What == EFires::AltShot || What == EFires::Release)
		{
			++Its.Shots;
			if (Shot)
			{
				++Its.Hits;
				Its.LastHit = Shot->bBlockingHit ? FVector(Shot->ImpactPoint) : FVector(Shot->TraceEnd);
			}
			UE2ServerHooks::VehicleShot(*this, GunIndex, What == EFires::AltShot ? 1 : 0, Pitch);
			if (GetArms().Guns[GunIndex].FireAnimRate > 0.f)
			{
				PlayAnimOf(GunIndex, TEXT("Fire"), GetArms().Guns[GunIndex].FireAnimRate);
			}
		}
		else if (What == EFires::Stop)
		{
			Its.Shots = Its.Hits = 0;
		}
	}
	UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
	UArenaScriptEffects::FGun Gun;
	if (!Effects || !DescribeGun(GunIndex, Gun, By, Direction, Shot, Pitch))
	{
		return false;
	}
	// (ONSDualACGatlingGun.TraceFire: no normal of what is not the level)
	const bool bFlat = Shot && Shot->bBlockingHit && !(GetArms().Guns[GunIndex].Kind == EKind::Decoys && (Cast<APawn>(Shot->GetActor()) || Cast<AArenaProjectile>(Shot->GetActor())));
	return Effects->RunGun(Gun, What, Guns[GunIndex].Script, bFlat ? FVector(Shot->ImpactNormal) : FVector::ZeroVector, Shot ? Shot->GetActor() : nullptr);
}

// =============================================================================================
// Who sits in it is hurt
// =============================================================================================

bool AArenaONS_Vehicle::IsHeadShot(const FVector& Place, const FVector& Way) const
{
	const AArenaCharacter* const Driver = GetSeatCharacter(0);
	const TOptional<FVector> Head = Driver && ArtRig.IsValid() && ArtRig.Riders.Num() ? ArtRig.Riders[0].GetHead() : TOptional<FVector>();
	const bool bBike = Is(*this, TEXT("Onslaught.ONSHoverBike"));
	if (!Head.IsSet() || !(bBike || Is(*this, TEXT("Onslaught.ONSRV"))) || (bBike && FMath::Abs(FVector(Way.X, Way.Y, 0.0) | GetActorForwardVector()) >= 0.7))
	{
		return false; // (the fans of a Manta are before him)
	}
	return Driver->IsHeadshotUE2(Place, Way, &Head.GetValue());
}

void AArenaONS_Vehicle::HurtRiders(const FVector& Origin, float Damage, float Radius, float Momentum, AController* By, AActor* Causer, const FArenaHitInfo& Info)
{
	for (int32 Seat = 0; Seat < GetNumSeats() && !bWrecked; ++Seat)
	{
		const AArenaCharacter* const Who = GetSeatCharacter(Seat);
		if (!Who)
		{
			continue;
		}
		const TOptional<FVector> Sits = ArtRig.IsValid() && ArtRig.Riders.IsValidIndex(Seat) ? ArtRig.Riders[Seat].GetSeat() : TOptional<FVector>();
		const FVector At = Sits.Get(Who->GetPlace()), Way = (At - Origin).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
		const float Share = 1.f - FMath::Max(0.f, float(FVector::Dist(At, Origin)) - Who->GetHalfWidth()) / Radius;
		if (Share > 0.f)
		{
			FArenaHitInfo Its = Info;
			Its.Momentum = Way * Momentum * Share;
			Its.HitLocation = At - 0.5 * (Who->GetHalfHeight() + Who->GetHalfWidth()) * Way;
			HurtRider(Seat, FMath::FloorToFloat(Damage * Share), By, Causer, Its);
		}
	}
}

void AArenaONS_Vehicle::HurtRider(int32 Seat, float Damage, AController* By, AActor* Causer, const FArenaHitInfo& Info)
{
	AArenaCharacter* const Who = GetSeatCharacter(Seat);
	AController* const Its = GetSeatController(Seat);
	const float Share = GetArms().Seats.IsValidIndex(Seat) ? GetArms().Seats[Seat].DriverDamage : 1.f;
	const float Left = FMath::FloorToFloat(Damage * Share);
	if (!HasAuthority() || !Who || Left <= 0.f || (By && By != Its && ArenaONS::TeamOfController(By) == Team))
	{
		return;
	}
	const float Before = Who->Health;
	Who->ReceiveArenaDamage(Left, By, Causer, Info);
	if (AArenaPlayerController* const Player = Cast<AArenaPlayerController>(Its); Player && Who->Health > 0.f && Who->Health < Before)
	{
		Player->NotifyTookDamage(Causer ? Causer->GetActorLocation() : FVector(Info.HitLocation), Before - Who->Health);
	}
}

void AArenaONS_Vehicle::RiderDied(AArenaCharacter& Who)
{
	for (int32 Seat = 0; Seat < GetNumSeats(); ++Seat)
	{
		if (GetSeatCharacter(Seat) == &Who)
		{
			const TOptional<FTransform> Sat = ArtRig.IsValid() && ArtRig.Riders.IsValidIndex(Seat) ? ArtRig.Riders[Seat].GetPlace() : TOptional<FTransform>();
			LeaveSeat(Seat, true);
			Who.KilledInside = UArenaScriptEffects::GetClassOf(*this);
			if (ArtRig.IsValid())
			{
				Who.KilledSeat = AArenaCharacter::FKilledSeat{ Sat, GetVelocity() };
			}
			return;
		}
	}
}

// =============================================================================================
// The blades of a Scorpion
// =============================================================================================

void AArenaONS_Vehicle::SetBlades(bool bOut)
{
	if (bOut == bBladesOut)
	{
		return;
	}
	// ONSRV.VehicleFire, VehicleCeaseFire
	const double Now = GetWorld()->GetTimeSeconds();
	bBladesOut = bOut;
	BladesSince = Now;
	if (!(bBladeBroken[0] && bBladeBroken[1]) && Now - LastBladeSound[bOut ? 1 : 0] > 0.1)
	{
		LastBladeSound[bOut ? 1 : 0] = Now;
		const FString Sound = ArenaSP::GetStockValue(UArenaScriptEffects::GetClassOf(*this), bOut ? TEXT("ArmExtendSound") : TEXT("ArmRetractSound"));
		ArenaSounds::Play(GetWorld(), ArenaRuntimeContent::LoadSoundByObjectPath(Sound), GetActorLocation(), 2.f, 300.f);
		UE2ServerHooks::VehicleSound(*this, Sound, 2.f);
	}
}

void AArenaONS_Vehicle::RunBlades()
{
	if (!bBladesOut || !ArtRig.IsValid() || !IsPlaying(*GetWorld()))
	{
		return;
	}
	const FString Class = UArenaScriptEffects::GetClassOf(*this);
	const TCHAR* const Bones[2][2] = { { TEXT("CarRShoulder"), TEXT("RightBladeDummy") }, { TEXT("CarLShoulder"), TEXT("LeftBladeDummy") } };
	for (int32 Side = 0; Side < 2; ++Side)
	{
		if (bBladeBroken[Side])
		{
			continue;
		}
		const FVector From = ArtRig.Chassis->GetSocketLocation(Bones[Side][0]), To = ArtRig.Chassis->GetSocketLocation(Bones[Side][1]);
		FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleBlade), false, this);
		AddIgnoredActors(Query);
		FHitResult Hit;
		if (!ArenaDamage::TraceShot(GetWorld(), From, To, Query, Hit) || Cast<AArenaProjectile>(Hit.GetActor()))
		{
			continue;
		}
		if (AArenaCharacter* const Victim = Cast<AArenaCharacter>(Hit.GetActor()))
		{
			FArenaHitInfo Info;
			Info.WeaponName = GetVehicleName();
			Info.DamageType = TEXT("Onslaught.DamTypeONSRVBlade");
			Info.HitLocation = Hit.ImpactPoint;
			Info.Momentum = GetVelocity() / Karma.TimeScale; // (Velocity * 100, of who weighs that much)
			ArenaDamage::ApplyDamage(Victim, 1000.f, GetController(), this, Info);
			continue;
		}
		// (BladeBreakOff)
		bBladeBroken[Side] = true;
		ArenaSounds::Play(GetWorld(), ArenaRuntimeContent::LoadSoundByObjectPath(ArenaSP::GetStockValue(Class, TEXT("BladeBreakSound"))), GetActorLocation(), 2.f, 300.f);
		UArenaScriptEffects::SpawnAt(this, Side == 0 ? TEXT("Onslaught.ONSRVRightBladeBreakOffEffect") : TEXT("Onslaught.ONSRVLeftBladeBreakOffEffect"), GetActorLocation(), GetActorRotation(), this);
	}
}

// =============================================================================================
// Bots
// =============================================================================================

void AArenaONS_Vehicle::ChooseFire(int32 Seat, AController& Who, AActor* Target, const FVector& AimPoint, bool& bOutFire, bool& bOutAltFire)
{
	const FArenaVehicleArms& Arms = GetArms();
	if (!Buttons.IsValidIndex(Seat) || !Guns.IsValidIndex(GetGunOf(Seat)))
	{
		return;
	}
	const FArenaVehicleSeat& Its = Arms.Seats[Seat];
	const int32 GunIndex = GetGunOf(Seat);
	const FArenaVehicleGun& Gun = Arms.Guns[GunIndex];
	FButtons& Held = Buttons[Seat];
	const float Now = GetWorld()->GetTimeSeconds();
	const AArenaBotController* const Bot = Cast<AArenaBotController>(&Who);
	const float Skill = Bot ? Bot->GetSkill() : 4.f;
	const FVector From = GetFirePlace(GunIndex);
	if (bWantsShield && Seat == 0 && Guns[GunIndex].Shield > 0.f)
	{
		// (FireWeaponAt)
		bWantsShield = false;
		Held.bWill[0] = false;
		Held.bWill[1] = true;
		Held.NextThought = Now + 1.2f - 0.09f * FMath::Min(10.f, Skill);
	}
	if (AArenaProjectile* const Mine = Held.Mine.Get(); Mine && !Held.bSetOff)
	{
		// ONSSkyMine.WaitForCombo
		const AActor* const For = Held.MineFor.Get();
		const double Reach = Mine->GetParams().ComboRadius, Size = For ? GetRadius(*For) : 0.0, Dist = For ? FVector::Dist(For->GetActorLocation(), Mine->GetActorLocation()) : 0.0;
		const bool bPast = For && (Mine->GetVelocity() | (For->GetActorLocation() - Mine->GetActorLocation())) <= 0.0;
		Held.bSetOff = For && (bPast ? Dist <= Reach + Size : Dist <= 0.5 * Reach + Size);
		if (!For || (bPast && !Held.bSetOff))
		{
			Held.Mine.Reset();
		}
		if (Held.bSetOff)
		{
			Held.bWill[0] = false;
			Held.bWill[1] = true;
			Held.NextThought = Now + 1.f;
		}
	}
	if (!Target && !Held.bSetOff)
	{
		Held.bWill[0] = Held.bWill[1] = false;
	}
	else if (Now >= Held.NextThought && Target)
	{
		// Bot.TimedFireWeaponAtEnemy, WeaponFireAgain, ShouldFireAgain
		const bool bFires = Held.bWill[0] || Held.bWill[1];
		const FString Info = ArenaSP::GetStockValue(Gun.Class, TEXT("AIInfo"), Held.bWill[1] && Its.bOtherMode ? 1 : 0);
		const FString Again = ArenaSP::StructField(Info, TEXT("RefireRate"));
		const bool bMay = Gun.Kind == EKind::Mortar || (FVector::Dist(From, AimPoint) < Gun.AimRange && (bFires || Guns[GunIndex].bOnTarget || (GetGunAim(GunIndex) | (AimPoint - From).GetSafeNormal()) > 0.998));
		const bool bGoesOn = !bFires || FMath::FRand() < (Again.IsEmpty() ? 0.95f : FCString::Atof(*Again)) || (!Gun.IsHeld() && !Target->IsA<APawn>());
		Held.bWill[0] = Held.bWill[1] = false;
		Held.NextThought = Now + (bMay && bGoesOn ? 1.2f - 0.09f * FMath::Min(10.f, Skill) : 0.1f);
		if (bMay && bGoesOn)
		{
			// (ChooseFireAt, BestMode)
			const bool bFlies = Gun.Kind == EKind::Missiles && IsHunted(Target) && FMath::FRand() < 0.3f + 0.1f * Skill;
			const int32 Mode = bFlies ? 1 : ChooseSpecial(GunIndex, Who, *Target);
			Held.bWill[0] = Mode == 0;
			Held.bWill[1] = Mode == 1;
			Held.bWill[1] |= Seat == 0 && Is(*this, TEXT("Onslaught.ONSRV")) && Target->IsA<AArenaCharacter>() && FVector::Dist(Target->GetActorLocation(), GetActorLocation()) < 1500.0 * ArenaUE2World::Scale;
		}
	}
	bOutFire = Held.bWill[0];
	bOutAltFire = Held.bWill[1];
}
