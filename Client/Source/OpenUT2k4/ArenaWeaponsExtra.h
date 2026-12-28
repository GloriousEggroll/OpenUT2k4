#pragma once

#include "CoreMinimal.h"
#include "ArenaWeapons.h"
#include "ArenaWeaponsExtra.generated.h"

class AArenaStickyGrenade;
class AArenaCrawlerMine;

/**
 * The UT2004 super weapons and the Onslaught / classic weapons, under their own names, with UT2004's numbers and
 * behaviour (XWeapons Redeemer / Painter, UTClassic ClassicSniperRifle, Onslaught ONSAVRiL / ONSGrenadeLauncher /
 * ONSMineLayer). Their projectiles are in ArenaWeaponActors.h.
 */

/** Redeemer: primary launches the warhead, alt flies it yourself (guided, own camera and scope HUD). */
UCLASS() class OPENUT2K4_API AWeap_WarheadLauncher : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_WarheadLauncher();
	virtual float GetBotRating(float DistanceToEnemy) const override;
	virtual uint8 GetBotFireMode(float DistanceToEnemy) const override { return 0; }
protected:
	virtual void BuildViewModel() override;
	virtual void FireProjectile(uint8 Mode, float ChargeAlpha) override;
};

/** Ion Painter: hold primary on a spot under open sky for 1.2 s and the ion cannon strikes it; alt zooms. */
UCLASS() class OPENUT2K4_API AWeap_OrbitalDesignator : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_OrbitalDesignator();
	virtual void StartFire(uint8 Mode) override;
	virtual void StopFire(uint8 Mode) override;
	virtual void Unequip() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool ZoomsWith(uint8 Mode) const override { return Mode == 1; } // (PainterZoom)
	virtual float GetBotRating(float DistanceToEnemy) const override;
	virtual uint8 GetBotFireMode(float DistanceToEnemy) const override { return 0; }
	/** Net play: painting is a hold, not shots at the fire rate. */
	virtual bool IsNetAutoFire(uint8 Mode) const override { return Mode != 0 && AArenaWeapon::IsNetAutoFire(Mode); }
	bool IsPainting() const { return bPainting; }
	bool HasValidMark() const { return bValidMark; }
	FVector GetMarkLocation() const { return MarkLocation; }
	/** Painter.RenderOverlays' charging bar: how far the mark is on its way to the strike (0 = no valid mark). */
	float GetScopeCharge() const;
protected:
	virtual void BuildViewModel() override;
	/** PainterFire.Paint.ModeTick */
	void PaintTick(float DeltaSeconds);
	/** PainterBeamEffect.EPainterTargetingState */
	enum class ETargeting : uint8 { Aiming, Marked, Acquired, Cancelled };
	void StopPainting(ETargeting State = ETargeting::Cancelled);
	virtual void GetKeptEffect(FArenaKeptEffect& Out) const override;
	ETargeting TargetState = ETargeting::Cancelled;
	bool bPainting = false;
	bool bValidMark = false;
	bool bDoHit = false;
	float NextHitTime = 0.f;
	float MarkTime = 0.f;
	FVector MarkLocation = FVector::ZeroVector;
	FVector EndEffect = FVector::ZeroVector;
};

/** Classic Sniper Rifle (UTClassic): 60 damage, headshots x2, 1.33 s, zoom; replaces our Rail Rifle where maps ask for it. */
UCLASS() class OPENUT2K4_API AWeap_MarksmanRifle : public AWeap_RailRifle
{
	GENERATED_BODY()
public:
	AWeap_MarksmanRifle();
	virtual bool WantsZoomFade() const override { return true; }
protected:
	virtual void BuildViewModel() override;
	virtual const TCHAR* GetShotAnim(uint8 Mode, float ChargeAlpha) const override;
	virtual void FireHitscan(uint8 Mode, float ChargeAlpha) override;
};

