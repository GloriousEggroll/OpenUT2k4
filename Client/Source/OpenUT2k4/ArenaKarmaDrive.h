#pragma once

#include <vector>

/**
 * How UT2004's vehicles move (SVehicle: ONSWheeledCraft, ONSHoverCraft, ONSTreadCraft, ONSChopperCraft).
 *
 * The engine tells its scripts everything it works out for a vehicle (the load on each tyre, how it slips, what it pushes with, how its body turns),
 * and the rules here were measured from that, with one thing changed at a time. Fed with what a player of the original does they give the same
 * drive: UE2LookRig/phy has the recordings and the programs that compare them.
 *
 * It knows nothing of the game around it, so that it can be compared on its own. All in UT2004's terms: unreal units, its axes (X forward, Y right,
 * Z up), the time of its physics (0.9 seconds a second: LevelInfo.KarmaTimeScale), masses and forces of Karma, whose metre has 50 units.
 */
namespace ArenaKarma
{
	struct V3
	{
		double X = 0, Y = 0, Z = 0;
		V3 operator+(const V3& O) const { return {X + O.X, Y + O.Y, Z + O.Z}; }
		V3 operator-(const V3& O) const { return {X - O.X, Y - O.Y, Z - O.Z}; }
		V3 operator*(double S) const { return {X * S, Y * S, Z * S}; }
		V3& operator+=(const V3& O) { return *this = *this + O; }
		double operator|(const V3& O) const { return X * O.X + Y * O.Y + Z * O.Z; }
		V3 operator^(const V3& O) const { return {Y * O.Z - Z * O.Y, Z * O.X - X * O.Z, X * O.Y - Y * O.X}; }
	};

	struct M3
	{
		V3 Row[3];
		V3 operator*(const V3& V) const { return {Row[0] | V, Row[1] | V, Row[2] | V}; }
		M3 Inverse() const;
	};

	/** An InterpCurve. */
	struct FCurve
	{
		std::vector<double> In, Out;
		double Eval(double At) const;
	};

	enum class EKind
	{
		Wheels,		// ONSWheeledCraft
		Hover,		// ONSHoverCraft
		Treads,		// ONSTreadCraft
		Flying		// ONSChopperCraft
	};

	/** What its class says. */
	struct FParams
	{
		EKind Kind = EKind::Wheels;
		double Mass = 1.0;
		/** KInertiaTensor (0, 3, 5), KCOMOffset. */
		V3 Inertia = {1.0, 1.0, 1.0}, MassCentre;
		double LinearDamping = 0.0, AngularDamping = 0.0, MaxSpeed = 2500.0, MaxAirSpeed = 0.0;
		bool bStayUpright = false;
		double UprightStiffness = 0.0, UprightDamping = 0.0;

		// ---- wheels
		struct FWheel
		{
			/** SVehicleWheel.WheelPosition (its DrawScale is not in it). */
			V3 Place;
			double Radius = 0.0;
			bool bPowered = false, bHandbrake = false;
			/** 1, -1: it turns with the steering, or against it. */
			int Steers = 0;
		};
		std::vector<FWheel> Wheels;
		double DrawScale = 1.0;
		double Softness = 0.025, PenScale = 1.2, PenOffset = 0.01, Restitution = 0.1, SuspensionOffset = 0.0, WheelInertia = 0.1;
		double LongFrictionScale = 1.1, LatFrictionScale = 1.35, HandbrakeSlip = 0.01, HandbrakeFriction = 0.1, LongSlip = 0.001;
		double FTScale = 0.03, ChassisTorqueScale = 0.4, MinBrakeFriction = 4.0;
		FCurve LongFriction, LatSlip, MaxSteer, Torque;
		std::vector<double> Gears;
		double TransRatio = 0.15, ChangeUp = 2000.0, ChangeDown = 1000.0, EngineBrakeFactor = 0.0001, EngineBrakeRpmScale = 0.1, EngineInertia = 0.1, LSDFactor = 1.0;
		double MaxBrakeTorque = 20.0, SteerSpeed = 160.0, TurnDamping = 35.0, StopThreshold = 100.0;
		bool bAirControl = false;
		double AirTurnTorque = 0.0, AirPitchTorque = 0.0, AirPitchDamping = 0.0, AirRollTorque = 0.0, AirRollDamping = 0.0, MinAirDamping = 0.0;

