#pragma once

#include "CoreMinimal.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/Actor.h"
#include "ArenaMaterialAnim.h"
#include "ArenaSounds.h"
#include "ArenaUE2World.h"
#include "ArenaEmitters.generated.h"

class AArenaSkybox;
class UAudioComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UStaticMesh;
class UStaticMeshComponent;
class USoundBase;
class UTexture;

/**
 * UE2 particle systems, native (no Niagara): AArenaEmitter runs the ParticleEmitters of an Emitter actor (SpriteEmitter,
 * BeamEmitter, MeshEmitter, SparkEmitter) from their UE2 properties. How UT2004 spawns, moves, turns, colours and blends
 * particles was measured in its own client with test effects; the rules are next to the code in ArenaEmitters.cpp. xEmitter,
 * the older emitter of UT2003, runs here too, by rules of its own (FXEmitter).
 *
 * Sprites and beams of an emitter are one dynamic mesh (UArenaParticleComponent, built per view on the render thread) with a
 * /Game/Materials/M_ArenaParticle* material; mesh particles are static mesh components.
 *
 * AArenaAmbientSound plays a UE2 actor's AmbientSound (AmbientSound actors and any actor with an ambient sound)
 * with UE2's SoundRadius / SoundVolume / SoundPitch.
 */

/** A curve over a particle's life (ColorScale, SizeScale ...): straight lines between its points. */
template <typename T>
struct TArenaParticleCurve
{
	TArray<TPair<float, T>> Points;
	/** It runs this many times more. */
	float Repeats = 0.f;

	bool IsSet() const { return Points.Num() > 0; }

	/** Time: 0..1. UE2 comes from One at time 0 to the first point, and is back at One right after the last. */
	T At(float Time, const T& One) const
	{
		Time = Repeats > 0.f ? FMath::Frac(Time * (Repeats + 1.f)) : Time;
		float Before = 0.f;
		const T* From = &One;
		for (const TPair<float, T>& Point : Points)
		{
			if (Time <= Point.Key)
			{
				return Point.Key > Before ? T(FMath::Lerp(*From, Point.Value, (Time - Before) / (Point.Key - Before))) : Point.Value;
			}
			Before = Point.Key;
			From = &Point.Value;
		}
		return One;
	}
};

/** Properties of a UE2 ParticleEmitter, as far as they show. Distances in cm, sizes in UE2 units. */
struct OPENUT2K4_API FArenaParticleParams
{
	/** The last four only of xEmitters: a flying line, a bolt of lightning, the trail of something that moves, and a beam. */
	enum class EKind : uint8 { Sprite, Spark, Beam, Mesh, Trail, Line, Bolt, Stream, Ray };
	/** DrawStyle; the last two only of xEmitters. */
	enum class EStyle : uint8 { Regular, AlphaBlend, Modulated, Translucent, AlphaModulate, Darken, Brighten, Masked, Additive };
	/** UseDirectionAs. */
	enum class EAxes : uint8 { None, Up, Right, Forward, Normal, UpAndNormal, RightAndNormal, Scale };
	/** StartLocationShape. */
	enum class EShape : uint8 { Box, Sphere, Polar, All };
	/** CoordinateSystem. */
	enum class ESpace : uint8 { Independent, Relative, Absolute };
	/** UseRotationFrom. */
	enum class ETurn : uint8 { None, Actor, Offset, Normal };
	/** GetVelocityDirectionFrom. */
	enum class EAim : uint8 { None, StartAndOwner, OwnerAndStart, Radial };
	/** MeshSpawning: on the vertices of a mesh, one after the other or any of them. */
	enum class EMeshSpawning : uint8 { None, Linear, Random };
	/** DetermineEndPointBy. */
	enum class EBeamEnd : uint8 { Velocity, Distance, Offset, Actor, Trace, Absolute, DynamicDistance };
	/** TrailShadeType: by chance, once for each point or anew all the time, or less and less towards the end or with a point's age. */
	enum class ETrailShade : uint8 { None, RandomOnce, Random, Linear, Life };

	EKind Kind = EKind::Sprite;
	EStyle Style = EStyle::Translucent;
	EAxes Axes = EAxes::None;
	EShape Shape = EShape::Box;
	ESpace Space = ESpace::Independent;
	ETurn Turn = ETurn::None;
	EAim Aim = EAim::None;
	/**
	 * UseSkeletalLocationAs: each particle starts on one of the bones of what the emitter shows with (SetSkeleton), any of the part of
	 * their list that RelativeBoneIndexRange says. With PTSU_SpawnOffset it is on its own from then on, with PTSU_Location it also makes
	 * every move of that bone (measured). A bone is where the mesh as it is stored has it, times SkeletalScale, seen from the emitter:
	 * where that actor stands and how large it is does not matter. Only those of a limp body are where they are in the world.
	 */
	bool bOnBones = false, bFollowsBones = false;
	FVector BoneScale = FVector::OneVector;
	FVector2D BoneRange = FVector2D(0.0, 1.0);
	FString TexturePath;
	FString MeshPath;

	int32 MaxParticles = 10;
	bool bRespawnDeadParticles = true;
	bool bAutomaticInitialSpawning = true;
	float InitialParticlesPerSecond = 0.f;
	float ParticlesPerSecond = 0.f;
	float WarmupTime = 0.f, WarmupTicksPerSecond = 0.f;
	bool bAutoDestroy = false;
	bool bAutoReset = false;
	FVector2D AutoResetTimeRange = FVector2D::ZeroVector;
	bool bTriggerDisabled = true;
	/** SpawnOnTriggerRange and SpawnOnTriggerPPS: what a trigger adds to the particles, and how many of them per second. */
	FVector2D TriggerSpawnRange = FVector2D::ZeroVector;
	float TriggerSpawnRate = 0.f;
	bool bResetOnTrigger = false;
	bool bDisabled = false;
	FVector2D LifetimeRange = FVector2D(4.f, 4.f);
	FVector2D InitialDelayRange = FVector2D::ZeroVector;
	/** How long it goes on while nobody sees it (0 = always): what is placed in the map then stands still. */
	float SecondsBeforeInactive = 1.f;

