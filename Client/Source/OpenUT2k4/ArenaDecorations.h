#pragma once

#include "CoreMinimal.h"
#include "Components/PrimitiveComponent.h"
#include "ArenaDecorations.generated.h"

class AArenaSkybox;
class FJsonObject;
namespace ArenaRuntimeContent { struct FMeshSection; }

/**
 * What grows and lies on a terrain: the grass, bushes and stones of UT2004's decoration layers (TerrainInfo.DecoLayers), in the
 * places where it puts them. It strews them by chance, but the same way every time (measured in UT2004: all of the 97,743 pieces on
 * the 33 maps that have any are in the same places here).
 *
 * Each sector of the terrain (TerrainSectorSize quads wide) has random numbers of its own for each layer, which begin with the
 * sector's number + Seed. For each of its quads, MaxPerQuad times: the first two numbers decide whether something grows there
 * (DensityMap and DensityMultiplier), the next two where, one turns it (RandomYaw), three make it larger or smaller
 * (ScaleMultiplier). It stands on the quad as if that were always split from its first corner to the opposite one, and leans with
 * the ground (AlignToTerrain). DecoLayerOffset lifts it. The converter has read the maps of the layers (ArenaConvLevel.cpp).
 */
struct FArenaDecorations
{
	struct FLayer
	{
		FString Mesh;
		/** Its place in TerrainInfo.DecoLayers. */
		int32 Index = 0;
		/** Distances (cm) from which on a piece fades, and where it is gone. */
		float FadeStart = 0.f, FadeEnd = 0.f;
		/** EDecoLayerDrawOrder ... of its pieces within a sector: 0 as they are listed, 1 the farthest first, 2 the nearest first. */
		int32 DrawOrder = 0;
		/** EDetailMode: the lowest detail of the world that shows it. */
		int32 Detail = 0;
		/** LitDirectional: the suns light it, too. */
		bool bLitBySuns = false;
	};
	struct FPiece
	{
		FVector3f Place;
		FRotator3f Turn;
		FVector3f Scale;
		/** That of the ground: texture x 2 x Color, like the terrain. */
		FColor Color;
	};
	/** The pieces of a layer in a sector, one after the other. */
	struct FRun
	{
		int32 Layer = 0, First = 0, Num = 0;
	};
	struct FSector
	{
		/** Row by row, and the same as column and row. */
		int32 Number = 0;
		FIntPoint At = FIntPoint::ZeroValue;
		/** Of the ground. Its pieces are seen when this is in view. */
		FBox Box = FBox(ForceInit);
		/** The suns that reach it (bits). */
		uint32 Suns = 0;
		TArray<FRun> Runs;
	};
	TArray<FLayer> Layers;
	TArray<FPiece> Pieces;
	/** Those with pieces, by their numbers. */
	TArray<FSector> Sectors;
	/** Directions to the suns. */
	TArray<FVector3f> Suns;
	/** The place of the terrain's first corner, the size of a quad (cm, may be negative) and how many of them a sector is wide. */
	FVector2f Corner = FVector2f::ZeroVector, Quad = FVector2f::UnitVector;
	int32 SectorSize = 1;
	/** The DrawOrder of the terrain's first layer is 2: near sectors come first, otherwise the far ones do. */
	bool bNearSectorsFirst = false;

	struct FGround
	{
		/** Vertices of the height map: how many, and their places (cm) row by row. */
		FIntPoint Size = FIntPoint::ZeroValue;
		TConstArrayView<FVector3f> Places;
		/** Their light (UE2's vertex colours), empty: none. */
		TConstArrayView<FColor> Colors;
		/** QuadVisibilityBitmap, empty: all of it is visible. */
		TConstArrayView<uint32> Visible;
	};
	/** Record: the "decorations" of a terrain in map.json. ReadMap: Num bytes of lighting.bin. False when nothing grows there. */
	bool Strew(const FJsonObject& Record, const FGround& Ground, TFunctionRef<TConstArrayView<uint8>(int64 Offset, int64 Num)> ReadMap);
};

