#include "ArenaWeapon.h"
#include "ArenaSounds.h"
#include "ArenaWeaponAnimInstance.h"
#include "ArenaWeaponEffects.h"
#include "ArenaSPData.h"
#include "ArenaWeaponHand.h"
#include "ArenaWeaponPrefs.h"
#include "ArenaWeapons.h"
#include "ArenaViewShake.h"
#include "OpenUT2k4.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaRuntimeContent.h"
#include "ArenaScriptEffects.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaAssets.h"
#include "ArenaCharacter.h"
#include "ArenaDamage.h"
#include "ArenaFX.h"
#include "ArenaHits.h"
#include "ArenaProjectile.h"
#include "ArenaMover.h"
#include "ArenaArt.h"
#include "ArenaArtFX.h"
#include "ArenaBotController.h"
#include "ArenaGameMode.h"
#include "ArenaPlayerController.h"
#include "EngineUtils.h"
#include "Animation/AnimSequence.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraTypes.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/CollisionProfile.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "CollisionQueryParams.h"

AArenaWeapon::AArenaWeapon()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics; // after the owner moved / rotated this frame
	bReplicates = false;
	SetCanBeDamaged(false);

	ViewRoot = CreateDefaultSubobject<USceneComponent>(TEXT("ViewRoot"));
	RootComponent = ViewRoot;

	SetActorEnableCollision(false);
}

void AArenaWeapon::BeginPlay()
{
	Super::BeginPlay();
	if (bInfiniteAmmo)
	{
		Ammo = MaxAmmo;
	}
}

void AArenaWeapon::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	HideLiveBeam();
	if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this))
	{
		Effects->Drop(KeptEffect); // WeaponFire.DestroyEffects
	}
	Super::EndPlay(EndPlayReason);
}

float AArenaWeapon::GetWorldTime() const
{
	const UWorld* World = GetWorld();
	return World ? World->GetTimeSeconds() : 0.f;
}

AController* AArenaWeapon::GetOwnerController() const
{
	return ArenaOwner ? ArenaOwner->GetController() : nullptr;
}

AArenaPlayerController* AArenaWeapon::GetPlayer() const
{
	return Cast<AArenaPlayerController>(GetOwnerController());
}

// ------------------------------------------------------------------------------------------------
// Inventory
// ------------------------------------------------------------------------------------------------