	FVector StartLocationOffset = FVector::ZeroVector;
	FVector StartLocationMin = FVector::ZeroVector, StartLocationMax = FVector::ZeroVector;
	FVector2D SphereRadiusRange = FVector2D::ZeroVector;
	/** (azimuth, angle from +Z, both in radians, radius) */
	FVector PolarMin = FVector::ZeroVector, PolarMax = FVector::ZeroVector;
	FQuat RotationOffset = FQuat::Identity;
	FVector RotationNormal = FVector::ForwardVector;
	/** Emitters of the same actor whose particles it starts at, and whose velocities it takes over (-1: none). */
	int32 LocationFrom = INDEX_NONE, VelocityFrom = INDEX_NONE;
	FVector VelocityFromMin = FVector::OneVector, VelocityFromMax = FVector::OneVector;
	EMeshSpawning MeshSpawning = EMeshSpawning::None;
	FString SpawnMeshPath;
	FVector SpawnMeshScaleMin = FVector::OneVector, SpawnMeshScaleMax = FVector::OneVector;
	bool bUniformSpawnMeshScale = true;
	/** Its normal there, times this, is part of the velocity. */
	bool bVelocityFromMesh = false;
	FVector MeshVelocityMin = FVector::OneVector, MeshVelocityMax = FVector::OneVector;
	bool bUniformMeshVelocity = true;

	FVector StartVelocityMin = FVector::ZeroVector, StartVelocityMax = FVector::ZeroVector;
	FVector2D StartVelocityRadialRange = FVector2D::ZeroVector;
	FVector Acceleration = FVector::ZeroVector;
	FVector VelocityLossMin = FVector::ZeroVector, VelocityLossMax = FVector::ZeroVector;
	bool bTurnVelocityLoss = false;
	FVector MaxAbsVelocity = FVector::ZeroVector;
	TArenaParticleCurve<FVector> VelocityScale;
	bool bUseRevolution = false;
	FVector RevolutionCenterMin = FVector::ZeroVector, RevolutionCenterMax = FVector::ZeroVector;
	/** Turns per second about each axis. */
	FVector RevolutionsMin = FVector::ZeroVector, RevolutionsMax = FVector::ZeroVector;
	TArenaParticleCurve<FVector> RevolutionScale;

	FVector StartSizeMin = FVector(100.f), StartSizeMax = FVector(100.f);
	bool bUniformSize = false;
	bool bUseSizeScale = false;
	bool bUseRegularSizeScale = true;
	/** The times of SizeScale are seconds. */
	bool bSizeScaleInSeconds = false;
	TArenaParticleCurve<float> SizeScale;
	bool bScaleXByVelocity = false, bScaleYByVelocity = false;
	FVector SizeByVelocity = FVector::OneVector;
	FVector ProjectionNormal = FVector::UpVector;
	bool bSpinParticles = false;
	/** Turns: X of a sprite, yaw, pitch and roll of a mesh. */
	FVector StartSpinMin = FVector::ZeroVector, StartSpinMax = FVector::ZeroVector;
	FVector SpinsPerSecondMin = FVector::ZeroVector, SpinsPerSecondMax = FVector::ZeroVector;
	/** Probability that it spins the other way. */
	FVector SpinCCWorCW = FVector(0.5f);

	/** Colours are UE2's own bytes, 1 = 255. */
	bool bUseColorScale = false;
	TArenaParticleCurve<FLinearColor> ColorScale;
	FVector ColorMultiplierMin = FVector::OneVector, ColorMultiplierMax = FVector::OneVector;
	float Opacity = 1.f;
	bool bFadeOut = false, bFadeIn = false;
	float FadeOutStartTime = 0.f, FadeInEndTime = 0.f;
	FVector4f FadeOutFactor = FVector4f(1, 1, 1, 1), FadeInFactor = FVector4f(1, 1, 1, 1);

	/** Frames in the texture. */
	int32 TextureUSubdivisions = 1, TextureVSubdivisions = 1;
	bool bBlendBetweenSubdivisions = false;
	bool bUseRandomSubdivision = false;
	bool bUseSubdivisionScale = false;
	TArray<float> SubdivisionScale;
	int32 SubdivisionStart = 0, SubdivisionEnd = 0;

	/** Spark: seconds between the points of its line. */
	FVector2D TimeBetweenSegmentsRange = FVector2D(0.1f, 0.1f);

	/** Its particles bounce off whatever stops shots, and off these planes of the world (cm). */
	bool bCollides = false;
	TArray<FPlane> CollisionPlanes;
	/** What is left of the velocity along each axis of the world, and with bDampSpin of the spin about each axis. */
	FVector DampingMin = FVector::OneVector, DampingMax = FVector::OneVector;
	bool bDampSpin = false;
	FVector SpinDampingMin = FVector::OneVector, SpinDampingMax = FVector::OneVector;
	/** Half the box that hits things, as a share of its size (a mesh: of its bounding box). */
	FVector Extent = FVector::OneVector;
	/** With this hit it is gone (0: it can hit things as often as it likes). */
	FVector2D MaxHits = FVector2D::ZeroVector;
	/** With each hit an emitter of the same actor starts particles there; the surface's normal times this is added to their velocity. */
	int32 HitStarts = INDEX_NONE, NumHitStarts = 0;
	FVector HitVelocityMin = FVector::ZeroVector, HitVelocityMax = FVector::ZeroVector;
	bool CanHit() const { return bCollides || CollisionPlanes.Num() > 0; }

