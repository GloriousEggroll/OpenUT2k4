#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaMovingMesh.h"
#include "ArenaUE2Looks.h"
#include "ArenaUE2World.h"
#include "ArenaFluid.generated.h"

/** The waves of a UE2 water surface: a grid of points that pull at each other. In UE2 units, from the first corner of the grid. */
struct FArenaFluidGrid
{
	int32 Columns = 2, Rows = 2;
	/** Every other row is half a point further, and a point has six neighbours instead of four. */
	bool bHexagonal = true;
	float Spacing = 24.f;
	float Speed = 170.f;
	float Damping = 0.5f;
	/** Seconds of a step. */
	float Time = 0.02f;

	/** Clamped: a bit for each point that does not move. */
	void Reset(const TArray<uint32>& Clamped);
	void Step();
	/** Pushes the points around a place (with a radius of 0 the nearest one) for the time of a step. */
	void Poke(const FVector2f& Place, float Strength, float Radius);
	/** One point, by its number (Column, Row) inside of the rim. */
	void PokePoint(int32 Column, int32 Row, float Strength);

	float RowSpacing() const { return bHexagonal ? Spacing * 0.8660254f : Spacing; }
	FVector2f Size() const { return FVector2f((Columns - 1) * Spacing, (Rows - 1) * RowSpacing()); }
	/** What UE2 draws: the state before the newest one. */
	const TArray<float>& Drawn() const { return Heights[1 - Newest]; }

private:
	TArray<float> Heights[2];
	int32 Newest = 0;
	TArray<int32> Fixed;
	TBitArray<> IsFixed;
};

/** Draws a grid. */
UCLASS()
class OPENUT2K4_API UArenaFluidComponent : public UArenaMovingMeshComponent
{
	GENERATED_BODY()

public:
	FArenaFluidGrid Grid;
	/** FluidHeightScale. */
	float HeightScale = 1.f;
	/** The normals inside of the rim point down. */
	bool bLitFromBelow = false;
	/** Texture coordinates: tiles, offset. */
	FVector4f Tiles = FVector4f(1.f, 1.f, 0.f, 0.f);

	virtual FVertices MakeVertices() const override;
	virtual void GetShape(TArray<uint32>& OutIndices, TArray<FVector2f>& OutUVs) const override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
};

/** UE2's FluidSurfaceInfo: a water surface with waves. The laws are in the .cpp. */
UCLASS(NotPlaceable)
class OPENUT2K4_API AArenaFluid : public AActor, public IArenaUE2Actor
{
	GENERATED_BODY()

public:
	AArenaFluid();
	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual FName GetUE2Tag() const override { return Tag; }
	virtual void Tick(float DeltaTime) override;

	/** A FluidSurfaceOscillator: pushes at a place in the world (radius in cm, phase as a share of its period). */
	struct FOscillator
	{
		FVector Place = FVector::ZeroVector;
		float Strength = 0.f, Radius = 0.f, Frequency = 1.f, Phase = 0.f;
	};
	void AddOscillator(const FOscillator& Oscillator);
	/** UE2's function of that name: a push at a place in the world. Radius in cm. */
	void Pling(const FVector& Place, float Strength, float Radius);
	/** Seconds its waves have moved. */
	double GetClock() const { return Clock; }
	/** How it is lit. */
	const FArenaActorLook& GetLook() const { return Look; }

	UPROPERTY() TObjectPtr<UArenaFluidComponent> Surface;

protected:
	virtual void BeginPlay() override;

private:
	void Step();
	/** Pushes it where players and projectiles come in. */
	void Touch();

	FName Tag;
	FArenaActorLook Look;
	TArray<FOscillator> Oscillators;
	float TimeScale = 1.f;
	float NoiseFrequency = 0.f;
	FVector2f NoiseStrength = FVector2f::ZeroVector;
	float WarmUpTime = 0.f;
	float ShootStrength = 0.f;
	bool bTouches = false;
	/** PHYS_Rotating: degrees per second, and how far it has turned. */
	FRotator Turning = FRotator::ZeroRotator, Turned = FRotator::ZeroRotator, Start = FRotator::ZeroRotator;
	double Clock = 0.0;
	float Rollover = 0.f;
	TArray<TWeakObjectPtr<const AActor>> Touching;
};

/** UE2's FluidSurfaceOscillator. */
UCLASS(NotPlaceable)
class OPENUT2K4_API AArenaFluidOscillator : public AActor, public IArenaUE2Actor
{
	GENERATED_BODY()

public:
	virtual void InitFromUE2(const FArenaUE2ActorDesc& Desc) override;
	virtual void PostInitUE2() override;

private:
	FString FluidInfo;
	AArenaFluid::FOscillator Oscillator;
};
