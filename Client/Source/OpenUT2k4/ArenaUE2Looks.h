#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class UMeshComponent;
struct FArenaUE2Props;

/** A UE2 actor as a light: Actor.LightType, LightEffect, LightHue ... (UArenaBakedLightSubsystem draws it). */
struct FArenaUE2Light
{
	/** ELightType, without the ones that need a palette. */
	enum class EType : uint8 { None, Steady, Pulse, Blink, Flicker, Strobe, SubtlePulse, FadeOut };
	/** Point: LE_None and all that look the same; Quadratic: LE_QuadraticNonIncidence. */
	enum class EEffect : uint8 { Point, Quadratic, Spot, Sun };

	EType Type = EType::None;
	EEffect Effect = EEffect::Point;
	float Hue = 0.f;
	float Saturation = 0.f;
	float Brightness = 0.f;
	/** LightRadius: the light reaches 25 * (Radius + 1) units. */
	float Radius = 0.f;
	/** LightCone of a spotlight. */
	float Cone = 128.f;
	float Period = 0.f;
	float Phase = 0.f;
	/** Seconds it shines (0: as long as its actor exists) and, for FadeOut, the LifeSpan of its class. */
	float Life = 0.f;
	float FadeSpan = 0.f;
	/** Its share of the brightness over time (seconds, share), for effects whose particles dim it. */
	TConstArrayView<FVector2f> Course;

	static EType ParseType(const FString& Name);
	static EEffect ParseEffect(const FString& Name);
	/** Values of ELightType and ELightEffect. */
	static EType ParseType(int32 Value);
	static EEffect ParseEffect(int32 Value);
	/** Share of the brightness at a time (seconds of the level, and since the light started). */
	float GetShare(double Time, double Age) const;
};

/** How UE2 lights the meshes of an actor. */
struct FArenaActorLook
{
	/** AmbientGlow: 128 lights the mesh fully, 255 pulses. */
	uint8 Glow = 0;
	bool bUnlit = false;
	uint8 MaxLights = 4;
	/** bUseDynamicLights: rockets, flags ... shine on it. */
	bool bDynamicLights = false;
	/** bAcceptsProjectors. */
	bool bProjectors = true;
	/** bSpecialLit: only bSpecialLit lights shine on it. */
	bool bSpecialLit = false;
	/**
	 * bLightingVisibility: walls keep the level's lamps and suns from it. Without that only the lists of the BSP tree's leaves
	 * count (UArenaWorldZoneSubsystem::GetLightsIn), which are generous.
	 */
	bool bLineChecks = true;
	/** bDramaticLighting: players, and what drives and flies by Karma (not turrets, stationary guns, Assault's own vehicles). */
	bool bDramatic = false;
	/**
	 * Water, cloth and mesh particles in relative coordinates: the centre and the size (cm) of what is seen in its own space,
	 * unscaled. UE2 takes them as if they were places in the world when it calculates the strength of a lamp. A size of 0: no such mesh.
	 */
	FVector LocalCentre = FVector::ZeroVector;
	float LocalSize = 0.f;
	/** The light of its zone (water and cloth get none). */
	bool bZoneLight = true;

	/** Share of the full light AmbientGlow adds at a time (seconds of the level). */
	float GetGlow(double Time) const;
};

/** The shadow and the headlights of a UE2 vehicle class (Vehicle.Shadow..., ONSVehicle.Headlight...; UE2 units). */
struct FArenaVehicleLook
{
	bool bShadow = true;
	/** ShadowMaxTraceDist, ShadowCullDistance. */
	double ShadowRange = 350.0;
	double ShadowCullDistance = 1500.0;
	/** Coronas: places on the vehicle, texture, HeadlightCoronaMaxSize. */
	TArray<FVector> Headlights;
	FString HeadlightTexture;
	double HeadlightSize = 0.0;
	/** Flares at the back while it brakes or reverses (ONSWheeledCraft.BrakeLight...). */
	TArray<FVector> BrakeLights;
	FString BrakeTexture;
	/** The light on the road, a projector. */
	FString BeamTexture;
	FVector BeamOffset = FVector::ZeroVector;
	FRotator BeamRotation = FRotator::ZeroRotator;
	double BeamScale = 0.0;
};

/** What the driver of a vehicle does as far as it shows. */
struct FArenaVehicleState
{
	/** Vehicle.bDriving: its headlights are on. */
	bool bDriven = false;
	/** 0 red, 1 blue. */
	int32 Team = 0;
	bool bBrakes = false, bReverses = false;
};

/** What the UE2 classes our actors stand for look like and which of them are lights (values of the UT2004 scripts). */
namespace ArenaUE2Looks
{
	FArenaActorLook LookOf(const AActor& Actor, int32 Part = 0);
	/** How many actors it is in UE2, each lit on its own (the gun, the base and the swivel of an assault turret), and which one a mesh belongs to. */
	int32 GetNumParts(const AActor& Actor);
	int32 GetPartOf(const AActor& Actor, const UPrimitiveComponent& Comp);
	/** The same for a map actor, from its map.json record. */
	FArenaActorLook LookOfRecord(const TSharedPtr<FJsonObject>& Record);
	/** The actor's class can be a light: ask LightOf while it exists (teams, carried flags). */
	bool CanBeLight(const AActor& Actor);
	/** What the properties of a class say of its light (type None unless it is a bDynamicLight). */
	FArenaUE2Light ReadLight(const FArenaUE2Props& P);
	bool LightOf(const AActor& Actor, FArenaUE2Light& Out);
	/** Where that light shines from. */
	FVector LightPlaceOf(const AActor& Actor);
	/** The light of a Bombing Run goal (xBombDelivery.SetTeamColors). */
	FArenaUE2Light GoalLight(int32 Team);
	/** Null for what is no vehicle. */
	const FArenaVehicleLook* VehicleLookOf(const AActor& Actor, FArenaVehicleState& OutState);
	/** The vehicles in a world. */
	void ForEachVehicle(UWorld* World, TFunctionRef<void(const AActor&)> Visit);
	/** LevelInfo.bUseHeadlights of a converted map. */
	bool HasHeadlights(const TSharedPtr<FJsonObject>& Map);
	/** LevelInfo.DustColor, WaterDustColor: they stay what they are where the map does not have them. */
	void ReadDustColors(const TSharedPtr<FJsonObject>& Map, FColor& OutDust, FColor& OutWater);
	/** The body of a vehicle, without its guns: the mesh of the vehicle actor itself. */
	const UMeshComponent* VehicleBodyOf(const AActor& Actor);
	/** Where UE2 has the vehicle's Location and Rotation: the origin of its mesh, unscaled. */
	FTransform VehicleFrameOf(const AActor& Actor);
	/** The light of an ArenaArtFX effect ("Explosion.FlakShell", "Muzzle.Shock"). */
	bool LightsOfEffect(const FString& Effect, TArray<FArenaUE2Light, TInlineAllocator<2>>& Out);
}