	EBeamEnd BeamEnd = EBeamEnd::Velocity;
	FVector2D BeamDistanceRange = FVector2D::ZeroVector;
	struct FEndPoint
	{
		FName Actor;
		FVector Min = FVector::ZeroVector, Max = FVector::ZeroVector;
		float Weight = 0.f;
	};
	TArray<FEndPoint> BeamEndPoints;
	int32 LowFrequencyPoints = 3, HighFrequencyPoints = 10;
	FVector LowNoiseMin = FVector::ZeroVector, LowNoiseMax = FVector::ZeroVector;
	FVector HighNoiseMin = FVector::ZeroVector, HighNoiseMax = FVector::ZeroVector;
	float BeamTextureUScale = 1.f, BeamTextureVScale = 1.f;
	int32 RotatingSheets = 0;

	/**
	 * Trail: a ribbon through the last places of a particle (TrailLocation: that moves with the emitter too), of at most so many
	 * points, that one counted, each so far (cm) from the next, which are gone after so many seconds (0: they stay).
	 */
	ETrailShade TrailShade = ETrailShade::None;
	bool bTrailFollows = false;
	int32 TrailPoints = 30;
	float TrailStep = 4.f, TrailPointLife = 0.f;
	/** Two ribbons that cross at right angles, or one that twists up to so far (radians) towards the viewer. */
	bool bTrailCrossed = false;
	float TrailTwist = UE_HALF_PI;

	/** Mesh: drawn with the mesh's own materials and light, else like a sprite with the mesh's texture. */
	bool bUseMeshBlendMode = true;
	bool bUseParticleColor = false;
	bool bRenderTwoSided = false;
	/** A mesh that is drawn like a sprite hides what is drawn after it and lies behind it. */
	bool bZWrite = false;

	/** How an xEmitter differs: when particles start, where they fly and how they fade. */
	struct FXEmitter
	{
		/** mAttenFunc, and how a beam fades. */
		enum class EFade : uint8 { InOut, ExpInOut, SmoothStep, Pulse, Random, None, Ray };
		EFade Fade = EFade::InOut;
		float FadeA = 0.2f, FadeB = 1.f;
		/** ScaleGlow. */
		float Glow = 1.f;
		/** STY_Alpha: the fade is all of the alpha, the colour keeps its strength. */
		bool bFadeAlphaOnly = false;
		/** Of the ColorModifiers around the skin's texture. */
		FLinearColor SkinColor = FLinearColor::White;
		/** New particles all the time, how many per second, and the seconds it does so and pauses. */
		bool bRegen = true, bPaused = false;
		FVector2D Rate = FVector2D::ZeroVector, OnTime = FVector2D::ZeroVector, OffTime = FVector2D::ZeroVector;
		int32 StartParticles = 0;
		/** Seconds until a particle shows. */
		FVector2D Delay = FVector2D::ZeroVector;
		/** mSpawningType, as far as it is known: thrown forwards, outwards, or outwards in a ring about the actor's X axis. */
		enum class ESpawning : uint8 { Forward, Explode, Ring };
		ESpawning Spawning = ESpawning::Forward;
		/** mPosDev (cm): particles start on the surface of this ellipsoid; a bend of a bolt is so far off. */
		FVector PlaceSpread = FVector::ZeroVector;
		FVector2D Speed = FVector2D::ZeroVector;
		/** That share of the velocity of the one it belongs to comes on top (mOwnerVelocityFactor). */
		float OwnerSpeed = 0.f;
		FVector DirectionSpread = FVector::ZeroVector;
		FVector2D Mass = FVector2D::ZeroVector;
		/** A mesh stands like the actor, or turned at random: about the actor's X axis if it moves along with the actor. */
		bool bRandomTurn = false;
		/** A flat sprite that looks along the actor's X axis. */
		bool bDisc = false;
		/** Size per second. */
		float Growth = 0.f;
		/** Each particle has a colour between them. */
		FLinearColor ColorA = FLinearColor::White, ColorB = FLinearColor::White;
		/** mLifeColorMap from top to bottom, which is from the end of a life to its start. */
		TArray<FLinearColor> LifeColors;
		bool bTileAnimation = false;
		/** So far around its location and its particles it counts as seen (cm). */
		float Margin = 0.f;
		/** Lines and streams: size of the flare at the head (cm), and the seconds of its flight that a line is long. */
		float Flare = 0.f, Trail = 0.f;
		/** A bolt: size of the flares at its start and end (cm), how many of them lie one on the other, and how often it bends. */
		FVector2f Flares = FVector2f::ZeroVector;
		int32 NumFlares = 0, NumBends = 0;
		/** A beam: how long its pieces are (cm), and how many of the piece's sheets cross, which turn that often per second. */
		float Piece = 0.f, Turns = 0.f;
		int32 NumSheets = 0;
		/** For so many pieces it rather goes where the actor looks (0: it is straight). */
		float Bend = 0.f;
		/** It swings so far (cm), in so many waves per piece that move on so many per second, and with LockEnd not at its end. */
		float Swing = 0.f, Waves = 0.f, WaveSpeed = 0.f;
		bool bLockEnd = false;
		/** It is black where it begins. */
		bool bDarkStart = false;
		/** Pieces of a mesh: the size of the actor. */
		FVector PieceScale = FVector::OneVector;
	};
	TOptional<FXEmitter> Old;

	void Load(const FString& UE2Class, const TArray<FString>& Chain, const FArenaUE2Props& P);
	void LoadXEmitter(const FArenaUE2Props& P, const FString& Skin, float DrawScale);
	/** xEmitter.mSizeRange and mGrowthRate. */
	void SetOldSize(const FVector2D& Range, double Growth, double DrawScale);
	/** xEmitter.mRegenDist, mBendStrength, mWaveAmplitude, mWaveFrequency, mWaveShift and mWaveLockEnd of a beam. */
	void SetOldRay(double Piece, double Bend, double Swing, double Waves, double WaveSpeed, bool bLockEnd);