void AArenaWeapon::GiveTo(AArenaCharacter* NewOwner)
{
	ArenaOwner = NewOwner;
	SetOwner(NewOwner);
	SetInstigator(NewOwner);
	GivenAt = NewOwner ? NewOwner->GetActorLocation() : GetActorLocation();

	if (bInfiniteAmmo)
	{
		Ammo = MaxAmmo;
	}
	else
	{
		FillToInitialAmmo();
	}

	if (NewOwner && NewOwner->WeaponRoot)
	{
		AttachToComponent(NewOwner->WeaponRoot, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	}

	if (ViewParts.Num() == 0)
	{
		BuildViewModel();
	}
	if (!ViewMesh)
	{
		SetupImportedViewModel();
	}
	if (ViewRoot)
	{
		ViewRoot->SetVisibility(bEquipped, true);
	}
}

void AArenaWeapon::Equip()
{
	if (!ArenaOwner)
	{
		return;
	}
	bEquipped = true;
	EquipTime = GetWorldTime();
	// UE2: the previous weapon's PutDownTime, then this one's BringUpTime
	NextFireTime = FMath::Max(NextFireTime, EquipTime + EquipDelay + BringUpTime);
	SelectSoundTime = HasSelectSound() ? EquipTime + EquipDelay : -1.f;
	UpTime = EquipTime + EquipDelay + BringUpTime;
	EquipDelay = 0.f;
	if (const AArenaPlayerController* PC = GetPlayer())
	{
		LastFOV = PC->GetDesiredFOV43();
	}
	RecoilOffset = 0.f;
	if (ViewRoot)
	{
		ViewRoot->SetVisibility(true, true);
	}
	if (ViewMesh)
	{
		// Wait for the previous weapon's put-down animation, then bring this one up.
		float ShowAt = EquipTime;
		for (const AArenaWeapon* Other : ArenaOwner->GetWeapons())
		{
			if (Other && Other != this)
			{
				ShowAt = FMath::Max(ShowAt, Other->GetPutDownEndTime());
			}
		}
		// (it can be this one that still goes down: it does, and comes back up)
		const bool bGoesDown = PutDownEndTime > EquipTime;
		ShowViewTime = bGoesDown ? FMath::Max(ShowAt, PutDownEndTime) : ShowAt;
		bViewShown = false;
		PutDownEndTime = -1.f;
		HoldAnimMode = 255;
		if (!bGoesDown)
		{
			ViewMesh->SetHiddenInGame(true);
		}
		ApplyViewFOV();
		TickViewModel(0.f);
	}
}

void AArenaWeapon::Unequip()
{
	StopAllFire();
	if (bEquipped)
	{
		Hum(); // (Weapon.PutDown)
	}
	if (AArenaPlayerController* PC = bEquipped && HasZoom() ? GetPlayer() : nullptr)
	{
		PC->EndZoom();
		PlayZoomSound();
	}
	const bool bWasShown = bEquipped && bViewShown;
	bEquipped = false;
	SelectSoundTime = -1.f;
	if (ViewRoot)
	{
		ViewRoot->SetVisibility(false, true);
	}
	HideLiveBeam();
	if (ViewMesh)
	{
		HoldAnimMode = 255;
		bViewShown = false;
		PutDownEndTime = -1.f;
		// Weapon.PutDown: one that is still coming up goes back to where it came from
		const bool bGoesBack = Art->SelectRate > 0.f && GetWorldTime() < UpTime;
		if (bWasShown && ArenaOwner && !ArenaOwner->IsDead() && (bGoesBack ? PlayViewAnim(Art->SelectAnim, false, 0.f, 0.f, 1.f, PutDownTime)
			: PlayViewAnim(Art->PutDownAnim, false, Art->LowerRate > 0.f ? 0.f : 0.2f, 0.f, Art->LowerRate > 0.f ? Art->LowerRate : 1.f)))
		{
			// Keep the mesh up while it is put away; the next weapon appears afterwards. (One that was zoomed is seen again.)
			ViewMesh->SetVisibility(true);
			ViewMesh->SetHiddenInGame(IsViewHidden());
			ViewMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
			PutDownEndTime = bGoesBack || Art->LowerRate > 0.f ? GetWorldTime() + PutDownTime : ViewAnimEndTime;
		}
	}
}

float AArenaWeapon::GetTimeToPutDown() const
{
	const float Left = bEquipped ? UpTime - BringUpTime - GetWorldTime() : 0.f;
	return Left > 0.f ? Left : PutDownTime;
}

bool AArenaWeapon::IsViewHidden() const
{
	return !ArenaOwner || !ArenaOwner->IsViewedInFirstPerson() || GetHand() > 1.f;
}

void AArenaWeapon::AddAmmo(int32 Amount)
{
	Ammo = FMath::Clamp(Ammo + Amount, 0, MaxAmmo);
}

void AArenaWeapon::FillToInitialAmmo()
{
	Ammo = FMath::Clamp(FMath::Max(Ammo, InitialAmmo), 0, MaxAmmo);
	AltAmmo = FMath::Clamp(FMath::Max(AltAmmo, AltInitialAmmo), 0, AltMaxAmmo);
}

void AArenaWeapon::AddAltAmmo(int32 Amount)
{
	AltAmmo = FMath::Clamp(AltAmmo + Amount, 0, AltMaxAmmo);
}

bool AArenaWeapon::TakeAmmo(uint8 Mode, int32 Amount)
{
	if (bInfiniteAmmo || Mode > 1)
	{
		return true;
	}
	int32& Pool = FireModes[Mode].bUseAltAmmo ? AltAmmo : Ammo;
	const bool bEnough = Pool >= Amount;
	Pool = FMath::Max(0, Pool - Amount);
	return bEnough;
}

bool AArenaWeapon::GiveAmmoPickup()
{
	// UE2 Weapon.HandlePickupQuery: nothing when full, else AmmoAmount up to MaxAmmo
	if (bInfiniteAmmo || Ammo >= MaxAmmo)
	{
		return false;
	}
	AddAmmo(AmmoPickupAmount);
	return true;
}

bool AArenaWeapon::OnRepeatPickup(bool bWeaponStay)
{
	// UE2 Weapon.GiveAmmo (bNoAmmoInstances): picking the weapon up again adds its InitialAmount; with weapon stay
	// (WeaponPickup.AllowRepeatPickup false) an owned weapon can't be picked up at all.
	if (bWeaponStay || bInfiniteAmmo || (Ammo >= MaxAmmo && (AltMaxAmmo <= 0 || AltAmmo >= AltMaxAmmo)))
	{
		return false;
	}
	AddAmmo(InitialAmmo);
	AddAltAmmo(AltInitialAmmo);
	return true;
}

bool AArenaWeapon::HasAmmoFor(uint8 Mode) const
{
	if (Mode > 1)
	{
		return false;
	}
	const FArenaFireMode& FM = FireModes[Mode];
	if (FM.FireType == EArenaFireType::Zoom)
	{
		return true;
	}
	if (bInfiniteAmmo)
	{
		return true;
	}
	if (FM.FireType == EArenaFireType::Shield)
	{
		return Ammo > 0;
	}
	if (FM.AmmoPerShot <= 0)
	{
		return true;
	}
	return GetAmmoFor(Mode) >= FM.AmmoPerShot;
}

bool AArenaWeapon::HasAmmo() const
{
	if (bInfiniteAmmo)
	{
		return true;
	}
	for (uint8 M = 0; M < 2; ++M)
	{
		const EArenaFireType T = FireModes[M].FireType;
		if (T != EArenaFireType::Zoom && T != EArenaFireType::Shield && HasAmmoFor(M))
		{
			return true;
		}
	}
	return false;
}

void AArenaWeapon::ConsumeAmmo(uint8 Mode)
{
	if (bInfiniteAmmo || Mode > 1)
	{
		return;
	}
	int32& Pool = FireModes[Mode].bUseAltAmmo ? AltAmmo : Ammo;
	Pool = FMath::Max(0, Pool - FMath::Max(0, FireModes[Mode].AmmoPerShot));
}

bool AArenaWeapon::CheckOutOfAmmo()
{
	if (bInfiniteAmmo || HasAmmo() || !ArenaOwner || ArenaOwner->IsDead())
	{
		return false;
	}
	if (bEquipped)
	{
		ArenaOwner->SwitchToBestWeapon();
		return true;
	}
	return false;
}

float AArenaWeapon::GetDamageScale() const
{
	return ArenaOwner ? ArenaOwner->GetDamageScale() : 1.f;
}

float AArenaWeapon::GetRefireScale() const
{
	return ArenaOwner ? FMath::Max(0.1f, ArenaOwner->GetRefireScale()) : 1.f;
}

float AArenaWeapon::GetRefireScale(uint8 Mode) const
{
	const FArenaFireMode& FM = FireModes[Mode];
	const float Super = ArenaOwner ? ArenaOwner->SuperBerserk : 1.f;
	return Super > 1.f ? FM.SuperBerserk.X + FM.SuperBerserk.Y / Super : FM.bBerserkRate ? GetRefireScale() : 1.f;
}

float AArenaWeapon::GetFullCharge(uint8 Mode) const
{
	return FireModes[Mode].MaxChargeTime * (FireModes[Mode].bBerserkCharge ? GetRefireScale() : 1.f);
}

float AArenaWeapon::GetProjectileSpeed(uint8 Mode) const
{
	if (Mode > 1 || FireModes[Mode].FireType != EArenaFireType::Projectile)
	{
		return 0.f;
	}
	return FireModes[Mode].Projectile.Speed;
}

bool AArenaWeapon::CanBeThrown() const
{
	for (uint8 Mode = 0; Mode < 2; ++Mode)
	{
		if ((IsChargeMode(Mode) && IsFiring(Mode)) || !IsReadyToFire(Mode))
		{
			return false;
		}
	}
	return CanBeDropped();
}

bool AArenaWeapon::CanBeDropped() const
{
	return HasAmmo() && ArenaSP::GetStockValue(ArenaWeaponHand::UE2WeaponClass(GetClass()), TEXT("bCanThrow")).ToBool();
}

void AArenaWeapon::HolderDied()
{
	for (uint8 Mode = 0; Mode < 2; ++Mode)
	{
		const FArenaFireMode& FM = FireModes[Mode];
		const bool bShoots = bFireHeld[Mode] && IsChargeMode(Mode) && bEquipped && ArenaOwner && HasAmmoFor(Mode) && GetWorldTime() >= NextFireTime;
		const float Alpha = !bShoots || FM.MaxChargeTime <= 0.f ? 1.f : FMath::Clamp((GetWorldTime() - ChargeStart[Mode]) / GetFullCharge(Mode), 0.f, 1.f);
		if (bShoots)
		{
			FireShot(Mode, Alpha);
		}
		StopFire(Mode); // (which shoots nothing for a dead one)
	}
}

bool AArenaWeapon::IsChargeMode(uint8 Mode) const
{
	if (Mode > 1)
	{
		return false;
	}
	const FArenaFireMode& FM = FireModes[Mode];
	return FM.FireType == EArenaFireType::Melee
		|| ((FM.FireType == EArenaFireType::Hitscan || FM.FireType == EArenaFireType::Projectile) && FM.MaxChargeTime > 0.f);
}

// ------------------------------------------------------------------------------------------------
// Fire input
// ------------------------------------------------------------------------------------------------

void AArenaWeapon::StartFire(uint8 Mode)
{
	if (Mode > 1 || !bEquipped || !ArenaOwner || ArenaOwner->IsDead() || bFireHeld[Mode])
	{
		return;
	}
	const FArenaFireMode& FM = FireModes[Mode];
	const float Now = GetWorldTime();
	bFireHeld[Mode] = true;

	switch (FM.FireType)
	{
	case EArenaFireType::Zoom:
	case EArenaFireType::Shield:
	case EArenaFireType::Beam:
		ChargeStart[Mode] = Now;
		break;
	default:
		ChargeStart[Mode] = FMath::Max(Now, NextFireTime);
		break;
	}

	if (FM.FireType == EArenaFireType::Zoom)
	{
		bZoomWaits = ZoomsWith(Mode);
		TickZoom();
		return;
	}

	if (!HasAmmoFor(Mode))
	{
		CheckOutOfAmmo();
		return;
	}

	if (FM.PreFireTime <= 0.f || !Art || !Art->bMechanicalView)
	{
		StartViewHold(Mode);
	}

	if (FM.FireType == EArenaFireType::Shield)
	{
		ShieldAccum = 0.f;
		PlayFireSound(Mode, GetMuzzleLocation(), 0.6f, 1.3f);
		return;
	}

	// UE2: an idle weapon fires at once (after PreFireTime: minigun wind-up); NextFireTime then advances by FireRate.
	if (FM.FireType == EArenaFireType::Hitscan || FM.FireType == EArenaFireType::Projectile || FM.FireType == EArenaFireType::Beam)
	{
		NextFireTime = FMath::Max(NextFireTime, Now + FM.PreFireTime);
	}
	// Instant response for automatic modes (Tick keeps the loop going while held).
	if ((FM.FireType == EArenaFireType::Hitscan || FM.FireType == EArenaFireType::Projectile) && !IsChargeMode(Mode) && Now >= NextFireTime && MayShoot(Mode))
	{
		FireShot(Mode, 0.f);
		AdvanceFireTime(Mode, Now);
		CheckOutOfAmmo();
	}
}

void AArenaWeapon::StartViewHold(uint8 Mode)
{
	if (Art && Art->HoldAnim[Mode] && bViewShown &&
		PlayViewAnim(Art->HoldAnim[Mode], Art->bLoopHold[Mode], 0.f, 0.f,
			Art->HoldRate[Mode] / (Art->bScaleHoldWithRefire ? GetRefireScale(Mode) : 1.f), Art->HoldTween[Mode]))
	{
		HoldAnimMode = Mode;
	}
}

const TCHAR* AArenaWeapon::GetShotAnim(uint8 Mode, float ChargeAlpha) const
{
	return Art->FireAnim[Mode];
}

void AArenaWeapon::AdvanceFireTime(uint8 Mode, float Now)
{
	// UE2 WeaponFire.ModeDoFire: NextFireTime += FireRate, never behind by more than one shot
	const float Rate = GetFireRate(Mode);
	NextFireTime = FMath::Max(NextFireTime + Rate, Now - Rate * 0.5f);
	NextFireTime = FMath::Max(NextFireTime, Now + 0.0001f);
}

void AArenaWeapon::StopFire(uint8 Mode)
{
	if (Mode > 1 || !bFireHeld[Mode])
	{
		return;
	}
	bFireHeld[Mode] = false;
	const FArenaFireMode& FM = FireModes[Mode];

	if (ZoomsWith(Mode))
	{
		if (AArenaPlayerController* PC = bZoomWaits ? nullptr : GetPlayer())
		{
			PC->ReleaseZoom();
		}
		bZoomWaits = false;
	}

	if (HoldAnimMode == Mode)
	{
		// Back to idle unless the release fires a shot (which plays its own animation)
		HoldAnimMode = 255;
		ViewAnimEndTime = GetWorldTime();
	}

	if (FM.FireType == EArenaFireType::Beam)
	{
		const uint8 Other = 1 - Mode;
		if (!(bFireHeld[Other] && FireModes[Other].FireType == EArenaFireType::Beam))
		{
			HideLiveBeam();
		}
	}

	if (IsChargeMode(Mode) && bEquipped && ArenaOwner && !ArenaOwner->IsDead())
	{
		const float Now = GetWorldTime();
		if (Now >= NextFireTime && HasAmmoFor(Mode))
		{
			const float Alpha = FM.MaxChargeTime > 0.f ? FMath::Clamp((Now - ChargeStart[Mode]) / GetFullCharge(Mode), 0.f, 1.f) : 1.f;
			FireShot(Mode, Alpha);
			NextFireTime = Now + GetFireRate(Mode);
			CheckOutOfAmmo();
		}
	}
}

void AArenaWeapon::StopAllFire()
{
	bFireHeld[0] = false;
	bFireHeld[1] = false;
	bZoomWaits = false;
	HideLiveBeam();
}

// ------------------------------------------------------------------------------------------------
// Zoom
// ------------------------------------------------------------------------------------------------

float AArenaWeapon::GetZoomFOV() const
{
	// (hidden: its owner drives a vehicle, which may have a zoom of its own)
	const AArenaPlayerController* PC = bEquipped && !IsHidden() && HasZoom() ? GetPlayer() : nullptr;
	return PC && PC->GetZoom().IsZoomed() ? PC->GetZoom().DesiredFOV : 0.f;
}

void AArenaWeapon::SetOptics(EArenaOptics Now)
{
	if (Now == EArenaOptics::ScriptWithGun && GetZoomFOV() <= 0.f)
	{
		Now = FMath::Max(Optics, EArenaOptics::Script);
	}
	Optics = Now;
}

void AArenaWeapon::TickZoom()
{
	if (!bEquipped || IsHidden())
	{
		return;
	}
	if (bZoomWaits && GetWorldTime() >= UpTime)
	{
		// (UT2004's engine gives a weapon the button that is held once it is up)
		bZoomWaits = false;
		if (AArenaPlayerController* PC = GetPlayer())
		{
			PC->PressZoom();
		}
	}
	PlayZoomSound();
}

void AArenaWeapon::PlayZoomSound()
{
	// RenderOverlays: it starts anew in every picture for which the zoom has changed, and cuts itself off
	const AArenaPlayerController* PC = Optics == EArenaOptics::Own && (ZoomsWith(0) || ZoomsWith(1)) ? GetPlayer() : nullptr;
	if (!PC || PC->GetDesiredFOV43() == LastFOV || !ArenaOwner->IsViewedInFirstPerson())
	{
		return;
	}
	const TCHAR* const Sound = PC->GetDesiredFOV43() < LastFOV ? TEXT("WeaponSounds.LightningGun.LightningZoomIn") : TEXT("WeaponSounds.LightningGun.LightningZoomOut");
	LastFOV = PC->GetDesiredFOV43();
	PlayItsSound(Sound, ArenaSounds::ESlot::Misc);
}

// ------------------------------------------------------------------------------------------------
// Tick / firing loop
// ------------------------------------------------------------------------------------------------

void AArenaWeapon::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	const float Now = GetWorldTime();

	if (SelectSoundTime >= 0.f && Now >= SelectSoundTime)
	{
		SelectSoundTime = -1.f;
		if (ArenaOwner && !ArenaOwner->IsDead())
		{
			PlayItsSound(FindSelectSound(), ArenaSounds::ESlot::Interact, ArenaSounds::DefaultVolume, ArenaSounds::DefaultRadius);
		}
	}
	for (int32 i = 0; i < LateSounds.Num();)
	{
		if (Now < LateSounds[i].At)
		{
			++i;
			continue;
		}
		const FLateSound Late = LateSounds[i];
		LateSounds.RemoveAt(i);
		if (ArenaOwner && !ArenaOwner->IsDead())
		{
			PlayItsSound(Late.Sound, ArenaSounds::ESlot::None, ArenaSounds::DefaultVolume, Late.Radius);
		}
	}
	if (ReloadTime >= 0.f && Now >= ReloadTime)
	{
		// (ONSAVRiLFire.Timer: only a gun that is up)
		ReloadTime = -1.f;
		if (bEquipped && Now >= UpTime && ArenaOwner && !ArenaOwner->IsDead() && Art && Art->ReloadAnim)
		{
			if (ViewMesh && bViewShown)
			{
				PlayViewAnim(Art->ReloadAnim, false, 0.f, 0.f, Art->ReloadRate);
			}
			if (Art->ReloadSound)
			{
				// (also on a server, which doesn't send it)
				PlayItsSound(Art->ReloadSound, ArenaSounds::ESlot::None, ArenaSounds::DefaultVolume, 512.f);
			}
		}
	}

	TickZoom();

	// View model: recoil kick and bring-up animation.
	RecoilOffset = FMath::FInterpTo(RecoilOffset, 0.f, DeltaSeconds, 9.f);
	TickViewModel(DeltaSeconds);
	if (ViewRoot && bEquipped && ViewMesh)
	{
		// The imported model animates itself (select, fire kick); only its placement is applied.
		ViewRoot->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
	}
	else if (ViewRoot && bEquipped)
	{
		const float Raise = FMath::Clamp((Now - EquipTime) / 0.2f, 0.f, 1.f);
		const float Lower = FMath::Square(1.f - Raise) * 30.f;
		ViewRoot->SetRelativeLocationAndRotation(
			FVector(-RecoilOffset, 0.f, -RecoilOffset * 0.12f - Lower),
			FRotator(RecoilOffset * 0.8f - Lower * 0.6f, 0.f, 0.f));
		for (UStaticMeshComponent* Part : ViewParts)
		{
			if (Part)
			{
				Part->SetHiddenInGame(IsHiddenByZoom());
			}
		}
	}

	if (!bEquipped || !ArenaOwner || ArenaOwner->IsDead())
	{
		if (bBeamActive)
		{
			HideLiveBeam();
		}
		if (ArenaOwner && ArenaOwner->IsDead())
		{
			bFireHeld[0] = bFireHeld[1] = false;
		}
		return;
	}

	bool bAnyBeam = false;
	for (uint8 M = 0; M < 2; ++M)
	{
		if (!bFireHeld[M])
		{
			continue;
		}
		const FArenaFireMode& FM = FireModes[M];

		if (IsChargeMode(M))
		{
			// Bots can't hold a charge forever: auto-release shortly after full charge.
			if (Cast<AArenaBotController>(ArenaOwner->GetController()) && Now - ChargeStart[M] > GetFullCharge(M) + 0.6f)
			{
				StopFire(M);
				if (!bEquipped)
				{
					return;
				}
			}
			continue;
		}

		switch (FM.FireType)
		{
		case EArenaFireType::Hitscan:
		case EArenaFireType::Projectile:
			if (Now >= NextFireTime && MayShoot(M))
			{
				if (HasAmmoFor(M))
				{
					FireShot(M, 0.f);
					AdvanceFireTime(M, Now);
				}
				if (CheckOutOfAmmo() || !bEquipped)
				{
					return;
				}
			}
			break;

		case EArenaFireType::Beam:
			if (HasAmmoFor(M))
			{
				bAnyBeam = true;
				HoldBeam(M, DeltaSeconds);
				UpdateLiveBeam(M);
				if (Now - LastBeamSoundTime > 0.45f)
				{
					LastBeamSoundTime = Now;
					PlayFireSound(M, GetMuzzleLocation(), 0.7f, FMath::FRandRange(0.95f, 1.05f));
				}
				if (Now >= NextFireTime)
				{
					FireShot(M, 0.f);
					AdvanceFireTime(M, Now);
					if (CheckOutOfAmmo() || !bEquipped)
					{
						return;
					}
				}
			}
			else if (CheckOutOfAmmo())
			{
				return;
			}
			break;

		case EArenaFireType::Shield:
			if (!bInfiniteAmmo && Ammo > 0)
			{
				ShieldAccum += DeltaSeconds;
				const float Interval = FMath::Max(0.02f, FM.RefireTime);
				while (ShieldAccum >= Interval && Ammo > 0)
				{
					ShieldAccum -= Interval;
					Ammo = FMath::Max(0, Ammo - FMath::Max(1, FM.AmmoPerShot));
				}
			}
			break;

		case EArenaFireType::Zoom:
		default:
			break;
		}
	}

	// net play: the beam while the server fires it (LinkBeamEffect.Tick of a first-person shooter: from our weapon along
	// our view)
	for (uint8 M = 0; M < 2; ++M)
	{
		if (bNetFireHeld[M] && FireModes[M].FireType == EArenaFireType::Beam)
		{
			bAnyBeam = true;
			UpdateLiveBeam(M);
			if (Now - LastBeamSoundTime > 0.45f)
			{
				LastBeamSoundTime = Now;
				PlayFireSound(M, GetMuzzleLocation(), 0.7f, FMath::FRandRange(0.95f, 1.05f));
			}
		}
	}

	if (!bAnyBeam && bBeamActive)
	{
		HideLiveBeam();
	}
}

