#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ArenaWorldZones.h"
#include "ArenaWeather.generated.h"

class FJsonObject;
class UArenaParticleComponent;

/**
 * The rain and snow of UT2004's maps (xWeatherEffect). Everything here was measured in UT2004, whose scripts can read the particles:
 *
 * There are always numParticles of them, in a box (Position) around a place near the viewer. That place is 300 units from the eye in
 * the direction in which the eye has moved since the last time the weather was drawn. While the sky is in view that was for the
 * eye of the sky zone, so it is the direction from there; without the sky it is the viewer's own way, and the eye itself if they stand still.
 * A particle flies with spawnVel x its Speed for its Life, then it starts again, and also as soon as it is farther from the eye than
 * maxPclEyeDist: so all of them are in sight. Rain keeps its velocity; of snow and dust X and Y change by
 * up to 20 units/s each, with a chance of deviation in every picture, and what is above 40 after that is multiplied by 0.75.
 * Walls do not stop them. The volumes with the Tag of the weather do: a particle ends where its way enters one, and one that starts
 * inside is not seen at all.
 *
 * Snow and dust are squares that stand on a corner, as far from the middle to the corners as Size; rain is as wide to both sides and reaches
 * to where it is 0.03 s later. They show one of numCols x numRows pictures. Colour: 2 x texture x min(1, ScaleGlow x min(1, L)), where L is
 * (1 - (distance / maxPclEyeDist)^2) x max(1, Size / 2) x a share that rises from 0 at the start to 1 at 5 % of life left, and falls to 0
 * from there.
 */
UCLASS()
class OPENUT2K4_API UArenaWeatherSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Starts the weather of a converted map (its map.json). Sky: the triangles of its sky surfaces. */
	void Begin(const TSharedPtr<FJsonObject>& Map, TArray<FVector>&& Sky);

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	struct FParticle
	{
		FVector Location = FVector::ZeroVector;
		FVector Velocity = FVector::ZeroVector;
		/** 1 at the start, 0 at the end. */
		float Life = 0.f;
		float PerSecond = 1.f;
		float Size = 0.f;
		/** It ends when Life is less than this. */
		float HitLife = 0.f;
		int32 Frame = 0;
	};
	/** An xWeatherEffect. Centimetres. */
	struct FWeather
	{
		FString Name;
		bool bRain = false;
		double MaxDistance = 0.0, Deviation = 0.0;
		float Glow = 1.f;
		int32 Columns = 1, Rows = 1;
		FVector Direction = FVector::DownVector;
		FVector From = FVector::ZeroVector, To = FVector::ZeroVector;
		FVector2D Speed = FVector2D::ZeroVector, Life = FVector2D::ZeroVector, Size = FVector2D::ZeroVector;
		TArray<FArenaBrushShape> Blockers;
		TArray<FParticle> Particles;
	};
	void Start(const FWeather& Weather, FParticle& Particle, const FVector& Middle) const;
	bool IsSkyInView(const FMatrix& ToScreen, const FVector& Eye);

	TArray<FWeather> Weathers;
	/** One for each of Weathers. */
	UPROPERTY() TArray<TObjectPtr<UArenaParticleComponent>> Sheets;
	/** Corners of triangles. */
	TArray<FVector> SkySurfaces;
	/** When a line from the eye last came through to one, and where. */
	double SkySeen = -1.0;
	FVector SkySpot = FVector::ZeroVector;
	TOptional<FVector> SkyEye;
	TOptional<FVector> LastEye;
};
