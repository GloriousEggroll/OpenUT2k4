#pragma once

#include "CoreMinimal.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMeshActor.h"
#include "GameFramework/Actor.h"
#include "ArenaSkybox.generated.h"

class AArenaSkybox;
class AArenaSkyZoneInfo;
class UPrimitiveComponent;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class UMaterialInstanceDynamic;

/**
 * A static mesh of the map. If it belongs to the sky zone (Sky) it stays where the map has it, with its collision and
 * light, and only its picture moves to the sky. Seen from too far away (Actor.CullDistance) it is not drawn.
 */
UCLASS()
class OPENUT2K4_API UArenaMapMeshComponent : public UStaticMeshComponent
{
	GENERATED_BODY()

public:
	TWeakObjectPtr<const AArenaSkybox> Sky;
	/** cm, 0: none (ArenaUE2World::IsTooFar). Before it is drawn for the first time. */
	float CullDistance = 0.f;
	/** The box that counts for it, if not its own. */
	FBox CullBox = FBox(ForceInit);
	/** Among what is see-through it is drawn as if this were its middle: its bounds reach as far to every side of it. */
	void SetSortPlace(const FVector& Place);
	bool HasSortPlace() const { return SortPlace.IsSet(); }
	virtual FMatrix GetRenderMatrix() const override;
	virtual void UpdateBounds() override;
	virtual FPrimitiveSceneProxy* CreateStaticMeshSceneProxy(Nanite::FMaterialAudit& NaniteMaterials, bool bCreateNanite) override;

private:
	TOptional<FVector> SortPlace;
};

/** Static mesh actor with such a component. */
UCLASS()
class OPENUT2K4_API AArenaMapMesh : public AStaticMeshActor
{
	GENERATED_BODY()

public:
	AArenaMapMesh(const FObjectInitializer& ObjectInitializer);
};

/**
 * UE2 3D sky box: UE2 draws the SkyZoneInfo's zone (a small separate room of the map) from the SkyZoneInfo's
 * location behind everything, wherever the BSP shows "fake backdrop" surfaces. The view is the player's, turned by the
 * SkyZoneInfo's rotation (which the RockingSkyZoneInfo keeps changing).
 *
 * A level with baked light, whose light does not depend on where things are, draws the sky zone's primitives (its BSP
 * chunks, terrain, static meshes, movers, emitters; registered with AddSkyPrimitive) in the normal view: turned back, Distance
 * times as large and around the camera, so that they are behind everything else and show no parallax. As they are part
 * of the picture the sky is as sharp and as smooth as the level.
 *
 * In other levels six 90 degree scene captures at the SkyZoneInfo render only those primitives into six render targets,
 * refreshed at a low rate (arena.SkyboxRefresh: seconds per full refresh, one face at a time, default 1; 0 = once), and a
 * camera-centred cube of six unlit quads far away shows them. The primitives themselves are hidden from the normal view (they
 * would float somewhere outside the playable area).
 * Height fog stops before the sky (FogCutoffDistance).
 */
UCLASS()
class OPENUT2K4_API AArenaSkybox : public AActor
{
	GENERATED_BODY()

public:
	AArenaSkybox();

	/** A primitive of the sky zone: drawn into the sky, hidden from the normal view. */
	void AddSkyPrimitive(UPrimitiveComponent* Comp);
	/** The sky's primitives are drawn in the normal view. The surface materials know this number too (ue2_light in GenerateContent.py). */
	static constexpr double Distance = 65536.0;
	bool IsDirect() const { return bDirect; }
	/** Where the normal view shows a point of the sky zone (IsDirect). */
	const FMatrix& GetZoneToWorld() const { return ZoneToWorld; }
	/** The sky zone's eye: its location, and how it is turned against the player's. */
	FTransform GetEye() const;
	/** The sky a component is drawn in, or null. */
	static const AArenaSkybox* SkyOf(const UPrimitiveComponent& Comp);
	/** Bounds of a component where the map has it, also if it is drawn in the sky. */
	static FBoxSphereBounds GetPlacedBounds(const UPrimitiveComponent& Comp);
	/** Size of each face render target (arena.SkyboxResolution, default 512). */
	static int32 GetResolution();
	/** Half size of the camera-centred cube (cm). */
	static constexpr float CubeHalfSize = 900000.f;
	int32 NumSkyPrimitives() const { return SkyPrimitives.Num(); }

	/** Spawns the sky box of a SkyZoneInfo (only one per world). */
	static AArenaSkybox* Spawn(UWorld* World, AArenaSkyZoneInfo* Zone);

protected:
	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY() TArray<TObjectPtr<USceneCaptureComponent2D>> Captures;
	UPROPERTY() TArray<TObjectPtr<UTextureRenderTarget2D>> Targets;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Faces;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> FaceMaterials;
	UPROPERTY() TArray<TWeakObjectPtr<UPrimitiveComponent>> SkyPrimitives;
	UPROPERTY() TObjectPtr<USceneComponent> CubeRoot;
	UPROPERTY() TObjectPtr<AArenaSkyZoneInfo> SkyZone;
	FMatrix ZoneToWorld = FMatrix::Identity;
	bool bDirect = false;
	float CaptureTimer = 0.f;
	int32 CapturesDone = 0;
	int32 NextFace = 0;
	bool bBuilt = false;

	void PlaceSky(const FVector& Camera);
	void LimitFog();
	void BuildCube();
	void CaptureAll();
};
