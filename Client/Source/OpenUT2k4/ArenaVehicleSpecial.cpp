// The guns of our own vehicles that are more than guns: those of the Cicada, the Paladin, the Leviathan, the SPMA and the ion tank (OnslaughtBP, OnslaughtFull).
#include "ArenaONS_Vehicle.h"
#include "OpenUT2k4.h"
#include "ArenaBotController.h"
#include "ArenaCharacter.h"
#include "ArenaDamage.h"
#include "ArenaEmitters.h"
#include "ArenaMessages.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaPlayerController.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaScriptEffects.h"
#include "ArenaSounds.h"
#include "ArenaSPData.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaVehicleShots.h"
#include "ArenaViewShake.h"
#include "ArenaWeaponActors.h"
#include "ArenaWorldZones.h"
#include "Components/BoxComponent.h"
#include "Animation/AnimSequence.h"
#include "Components/PoseableMeshComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "Net/UE2ServerWorld.h"
#include "TimerManager.h"

namespace ArenaVehicleSpecialLocal
{
	using ArenaUE2World::Scale;
	using EKind = FArenaVehicleGun::EKind;
	using EFires = UArenaScriptEffects::EFires;

	constexpr double Unfold[2] = { 3.46, 2.873 }, Fold[2] = { 2.3, 4.03 };

	bool IsBot(const AController* Who)
	{
		return Who && Who->IsA<AArenaBotController>();
	}

	void Deny(const UWorld* World, const AController* Who)
	{
		if (Who && Who->IsA<APlayerController>())
		{
			ArenaMessages::PlaySound(World, TEXT("MenuSounds.Denied1"), ArenaMessages::FTo::One(Who));
		}
	}

	FVector GetGravity(const AActor& At)
	{
		const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(&At);
		return (Zones && Zones->HasVolumes() ? Zones->GetGravityAt(At.GetActorLocation()) : FVector(0.0, 0.0, At.GetWorld()->GetGravityZ())) * ArenaTuning::GravityScale;
	}

	double GetSight(const AActor& From)
	{
		const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(&From);
		const AArenaZoneInfo* const Zone = Zones ? Zones->GetZoneAt(From.GetActorLocation()) : nullptr;
		return (Zone ? double(Zone->DistanceFogEnd) : 16000.0) * Scale;
	}
}
using namespace ArenaVehicleSpecialLocal;

int32 AArenaONS_Vehicle::GetGunOf(int32 Seat) const
{
	const FArenaVehicleArms& Arms = GetArms();
	if (!Arms.Seats.IsValidIndex(Seat))
	{
		return INDEX_NONE;
	}
	// (SetActiveWeapon)
	const FArenaVehicleSeat& Its = Arms.Seats[Seat];
	const bool bSecond = Its.SecondGun != INDEX_NONE && Arms.Guns[Its.SecondGun].Kind == EKind::Implosion && (PutUp == EPutUp::Yes || PutUp == EPutUp::Folds);
	return bSecond ? Its.SecondGun : Its.Gun;
}

int32 AArenaONS_Vehicle::FindSpecial(EKind Kind) const
{
	const FArenaVehicleArms& Arms = GetArms();
	return Arms.Guns.IndexOfByPredicate([Kind](const FArenaVehicleGun& Gun) { return Gun.Seat == 0 && Gun.Kind == Kind; });
}

bool AArenaONS_Vehicle::DescribeGun(int32 GunIndex, UArenaScriptEffects::FGun& Out, AController* By, const FVector& Direction, const FHitResult* Shot, float Pitch) const
{
	USceneComponent* const Barrel = ArtRig.GetGun(GunIndex);
	if (!Guns.IsValidIndex(GunIndex) || !Barrel)
	{
		return false;
	}
	Out.Class = GetArms().Guns[GunIndex].Class;
	Out.Body = Barrel;
	Out.Vehicle = By && By->GetPawn() ? By->GetPawn() : this;
	Out.Direction = Direction;
	Out.Target = !Shot ? Barrel->GetComponentLocation() + Direction * 10000.0 : Shot->bBlockingHit ? FVector(Shot->ImpactPoint) : FVector(Shot->TraceEnd);
	Out.Team = Team;
	Out.Side = -Guns[GunIndex].Side; // (the next one leaves the other barrel)
	Out.Pitch = Pitch;
	return true;
}

void AArenaONS_Vehicle::TellGun(int32 GunIndex, FName Function, const TCHAR* Property, const FString& Value)
{
	UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
	UArenaScriptEffects::FGun Gun;
	if (Effects && DescribeGun(GunIndex, Gun, nullptr, GetGunAim(GunIndex), nullptr, 1.f))
	{
		if (Property)
		{
			Effects->SetValue(Guns[GunIndex].Script, Property, Value);
		}
		Effects->TellGun(Gun, Function, Guns[GunIndex].Script);
	}
}

void AArenaONS_Vehicle::PlayOf(int32 GunIndex, const FString& Sound, float Volume, float Radius, float Pitch)
{
	const FString Class = GetArms().Guns.IsValidIndex(GunIndex) ? GetArms().Guns[GunIndex].Class : FString();
	const auto Default = [&Class](const TCHAR* Name, float Else)
	{
		const FString Text = ArenaSP::GetStockValue(Class, Name);
		return Text.IsEmpty() ? Else : FCString::Atof(*Text);
	};
	Volume = Volume < 0.f ? Default(TEXT("TransientSoundVolume"), 0.3f) : Volume;
	Radius = Radius < 0.f ? Default(TEXT("TransientSoundRadius"), 300.f) : Radius;
	ArenaSounds::Play(GetWorld(), ArenaRuntimeContent::LoadSoundByObjectPath(Sound), GetGunFrame(GunIndex).GetLocation(), Volume, Radius, Pitch);
	UE2ServerHooks::VehicleSound(*this, Sound, Volume, Radius);
}

void AArenaONS_Vehicle::PlayAnimOf(int32 GunIndex, const TCHAR* Anim, float Rate)
{
	if (Guns.IsValidIndex(GunIndex))
	{
		Guns[GunIndex].Anim = Anim;
		Guns[GunIndex].AnimSince = GetWorld()->GetTimeSeconds();
		Guns[GunIndex].AnimRate = Rate;
	}
}

double AArenaONS_Vehicle::GetAnimLength(int32 GunIndex, const TCHAR* Anim) const
{
	const FString Class = GunIndex == INDEX_NONE ? UArenaScriptEffects::GetClassOf(*this) : GetArms().Guns.IsValidIndex(GunIndex) ? GetArms().Guns[GunIndex].Class : FString();
	FString Mesh = ArenaSP::GetStockValue(Class, TEXT("Mesh"));
	int32 From = INDEX_NONE;
	if (Mesh.FindChar(TEXT('\''), From))
	{
		Mesh = Mesh.Mid(From + 1).LeftChop(1); // (SkeletalMesh'ONSFullAnimations.MASchassis')
	}
	const UAnimSequence* const Sequence = Mesh.IsEmpty() ? nullptr : ArenaRuntimeSkeletal::LoadAnimationByObjectPath(Mesh, Anim);
	return Sequence ? double(Sequence->GetPlayLength()) : 0.0;
}

FVector AArenaONS_Vehicle::FindMark(const FVector& From, const FVector& Way) const
{
	const FVector End = From + Way * GetSight(*this);
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleMark), false, this);
	AddIgnoredActors(Query);
	FHitResult Hit;
	return ArenaDamage::TraceShot(GetWorld(), From, End, Query, Hit) ? FVector(Hit.ImpactPoint) : End;
}

