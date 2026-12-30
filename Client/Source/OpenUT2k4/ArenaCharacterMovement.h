#pragma once

#include "CoreMinimal.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "ArenaTypes.h"
#include "ArenaCharacterMovement.generated.h"

/**
 * Character movement with UE2 (UT2004) physics rules on top of the engine's collision, floor and step handling:
 *  - walking (UE2 APawn::calcVelocity): input changes direction with ground friction (the physics volume's UE2
 *    GroundFriction), no input brakes with 2 x friction, and the speed is clamped hard to GroundSpeed (landing from
 *    a fast boost drops to running speed at once, which is why UT2004 has no bunny hop);
 *  - falling (UE2 physFalling): input accelerates with AccelRate * AirControl and may only steer: the horizontal
 *    speed never rises above max(current horizontal speed, AirSpeed), so air strafing builds no speed;
 *  - swimming: UE2 fluid friction (the volume's FluidFriction) and WaterSpeed, the UE2 water jump out of a pool;
 *  - crouched / walking speed = GroundSpeed * CrouchedPct / WalkingPct, no crouching in the air, no walking off
 *    ledges while crouched or walking (UE2 bCanWalkOffLedges);
 *  - moving bases (lifts) do not impart velocity on their own: AArenaCharacter's jump adds the lift's vertical
 *    speed like UE2 Pawn.DoJump;
 *  - UE2 PhysicsVolume (AArenaPhysicsVolume): the full Gravity vector while falling (sideways / upward tubes),
 *    TerminalVelocity (falling speed limit), FluidFriction (swimming, and falling where the gravity isn't the level's), GroundFriction
 *    (walking), ZoneVelocity added to the move (not to Velocity; walking: its horizontal part; swimming: UE2's
 *    ZoneVelocity * 25 * dt, to Velocity) and bBounceVelocity (landing inside bounces off with ZoneVelocity). A pawn
 *    can not stand in a volume whose Gravity.Z points up.
 * Before each physics step the owner gets AArenaCharacter::PreMovementUpdate (UE2 PlayerController.PlayerMove /
 * ProcessMove: double-click dodges, jumps, crouch).
 */
UCLASS()
class OPENUT2K4_API UArenaCharacterMovement : public UCharacterMovementComponent
{
	GENERATED_BODY()

public:
	UArenaCharacterMovement();

	/** UE2 Pawn.bIsWalking (the walk key): WalkingPct speed, no walking off ledges, jumps use the default JumpZ. */
	bool bUE2Walking = false;
	/** Pawn.WalkingPct. */
	float WalkingPct = ArenaTuning::WalkingPct;
	/** It gains and loses speed in the air as UE2 has it (PHYS_Flying: a monster of Invasion). */
	bool bUE2Flying = false;
	/** UE2 Pawn.bStopAtLedges (set by bot AI): a walking pawn stops at ledges instead of walking off them. */
	bool bStopAtLedges = false;
	/**
	 * Net play (Net/UE2NetPlay.h): brake without input exactly as UE2 APawn::calcVelocity does (0.03 s steps, the
	 * average velocity of the steps, zero below 10 UU/s), so a UT2004 server's walking pawn and ours stop alike.
	 */
	bool bUE2ServerBraking = false;
	/**
	 * Net play: UE2 ULevel::MoveActor stops a moving actor 2 UU short of what it hits (the trace is extended by 2 UU
	 * along the move and the hit pulled back by as much; a hit within 2 UU does not move it at all), so a UT2004
	 * server's pawn keeps up to 2 UU off walls. Applied to falling moves and to mostly horizontal walking ones
	 * (walking floors keep their own offsets).
	 */
	bool bUE2MoveBackoff = false;
	/** Net play: how much nearer to a terrain than to any other floor a pawn walks (cm; "Terrain" in Docs/UE2Net.md). */
	double NearerToTerrain = 0.0;
	/** MOVE_Custom mode: climbing a UE2 ladder (PHYS_Ladder). Net play sets it when the server says we climb. */
	static constexpr uint8 CustomLadder = 1;
	/** Ladder (UE2 LadderVolume.ClimbDir, Pawn.LadderSpeed in cm/s). */
	FVector LadderClimbDir = FVector::UpVector;
	float LadderSpeed = 400.f;
	bool IsOnLadder() const { return MovementMode == MOVE_Custom && CustomMovementMode == CustomLadder; }
	/** UE2 APawn::physLadder (simplified): along ClimbDir at LadderSpeed while the forward input is held, up or down. */
	virtual void PhysCustom(float DeltaTime, int32 Iterations) override;
	virtual bool MoveUpdatedComponentImpl(const FVector& Delta, const FQuat& NewRotation, bool bSweep, FHitResult* OutHit = nullptr, ETeleportType Teleport = ETeleportType::None) override;
	/** UE2 PhysicsVolume.GroundFriction when the volume is not an AArenaPhysicsVolume. */
	float DefaultGroundFriction = 8.f;
	/** Velocity of the current movement base (lift), measured from its motion. */
	FVector GetBaseVelocityUE2() const { return BaseVelocity; }

