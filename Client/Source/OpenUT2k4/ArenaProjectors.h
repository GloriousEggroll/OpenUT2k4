#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaMover.h"
#include "ArenaProjectors.generated.h"

class APlayerController;
class FArenaPolygonTree;
class FJsonObject;
class UArenaMarksComponent;
class UMaterialInstanceDynamic;
class UMeshComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UTexture2D;
class UArenaMapMeshComponent;
struct FArenaMark;

/** A surface of the level for UArenaProjectorSubsystem: triangles that stay where they are until Build(). */
struct FArenaProjectorSurface
{
	enum class EKind : uint8
	{
		/** The triangles of a polygon follow each other as a fan. */
		Bsp,
		Terrain,
		/** A static mesh actor. */
		Mesh,
		/** A mover: a projector that touches it covers all of it. */
		Mover
	};
	EKind Kind = EKind::Bsp;
	TConstArrayView<FVector3f> Positions, Normals;
	TConstArrayView<uint32> Indices;
	FTransform Transform = FTransform::Identity;
	/** BSP: drawn at full brightness. */
	bool bUnlit = false;
	/** Its material lets through what is behind it: the depth buffer does not have it. */
	bool bBlends = false;
	/** Such a mesh: what shines on it is drawn right after it. */
	const UArenaMapMeshComponent* Mesh = nullptr;
	/** Actor.Tag, for projectors with a ProjectTag. */
	FName Tag;
	/** Meshes that are not drawn from far away: the light on them goes with them (ArenaUE2World::IsTooFar). */
	float CullDistance = 0.f;
	FBox CullBox = FBox(ForceInit);
};

/**
 * UT2004's Projectors: a texture that shines from a place into a direction onto the level, which multiplies it, blends it over
 * the picture or adds it. (Light through a grate, tree shadows, stains, marks on the floor, warning signs...)
 *
 * What a projector covers of the level itself never changes, so its polygons and triangles are picked when the level loads
 * like UE2 picks them - every polygon that reaches into the frustum as a whole, or cut at its sides (bClipBSP,
 * bClipStaticMesh) - and drawn once more with M_ArenaProjected*, which shows the texture where they are in view. Actors that
 * move through a projector (bProjectActor), and projectors that move themselves, are drawn with M_ArenaProjector* through a
 * box around them, onto what the depth buffer has there.
 *
 * Players and vehicles cast their shadow with a projector too (ShadowProjector): its texture is the actor as the light sees
 * it, drawn anew every frame (FArenaSilhouette) and put on the level with M_ArenaPawnShadow.
 *
 * Scorch marks, bullet holes, blood and slime are projectors that come while playing (xScorch; AddMark). UT2004's own code
 * spawns them (UArenaScriptEffects). They follow the same rules as the others, so the level's polygons are kept in trees, and
 * the few that a mark reaches are drawn with M_ArenaMark* (UArenaMarksComponent).
 *
 * Coverage, coordinates, attenuation, fading and blending were measured in UT2004 with projectors on test surfaces; see the
 * comments in ArenaProjectors.cpp and build_projector_material in Tools/GenerateContent.py.
 */