FVector AArenaONS_Vehicle::GetSpecialAim(int32 GunIndex, const AController* By, const FVector& AimPoint) const
{
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	const FArenaVehicleGunState& State = Guns[GunIndex];
	constexpr double Far = 100000.0;
	if (Gun.Kind == EKind::Implosion && PutUp != EPutUp::Yes)
	{
		return GetFirePlace(GunIndex) + GetGunFrame(GunIndex).GetUnitAxis(EAxis::X) * Far; // (bForceCenterAim)
	}
	if (Gun.Kind == EKind::Mortar)
	{
		// ONSArtillery.Tick: CustomAim
		if (IsBot(By))
		{
			const AActor* const Target = AITarget.Get();
			const double Yaw = Target ? (Target->GetActorLocation() - GetActorLocation()).Rotation().Yaw : GetGunAim(GunIndex).Rotation().Yaw;
			const double Pitch = State.MarkPitch < 360.0 ? State.MarkPitch : GetGunAim(GunIndex).Rotation().Pitch;
			return GetFirePlace(GunIndex) + FRotator(Pitch, Yaw, 0.0).Vector() * Far;
		}
		if (State.Camera.IsValid())
		{
			constexpr double Pitch = 12000.0 * 360.0 / 65536.0;
			return GetFirePlace(GunIndex) + FRotator(Pitch, State.AimYaw, 0.0).Vector() * Far;
		}
	}
	return AimPoint;
}

bool AArenaONS_Vehicle::RunSpecial(int32 Seat, int32 GunIndex, AController* By, FPull& Pull, const FVector& AimPoint, float DeltaSeconds)
{
	const FArenaVehicleArms& Arms = GetArms();
	const FArenaVehicleGun& Gun = Arms.Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	FButtons& Held = Buttons[Seat];
	const double Now = GetWorld()->GetTimeSeconds();
	switch (Gun.Kind)
	{
	case EKind::Volley:
	{
		// ONSDualACSideGun.AttemptFire, WeaponCeaseFire
		if (const int32 Second = Arms.Seats[Seat].SecondGun; Guns.IsValidIndex(Second))
		{
			ArenaVehicleGuns::Turn(Arms.Guns[Second], Guns[Second], GetGunFrame(Second), GetFirePlace(Second), AimPoint, Now, DeltaSeconds);
		}
		if (By)
		{
			State.For = By;
		}
		const auto LetGo = [&]
		{
			if (State.Loaded > 0 && !State.bEmpties)
			{
				State.bEmpties = true;
				State.NextOut = Now + 0.1;
			}
		};
		if (Pull.bAltLet)
		{
			LetGo();
		}
		if (Pull.bFire)
		{
			if (IsBot(By))
			{
				AIRise = 0.f;
			}
			if (State.Loaded == 0 && Now >= State.Ready)
			{
				FireBothOfVolley(false, By, true);
			}
		}
		else if (Pull.bAlt)
		{
			if (IsBot(By))
			{
				const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleRise), false, this);
				AIRise = AIRise.Get(0.f) <= 0.f && ArenaDamage::IsFree(GetWorld(), GetActorLocation(), GetActorLocation() - FVector(0.0, 0.0, 500.0 * Scale), Query) ? -0.5f : 1.f;
			}
			if (!State.bLocked && State.Loaded == 0)
			{
				// ChangeTargetLock
				State.bLocked = true;
				State.Locked = FindMark(GetFirePlace(GunIndex), GetGunAim(GunIndex));
				const FVector At = State.Locked / Scale;
				TellGun(GunIndex, TEXT("SpawnTargetBeam"), TEXT("LockedTarget"), FString::Printf(TEXT("(X=%f,Y=%f,Z=%f)"), At.X, At.Y, At.Z));
			}
			if (!State.bEmpties && Now >= State.Ready)
			{
				if (State.Loaded < Gun.MostLoaded)
				{
					++State.Loaded;
					PlayOf(GunIndex, TEXT("CicadaSnds.Missile.MissileLoad"));
					State.Ready = Now + Gun.Interval[1];
				}
				else
				{
					LetGo();
				}
			}
		}
		return true;
	}
	case EKind::Shield:
		// ONSShockTankCannon.AttemptFire, CeaseAltFire
		if (Pull.bAlt)
		{
			State.ShieldDown = Now;
			if (!State.bShieldUp && State.Shield > 0.f)
			{
				SetShield(GunIndex, true);
			}
		}
		else if (Pull.bAltLet)
		{
			SetShield(GunIndex, false);
		}
		if (Pull.bFire && IsBot(By) && State.bShieldUp && (!AITarget.IsValid() || FVector::Dist(AITarget->GetActorLocation(), GetActorLocation()) > 900.0 * Scale))
		{
			SetShield(GunIndex, false);
		}
		Pull.bAlt = false;
		return false;
	case EKind::Hunters:
	case EKind::Implosion:
		if (Arms.Seats[Seat].SecondGun != INDEX_NONE)
		{
			RunPutUp(By, Pull);
			// (bWeaponIsFiring)
			Held.bPulls = Pull.bFire && (Held.bPulls || (Pull.bFireNow && (PutUp == EPutUp::No || PutUp == EPutUp::Yes)));
			Pull.bFire = Held.bPulls && PutUp != EPutUp::Folds;
			Pull.bAlt = false;
		}
		return false;
	case EKind::Ion:
	{
		// ONSHoverTank_IonPlasma_Weapon
		const bool bHolds = Pull.bFire;
		if (State.bHeld && !bHolds)
		{
			RestSpecial(GunIndex);
			PlayOf(GunIndex, TEXT("WeaponSounds.TranslocatorModuleRegeneration"), FCString::Atof(*ArenaSP::GetStockValue(Gun.Class, TEXT("FireSoundVolume"))) / 255.f);
			State.Ready = Now + Gun.Interval[0];
		}
		else if (State.bHeld && Now - State.Since >= Gun.MostHold)
		{
			RestSpecial(GunIndex);
			State.Ready = Now + Gun.Interval[0];
			ShootIon(GunIndex, By);
		}
		else if (bHolds && !State.bHeld && Now >= State.Ready)
		{
			State.bOther = false;
			State.bHeld = true;
			State.Since = Now;
			State.Ready = Now + Gun.Interval[0];
			ArenaSounds::FHum Hum;
			Hum.Sound = ArenaSP::GetStockValue(Gun.Class, TEXT("ChargingSound"));
			Hum.Radius = FCString::Atof(*ArenaSP::GetStockValue(Gun.Class, TEXT("SoundRadius")));
			Hum.Pitch = uint8(FCString::Atoi(*ArenaSP::GetStockValue(Gun.Class, TEXT("SoundPitch"))));
			if (const FString Volume = ArenaSP::GetStockValue(Gun.Class, TEXT("SoundVolume")); !Volume.IsEmpty())
			{
				Hum.Volume = uint8(FCString::Atoi(*Volume));
			}
			USceneComponent* const Its = ArtRig.GetGun(GunIndex);
			AArenaAmbientSound::Play(State.Hum, Its ? *Its : *VisualRoot, Hum);
			UArenaScriptEffects::FActor Laser;
			Laser.Class = TEXT("OnslaughtFull.FX_IonPlasmaTank_AimLaser");
			Laser.Location = GetFirePlace(GunIndex);
			Laser.Rotation = GetGunAim(GunIndex).Rotation();
			Laser.Instigator = this;
			if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this))
			{
				Effects->Keep(Laser, State.AimLaser, [Me = TWeakObjectPtr<AArenaONS_Vehicle>(this), GunIndex](FArenaKeptEffect& Out)
				{
					FVector From, To;
					if (!Me.IsValid() || !Me->GetLaser(GunIndex, From, To))
					{
						return false;
					}
					Out.Muzzle = From;
					Out.Places.Emplace(TEXT("StartLocation"), From);
					Out.Places.Emplace(TEXT("EndLocation"), To);
					return true;
				});
			}
			Recoil(GunIndex, 0, GetFirePlace(GunIndex), GetGunAim(GunIndex));
		}
		else if (!bHolds && Pull.bAlt && Now >= State.Ready)
		{
			State.bOther = true;
			State.Ready = Now + Gun.Interval[1];
			ShootWave(GunIndex, By);
			Recoil(GunIndex, 1, GetFirePlace(GunIndex), GetGunAim(GunIndex));
		}
		return true;
	}
	case EKind::Mortar:
	{
		// ONSArtillery.VehicleFire, ONSArtilleryCannon.AttemptFire
		AArenaMortarCamera* const Eye = State.Camera.Get();
		if (Pull.bAltNow)
		{
			Held.bPulls = !Eye;
			if (Eye && !IsBot(By))
			{
				if (!Eye->IsDeployed())
				{
					Eye->Deploy();
					State.AimYaw = GetGunAim(GunIndex).Rotation().Yaw;
					// NotifyDeployed
					State.Power = ArenaMortar::FirstPower(*this, Eye->GetActorLocation());
				}
				else
				{
					Eye->AirBurst();
				}
				return true;
			}
		}
		const bool bAlt = !Pull.bFire && Pull.bAlt && Held.bPulls && !Eye;
		if ((!Pull.bFire && !bAlt) || Now < State.Ready)
		{
			return true;
		}
		if (Pull.bFire && Eye && !IsBot(By))
		{
			MarkMortar(GunIndex);
			if (!State.bCanHit)
			{
				if (Now - State.LastBeep > 1.0)
				{
					Deny(GetWorld(), By);
					State.LastBeep = Now;
				}
				return true;
			}
		}
		State.Ready = Now + Gun.Interval[bAlt ? 1 : 0];
		State.Turns = Now + Gun.Interval[bAlt ? 1 : 0] * Gun.AimLock;
		FVector Way = GetGunAim(GunIndex);
		const FVector From = GetFirePlace(GunIndex) + Way * Gun.FireOffset;
		Way = (Way + FMath::VRand() * FMath::FRand() * Gun.Spread).GetSafeNormal();
		if (ShootMortar(GunIndex, bAlt, By, From, Way))
		{
			ArenaViewShake::WeaponShakeView(By, Gun.Shake);
		}
		if (const AActor* const Target = IsBot(By) ? AITarget.Get() : nullptr)
		{
			// (ApplyFireImpulse)
			FRotator Turn = (Target->GetActorLocation() - From).Rotation();
			Turn.Pitch = 10000.0 * 360.0 / 65536.0;
			Recoil(GunIndex, bAlt ? 1 : 0, FVector(From.X, From.Y, GetActorLocation().Z + 500.0 * Scale), Turn.Vector());
		}
		else
		{
			Recoil(GunIndex, bAlt ? 1 : 0, From, Way);
		}
		return true;
	}
	default:
		return false;
	}
}

