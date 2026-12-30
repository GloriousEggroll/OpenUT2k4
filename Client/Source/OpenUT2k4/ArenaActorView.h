#pragma once

#include "CoreMinimal.h"
#include "ArenaGUI2K4.h"
#include "Engine/TextureRenderTarget2D.h"
#include "UObject/StrongObjectPtr.h"

class APointLight;
class ASceneCapture2D;
class UPrimitiveComponent;

/**
 * An actor of a menu page drawn over the page, as Canvas.DrawActorClipped does it for UT2004's SpinnyWeap (Settings | Weapons) and
 * SpinnyDude (Settings | Player). It stands on a stage of its own far below the level, where only this view's camera sees it, and is
 * drawn anew in every frame in which the page asks for it, and only then.
 */
class FArenaActorView
{
public:
	/** Where the shown actors stand. */
	static FVector Stage() { return FVector(0.f, 0.f, -200000.f); }
	/** An actor for the stage, which the level's light and effects leave alone. Null without a world. */
	static AActor* Spawn(UWorld* World, UClass* Class);
	/**
	 * Its model in the colours of its textures (UArenaBakedLightSubsystem::ShowPreview). On levels without UT2004's light its
	 * materials need lights: some are put around the stage, in front of a camera that looks along -X.
	 */
	void Light(UPrimitiveComponent& Comp);
	/** Actor in R as seen from Eye; FOV: degrees across R. */
	void Draw(const ArenaGUI2K4::FGUI& G, const ArenaGUI2K4::FRect& R, AActor& Actor, const FVector& Eye, const FRotator& Look, float FOV);

	ASceneCapture2D* GetCamera() const { return Camera.Get(); }
	const TArray<TWeakObjectPtr<APointLight>>& GetLights() const { return Lights; }

private:
	TWeakObjectPtr<ASceneCapture2D> Camera;
	TArray<TWeakObjectPtr<APointLight>> Lights;
	TStrongObjectPtr<UTextureRenderTarget2D> Picture;
	/** What of the picture is background, white */
	TStrongObjectPtr<UTextureRenderTarget2D> Background;
};