UCLASS()
class OPENUT2K4_API UArenaProjectorSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UArenaProjectorSubsystem* Get(const UObject* WorldContext);

	/** Reads the projectors of a converted map (its map.json). Without baked light there are none: nothing to darken like UT2004. */
	void Begin(const TSharedPtr<FJsonObject>& Map);
	void AddSurface(const FArenaProjectorSurface& Surface);
	/** Draws the projectors onto the surfaces, and keeps what the marks need of them. */
	void Build();

	/** Projector.AttachProjector while playing: draws it onto the level. 0: it touches nothing. */
	int32 AddMark(const FArenaMark& Mark);
	/** Projector.AbandonProjector: the mark goes by itself, fading during the last second of these. 0: it stays. */
	void LeaveMark(int32 Id, float Seconds);
	/** Projector.DetachProjector: it is gone. */
	void RemoveMark(int32 Id);
	/** For the log: the marks there are, and what is kept of the level for them. */
	FString DescribeMarks() const;

	/** For comparisons: what Build has drawn, or not. */
	void ShowLevel(bool bShow);

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	struct FProjector
	{
		FString Name, Texture;
		/** Place and direction (x). */
		FTransform Frame;
		/** Half the width of the texture at the projector, and what it grows by per centimetre. */
		double Half = 0.0, Growth = 0.0;
		/** Half its height there: like the width, with FOV 0 the texture's own. */
		double HalfHeight = 0.0;
		/** How much wider the frustum is than the texture (one that is not square). */
		double Wider = 1.0;
		/** MaxTraceDistance, and where the frustum ends. */
		double Length = 0.0, Far = 0.0;
		double TexelsPerCm = 1.0;
		/** EProjectorBlending. */
		int32 MaterialOp = 0, FrameOp = 1;
		/** "ProjRange" z: 0 no fading, 1 linear, 2 by the texture Gradient, 3 by it only where the strength depends on the camera. */
		int32 Fade = 0;
		FString Gradient;
		/** FOV 0. */
		bool bParallel = false;
		bool bBsp = true, bTerrain = true, bMeshes = true, bActors = true;
		bool bClipBsp = false, bClipMeshes = false;
		bool bOnUnlit = false, bOnAlpha = false, bBackfaces = false;
		/** bLevelStatic: UT2004 draws them twice. */
		bool bTwice = false;
		/** Not bStatic (DynamicProjector): covers every static mesh it touches as a whole. */
		bool bWholeMeshes = false;
		/** Always hits BSP, and every mesh whose bounding sphere it touches as a whole. */
		bool bDynamicAttach = false;
		/** One that moves, like the headlights of vehicles, or rides on a mover. */
		bool bMoves = false;
		FArenaMoverRide Ride;
		FName ProjectTag;
		double CullDistance = 0.0;
		/** World bounds of the frustum. */
		FBox Bounds = FBox(ForceInit);

		/** What a texture that starts at the origin of the world is moved by (shares of it). */
		FVector2f GetWorldShift() const;
	};
	/** Frustum of a projector with its Texture, from DrawScale, FOV and MaxTraceDistance. False if there is nothing to draw. */
	static bool SetFrustum(FProjector& P, double DrawScale, double Fov, double Trace);
	/** The rest of what follows from its place, its frustum and its Gradient (empty without bGradient). */
	static void Finish(FProjector& P);
	struct FPicked;
	void Pick(const FProjector& P, TConstArrayView<FArenaProjectorSurface> From, FPicked& Out) const;
	/** How a projector is drawn: on the level's own polygons, in a box around something, or as one of many marks. */
	enum class EDraw : uint8 { Level, Box, Mark };
	UMaterialInstanceDynamic* MakeMaterial(const FProjector& P, EDraw How);
	/** Everything drawn belongs to it. */
	AActor* GetHolder();

	UStaticMeshComponent* Draw(UStaticMesh* Mesh, UMaterialInstanceDynamic* Material, const FTransform& Transform, float CullDistance = 0.f, const FBox& CullBox = FBox(ForceInit),
		const UArenaMapMeshComponent* After = nullptr);

	/** A box that is drawn over what is in it. */
	struct FBoxDraw
	{
		TWeakObjectPtr<UStaticMeshComponent> Comp;
		TWeakObjectPtr<UMaterialInstanceDynamic> Material;
		/** Box: in the space of Frame. */
		void Place(const FTransform& Frame, const FBox& Box) const;
		void Hide() const;
		void Remove() const;
	};
	FBoxDraw MakeBox(UMaterialInstanceDynamic* Material);
	/** Projectors that move, and the actors that move through the others. */
	void DrawMoving(const FVector& Camera);

	/** What the headlights of a vehicle throw onto the road (ONSHeadlightProjector). */
	struct FBeam
	{
		TWeakObjectPtr<const AActor> Vehicle;
		FProjector Projector;
		/** Starts this far ahead: in front of the vehicle, which does not get it. */
		double Start = 0.0;
		FBoxDraw Draw;
	};
	void DrawBeams();

	/** The shadow of a player or vehicle. */
	struct FShadow
	{
		TWeakObjectPtr<const AActor> Actor;
		FBoxDraw Draw;
		TWeakObjectPtr<UTexture2D> Texture;
		/** "ProjRange" z. */
		float Fade = 1.f;
	};
	/** What casts a shadow, and how: ShadowProjector's values, in UE2 units. */
	struct FCaster
	{
		TArray<const UMeshComponent*, TInlineAllocator<4>> Meshes;
		/** UE2's Location of the actor. */
		FVector Location = FVector::ZeroVector;
		/** Towards the light. */
		FVector Light = FVector(1.0, 1.0, 3.0);
		double LightDistance = 320.0, Range = 350.0, CullDistance = 1200.0;
		/** The mesh's render bounds. */
		double Radius = 60.0;
	};
	static bool GetCaster(const AActor& Actor, FCaster& Out);
	void DrawShadows(const FVector& Camera, const APlayerController* Viewer);

	/** A surface of the level that marks can come onto, and the tree with its polygons. */
	struct FKept
	{
		/** (its arrays are the tree's) */
		FArenaProjectorSurface Surface;
		TWeakObjectPtr<const UArenaMapMeshComponent> Mesh;
		FBox Bounds = FBox(ForceInit);
		int32 Tree = 0;
	};
	void KeepLevel();
	/** The kept surfaces with only those polygons that a projector can reach. */
	struct FReached;
	void Reach(const FProjector& P, FReached& Out) const;
	UArenaMarksComponent* GetMarks(const FProjector& P, const UArenaMapMeshComponent* After);

	TArray<FProjector> Projectors;
	/** From AddSurface to Build. */
	TArray<FArenaProjectorSurface> Surfaces;
	TArray<FKept> Level;
	TArray<TUniquePtr<FArenaPolygonTree>> Trees;
	/** By everything their marks have in common. */
	TMap<FString, TWeakObjectPtr<UArenaMarksComponent>> Marks;
	int32 LastMark = 0;
	/** By projector. */
	TMap<int32, FBoxDraw> Boxes;
	TArray<FShadow> Shadows;
	TArray<FBeam> Beams;
	bool bHeadlights = true;
	UPROPERTY() TObjectPtr<AActor> Holder;
	/** A cube of half size 1, seen from inside: drawn wherever the camera is. */
	UPROPERTY() TObjectPtr<UStaticMesh> BoxMesh;
};