void AArenaONS_Vehicle::RestSpecial(int32 GunIndex)
{
	if (!Guns.IsValidIndex(GunIndex))
	{
		return;
	}
	FArenaVehicleGunState& State = Guns[GunIndex];
	switch (GetArms().Guns[GunIndex].Kind)
	{
	case EKind::Volley:
		if (State.Loaded > 0 && !State.bEmpties)
		{
			State.bEmpties = true;
			State.NextOut = GetWorld()->GetTimeSeconds() + 0.1;
		}
		break;
	case EKind::Shield:
		SetShield(GunIndex, false);
		break;
	case EKind::Ion:
		State.bHeld = false;
		if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this))
		{
			Effects->Drop(State.AimLaser);
		}
		if (State.Hum.IsValid())
		{
			State.Hum->Destroy();
		}
		break;
	default:
		break;
	}
}

void AArenaONS_Vehicle::TickSpecials(float DeltaSeconds)
{
	const double Now = GetWorld()->GetTimeSeconds();
	for (int32 i = 0; i < Guns.Num() && !bWrecked; ++i)
	{
		const FArenaVehicleGun& Gun = GetArms().Guns[i];
		FArenaVehicleGunState& State = Guns[i];
		switch (Gun.Kind)
		{
		case EKind::Volley:
			// ONSDualACSideGun.Timer
			for (; State.bEmpties && Now >= State.NextOut; State.NextOut += 0.1)
			{
				if (State.Loaded > 0)
				{
					FireBothOfVolley(true, State.For.Get(), false);
					--State.Loaded;
				}
				if (State.Loaded <= 0)
				{
					State.bEmpties = State.bLocked = false;
					State.Ready = Now + Gun.Interval[0];
				}
			}
			break;
		case EKind::Shield:
			if (State.bShieldUp && State.Shield <= 0.f)
			{
				SetShield(i, false);
			}
			if (!State.bShieldUp && State.Shield < Gun.MostShield && Now - State.ShieldDown >= Gun.ShieldWaits)
			{
				State.Shield = FMath::Min(State.Shield + Gun.ShieldComesBack * DeltaSeconds, Gun.MostShield);
			}
			if (State.BlastAt >= 0.0 && Now >= State.BlastAt)
			{
				// ONSShockTankCannon.Timer
				State.BlastAt = -1.0;
				const FVector At = GetGunFrame(i).GetLocation();
				PlayOf(i, TEXT("ONSBPSounds.ShockTank.ShockBallExplosion"), 1.f, 800.f);
				UArenaScriptEffects::SpawnAt(this, TEXT("OnslaughtBP.ONSShockTankProximityExplosion"), At + FVector(0.0, 0.0, -70.0 * Scale), FRotator::ZeroRotator, this);
				ArenaDamage::ApplyRadialDamage(GetWorld(), At, 200.f, 900.f * Scale, 150000.f / 100.f * Scale, State.BlastBy.Get(), this, GetVehicleName(), 1.f, this,
					TEXT("OnslaughtBP.DamTypeShockTankProximityExplosion"));
			}
			break;
		case EKind::Mortar:
		{
			AArenaMortarCamera* const Eye = State.Camera.Get();
			AController* const Driver = GetController();
			if (Eye && IsBot(Driver))
			{
				const AArenaONS_PowerNode* const Node = Cast<AArenaONS_PowerNode>(AITarget.Get());
				if (!AITarget.IsValid() || (Eye->IsDeployed() && Node && !Node->IsAttackableBy(Team)))
				{
					DropCamera(i);
					State.Ready = Now + Gun.Interval[1];
				}
			}
			else if (Eye)
			{
				MarkMortar(i);
			}
			break;
		}
		default:
			break;
		}
	}
	// ONSMobileAssaultStation: Deploying, UnDeploying
	const int32 Cannon = FindSpecial(EKind::Implosion);
	if (Cannon != INDEX_NONE && PutUp == EPutUp::Unfolds)
	{
		if (PutUpStage == 0 && Now >= PutUpSince + Unfold[0])
		{
			PutUpStage = 1;
			PlayAnimOf(Cannon, TEXT("MASMainGunDeploy"));
		}
		if (Now >= PutUpSince + Unfold[0] + Unfold[1])
		{
			EndPutUp(true);
		}
	}
	else if (Cannon != INDEX_NONE && PutUp == EPutUp::Folds)
	{
		if (PutUpStage == 0 && Now >= PutUpSince + Fold[0])
		{
			PutUpStage = 1;
			BodyAnim = TEXT("MASMainGunHide");
			BodyAnimSince = Now;
		}
		if (Now >= PutUpSince + Fold[0] + Fold[1])
		{
			EndPutUp(false);
		}
	}
}

// =============================================================================================
// The rockets of a Cicada
// =============================================================================================

void AArenaONS_Vehicle::FireBothOfVolley(bool bAlt, AController* By, bool bBoth)
{
	// FireSingle, with bSkipFire of each
	const FArenaVehicleSeat& Its = GetArms().Seats[0];
	FArenaVehicleGunState& State = Guns[Its.Gun];
	const bool bFirst = bBoth || !State.bSecondNext, bSecond = bBoth || State.bSecondNext;
	State.bSecondNext = !State.bSecondNext;
	State.Ready = GetWorld()->GetTimeSeconds() + GetArms().Guns[Its.Gun].Interval[bFirst && bAlt ? 1 : 0];
	if (bFirst)
	{
		ShootVolley(Its.Gun, bAlt, By);
	}
	if (bSecond && Guns.IsValidIndex(Its.SecondGun))
	{
		ShootVolley(Its.SecondGun, bAlt, By);
	}
}