void AArenaWeapon::FireShot(uint8 Mode, float ChargeAlpha)
{
	if (Mode > 1 || !ArenaOwner)
	{
		return;
	}
	const FArenaFireMode& FM = FireModes[Mode];
	SpawnMode = Mode;
	bFreeShot = false;
	++NetShotCount;
	NetShotMode = Mode;
	switch (FM.FireType)
	{
	case EArenaFireType::Hitscan:    FireHitscan(Mode, ChargeAlpha); break;
	case EArenaFireType::Projectile: FireProjectile(Mode, ChargeAlpha); break;
	case EArenaFireType::Beam:       FireBeamTick(Mode, FM.RefireTime); break;
	case EArenaFireType::Melee:      FireMelee(Mode, ChargeAlpha); break;
	default: return;
	}

	if (!bFreeShot)
	{
		ConsumeAmmo(Mode);
	}

	if (ArenaOwner)
	{
		// UE2 WeaponFire.ModeDoFire -> ShakeView (locally controlled shooter): PlayerController.WeaponShakeView
		ArenaViewShake::WeaponShakeView(ArenaOwner->GetController(), FM.Shake);
		ArenaOwner->NotifyWeaponFired(Mode);
		// UE2 WeaponFire: the shooter makes a noise bots hear (Pawn.MakeNoise(1.0))
		AArenaBotController::ReportNoise(ArenaOwner, ArenaOwner->GetActorLocation(), 1.f);
	}
	if (FM.FireType != EArenaFireType::Beam)
	{
		PlayFireEffects(Mode, ChargeAlpha);
	}
}

void AArenaWeapon::PlayFireEffects(uint8 Mode, float ChargeAlpha)
{
	const FArenaFireMode& FM = FireModes[Mode];
	const FVector Muzzle = GetMuzzleLocation();
	if (!NetState.bSoundsItself)
	{
		PlayFireSound(Mode, Muzzle, 1.f, FMath::FRandRange(0.96f, 1.04f));
	}

	LastShotTime[Mode] = GetWorldTime();
	ShowMuzzleFlash(Mode, FM.FireType == EArenaFireType::Melee ? 1.f + 2.f * ChargeAlpha : FMath::Clamp(0.6f + FM.BeamWidth * 0.12f + FM.NumShots * 0.05f, 0.6f, 2.f));

	if (ViewMesh && Art && bViewShown && Art->FireAnim[Mode] && HoldAnimMode != Mode)
	{
		// A new shot interrupts the stock clip at its authored playback rate.
		const float Refire = FMath::Max(0.05f, FM.RefireTime * GetRefireScale(Mode));
		const float Rate = Art->ShotRate[Mode];
		if (PlayViewAnim(GetShotAnim(Mode, ChargeAlpha), false, 0.f, Rate > 0.f ? 0.f : Refire,
			Rate > 0.f ? Rate / GetRefireScale(Mode) : 1.f, Art->ShotTween[Mode]))
		{
			HoldAnimMode = 255;
		}
	}

	if (Mode == 0 && Art && Art->ReloadAnim)
	{
		ReloadTime = GetWorldTime() + Art->ReloadDelay * GetRefireScale(Mode);
	}

	const float ShotDamage = (FM.FireType == EArenaFireType::Projectile ? FM.Projectile.Damage : FM.Damage) * FMath::Max(1, FM.NumShots);
	AddRecoil(FMath::Clamp(ShotDamage / 18.f, 0.6f, 7.f) * (0.7f + 0.3f * ChargeAlpha));
}

void AArenaWeapon::PlayNetFireEffects(uint8 Mode)
{
	if (Mode > 1)
	{
		return;
	}
	PlayFireEffects(Mode, 0.f);
	const FArenaFireMode& FM = FireModes[Mode];
	UWorld* World = GetWorld();
	if (!bNetOwnerTracers || FM.FireType != EArenaFireType::Hitscan || !World)
	{
		return;
	}
	// AssaultAttachment / MinigunAttachment.UpdateTracer of a first-person shooter: the tracer leaves along our own view
	// (cosmetic only, the server's trace decides the hit); its hit effect comes from the server's mHitLocation
	// (Net/UE2NetWorld.cpp, ApplyAttachment)
	FVector Start, Dir;
	GetAim(Start, Dir);
	const float Spread = GetHitscanSpread(Mode);
	if (Spread > 0.f)
	{
		Dir = (Dir + FMath::VRand() * FMath::FRand() * Spread).GetSafeNormal();
	}
	else if (FM.Spread > 0.f)
	{
		Dir = FMath::VRandCone(Dir, FMath::DegreesToRadians(FM.Spread));
	}
	const FVector End = Start + Dir * FM.Range;
	FHitResult Hit;
	const bool bHit = WeaponTrace(Start, End, Hit);
	const FVector Place = bHit ? FVector(Hit.ImpactPoint) : End;
	if (!ArenaWeaponEffects::Trace(*this, Mode, Place))
	{
		ArenaFX::SpawnBeam(World, GetMuzzleLocation(), Place, FM.Color, FM.BeamWidth, FMath::Clamp(FM.BeamWidth * 0.06f, 0.05f, 0.6f), GetArtBeamStyle(Mode));
	}
}

bool AArenaWeapon::IsNetAutoFire(uint8 Mode) const
{
	return Mode < 2 && (FireModes[Mode].FireType == EArenaFireType::Hitscan || FireModes[Mode].FireType == EArenaFireType::Projectile)
		&& !IsChargeMode(Mode);
}

bool AArenaWeapon::SetNetFireHeld(uint8 Mode, bool bHeld, bool bReady)
{
	if (Mode > 1 || bNetFireHeld[Mode] == bHeld)
	{
		return false;
	}
	bNetFireHeld[Mode] = bHeld;
	const FArenaFireMode& FM = FireModes[Mode];
	NetFireHeldChanged(Mode, bHeld);
	if (FM.FireType == EArenaFireType::Zoom)
	{
		// zooms and laser sights are the client's own (SniperZoom, PainterZoom, ONSAVRiLAltFire, ONSMineLayerAltFire run
		// on the owning client): the weapon's own StartFire / StopFire, which fire nothing
		if (bHeld)
		{
			StartFire(Mode);
		}
		else
		{
			StopFire(Mode);
		}
		return false;
	}
	if (bHeld)
	{
		// as StartFire: WeaponFire.PlayStartHold (the charge / hold animation), the shield's start sound
		ChargeStart[Mode] = GetWorldTime();
		if (FM.PreFireTime <= 0.f || !Art || !Art->bMechanicalView)
		{
			StartViewHold(Mode);
		}
		if (FM.FireType == EArenaFireType::Shield)
		{
			PlayFireSound(Mode, GetMuzzleLocation(), 0.6f, 1.3f);
		}
		return false;
	}
	if (HoldAnimMode == Mode)
	{
		HoldAnimMode = 255;
		ViewAnimEndTime = GetWorldTime();
	}
	if (!IsChargeMode(Mode) || !bReady || !bEquipped)
	{
		return false;
	}
	// bFireOnRelease (shield gun, bio and assault rifle alt, rocket load): the shot's effects when the button comes up
	const float Alpha = FM.MaxChargeTime > 0.f ? FMath::Clamp((GetWorldTime() - ChargeStart[Mode]) / GetFullCharge(Mode), 0.f, 1.f) : 1.f;
	PlayFireEffects(Mode, Alpha);
	return true;
}

void AArenaWeapon::AddRecoil(float Amount)
{
	RecoilOffset = FMath::Clamp(RecoilOffset + Amount, 0.f, 14.f);
}

// ------------------------------------------------------------------------------------------------
// Aim & traces
// ------------------------------------------------------------------------------------------------

void AArenaWeapon::GetAim(FVector& OutStart, FVector& OutDir) const
{
	if (!ArenaOwner)
	{
		OutStart = GetActorLocation();
		OutDir = GetActorForwardVector();
		return;
	}
	OutStart = ArenaOwner->Camera ? ArenaOwner->Camera->GetComponentLocation() : ArenaOwner->GetPawnViewLocation();
	OutDir = ArenaOwner->GetViewRotation().Vector().GetSafeNormal();
	if (OutDir.IsNearlyZero())
	{
		OutDir = ArenaOwner->GetActorForwardVector();
	}
}

// The view model's muzzle attach point. A stock weapon uses the stand-in's named socket ("tip"). A mod weapon's own
// first-person mesh (grafted on by Net/UE2NetModWeapons) rarely has that socket, so fall back to the mesh's own muzzle
// bone — UT2004 weapon rigs name it Muzzle / *Flash* / tip — found by DoesSocketExist (which matches bones too). Keeps
// the flash and the tracer on the barrel instead of at the model's origin (the hands). NAME_None: neither exists, and
// the caller uses the component transform / MuzzleOffset.
static FName ResolveMuzzleSocket(const USkeletalMeshComponent* Mesh, const FName& Preferred)
{
	if (!Mesh)
	{
		return NAME_None;
	}
	if (!Preferred.IsNone() && Mesh->DoesSocketExist(Preferred))
	{
		return Preferred;
	}
	const TArray<FName> Names = Mesh->GetAllSocketNames();
	for (const TCHAR* Key : { TEXT("muzzle"), TEXT("flash"), TEXT("barrel"), TEXT("tip") })
	{
		for (const FName& N : Names)
		{
			if (N.ToString().Contains(Key)) // FString::Contains ignores case by default
			{
				return N;
			}
		}
	}
	return NAME_None;
}

FVector AArenaWeapon::GetMuzzleLocation() const
{
	if (ArenaOwner)
	{
		if (ArenaOwner->IsViewedInFirstPerson() && GetHand() > 1.f)
		{
			// Weapon.GetEffectStart: WeaponCentered (Hidden hand) -> CenteredEffectStart, the pawn's location
			return ArenaOwner->GetPlace();
		}
		if (ArenaOwner->IsViewedInFirstPerson() && ViewEffects && bViewShown)
		{
			// (in the world: UT2004 does not care that the gun has a field of view of its own, and shots start beside its muzzle)
			return ViewEffects->GetEffectStart();
		}
		if (ArenaOwner->IsViewedInFirstPerson())
		{
			// First person: the imported view model's muzzle, mapped to where it appears on screen
			// (the model is drawn with its own field of view and scale).
			const FName Socket = ResolveMuzzleSocket(ViewMesh, Art && Art->MuzzleSocket ? FName(Art->MuzzleSocket) : NAME_None);
			if (ViewMesh && bViewShown && !Socket.IsNone() && ArenaOwner->Camera)
			{
				FMinimalViewInfo View;
				ArenaOwner->Camera->GetCameraView(0.f, View);
				const FVector Socketed = ViewMesh->GetSocketLocation(Socket);
				return View.bUseFirstPersonParameters ? View.TransformWorldToFirstPerson(Socketed, true) : Socketed;
			}
		}
		else
		{
			// Seen from outside: the weapon in the model's hand
			FVector Hand;
			if (ArenaOwner->GetThirdPersonMuzzle(Hand))
			{
				return Hand;
			}
		}
	}
	if (ViewRoot)
	{
		return ViewRoot->GetComponentTransform().TransformPosition(MuzzleOffset);
	}
	return GetActorLocation();
}

bool AArenaWeapon::GetViewPlace(const FVector& EffectOffset, FVector& Out) const
{
	const ArenaWeaponHand::FViewParams& P = GetViewParams();
	const float Hand = GetHand();
	if (!ArenaOwner || !ArenaOwner->IsViewedInFirstPerson() || !P.bValid || Hand > 1.f)
	{
		return false; // (2: hidden)
	}
	// Weapon.RenderOverlays: PlayerViewOffset (SmallViewOffset), Y x Hand or CenteredOffsetY; Pawn.CalcDrawOffset scales it by
	// 0.9 / DisplayFOV * 100 from the eye (Location + EyeHeight)
	FVector Offset = ArenaWeaponHand::UseSmallWeapons(ArenaOwner->GetController()) ? P.SmallOffset : P.Offset;
	Offset.Y = Hand == 0.f ? P.CenteredOffsetY : Offset.Y * Hand;
	Offset *= 90.f / P.DisplayFOV;
	Offset += FVector(EffectOffset.X, EffectOffset.Y * Hand, EffectOffset.Z);
	FVector Eye, Dir;
	GetAim(Eye, Dir);
	Out = Eye + ArenaOwner->GetViewRotation().RotateVector(Offset * ArenaUE2World::Scale);
	return true;
}