	float GetMeanLife() const { return FMath::Max(0.02f, float(LifetimeRange.X + LifetimeRange.Y) * 0.5f); }
	float GetLongestLife() const { return FMath::Max(0.02f, float(LifetimeRange.GetMax())); }
	/** How many particles it starts with per second, until it had MaxParticles (0: none at all). */
	float GetFirstRate() const { return bAutomaticInitialSpawning ? MaxParticles / GetMeanLife() : InitialParticlesPerSecond; }
};

/** One particle. Its places and directions are relative to the actor in ESpace::Relative, else in the world. */
struct FArenaParticle
{
	FVector Location = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;
	/** How it really moved last (cm per second), with VelocityScale and the way around its centre. */
	FVector Way = FVector::ZeroVector;
	/** Where it was drawn last (world). */
	TOptional<FVector3f> Drawn;
	FVector VelocityLoss = FVector::ZeroVector;
	FVector Acceleration = FVector::ZeroVector;
	/** Radians per second about each axis, and the point it circles. */
	FVector Revolution = FVector::ZeroVector, Center = FVector::ZeroVector;
	FVector StartSize = FVector(100.f);
	FLinearColor ColorMultiplier = FLinearColor::White;
	/** Seconds; negative before it shows. */
	float Age = 0.f;
	float Life = 1.f;
	/** Turns, at the start and per second. */
	FVector Spin = FVector::ZeroVector, SpinRate = FVector::ZeroVector;
	int32 Frame = 0;
	/** Beams: its end; with BeamActor relative to that actor. The noise at its points. */
	FVector BeamEnd = FVector::ZeroVector;
	FName BeamActor;
	TArray<FVector3f> BeamNoise;
	/** The points of a bolt, from its start (cm); W: 1 where a flare's strip shows too. */
	TArray<FVector4f> Bolt;
	/** The points of a ribbon, the oldest first (world): colour and size of the particle then, its age, and a random share. */
	struct FTrailPoint
	{
		FVector Location;
		FLinearColor Color;
		float Size, Born, Share;
	};
	TArray<FTrailPoint> Trail;
	/** Where the last point was laid, where the emitter was when the particle began, and the share the next point will have. */
	FVector TrailEnd = FVector::ZeroVector, TrailFrom = FVector::ZeroVector;
	float TrailShare = 1.f;
	/** Points of the ribbon were too old already: from now on it shows only with two of them behind the particle. */
	bool bTrailWorn = false;
	/** How many came before it. */
	int32 Birth = 0;
	/** The bone it started on. */
	int32 Bone = INDEX_NONE;
	bool bAlive = false;
	/** It came to rest on something, on which it keeps trembling. */
	bool bLies = false;
	/** Things hit so far, and with how many it is gone (0: never). */
	int32 Hits = 0, LastHit = 0;
	/** Nothing is in its way until this age, or it will hit something from HitFrom, which it reaches along HitWay, and stop at HitPlace. */
	float FreeUntil = 0.f;
	bool bWillHit = false;
	FVector HitFrom = FVector::ZeroVector, HitPlace = FVector::ZeroVector, HitNormal = FVector::ZeroVector, HitWay = FVector::ZeroVector;
};

/** The triangles of a mesh whose copies are drawn like particles. */
struct FArenaParticleMesh
{
	TArray<FVector3f> Positions;
	TArray<FVector2f> UVs;
	TArray<int32> Indices;
	/** 1 or -1: which way its triangles go round where one sees them from the front. */
	float Front = 1.f;
};

/** Draws one emitter's particles (or the light coronas with one texture): quads and ribbons that face the viewer. */
UCLASS()
class OPENUT2K4_API UArenaParticleComponent : public UPrimitiveComponent
{
	GENERATED_BODY()

public:
	UArenaParticleComponent();

	/**
	 * Up, Right: U is the direction it flies in, it turns to the viewer about that; Slanted: U is that direction too, but V is up
	 * in the picture, whatever U is; Fixed: U and V as they are.
	 */
	enum class EFacing : uint8 { Camera, Up, Right, Slanted, Fixed };

	/** A quad: Location +- U * Size.X +- V * Size.Y (world space). */
	struct FDrawParticle
	{
		FVector3f Location = FVector3f::ZeroVector;
		FVector3f U = FVector3f::ZeroVector, V = FVector3f::ZeroVector;
		FVector2f Size = FVector2f::ZeroVector;
		/** Radians, clockwise for the viewer (not for Fixed, and only V of Slanted). */
		float Angle = 0.f;
		EFacing Facing = EFacing::Camera;
		FColor Color = FColor::White;
		/** Texture coordinates at -U -V and at +U +V. */
		FVector4f UV = FVector4f(0.f, 1.f, 1.f, 0.f);
		/** The same of the frame that follows, which already shows with this share. */
		FVector4f NextUV = FVector4f(0.f, 1.f, 1.f, 0.f);
		float Next = 0.f;
		/** How far it came since the last frame; not set: it is new. */
		TOptional<FVector3f> Step = FVector3f::ZeroVector;
	};

	/** A beam. */
	struct FDrawRibbon
	{
		TArray<FVector3f, TInlineAllocator<12>> Points;
		float HalfWidth = 0.f;
		/** Bands that share the angle around the beam, the first one faces the viewer. */
		int32 Sheets = 1;
		FColor Color = FColor::White;
		FVector4f UV = FVector4f(0.f, 0.f, 1.f, 1.f);
	};

	/** Bands through points, each of which has a width and a colour of its own. */
	struct FDrawStrip
	{
		struct FPoint
		{
			FVector3f Location;
			float HalfWidth;
			FColor Color;
		};
		TArray<FPoint> Points;
		/** The directions in which the bands are wide. None: two bands, one as the picture is wide and one as it is high. */
		TArray<FVector3f, TInlineAllocator<4>> Sides;
		/** Texture coordinates of each piece: at its first point on the side away from Sides and towards it, and the same at its second one. */
		FVector2f UV[4];
		/** The last piece shows only this share of that. */
		float LastShare = 1.f;
	};

