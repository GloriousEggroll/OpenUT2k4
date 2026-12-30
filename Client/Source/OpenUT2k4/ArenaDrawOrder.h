#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaDrawOrder.generated.h"

class AArenaEmitter;
class FJsonObject;
class FSceneView;
class ISceneViewExtension;
class UArenaWorldZoneSubsystem;
class UMeshComponent;
class UPrimitiveComponent;

/**
 * The order in which UT2004 draws a level, wherever something is seen through something else (all of it measured in UT2004).
 *
 * 1. What is solid, together with what has bDisableSorting: the BSP and the terrain; then the actors that are not bStatic (movers,
 *    water, players) in the order of the level's list of actors, what appears in the game comes last; then the static ones
 *    that are solid; then the see-through static ones with bDisableSorting, in the order of the list. A solid mesh covers a
 *    see-through one with bDisableSorting that was drawn before it even where it lies behind it, and shows through one that
 *    comes after it.
 * 2. The see-through polygons of the BSP, and each mesh with something see-through as a whole, its solid sections too. The BSP
 *    tree is walked from back to front. An actor has been passed at the last of its leaves (Actor.Leaves) that is in view.
 *    At every see-through polygon in view the actors passed by then that lie behind its plane are drawn, those with the
 *    farthest middle first, then the polygon. All the others wait for a later one, or for the end.
 * 3. The decorations of the terrains (ArenaDecorations.h), wherever they are.
 * 4. The particles: first the xEmitters whose particles are meshes, wherever they are, then all others. Among each other the
 *    emitters with the farthest middle (of the box around their particles) come first, and the parts of an Emitter in the order
 *    of its list, sprites and meshes alike. A solid mesh covers the sprites that were drawn before it, even those in front of it:
 *    a splinter is not seen through the fire around it.
 *
 * What hangs on a bone is drawn with the actor that carries it, in step 2 at the place of that, even if that is solid: a flash
 * on a gun is seen through a pane before the player and covers one behind them, and it is below all smoke.
 *
 * Of a static mesh the solid sections come first, a skeletal mesh shows its sections one after the other.
 *
 * Most see-through surfaces write their depth too, even where they are fully transparent: plain textures with alpha and
 * FinalBlends, but not Shaders that blend. They cover what comes after them and lies behind them: no smoke shows behind a
 * grating. And of a mesh that comes later the solid sections cover what is see-through before them, unless that wrote its depth.
 *
 * On levels with baked light every picture gets this order: UE5 sorts what is see-through by a priority, and the materials of a
 * component can read a number that grows with the order (1 to 63 in the sky, from 64 to 239 in the level): custom primitive data 7 is
 * the kind of surface (EArenaSurfaceKind) + 16 * the number + 0.25 for a skeletal mesh whose solid sections come after see-through
 * ones (if only some do, their materials know it: AfterThrough).
 * What writes depth is drawn into the custom depth, its number is the custom stencil value. Solid surfaces of meshes leave theirs
 * in the metallic channel. ue2_covered in Tools/GenerateContent.py finds out what was drawn before what. Solid mesh particles
 * have the numbers from 240 (all after the 16th share the last one), and all other particles 256 + how many of these come before.
 */
UCLASS()
class OPENUT2K4_API UArenaDrawOrder : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** The numbers of the decorations of terrains. */
	static constexpr int32 LastInLevel = 239, LastInSky = 63;

	/** Null on levels without baked light, where UE5 sorts alone. */
	static UArenaDrawOrder* Get(const UObject* WorldContext);

	/** A see-through part of the level that belongs to a node of its BSP tree. Corners: of its triangles, one after the other. */
	void AddSurface(UMeshComponent& Comp, int32 Node, TArray<FVector3f>&& Corners);
	/** The mesh of an actor in the level's list, from its map.json record. One without a place there ("index") comes after all
	 *  others. bUnsorted: it has bDisableSorting (or its record tells). */
	void AddActorMesh(UMeshComponent& Comp, const TSharedPtr<FJsonObject>& Record, bool bUnsorted = false);
	/** Any mesh of the level or the game: it is sorted if something of it is see-through. */
	void Add(UMeshComponent& Comp);
	/** Something that lies on a see-through mesh and is drawn right after it, like the picture of a projector. */
	void AddFollower(const UMeshComponent& Below, UPrimitiveComponent& Comp);
	/** An emitter on a bone of that mesh, or of something it holds. */
	void AddCarried(const UMeshComponent& Carrier, UPrimitiveComponent& Comp);
	/** An Emitter with particles that are meshes. */
	void AddEmitter(AArenaEmitter& Emitter);
	/**
	 * For emitters that appear at the very same place, of which the one made later is drawn later: how many parts of the others
	 * that are still there come before the NumParts of this one.
	 */
	int32 TakeSlots(const AArenaEmitter& Emitter, int32 NumParts);

	/** Sorts what is in view, right before it is drawn. */
	void Sort(const FSceneView& View);
	/** Writes the order of the next picture to the log (development). */
	void LogNext() { bLog = true; }

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