FVector AArenaWeapon::GetKeptEffectStart(const FString& Effect) const
{
	FArenaUE2ActorDesc Desc;
	if (ArenaOwner && ArenaOwner->IsViewedInFirstPerson() && GetHand() > 1.f)
	{
		return ArenaOwner->GetPlace(); // (WeaponCentered)
	}
	FVector Place;
	return ArenaUE2Effects::GetAnyClassDesc(Effect, Desc) && GetViewPlace(Desc.Props.Vec(TEXT("EffectOffset")), Place) ? Place : GetMuzzleLocation();
}

FVector AArenaWeapon::GetPlace() const
{
	FVector Place;
	return GetViewPlace(FVector::ZeroVector, Place) ? Place : GivenAt;
}

bool AArenaWeapon::GetAimedPlace(float Range, FVector& OutPlace, FHitResult& OutHit) const
{
	FVector Eye, Dir;
	GetAim(Eye, Dir);
	const FVector Start = Eye + Dir * (ArenaOwner ? ArenaOwner->GetSimpleCollisionRadius() : 0.f), End = Start + Dir * Range;
	const bool bHit = WeaponTrace(Start, End, OutHit);
	OutPlace = bHit ? FVector(OutHit.ImpactPoint) : End;
	return bHit;
}

bool AArenaWeapon::WeaponTrace(const FVector& Start, const FVector& End, FHitResult& OutHit, const AActor* ExtraIgnore, bool bIgnoreOwner) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	FCollisionQueryParams QP(SCENE_QUERY_STAT(ArenaWeaponTrace), false, this);
	if (ArenaOwner && bIgnoreOwner)
	{
		QP.AddIgnoredActor(ArenaOwner);
	}
	if (ExtraIgnore)
	{
		QP.AddIgnoredActor(ExtraIgnore);
	}

	// Skip triggers / pickups / other non-solid things that happen to block the weapon channel.
	for (int32 Attempt = 0; Attempt < 6; ++Attempt)
	{
		if (!World->LineTraceSingleByChannel(OutHit, Start, End, ECC_Weapon, QP))
		{
			return false;
		}
		AActor* HitActor = OutHit.GetActor();
		UPrimitiveComponent* HitComp = OutHit.GetComponent();
		bool bSolid = true;
		static const FName ShootableTag(TEXT("ArenaShootable"));
		if (HitComp && !Cast<APawn>(HitActor) && !Cast<AArenaProjectile>(HitActor) && !(HitActor && HitActor->ActorHasTag(ShootableTag)))
		{
			// solid: blocks players, or world geometry only shots stop at (terrain, ARENA_SHOT_BLOCKER_TAG)
			bSolid = HitComp->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block || HitComp->ComponentHasTag(ARENA_SHOT_BLOCKER_TAG);
		}
		if (bSolid)
		{
			return true;
		}
		if (HitActor)
		{
			QP.AddIgnoredActor(HitActor);
		}
		else if (HitComp)
		{
			QP.AddIgnoredComponent(HitComp);
		}
		else
		{
			return true;
		}
	}
	return false;
}

// ------------------------------------------------------------------------------------------------
// Fire types
// ------------------------------------------------------------------------------------------------

FString AArenaWeapon::GetDamageType(uint8 Mode, bool bHead) const
{
	const ArenaWeaponEffects::FRules* Rules = ArenaWeaponEffects::FindRules(*this);
	const ArenaWeaponEffects::FMode* Fire = Rules && Mode < 2 ? &Rules->Modes[Mode] : nullptr;
	return !Fire ? FString() : bHead && !Fire->HeadDamage.IsEmpty() ? Fire->HeadDamage : Fire->Damage;
}

void AArenaWeapon::ProcessHitscanHit(uint8 Mode, const FHitResult& Hit, const FVector& ShotDir, float BaseDamage)
{
	AActor* Victim = Hit.GetActor();
	if (!IsValid(Victim) || Mode > 1)
	{
		return;
	}
	const FArenaFireMode& FM = FireModes[Mode];

	FArenaHitInfo Info;
	Info.WeaponName = WeaponName;
	Info.DamageType = GetDamageType(Mode);
	Info.Momentum = ShotDir.GetSafeNormal() * FM.Momentum;
	Info.bRadial = false;
	Info.HitLocation = Hit.ImpactPoint;

	// Goop on the ground / shock cores take the hit (UE2 TakeDamage of bProjTarget projectiles)
	if (AArenaProjectile* Proj = Cast<AArenaProjectile>(Victim))
	{
		Proj->TakeProjectileDamage(GetOwnerController(), false);
		return;
	}

	float Damage = BaseDamage;
	if (FM.HeadshotMultiplier > 0.f)
	{
		if (const AArenaCharacter* Char = Cast<AArenaCharacter>(Victim))
		{
			if (Char->IsHeadshotUE2(Hit.ImpactPoint, ShotDir))
			{
				Damage *= FM.HeadshotMultiplier;
				Info.bHeadshot = true;
				Info.DamageType = GetDamageType(Mode, true);
			}
		}
		else if (AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(Victim); Vehicle && Vehicle->IsHeadShot(Hit.ImpactPoint, ShotDir))
		{
			// (SniperFire.DoTrace: it goes to him instead)
			Info.bHeadshot = true;
			Info.DamageType = GetDamageType(Mode, true);
			Vehicle->HurtRider(0, Damage * FM.HeadshotMultiplier, GetOwnerController(), this, Info);
			return;
		}
	}
	ArenaDamage::ApplyDamage(Victim, Damage, GetOwnerController(), this, Info);
}

void AArenaWeapon::FireHitscan(uint8 Mode, float ChargeAlpha)
{
	UWorld* World = GetWorld();
	if (!World || Mode > 1)
	{
		return;
	}
	const FArenaFireMode& FM = FireModes[Mode];

	FVector Start, Dir;
	GetAim(Start, Dir);
	const FVector Muzzle = GetMuzzleLocation();
	if (FM.bReflective && ArenaOwner && ArenaOwner->IsPlayerControlled())
	{
		// ShockBeamFire.DoFireEffect: a player's beam starts at ShockProjFire's ProjSpawnOffset (24, 8, 0) UU
		// (Hand x Y; nothing sideways when the weapon is centred or hidden)
		const float Hand = GetHand();
		Start += Dir.Rotation().RotateVector(FVector(48.f, Hand > 1.f ? 0.f : 16.f * Hand, 0.f));
	}
	Dir = AdjustAimForShot(Mode, Start, Dir);
	WarnInstantTarget(Mode, Dir);

	const int32 NumShots = FMath::Max(1, FM.NumShots);
	const float SpreadRad = FMath::DegreesToRadians(FMath::Max(0.f, FM.Spread));
	const float BeamLife = FMath::Clamp(FM.BeamWidth * 0.06f, 0.05f, 0.6f);

	for (int32 i = 0; i < NumShots; ++i)
	{
		// UE2 InstantFire: DamageMin, half the time + Rand(DamageMax - DamageMin + 1)
		// (StartBerserk of the assault rifle and the minigun: DamageMin and DamageMax x 1.33, whole numbers)
		const bool bHarder = FM.bBerserkDamage && ArenaOwner && ArenaOwner->IsBerserk();
		const float Least = bHarder ? FMath::FloorToFloat(FM.Damage * 1.33f) : FM.Damage;
		const float Most = bHarder ? FMath::FloorToFloat(FM.DamageMax * 1.33f) : FM.DamageMax;
		float Damage = Least;
		if (Most > Least && FMath::FRand() > 0.5f)
		{
			Damage += float(FMath::RandRange(0, int32(Most - Least)));
		}
		Damage *= GetDamageScale();
		if (FM.MaxChargeTime > 0.f)
		{
			Damage *= FMath::Lerp(0.4f, 1.f, ChargeAlpha);
		}
		// UE2 InstantFire.DoFireEffect: Aim + VRand() x FRand() x Spread
		const float UE2Spread = GetHitscanSpread(Mode);
		const FVector ShotDir = UE2Spread > 0.f ? (Dir + FMath::VRand() * FMath::FRand() * UE2Spread).GetSafeNormal()
			: (SpreadRad > 0.f ? FMath::VRandCone(Dir, SpreadRad) : Dir);
		// UE2 InstantFire.DoTrace: a reflective beam that hits a raised Shield Gun goes on from the hit point along the
		// holder's view (ReflectNum < 4); after the first reflection it can hit the shooter too.
		FVector SegStart = Start;
		FVector SegDir = ShotDir;
		FVector BeamFrom = Muzzle;
		const AActor* Reflector = nullptr;
		for (int32 ReflectNum = 0; ReflectNum < 5; ++ReflectNum)
		{
			const FVector End = SegStart + SegDir * FM.Range;
			FHitResult Hit;
			const bool bHit = WeaponTrace(SegStart, End, Hit, Reflector, ReflectNum == 0);
			const FVector HitPoint = bHit ? FVector(Hit.ImpactPoint) : End;
			FVector RefNormal;
			AArenaCharacter* HitChar = bHit ? Cast<AArenaCharacter>(Hit.GetActor()) : nullptr;
			const bool bReflect = FM.bReflective && HitChar && ReflectNum < 4
				&& HitChar->CheckShieldReflect(HitPoint, RefNormal, int32(FM.Damage * 0.25f));
			const bool bStockBeam = ArenaBeams::Shoot(*this, Mode, bHit && !bReflect ? &Hit : nullptr, HitPoint, ReflectNum > 0 ? &BeamFrom : nullptr);
			if (bHit && !bReflect)
			{
				ProcessHitscanHit(Mode, Hit, SegDir, Damage);
			}
			if (!bStockBeam && !bReflect && !ArenaHits::Show(*this, Mode, bHit ? &Hit : nullptr, HitPoint) && bHit)
			{
				ArenaFX::SpawnImpact(World, Hit.ImpactPoint, Hit.ImpactNormal, FM.Color, 8.f + FM.BeamWidth * 3.f, GetArtImpactStyle(Mode));
			}
			if (!bStockBeam && !ArenaWeaponEffects::Trace(*this, Mode, HitPoint))
			{
				ArenaFX::SpawnBeam(World, BeamFrom, HitPoint, FM.Color, FM.BeamWidth, BeamLife, GetArtBeamStyle(Mode));
			}
			if (ReflectNum == 0 && i == 0)
			{
				// hosting for UT2004 clients: the shot's line (beam effects, WeaponAttachment.mHitLocation)
				NetShotStart = BeamFrom;
				NetShotEnd = HitPoint;
				NetShotNormal = bHit ? FVector(Hit.ImpactNormal) : FVector::ZeroVector;
				++NetHitscanCount;
			}
			if (!bReflect)
			{
				break;
			}
			ReflectCount++;
			SegStart = HitPoint;
			SegDir = RefNormal;
			BeamFrom = HitPoint;
			Reflector = HitChar;
		}
	}
}

FVector AArenaWeapon::GetProjectileStart(uint8 Mode, FVector& OutDir)
{
	UWorld* World = GetWorld();
	FVector Eye, Dir;
	GetAim(Eye, Dir);
	const FRotator AimRot = Dir.Rotation();
	OutDir = Dir;
	if (!World || !ArenaOwner)
	{
		return Eye;
	}
	// UE2 ProjectileFire.DoFireEffect: StartProj = eye + X x ProjSpawnOffset.X + Hand x Y x ProjSpawnOffset.Y +
	// Z x ProjSpawnOffset.Z (right handed, UU x 2 = cm); the muzzle flash stays on the view model's muzzle.
	// (Hand x Y: left handed flips it, centred drops it; WeaponCentered (Hidden): only the X part)
	FVector LocalOffset = FireModes[Mode > 1 ? 0 : Mode].ProjSpawnOffset * 2.f;
	const float Hand = GetHand();
	if (Hand > 1.f)
	{
		LocalOffset.Y = LocalOffset.Z = 0.f;
	}
	else
	{
		LocalOffset.Y *= Hand;
	}
	FVector SpawnLoc = Eye + AimRot.RotateVector(LocalOffset);

	FCollisionQueryParams QP(SCENE_QUERY_STAT(ArenaProjectileSpawn), false, this);
	QP.AddIgnoredActor(ArenaOwner);
	FCollisionResponseParams RP;
	RP.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
	FHitResult Block;
	if (World->LineTraceSingleByChannel(Block, Eye, SpawnLoc, ECC_Visibility, QP, RP))
	{
		// UE2: the trace from the eye hit the world first: start at the hit (pulled back 1 cm so it isn't inside).
		SpawnLoc = Block.Location - (SpawnLoc - Eye).GetSafeNormal();
	}

	// UE2 PlayerController.AdjustAim returns the view rotation: a player's projectiles fly parallel to the view.
	// Bots (Bot.AdjustAim) aim from the projectile start at their target.
	OutDir = AdjustAimForShot(Mode, SpawnLoc, Dir);

	return SpawnLoc;
}

