#pragma once

#include "CoreMinimal.h"
#include "ArenaOverlay.generated.h"

class UMaterialInterface;
class UMeshComponent;

/**
 * What glows on a mesh for a while: Actor.OverlayMaterial of UT2004 (a hit, armour, the spawn protection, translocating, double
 * damage, a new vehicle). As measured in its client:
 *
 *  - There is one at a time. While there is one, another one only comes with bOverride. Without seconds there is none.
 *  - It is drawn instead of the mesh's own materials. If it is a Shader, only where the skin is a plain texture, which takes the
 *    place of the Shader's Diffuse; a part with any other skin stays as it is.
 *  - All of UT2004's own are Shaders whose Specular layer shows through the ConstantColor XGameShaders.OverlayConstant. Its
 *    alpha is 1, and falls to 0 in the last half second (of the game's time).
 */
USTRUCT()
struct FArenaOverlay
{
	GENERATED_BODY()

	/** Actor.SetOverlayMaterial. InPath: "Pkg.Group.Name", empty: none any more. Now: the world's time. */
	void Set(const FString& InPath, float Seconds, bool bOverride, double Now);
	/** Puts it on the mesh, and what was there back once it is over. To be called each frame. */
	void Show(UMeshComponent* Mesh, double Now);
	bool IsOn() const { return !Path.IsEmpty(); }
	const FString& GetPath() const { return Path; }

private:
	/** Takes it off, where it still is. */
	void Remove();

	FString Path;
	double End = 0.0;
	/** The component that shows it, and the mesh this one had then. */
	TWeakObjectPtr<UMeshComponent> On;
	TWeakObjectPtr<const UObject> Asset;
	/** What is on the mesh of it, in each of its slots (null: that one shows its own), and what was there before. */
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> Shown;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> Own;
	/** Parameter of each that holds the constant. */
	TArray<FName> Fades;
	FString ShownPath;
	float ShownAlpha = 1.f;
};