private:
	/** Something see-through. */
	struct FThing
	{
		TWeakObjectPtr<UMeshComponent> Comp;
		TArray<TWeakObjectPtr<UPrimitiveComponent>> Followers;
		/** Its bounds where the map has it (what is in the sky zone is drawn elsewhere), and the ones its leaves belong to. */
		FBox Box = FBox(ForceInit), LeavesBox = FBox(ForceInit);
		/** The leaves it touches as ends of the tree: 2 * node + side. */
		TArray<int32> Ends;
		/** Of a surface: its node of the tree, and the corners of its triangles. */
		int32 Node = INDEX_NONE;
		TArray<FVector3f> Corners;
		/** Its place among those with bDisableSorting, from 1; 0: without. */
		int32 Unsorted = 0;
		bool bSky = false;
		/** It has solid sections too, and (a skeletal mesh) one that comes after a see-through one. */
		bool bMixed = false, bSolidLater = false;
		bool bWritesDepth = false;
		/** Nothing of it is see-through itself: only its followers are drawn at its place. */
		bool bOnlyCarries = false;
	};
	/** An actor's mesh in the level's list. */
	struct FListed
	{
		TWeakObjectPtr<UMeshComponent> Comp;
		int32 Index = 0;
		bool bStatic = false;
		/** bDisableSorting. */
		bool bUnsorted = false;

		bool IsBefore(const FListed& Other) const
		{
			return bStatic != Other.bStatic ? Other.bStatic : bStatic && bUnsorted != Other.bUnsorted ? Other.bUnsorted : Index < Other.Index;
		}
	};
	/** From where, and into what a picture looks, in the space of the map. */
	struct FEye
	{
		FVector Place = FVector::ZeroVector;
		/** The sides of the view, pointing outwards. */
		TArray<FPlane, TInlineAllocator<6>> Sides;

		bool Sees(const FBox& Box) const;
		bool Sees(TConstArrayView<FVector3f> Triangles) const;
	};
	/** Something in view. */
	struct FSeen
	{
		int32 Thing = INDEX_NONE;
		FVector Middle = FVector::ZeroVector;
		/** From the eye, squared. */
		double Distance = 0.0;
		/** The step of the walk through the tree at which it is passed. */
		int32 Step = 0;
	};

	void Collect();
	/** Numbers what is drawn in step 1. */
	void NumberSolids();
	void Place(FThing& Thing) const;
	/** Finds the order of what is in view of the sky zone or of the level. */
	void Arrange(const FEye& Eye, bool bSky, TArray<int32>& OutOrder);
	/** Walks the BSP tree from back to front, as far as it leads to something in view. */
	void Walk(const FEye& Eye, TArray<FSeen>& Surfaces, TArray<FSeen>& Meshes);
	/** Numbers solid mesh particles, and the other ones by them. */
	void NumberParticles(const FVector& Eye);
	/** Bounds of the space at an end of the tree. */
	const FBox& GetCell(int32 End);
	FBox MakeCell(int32 End) const;

	TArray<FThing> Things;
	TMap<TWeakObjectPtr<UMeshComponent>, int32> Known;
	TArray<FListed> Listed;
	/** Those with mesh particles. */
	TArray<TWeakObjectPtr<AArenaEmitter>> Emitters;
	/** The last emitter made at a place (cm), and the first slot after its own. */
	TMap<FIntVector, TPair<TWeakObjectPtr<const AArenaEmitter>, int32>> Newest;
	int32 NextIndex = 1 << 24;
	int32 NumUnsorted = 0;
	bool bCollected = false, bNumbered = false, bLog = false;

	/** The BSP tree: each node's parent; per node and per end what was marked last; the step at which each is passed. */
	TArray<int32> Parents, Marks, Steps;
	int32 Mark = 0;
	TMap<int32, FBox> Cells;
	TWeakObjectPtr<const UArenaWorldZoneSubsystem> Zones;

	TSharedPtr<ISceneViewExtension, ESPMode::ThreadSafe> Extension;
};
