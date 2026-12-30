#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaUE2Looks.h"
#include "ArenaBakedLight.generated.h"

class FJsonObject;
class ISceneViewExtension;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UMaterialParameterCollection;
class UMaterialParameterCollectionInstance;
class UPrimitiveComponent;
class USceneComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UMeshComponent;
class UTexture2D;

/** What a surface is to UE2's projectors, lights and fog (custom primitive data 7 of the materials, Tools/GenerateContent.py). */
enum class EArenaSurfaceKind : uint8
{
	/** Players, pickups, ... */
	Moving,
	Bsp,
	/** Static meshes, movers. */
	StaticMesh,
	Terrain,
	/** A static mesh without projectors (bAcceptsProjectors False). */
	NoProjectors,
	/** In the 3D sky box: fogged like its zone. */
	Sky,
	/** A static mesh lights that move don't shine on (bUseDynamicLights False). */
	NoMovingLights,
	/** Neither projectors nor moving lights. */
	Plain,
	/** For a picture of its own (a menu's player model): linear colours, no fog. */
	Preview
};

/** The light UE2 gives a moving actor: the ambient light and the strongest lights that reach it. 1 = the texture itself. */
struct FArenaActorLight
{
	static constexpr int32 MaxLights = 8;
	/** UE2 lights every vertex on its own: strength = 1 / (Flat + Slope * distance), or 1 / (Slope * distance)^2. */
	struct FBeam
	{
		/** The light's place, for the sun the direction towards it. */
		FVector Place = FVector::UpVector;
		FVector3f Color = FVector3f::ZeroVector;
		/** (distance in cm) */
		float Flat = 1.f, Slope = 0.f;
		bool bSun = false, bQuadratic = false;
		/** Spotlights: where it points, and its LightCone (0: shines in all directions). */
		FVector Axis = FVector::ForwardVector;
		float Cone = 0.f;
		/** On terrain, which has a falloff of its own: the light's radius (cm), and Color is what it has without any falloff. */
		float GroundRadius = 0.f;

		/** Its colour at a point, the direction towards it and its distance (0 for the sun). */
		FVector3f At(const FVector& Point, FVector3f& OutDir, float& OutDistance) const;
		/** What the cone of a spotlight leaves of it in a direction (towards the light). */
		float GetCone(const FVector3f& Dir) const;
	};
	FVector3f Ambient = FVector3f::ZeroVector;
	FBeam Lights[MaxLights];
	int32 Num = 0;
};

/**
 * UT2004's own lighting. UnrealEd calculated the light of a level and stored it in the .ut2: a lightmap for the BSP, a
 * colour per vertex for static meshes and terrain. The converter exports it (lighting.bin), and with arena.BakedLighting 1
 * a converted level is drawn with exactly that light instead of UE5 lights: the materials (Tools/GenerateContent.py)
 * calculate texture x 2 x stored light in 8 bit gamma space like UT2004, unaffected by exposure, tone mapping or bounce
 * light, so the picture has the original's brightness and contrast.
 *
 * What moves is lit like in UT2004 too (ArenaUE2Looks): at every actor the level's lights within reach are attenuated and
 * traced for obstacles, and the strongest ones light it together with the zone's ambient light and its AmbientGlow. Lights
 * that move or appear in the game (flags, rockets, explosions, muzzle flashes, a map's bDynamicLight lights) shine on the
 * level too: on the vertices of its static meshes and terrain (FReceiver), on the BSP through a light volume each
 * (M_ArenaDynamicLight). All formulas were measured in UT2004.
 *
 * The light reaches the materials through 36 floats of custom primitive data: 0 source (0 nothing set: the light at the
 * camera, 1 baked and lights that move, 2 full brightness, 3 lights), 1-3 ambient, 4 number of lights, 5 colour scale, 6
 * which of them are spotlights or darken and whether it is a mesh particle, 7 EArenaSurfaceKind, 8-15 directions, 16-23 colours and 24-31 distances of the
 * lights, 32-35 cones, packed. MPC_UE2 "Baked" switches all materials.
 */