void AArenaONS_Vehicle::ShootVolley(int32 GunIndex, bool bAlt, AController* By)
{
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	const FArenaVehicleGunState& First = Guns[GetArms().Seats[0].Gun];
	const FArenaProjectileParams* const Known = ArenaVehicleGuns::ReadProjectile(Gun.GetProjectile(bAlt ? 1 : 0, Team));
	if (!Known)
	{
		return;
	}
	if (IsBot(By))
	{
		AIRise = 0.f;
	}
	FArenaProjectileParams Params = *Known;
	Params.WeaponName = GetVehicleName();
	Params.bIgnoreInstigator = true;
	const FVector From = GetFirePlace(GunIndex), Way = GetGunAim(GunIndex);
	FRotator Turn = Way.Rotation();
	if (First.bLocked)
	{
		Turn.Pitch += 2048.0 * 360.0 / 65536.0;
	}
	const bool bRight = GunIndex == GetArms().Seats[0].Gun;
	AArenaVolleyRocket::FWay Its;
	Its.Velocity = GetKarmaVelocity() + (Turn.Vector() ^ FVector(0.0, 0.0, bRight ? -1.0 : 1.0)) * (450.0 * Scale);
	if (bAlt)
	{
		Its.Velocity.Z += (400.0 * FMath::FRand() + 200.0) * FMath::FRand() * 2.0 * Scale;
		Its.KillRange = 4500.f * Scale;
	}
	else
	{
		Its.Velocity.Z = 200.0 * Scale;
		Its.FromAxis = 64.f * Scale;
	}
	FRotator Look = Way.Rotation();
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleVolley), false, this);
	if (bAlt && First.bLocked && IsBot(By) && !ArenaDamage::IsFree(GetWorld(), From, First.Locked, Query))
	{
		// (over what lies between)
		Look.Pitch = 12000.0 * 360.0 / 65536.0;
		if (!ArenaDamage::IsFree(GetWorld(), From, From + Look.Vector() * 3000.0 * Scale, Query))
		{
			Look.Pitch = 16000.0 * 360.0 / 65536.0;
		}
	}
	Its.Target = FindMark(From, Look.Vector());
	if (First.bLocked)
	{
		Its.Second = First.Locked;
	}
	const AArenaCharacter* const Rider = GetSeatCharacter(0);
	if (AArenaVolleyRocket::Launch(*this, Params, FTransform(Turn, From), By, Rider ? Rider->GetDamageScale() : 1.f, Its))
	{
		ShowGun(GunIndex, bAlt ? EFires::AltShot : EFires::Shot, By, Way);
	}
}

void AArenaONS_Vehicle::ThrowDecoy(int32 GunIndex, AActor& Missile, AController* By)
{
	// ONSDualACGatlingGun.AdjustAim
	const FVector From = GetFirePlace(GunIndex);
	const FArenaProjectileParams* const Decoy = ArenaVehicleGuns::ReadProjectile(GetArms().Guns[GunIndex].GetProjectile(1, Team));
	const double Speed = Decoy && Decoy->Speed > 0.f ? Decoy->Speed : 1000.0 * Scale;
	const FVector To = Missile.GetActorLocation();
	FRotator Turn = (To + Missile.GetVelocity() * (FVector::Dist(To, From) / Speed) - From).Rotation();
	Turn.Pitch = FMath::Min(Turn.Pitch, 0.0);
	if (ShootProjectile(GunIndex, 1, By, From, Turn.Vector()))
	{
		ShowGun(GunIndex, EFires::AltShot, By, Turn.Vector());
	}
}

// =============================================================================================
// The shield of a Paladin
// =============================================================================================

void AArenaONS_Vehicle::SetShield(int32 GunIndex, bool bUp)
{
	FArenaVehicleGunState& State = Guns[GunIndex];
	if (State.bShieldUp == bUp)
	{
		return;
	}
	State.bShieldUp = bUp;
	AArenaVehicleShield* Shield = Cast<AArenaVehicleShield>(State.ShieldActor.Get());
	if (USceneComponent* const Its = ArtRig.GetGun(GunIndex); !Shield && bUp && Its)
	{
		Shield = AArenaVehicleShield::Make(*this, GunIndex, *Its);
		State.ShieldActor = Shield;
	}
	if (Shield)
	{
		Shield->Raise(bUp);
	}
	TellGun(GunIndex, bUp ? TEXT("ActivateShield") : TEXT("DeactivateShield"), TEXT("Team"), FString::FromInt(Team));
}

float AArenaONS_Vehicle::HitShield(int32 GunIndex, float Damage, AController* By)
{
	const int32 Its = By ? ArenaONS::TeamOfController(By) : -1;
	if (!Guns.IsValidIndex(GunIndex) || !HasAuthority() || !GetController() || (By && (By == GetController() || (Its >= 0 && Its == Team))))
	{
		return 0.f; // (NotifyShieldHit)
	}
	FArenaVehicleGunState& State = Guns[GunIndex];
	State.ShieldHit = GetWorld()->GetTimeSeconds();
	State.Shield -= FMath::FloorToFloat(Damage);
	++State.ShieldHits;
	if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this))
	{
		Effects->SetValue(State.Script, TEXT("bLastShieldActive"), State.bShieldUp ? TEXT("True") : TEXT("False"));
	}
	TellGun(GunIndex, TEXT("PostNetReceive"), TEXT("ShieldHitCount"), FString::FromInt(State.ShieldHits));
	return Damage;
}

void AArenaONS_Vehicle::BlastAround(int32 GunIndex, AController* By)
{
	if (Guns.IsValidIndex(GunIndex))
	{
		TellGun(GunIndex, TEXT("ProximityExplosion"));
		Guns[GunIndex].BlastAt = GetWorld()->GetTimeSeconds() + 0.5;
		Guns[GunIndex].BlastBy = By;
	}
}

// =============================================================================================
// The Leviathan
// =============================================================================================

void AArenaONS_Vehicle::RunPutUp(AController* By, FPull& Pull)
{
	if (!Pull.bAltNow || !By)
	{
		return;
	}
	const int32 Cannon = FindSpecial(EKind::Implosion);
	const FString Class = UArenaScriptEffects::GetClassOf(*this);
	const auto Begin = [&](EPutUp Next, const TCHAR* Sound)
	{
		PutUp = Next;
		PutUpStage = 0;
		PutUpSince = GetWorld()->GetTimeSeconds();
		if (By->IsA<APlayerController>())
		{
			ArenaMessages::PlaySound(GetWorld(), ArenaSP::GetStockValue(Class, Sound), ArenaMessages::FTo::One(By));
		}
	};
	if (PutUp == EPutUp::No && !(By->IsA<APlayerController>() && GetKarmaVelocity().Size() > 15.0 * Scale))
	{
		Begin(EPutUp::Unfolds, TEXT("DeploySound"));
		Body->SetSimulatePhysics(false);
		BodyAnim = TEXT("MASMainGunDeploy");
		BodyAnimSince = PutUpSince;
	}
	else if (PutUp == EPutUp::Yes)
	{
		Begin(EPutUp::Folds, TEXT("HideSound"));
		PlayAnimOf(Cannon, TEXT("MASMainGunHide"));
	}
	else
	{
		Deny(GetWorld(), By);
	}
}

