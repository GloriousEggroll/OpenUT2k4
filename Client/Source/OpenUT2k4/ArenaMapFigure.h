#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaUE2Looks.h"
#include "ArenaUE2World.h"
#include "ArenaMapFigure.generated.h"

class USkeletalMeshComponent;

/**
 * What a UT2004 map shows as an animated mesh and nobody can touch: sharks, the straps on Convoy's crates, the bodies in the tanks of
 * Insidious (TankVictim: they wake up when they are triggered).
 */
UCLASS(NotPlaceable)
class OPENUT2K4_API AArenaMapFigure : public AActor, public IArenaUE2Actor
{
	GENERATED_BODY()

public:
	AArenaMapFigure();
	/** Whether a map's actor without a native class of its own is one. */
	static bool Is(const FArenaUE2ActorDesc& Desc, const UWorld& World);
	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual FName GetUE2Tag() const override { return Tag; }
	virtual void Trigger(AActor* Other, APawn* EventInstigator) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

	/** How it is lit. */
	const FArenaActorLook& GetLook() const { return Look; }

	UPROPERTY() TObjectPtr<USkeletalMeshComponent> Mesh;

private:
	/** The seconds it takes, 0: its mesh has no such animation. */
	float Play(const TCHAR* Sequence, float Tween, bool bLoop);
	void Sleep();
	void WokenUp();

	FName Tag;
	FArenaActorLook Look;
	FString AnimPrefix;
	/** What it plays all the time, empty: nothing. */
	FString Resting;
	/** TankVictim: what it plays once when it is triggered. */
	FString Waking;
	float RestTween = 0.f;
	bool bResting = false;
	FTimerHandle Timer;
};