UCLASS()
class OPENUT2K4_API UArenaBakedLightSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UArenaBakedLightSubsystem* Get(const UObject* WorldContext);
	/** The world shows a level with its baked light. */
	static bool IsActive(const UObject* WorldContext);
	/** Tag of the actors that only carry what is drawn over others (projectors, coronas, moving lights): nothing lights them. */
	static const FName OverlayTag;

	/**
	 * Reads the baked light of a converted map (its map.json and folder). False without any (converted by an older version,
	 * or never lit), with arena.BakedLighting 0, or when nothing is drawn: the level gets UE5 lights then.
	 */
	bool Begin(const TSharedPtr<FJsonObject>& Map, const FString& MapDir);

	/** Lightmap atlas of the BSP, null for an invalid index. */
	UTexture2D* GetAtlas(int32 Index) const;
	/** The "baked_light" colours of an actor or terrain record. */
	bool GetColors(const TSharedPtr<FJsonObject>& Record, TArray<FColor>& OutColors) const;
	/** What else a record refers to in lighting.bin, while the level is being built. Empty when it isn't there. */
	TConstArrayView<uint8> GetBytes(int64 Offset, int64 Num) const;
	/** The "ambient" light of an actor or terrain record, 1 = the texture itself. */
	static FLinearColor GetAmbient(const TSharedPtr<FJsonObject>& Record);

	/** A component whose materials or vertices carry baked light. */
	void SetBaked(UPrimitiveComponent* Comp, EArenaSurfaceKind Kind, const FLinearColor& Ambient);
	void SetFullBright(UPrimitiveComponent* Comp, EArenaSurfaceKind Kind);
	/** Lamps count for it again (its actor's next look will see to that). */
	void ClearFullBright(UPrimitiveComponent& Comp);
	/**
	 * A model that a menu shows, outside of the level: in the colours of its textures, as UE2 did (SpinnyWeap is bUnlit).
	 * False on a level without baked light, where it needs lights.
	 */
	static bool ShowPreview(UPrimitiveComponent& Comp);
	/** Logs which lights shine on the actors near a place (development). */
	void LogLights(const FVector& Place, double Within) const;
	/** What kind of surface a component is, its light stays. */
	void SetKind(UPrimitiveComponent* Comp, EArenaSurfaceKind Kind);
	/**
	 * The light of a map actor's mesh from its map.json record: its baked vertex colours, full brightness for bUnlit actors,
	 * otherwise the lights around it. MeshPath: the UE2 mesh the component shows.
	 */
	void LightActorMesh(UStaticMeshComponent* Comp, const TSharedPtr<FJsonObject>& Record, const FString& MeshPath);

	/**
	 * A light that shines for a while (Light.Life seconds), at a place or on a component. With a Slot it replaces the light of
	 * the same component's actor in that slot (a weapon's next muzzle flash).
	 */
	void AddLight(const FArenaUE2Light& Light, const FVector& Location, const USceneComponent* Follow = nullptr, FName Slot = NAME_None);

	/** Actors in view that move and take projectors (bAcceptsProjectors), with the bounds of what they show. */
	void GetProjectorTargets(TArray<TPair<AActor*, FBox>>& Out) const;
	/** An actor looks another way at once: its materials, or how it is lit (otherwise that is seen within half a second). */
	void LookAgain(const AActor& Actor);

	/** The light that something of an actor is shown with now; null while nothing is known of it, or when no light changes it. */
	const FArenaActorLight* GetLightOf(const USceneComponent& Comp) const;
	/**
	 * The light of an xEmitter's mesh particle: its own colour, for that is how UE2 colours it. What a bone carries is drawn
	 * together with the mesh and gets the lights of that as well (Carrier, see GetLightOf), at half their strength on an actor and
	 * without any ambient light; both together are not brighter than the texture. (Measured on test emitters, held, in first
	 * person and by themselves.)
	 */
	void LightParticle(UPrimitiveComponent& Comp, const FLinearColor& Color, const FArenaActorLight* Carrier) const;

	/** The light of an actor at a point (without its AmbientGlow, smoothing and moving lights). */
	FArenaActorLight GetLightAt(const FVector& Point) const;
	/** Light at a point of a surface, without obstacles: for geometry that should have baked light but has none. */
	FVector3f GetSurfaceLight(const FVector& Point, const FVector& Normal) const;
	/** Zone ambient light in a box: UE2 lights an actor with that of the brightest zone it touches. 1 = the texture itself. */
	FVector3f GetAmbientIn(const FBox& Box) const;
	/**
	 * Distance fog (gamma colour, its strength in A; start and end in cm) of the view and of the 3D sky box. UE2's fog is
	 * linear in the depth and calculated in the materials (UArenaZoneFogSubsystem decides which one).
	 */
	void SetFog(bool bSky, const FLinearColor& Color, float Start, float End);
	/** How the view into the sky zone is turned against that into the level (AArenaSkybox). */
	void SetSkyTurn(const FQuat& Turn);

	/** UE2's colour of a light: hue and saturation as bytes (saturation 255 = white), 1 = full. */
	static FVector3f HueColor(double Hue, double Saturation);
	/** What the ambient light of a ZoneInfo / LevelInfo adds to the light, 1 = the texture itself. */
	static FVector3f AmbientColor(double Hue, double Saturation, double Brightness);
	UMaterialParameterCollectionInstance* GetParameters() const;

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	struct FLight
	{
		FArenaUE2Light Desc;
		FVector Location = FVector::ZeroVector;
		FVector Direction = FVector::ForwardVector;
		/** Hue and brightness, 1 = full. Below zero for LE_Negative. */
		FVector3f Color = FVector3f::ZeroVector;
		float Radius = 0.f;
		/** Cosine of a spotlight's edge. */
		float ConeCos = 0.f;
		/** What its LightType leaves of it now. */
		float Share = 1.f;
		/** bSpecialLit: for bSpecialLit actors only. */
		bool bSpecialLit = false;
		/** The actor's "index" in map.json. */
		int32 Actor = INDEX_NONE;
		/** A sun shines everywhere from the sky zone, but in any other zone only on what touches that (INDEX_NONE: everywhere). */
		int32 Zone = INDEX_NONE;
	};
	using FZones = TArray<int32, TInlineAllocator<16>>;
	FLight MakeLight(const FArenaUE2Light& Desc, const FVector& Location, const FVector& Direction = FVector::ForwardVector) const;
	/** Strength (1 at the light) at a point of the level, without surfaces and obstacles; OutDir: towards the light. */
	static float Attenuate(const FLight& Light, const FVector& Point, FVector& OutDir);
	/**
	 * How a light shines on an actor whose bounding sphere has a centre and radius (Size). Boost makes it stronger and reach
	 * farther (see FTracked::FReach). Returns the brightness at the centre (of a spotlight: if it is aimed there), 0 when it
	 * does not reach the actor.
	 */
	static float Shine(const FLight& Light, const FVector& Centre, double Size, float Boost, FArenaActorLight::FBeam& Out, const FArenaActorLook* Look = nullptr);
	/**
	 * UE2 only lights an actor with its MaxLights highest ranked lights, whether they belong to the level or move. This is
	 * their order (and that of the dramatic lighting), 0 for a light that is not considered at all.
	 */
	static float Rank(const FLight& Light, const FVector& Centre, double Size);
	/** Whether a light is considered for an actor that touches these zones. */
	static bool IsFor(const FLight& Light, bool bSpecialLit, const FZones& Touched) { return Light.bSpecialLit == bSpecialLit && (Light.Zone == INDEX_NONE || Touched.Contains(Light.Zone)); }
	/** Nothing of the level stands between a light and a point. Dir: towards a sun. */
	bool Reaches(const FLight& Light, const FVector& Point, const FVector& Dir, FString* OutBlocker = nullptr) const;
	/** The brightest ambient light of these zones. */
	FVector3f GetAmbientOf(const FZones& Touched) const;

	/** A light that moves or appears during the game. */
	struct FSource
	{
		FLight Light;
		/** The game object that is the light (ArenaUE2Looks::LightOf), it shines while that exists. */
		TWeakObjectPtr<const AActor> Actor;
		bool bOfActor = false;
		/** Below zero, for FTracked::FReach. */
		int32 Id = 0;
		TWeakObjectPtr<const USceneComponent> Follow;
		bool bFollows = false;
		FName Slot;
		double Start = 0.0;
		/** The Receivers around it, found when it was at NearPlace with this radius and there were so many of them. */
		TArray<int32> Near;
		FVector NearPlace = FVector::ZeroVector;
		float NearRadius = 0.f;
		int32 NearOf = INDEX_NONE;
	};
	FSource& AddSource();
	void UpdateSources(double Now);
	void DrawSources();

	/**
	 * A part of the level with baked light, which lights that move shine on at once and vertex by vertex: a static mesh, or a
	 * sector of terrain (16 x 16 quads, what UE2 lights at a time).
	 */
	struct FReceiver
	{
		TWeakObjectPtr<UPrimitiveComponent> Comp;
		EArenaSurfaceKind Kind = EArenaSurfaceKind::StaticMesh;
		FBox Box = FBox(ForceInit);
		/** Radius of its bounding sphere. */
		double Size = 0.0;
		int32 MaxLights = 0;
		bool bSpecialLit = false;
		bool bLit = false;

		bool IsNear(const FLight& Light, double More) const;
	};
	void LightReceivers();

	/** An actor without baked light. */
	struct FTracked
	{
		TWeakObjectPtr<AActor> Actor;
		/** Which of its UE2 actors (ArenaUE2Looks::GetNumParts). */
		int32 Part = 0;
		TArray<TWeakObjectPtr<UPrimitiveComponent>> Comps;
		/** Everything it shows, also what needs no light. */
		TArray<TWeakObjectPtr<UPrimitiveComponent>> Visible;
		/** A light that reaches it: index of a level light or FSource::Id. */
		struct FReach
		{
			int32 Light = 0;
			/** 0..1 as it appears and vanishes. */
			float Fade = 0.f;
			bool bVisible = true;
			/**
			 * bDramaticLighting (players, vehicles): UE2 scales the brightness and the reach of an actor's lights so that the
			 * strongest stand out. While the actor is in view each light nears twice its strength if it is the strongest, 1.5
			 * times if it is the second, then once, half and nothing (+ 20 % for the level's own lights). This is what was added.
			 */
			float Drama = 0.f;
		};
		TArray<FReach> Lights;
		/** What came of them. */
		FArenaActorLight Shown;
		/** Radius of the bounding sphere UE2 knows, and the mesh it belongs to. */
		double Size = 0.0;
		TWeakObjectPtr<UPrimitiveComponent> Main;
		FVector Point = FVector::ZeroVector;
		FVector Traced = FVector(TNumericLimits<double>::Max());
		double NextTrace = 0.0;
		double NextScan = 0.0;
		FArenaActorLook Look;
		EArenaSurfaceKind Kind = EArenaSurfaceKind::Moving;
		bool bNew = true;
		/** Its light changes by itself (fading, pulsing, moving lights): calculated every frame. */
		bool bBusy = true;
	};
	void Track(AActor* Actor);
	/** The zones an actor touches: those of the box of what it shows, or of a point without any. */
	FZones GetZonesOf(const FTracked& T, const FVector& Point) const;
	/** The box around what it shows. */
	FBox GetBoxOf(const FTracked& T, const FVector& Point) const;
	void Scan(FTracked& T, double Now);
	void Update(FTracked& T, double Now, float DeltaTime, int32& TraceBudget);
	/** Sets the light of a component without baked light, or (bOnBaked) what comes on top of it. */
	static void Write(UPrimitiveComponent& Comp, const FArenaActorLight& Light, EArenaSurfaceKind Kind, bool bOnBaked = false, bool bParticle = false);

	bool bActive = false;
	TArray<uint8> Bin;
	/** The level's lights, for what has no baked light. */
	TArray<FLight> Lights;
	TArray<FSource> Sources;
	int32 LastSource = 0;
	TArray<FReceiver> Receivers;
	/** Those that are lit now. */
	TArray<int32> LitReceivers;
	/** Ambient light by zone number, and that of the level itself for zones without a ZoneInfo. */
	TArray<FVector3f> ZoneAmbient;
	FVector3f LevelAmbient = FVector3f::ZeroVector;
	/** LevelInfo.Brightness: of every light, moving or not (the baked light has it in it); not of the ambient light. */
	float LightScale = 1.f;
	TArray<FTracked> Tracked;
	/** Actors of the sky box. */
	TSet<TWeakObjectPtr<AActor>> SkyActors;
	/** Map actors without baked light keep the look of their record. */
	TMap<TWeakObjectPtr<AActor>, FArenaActorLook> MapLooks;
	/** Meshes with baked light and a pulsing AmbientGlow: the ambient light under it. */
	TArray<TPair<TWeakObjectPtr<UPrimitiveComponent>, FVector3f>> Pulsing;
	int32 NextTracked = 0;
	FDelegateHandle SpawnHandle;
	UPROPERTY() TArray<TObjectPtr<UTexture2D>> Atlases;
	UPROPERTY() TObjectPtr<UMaterialParameterCollection> Collection;
	/** Makes linear colours of UE2's picture, and what draws it. */
	UPROPERTY() TObjectPtr<UMaterialInterface> Picture;
	TSharedPtr<ISceneViewExtension, ESPMode::ThreadSafe> PictureView;
	/** Light volumes of the sources (as many as were ever needed at once). */
	UPROPERTY() TObjectPtr<AActor> VolumeActor;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Volumes;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> VolumeMaterials;
	UPROPERTY() TObjectPtr<UStaticMesh> VolumeMesh;
};