void AArenaONS_Vehicle::EndPutUp(bool bUp)
{
	const int32 Before = GetGunOf(0);
	CeaseFire(Before);
	Guns[Before].Mode = -1;
	PutUp = bUp ? EPutUp::Yes : EPutUp::No;
	PutUpStage = 0;
	if (bUp)
	{
		Buttons[0].bPulls = false;
	}
	else
	{
		WeighBody();
		bAsleep = false;
		Body->WakeAllRigidBodies();
	}
	const FString Class = UArenaScriptEffects::GetClassOf(*this);
	const auto Place = [&Class](const TCHAR* Name)
	{
		const FString Text = ArenaSP::GetStockValue(Class, Name);
		const auto Axis = [&Text](const TCHAR* Key) { return FCString::Atod(*ArenaSP::StructField(Text, Key)); };
		return FVector(Axis(TEXT("X")), Axis(TEXT("Y")), Axis(TEXT("Z"))) * Scale;
	};
	SpringArm->SetRelativeLocation(Place(bUp ? TEXT("DeployedTPCamLookat") : TEXT("UnDeployedTPCamLookat")));
	SpringArm->TargetOffset = Place(bUp ? TEXT("DeployedTPCamWorldOffset") : TEXT("UnDeployedTPCamWorldOffset"));
}

void AArenaONS_Vehicle::ShootImplosion(int32 GunIndex, AController* By, const FVector& From, const FVector& Way)
{
	// ONSMASCannon.TraceFire, ImplodeExplode
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleImplosion), false, this);
	AddIgnoredActors(Query);
	FHitResult Hit;
	const FVector End = From + Way * Gun.Range;
	const bool bHit = ArenaDamage::TraceShot(GetWorld(), From, End, Query, Hit);
	Hit.bBlockingHit = true;
	Hit.ImpactPoint = (bHit ? FVector(Hit.ImpactPoint) : End) - Way * 500.0 * Scale;
	Hit.ImpactNormal = bHit ? FVector(Hit.ImpactNormal) : FVector::ZeroVector;
	Hit.TraceEnd = Hit.ImpactPoint;
	ShowGun(GunIndex, EFires::Shot, By, Way, &Hit);
	ShowGun(GunIndex, EFires::Hit, By, Way, &Hit);
	AArenaIonBlast::FBeam Beam;
	Beam.At = Hit.ImpactPoint;
	Beam.Instigator = By;
	Beam.WeaponName = GetVehicleName();
	Beam.DamageType = Gun.DamageType;
	Beam.Spared = this;
	Beam.Damage = Gun.DamageMost;
	Beam.Reach = Gun.BlastRadius;
	Beam.Momentum = Gun.Momentum;
	Beam.First = 3.1;
	Beam.SparedTeam = Team;
	Beam.Lift = 5.f;
	Beam.bShakes = false;
	AArenaIonBlast::Start(GetWorld(), Beam);
}

AActor* AArenaONS_Vehicle::FindHunted(int32 GunIndex, const AController* By, const FVector& From, const FVector& Way) const
{
	// ONSMASRocketPack.Fire: Controller.PickTarget
	if (IsBot(By))
	{
		return AITarget.IsValid() && AITarget->IsA<APawn>() ? AITarget.Get() : nullptr;
	}
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	AActor* Best = nullptr;
	double BestAim = Gun.LeastAim;
	const auto Try = [&](APawn& Who)
	{
		const FVector To = Who.GetActorLocation() - From;
		const double Aim = To.GetSafeNormal() | Way;
		FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleHunter), false, this);
		Query.AddIgnoredActor(&Who);
		if (Aim > BestAim && To.Size() < Gun.Range && ArenaDamage::IsFree(GetWorld(), From, Who.GetActorLocation(), Query))
		{
			Best = &Who;
			BestAim = Aim;
		}
	};
	for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
	{
		if (It->IsAlive() && It->GetTeam() != Team && !ArenaONS::GetRiddenVehicle(*It))
		{
			Try(**It);
		}
	}
	for (TActorIterator<AArenaONS_Vehicle> It(GetWorld()); It; ++It)
	{
		if (*It != this && !It->IsDestroyedVehicle() && !It->IsEmpty() && It->GetTeam() != Team)
		{
			Try(**It);
		}
	}
	return Best;
}

// =============================================================================================
// The ion tank
// =============================================================================================

bool AArenaONS_Vehicle::GetLaser(int32 GunIndex, FVector& From, FVector& To) const
{
	if (bWrecked || !Guns.IsValidIndex(GunIndex) || !Guns[GunIndex].bHeld || GetArms().Guns[GunIndex].Kind != EKind::Ion)
	{
		return false;
	}
	// UpdateLaserBeamLocation
	From = GetFirePlace(GunIndex);
	To = From + GetGunAim(GunIndex) * GetArms().Guns[GunIndex].Range;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleLaser), false, this);
	AddIgnoredActors(Query);
	FHitResult Hit;
	To = ArenaDamage::TraceShot(GetWorld(), From, To, Query, Hit) ? FVector(Hit.ImpactPoint) : To;
	return true;
}

void AArenaONS_Vehicle::ShootIon(int32 GunIndex, AController* By)
{
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	const FVector From = GetFirePlace(GunIndex), Way = GetGunAim(GunIndex), End = From + Way * Gun.Range;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleIon), false, this);
	AddIgnoredActors(Query);
	FHitResult Hit;
	const bool bHit = ArenaDamage::TraceShot(GetWorld(), From, End, Query, Hit);
	const FVector Mark = bHit ? FVector(Hit.ImpactPoint) - Way * 0.5 * Scale : End;
	++Guns[GunIndex].Beams;
	PlayOf(GunIndex, TEXT("WeaponSounds.BExplosion5"), FCString::Atof(*ArenaSP::GetStockValue(Gun.Class, TEXT("FireSoundVolume"))) / 255.f);
	PlayAnimOf(GunIndex, TEXT("Fire"), Gun.FireAnimRate);
	ArenaViewShake::WeaponShakeView(By, Gun.Shake);

	UArenaScriptEffects::FActor Its;
	Its.Class = ArenaSP::GetStockValue(Gun.Class, TEXT("BeamEffectClass"));
	Its.Location = From;
	Its.Rotation = Way.Rotation();
	Its.Instigator = this;
	UArenaScriptEffects::FCall AimAt;
	AimAt.Function = TEXT("AimAt");
	AimAt.Vectors = { Mark / Scale, bHit && !(Hit.GetActor() && Hit.GetActor()->IsA<APawn>()) ? FVector(Hit.ImpactNormal) : FVector::ZeroVector };
	UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
	const FVector Normal = AimAt.Vectors[1];
	UE2ServerHooks::Beam(*this, TEXT("UT2k4AssaultFull.FX_Turret_IonCannon_FireEffect"), From, Its.Rotation, TEXT("HitLocation"), Mark / Scale, 1.f, &Normal);
	AArenaIonBlast::FBeam Beam;
	Beam.At = Mark - Way * 200.0 * Scale;
	Beam.Instigator = By;
	Beam.WeaponName = GetVehicleName();
	Beam.DamageType = TEXT("OnslaughtFull.DamTypeIonTankBlast");
	Beam.Spared = this;
	Beam.SoundAt = From;
	Beam.SoundRadius = 300.f;
	Beam.bShown = Effects && Effects->Spawn(Its, MakeConstArrayView(&AimAt, 1));
	AArenaIonBlast::Start(GetWorld(), Beam);
}

void AArenaONS_Vehicle::ShootWave(int32 GunIndex, AController* By)
{
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	const FVector Here = GetActorLocation();
	PlayOf(GunIndex, ArenaSP::GetStockValue(Gun.Class, TEXT("ShockSound")), 128.f / 255.f, -1.f, 2.5f);
	ArenaViewShake::WeaponShakeView(By, Gun.Shake);
	UE2ServerHooks::Beam(*this, TEXT("OnslaughtFull.FX_IonPlasmaTank_ShockWave"), Here, FRotator::ZeroRotator, nullptr, FVector::ZeroVector, 1.f);
	if (AArenaEmitter* const Wave = ArenaUE2Effects::SpawnEmitter(GetWorld(), TEXT("OnslaughtFull.FX_IonPlasmaTank_ShockWave"), Here, FRotator::ZeroRotator, 10.f))
	{
		Wave->AttachToComponent(VisualRoot, FAttachmentTransformRules::KeepWorldTransform);
	}
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleWave), false, this);
	for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
	{
		const FVector To = It->GetPlace() - Here;
		if (!It->IsAlive() || !It->GetController() || It->GetTeam() == Team || ArenaONS::GetRiddenVehicle(*It) || To.Size() >= Gun.BlastRadius || !ArenaDamage::IsFree(GetWorld(), Here, It->GetPlace(), Query))
		{
			continue;
		}
		const FVector Flat(To.X, To.Y, 0.0);
		const double Share = 1.0 - FMath::Max(0.0, FMath::Max(Scale * 1.0, Flat.Size()) - It->GetHalfWidth()) / Gun.BlastRadius;
		It->AddVelocityUE2(Share * Gun.WaveSpeed * (Flat.GetSafeNormal() * 0.5 + FVector::UpVector));
	}
}