	/**
	 * The ribbon of a TrailEmitter, from the particle back to its oldest point: upright, and twisted by up to Twist (radians) the
	 * less the viewer looks along the normal it has when upright; or Crossed: a second one lies flat, and none of them twists.
	 */
	struct FDrawTrail
	{
		TArray<FDrawStrip::FPoint> Points;
		bool bCrossed = false;
		float Twist = UE_HALF_PI;
	};

	/** Copies of a mesh. */
	struct FDrawMesh
	{
		TSharedPtr<const FArenaParticleMesh> Mesh;
		TArray<FMatrix44f> Places;
		FColor Color = FColor::White;
		/** Its texture coordinates (u, v) become (u M0 + v M2 + M4, u M1 + v M3 + M5). */
		float Move[6] = { 1, 0, 0, 1, 0, 0 };
		bool bTwoSided = true;
	};

	void SetParticleMaterial(UMaterialInterface* InMaterial);
	/** An actor's skin, blended as its Style says; Gain: that much brighter. Before it is registered. False: there is no such texture. */
	bool SetSkin(const FString& TexturePath, int32 RenderStyle, float Gain = 1.f);
	/** What it covers. Center is its place among everything that blends (from far to near). */
	void SetWorldBounds(const FBox& Box, const FVector& Center);
	/** That place. */
	FVector GetMiddle() const { return WorldBounds.GetCenter(); }
	/** Its particles stay in the sky zone and are drawn as the sky. */
	void SetSky(const AArenaSkybox* InSky);
	/** Replace the particles to draw (game thread; pushed to the render thread). */
	void SetParticles(TArray<FDrawParticle>&& InParticles, TArray<FDrawRibbon>&& InRibbons = {}, TArray<FDrawStrip>&& InStrips = {}, TArray<FDrawMesh>&& InMeshes = {},
		TArray<FDrawTrail>&& InTrails = {});

	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	virtual void UpdateBounds() override;
	virtual FMatrix GetRenderMatrix() const override;
	virtual void GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials = false) const override;
	virtual UMaterialInterface* GetMaterial(int32 ElementIndex) const override { return Material; }
	virtual int32 GetNumMaterials() const override { return 1; }

	UPROPERTY(Transient) TObjectPtr<UMaterialInterface> Material;

private:
	FBox WorldBounds = FBox(ForceInit);
	TWeakObjectPtr<const AArenaSkybox> Sky;
};

/**
 * A UE2 actor with DrawType DT_Sprite: its Texture stands upright and faces the viewer, at full brightness whatever the actor's
 * glow is. As wide as the texture has columns x DrawScale x DrawScale3D.X, and as high as that x DrawScale3D.Y (not as it has rows).
 */
UCLASS()
class OPENUT2K4_API UArenaActorSpriteComponent : public UArenaParticleComponent
{
	GENERATED_BODY()

public:
	/** Before it is registered. RenderStyle: Actor.Style. False: there is no such texture. */
	bool SetSprite(const FString& TexturePath, int32 RenderStyle);
	/** Shows it there (world). */
	void Show(const FVector& Place, double DrawScale, const FVector& DrawScale3D = FVector::OneVector);

private:
	/** Half its width at DrawScale 1 (cm). */
	double Half = 0.0;
};

/** UE2 Emitter (and xEmitter). */
UCLASS()
class OPENUT2K4_API AArenaEmitter : public AActor, public IArenaUE2Actor
{
	GENERATED_BODY()

public:
	AArenaEmitter();

	UPROPERTY(VisibleAnywhere, Category = UE2) FName Tag;
	UPROPERTY(VisibleAnywhere, Category = UE2) bool bAutoReset = false;
	UPROPERTY(VisibleAnywhere, Category = UE2) FVector2D TimeTillResetRange = FVector2D::ZeroVector;
	FString UE2Name;

