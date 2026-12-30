#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaZoneFog.generated.h"

class UExponentialHeightFogComponent;

/**
 * UE2 zone distance fog (ZoneInfo bDistanceFog / DistanceFogStart / DistanceFogEnd / DistanceFogColor), per camera
 * zone like UE2: the level's exponential height fog takes the fog of the zone the camera is in (AArenaZoneInfo via
 * UArenaWorldZoneSubsystem::GetZoneAt) and goes back to the level's own fog in zones without distance fog.
 *
 * UE2's linear fog (clear at Start, fully fog coloured at End) becomes uniform exponential fog (no height falloff)
 * from Start, about as opaque as the linear fog half way (80% at End). The colour is the zone's sRGB colour as emissive inscattering.
 * Zone changes blend over ZoneFogBlendTime. While the camera's physics volume has its own fog (water, lava;
 * UArenaWorldZoneSubsystem::IsViewFogActive) that takes over and this waits.
 * The 3D sky box keeps its own look (AArenaSkybox sets FogCutoffDistance). A level shown with its baked light
 * (UArenaBakedLightSubsystem) has UE2's own fog instead: linear, calculated in the materials, the sky box with its zone's.
 * It changes from zone to zone as measured in UT2004 (TickBaked). Test hooks (non-shipping): -ZoneFogReport logs every
 * zone change with the applied values, -NoZoneFog turns it off.
 */
UCLASS()
class OPENUT2K4_API UArenaZoneFogSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** LevelInfo's distance fog (its "properties"), used in zones without a ZoneInfo actor. */
	void SetLevelFog(const TSharedPtr<class FJsonObject>& Props);
	bool HasLevelFog() const { return bLevelFog; }
	/** Its LevelInfo.DistanceFogEnd (cm), whether it has fog or not. */
	float GetLevelFogEnd() const { return LevelFogEnd; }

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	void TickBaked(class UArenaBakedLightSubsystem& Baked, float DeltaTime);
	/** UE2 distance fog (cm); Color: gamma values, A 0: clear air. */
	struct FUE2Fog
	{
		FLinearColor Color = FLinearColor(0.f, 0.f, 0.f, 0.f);
		float Start = 0.f, End = 1.f;
		bool operator==(const FUE2Fog&) const = default;
		static FUE2Fog Between(const FUE2Fog& From, const FUE2Fog& To, float Share);
	};
	/** The fog shown, that of the zone the view is in and that of the last zone whose fog was reached in full. */
	FUE2Fog BakedFog, BakedGoal, BakedReached;
	TWeakObjectPtr<const class AArenaZoneInfo> BakedZone;
	/** Seconds in this zone. */
	float BakedClock = 0.f;
	bool bBakedStarted = false, bBakedShown = false;
	TWeakObjectPtr<UExponentialHeightFogComponent> FogComp;
	/** The level's own fog, restored in zones without distance fog. */
	float BaseDensity = 0.f, BaseFalloff = 0.f, BaseStart = 0.f, BaseMaxOpacity = 1.f;
	FLinearColor BaseColor = FLinearColor::Black;
	FLinearColor BaseDirectional = FLinearColor::Black;
	FLinearColor BaseSkyAmbient = FLinearColor::White;
	bool bHaveBase = false;
	/** Fog of the zone the camera was last in with distance fog. */
	float ZoneStart = 0.f, ZoneEnd = 0.f;
	FLinearColor ZoneColor = FLinearColor::Black;
	/** 0 = level fog, 1 = zone fog. */
	float Weight = 0.f;
	bool bWritten = false;
	bool bAnyFogZone = false;
	float NextZoneCheck = 0.f;
	TWeakObjectPtr<class AArenaZoneInfo> LastZone;
	/** LevelInfo distance fog (UE2 units converted to cm). */
	bool bLevelFog = false;
	float LevelFogStart = 6000.f, LevelFogEnd = 16000.f, LevelFogBlendTime = 1.f;
	FColor LevelFogColor = FColor(128, 128, 128);
};
