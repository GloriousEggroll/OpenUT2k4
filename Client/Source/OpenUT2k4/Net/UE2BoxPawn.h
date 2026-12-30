#pragma once

#include "CoreMinimal.h"
#include "Components/CapsuleComponent.h"
#include "../ArenaCharacter.h"
#include "UE2BoxPawn.generated.h"

/**
 * The collision of our own pawn on a UT2004 server: UE2 pawns collide with the level (BSP, static meshes, movers) as
 * an axis-aligned box of CollisionRadius x CollisionRadius x CollisionHeight; the cylinder is only for actor against
 * actor. The body is that box (the pawn's body is never rotated). -UE2NetCapsuleCollision keeps the capsule (A/B test).
 */
UCLASS()
class OPENUT2K4_API UUE2NetBoxCollision : public UCapsuleComponent
{
	GENERATED_BODY()

public:
	virtual void UpdateBodySetup() override;
	virtual FCollisionShape GetCollisionShape(float Inflation = 0.0f) const override;
	static bool UseBox();
	/** So much (cm) of its half height only keeps it off the floor (AUE2BoxPawn::OnMovementModeChanged). */
	float Lift = 0.f;

protected:
	void SetBox(struct FKBoxElem& Box) const;
};

/**
 * The same for those who have joined our server (AUE2ServerPawn). There others shoot at them and run into them, and what they
 * meet is the cylinder. So it is for what they touch. The box is only there for their own moves.
 */
UCLASS()
class OPENUT2K4_API UUE2ServerBoxCollision : public UUE2NetBoxCollision
{
	GENERATED_BODY()

public:
	virtual void UpdateBodySetup() override;
	virtual bool ComponentOverlapMultiImpl(TArray<FOverlapResult>& OutOverlaps, const UWorld* InWorld, const FVector& Pos, const FQuat& Rot, ECollisionChannel TestChannel,
		const FComponentQueryParams& Params, const FCollisionObjectQueryParams& ObjectQueryParams = FCollisionObjectQueryParams::DefaultObjectQueryParam) const override;
};

/**
 * A pawn that goes through the level step by step as UT2004's do, so that one and the same move ends at the same place on both
 * sides of a connection: ours on a UT2004 server (AUE2NetLocalPawn), and on our server those of the players who have joined.
 */
UCLASS(Abstract, NotPlaceable, Transient)
class OPENUT2K4_API AUE2BoxPawn : public AArenaCharacter
{
	GENERATED_BODY()

public:
	AUE2BoxPawn(const FObjectInitializer& ObjectInitializer);
	/** Dodges are relative to the view (the body stays unrotated: its box is axis-aligned). */
	virtual float GetMovementYaw() const override;
	/** (its body is higher while it walks, see OnMovementModeChanged) */
	virtual float GetHalfHeight() const override { return bIsCrouched ? ArenaTuning::CrouchedHalfHeight : ArenaTuning::CapsuleHalfHeight; }

	/**
	 * The server's walking xPawn rests WalkExtraHeight UU higher above a floor than a pawn of its own collision
	 * height touching it (measured: 5.85 UU against our 1.07), but falls until it touches. Our pawn walks with that
	 * much taller a capsule and falls with the plain one, the location kept in the air and lifted on landing.
	 */
	virtual void OnMovementModeChanged(EMovementMode PrevMovementMode, uint8 PreviousCustomMode = 0) override;
	void ApplyNetCollision();
	/** Set while a server correction sets the movement mode: no lift on "landing". */
	bool bNoLandingLift = false;

protected:
	virtual void OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust) override;
};

/** On our server the pawn of a player who has joined it (AUE2RemoteController). */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AUE2ServerPawn : public AUE2BoxPawn
{
	GENERATED_BODY()

public:
	AUE2ServerPawn(const FObjectInitializer& ObjectInitializer);
	/** One of their moves. Its body doesn't stand as they look meanwhile: the box doesn't turn. */
	void Step(float DeltaTime, const FVector& Input);
	/** To the place they say (cm). They say it in whole units: that may be a little inside a wall, and then it stays before it. */
	void GoTo(const FVector& Place);
	/** How high (UE2 units) it is above a floor that it could stand on, if there is one near. */
	TOptional<double> GetHeight() const;
	/** It has come down, and stands where it is. */
	void LandHere();
};
