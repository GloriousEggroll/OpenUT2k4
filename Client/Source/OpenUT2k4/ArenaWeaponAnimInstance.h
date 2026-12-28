#pragma once

#include "Animation/AnimSingleNodeInstance.h"
#include "ArenaWeaponAnimInstance.generated.h"

/** Adds the script-driven barrel and loader bones to the authored first-person sequence, and other bones that a script turns (ArenaScriptAnim.h). */
UCLASS(Transient)
class UArenaWeaponAnimInstance : public UAnimSingleNodeInstance
{
	GENERATED_BODY()

public:
	void BeginTween(float Seconds);
	/** The sequence waits until the gun has gone over to its first frame. */
	bool IsTweening();
	float BarrelRoll = 0.f;
	float GearRoll = 0.f;
	bool bMinigun = false;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> LoadSequence;
	float LoadPosition = -1.f;
	/** Bones that a script turns in their own frame (Actor.SetBoneRotation). */
	TArray<TPair<FName, FQuat>> Turns;

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
};