TArray<AArenaProjectile*> AArenaWeapon::SpawnProjectiles(const FArenaProjectileParams& InParams, int32 Count, float SpreadDeg, uint8 SpreadStyle,
	float UE2Spread, const FArenaProjectileParams* ChunkParams)
{
	TArray<AArenaProjectile*> Spawned;
	UWorld* World = GetWorld();
	if (!World || !ArenaOwner)
	{
		return Spawned;
	}

	FArenaProjectileParams P = InParams;
	P.WeaponName = WeaponName;

	FVector BaseDir;
	const FVector SpawnLoc = GetProjectileStart(SpawnMode > 1 ? 0 : SpawnMode, BaseDir);
	const int32 N = FMath::Max(1, Count);
	const float SpreadRad = FMath::DegreesToRadians(FMath::Max(0.f, SpreadDeg));
	AController* Ctrl = GetOwnerController();
	const float DamageScale = GetDamageScale();

	for (int32 i = 0; i < N; ++i)
	{
		FVector ShotDir = SpreadRad > 0.f ? FMath::VRandCone(BaseDir, SpreadRad) : BaseDir;
		if (SpreadStyle == 1 && UE2Spread > 0.f)
		{
			// UE2 ProjectileFire SS_Random: X >> R with R = Spread x (FRand() - 0.5) per rotator axis (65536 = 360 deg)
			auto Axis = [UE2Spread]() { return UE2Spread * (FMath::FRand() - 0.5f) * 360.f / 65536.f; };
			ShotDir = FRotator(Axis(), Axis(), Axis()).RotateVector(BaseDir);
		}
		else if (SpreadStyle == 2 && UE2Spread > 0.f && N > 1)
		{
			// UE2 SS_Line: theta = Spread x pi / 32768 x (P - (N - 1) / 2) around the aim's up axis
			const float Theta = UE2Spread * UE_PI / 32768.f * (float(i) - float(N - 1) * 0.5f);
			ShotDir = BaseDir.Rotation().RotateVector(FVector(FMath::Cos(Theta), FMath::Sin(Theta), 0.f));
		}
		const FTransform T(ShotDir.Rotation(), SpawnLoc);
		AArenaProjectile* Proj = World->SpawnActorDeferred<AArenaProjectile>(AArenaProjectile::StaticClass(), T, ArenaOwner, ArenaOwner,
			ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (Proj)
		{
			Proj->Init(P, Ctrl, DamageScale);
			if (ChunkParams)
			{
				Proj->ChunkParams = *ChunkParams;
			}
			Proj->FinishSpawning(T);
			if (Spawned.Num() == 0)
			{
				WarnProjectileTarget(Proj);
				// ShockProjFire.SpawnProjectile -> ShockRifle.SetComboTarget (bots)
				if (P.bComboCore)
				{
					if (AArenaBotController* Bot = Cast<AArenaBotController>(ArenaOwner->GetController()))
					{
						Bot->SetComboCore(Proj);
					}
				}
			}
			Spawned.Add(Proj);
		}
	}
	return Spawned;
}

void AArenaWeapon::FireProjectile(uint8 Mode, float ChargeAlpha)
{
	if (Mode > 1)
	{
		return;
	}
	const FArenaFireMode& FM = FireModes[Mode];
	FArenaProjectileParams P = FM.Projectile;
	if (FM.MaxChargeTime > 0.f)
	{
		P.Damage *= FMath::Lerp(1.f, 2.f, ChargeAlpha);
		P.Size *= FMath::Lerp(1.f, 1.6f, ChargeAlpha);
		P.DamageRadius *= FMath::Lerp(1.f, 1.4f, ChargeAlpha);
		P.Speed *= FMath::Lerp(1.f, 1.2f, ChargeAlpha);
		P.MaxSpeed = FMath::Max(P.MaxSpeed, P.Speed);
	}
	SpawnProjectiles(P, FM.NumShots, FM.Spread, FM.SpreadStyle, FM.UE2Spread);
}

void AArenaWeapon::FireBeamTick(uint8 Mode, float DeltaSeconds)
{
	UWorld* World = GetWorld();
	if (!World || Mode > 1)
	{
		return;
	}
	const FArenaFireMode& FM = FireModes[Mode];
	FVector Start, Dir;
	GetAim(Start, Dir);
	FHitResult Hit;
	const bool bBeamHit = WeaponTrace(Start, Start + Dir * FM.Range, Hit);
	// hosting for UT2004 clients: the beam's line (LinkBeamEffect StartEffect / EndEffect)
	NetShotStart = Start;
	NetShotEnd = bBeamHit ? FVector(Hit.ImpactPoint) : Start + Dir * FM.Range;
	NetShotNormal = bBeamHit ? FVector(Hit.ImpactNormal) : FVector::ZeroVector;
	NetBeamTime = World->GetTimeSeconds();
	if (bBeamHit)
	{
		ProcessHitscanHit(Mode, Hit, Dir, FM.Damage * GetDamageScale());
		if (!HeldBeam.IsValid())
		{
			ArenaFX::SpawnImpact(World, Hit.ImpactPoint, Hit.ImpactNormal, FM.Color, 6.f + FM.BeamWidth * 2.f, GetArtImpactStyle(Mode));
		}
	}
	AddRecoil(0.4f);
}

void AArenaWeapon::UpdateLiveBeam(uint8 Mode)
{
	UWorld* World = GetWorld();
	if (!World || Mode > 1)
	{
		return;
	}
	const FArenaFireMode& FM = FireModes[Mode];
	const FVector Muzzle = GetLiveBeamStart();
	if (GetWorldTime() >= NextLiveBeamFlash)
	{
		// (every shot of the beam starts some)
		NextLiveBeamFlash = GetWorldTime() + FMath::Max(0.05f, FM.RefireTime * GetRefireScale(Mode));
		ShowMuzzleFlash(Mode, 1.f);
	}

	if (const ArenaWeaponEffects::FRules* Rules = HeldBeam.IsValid() || !ArenaUE2Effects::IsAvailable() ? nullptr : ArenaWeaponEffects::FindRules(*this))
	{
		HeldBeam = AArenaLinkBeam::Make(World, Rules->Modes[Mode].Beam, [Weapon = TWeakObjectPtr<AArenaWeapon>(this), Mode](AArenaLinkBeam::FState& Out)
		{
			if (!Weapon.IsValid() || !Weapon->bBeamActive || !Weapon->ArenaOwner)
			{
				return false;
			}
			Weapon->GetHeldBeam(Mode, Out);
			return true;
		});
	}
	if (HeldBeam.IsValid())
	{
		bBeamActive = true;
		return;
	}

	// Imported-art beam: textured quads turned to the viewer.
	if (!bLiveBeamArtTried)
	{
		bLiveBeamArtTried = true;
		if (const ArenaArtFX::FEffectDesc* E = ArenaArtFX::FindEffect(GetArtBeamStyle(Mode)))
		{
			for (const ArenaArtFX::FSpriteDesc& D : E->Sprites)
			{
				UArenaSpriteComponent* C = NewObject<UArenaSpriteComponent>(this);
				C->SetUsingAbsoluteLocation(true);
				C->SetUsingAbsoluteRotation(true);
				C->SetUsingAbsoluteScale(true);
				C->SetupAttachment(GetRootComponent());
				if (C->SetupSprite(D))
				{
					C->RegisterComponent();
					C->SetVisibility(false);
					LiveBeamSprites.Add(C);
				}
				else
				{
					C->DestroyComponent();
				}
			}
		}
	}
	if (LiveBeamSprites.Num() > 0)
	{
		FVector Start, Dir;
		GetAim(Start, Dir);
		FHitResult Hit;
		const FVector End = Start + Dir * FM.Range;
		const FVector HitPoint = WeaponTrace(Start, End, Hit) ? FVector(Hit.ImpactPoint) : End;
		const float Now = GetWorldTime();
		for (UArenaSpriteComponent* C : LiveBeamSprites)
		{
			if (C)
			{
				C->SetIntensityScale(0.85f + 0.15f * FMath::Sin(Now * 40.f));
				C->SetBeam(Muzzle, HitPoint);
				C->SetVisibility(true);
				C->SetComponentTickEnabled(true);
			}
		}
		bBeamActive = true;
		return;
	}

	FVector Start, Dir;
	GetAim(Start, Dir);
	FHitResult Hit;
	const FVector End = Start + Dir * FM.Range;
	ShowPlainBeam(Mode, Muzzle, WeaponTrace(Start, End, Hit) ? FVector(Hit.ImpactPoint) : End);
	bBeamActive = true;
}

void AArenaWeapon::ShowPlainBeam(uint8 Mode, const FVector& From, const FVector& To)
{
	const FArenaFireMode& FM = FireModes[Mode];
	if (!LiveBeam)
	{
		LiveBeam = NewObject<UStaticMeshComponent>(this, TEXT("LiveBeam"));
		LiveBeam->SetStaticMesh(ArenaAssets::Cylinder());
		LiveBeam->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
		LiveBeam->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		LiveBeam->SetGenerateOverlapEvents(false);
		LiveBeam->SetCastShadow(false);
		LiveBeam->SetCanEverAffectNavigation(false);
		LiveBeam->SetUsingAbsoluteLocation(true);
		LiveBeam->SetUsingAbsoluteRotation(true);
		LiveBeam->SetUsingAbsoluteScale(true);
		LiveBeam->RegisterComponent();
		LiveBeamMaterial = ArenaAssets::MakeGlow(this, FM.Color, 10.f, 0.9f);
		if (LiveBeamMaterial)
		{
			LiveBeam->SetMaterial(0, LiveBeamMaterial);
		}
	}
	if (LiveBeamMaterial)
	{
		LiveBeamMaterial->SetVectorParameterValue(TEXT("Color"), FM.Color);
	}
	ArenaFX::OrientBeamMesh(LiveBeam, From, To, FM.BeamWidth * (1.f + 0.2f * FMath::Sin(GetWorldTime() * 45.f)));
	if (!LiveBeam->IsVisible())
	{
		LiveBeam->SetVisibility(true);
	}
}

bool AArenaWeapon::KeepEffect(const TCHAR* Class)
{
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	if (!Effects || Effects->IsKept(KeptEffect))
	{
		return Effects != nullptr;
	}
	UArenaScriptEffects::FActor Effect;
	Effect.Class = Class;
	Effect.Location = GetKeptEffectStart(Class);
	Effect.Instigator = ArenaOwner;
	return Effects->Keep(Effect, KeptEffect, [Weapon = TWeakObjectPtr<const AArenaWeapon>(this), Name = Effect.Class](FArenaKeptEffect& Out)
	{
		const AArenaWeapon* It = Weapon.Get();
		if (It)
		{
			Out.Shooter = It->ArenaOwner;
			Out.Muzzle = It->GetKeptEffectStart(Name);
			It->GetKeptEffect(Out);
		}
		return It != nullptr;
	});
}

void AArenaWeapon::GetHeldBeam(uint8 Mode, AArenaLinkBeam::FState& Out) const
{
	FVector Start, Dir;
	GetAim(Start, Dir);
	FHitResult Hit;
	const FVector End = Start + Dir * FireModes[Mode].Range;
	Out.Holder = ArenaOwner;
	Out.bHitSomething = WeaponTrace(Start, End, Hit);
	Out.End = Out.bHitSomething ? FVector(Hit.ImpactPoint) : End;
	Out.Links = GetLinkCount();
	Out.Color = GetLinkTeam() + 1;
	Out.bOwn = ArenaOwner->IsPlayerControlled() && ArenaOwner->IsLocallyControlled();
	Out.bNet = NetState.bValid;
}

void AArenaWeapon::HideLiveBeam()
{
	if (LiveBeam)
	{
		LiveBeam->SetVisibility(false);
	}
	for (UArenaSpriteComponent* C : LiveBeamSprites)
	{
		if (C)
		{
			// a sprite without a lifetime shows itself again on its next tick (UArenaSpriteComponent::UpdateSprite)
			C->SetVisibility(false);
			C->SetComponentTickEnabled(false);
		}
	}
	bBeamActive = false;
}

void AArenaWeapon::FireMelee(uint8 Mode, float ChargeAlpha)
{
	UWorld* World = GetWorld();
	if (!World || Mode > 1 || !ArenaOwner)
	{
		return;
	}
	// XWeapons.ShieldFire.DoFireEffect. FM.Damage / FM.Momentum are the fully charged values (MaxDamage 150,
	// MaxForce 100000 = 2000 cm/s); MinDamage 40 and MinForce 65000 scale with them. The charge counts from
	// MinHoldTime 0.4 s to FullyChargedTime (FM.MaxChargeTime, 2.5 s; berserk: a quarter less).
	const FArenaFireMode& FM = FireModes[Mode];
	constexpr float MinHoldTime = 0.4f;
	const float FullTime = FMath::Max(GetFullCharge(Mode), MinHoldTime + 0.1f);
	const float HoldTime = FMath::Clamp(ChargeAlpha, 0.f, 1.f) * FullTime;
	const float Scale = (FMath::Clamp(HoldTime, MinHoldTime, FullTime) - MinHoldTime) / (FullTime - MinHoldTime);
	const float Damage = FMath::Lerp(FM.Damage * (40.f / 150.f), FM.Damage, Scale);
	float Force = FMath::Lerp(FM.Momentum * 0.65f, FM.Momentum, Scale);
	const float Charge = 0.35f + 0.65f * Scale;
	// (where a shield gun hits there is nothing to see or to hear in UT2004 but its own discharge)
	const bool bStockEffects = ArenaUE2Effects::IsAvailable() && ArenaWeaponEffects::FindRules(*this) != nullptr;

	FVector EyeStart, Dir;
	GetAim(EyeStart, Dir);
	// UE2 traces ShieldRange from the pawn's centre (Instigator.Location), not from the eyes.
	const FVector Start = ArenaOwner->GetPlace();
	const float Range = FMath::Max(60.f, FM.Range);

	FCollisionQueryParams QP(SCENE_QUERY_STAT(ArenaMelee), false, this);
	QP.AddIgnoredActor(ArenaOwner);
	FHitResult Hit;
	if (!World->LineTraceSingleByChannel(Hit, Start, Start + Dir * Range, ECC_Weapon, QP))
	{
		return;
	}
	AActor* Other = Hit.GetActor();
	if (IsValid(Other) && ArenaHits::IsPawn(Other))
	{
		// Hit someone: TakeDamage(Damage, Force * (X + (0,0,0.5)))
		FArenaHitInfo Info;
		Info.WeaponName = WeaponName;
		Info.DamageType = GetDamageType(Mode);
		Info.Momentum = Force * (Dir + FVector(0.f, 0.f, 0.5f));
		Info.HitLocation = Hit.ImpactPoint;
		ArenaDamage::ApplyDamage(Other, Damage * GetDamageScale(), GetOwnerController(), this, Info);
		if (!bStockEffects)
		{
			ArenaFX::SpawnImpact(World, Hit.ImpactPoint, Hit.ImpactNormal, FM.Color, 20.f + 30.f * Charge, GetArtImpactStyle(Mode));
			ArenaAssets::PlaySoundAt(this, TEXT("S_Impact"), Hit.ImpactPoint, 0.9f, 0.8f);
		}
		return;
	}

	// Hit the world: the shield jump. Self damage MinSelfDamage 8 + SelfDamageScale 0.3 x Damage, momentum
	// -SelfForceScale x Force along the aim (the pawn applies the UE2 self 0.6 and AddVelocity rules). Berserk doubles it.
	if (ArenaOwner->IsBerserk())
	{
		Force *= 2.f;
	}
	FArenaHitInfo Self;
	Self.WeaponName = WeaponName;
	Self.DamageType = GetDamageType(Mode);
	Self.Momentum = -Force * Dir;
	ArenaDamage::ApplyDamage(ArenaOwner, (8.f + 0.3f * Damage) * GetDamageScale(), GetOwnerController(), this, Self);
	// Damageable game objects (UE2 DestroyableObjective) are hit as well.
	if (IsValid(Other) && Other->CanBeDamaged() && !Other->IsRootComponentStatic() && !Cast<AArenaProjectile>(Other) && !Cast<AArenaMover>(Other))
	{
		FArenaHitInfo Info;
		Info.WeaponName = WeaponName;
		Info.DamageType = GetDamageType(Mode);
		Info.Momentum = Force * (Dir + FVector(0.f, 0.f, 0.5f));
		ArenaDamage::ApplyDamage(Other, Damage * GetDamageScale(), GetOwnerController(), this, Info);
	}
	if (!bStockEffects)
	{
		ArenaFX::SpawnImpact(World, Hit.ImpactPoint, Hit.ImpactNormal, FM.Color, 30.f + 40.f * Charge, GetArtImpactStyle(Mode));
		ArenaAssets::PlaySoundAt(this, TEXT("S_Impact"), Hit.ImpactPoint, 0.8f, 0.7f);
	}
}

// ------------------------------------------------------------------------------------------------
// Bots
// ------------------------------------------------------------------------------------------------

FVector AArenaWeapon::AdjustAimForShot(uint8 Mode, const FVector& Start, const FVector& Dir)
{
	ShotTarget.Reset();
	if (!ArenaOwner || Mode > 1)
	{
		return Dir;
	}
	if (AArenaBotController* Bot = Cast<AArenaBotController>(ArenaOwner->GetController()))
	{
		// Bot.AdjustAim: ShotTarget = the enemy
		ShotTarget = Bot->GetEnemy();
		return Bot->AdjustAimUE2(this, Mode, Start, Dir);
	}
	// PlayerController.AdjustAim (no aiming help): a pawn under the crosshair (10000 UU instant, 4000 UU projectiles),
	// else PickTarget with aim 0.9 for projectiles; the shot itself keeps the view direction.
	const bool bInstant = FireModes[Mode].FireType != EArenaFireType::Projectile;
	const float Range = bInstant ? 20000.f : 8000.f;
	FHitResult Hit;
	if (WeaponTrace(Start, Start + Dir * Range, Hit))
	{
		if (AArenaCharacter* C = Cast<AArenaCharacter>(Hit.GetActor()))
		{
			ShotTarget = C;
			return Dir;
		}
	}
	if (!bInstant)
	{
		const AArenaGameMode* GM = GetWorld()->GetAuthGameMode<AArenaGameMode>();
		float BestAim = 0.9f;
		for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
		{
			AArenaCharacter* C = *It;
			if (C == ArenaOwner || C->IsDead() || (GM && GM->IsTeamGame() && GM->AreOnSameTeam(ArenaOwner->GetController(), C->GetController())))
			{
				continue;
			}
			const FVector To = C->GetActorLocation() - Start;
			const float Dist = To.Size();
			const float Aim = FVector::DotProduct(To / FMath::Max(Dist, 1.f), Dir);
			if (Dist > Range || Aim <= BestAim)
			{
				continue;
			}
			FHitResult Block;
			if (WeaponTrace(Start, C->GetActorLocation(), Block) && Block.GetActor() != C)
			{
				continue;
			}
			BestAim = Aim;
			ShotTarget = C;
		}
	}
	return Dir;
}

void AArenaWeapon::WarnInstantTarget(uint8 Mode, const FVector& Dir)
{
	AArenaCharacter* T = ShotTarget.Get();
	AArenaBotController* TargetBot = T ? Cast<AArenaBotController>(T->GetController()) : nullptr;
	if (TargetBot && Mode <= 1 && FMath::FRand() < FireModes[Mode].WarnTargetPct)
	{
		TargetBot->ReceiveWarning(ArenaOwner, -1.f, Dir);
	}
}

void AArenaWeapon::WarnProjectileTarget(AArenaProjectile* Proj)
{
	AArenaCharacter* T = ShotTarget.Get();
	if (AArenaBotController* TargetBot = T ? Cast<AArenaBotController>(T->GetController()) : nullptr)
	{
		TargetBot->ReceiveProjectileWarning(Proj);
	}
}

uint8 AArenaWeapon::GetBotFireMode(float DistanceToEnemy) const
{
	float BestScore = -1.f;
	uint8 BestMode = 0;
	for (uint8 M = 0; M < 2; ++M)
	{
		const FArenaFireMode& FM = FireModes[M];
		if (FM.FireType == EArenaFireType::Zoom || FM.FireType == EArenaFireType::Shield || !HasAmmoFor(M))
		{
			continue;
		}

		const bool bProj = FM.FireType == EArenaFireType::Projectile;
		const float Dmg = (bProj ? FM.Projectile.Damage : FM.Damage) * FMath::Max(1, FM.NumShots);
		float Score = Dmg / FMath::Max(0.05f, FM.RefireTime);
		float MaxRange = FM.Range;

		if (bProj)
		{
			const float Speed = FMath::Max(100.f, FM.Projectile.Speed);
			MaxRange = Speed * FMath::Max(0.2f, FM.Projectile.LifeSpan);
			const float Travel = DistanceToEnemy / Speed;
			Score *= FMath::Clamp(1.4f - Travel, 0.25f, 1.2f);
			if (FM.Projectile.DamageRadius > 150.f && DistanceToEnemy < FM.Projectile.DamageRadius)
			{
				Score *= 0.35f; // don't splash ourselves
			}
			if (FM.Projectile.bComboCore)
			{
				Score *= 0.5f;
			}
		}
		if (FM.Spread > 2.f && !bProj)
		{
			Score *= FMath::Clamp(1.f - DistanceToEnemy / 4000.f, 0.2f, 1.f);
		}
		if (FM.FireType == EArenaFireType::Melee)
		{
			Score = DistanceToEnemy < MaxRange + 40.f ? FM.Damage * 2.f : 0.f;
		}
		if (DistanceToEnemy > MaxRange * 0.95f)
		{
			Score *= 0.02f;
		}
		if (Score > BestScore)
		{
			BestScore = Score;
			BestMode = M;
		}
	}
	return BestMode;
}

float AArenaWeapon::GetBotRating(float DistanceToEnemy) const
{
	if (!HasAmmo())
	{
		return 0.f;
	}
	const uint8 Mode = GetBotFireMode(DistanceToEnemy);
	const FArenaFireMode& FM = FireModes[Mode];
	float Rating = Priority;

	switch (FM.FireType)
	{
	case EArenaFireType::Melee:
		Rating = DistanceToEnemy < FM.Range + 60.f ? Priority + 0.3f : 0.02f;
		break;
	case EArenaFireType::Projectile:
	{
		const float Speed = FMath::Max(100.f, FM.Projectile.Speed);
		const float Travel = DistanceToEnemy / Speed;
		if (Travel > 0.6f)
		{
			Rating *= FMath::Clamp(1.2f - (Travel - 0.6f) * 0.5f, 0.35f, 1.f);
		}
		if (FM.Projectile.DamageRadius > 150.f && DistanceToEnemy < FM.Projectile.DamageRadius * 0.8f)
		{
			Rating *= 0.55f;
		}
		break;
	}
	case EArenaFireType::Hitscan:
		if (FM.Spread > 2.f && DistanceToEnemy > 2500.f)
		{
			Rating *= 0.7f;
		}
		if (FM.HeadshotMultiplier > 0.f && DistanceToEnemy > 2500.f)
		{
			Rating *= 1.2f;
		}
		break;
	case EArenaFireType::Beam:
		Rating *= DistanceToEnemy < FM.Range ? 1.15f : 0.4f;
		break;
	default:
		break;
	}

	if (!bInfiniteAmmo && MaxAmmo > 0)
	{
		// Slight preference for weapons that won't run dry immediately.
		Rating *= FMath::Lerp(0.8f, 1.f, FMath::Clamp(GetAmmoFraction() * 4.f, 0.f, 1.f));
	}
	return Rating;
}

// ------------------------------------------------------------------------------------------------
// View model
// ------------------------------------------------------------------------------------------------

UStaticMeshComponent* AArenaWeapon::AddViewPart(UStaticMesh* Mesh, const FVector& Location, const FRotator& Rotation, const FVector& Scale, const FLinearColor& Color, bool bGlow)
{
	UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(this);
	if (!Part)
	{
		return nullptr;
	}
	Part->SetStaticMesh(Mesh);
	Part->SetupAttachment(ViewRoot);
	if (bMirrorViewParts)
	{
		Part->SetRelativeLocationAndRotation(FVector(Location.X, -Location.Y, Location.Z), FRotator(Rotation.Pitch, -Rotation.Yaw, -Rotation.Roll));
	}
	else
	{
		Part->SetRelativeLocationAndRotation(Location, Rotation);
	}
	Part->SetRelativeScale3D(Scale);
	Part->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Part->SetGenerateOverlapEvents(false);
	Part->SetCastShadow(false);
	Part->SetCanEverAffectNavigation(false);
	Part->SetOnlyOwnerSee(true);
	Part->SetReceivesDecals(false);
	UMaterialInstanceDynamic* MID = bGlow
		? ArenaAssets::MakeGlow(this, Color, 6.f, 1.f)
		: ArenaAssets::MakeSurface(this, Color, 0.35f, 0.6f, Color * 0.04f, 0.f);
	if (MID)
	{
		Part->SetMaterial(0, MID);
	}
	Part->SetVisibility(bEquipped);
	Part->RegisterComponent();
	AddInstanceComponent(Part);
	ViewParts.Add(Part);
	return Part;
}

void AArenaWeapon::BuildViewModel()
{
	// Generic fallback model: body, barrel and a glow strip.
	const FLinearColor Dark = WeaponColor * 0.5f;
	AddViewPart(ArenaAssets::Cube(), FVector(28.f, 14.f, -16.f), FRotator::ZeroRotator, FVector(0.36f, 0.07f, 0.09f), WeaponColor);
	AddViewPart(ArenaAssets::Cylinder(), FVector(50.f, 14.f, -12.f), FRotator(90.f, 0.f, 0.f), FVector(0.04f, 0.04f, 0.2f), Dark);
	AddViewPart(ArenaAssets::Cube(), FVector(28.f, 14.f, -11.f), FRotator::ZeroRotator, FVector(0.28f, 0.02f, 0.01f), FireModes[0].Color, true);
}

// ------------------------------------------------------------------------------------------------
// Imported view model
// ------------------------------------------------------------------------------------------------

void AArenaWeapon::SetNetStandIn(const FArenaNetStandIn& In)
{
	NetStandIn = In;
	NetStandInSkins.Reset();
	for (UMaterialInterface* M : In.Skins)
	{
		NetStandInSkins.Add(M);
	}
	NetStandInThirdPersonSkins.Reset();
	for (UMaterialInterface* M : In.ThirdPersonSkins)
	{
		NetStandInThirdPersonSkins.Add(M);
	}
	for (int32 Mode = 0; Mode < 2; ++Mode)
	{
		if (In.FireRate[Mode] > 0.f)
		{
			// the mod fire mode's FireRate (WeaponFire.ModeDoFire: NextFireTime += FireRate)
			FireModes[Mode].RefireTime = In.FireRate[Mode];
		}
	}
}

void AArenaWeapon::SetNetFireRate(uint8 Mode, float Rate)
{
	if (Mode < 2 && Rate > 0.f && FMath::Abs(FireModes[Mode].RefireTime - Rate) > 1e-4f)
	{
		FireModes[Mode].RefireTime = Rate;
		NetStandIn.FireRate[Mode] = Rate;
	}
}

const ArenaWeaponHand::FViewParams& AArenaWeapon::GetViewParams() const
{
	return Classic ? Classic->View : NetStandIn.View ? *NetStandIn.View : ArenaWeaponHand::GetViewParams(GetClass());
}

void AArenaWeapon::ChooseModel()
{
	ChosenAt = ArenaWeaponPrefs::GetRevision();
	Classic = nullptr;
	Art = NetStandIn.Art ? NetStandIn.Art : ArenaArt::FindWeaponArt(GetClass());
	if (Art)
	{
		Classic = ArenaWeaponHand::FindClassic(NetStandIn.Art ? NetStandIn.UE2Class : ArenaWeaponHand::UE2WeaponClass(GetClass()), *Art, GetViewParams());
		Art = Classic ? &Classic->Art : Art;
	}
}

void AArenaWeapon::FollowModel()
{
	if (ChosenAt == ArenaWeaponPrefs::GetRevision())
	{
		return;
	}
	const ArenaArt::FWeaponArt* const Before = Art;
	ChooseModel();
	USkeletalMesh* const Model = Art != Before && Art->FirstPersonMesh ? ArenaArt::Load<USkeletalMesh>(Art->FirstPersonMesh) : nullptr;
	if (!Model)
	{
		return;
	}
	// it goes on with the animation of the same name, from its beginning
	FString Anim = Art->IdleAnim;
	float Rate = Art->IdleRate;
	if (UAnimSingleNodeInstance* const Player = ViewMesh->GetSingleNodeInstance())
	{
		for (const TPair<FName, TObjectPtr<UAnimSequence>>& Its : ViewAnims)
		{
			if (Its.Value && Its.Value == Player->GetCurrentAsset())
			{
				Anim = Its.Key.ToString();
				Rate = Player->GetPlayRate();
			}
		}
	}
	ViewAnims.Reset();
	WearModel(*Model);
	AppliedHand = 99.f;
	ApplyHandToViewModel();
	ApplyViewFOV();
	if (ViewEffects)
	{
		// (they hang on the bones of the other one)
		ViewEffects->DestroyComponent();
		MakeViewEffects();
	}
	if (!PlayViewAnim(*Anim, false, 0.f, 0.f, Rate))
	{
		PlayViewAnim(Art->IdleAnim, true, 0.f, 0.f, Art->IdleRate);
	}
}

void AArenaWeapon::WearModel(USkeletalMesh& Model)
{
	ViewMesh->EmptyOverrideMaterials();
	ViewMesh->SetSkeletalMeshAsset(&Model);
	for (int32 i = 0; i < NetStandInSkins.Num(); ++i)
	{
		// a mod weapon's Weapon.Skins
		if (NetStandInSkins[i])
		{
			ViewMesh->SetMaterial(i, NetStandInSkins[i]);
		}
	}
	ArenaRuntimeContent::DrawInOrder(*ViewMesh);
}

void AArenaWeapon::MakeViewEffects()
{
	if (ArenaWeaponEffects::FindRules(*this))
	{
		ViewEffects = NewObject<UArenaViewEffects>(this);
		ViewEffects->RegisterComponent();
	}
}

void AArenaWeapon::SetupImportedViewModel()
{
	ChooseModel();
	USkeletalMesh* Mesh = Art && Art->FirstPersonMesh ? ArenaArt::Load<USkeletalMesh>(Art->FirstPersonMesh) : nullptr;
	if (!Mesh || !ViewRoot)
	{
		return; // keep the procedural view model
	}
	ViewMesh = NewObject<USkeletalMeshComponent>(this, TEXT("ViewMesh"));
	ViewMesh->SetupAttachment(ViewRoot);
	WearModel(*Mesh);
	ViewMesh->SetRelativeLocationAndRotation(Art->ViewOffset, Art->ViewRotation);
	ViewMesh->SetRelativeScale3D(FVector(Art->ViewScale));
	ViewMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ViewMesh->SetGenerateOverlapEvents(false);
	ViewMesh->SetCanEverAffectNavigation(false);
	ViewMesh->SetCastShadow(false);
	ViewMesh->SetReceivesDecals(false);
	ViewMesh->SetOnlyOwnerSee(true);
	// Drawn with its own field of view and close to the eye, so it never pokes into walls (ApplyViewDepth).
	ArenaUE2World::SetFirstPerson(*ViewMesh);
	ViewMesh->SetAnimInstanceClass(UArenaWeaponAnimInstance::StaticClass());
	ViewMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	ViewMesh->bComponentUseFixedSkelBounds = true;
	ViewMesh->SetVisibility(bEquipped);
	ViewMesh->SetHiddenInGame(!bEquipped);
	ViewMesh->RegisterComponent();
	AddInstanceComponent(ViewMesh);
	MakeViewEffects();

	// The procedural parts stay as a fallback but are not drawn.
	for (UStaticMeshComponent* Part : ViewParts)
	{
		if (Part)
		{
			Part->SetHiddenInGame(true);
		}
	}
	PlayViewAnim(Art->IdleAnim, true, 0.f, 0.f, Art->IdleRate);
	if (bEquipped)
	{
		bViewShown = true;
		ApplyViewFOV();
	}
}

UAnimSequence* AArenaWeapon::FindViewAnim(const TCHAR* Name)
{
	if (!Name || !Art || !Art->AnimPrefix || !ViewMesh)
	{
		return nullptr;
	}
	const FName Key(Name);
	if (TObjectPtr<UAnimSequence>* Found = ViewAnims.Find(Key))
	{
		return *Found;
	}
	UAnimSequence* Seq = ArenaArt::Load<UAnimSequence>(FString(Art->AnimPrefix) + Name);
	const USkeletalMesh* Mesh = ViewMesh->GetSkeletalMeshAsset();
	if (Seq && Mesh && Seq->GetSkeleton() != Mesh->GetSkeleton())
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("%s: view animation %s does not match the mesh skeleton"), *GetName(), *Seq->GetPathName());
		Seq = nullptr;
	}
	ViewAnims.Add(Key, Seq);
	return Seq;
}

