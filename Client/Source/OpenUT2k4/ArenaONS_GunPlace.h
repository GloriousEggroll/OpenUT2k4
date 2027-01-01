#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaUE2World.h"
#include "ArenaONS_GunPlace.generated.h"

class AArenaONS_PowerNode;
class AArenaONS_Vehicle;

/** Where an Onslaught map has a gun that stands (UT2004's ONSStationaryWeaponPawn): it puts it up, and gives it the power and the team of the nearest node. */
UCLASS()
class OPENUT2K4_API AArenaONS_GunPlace : public AActor, public IArenaUE2Actor
{
	GENERATED_BODY()

public:
	AArenaONS_GunPlace();

	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual void ResetUE2() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	void PutUp();

	FString Class;
	TWeakObjectPtr<AArenaONS_Vehicle> Gun;
	TWeakObjectPtr<AArenaONS_PowerNode> Node;
	bool bTried = false;
};
