#pragma once

#include "CoreMinimal.h"
#include "ArenaKarmaDrive.h"

struct FUSObject;

/** How a class of UT2004's vehicles moves, and what else its engine does by its numbers. Lengths in its units. */
struct FArenaVehicleRules
{
	ArenaKarma::FParams Karma;
	/** Its wheels, in the order of the class: the bone of each, and how far from that its middle is (BoneOffset). */
	TArray<FName> WheelBones;
	TArray<FVector> WheelOffsets;
	/** What each hangs on, if anything (SupportBoneName, SupportBoneAxis): it turns about that axis of its own as the wheel goes up and down. */
	TArray<TPair<FName, FVector>> Struts;
	/** How far they are shown to come up (WheelSuspensionMaxRenderTravel). */
	float RenderTravel = 15.f;
	/** KActorGravScale, KFriction, KMaxAngularSpeed (radians), LevelInfo.KarmaTimeScale. */
	float GravityScale = 1.f, Friction = 0.5f, MaxSpin = 10.f, TimeScale = 0.9f;
	/** What it hits this fast (KImpactThreshold) damages it, in each of the next ImpactTicks frames that slows it down by more than ImpactSlowing. */
	float ImpactSpeed = 1000000.f, ImpactSlowing = 5000.f, ImpactDamage = 0.0003f;
	int32 ImpactTicks = 10;
	/** MomentumMult: how much of what hits it pushes it. */
	float Pushed = 4.f;
	/** One that lies on its back is turned over by who wants to get in (Flip). */
	bool bCanFlip = false;
	float FlipTorque = 300.f, FlipTime = 2.f;
	/** Its thrusters find water, too (bTraceWater). */
	bool bOnWater = false;
	/** ONSHoverBike: it jumps for JumpTime seconds, and not again before JumpDelay is over, and ducks. */
	float JumpForce = 0.f, JumpTime = 0.f, JumpDelay = 0.f, DuckForce = 0.f;
};

/** How a vehicle is driven at the moment. */
struct FArenaDrive
{
	/** Somebody drives it (Vehicle.bDriving). */
	bool bDriving = false;
	/** Our player sits in it, and looks out of it (not at it from behind). */
	bool bOurs = false, bFromInside = false;
	/** The pedals (-1 .. 1): forwards, to the right, up. */
	float Thrust = 0.f, Strafe = 0.f, Rise = 0.f;
	/** Its steered wheels and the vehicle itself turn to the right by that (degrees, degrees a second). */
	float Steering = 0.f, YawRate = 0.f;
	/** What its engine does, where a server tells: how much gas and brake (0 .. 1), and its gear (0: reverse). Else that follows from Thrust. */
	struct FEngine
	{
		float Gas = 0.f, Brake = 0.f;
		int32 Gear = 1;
	};
	TOptional<FEngine> Engine;
	/** One of our own games: that knows all of it. (Its vehicle must be there.) */
	const ArenaKarma::FVehicle* Solved = nullptr;
	/** ONSHoverBike.DoBikeJump of a server's: it changes with every jump. */
	bool bJumpFlag = false;
	/** One of ours jumps now, whatever its code thinks of that. */
	bool bJumps = false;
};

/**
 * Tells the script actor of a vehicle that is driven what UT2004's physics tells it. The code of its class (DrivingStatusChanged, Tick) makes the
 * dust, the exhaust and the trails, and only asks for that. But the vehicle moves by other rules here (or its server's), so it is worked out from
 * how it moves, with the numbers of its class: how fast its wheels spin and slip, and whether its thrusters (KRepulsor) have ground or water below.
 *
 * Wheels as measured on a Scorpion and a Hellbender: the engine's torque (TorqueCurve) goes through the gears to those that are powered, friction
 * (WheelLongFrictionFunc of the slip, times the load) brings them to the speed of the ground, and the load moves to the rear when it speeds up and
 * outwards in a turn. That gives as much dust as there, at the same moments.
 */
class FArenaVehicleDriver
{
public:
	/** One frame, before the Tick of its script. Call runs one of its events. Native: what shows it. */
	void Step(FUSObject& Vehicle, const FArenaDrive& Now, const AActor& Native, float DeltaSeconds, TFunctionRef<void(const TCHAR*)> Call);
	/** It has been told that somebody drives it. */
	bool IsDriven() const { return bDriven; }

private:
	struct FWheel
	{
		FUSObject* Object = nullptr;
		FName Bone;
		float Radius = 0.f;
		bool bPowered = false;
		/** 1, -1: it turns with the steering, or against it. */
		int32 Steers = 0;
		/** Radians a second. */
		float Spin = 0.f;
	};
	/** An InterpCurve: values and what comes out. */
	using FCurve = TArray<FVector2f>;
	bool bStarted = false, bDriven = false;
	TArray<FWheel> Wheels;
	FCurve Torque, Friction;
	TArray<float> Gears;
	float GearScale = 1.f, EngineInertia = 0.1f, WheelInertia = 0.1f, FrictionTorque = 0.03f, BrakeTorque = 20.f, ChassisTorque = 0.f;
	float ShiftUp = 2000.f, ShiftDown = 1000.f, SlowingFactor = 0.f, SlowingScale = 0.f, Mass = 1.f;
	FVector MassCentre = FVector::ZeroVector;
	int32 Gear = 1;
	FVector LastVelocity = FVector::ZeroVector, Acceleration = FVector::ZeroVector;
	/** Where its thrusters are (UE2 units), how far they reach, and the KRepulsors that stand for them. */
	TArray<FVector> Thrusters;
	TArray<FUSObject*> Repulsors;
	float Reach = 0.f;

	void Start(FUSObject& Vehicle);
	/** What it does in one of our own games. */
	void TellWheels(FUSObject& Vehicle, const ArenaKarma::FVehicle& Its);
	void TurnWheels(FUSObject& Vehicle, const FArenaDrive& Now, const AActor& Native, float DeltaSeconds);
	void FeelGround(FUSObject& Vehicle, const FArenaDrive& Now, const AActor& Native);
};

namespace ArenaVehicleDrive
{
	/** How far the wheels of a class turn at most (degrees) at that speed (UE2 units), and how fast (degrees a second): ONSWheeledCraft. */
	float GetMaxSteering(const FUSObject& ClassDefaults, float Speed, float& OutTurnRate);
	/** The rules of a vehicle's class. False: it is of none that moves by itself. */
	bool ReadRules(const FUSObject& Vehicle, FArenaVehicleRules& Out);
}
