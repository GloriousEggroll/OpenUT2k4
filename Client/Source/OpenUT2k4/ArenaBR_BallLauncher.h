#pragma once

#include "CoreMinimal.h"
#include "ArenaWeapon.h"
#include "ArenaBR_BallLauncher.generated.h"

class AArenaBR_Ball;
class AArenaCharacter;

/**
 * Bombing Run ball launcher (XWeapons.BallLauncher, BallShoot, BallTarget). Given automatically to whoever picks up the ball (no pickup
 * in the level) and removed again as soon as the ball leaves the carrier. While it is held no other weapon can be selected, and it heals.
 *  Primary: throw the ball. If a teammate is locked, it flies after them.
 *  Alt:     on release, lock on to a teammate within 20 degrees of the crosshair.
 * Bots don't use the fire buttons; UArenaRules_BR drives their passes and shots through ThrowAt / PassTo.
 */
UCLASS()
class OPENUT2K4_API AArenaBR_BallLauncher : public AArenaWeapon
{
	GENERATED_BODY()

public:
	AArenaBR_BallLauncher();

	virtual void StartFire(uint8 Mode) override;
	virtual void StopFire(uint8 Mode) override;
	virtual bool HasAmmo() const override;
	virtual bool HasAmmoFor(uint8 Mode) const override;
	virtual float GetBotRating(float DistanceToEnemy) const override { return 100.f; }

	/** The ball the owner carries (null if none). */
	AArenaBR_Ball* GetCarriedBall() const;
	AArenaCharacter* GetLockedTarget() const { return LockedTarget.Get(); }

	/** Throw along the aim (with homing if a teammate is locked). Returns true if the ball left. */
	bool ThrowPass();
	/** Find and lock the best teammate in front. Returns the target or null. */
	AArenaCharacter* TryLock();
	/** Bot API: pass to a teammate. */
	bool PassTo(AArenaCharacter* Teammate);
	/** Bot API: throw at a point as UT2004's bots do. */
	bool ThrowAt(const FVector& TargetPoint);
	/** Controller.AdjustToss with bNormalize, measured: the velocity (UU/s) for a throw that fast from there. */
	static FVector AdjustToss(double Speed, const FVector& Start, const FVector& End);

	/** Remove the launcher from a character's inventory (no-op if it has none). */
	void SetInHands() { bInHands = true; }
	static void RemoveFrom(AArenaCharacter* Character);
	/** Give the launcher to a character and select it. */
	static AArenaBR_BallLauncher* GiveTo_BR(AArenaCharacter* Character);

protected:
	virtual void Tick(float DeltaSeconds) override;
	virtual void BuildViewModel() override;
	bool Launch(const FVector& Velocity, AArenaCharacter* HomingTarget, bool bDrains);
	void SetLockedTarget(AArenaCharacter* Target);

	TWeakObjectPtr<AArenaCharacter> LockedTarget;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> LockGlow;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> BallGlow;
	float NextActionTime = 0.f, NextLockTime = 0.f;
	/** The button was down when it came up: it doesn't shoot before that is let go. Alt fire is held. */
	bool bWaitsForRelease = false, bLocking = false;
	/** BallLauncher.HealAccum, SwitchTestTime */
	float HealAccum = 0.f, NextTestTime = 0.f;
	bool bRemoving = false;
	/** One who has joined says so when it is in his hands (Pawn.ServerChangedWeapon); until then he is told to take it. */
	bool bInHands = false;
	/** When it goes: his own game first has to put it away. */
	double GoneAt = 0.0;
	void TellToTake() const;
};