	/** Adds a ParticleEmitter (before BeginPlay). */
	void AddEmitter(const FArenaParticleParams& Params);
	int32 NumEmitters() const { return Emitters.Num(); }
	/** An emitter's parameters, for script that changes them while it plays (Net/UE2NetScriptVisuals.h). */
	FArenaParticleParams* GetEmitterParams(int32 Index) { return Emitters.IsValidIndex(Index) ? &Emitters[Index].P : nullptr; }
	/** All of them anew: they count for the particles to come, and what is not kept with a particle for those that fly already. */
	void ChangeEmitter(int32 Index, const FArenaParticleParams& Params);
	/** Script switches an emitter off or on while it plays (ParticleEmitter.Disabled). */
	void SetEmitterDisabled(int32 Index, bool bDisabled);
	/** ParticleEmitter.AllParticlesDead: nothing new starts, and none is left. Then it stands still until script says that this is not so. */
	bool IsEmitterDead(int32 Index) const { return Emitters.IsValidIndex(Index) && Emitters[Index].bFinished; }
	void WakeEmitter(int32 Index) { if (Emitters.IsValidIndex(Index)) { Emitters[Index].bFinished = false; } }
	bool HasMeshParticles() const { return MeshParticleComps.Num() > 0; }
	int32 NumLiveParticles() const;
	/** Its emitters' state in words (arena.UE2Emitters). */
	FString Describe(bool bParticles = false) const;

	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual FName GetUE2Tag() const override { return Tag; }
	/** Of all its emitters. */
	virtual void Trigger(AActor* Other, APawn* EventInstigator) override;
	virtual void ResetUE2() override;
	/** NetworkEmitter.TriggerCount and ResetCount as a server tells them: how often it was triggered since its last reset. */
	void SetNetCounts(int32 Triggers, int32 Resets);
	/** ParticleEmitter.Trigger and Reset: of one of its emitters ("Switches" at the top of ArenaEmitters.cpp). */
	void TriggerEmitter(int32 Index);
	void ResetEmitter(int32 Index);
	/** TrailEmitter.ResetTrail: what its particles have drawn so far is gone, they go on from where they are. */
	void ResetTrail(int32 Index);
	/** xEmitter.mStartParticles set at run time: that many more particles start now, as far as there is room for them. */
	void Burst(int32 Num);
	/** xEmitter.mRegenPause set at run time: no new particles for now. */
	void SetPaused(bool bPaused);
	/** Emitter.Kill: nothing new starts, and it goes with the last of its particles. */
	void Kill();
	/** Nothing of it is left, and nothing new starts. */
	bool IsDone() const;
	/** xEmitter.Skins(0) set at run time. */
	void SetSkin(const FString& Skin);
	/** xEmitter.mMeshNodes(0) set at run time. */
	void SetMesh(const FString& Mesh);
	/** Another texture for one of the emitters, by its UE2 path. */
	void SetTexture(int32 Index, const FString& Texture);
	/**
	 * It belongs to a gun (ArenaWeaponEffects): it runs after everything has moved, the camera too, so that it stays where it is on
	 * the gun. bInView: it is seen with the gun in first person, whatever the world has in its way.
	 */
	void SetOnGun(bool bInView);
	/** Of those in first person it is drawn before the gun and all that hangs on it: the one with the highest number (from 1) first. */
	void SetBeforeGun(int32 Number);
	/** A bone of that carries it, whose lights shine on its mesh particles too (UArenaBakedLightSubsystem::LightParticle). */
	void SetCarrier(const USceneComponent* InCarrier) { Carrier = InCarrier; }
	/** That mesh carries it, by a bone of its own or of what it holds: they are drawn one after the other (UArenaDrawOrder). */
	void SetDrawnWith(const UMeshComponent& Mesh);
	/** Both, for a bone of that mesh (which may hang on a bone itself). */
	void SetOnBone(const UMeshComponent& Mesh);
	/** It is drawn that many times farther from the eye and larger, which looks the same but lies behind what is nearer: the gun. */
	void SetDepth(const FVector& InEye, double Times) { Eye = InEye; Depth = Times; }
	/** From now on it does by chance what the other does, as long as both are told the same. */
	void RunLike(const AArenaEmitter& Other) { Rng = Other.Rng; }
	/** Everything that adds light is drawn that many times, one over the other. */
	void SetTimesDrawn(int32 Times) { TimesDrawn = Times; }
	/** xEmitter.mSpawnVecA set at run time (world): where a bolt or a beam ends. It waits for that (blockOnNet). */
	void SetEnd(const FVector& InEnd) { EndPlace = InEnd; }
	/** xEmitter.mRegenRange set at run time: particles per second. */
	void SetRate(double PerSecond);
	/** ParticleEmitter.SkeletalMeshActor: on whose bones the particles of one of its emitters start, if they do. */
	bool StartsOnBones(int32 Index) const { return Emitters.IsValidIndex(Index) && Emitters[Index].P.bOnBones; }
	void SetSkeleton(int32 Index, const USkeletalMeshComponent* Mesh) { if (Emitters.IsValidIndex(Index)) { Emitters[Index].Skeleton = Mesh; } }
	/** How fast the one it belongs to is (Actor.Owner), for those whose particles start with a share of that. */
	void SetOwnerVelocity(const FVector& Velocity) { OwnerVelocity = Velocity; }
	/** Emitter.SpawnParticle: so many new particles of each of its emitters now, or of one of them (ParticleEmitter.SpawnParticle). */
	void SpawnParticles(int32 Num, int32 Index = INDEX_NONE);
	/** The parts of its list whose particles are solid meshes now, and what all of them are drawn with (UArenaDrawOrder). */
	TArray<int32, TInlineAllocator<8>> GetSolidParts() const;
	/** With a particle material (M_ArenaParticle*), with a surface's (M_Imported*) that blends, or with a solid one. */
	enum class EDrawnAs : uint8 { Particle, Surface, Solid };
	void ForEachDrawn(TFunctionRef<void(int32 Part, UPrimitiveComponent& Comp, EDrawnAs As)> Do) const;
	/** Its place among all emitters, which are drawn from far to near. */
	const FVector& GetMiddle() const { return SeenMiddle; }
	/** UArenaDrawOrder::TakeSlots. */
	int32 GetFirstSlot() const { return FirstSlot; }
	/** What UE2 takes for its place: where its particles are, or its location while it has none. */
	FBox GetSeenBox() const;
	/** The box around its mesh particles in relative coordinates, in these: not valid if it has none. */
	FBox GetLocalMeshBox() const;
	/** It is drawn together with a mesh that carries it (SetDrawnWith), or in the sky. */
	bool IsDrawnElsewhere() const { return DrawnWith.IsValid() || Sky.IsValid() || bInView; }
	/** How far from its place (cm) a particle of its can get. */
	double GetReach() const;
	bool HasParticles() const;

	/** Actor.CullDistance (cm, 0 = none): farther away it is neither drawn nor simulated. */
	float CullDistance = 0.f;
	/** Actor.AmbientGlow of its mesh particles, which are lit whether the actor is bUnlit or not. */
	uint8 AmbientGlow = 0;

