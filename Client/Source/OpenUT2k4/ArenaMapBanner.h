#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaTypes.h"
#include "ArenaUE2Looks.h"
#include "ArenaUE2World.h"
#include "ArenaMapBanner.generated.h"

class AArenaONS_PowerNode;
class USkeletalMeshComponent;

/**
 * The waving banners of UT2004 maps with the colour and the symbol of a team: xTeamBanner (on a pole; in Onslaught it belongs to
 * whoever owns the nearest power node) and uTeamBanner (banner_red, banner_blue).
 */
UCLASS(NotPlaceable)
class OPENUT2K4_API AArenaMapBanner : public AActor, public IArenaUE2Actor
{
	GENERATED_BODY()

public:
	AArenaMapBanner();
	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual FName GetUE2Tag() const override { return Tag; }
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

	/** How it is lit. */
	const FArenaActorLook& GetLook() const { return Look; }

	UPROPERTY() TObjectPtr<USkeletalMeshComponent> Mesh;

private:
	/** UpdateForTeam: the skin for the team and its symbol. */
	void SetSkin();

	FName Tag;
	FArenaActorLook Look;
	bool bOnPole = true;
	/** Empty: it stands still. */
	FString Animation;
	float Rate = 1.f;
	/** 0 red, 1 blue, else nobody's. */
	int32 Team = 0;
	FString Symbol;
	/** The first skin of the map. */
	FString Skin;
	TWeakObjectPtr<const AArenaONS_PowerNode> Node;
};