// =============================================================================================
// The SPMA
// =============================================================================================

AArenaMortarCamera* AArenaONS_Vehicle::GetMortarCamera() const
{
	const FArenaVehicleGunState* const State = GetGunState(FindSpecial(EKind::Mortar));
	return State ? State->Camera.Get() : nullptr;
}

void AArenaONS_Vehicle::LoseCamera(const AArenaMortarCamera& Gone, int32 GunIndex)
{
	if (Guns.IsValidIndex(GunIndex) && (Guns[GunIndex].Camera.Get(true) == &Gone))
	{
		// AllowCameraLaunch
		FArenaVehicleGunState& State = Guns[GunIndex];
		State.Camera.Reset();
		State.bCanHit = false;
		State.Attempts = 0;
		State.LastCamera = GetWorld()->GetTimeSeconds() - GetArms().Guns[GunIndex].CameraWait;
	}
}

void AArenaONS_Vehicle::DropCamera(int32 GunIndex)
{
	if (AArenaMortarCamera* const Eye = Guns.IsValidIndex(GunIndex) ? Guns[GunIndex].Camera.Get() : nullptr)
	{
		Eye->AirBurst();
	}
}

void AArenaONS_Vehicle::SetMortar(const double* Yaw, const float* Power)
{
	if (const int32 Gun = FindSpecial(EKind::Mortar); Guns.IsValidIndex(Gun))
	{
		Guns[Gun].AimYaw = Yaw ? *Yaw : Guns[Gun].AimYaw;
		Guns[Gun].Power = Power ? FMath::Clamp(*Power, 0.f, 1.f) : Guns[Gun].Power;
	}
}

void AArenaONS_Vehicle::SteerSpecial(float DeltaSeconds)
{
	const int32 Gun = FindSpecial(EKind::Mortar);
	AArenaMortarCamera* const Eye = GetMortarCamera();
	if (Eye)
	{
		// ONSArtillery.Tick, RawInput, LimitPitch
		APlayerController* const Player = Cast<APlayerController>(GetController());
		if (Player && Player->IsLocalController())
		{
			if (Player->GetViewTarget() != Eye)
			{
				Player->SetViewTarget(Eye);
			}
			const auto Way = [](float Value) { return Value > 0.1f ? 1.0 : Value < -0.1f ? -1.0 : 0.0; };
			Guns[Gun].AimYaw = FRotator::NormalizeAxis(Guns[Gun].AimYaw + Way(Input.Steer) * 8192.0 * 360.0 / 65536.0 * DeltaSeconds);
			Guns[Gun].Power = FMath::Clamp(Guns[Gun].Power + float(Way(Input.Throttle)) * DeltaSeconds, 0.f, 0.999f);
			Player->SetControlRotation(ArenaMortar::LimitLook(Player->GetControlRotation()));
		}
	}
	if (Eye || PutUp != EPutUp::No)
	{
		Input.Throttle = Input.Steer = Input.Rise = 0.f;
		Input.bJump = false;
	}
}

ArenaMortar::FMark ArenaMortar::Predict(const AActor& Vehicle, const FArenaVehicleGun& Gun, double Power, const FVector& Muzzle, const FVector& Way, const FVector& Eye)
{
	const UWorld* const World = Vehicle.GetWorld();
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleMortar), false, &Vehicle);
	const FVector Pull = GetGravity(Vehicle);
	FVector Here = Muzzle, Last = Here;
	const double Speed = FMath::Clamp(Power * (Gun.MostSpeed - Gun.LeastSpeed) + Gun.LeastSpeed, Gun.LeastSpeed, Gun.MostSpeed);
	FVector Velocity = Way * (Speed + Power * Gun.SpeedError);
	FHitResult Hit;
	bool bHit = false;
	int32 Steps = 0;
	for (; Steps <= 50; ++Steps)
	{
		Velocity += Pull * Gun.FlightStep;
		Here += Velocity * Gun.FlightStep;
		if (ArenaDamage::TraceLevel(World, Last, Here, Query, Hit))
		{
			bHit = true;
			break;
		}
		Last = Here;
	}
	FMark Out;
	Out.At = bHit ? FVector(Hit.ImpactPoint) : Here;
	Out.Flight = Steps * Gun.FlightStep;
	if (bHit && FVector::Dist(Out.At, Eye) < FMath::Min(17000.0 * Scale, GetSight(Vehicle)))
	{
		for (const FVector& Off : { FVector(0.0, 0.0, 80.0), FVector(200.0, 0.0, 80.0), FVector(-200.0, 0.0, 80.0), FVector(0.0, 200.0, 80.0), FVector(0.0, -200.0, 80.0) })
		{
			Out.bCanHit |= ArenaDamage::IsFree(World, Eye, Out.At + Off * Scale, Query);
		}
	}
	return Out;
}

float ArenaMortar::FirstPower(const AActor& Vehicle, const FVector& Eye)
{
	return FMath::Clamp(float((FVector::Dist2D(Eye, Vehicle.GetActorLocation()) / Scale - 3400.0) / 10000.0), 0.f, 1.f);
}

FRotator ArenaMortar::LimitLook(const FRotator& Look)
{
	FRotator Out = Look.GetNormalized();
	Out.Pitch = FMath::Clamp(Out.Pitch, -89.9, 2500.0 * 360.0 / 65536.0);
	return Out;
}

void AArenaONS_Vehicle::MarkMortar(int32 GunIndex)
{
	// ONSArtilleryCannon.PredictTarget
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	AArenaMortarCamera* const Eye = State.Camera.Get();
	if (!Eye || !Eye->IsDeployed() || IsBot(GetController()) || (State.Yaw == State.MarkYaw && State.Pitch == State.MarkPitch && State.Power == State.MarkPower))
	{
		return;
	}
	const FVector Way = GetGunAim(GunIndex);
	const ArenaMortar::FMark Mark = ArenaMortar::Predict(*this, Gun, State.Power, GetFirePlace(GunIndex) + Way * Gun.FireOffset, Way, Eye->GetActorLocation());
	const double Now = GetWorld()->GetTimeSeconds();
	if (Gun.Interval[0] - FMath::Max(State.Ready - Now, 0.0) > 1.0 || FVector::Dist(State.Mark, Mark.At) > (500.0 + State.Power * 2000.0) * Scale)
	{
		State.bCanHit = Mark.bCanHit;
		State.Mark = Mark.At;
		State.Flight = Mark.Flight;
		State.MarkYaw = State.Yaw;
		State.MarkPitch = State.Pitch;
		State.MarkPower = State.Power;
	}
}

