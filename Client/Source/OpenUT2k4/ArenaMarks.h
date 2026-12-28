#pragma once

#include "CoreMinimal.h"
#include "Components/PrimitiveComponent.h"
#include "DynamicMeshBuilder.h"
#include "ArenaMarks.generated.h"

/** A projector that comes while playing and stays for a while: a scorch mark, a bullet hole, blood (UT2004's xScorch). */
struct FArenaMark
{
	/** ProjTexture, and with bGradient GradientTexture: object paths. */
	FString Texture, Gradient;
	/** Place and direction (x). */
	FTransform Frame;
	double DrawScale = 1.0;
	/** Whole angle in degrees. */
	double Fov = 0.0;
	/** MaxTraceDistance, UE2 units. */
	double Trace = 1000.0;
	/** FrameBufferBlendingOp, MaterialBlendingOp (EProjectorBlending). */
	int32 FrameOp = 1, MaterialOp = 0;
	bool bBsp = true, bTerrain = true, bMeshes = true;
	bool bClipBsp = false, bClipMeshes = false;
	bool bOnUnlit = false, bOnAlpha = false, bBackfaces = false;
	/** bDynamicAttach, and not bStatic. */
	bool bDynamicAttach = false, bWholeMeshes = true;
	FName ProjectTag;
	/** FadeInTime: seconds of real time. */
	float FadeIn = 0.f;
};

/** Polygons in a tree of boxes: finds the few of them that something reaches. */
class FArenaPolygonTree
{
public:
	TArray<FVector3f> Positions, Normals;
	TArray<uint32> Indices;

	/** bFans: the triangles of a polygon follow each other as a fan and stay together. */
	void Build(bool bFans);
	/** The first index behind the fan that starts there. */
	static int32 EndOfFan(TConstArrayView<uint32> Indices, int32 First);
	/** Visits the indices of all polygons but those far outside of one of the planes. */
	void Find(TConstArrayView<FPlane> Planes, TFunctionRef<void(TConstArrayView<uint32>)> Visit) const;
	FBox GetBounds() const { return Nodes.Num() > 0 ? FBox(FVector(Nodes[0].Min), FVector(Nodes[0].Max)) : FBox(ForceInit); }
	SIZE_T GetAllocatedSize() const;

private:
	/** Num polygons from First on, or none and the two nodes from First on. */
	struct FNode
	{
		FVector3f Min, Max;
		int32 First = 0, Num = 0;
	};
	struct FPolygon
	{
		int32 First = 0, Num = 0;
	};
	TArray<FNode> Nodes;
	TArray<FPolygon> Polygons;
};

/**
 * Draws marks of the same look: the polygons they lie on once more, in one go. Each brings its own times along: the material
 * (M_ArenaMark*) lets it come within its FadeIn of real time and go during the last second of game time, as UT2004 does.
 */
UCLASS()
class OPENUT2K4_API UArenaMarksComponent : public UPrimitiveComponent
{
	GENERATED_BODY()

public:
	UArenaMarksComponent();

	void SetLook(UMaterialInterface* InMaterial);
	/** The triangles of a mark, with texture coordinates as the material wants them but for the time it ends. */
	void Put(int32 Id, TArray<FDynamicMeshVertex>&& Vertices, TArray<uint32>&& Indices, const FBox& Box);
	/** It is gone at that time (world seconds). */
	void SetEnd(int32 Id, double End);
	void Remove(int32 Id);
	/** Hands what has changed to the renderer, and forgets the marks that are gone. */
	void Update(double Now);
	int32 NumMarks() const { return Marks.Num(); }
	int32 NumTriangles() const;

	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	virtual void GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials = false) const override;

	/** Seconds that never come. */
	static constexpr double Never = 1e9;

private:
	struct FMark
	{
		int32 Id = 0;
		double End = Never;
		TArray<FDynamicMeshVertex> Vertices;
		TArray<uint32> Indices;
		FBox Box = FBox(ForceInit);
	};
	void Send();

	UPROPERTY() TObjectPtr<UMaterialInterface> Material;
	TArray<FMark> Marks;
	FBox Box = FBox(ForceInit);
	bool bChanged = false;
};
