#pragma once

#include "CoreMinimal.h"
#include "ArenaLinkFire.h"
#include "ArenaWeapon.h"
#include "ArenaWeapons.generated.h"

/*
 * Concrete weapons. Slots follow number keys.
 *  1 Gauntlet        - charged melee blast (self-boost when aimed at floor) / alt: energy shield
 *  2 Carbine         - fast hitscan / alt: lobbed grenade (bounces, explodes)
 *  3 Goo Launcher    - sticky goo globs / alt: charged big glob
 *  4 Pulse Rifle     - hitscan beam / alt: slow energy core; beam hitting core = combo blast
 *  5 Arc Linker      - fast plasma bolts / alt: short continuous beam
 *  6 Rotary Gun      - very fast inaccurate hitscan / alt: slower accurate hitscan
 *  7 Shard Cannon    - spread of bouncing shards / alt: lobbed explosive shell
 *  8 Rocket Launcher - rocket / alt: bouncing grenade
 *  9 Rail Rifle      - long range hitscan with headshots / alt: zoom
 *  0 Insta Rifle     - instagib mode only: one-shot-kill beam, infinite ammo
 */

UCLASS() class OPENUT2K4_API AWeap_Gauntlet : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_Gauntlet();
	virtual float AdjustPlayerDamage(float Damage, AController* InstigatedBy, const FVector& HitLocation, FVector& Momentum, bool bFell) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void StartFire(uint8 Mode) override;
	/** UE2 ShieldGun.CheckReflect: the shield is up and HitLocation is in front of the view; OutRefNormal is the
	 * view direction and AmmoDrain energy is used up on success. */
	bool CheckReflect(const FVector& HitLocation, FVector& OutRefNormal, int32 AmmoDrain);
	virtual bool IsShieldUp() const override;
	/** ShieldGun.DoReflectEffect: the shield took a hit that drained this much. */
	void TakeShieldHit(int32 Drain);
	/** How often that was, and what the last one drained (for the clients of a hosted game). */
	int32 GetShieldHits() const { return ShieldHits; }
	int32 GetLastDrain() const { return LastDrain; }
protected:
	virtual void BuildViewModel() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	int32 ShieldHits = 0, LastDrain = 0;
	/** What the others see of the shield as it is now (UArenaHeldEffects::HoldShield). */
	bool bShieldShown = false;
	void ShowShield(bool bUp);
	float ShieldDrainAccum = 0.f;
	/** The mode that hums: one that charges, or the shield. */
	int32 HumMode = INDEX_NONE;
	/** Net play: our shield is up (alt fire held with the energy to raise it). */
	bool bNetShield = false;
	virtual void NetFireHeldChanged(uint8 Mode, bool bHeld) override;
	float NextAutoFireTest = 0.f;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> ShieldVisual;
	/** Owner-only shield plate in the view model */
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> ShieldPlate;
	/** Emitter glow that swells while charging */
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> ChargeGlow;
};

UCLASS() class OPENUT2K4_API AWeap_Carbine : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_Carbine();
	virtual bool GiveAmmoPickup() override;
	virtual bool OnRepeatPickup(bool bWeaponStay) override;
	bool IsDualMode() const { return bDualMode; }
	/** There are two of them now, or (a new one that a server gives) only one. */
	void SetDual(bool bDual);
	virtual void Tick(float DeltaSeconds) override;
	virtual void PlayFireEffects(uint8 Mode, float ChargeAlpha) override;
	/** First-person second rifle (dual mode), nullptr until shown. */
	USkeletalMeshComponent* GetOffhandViewMesh() const { return OffhandViewMesh; }
	bool HasMirroredViewParts() const { return bMirroredParts; }
protected:
	virtual void BuildViewModel() override;
	/** AssaultRifle.RenderDualOverlay: the same view model drawn mirrored on the left (flips in over 0.5 s). */
	UPROPERTY() TObjectPtr<USkeletalMeshComponent> OffhandViewMesh;
	float DualPickupTime = -100.f;
	bool bMirroredParts = false;
	virtual float GetHitscanSpread(uint8 Mode) const override;
	virtual float GetModeRefireScale(uint8 Mode) const override;
	virtual void FireHitscan(uint8 Mode, float ChargeAlpha) override;
	virtual void FireProjectile(uint8 Mode, float ChargeAlpha) override;
	/** AssaultFire: spread grows 0.02 per shot up to 0.12 and resets after 0.5 s without firing. */
	float CurrentSpread = 0.02f;
	float LastPrimaryFireTime = -100.f;
	/** Second assault rifle (AssaultRifle.HandlePickupQuery): fire rate x0.55, spread x1.5, max ammo x2. */
	bool bDualMode = false;
	/** When an empty gun clicks again. */
	float ClickTime[2] = {};
	/** AssaultGrenade.UpdateRoll: the drum of the classic model goes on by a grenade some time after a shot. How it stands and will stand (degrees), and when it starts. */
	float DrumRoll = 0.f;
	float DrumGoal = 0.f;
	float DrumStart = 0.f;
	void TurnDrum(float DeltaSeconds);
};