FVector AArenaONS_Vehicle::FindArc(int32 GunIndex, const FVector& From, const FVector& To, double Share)
{
	// ONSArtilleryCannon.SetMuzzleVelocity
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	const double Pull = GetGravity(*this).Z, Most = Gun.MostSpeed;
	const FVector Flat(To.X - From.X, To.Y - From.Y, 0.0), Way = Flat.GetSafeNormal();
	const double Far = Flat.Size(), Up = To.Z - From.Z;
	const auto Lift = [&](double Speed)
	{
		const double Time = Far / Speed;
		return Time == 0.0 ? Speed : Up / Time - 0.5 * Pull * Time;
	};
	double Part = Share, Speed = Part * Most, Rise = Lift(Speed);
	const auto TooFast = [&] { return Rise * Rise + Speed * Speed > Most * Most; };
	while (Part < 1.0 && TooFast())
	{
		Part += 0.05;
		Speed = Part * Most;
		Rise = Lift(Speed);
	}
	const auto GiveUp = [&]
	{
		State.Attempts = 0;
		if (State.Camera.IsValid())
		{
			DropCamera(GunIndex);
			State.Ready = GetWorld()->GetTimeSeconds() + Gun.Interval[1];
		}
		State.LastCamera = GetWorld()->GetTimeSeconds();
	};
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleArc), false, this);
	const auto At = [&](double Quarter, double Below)
	{
		const double Time = Quarter * Far / Speed;
		return From + (Way * Speed + FVector::UpVector * Rise) * Time + FVector(0.0, 0.0, 0.5 * Pull * Time * Time - Below * Scale);
	};
	while (Part > 0.0)
	{
		const FVector Path[] = { From, At(0.25, 40.0), At(0.5, 40.0), At(0.75, 40.0), At(1.0, 0.0) };
		bool bFree = true;
		for (int32 i = 0; i < 4 && bFree; ++i)
		{
			bFree = ArenaDamage::IsFree(GetWorld(), Path[i], Path[i + 1], Query);
		}
		for (int32 i = 0; i < 3 && bFree; ++i)
		{
			FHitResult Hit;
			bFree = !ArenaDamage::TraceBox(GetWorld(), Path[i], Path[i + 1], FVector(20.0 * Scale), Query, Hit);
		}
		if (bFree)
		{
			break;
		}
		if (Part > Share)
		{
			GiveUp();
			break;
		}
		Part -= 0.1;
		if (Part <= 0.0)
		{
			break;
		}
		Speed = Part * Most;
		Rise = Lift(Speed);
		if (TooFast())
		{
			GiveUp();
			break;
		}
	}
	return Way * Speed + FVector::UpVector * Rise;
}

bool AArenaONS_Vehicle::ShootMortar(int32 GunIndex, bool bAlt, AController* By, const FVector& From, const FVector& Way)
{
	// ONSArtilleryCannon.SpawnProjectile
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	UWorld* const World = GetWorld();
	const double Now = World->GetTimeSeconds();
	ArenaMessages::PlaySound(World, TEXT("DistantBooms.DistantSPMA"));
	const bool bBot = IsBot(By);
	const FVector To = bBot && AITarget.IsValid() ? AITarget->GetActorLocation() : From + Way * 4000.0 * Scale;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleShell), false, this);
	if (bBot && !bAlt && !State.Camera.IsValid() && (FVector::Dist(To, From) > 4000.0 * Scale || !ArenaDamage::IsFree(World, GetPawnViewLocation(), To, Query)))
	{
		bAlt = true;
	}
	const FString Class = Gun.GetProjectile(bAlt ? 1 : 0, Team);
	const FArenaProjectileParams* const Known = ArenaVehicleGuns::ReadProjectile(Class);
	if (!Known)
	{
		return false;
	}
	FArenaProjectileParams Params = *Known;
	Params.WeaponName = GetVehicleName();
	const bool bGuided = !bAlt && State.Camera.IsValid();
	if (!bAlt && !bGuided)
	{
		Params.LifeSpan = 2.f;
	}
	FVector Velocity = Way * (bGuided ? FMath::Clamp(double(State.Power * (Gun.MostSpeed - Gun.LeastSpeed) + Gun.LeastSpeed), double(Gun.LeastSpeed), double(Gun.MostSpeed)) : double(Params.Speed));
	if (bBot)
	{
		Velocity = FindArc(GunIndex, From, To, bAlt ? 0.25 : 0.5);
		State.MarkPitch = Velocity.Rotation().Pitch; // (AltFocalPoint)
	}
	const FTransform Place(Way.Rotation(), From);
	const TSubclassOf<AArenaMortarShell> Kind = bAlt ? AArenaMortarCamera::StaticClass() : AArenaMortarShell::StaticClass();
	AArenaMortarShell* const Shot = World->SpawnActorDeferred<AArenaMortarShell>(Kind, Place, this, this, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Shot)
	{
		return false;
	}
	const AArenaCharacter* const Rider = GetSeatCharacter(0);
	Shot->Init(Params, By, Rider ? Rider->GetDamageScale() : 1.f);
	if (AArenaMortarCamera* const Eye = Cast<AArenaMortarCamera>(Shot))
	{
		Eye->Belong(*this, GunIndex);
		Eye->TargetZ = To.Z;
	}
	Shot->FinishSpawning(Place);
	if (UProjectileMovementComponent* const Movement = Shot->FindComponentByClass<UProjectileMovementComponent>())
	{
		Movement->MaxSpeed = 0.f;
		Movement->Velocity = Velocity;
	}
	if (bAlt)
	{
		State.Attempts = 0;
		State.LastCamera = Now;
		State.Camera = Cast<AArenaMortarCamera>(Shot);
		State.AimYaw = GetGunAim(GunIndex).Rotation().Yaw;
		State.bCanHit = false;
		State.MarkPower = -1.f;
	}
	else if (bGuided && !bBot)
	{
		Shot->SplitIn(State.Flight * Gun.SplitsAt);
		// ONSIncomingShellSound
		const FVector Mark = State.Mark + FVector(0.0, 0.0, 400.0 * Scale);
		const auto Comes = [World = TWeakObjectPtr<UWorld>(World), Mark]
		{
			if (World.IsValid())
			{
				ArenaSounds::Play(World.Get(), ArenaRuntimeContent::LoadSoundByObjectPath(TEXT("ONSBPSounds.Artillery.ShellIncoming1")), Mark, 2.f, 500.f);
			}
		};
		if (State.Flight > 3.f)
		{
			FTimerHandle Timer;
			World->GetTimerManager().SetTimer(Timer, FTimerDelegate::CreateLambda(Comes), State.Flight - 3.f, false);
		}
		else
		{
			Comes();
		}
	}
	ShowGun(GunIndex, bAlt ? EFires::AltShot : EFires::Shot, By, Way);
	if (bGuided && State.bCanHit && By && By->IsA<APlayerController>())
	{
		ArenaMessages::PlaySound(World, ArenaSP::GetStockValue(Gun.Class, TEXT("FireSoundClass")), ArenaMessages::FTo::One(By)); // (OwnerEffects: he is far away)
	}
	return true;
}

// =============================================================================================
// What comes for them
// =============================================================================================

AActor* AArenaONS_Vehicle::GetLure(const AActor& Missile) const
{
	if (FindSpecial(EKind::Volley) != INDEX_NONE)
	{
		return AArenaDecoy::Find(*this, Missile);
	}
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleLure), false, this);
	AArenaMortarCamera* const Eye = GetMortarCamera();
	return Eye && !ArenaDamage::IsFree(GetWorld(), GetActorLocation(), Missile.GetActorLocation(), Query) ? Eye : nullptr;
}

