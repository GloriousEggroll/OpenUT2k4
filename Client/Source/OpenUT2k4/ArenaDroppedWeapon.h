#pragma once

#include "CoreMinimal.h"
#include "ArenaFalling.h"
#include "ArenaPickup.h"
#include "ArenaDroppedWeapon.generated.h"

/**
 * A weapon that somebody has thrown away (Weapon.DropFrom, Pickup.InitDroppedPickupFor): its pickup flies, comes to rest on the first
 * floor, holds the ammunition that was in it, and is gone once somebody takes it, or after a while.
 */
UCLASS()
class OPENUT2K4_API AArenaDroppedWeapon : public AArenaPickup
{
	GENERATED_BODY()

public:
	/** Leaves that place (cm) at that speed (cm/s). Null: UT2004 has no pickup for that weapon. */
	static AArenaDroppedWeapon* Drop(AArenaWeapon& Weapon, const FVector& From, const FVector& Velocity);

	const FArenaFalling& GetFall() const { return Fall; }
	bool IsFalling() const { return bFalling; }
	/** State FadeOut: how much of it is left (1: all). */
	float GetShare() const { return Share; }

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool CanBeTouchedBy(const AArenaCharacter& Character) const override;
	virtual bool GiveWeaponTo(AArenaCharacter& Character, bool bWeaponStay) override;
	virtual bool IsGoneOnceTaken() const override { return true; }

private:
	void Show();

	FArenaFalling Fall;
	bool bFalling = true;
	/** Seconds in its state (Pickup.uc: FallingPickup, Pickup, FadeOut), and altogether. */
	float StateTime = 0.f;
	float Share = 1.f;
	bool bFading = false;
	/** Who has thrown it, until it has left them: they touched it when it came into being, so they don't touch it anew before that, or before it lies still. */
	TWeakObjectPtr<const AArenaCharacter> Thrower;
	bool Touches(const AArenaCharacter& Character) const;
	/** WeaponPickup.AmmoAmount */
	int32 AmmoHeld[2] = { 0, 0 };
};