UCLASS() class OPENUT2K4_API AWeap_GooLauncher : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_GooLauncher();
	virtual void Tick(float DeltaSeconds) override;
	virtual void StartFire(uint8 Mode) override;
	/** BioChargedFire goop load (1 per GoopUpRate 0.25 s while held, ammo taken as it loads). */
	int32 GetGoopLoad() const { return GoopLoad; }
protected:
	virtual void BuildViewModel() override;
	virtual void FireProjectile(uint8 Mode, float ChargeAlpha) override;
	virtual void NetFireHeldChanged(uint8 Mode, bool bHeld) override;
	int32 GoopLoad = 0;
	void UpdateGoopLoad();
	float NextGoopTime = 0.f;
	/** No more goop goes in: it hums. NetFullAt: net play, when that will be. */
	bool bFull = false;
	float NetFullAt = -1.f;
	void Fill();
};

UCLASS() class OPENUT2K4_API AWeap_PulseRifle : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_PulseRifle();
protected:
	virtual void BuildViewModel() override;
	virtual void FireHitscan(uint8 Mode, float ChargeAlpha) override;
};

UCLASS() class OPENUT2K4_API AWeap_ArcLinker : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_ArcLinker();
	/** Whom the beam has hold of: a team mate whose link gun it feeds, or what it mends. */
	APawn* GetLinkedPawn() const { return Link.GetLinked(); }
	/** The beam has the colour of its team: it links, or mends something. */
	bool IsBeamOfTeam() const { return Link.bOfTeam; }
	/** It hurts something. */
	bool IsBeamLockedOn() const { return Link.bLockedOn; }
	/** Links powering this gun (team mates' beams on us, plus theirs). */
	int32 GetLinks() const;
	virtual int32 GetLinkCount() const override { return NetState.bValid ? NetState.Links : GetLinks(); }
	virtual int32 GetLinkTeam() const override;
	virtual FVector GetLiveBeamStart() const override;
	bool IsBeamFiring() const { return bEquipped && bFireHeld[1]; }
	/** LinkGun.BestMode: a bot takes the beam as far as it reaches. */
	virtual uint8 GetBotFireMode(float DistanceToEnemy) const override;
	/** LinkGun.GetAIRating: the same at any distance. */
	virtual float GetBotRating(float DistanceToEnemy) const override;
	virtual void GetHeldBeam(uint8 Mode, AArenaLinkBeam::FState& Out) const override;
	virtual void Tick(float DeltaSeconds) override;
protected:
	virtual void BuildViewModel() override;
	virtual void FireBeamTick(uint8 Mode, float DeltaSeconds) override;
	virtual void HoldBeam(uint8 Mode, float DeltaSeconds) override;
	virtual void FireProjectile(uint8 Mode, float ChargeAlpha) override;
	/** LinkFire.ModeTick: how far it reaches (cm). */
	float GetBeamRange(int32 Links, bool bLinked) const;
	/** A frame of the beam (FArenaLinkFire::Tick). */
	bool WorkBeam(uint8 Mode, float DeltaSeconds, bool bShot);
	/** The tube's colour (LinkGun.UpdateLinkColor). */
	void ShowColor();
	FArenaLinkFire Link;
	TWeakObjectPtr<const USkeletalMeshComponent> Colored;
	int32 ShownColor = 0;
	/** The beam hums as one that so many others feed (INDEX_NONE: there is none). */
	int32 HumLinks = INDEX_NONE;
};

UCLASS() class OPENUT2K4_API AWeap_RotaryGun : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_RotaryGun();
	virtual void Tick(float DeltaSeconds) override;
	virtual void Unequip() override;
	virtual bool MayStart() const override { return States[0] == EState::Idle && States[1] == EState::Idle; }
	virtual bool MayShoot(uint8 Mode) const override { return Mode < 2 && (States[Mode] == EState::FireLoop || GetWindUp(Mode) <= 0.f); }
	virtual void TickNetFire(const bool (&bFires)[2], float DeltaSeconds) override { Turn(bFires, DeltaSeconds); }
	/** The mode that fires now that the barrels have their speed; INDEX_NONE: none. */
	int32 GetFireLoop() const { return States[0] == EState::FireLoop ? 0 : States[1] == EState::FireLoop ? 1 : INDEX_NONE; }
