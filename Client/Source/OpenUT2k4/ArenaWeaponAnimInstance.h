#pragma once

#include "Animation/AnimSingleNodeInstance.h"
#include "ArenaWeaponAnimInstance.generated.h"

/** Adds the script-driven barrel and loader bones to the authored first-person sequence. */
UCLASS(Transient)
class UArenaWeaponAnimInstance : public UAnimSingleNodeInstance
{
	GENERATED_BODY()

public:
	void BeginTween(float Seconds);
	float BarrelRoll = 0.f;
	float GearRoll = 0.f;
	bool bMinigun = false;
	UPROPERTY(Transient) TObjectPtr<UAnimSequence> LoadSequence;
	float LoadPosition = -1.f;

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
};
