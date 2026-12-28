#pragma once

#include "CoreMinimal.h"
#include "Components/MeshComponent.h"
#include "PackedNormal.h"
#include "ArenaMovingMesh.generated.h"

class AArenaSkybox;

/** A mesh of a UE2 map whose vertices the game itself moves (water, cloth). It is drawn like the map's other meshes. */
UCLASS(Abstract)
class OPENUT2K4_API UArenaMovingMeshComponent : public UMeshComponent
{
	GENERATED_BODY()

public:
	UArenaMovingMeshComponent();

	/** The vertices as the graphics card gets them (cm). */
	struct FVertices
	{
		TArray<FVector3f> Places;
		/** Tangent and normal of each. */
		TArray<FPackedRGBA16N> Axes;

		void SetNum(int32 Num);
		void Set(int32 Index, const FVector3f& Place, const FVector3f& Normal);
	};
	/** Where the vertices are now. */
	virtual FVertices MakeVertices() const { return FVertices(); }
	/** What stays as it is: triangles, and a texture coordinate for each vertex. */
	virtual void GetShape(TArray<uint32>& OutIndices, TArray<FVector2f>& OutUVs) const {}

	/** After its shape was set or changed. */
	void ShowShape();
	/** After the vertices have moved. */
	void ShowVertices() { MarkRenderDynamicDataDirty(); }

	/** Actor.CullDistance (cm, 0: seen from any distance). */
	float CullDistance = 0.f;
	/** In the sky zone. */
	TWeakObjectPtr<const AArenaSkybox> Sky;

	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual void SendRenderDynamicData_Concurrent() override;
	virtual int32 GetNumMaterials() const override { return 1; }
	virtual FMatrix GetRenderMatrix() const override;
	virtual void UpdateBounds() override;

	/** Players and projectiles: what UE2 lets disturb water and cloth, with the FluidSurfaceShootStrengthMod of its class. */
	static void ForEachToucher(const UWorld& World, TFunctionRef<void(const AActor&, float Share)> Visit);
};