	/** Global quality: particle count scale and the distance beyond which emitters pause (arena.EmitterDistance). */
	static float GetMaxDistance();

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** The mesh of a mesh particle. */
	struct FMeshParticle
	{
		TWeakObjectPtr<UStaticMeshComponent> Comp;
		/** With a colour of its own: a material per slot, for the opaque and for the blended particle. */
		TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> Solid, Blended;
		/** Materials with constant colours, which are the particle's, and the parameters for them. */
		TArray<TPair<TWeakObjectPtr<UMaterialInstanceDynamic>, TArray<FName>>> Colored;
		bool bBlended = false;
		/** Something of it is solid now. */
		bool bSolid = false;
	};
	/**
	 * A part that several Emitters of a map have in common, because the editor copied them so. Each of them moves it on in every
	 * frame, a switch of one switches all, and it runs as long as one of them is in view.
	 */
	struct FSharedPart
	{
		TWeakObjectPtr<UWorld> World;
		TArray<TPair<TWeakObjectPtr<AArenaEmitter>, int32>> Owners;
		double LastSeen = 0.0;
	};
	struct FEmitterState
	{
		FArenaParticleParams P;
		TSharedPtr<FSharedPart> Shared;
		TArray<FArenaParticle> Particles;
		TObjectPtr<UArenaParticleComponent> Comp;
		TArray<FMeshParticle> Meshes;
		/** The mesh its particles start on (MeshSpawning): places (cm) and normals, and which one is next. */
		TSharedPtr<const TArray<TPair<FVector3f, FVector3f>>> MeshPoints;
		int32 NextMeshPoint = 0;
		/** On whose bones they start (bOnBones). */
		TWeakObjectPtr<const USkeletalMeshComponent> Skeleton;
		/** Where its bones were a moment ago (bFollowsBones). */
		TArray<FVector> BonePlaces;
		/** How many of its particles took their start from another emitter's. */
		uint32 Followed = 0;
		/** What is due of the next particle. */
		float SpawnAccum = 0.f;
		/** Seconds of the present step. */
		float Step = 0.f;
		/** xEmitter: particles that are to start now. */
		int32 Burst = 0;
		float Delay = 0.f;
		int32 Spawned = 0;
		/** It runs: it is not switched off, and there is something to draw. */
		bool bActive = true;
		/** What a Reset makes of its switch: how it was saved, until it runs for the first time; from then on it is on. */
		bool bOffAfterReset = false;
		/** SpawnOnTriggerRange: particles that are still to come. */
		int32 OnTrigger = 0;
		bool bDrawn = false;
		/** Some of the mesh particles in sight are solid. */
		bool bSolid = false;
		bool bFinished = false;
		bool bWarm = false;
		/** xEmitter: whether it pauses, and the seconds until that changes. */
		bool bPaused = false;
		float PauseTime = 0.f;
		/** Half the bounding box of the mesh of its particles (cm), and its farthest point from the mesh's origin. */
		FVector MeshExtent = FVector::ZeroVector;
		double MeshReach = 0.0;
		/** The longest edge of the mesh's box: so far it reaches to all sides of a particle of size 1, says UE2. */
		double MeshEdge = 0.0;
		/** xEmitter: the texture offset each material of its mesh has by itself, to which that of the tile is added. */
		TArray<FLinearColor> TileOffsets;
		/** A beam: where its four waves are and how far they moved on, how far its sheets have turned (all in turns). */
		double Phases[4] = {}, Wave = 0.0, Turn = 0.0;
		/** A beam that was born with mRegen: it has no end. */
		bool bEndless = false;
		/** The mesh a beam consists of, and whether its skin shows both sides. */
		TSharedPtr<const FArenaParticleMesh> Piece;
		bool bTwoSided = true;
		/** How the skin moves over a beam or a stream. */
		TArray<FArenaMaterialAnim::FStep> TextureSteps;
		/** Where its particles are (world). */
		FBox Now = FBox(ForceInit);
	};
	TArray<FEmitterState> Emitters;
	/** Emitter.Skins: replace the materials of mesh particles. */
	TArray<FString> Skins;
	UPROPERTY() TArray<TObjectPtr<UArenaParticleComponent>> ParticleComps;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> MeshParticleComps;
	/** (keeps FMeshParticle's materials) */
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> MeshMaterials;
	float ResetTimer = -1.f;
	/** SetNetCounts. */
	int32 NetTriggers = 0, NetResets = INDEX_NONE;
	/** Actor.bHidden of the map: nobody ever sees it. */
	bool bUnseen = false;
	/** It belongs to the map: it stands still when nobody has seen it for a while. What appears in the game always goes on. */
	bool bPlaced = false;
	/** When somebody saw it last, or it began (world seconds). */
	double LastSeen = 0.0;
	TWeakObjectPtr<const AArenaSkybox> Sky;
	bool bFar = false;
	/** SetOnGun in first person, SetDepth and SetTimesDrawn. */
	bool bInView = false;
	FVector Eye = FVector::ZeroVector;
	double Depth = 1.0;
	int32 TimesDrawn = 1;
	TWeakObjectPtr<const USceneComponent> Carrier;
	TWeakObjectPtr<const UMeshComponent> DrawnWith;
	/** SetEnd. */
	TOptional<FVector> EndPlace;
	/** The way it made in the part of the frame that is simulated, on which its new particles start. */
	FVector WayFrom = FVector::ZeroVector, WayTo = FVector::ZeroVector;
	/** Its place in the last frame, and when that was (world seconds). */
	FVector LastPlace = FVector::ZeroVector;
	double LastTick = -1.0;
	/** Where the one of Num new particles starts. */
	FVector GetPlaceOnWay(int32 Index, int32 Num) const { return FMath::Lerp(WayFrom, WayTo, double(Index + 1) / Num); }
	/** All particles are in solid space: UE2 does not draw them (the emitter's own place does not matter). */
	bool bInSolid = false;
	/** The emitter's place when that was found. */
	FVector SolidPlace = FVector::ZeroVector;
	/** GetMiddle. */
	FVector SeenMiddle = FVector::ZeroVector;
	/** How the parts of its list are sorted: they have one place, and the later ones are drawn over the ones before. */
	float GetSortOffset(const FEmitterState& E) const;
	int32 FirstSlot = 0;
	int32 GetMeshPriority() const;
	void SetInSolid(bool bNowInSolid);
	/** This part belongs to all the Emitters of the map that name the object of that path. */
	void Share(int32 Index, const FString& Path);
	/** Do(owner, index) for all owners of a part. */
	void ForEachOwner(int32 Index, TFunctionRef<void(AArenaEmitter&, int32)> Do);
	void SetSeen(double Time);
	FRandomStream Rng;

	FVector OwnerVelocity = FVector::ZeroVector;