void AArenaONS_Vehicle::WarnOfMissile(AActor& Missile)
{
	const double Now = GetWorld()->GetTimeSeconds();
	const FVector There = Missile.GetActorLocation();
	const AArenaBotController* const Driver = Cast<AArenaBotController>(GetController());
	if (const int32 Gun = FindSpecial(EKind::Shield); Gun != INDEX_NONE && Driver && Driver->GetSkill() >= 2.f)
	{
		// ONSShockTankCannon.ShieldAgainstIncoming
		FArenaVehicleGunState& State = Guns[Gun];
		const double Speed = FMath::Max(Missile.GetVelocity().Size(), 1.0);
		if (State.Ready - Now > (FVector::Dist(There, GetActorLocation()) - 1100.0 * Scale) / Speed
			|| (Driver->GetSkill() < 5.f && ((There - GetFirePlace(Gun)).GetSafeNormal() | GetGunAim(Gun)) < 0.7))
		{
			return;
		}
		State.ShieldHit = Now;
		bWantsShield = true;
	}
	const int32 Gatling = GetArms().Guns.IndexOfByPredicate([](const FArenaVehicleGun& Gun) { return Gun.Kind == EKind::Decoys; });
	if (Gatling != INDEX_NONE && IgnoredMissile != &Missile)
	{
		// ONSDualACGatlingGunPawn.IncomingMissile
		AController* const Gunner = GetSeatController(GetArms().Guns[Gatling].Seat);
		const AArenaBotController* const Bot = Cast<AArenaBotController>(Gunner);
		if (WatchedMissile != &Missile)
		{
			if ((!Bot || Bot->GetSkill() < 2.f + 3.f * FMath::FRand()) && (Gunner || !Driver || Driver->GetSkill() < 3.f + 3.f * FMath::FRand()))
			{
				IgnoredMissile = &Missile;
				return;
			}
			WatchedMissile = &Missile;
		}
		if (FVector::Dist(GetActorLocation(), There) < (1000.0 + 2048.0) * Scale)
		{
			IgnoredMissile = &Missile;
			if (Gunner ? !Bot : !Driver)
			{
				return;
			}
			if (!Gunner)
			{
				RestSpecial(GetArms().Seats[0].Gun);
			}
			ThrowDecoy(Gatling, Missile, GetController() ? GetController() : Gunner);
		}
	}
	if (FindSpecial(EKind::Mortar) != INDEX_NONE)
	{
		const APawn* const From = Missile.GetInstigator();
		if (const APlayerController* const Shooter = From ? Cast<APlayerController>(From->GetController()) : nullptr; Shooter && Now > LastLockWords + 1.5)
		{
			LastLockWords = Now;
			ArenaMessages::Send(GetWorld(), TEXT("Onslaught.ONSOnslaughtMessage"), 32, nullptr, nullptr, ArenaMessages::FValue(), ArenaMessages::FTo::One(Shooter));
		}
	}
}

// =============================================================================================
// Bots
// =============================================================================================

bool AArenaONS_Vehicle::CanAttack(int32 GunIndex, const AController& Who, const AActor& Target)
{
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleCanAttack), false, this);
	Query.AddIgnoredActor(&Target); // (a core is as solid as its mesh)
	const double Far = FVector::Dist(Target.GetActorLocation(), GetActorLocation()), Now = GetWorld()->GetTimeSeconds();
	if (Gun.Kind != EKind::Mortar)
	{
		return Far <= Gun.AimRange && ArenaDamage::IsFree(GetWorld(), GetPawnViewLocation(), Target.GetActorLocation() + FVector(0.0, 0.0, 100.0), Query);
	}
	const AArenaMortarCamera* const Eye = State.Camera.Get();
	if (Now - EnterTime < 1.0)
	{
		return false;
	}
	if (!Eye)
	{
		return (Now - State.LastCamera > Gun.CameraWait && Far < 15000.0 * Scale) || (Target.IsA<APawn>() && Far < 4000.0 * Scale && ArenaDamage::IsFree(GetWorld(), GetPawnViewLocation(), Target.GetActorLocation(), Query));
	}
	if (Eye->IsDeployed() && !ArenaDamage::IsFree(GetWorld(), Eye->GetActorLocation(), Target.GetActorLocation() + FVector(0.0, 0.0, 100.0), Query))
	{
		DropCamera(GunIndex);
		State.Ready = Now + Gun.Interval[1];
	}
	return true;
}

int32 AArenaONS_Vehicle::ChooseSpecial(int32 GunIndex, AController& Who, AActor& Target)
{
	const FArenaVehicleGun& Gun = GetArms().Guns[GunIndex];
	FArenaVehicleGunState& State = Guns[GunIndex];
	const AArenaBotController* const Bot = Cast<AArenaBotController>(&Who);
	const double Far = FVector::Dist(Target.GetActorLocation(), GetActorLocation()), Now = GetWorld()->GetTimeSeconds();
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaVehicleChoose), false, this);
	switch (Gun.Kind)
	{
	case EKind::Volley:
		return Target.IsA<APawn>() ? 0 : 1;
	case EKind::Shield:
	{
		if (State.Shield <= 0.f)
		{
			return 0;
		}
		const AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(&Target);
		if (bWantsShield || !ArenaDamage::IsFree(GetWorld(), GetPawnViewLocation(), Target.GetActorLocation(), Query))
		{
			bWantsShield = false;
			State.ShieldHit = Now;
			return 1;
		}
		if (Far < 900.0 * Scale)
		{
			return State.bShieldUp ? 0 : 1;
		}
		if (State.bShieldUp && Now - State.ShieldHit < 2.0)
		{
			return 1;
		}
		if (const AArenaONS_PowerNode* const Node = Target.IsA<APawn>() ? AITargetNode.Get() : nullptr)
		{
			const FVector There = Node->GetActorLocation();
			if (FVector::Dist(GetActorLocation(), There) < 1000.0 * Scale && ((Target.GetActorLocation() - There).GetSafeNormal() | (GetActorLocation() - There).GetSafeNormal()) > 0.7)
			{
				return 1;
			}
		}
		if (Health < 0.3f * MaxHealth)
		{
			return 1;
		}
		const bool bImportant = Vehicle && Vehicle->GetController() && (Vehicle->FindSpecial(EKind::Shield) != INDEX_NONE || Vehicle->FindSpecial(EKind::Implosion) != INDEX_NONE || Vehicle->FindSpecial(EKind::Volley) != INDEX_NONE);
		return bImportant && (Vehicle->GetController()->GetControlRotation().Vector() | (GetActorLocation() - Target.GetActorLocation()).GetSafeNormal()) > 0.9 ? 1 : 0;
	}
	case EKind::Mortar:
	{
		if (!CanAttack(GunIndex, Who, Target))
		{
			return -1;
		}
		if (State.Camera.IsValid())
		{
			return State.Camera->IsDeployed() ? 0 : -1;
		}
		const bool bAlt = Far > 4000.0 * Scale || !ArenaDamage::IsFree(GetWorld(), GetPawnViewLocation(), Target.GetActorLocation(), Query);
		// (ONSArtillery.VehicleFire: not before it has turned there)
		return bAlt && ((Target.GetActorLocation() - GetActorLocation()).GetSafeNormal2D() | GetGunAim(GunIndex).GetSafeNormal2D()) < 0.9 ? -1 : bAlt ? 1 : 0;
	}
	case EKind::Hunters:
	{
		// ONSMobileAssaultStation.ChooseFireAt
		const AArenaONS_PowerNode* const Node = Bot ? AITargetNode.Get() : nullptr;
		return FindSpecial(EKind::Implosion) != INDEX_NONE && PutUp == EPutUp::No && Node && Node->IsAttackableBy(Team) && CanAttack(FindSpecial(EKind::Implosion), Who, *Node) ? 1 : 0;
	}
	default:
		return 0;
	}
}

bool AArenaONS_Vehicle::StaysForSpecial(AController& Who)
{
	if (!IsBot(&Who))
	{
		return false;
	}
	if (const int32 Mortar = FindSpecial(EKind::Mortar); Mortar != INDEX_NONE)
	{
		return Guns[Mortar].Camera.IsValid() || (AITarget.IsValid() && CanAttack(Mortar, Who, *AITarget));
	}
	if (const int32 Cannon = FindSpecial(EKind::Implosion); Cannon != INDEX_NONE && PutUp != EPutUp::No)
	{
		// ONSSquadAI: MayUndeploy
		const AArenaONS_PowerNode* const Node = AITargetNode.Get();
		const bool bGoesOn = (Node && Node->IsAttackableBy(Team) && CanAttack(Cannon, Who, *Node)) || (AITarget.IsValid() && CanAttack(Cannon, Who, *AITarget));
		if (PutUp == EPutUp::Yes && !bGoesOn)
		{
			FPull Pull;
			Pull.bAlt = Pull.bAltNow = true;
			RunPutUp(&Who, Pull);
		}
		return true;
	}
	return false;
}