bool AArenaWeapon::PlayViewAnim(const TCHAR* Name, bool bLoop, float Duration, float MaxTime, float Rate, float TweenTime)
{
	UAnimSequence* Seq = FindViewAnim(Name);
	if (!Seq || !ViewMesh)
	{
		return false;
	}
	const float Length = FMath::Max(Seq->GetPlayLength(), 0.01f);
	if (Duration > 0.f)
	{
		Rate = Length / Duration;
	}
	else if (MaxTime > 0.f && Length > MaxTime)
	{
		Rate = Length / MaxTime;
	}
	if (ViewEffects)
	{
		ViewEffects->AnimationStarts(GetWorldTime() >= ViewAnimEndTime);
	}
	if (auto* Instance = Cast<UArenaWeaponAnimInstance>(ViewMesh->GetSingleNodeInstance()))
	{
		Instance->BeginTween(TweenTime);
	}
	ViewMesh->SetAnimation(Seq);
	ViewMesh->Play(bLoop);
	ViewMesh->SetPlayRate(Rate);
	ViewAnimEndTime = bLoop ? TNumericLimits<float>::Max() : GetWorldTime() + TweenTime + Length / Rate;
	return true;
}

void AArenaWeapon::TickViewModel(float DeltaSeconds)
{
	if (!ViewMesh)
	{
		return;
	}
	FollowModel();
	const float Now = GetWorldTime();
	if (!bEquipped)
	{
		if (PutDownEndTime > 0.f)
		{
			ViewMesh->SetHiddenInGame(IsViewHidden());
			if (Now >= PutDownEndTime)
			{
				PutDownEndTime = -1.f;
				ViewMesh->SetVisibility(false);
			}
		}
		return;
	}
	if (!bViewShown)
	{
		if (Now >= ShowViewTime)
		{
			bViewShown = true;
			ApplyHandToViewModel();
			ApplyViewDepth();
			ViewMesh->SetHiddenInGame(false);
			ViewMesh->SetVisibility(true);
			if (!PlayViewAnim(Art->SelectAnim, false, Art->SelectRate > 0.f ? 0.f : 0.3f, 0.f,
				Art->SelectRate > 0.f ? Art->SelectRate : 1.f))
			{
				PlayViewAnim(Art->IdleAnim, true, 0.f, 0.f, Art->IdleRate);
			}
		}
		return;
	}
	if (HoldAnimMode < 2 && Art->HoldLoop[HoldAnimMode] && Now >= ViewAnimEndTime)
	{
		if (!PlayViewAnim(Art->HoldLoop[HoldAnimMode], true))
		{
			ViewAnimEndTime = TNumericLimits<float>::Max();
		}
	}
	else if (HoldAnimMode == 255 && Now >= ViewAnimEndTime)
	{
		PlayViewAnim(Art->IdleAnim, true, 0.f, 0.f, Art->IdleRate, Art->IdleTween);
	}
	ApplyHandToViewModel();
	ApplyViewDepth();
	// Only drawn (and animated) while someone looks through the owner's eyes, and those that zoom draw only their optics then
	ViewMesh->SetHiddenInGame(IsViewHidden() || IsHiddenByZoom());
	// (its animation goes on behind the optics)
	ViewMesh->VisibilityBasedAnimTickOption = IsHiddenByZoom() ? EVisibilityBasedAnimTickOption::AlwaysTickPose : EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
}