/**
 * Draws the decorations of a terrain as UT2004 does, all of it measured there:
 *
 * - Light: that of the terrain at the quad's corner, constant for a piece; with LitDirectional times the light of the suns of its
 *   sector on the piece's own normals. Lamps and explosions never reach them.
 * - Everything is blended with alpha = that of the material x how far the piece has faded, stones too. The alpha test of a material
 *   (a masked Shader, a FinalBlend with AlphaTest) sees the product.
 * - They come after everything else that is see-through in the level, however near it is, and before all particles. Sectors come from
 *   far to near, in a sector the layers by their number, in a layer the pieces by its DrawOrder. What the materials of meshes write
 *   depth with covers what comes later here, too (UArenaDrawOrder): all of them have the same number there.
 * - Their own materials mostly write depth as well, where a leaf is nearly invisible, too: it cuts what comes later out of the
 *   picture there. So each pixel has to know what was drawn before what: a second material (EMaterialVariant::DecorationCover) puts
 *   the order into the custom depth, below its highest bits (UE2_GROWN in Tools/GenerateContent.py). It knows the nearest piece of
 *   each pixel, in which direction it stands and which of the "blades" of its mesh that is (triangles that follow one another and
 *   share an edge); and what is drawn has a table of the sectors that came before its own.
 *
 * All pieces lie ready in one vertex buffer; which triangles are drawn in which order is written anew for every picture (there are
 * never more than some thousands in view).
 */
UCLASS()
class OPENUT2K4_API UArenaDecorationsComponent : public UPrimitiveComponent
{
	GENERATED_BODY()

public:
	UArenaDecorationsComponent();

	/** Before it is registered. Number: its place among the terrains, which are drawn one after the other. */
	void Show(TSharedRef<const FArenaDecorations> What, int32 Number);
	/** Then, before they are registered, too: numbers the blades of all terrains of a level together, in the order they are drawn. */
	static void NumberBlades(TConstArrayView<UArenaDecorationsComponent*> Level);
	/** It belongs to the sky zone. */
	void SetSky(const AArenaSkybox* InSky);
	const AArenaSkybox* GetSky() const { return Sky.Get(); }

	/** What it shows, null when nothing. */
	const FArenaDecorations* Get() const { return Decorations.Get(); }
	/** The player's graphics settings: decorations at all, and the detail of the world. */
	static void ApplySettings();

	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	virtual FMatrix GetRenderMatrix() const override;
	virtual void UpdateBounds() override;
	virtual void GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials = false) const override;

private:
	/** A mesh of a layer: what is drawn with one material. */
	struct FPart
	{
		/** In Materials; Cover: what it covers, none for a material that doesn't write its depth. */
		int32 Material = 0, Cover = INDEX_NONE;
		TArray<uint32> Indices;
	};
	struct FMesh
	{
		TArray<FVector3f> Places, Normals;
		TArray<FVector2f> UV0, UV1;
		/** Of each vertex: its blade. */
		TArray<int32> Blades;
		int32 NumBlades = 0;
		TArray<FPart> Parts;

		void Add(const ArenaRuntimeContent::FMeshSection& Section, int32 Material, int32 Cover);
	};
	/** How a layer is found again in the custom depth. */
	struct FCover
	{
		/** Its blades, among those of all layers that cover anything; 1 << Shift of them have one number. */
		int32 First = 0, Num = 0, Shift = 0;
		/** Of the largest piece. */
		float Radius = 0.f;
		/** How many quads away from a pixel its piece can stand. */
		int32 Reach = 1;

		int32 Get(int32 Blade) const { return Num > 0 ? First + (Blade >> Shift) : 0; }
	};
	friend class FArenaDecorationsProxy;

	/** Its pieces are sorted by their distance. */
	static bool IsSorted(const FArenaDecorations::FLayer& Layer);

	TSharedPtr<const FArenaDecorations> Decorations;
	/** Of each layer. */
	TArray<FMesh> Meshes;
	TArray<FCover> Covers;
	/** The bits of a blade's number, and which of them are on this terrain. */
	int32 BladeBits = 1, FirstBlade = 0, NumBlades = 0;
	UPROPERTY() TArray<TObjectPtr<UMaterialInterface>> Materials;
	TWeakObjectPtr<const AArenaSkybox> Sky;
	FBox Box = FBox(ForceInit);
};