/** AVRiL: anti-vehicle rocket that homes on the vehicle you keep locked; alt follows that with the view and zooms (in its own way). */
UCLASS() class OPENUT2K4_API AWeap_SeekerLauncher : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_SeekerLauncher();
	virtual void Tick(float DeltaSeconds) override;
	virtual void StartFire(uint8 Mode) override;
	virtual void StopFire(uint8 Mode) override;
	virtual void Unequip() override;
	virtual float GetBotRating(float DistanceToEnemy) const override;
	virtual uint8 GetBotFireMode(float DistanceToEnemy) const override { return 0; }
	bool IsLockedOn() const { return bLockedOn && HomingTarget.IsValid(); }
	AActor* GetHomingTarget() const { return HomingTarget.Get(); }
	/** ONSAVRiL.RenderOverlays: a ring round the crosshair as long as it is locked on something, but not while it follows that. */
	bool ShowsLock() const { return IsLockedOn() && !bFireHeld[1]; }
	/** ONSAVRiL.CanLockOnTo: an enemy (or, outside team games, any) vehicle. */
	bool CanLockOnTo(const AActor* Other) const;
	/** Bot locks taken (the bot's enemy's vehicle, ONSAVRiL.WeaponTick AIFocus) and seekers fired by bots (tests / logs). */
	int32 NumBotLocks = 0;
	int32 NumBotShots = 0;
protected:
	virtual void BuildViewModel() override;
	virtual void FireProjectile(uint8 Mode, float ChargeAlpha) override;
	virtual bool HasZoom() const override { return true; }
	/** ONSAVRiL.WeaponTick (every LockCheckFreq 0.2 s). */
	void UpdateLock();
	/** ONSAVRiLAltFire.ModeTick */
	void Follow(float DeltaSeconds);
	/** ONSAVRiL.ActivateReticle: the display on the gun. */
	void ShowOnGun();
	bool bShownOnGun = false;
	TWeakObjectPtr<AActor> HomingTarget;
	bool bLockedOn = false;
	float LockCheckTime = 0.f;
	float ZoomLevel = 0.f;
	bool bLosingLock = false;
	float LostLockTime = 0.f;
};

/** ONS Grenade Launcher: up to 8 sticky grenades out, alt detonates them all. */
UCLASS() class OPENUT2K4_API AWeap_StickyLauncher : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_StickyLauncher();
	virtual bool HasAmmo() const override;
	virtual bool HasAmmoFor(uint8 Mode) const override;
	virtual float GetBotRating(float DistanceToEnemy) const override;
	virtual uint8 GetBotFireMode(float DistanceToEnemy) const override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	void NotifyGrenadeGone(AArenaStickyGrenade* G);
	int32 GetNumGrenades() const;
	static constexpr int32 MaxGrenades = 8;
protected:
	virtual void BuildViewModel() override;
	virtual void FireProjectile(uint8 Mode, float ChargeAlpha) override;
	/** ONSGrenadeAltFire: detonate every grenade (mode 1, fired on press like an instant-hit mode). */
	virtual void FireHitscan(uint8 Mode, float ChargeAlpha) override;
	void DetonateAll();
	TArray<TWeakObjectPtr<AArenaStickyGrenade>> Grenades;
};

/** ONS Mine Layer: throws spider mines (8 at most), alt's laser sends them walking to where it points. */
UCLASS() class OPENUT2K4_API AWeap_CrawlerLayer : public AArenaWeapon
{
	GENERATED_BODY()
public:
	AWeap_CrawlerLayer();
	virtual void StartFire(uint8 Mode) override;
	virtual void StopFire(uint8 Mode) override;
	virtual void Unequip() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual float GetBotRating(float DistanceToEnemy) const override;
	virtual uint8 GetBotFireMode(float DistanceToEnemy) const override;
	void NotifyMineGone(AArenaCrawlerMine* M);
	int32 GetNumMines() const;
	static constexpr int32 MaxMines = 8;
protected:
	virtual void BuildViewModel() override;
	virtual void FireProjectile(uint8 Mode, float ChargeAlpha) override;
	virtual void GetKeptEffect(FArenaKeptEffect& Out) const override;
	TArray<TWeakObjectPtr<AArenaCrawlerMine>> Mines;
	bool bTargeting = false;
	/** Where the laser ends. */
	FVector TargetPlace = FVector::ZeroVector;
};

namespace ArenaWeaponList
{
	/** The six weapons above (map pickups, mutators); AllWeapons() stays the standard set. */
	OPENUT2K4_API TArray<TSubclassOf<AArenaWeapon>> ExtraWeapons();
}