bool AArenaWeapon::IsReadyToFire(uint8 Mode) const
{
	const float Now = GetWorldTime();
	return Mode < 2 && Now >= NextFireTime && Now >= LastShotTime[Mode] + GetFireRate(Mode);
}

float AArenaWeapon::GetHand() const
{
	return ArenaWeaponHand::GetHandedness(ArenaOwner ? ArenaOwner->GetController() : nullptr);
}

void AArenaWeapon::ApplyHandToViewModel()
{
	if (!ViewMesh || !Art)
	{
		return;
	}
	const float Hand = GetHand();
	const bool bSmall = ArenaWeaponHand::UseSmallWeapons(ArenaOwner ? ArenaOwner->GetController() : nullptr);
	if (Hand == AppliedHand && int8(bSmall) == AppliedSmall)
	{
		return;
	}
	AppliedHand = Hand;
	AppliedSmall = int8(bSmall);
	// Weapon.RenderOverlays: PlayerViewOffset (SmallViewOffset with small weapons); Y x Hand, or CenteredOffsetY when
	// centred; DrawScale3D.Y x Hand and the pivot's yaw / roll x Hand; centred: view yaw + CenteredYaw, roll CenteredRoll
	const ArenaWeaponHand::FViewParams& P = GetViewParams();
	const float ToView = (90.f / FMath::Max(1.f, Art->ViewFOV)) * 2.f; // FWeaponArt::SetViewFromSource
	FVector Source = P.bValid ? (bSmall ? P.SmallOffset : P.Offset) : Art->ViewOffset / ToView;
	FRotator Pivot = Art->ViewRotation;
	FVector Scale(Art->ViewScale);
	float H = Hand > 1.f ? 1.f : Hand;
	if (H == 0.f)
	{
		// AssaultRifle.RenderOverlays: dual rifles are never centred, the first one goes left
		const AWeap_Carbine* Dual = Cast<AWeap_Carbine>(this);
		if (Dual && Dual->IsDualMode())
		{
			H = -1.f;
		}
	}
	if (H == 0.f)
	{
		Source.Y = P.bValid ? P.CenteredOffsetY : 0.f;
		const float S = 360.f / 65536.f;
		const FRotator Centered(0.f, P.CenteredYaw * S, P.CenteredRoll * S);
		Pivot = (FQuat(Centered) * FQuat(Pivot)).Rotator();
	}
	else
	{
		Source.Y *= H;
		Scale.Y *= H;
		Pivot.Yaw *= H;
		Pivot.Roll *= H;
	}
	ViewMesh->SetRelativeLocationAndRotation(Source * ToView, Pivot);
	ViewMesh->SetRelativeScale3D(Scale);
}