	virtual void TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	/** A frame moves the pawn for no longer than this, in game seconds (0: for as long as the frame lasted). */
	float MaxMoveTime = 0.f;
	virtual float GetMaxSpeed() const override;
	/**
	 * A step as UT2004's own server takes it, measured there ("Steps" in Docs/UE2Net.md): a walking pawn that runs into something upright goes up 37 units,
	 * on (and along it), and down again. It stays where that ends: on a floor, or, higher than before on something too steep, it falls. The engine's own step
	 * up comes first. It refuses some of these.
	 */
	virtual bool StepUp(const FVector& GravDir, const FVector& Delta, const FHitResult& Hit, FStepDownResult* OutStepDownResult = nullptr) override;
	/** Steps taken by the UE2 rule above (tests). */
	int32 NumUE2StepUps = 0;
	/**
	 * A server's pawn that has walked onto a part of a terrain that is too steep doesn't fall: in the same step it goes down along that part, to where it can
	 * walk, and walks on.
	 */
	virtual void MoveAlongFloor(const FVector& InVelocity, float DeltaSeconds, FStepDownResult* OutStepDownResult = nullptr) override;
	virtual void AdjustFloorHeight() override;
	virtual void CalcVelocity(float DeltaTime, float Friction, bool bFluid, float BrakingDeceleration) override;
	virtual bool CanCrouchInCurrentState() const override;
	virtual bool CanWalkOffLedges() const override;
	virtual void PhysicsVolumeChanged(class APhysicsVolume* NewVolume) override;
	/** UE2 physFalling: air control drops to 0.05 while it would push the pawn into a walkable slope. */
	virtual FVector GetAirControl(float DeltaTime, float TickAirControl, const FVector& FallAcceleration) override;
	/**
	 * UE2 PHYS_Falling, measured on UT2004's own server ("How things fall" in Docs/UE2Net.md): the volume's friction and its full Gravity vector, half of it
	 * (and of the air control, CalcVelocity) where it isn't the level's. Nothing makes somebody faster sideways who is already faster than they could run.
	 */
	virtual FVector NewFallVelocity(const FVector& InitialVelocity, const FVector& Gravity, float DeltaTime) const override;
	virtual float GetGravityZ() const override;
	/**
	 * TerminalVelocity limits the whole velocity, whichever way it goes: thrown up at 4000 UU/s or sideways at 6000, a pawn flies on at 2500. But it limits
	 * what a step ends with, not the step: a tube with a limit of 200 and a gravity of 30000 sideways carries a good deal faster than that (BR-Colossus).
	 */
	virtual void PhysFalling(float DeltaTime, int32 Iterations) override;
	/** UE2 processLanded: in a bBounceVelocity volume the pawn bounces off with ZoneVelocity instead of landing. */
	virtual void ProcessLanded(const FHitResult& Hit, float remainingTime, int32 Iterations) override;
	/** Pawn.BaseChange, JumpOffPawn: who comes down on somebody's head hurts them by their weight and speed, and hops off. */
	virtual void JumpOff(AActor* MovementBaseActor) override;
	/**
	 * Net play's box collision (Net/UE2NetPlay.h UUE2NetBoxCollision: UE2's pawn against the world is an axis-aligned
	 * box of half size (R, R, H)): floors are found with that box, and a contact anywhere under its bottom face counts
	 * (UE2 physWalking / physFalling). The engine's capsule rules (a contact within the radius, the flat base inside
	 * the capsule) rejected the box's corners: the pawn walked off ledges a UE2 pawn still stands on, and hung in the
	 * falling state at the floor after a landing on a corner contact (often next to a wall).
	 */
	bool HasBoxCollision() const;
	virtual bool IsWithinEdgeTolerance(const FVector& CapsuleLocation, const FVector& TestImpactPoint, const float CapsuleRadius) const override;
	virtual bool IsValidLandingSpot(const FVector& CapsuleLocation, const FHitResult& Hit) const override;
	virtual bool FloorSweepTest(FHitResult& OutHit, const FVector& Start, const FVector& End, ECollisionChannel TraceChannel, const struct FCollisionShape& CollisionShape,
		const struct FCollisionQueryParams& Params, const struct FCollisionResponseParams& ResponseParam) const override;
	/** Test hook (non-shipping): -UE2LogImpacts logs what a fast falling pawn (> 1500 cm/s) runs into. */
	virtual void HandleImpact(const FHitResult& Hit, float TimeSlice = 0.f, const FVector& MoveDelta = FVector::ZeroVector) override;
	/**
	 * Net play (Net/UE2NetPlay.h): one physics step outside the tick, as TickComponent runs it, with InputVector as the
	 * movement input (UE2 MoveAutonomous). Used to replay saved moves after a server correction.
	 */
	void SimulateNetStep(float DeltaTime, const FVector& InputVector);
	/** Last water jump-out (tests). */
	float LastWaterJumpVz = 0.f;
	int32 WaterJumps = 0;
	/** Air control used by the last falling step (tests). */
	float LastTickAirControl = 0.f;

private:
	/** It has gone down along something steep in this step: it rises to where it walks with the next one. */
	bool bCameDown = false;
	/** What air control adds in this step of the fall (CalcVelocity to NewFallVelocity). */
	mutable FVector FallPush = FVector::ZeroVector;
	/** UE2 ground friction of the current physics volume. */
	float GetUE2GroundFriction() const;
	void UpdateBaseVelocity(float DeltaTime);
	/** UE2 PhysicsVolume rules that are not part of the engine's phys modes (see the class comment). */
	void ApplyVolumePreMove(float DeltaTime);
	void ApplyZoneVelocity(float DeltaTime);
	/**
	 * UE2 terrain collides from its top side only (ATerrainInfo checks hit the surface's front): a pawn under a terrain,
	 * e.g. rising out of a pit through a hole in it (BR-Colossus' pit pads), passes through its underside. Terrain
	 * chunks above the pawn are ignored while it moves.
	 */
	void UpdateTerrainCollision();
	/**
	 * Net play's box on a terrain ("Terrain" in Docs/UE2Net.md): UT2004's terrain doesn't meet the box, but the point under the middle of it, whichever way it
	 * moves: a line from there. And a placed mesh with a cylinder meets the pawn's own, round against round. The first of either on the way from Start to End:
	 * places of the pawn's middle, which is HalfHeight above its foot.
	 */
	bool MeetsExactly(FHitResult& OutHit, const FVector& Start, const FVector& End, double Radius, double HalfHeight) const;
	/**
	 * Where a box slides along a flat wall it can catch on the edge between two of the wall's triangles. True if that is all it has met: the wall is one plane
	 * on both sides of that place, the box goes along it, and nothing sticks out of it there.
	 */
	bool IsSeam(const FHitResult& Hit, const FVector& Dir, FVector& OutWall) const;
	/** The engine's sweep, past such edges. */
	bool MovePastSeams(const FVector& Delta, const FQuat& NewRotation, FHitResult& OutHit, ETeleportType Teleport);
	/** The engine's move, and what the box meets by those rules. */
	bool MoveExactly(const FVector& Delta, const FQuat& NewRotation, bool bSweep, FHitResult* OutHit, ETeleportType Teleport);
	TArray<TWeakObjectPtr<UPrimitiveComponent>> IgnoredTerrain;
	/** On a server: a vehicle that has come over us doesn't hold us, what starts inside of it is on its way out. */
	void UpdateVehicleCollision();
	TArray<TWeakObjectPtr<UPrimitiveComponent>> IgnoredVehicles;

	FVector BaseVelocity = FVector::ZeroVector;
	/** The speed it lands with (cm/s). */
	FVector LandingVelocity = FVector::ZeroVector;
	TWeakObjectPtr<UPrimitiveComponent> TrackedBase;
	FVector TrackedBaseLocation = FVector::ZeroVector;
};
