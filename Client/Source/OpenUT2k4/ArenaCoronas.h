#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaMover.h"
#include "ArenaCoronas.generated.h"

class FJsonObject;
class UArenaParticleComponent;

/**
 * The coronas of UT2004 (bCorona, of lights, but also of other actors like emitters): the actor's Skins[0], tinted with its
 * light's hue and saturation, on a square that faces the camera and has the same size on screen from everywhere, within the
 * MinCoronaSize and MaxCoronaSize that lights have. It fades in while nothing stands between the camera and the light and out
 * again behind something (an item lying there counts with its whole collision cylinder), is only there as long as the light itself is on screen and within its radius (0: from anywhere),
 * and lies over the picture without a depth test. DrawScale3D scales it too (X its width, Y its height, before the limits); as
 * soon as these two differ it no longer faces the camera but lies flat in the X-Y plane of its light, darker the more one looks
 * along that plane:
 * sqrt(1 - sin(angle between the view direction and the light's Z axis)). Sizes, times and blending were measured in UT2004.
 *
 * Vehicles have some of their own: headlights while somebody drives them, and brake lights (ONSHeadlightCorona,
 * ONSBrakelightCorona).
 */
UCLASS()
class OPENUT2K4_API UArenaCoronaSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Shows the coronas of a converted map's lights (its map.json). */
	void Begin(const TSharedPtr<FJsonObject>& Map);

	/** Light.bCorona of those with a tag. */
	void Switch(FName Tag, bool bOn);

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	struct FCorona
	{
		FVector Location = FVector::ZeroVector;
		FColor Color = FColor::White;
		/** Half the width (X) and height (Y) per centimetre of distance at a field of view of 90 degrees, and their limits. */
		FVector2D Scale = FVector2D::ZeroVector;
		double Min = 0.0, Max = 0.0;
		/** One that lies flat: how it is turned. */
		TOptional<FQuat> Plate;
		/** Visible from closer than this. */
		double Range = 0.0;
		/** Clockwise turn in radians: at the light, and per centimetre of distance. */
		double Angle = 0.0, Spin = 0.0;
		/** bDirectionalCorona: smaller from the side, nothing from behind. */
		FVector Direction = FVector::ZeroVector;
		int32 Sheet = 0;
		/** One of a vehicle: its place there, and whether it is a brake light. */
		TWeakObjectPtr<const AActor> Vehicle;
		FVector Offset = FVector::ZeroVector;
		bool bBrake = false, bOff = false;
		FName Tag;
		/** One that rides on a mover. */
		FArenaMoverRide Ride;
		/** 0 hidden .. 1. */
		float Fade = 0.f;
		bool bClear = false;
		double NextTrace = 0.0;
	};
	/** The component that draws a texture, or INDEX_NONE. */
	int32 GetSheet(const FString& Texture);
	/** Adds and moves the lights of vehicles. */
	void UpdateVehicles();

	TArray<FCorona> Coronas;
	/** Where the next frame goes on looking for what hides them. */
	int32 NextCorona = 0;
	TSet<TWeakObjectPtr<const AActor>> Vehicles;
	bool bHeadlights = true;
	TMap<FString, int32> SheetOf;
	UPROPERTY() TObjectPtr<AActor> Holder;
	/** One component per texture. */
	UPROPERTY() TArray<TObjectPtr<UArenaParticleComponent>> Sheets;
	/** Sheets that show something. */
	TBitArray<> Used;
};