		// ---- hovering
		std::vector<V3> Thrusters;
		double HoverSoftness = 0.09, HoverPenScale = 1.0, HoverCheck = 150.0;

		// ---- ONSHoverCraft, ONSChopperCraft
		double ThrustForce = 0.0, LongDamping = 0.0, StrafeForce = 0.0, LatDamping = 0.0, RiseForce = 0.0, UpDamping = 0.0;
		double TurnTorqueFactor = 0.0, TurnTorqueMax = 0.0, TurnTorqueDamping = 0.0, MaxYawRate = 1.5;
		double PitchTorqueFactor = 0.0, PitchTorqueMax = 0.0, PitchDamping = 0.0;
		double RollTorqueTurn = 0.0, RollTorqueStrafe = 0.0, RollTorqueMax = 0.0, RollDamping = 0.0;

		// ---- ONSTreadCraft
		double MaxThrust = 0.0, MaxSteerTorque = 0.0, ForwardDamp = 0.0, LateralDamp = 0.0, ParkingDamp = 0.0, SteerDamp = 0.0, InvertSteering = -0.1;
	};

	/** What its driver does. */
	struct FInput
	{
		bool bDriven = false;
		/** Pedals and stick, -1 .. 1; Steer: to the left. */
		double Throttle = 0.0, Steer = 0.0, Rise = 0.0;
		/** Where the driver looks (radians). */
		double ViewYaw = 0.0;
	};

	/** What is below a wheel or a thruster. */
	struct FGround
	{
		bool bHit = false;
		/** From where the trace starts (GetProbe). */
		double Distance = 0.0;
		V3 Normal = {0, 0, 1};
	};

	struct FBody
	{
		/** Axes in the world, of its middle (Location); velocity of its mass centre; radians a second. */
		V3 X = {1, 0, 0}, Y = {0, 1, 0}, Z = {0, 0, 1};
		V3 Location, Velocity, Spin;
	};

	class FVehicle
	{
	public:
		FParams P;

		struct FWheelState
		{
			double Spin = 0.0, Load = 0.0, Slip = 0.0, SlipAngle = 0.0, Steer = 0.0, Suspension = 0.0, DriveForce = 0.0, LatLimit = 0.0, LongLimit = 0.0, LatSlip = 0.0;
			bool bGround = false;
		};
		std::vector<FWheelState> Wheels;
		std::vector<bool> Touching;
		double Steering = 0.0, Rpm = 0.0, Gas = 0.0, Brake = 0.0, Heading = 0.0;
		int Gear = 1;
		bool bHandbrake = false, bOnGround = false;
		/** What has struck it since the last step: that much faster, UU/s and rad/s in the world. Step uses it up. */
		V3 KickVelocity, KickSpin;
		bool IsKicked() const { return (KickVelocity | KickVelocity) > 0.0 || (KickSpin | KickSpin) > 0.0; }

		void Reset();
		int NumProbes() const { return int(P.Kind == EKind::Wheels ? P.Wheels.size() : P.Thrusters.size()); }
		/** Where the ground is looked for: from Start along Down as far as Reach. */
		void GetProbe(const FBody& Body, int Index, V3& Start, V3& Down, double& Reach) const;
		/**
		 * One step of physics time: how velocity and spin of the body change. Gravity and Extra (forces) act on it too.
		 * Frame: how long the frame is that begins with this step (pedals, gear and steering are its driver's matter, once a frame); 0: it goes on.
		 */
		void Step(FBody& Body, const FInput& Input, const std::vector<FGround>& Ground, const V3& Gravity, const V3& Extra, const V3& ExtraTorque, double Dt, double Frame);

	private:
		std::vector<double> Impulses;
		bool bWasDriven = false;
		void Drive(const FBody& Body, const FInput& Input, double Dt);
	};
}