void AArenaWeapon::ApplyViewFOV()
{
	if (!ViewMesh || !Art || !ArenaOwner || !ArenaOwner->Camera)
	{
		return;
	}
	UCameraComponent* Cam = ArenaOwner->Camera;
	// ViewFOV is horizontal for a 4:3 screen. The first person FOV is relative to the camera's own aspect (the engine
	// scales the view model by tan(FOV/2) / tan(FirstPersonFOV/2), then keeps the vertical extent on any screen), so
	// express the same vertical extent as a horizontal angle at the camera's AspectRatio. The gun then keeps its
	// UT2004 size on 16:9, 21:9 and 32:9 alike (Hor+: wider screens just show more around it), independent of the
	// player's FOV and of the 32:9 FOV cap.
	const float CamAspect = Cam->AspectRatio > 0.f ? Cam->AspectRatio : 16.f / 9.f;
	const float HalfRad = FMath::DegreesToRadians(Art->ViewFOV * 0.5f);
	const float FOV = FMath::RadiansToDegrees(2.f * FMath::Atan(FMath::Tan(HalfRad) * 0.75f * CamAspect));
	Cam->SetEnableFirstPersonFieldOfView(true);
	Cam->SetFirstPersonFieldOfView(FMath::Clamp(FOV, 30.f, 150.f));
}

void AArenaWeapon::ApplyViewDepth()
{
	// Weapon.RenderOverlays draws the weapon over everything else, also when its barrel would reach through the wall the player
	// stands at. Here all of it is drawn in front of what the player can touch: shrunk towards the eye until it fits into their
	// capsule. Only as much as that takes, because what comes nearer to the eye than the near plane is cut away: at the most
	// what is nearer than 8 units, or the nearest part of a weapon that is held farther away.
	const USkeletalMesh* Mesh = ViewMesh ? ViewMesh->GetSkeletalMeshAsset() : nullptr;
	UCameraComponent* Cam = ArenaOwner ? ArenaOwner->Camera : nullptr;
	if (!Mesh || !Cam)
	{
		return;
	}
	const FTransform ToEye = ViewMesh->GetComponentTransform().GetRelativeTransform(Cam->GetComponentTransform());
	// (the bounds are those of the reference pose; many animations hold the whole weapon somewhere else)
	const TArray<FTransform>& Pose = ViewMesh->GetComponentSpaceTransforms();
	const FTransform Held = Pose.Num() > 0 ? Mesh->GetRefSkeleton().GetRefBonePose()[0].Inverse() * Pose[0] : FTransform::Identity;
	const FBox Box = Mesh->GetImportedBounds().GetBox().TransformBy(Held * ToEye);
	const double Farthest = FVector::Max(Box.Min.GetAbs(), Box.Max.GetAbs()).Size();
	const double Nearest = FMath::Max(Box.Min.X * 0.9, 8.0 * ArenaUE2World::Scale);
	ViewReach = Farthest;
	const double Fits = ArenaTuning::CapsuleRadius * 0.95 / FMath::Max3(Farthest, ViewEffects ? ViewEffects->GetReach() : 0.0, 1.0);
	Cam->SetEnableFirstPersonScale(true);
	Cam->SetFirstPersonScale(float(FMath::Min(FMath::Max(Fits, GNearClippingPlane / Nearest), 0.4)));
}

ArenaSounds::FVoice AArenaWeapon::GetVoice(ArenaSounds::ESlot Through) const
{
	return NetState.Voice ? ArenaSounds::FVoice(NetState.Voice, Through, false) : ArenaSounds::FVoice(this, Through);
}

USoundBase* AArenaWeapon::FindSelectSound() const
{
	if (NetStandIn.SelectSound)
	{
		return NetStandIn.SelectSound; // (a mod weapon's: Net/UE2NetModWeapons.h)
	}
	const ArenaWeaponEffects::FRules* Rules = ArenaWeaponEffects::FindRules(*this);
	return Rules && !Rules->SelectSound.IsEmpty() ? ArenaRuntimeContent::LoadSoundByObjectPath(Rules->SelectSound) : nullptr;
}

void AArenaWeapon::PlayFireSound(uint8 Mode, const FVector& Location, float Volume, float Pitch)
{
	if (Mode > 1)
	{
		return;
	}
	// (WeaponFire.PlayFiring)
	const ArenaWeaponEffects::FRules* Rules = ArenaWeaponEffects::FindRules(*this);
	const ArenaWeaponEffects::FMode Stock;
	const ArenaWeaponEffects::FMode& Rule = Rules ? Rules->Modes[Mode] : Stock;
	const FString& Its = GetLinkCount() > 0 && !Rule.LinkedSound.IsEmpty() ? Rule.LinkedSound : Rule.Sound;
	if (Its.IsEmpty() && Rule.Hums.Num() > 0)
	{
		return; // (HumOf)
	}
	USoundBase* Sound = Its.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadSoundByObjectPath(Its);
	if (!Sound && Art && Art->FireSound[Mode])
	{
		// (without the player's packages: what hums in UT2004 is that sound over and over)
		Sound = ArenaArt::LoadOneShotSound(Art->FireSound[Mode]);
		const float Now = GetWorldTime();
		if (Sound && Now - LastImportedSoundTime[Mode] < Art->SoundInterval[Mode])
		{
			return;
		}
		LastImportedSoundTime[Mode] = Now;
	}
	if (!Sound)
	{
		ArenaAssets::PlaySoundAt(this, FireModes[Mode].FireSound, Location, Volume, Pitch);
		return;
	}
	// (its pitch follows the speed of the fire animation: Default.FireAnimRate / FireAnimRate)
	PlayItsSound(Sound, ArenaSounds::ESlot::Interact, Volume * Rule.SoundVolume, Rule.SoundRadius, GetRefireScale(Mode));
	if (Rule.bCharges && Ammo > 0)
	{
		PlayItsSound(TEXT("WeaponSounds.LightningGun.LightningGunChargeUp"), ArenaSounds::ESlot::Misc, ArenaSounds::DefaultVolume, ArenaSounds::DefaultRadius, 1.1f);
	}
}

void AArenaWeapon::HumOf(uint8 Mode, int32 Which)
{
	const ArenaWeaponEffects::FRules* const Rules = ArenaWeaponEffects::FindRules(*this);
	if (Rules && Mode < 2 && Rules->Modes[Mode].Hums.IsValidIndex(Which))
	{
		Hum(Rules->Modes[Mode].Hums[Which], Rules->Modes[Mode].HumVolume);
	}
}

void AArenaWeapon::Hum(const FString& Sound, uint8 Volume, float Radius)
{
	if (!ArenaOwner || NetState.bSoundsItself || (!Sound.IsEmpty() && (ArenaOwner->IsDead() || ArenaOwner->IsRiding())))
	{
		return;
	}
	ArenaSounds::FHum Now;
	if (!Sound.IsEmpty())
	{
		Now.Sound = Sound;
		Now.Volume = Volume;
		Now.Radius = Radius;
	}
	ArenaOwner->HumWith(Now);
}

void AArenaWeapon::PlayItsSound(USoundBase* Sound, ArenaSounds::ESlot Through, float Volume, float Radius, float Pitch) const
{
	if (ArenaOwner)
	{
		// (measured. The place where a shot's effects begin, on the other hand, can lie in the ground, where nothing is heard)
		ArenaSounds::Play(GetWorld(), Sound, ArenaOwner->GetActorLocation(), Volume, Radius, Pitch, ArenaOwner->IsViewTarget(), GetVoice(Through));
	}
}

void AArenaWeapon::PlayItsSound(const TCHAR* Sound, ArenaSounds::ESlot Through, float Volume, float Radius, float Pitch) const
{
	PlayItsSound(ArenaRuntimeContent::LoadSoundByObjectPath(Sound), Through, Volume, Radius, Pitch);
}

FName AArenaWeapon::GetArtImpactStyle(uint8 Mode) const
{
	const ArenaArtFX::FWeaponFX* F = ArenaArtFX::FindWeaponFX(GetClass(), Mode);
	return F && F->Impact ? FName(F->Impact) : NAME_None;
}

FName AArenaWeapon::GetArtBeamStyle(uint8 Mode) const
{
	const ArenaArtFX::FWeaponFX* F = ArenaArtFX::FindWeaponFX(GetClass(), Mode);
	return F && F->Beam ? FName(F->Beam) : NAME_None;
}

void AArenaWeapon::ShowMuzzleFlash(uint8 Mode, float Scale)
{
	if (!ArenaWeaponEffects::Fire(*this, Mode))
	{
		SpawnViewMuzzleFlash(FireModes[Mode].Color, Scale, Mode);
	}
}

void AArenaWeapon::SpawnViewMuzzleFlash(const FLinearColor& Color, float Scale, uint8 Mode)
{
	const ArenaArtFX::FWeaponFX* WFX = ArenaArtFX::FindWeaponFX(GetClass(), Mode);
	const FName Style = WFX && WFX->Muzzle ? FName(WFX->Muzzle) : NAME_None;
	const bool bMelee = Mode < 2 && FireModes[Mode].FireType == EArenaFireType::Melee;
	const float ArtScale = (WFX ? WFX->MuzzleScale : 1.f) * (bMelee ? FMath::Clamp(Scale * 0.6f, 0.6f, 2.f) : 1.f);

	// Seen from outside: the imported flash on the third-person weapon's tip.
	if (!Style.IsNone() && ArenaOwner)
	{
		if (USkeletalMeshComponent* TP = ArenaOwner->GetThirdPersonWeapon())
		{
			static const FName Tip(TEXT("tip"));
			if (TP->IsVisible() && TP->DoesSocketExist(Tip))
			{
				const FVector Local = TP->GetSocketTransform(Tip, RTS_Component).GetLocation();
				const bool bOwnerInFirstPerson = ArenaOwner->IsViewedInFirstPerson();
				ArenaArtFX::SpawnAttachedEffect(TP, Style, Local, ArtScale * 1.5f, false, bOwnerInFirstPerson, false);
			}
		}
	}

	if (IsHiddenByZoom())
	{
		return;
	}
	// The stand-in's muzzle (NAME_None means the weapon has none, e.g. the translocator) and, for a mod weapon whose own
	// mesh lacks that socket, the mesh's own muzzle bone (ResolveMuzzleSocket), so the flash sits on the barrel.
	const FName Preferred = Art && Art->MuzzleSocket ? FName(Art->MuzzleSocket) : NAME_None;
	const FName Socket = ResolveMuzzleSocket(ViewMesh, Preferred);
	// the stand-in's own muzzle flash art, when the weapon has a muzzle: on the resolved muzzle (a mod mesh's bone), or
	// the model origin when the mod's mesh offers no muzzle bone at all (better than a flash that never shows)
	if (ViewMesh && bViewShown && !ViewMesh->bHiddenInGame && !Preferred.IsNone())
	{
		const FVector Local = Socket.IsNone() ? FVector::ZeroVector : ViewMesh->GetSocketTransform(Socket, RTS_Component).GetLocation();
		if (!Style.IsNone() && ArenaArtFX::SpawnAttachedEffect(ViewMesh, Style, Local, ArtScale, true, false, true))
		{
			return;
		}
		if (AArenaFXActor* FX = ArenaFX::SpawnMuzzleFlash(ViewMesh, Color, Local, Scale, true))
		{
			// Drawn in the view model's space so it sits on the barrel.
			TInlineComponentArray<UPrimitiveComponent*> Prims(FX);
			for (UPrimitiveComponent* P : Prims)
			{
				ArenaUE2World::SetFirstPerson(*P);
			}
		}
		return;
	}
	if (!ViewMesh)
	{
		ArenaFX::SpawnMuzzleFlash(ViewRoot, Color, MuzzleOffset, Scale, true, Style);
	}
}

bool AArenaWeapon::CanReach(double Distance) const
{
	for (const FArenaFireMode& Mode : FireModes)
	{
		const bool bAttacks = Mode.FireType != EArenaFireType::Zoom && Mode.FireType != EArenaFireType::Shield;
		const double Reach = Mode.FireType == EArenaFireType::Projectile ? double(Mode.Projectile.Speed) * (Mode.Projectile.LifeSpan > 0.f ? Mode.Projectile.LifeSpan : 10.f) : Mode.Range;
		if (bAttacks && Distance <= Reach)
		{
			return true;
		}
	}
	return false;
}