protected:
	virtual void BuildViewModel() override;
	UPROPERTY() TObjectPtr<USceneComponent> Barrels;
	/**
	 * MinigunFire's states, each mode has its own: the barrels take WindUpTime to their speed before it shoots, and as long to a stop once the button is
	 * up. Only then either mode can start again.
	 */
	enum class EState : uint8 { Idle, WindUp, FireLoop, WindDown };
	EState States[2] = { EState::Idle, EState::Idle };
	/** WeaponFire.bIsFiring. */
	bool bRuns[2] = { false, false };
	/** So much of that time the barrels have got (MinigunFire.FireTime). */
	float FireTime[2] = { 0.f, 0.f };
	/** The mode that turns the barrels, and is heard (Minigun.CurrentMode). */
	uint8 CurrentMode = 0;
	/** Minigun.CurrentRoll (degrees). */
	float BarrelRoll = 0.f;
	/** MinigunFire.WindUpTime; 0: the mode is none of that kind (a mod's), and shoots at once. */
	float GetWindUp(uint8 Mode) const;
	void Enter(uint8 Mode, EState Next);
	/** A frame of both: whether they are being fired. */
	void Turn(const bool (&bFires)[2], float DeltaSeconds);
};

UCLASS() class OPENUT2K4_API AWeap_ShardCannon : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_ShardCannon();
protected:
	virtual void BuildViewModel() override;
	virtual void FireProjectile(uint8 Mode, float ChargeAlpha) override;
};

UCLASS() class OPENUT2K4_API AWeap_RocketLauncher : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_RocketLauncher();
	virtual void Tick(float DeltaSeconds) override;
	virtual void StartFire(uint8 Mode) override;
	virtual void StopFire(uint8 Mode) override;
	bool IsLockedOn() const { return bLockedOn && SeekTarget.IsValid(); }
	int32 GetLoad() const { return Load; }
protected:
	virtual void BuildViewModel() override;
	virtual void FireProjectile(uint8 Mode, float ChargeAlpha) override;
	virtual const TCHAR* GetShotAnim(uint8 Mode, float ChargeAlpha) const override;
	virtual void PlayFireEffects(uint8 Mode, float ChargeAlpha) override;
	virtual void NetFireHeldChanged(uint8 Mode, bool bHeld) override;
	void StartLoaderCycle();
	void UpdateViewLoader(float Now);
	float LoaderStart = -1.f;
	float LastBarrelRoll = 0.f;
	float NetSecondLoad = -1.f;
	int32 VolleySize = 1;
	/** RocketMultiFire: rockets loaded while alt is held (1, 2 at 0.95 s, 3 at 1.9 s; fires itself at 2.3 s). */
	int32 Load = 0;
	float LoadStart = 0.f;
	bool bTightSpread = false;
	/** RocketLauncher lock-on (SeekRange 8000 UU, LockAim 0.996, LockRequiredTime 1.25 s, UnLockRequiredTime 0.5 s). */
	TWeakObjectPtr<AActor> SeekTarget;
	bool bLockedOn = false;
	float LockTime = 0.f;
	float UnLockTime = 0.f;
	float NextSeekCheck = 0.f;
};

UCLASS() class OPENUT2K4_API AWeap_RailRifle : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_RailRifle();
	bool IsLightningScopeActive() const;
	float GetScopeCharge() const;
	virtual bool ZoomsWith(uint8 Mode) const override { return Mode == 1; } // (SniperZoom)
protected:
	virtual void BuildViewModel() override;
	virtual void FireHitscan(uint8 Mode, float ChargeAlpha) override;
	virtual void PlayFireEffects(uint8 Mode, float ChargeAlpha) override;
	float ScopeShotTime = -100.f;
};

UCLASS() class OPENUT2K4_API AWeap_InstaRifle : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_InstaRifle();
protected:
	virtual void BuildViewModel() override;
};

/** The one of servers with Zoom Instagib (XWeapons.ZoomSuperShockRifle): its alternate fire is the lightning gun's zoom. */
UCLASS() class OPENUT2K4_API AWeap_ZoomInstaRifle : public AWeap_InstaRifle
{
	GENERATED_BODY()
public:
	AWeap_ZoomInstaRifle();
	virtual bool ZoomsWith(uint8 Mode) const override { return Mode == 1; }
	float GetScopeCharge() const;
protected:
	virtual void PlayFireEffects(uint8 Mode, float ChargeAlpha) override;
	float ScopeShotTime = -100.f;
};

namespace ArenaWeaponList
{
	/** All normal (non-instagib) weapon classes, slot order. */
	OPENUT2K4_API TArray<TSubclassOf<AArenaWeapon>> AllWeapons();
}