	/** What pulls an xEmitter's particle of mass 1. */
	FVector GetOldGravity() const;
	/** Place: where the emitter was then. */
	void SpawnParticle(FEmitterState& E, FArenaParticle& Pt, float Age, const FVector& Place);
	/** Moves it by the last Way seconds of its age, and lets the air slow it down for Air seconds. */
	void MoveParticle(const FEmitterState& E, FArenaParticle& Pt, float Way, float Air) const;
	/** Whether something was in its way from Before in the last DeltaSeconds: it bounces off, and may be gone (false). */
	bool Collide(FEmitterState& E, FArenaParticle& Pt, const FVector& Before, float DeltaSeconds);
	/** Looks what is in its way next. */
	void LookAhead(const FEmitterState& E, FArenaParticle& Pt, const FVector& From, float DeltaSeconds) const;
	void Simulate(FEmitterState& E, float DeltaSeconds);
	/** Where a bone counts as being (bOnBones): of the emitter's own frame, or in the world if the body is limp. */
	FVector GetBonePlace(const FEmitterState& E, const USkeletalMeshComponent& Mesh, int32 Bone) const;
	void FollowBones(FEmitterState& E) const;
	void SimulateOld(FEmitterState& E, float DeltaSeconds);
	/** Lays the points of a bolt. */
	void MakeBolt(const FArenaParticleParams& P, FArenaParticle& Pt);
	void DrawBolt(const FArenaParticleParams& P, const FArenaParticle& Pt, const FColor& Color, TArray<UArenaParticleComponent::FDrawParticle>& Quads, FBox& Bounds) const;
	void DrawStream(const FEmitterState& E, TArray<UArenaParticleComponent::FDrawStrip>& Strips, TArray<UArenaParticleComponent::FDrawParticle>& Quads, FBox& Bounds) const;
	void DrawRay(const FEmitterState& E, TArray<UArenaParticleComponent::FDrawStrip>& Strips, TArray<UArenaParticleComponent::FDrawMesh>& Meshes, FBox& Bounds) const;
	/** Where a ribbon's particle is, with the emitter at Place. */
	FVector GetTrailHead(const FEmitterState& E, const FArenaParticle& Pt, const FVector& Place) const;
	/** Lays the points that are due, and takes away the old ones. False: nothing of it is left to see, nor will there be. */
	void BeginTrail(const FEmitterState& E, FArenaParticle& Pt, const FVector& Place);
	bool LayTrail(const FEmitterState& E, FArenaParticle& Pt);
	void DrawTrail(const FEmitterState& E, const FArenaParticle& Pt, TArray<UArenaParticleComponent::FDrawTrail>& Trails, FBox& Bounds) const;
	/** Draws the particles of a sprite emitter with its texture. */
	bool SetSpriteMaterial(FEmitterState& E);
	void BuildMeshes(FEmitterState& E);
	/** Others take from its particles or start where they hit something: it matters, though nothing of it may be seen (it has no texture). */
	bool IsFollowed(const FEmitterState& E) const;
	static void SetMeshSize(FEmitterState& E, const class UStaticMesh& Mesh);
	/** Skins of the mesh's material slots. */
	TMap<int32, FString> GetSlotSkins(const FEmitterState& E) const;
	/** Gives an xEmitter's mesh its skins, each with a light of its own. */
	void SetOldMeshMaterials(FEmitterState& E, FMeshParticle& M);
	void Draw(FEmitterState& E);
	void DrawMeshes(FEmitterState& E);
	void Hide(FEmitterState& E);
	void ResetEmitter(FEmitterState& E);
	void TriggerOwn(int32 Index);
	void ResetOwn(int32 Index);
};

/** UE2 AmbientSound (and AmbientSound on other actors). */
UCLASS()
class OPENUT2K4_API AArenaAmbientSound : public AActor, public IArenaUE2Actor
{
	GENERATED_BODY()

public:
	AArenaAmbientSound();

	UPROPERTY(VisibleAnywhere) TObjectPtr<UAudioComponent> Audio;
	UPROPERTY(VisibleAnywhere, Category = UE2) TObjectPtr<USoundBase> AmbientSound;
	/** UE2 units: audible radius = 25 * (SoundRadius + 1) UE2 units. */
	UPROPERTY(VisibleAnywhere, Category = UE2) float SoundRadius = 64.f;
	/** 0..255 (ArenaSounds::LoopVolume). */
	UPROPERTY(VisibleAnywhere, Category = UE2) uint8 SoundVolume = 128;
	/** 64 = normal pitch. */
	UPROPERTY(VisibleAnywhere, Category = UE2) uint8 SoundPitch = 64;
	UPROPERTY(VisibleAnywhere, Category = UE2) FName Tag;

	/** Configure and start (Sound may be null: nothing plays). */
	void Setup(USoundBase* Sound, float InRadius, uint8 InVolume, uint8 InPitch, float Gain = 1.f);
	using FHum = ArenaSounds::FHum;
	/** What an actor hums from now on, where that component is. Hum: the sound it has, or gets. */
	static void Play(TWeakObjectPtr<AArenaAmbientSound>& Hum, USceneComponent& At, const FHum& Now);
	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual FName GetUE2Tag() const override { return Tag; }
	/** A wall that comes between it and the listener, and the end of what it is attached to. */
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	FHum Playing;
	bool bHum = false;
	/** It is heard in the middle, as loud as it can be: it is that of the one we look through (ArenaSounds.h). */
	bool bOurs = false;
	bool IsOurs() const;
	/** What is between it and the listener, and where it is itself (ArenaSounds.h). */
	bool bBehindWall = false;
	bool bInGround = false;
	/** ONSWeapon.AmbientSoundScaling. */
	float Scaling = 1.f;
	/** Until then (UWorld::GetAudioTimeSeconds) ArenaSounds knows how far it has run. */
	double LoopTime = 0.0;

	void UpdateLoudness();
	void RunLoop();
	/** Lets it be heard from now on, from where in its sample it is. */
	void Begin();
};
