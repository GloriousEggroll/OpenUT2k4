#pragma once

#include "CoreMinimal.h"
#include "../ArenaVehicleDrive.h"
#include "GameFramework/Actor.h"
#include "ArenaScriptHull.generated.h"

class UBoxComponent;
class UPoseableMeshComponent;
class UPrimitiveComponent;
struct FUSObject;

/**
 * What an actor of the script game server that moves by Karma (a vehicle, its wreck, a crate) is in our physics: boxes that move by the numbers of
 * its class (ArenaKarmaHull.h), and the parts that shots and players meet. It decides nothing; nobody sees it. Its origin is that of the actor's mesh.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AArenaScriptHull : public AActor
{
	GENERATED_BODY()

public:
	AArenaScriptHull();

	/** As the actor is now. False: it has no shape that we know. */
	bool Make(const FUSObject& Actor);
	/** The numbers of its class, or what script has made of them since. */
	void ReadNumbers(const FUSObject& Actor);
	/** Puts it there (UT2004's units). It keeps its speed. */
	void Put(const FVector& Origin, const FQuat& Turn);
	FVector GetOrigin() const;
	FQuat GetTurn() const;
	/** Speed of its middle and its spin, as Karma counts both. */
	FVector GetKarmaVelocity() const;
	FVector GetKarmaSpin() const;
	void SetKarmaVelocity(const FVector& Velocity, const FVector& Spin);
	bool IsAwake() const;
	void Wake();
	void Rest();
	TArray<UPrimitiveComponent*> GetParts() const;

	UPROPERTY() TObjectPtr<UBoxComponent> Body;

	/** What it has run into since the last look, in UT2004's units. */
	struct FImpact
	{
		TWeakObjectPtr<AActor> Other;
		FVector Place = FVector::ZeroVector, Velocity = FVector::ZeroVector, Normal = FVector::UpVector;
	};
	TArray<FImpact> Impacts;
	FArenaVehicleRules Rules;
	ArenaKarma::FVehicle Solver;
	FVector MeshOffset = FVector::ZeroVector;
	/** It is what is left of a vehicle, or no vehicle at all: nothing drives it. */
	bool bLoose = false;
	bool bAsleep = true;
	double StillFor = 0.0;
	/** Its velocity at the beginning of the last frame. */
	FVector WentAt = FVector::ZeroVector;
	FVector LastVelocity = FVector::ZeroVector, LastSpin = FVector::ZeroVector;
	/** The boxes that it moves with, in the frame of Body. */
	TArray<FBox> Hull;

private:
	UFUNCTION() void OnHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

	UPROPERTY() TObjectPtr<UPoseableMeshComponent> Shape;
	UPROPERTY() TArray<TObjectPtr<UBoxComponent>> HitBoxes;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> Solid;
	TArray<ArenaKarma::V3> WheelPlaces;
};

/**
 * What an actor of the script game server that is drawn as a mesh (Actor.bUseCylinderCollision off), is no part of the level and isn't moved by Karma is
 * to whom it meets: the triangles of a static mesh, e.g. the flat base of a power node, which a player steps onto, or the boxes on the bones of a skeletal
 * one, e.g. a turret. One without any is met as its cylinder.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AArenaScriptSolid : public AActor
{
	GENERATED_BODY()

public:
	AArenaScriptSolid();

	/** Whether an actor is met that way. */
	static bool Is(const FUSObject& Actor);
	/** As the actor is now. False: its mesh has nothing to meet. */
	bool Follow(const FUSObject& Actor, class USkeletalMesh* Skeletal);
	/** What a line meets, or something with a size: a mesh may have a simpler model of itself for one of them or both (StaticMesh.UseSimpleBoxCollision ...). */
	TArray<UPrimitiveComponent*> GetParts(bool bLine) const;
	bool IsAny() const { return bAny; }

private:
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> Solid;
	UPROPERTY() TObjectPtr<class UPoseableMeshComponent> Shape;
	UPROPERTY() TArray<TObjectPtr<UBoxComponent>> HitBoxes;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> Model;
	bool bModelBox = false, bModelLine = false;
	const FUSObject* Mesh = nullptr;
	const FUSObject* Drawn = nullptr;
	FVector At = FVector(MAX_dbl), Size = FVector::ZeroVector;
	FIntVector Turned = FIntVector::ZeroValue;
	bool bAny = false, bBlocks = false, bKarma = false;
};
