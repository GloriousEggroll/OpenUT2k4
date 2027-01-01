#include "ArenaKarmaDrive.h"

#include <algorithm>
#include <cmath>

namespace ArenaKarma
{
	namespace
	{
		constexpr double Pi = 3.14159265358979323846, Metre = 50.0;
		/** KSimParams.GammaPerSec: how fast contacts push out what is inside. */
		constexpr double Gamma = 6.0;
		/** The constraint that keeps a body upright, of its stiffness and damping: measured. */
		constexpr double UprightFromStiffness = 0.0672, UprightFromDamping = 0.375, UprightDamps = 0.0635;

		double Clamp(double V, double Low, double High) { return V < Low ? Low : V > High ? High : V; }
		double Sign(double V) { return V > 0.0 ? 1.0 : V < 0.0 ? -1.0 : 0.0; }
		V3 Unit(const V3& V)
		{
			const double Size = std::sqrt(V | V);
			return Size > 1e-9 ? V * (1.0 / Size) : V3{0, 0, 0};
		}

		/** One direction in which contacts hold the body: a row of the solver. */
		struct FRow
		{
			V3 Along, Lever;	// J
			V3 MLin, MAng;		// inverse mass times J
			double Goal = 0.0, Softness = 0.0, Low = 0.0, High = 1e30, Diagonal = 1.0, Force = 0.0;
		};
	}

	double FCurve::Eval(double At) const
	{
		if (In.empty())
		{
			return 0.0;
		}
		if (At <= In[0])
		{
			return Out[0];
		}
		for (size_t i = 1; i < In.size(); ++i)
		{
			if (At <= In[i])
			{
				const double Span = In[i] - In[i - 1];
				return Span > 0.0 ? Out[i - 1] + (Out[i] - Out[i - 1]) * (At - In[i - 1]) / Span : Out[i];
			}
		}
		return Out.back();
	}

	M3 M3::Inverse() const
	{
		const V3 A = Row[1] ^ Row[2], B = Row[2] ^ Row[0], C = Row[0] ^ Row[1];
		const double Scale = 1.0 / (Row[0] | A);
		return {{{A.X * Scale, B.X * Scale, C.X * Scale}, {A.Y * Scale, B.Y * Scale, C.Y * Scale}, {A.Z * Scale, B.Z * Scale, C.Z * Scale}}};
	}

	void FVehicle::Reset()
	{
		Wheels.assign(P.Wheels.size(), FWheelState());
		Touching.assign(P.Thrusters.size(), false);
		Impulses.clear();
		Steering = Rpm = Gas = Heading = 0.0;
		Brake = 1.0;
		Gear = 1;
		bHandbrake = bOnGround = bWasDriven = false;
	}

	void FVehicle::GetProbe(const FBody& Body, int Index, V3& Start, V3& Down, double& Reach) const
	{
		const bool bWheel = P.Kind == EKind::Wheels;
		const V3 At = bWheel ? P.Wheels[Index].Place * P.DrawScale : P.Thrusters[Index];
		Start = Body.Location + Body.X * At.X + Body.Y * At.Y + Body.Z * At.Z;
		// (measured, tanks and bikes at every tilt: a thruster looks straight down in the world, also when it lies on its back: it lifts itself up again)
		Down = bWheel ? Body.Z * -1.0 : V3{0, 0, -1};
		Reach = bWheel ? P.Wheels[Index].Radius - P.SuspensionOffset : P.HoverCheck;
	}

	void FVehicle::Drive(const FBody& Body, const FInput& Input, double Dt)
	{
		// (its axes have the length of its DrawScale there)
		const double Way = (Body.Velocity | Body.X) * P.DrawScale;
		const double Pedal = Input.bDriven ? Clamp(Input.Throttle, -1.0, 1.0) : 0.0;
		const int Last = Gear;
		bHandbrake = Input.bDriven && Input.Rise > 0.0;
		Gas = Brake = 0.0;
		if (!Input.bDriven)
		{
			Brake = 1.0;
		}
		else if (bHandbrake)
		{
			Brake = std::abs(Pedal);
		}
		else if (Pedal == 0.0)
		{
			// (measured: one that rolls backwards without a foot on the pedal is in reverse)
			Brake = std::abs(Way) < P.StopThreshold ? 1.0 : 0.0;
			Gear = Way <= -P.StopThreshold ? 0 : std::max(Gear, 1);
		}
		else if (Pedal * Way < 0.0 && std::abs(Way) > P.StopThreshold)
		{
			Brake = std::abs(Pedal);
		}
		else
		{
			Gas = std::abs(Pedal);
			Gear = Pedal < 0.0 ? 0 : std::max(Gear, 1);
		}
		if (Gear == Last && Gear > 0)
		{
			Gear += Rpm > P.ChangeUp && Gear + 1 < int(P.Gears.size()) ? 1 : Rpm < P.ChangeDown && Gear > 1 ? -1 : 0;
		}
		if ((Gear == 0) != (Last == 0))
		{
			for (FWheelState& Wheel : Wheels)
			{
				Wheel.Spin = 0.0;
			}
		}
		const double Speed = std::sqrt(Body.Velocity | Body.Velocity);
		const double Goal = Input.bDriven ? Clamp(Input.Steer, -1.0, 1.0) * P.MaxSteer.Eval(Speed) : 0.0;
		const double Turn = P.SteerSpeed * Dt;
		Steering += Clamp(Goal - Steering, -Turn, Turn);
	}

	void FVehicle::Step(FBody& Body, const FInput& Input, const std::vector<FGround>& Ground, const V3& Gravity, const V3& Extra, const V3& ExtraTorque, double Dt, double Frame)
	{
		const V3 X = Body.X, Y = Body.Y, Z = Body.Z, Up = {0, 0, 1};
		const V3 Arm = X * (P.MassCentre.X * Metre) + Y * (P.MassCentre.Y * Metre) + Z * (P.MassCentre.Z * Metre);
		const bool bWheels = P.Kind == EKind::Wheels;
		V3 Force = Gravity * (P.Mass / Metre) + Extra, Torque = ExtraTorque;
		std::vector<FRow> Rows;
		Rows.reserve(Ground.size() * 3);

		if (Input.bDriven && !bWasDriven)
		{
			Heading = std::atan2(X.Y, X.X);
		}
		bWasDriven = Input.bDriven;

		// ---- what carries it
		const auto Turned = [&](const V3& V) { return X * V.X + Y * V.Y + Z * V.Z; };
		if (bWheels)
		{
			const double Steered = Steering;
			if (Frame > 0.0)
			{
				Drive(Body, Input, Frame);
			}
			const double Ratio = P.Gears.empty() ? 1.0 : P.Gears[Gear] * P.TransRatio;
			int Powered = 0;
			double Total = 0.0;
			for (size_t i = 0; i < Wheels.size(); ++i)
			{
				Powered += P.Wheels[i].bPowered ? 1 : 0;
				Total += P.Wheels[i].bPowered ? Wheels[i].Spin : 0.0;
			}
			const double Even = 1.0 / std::max(Powered, 1), Drags = Rpm * P.EngineBrakeRpmScale;
			const double Engine = (P.Torque.Eval(Rpm) * Gas - P.EngineBrakeFactor * Drags * Drags * (1.0 - Gas)) / Ratio;
			const double Inertia = P.WheelInertia + P.EngineInertia / std::abs(Ratio);
			bOnGround = false;
			V3 Turning = {0, 0, 0};
			for (size_t i = 0; i < Wheels.size(); ++i)
			{
				FWheelState& Wheel = Wheels[i];
				const FParams::FWheel& Class = P.Wheels[i];
				const FGround& Below = Ground[i];
				Wheel.Steer = Steered * Class.Steers;
				const double Angle = Wheel.Steer * Pi / 180.0;
				const V3 At = Turned(Class.Place * P.DrawScale) - Arm;
				// (measured in 4,256 wheels: it touches as soon as its trace meets the ground, but the spring is at rest PenOffset deeper, and pulls until then)
				const double Reach = Class.Radius - P.SuspensionOffset, Depth = Reach - P.PenOffset * Metre - Below.Distance;
				Wheel.bGround = Below.bHit && Below.Distance < Reach;
				Wheel.Suspension = Below.bHit ? Class.Radius - Below.Distance + P.PenOffset * Metre : 0.0;
				// (measured on an SPMA's shot: it touches the ground with the lowest point of the wheel as it hangs down, however far it is pressed in)
				const V3 Contact = At - Z * (Class.Radius - P.SuspensionOffset);
				const V3 Moves = Body.Velocity + (Body.Spin ^ Contact);
				// where it points
				const V3 Normal = Below.Normal;
				const V3 Ahead = X * std::cos(Angle) - Y * std::sin(Angle);
				const V3 Axle = Unit(Normal ^ Ahead);
				const double Along = Moves | Ahead, Across = Moves | Axle;
				Wheel.Slip = Wheel.bGround ? Wheel.Spin * Class.Radius - Along : 0.0;
				Wheel.SlipAngle = std::abs(Along) + std::abs(Across) > 1.0 ? std::atan2(std::abs(Across), std::abs(Along)) * 180.0 / Pi : 0.0;
				const double Grip = P.LongFriction.Eval(std::abs(Wheel.Slip)) * P.LongFrictionScale * Wheel.Load;
				const double Pull = Sign(Wheel.Slip) * Grip;
				// the wheel itself
				const double Before = Wheel.Spin;
				// (a differential of limited slip: the wheel that turns faster gets less)
				const double Share = Total > 0.0 && Powered > 1 ? Even + ((1.0 - Before / Total) / (Powered - 1) - Even) * P.LSDFactor : Even;
				double Turns = Class.bPowered ? Engine * Share : 0.0;
				const double Stops = P.MaxBrakeTorque * Brake;
				// (one that hangs in the air doesn't lift its nose. Around the wheel's own axle, measured with the handbrake: turned wheels roll the body, too)
				Turning += Wheel.bGround ? Axle * (Sign(Before) * Stops - Turns) : V3{0, 0, 0};
				Turns -= P.FTScale * Class.Radius * Pull;
				Wheel.Spin += Turns / Inertia * Dt;
				const double Most = Stops / Inertia * Dt;
				Wheel.Spin = std::abs(Wheel.Spin) <= Most ? 0.0 : Wheel.Spin - Sign(Wheel.Spin) * Most;
				Wheel.DriveForce = 0.0;
				if (!Wheel.bGround)
				{
					Wheel.Load = Wheel.LatLimit = Wheel.LatSlip = 0.0;
					Wheel.LongLimit = P.MinBrakeFriction * Brake;
					continue;
				}
				bOnGround = true;
				FRow Carry;
				Carry.Along = Z;
				Carry.Lever = Contact ^ Z;
				Carry.Goal = Gamma * Depth / Metre * P.PenScale + P.Restitution * std::max(0.0, -(Moves | Z)) / Metre;
				Carry.Softness = P.Softness;
				Carry.Low = 0.0;
				Rows.push_back(Carry);
				// (the contact holds as well as was worked out for it in the step before this: measured on an SPMA's shot at 30, 60 and 90 steps a second.
				// What a wheel pushes with acts at once. Both act along the wheel, also when the body leans)
				FRow Side;
				Side.Along = Axle;
				Side.Lever = Contact ^ Axle;
				Side.Softness = Wheel.LatSlip;
				Side.High = Wheel.LatLimit;
				Side.Low = -Side.High;
				Rows.push_back(Side);
				FRow Hold;
				Hold.Along = Ahead;
				Hold.Lever = Contact ^ Ahead;
				Hold.Softness = P.LongSlip;
				Hold.High = Wheel.LongLimit;
				Hold.Low = -Hold.High;
				Rows.push_back(Hold);
				const bool bSlides = bHandbrake && Class.bHandbrake;
				Wheel.LatLimit = P.LatFrictionScale * Wheel.Load * (bSlides ? P.HandbrakeFriction : 1.0);
				Wheel.LatSlip = P.LatSlip.Eval(Wheel.SlipAngle) * (bSlides ? P.HandbrakeSlip : 1.0);
				// (measured in 12,391 wheels without gas: what is braked, by its brake or by the engine, is held where it touches the ground. One that doesn't
				// spin yet has nothing to be braked and is pushed at its middle, like one that is driven: so a shot doesn't tip an SPMA further)
				const bool bBraked = Brake > 0.0 || (std::abs(Before) > 0.005 && (Before > 0.0) == (Gear > 0));
				if (Gas > 0.0 || !bBraked)
				{
					Wheel.DriveForce = Pull;
					Wheel.LongLimit = 0.0;
					Force += Ahead * Pull;
					Torque += At ^ (Ahead * (Pull / Metre)); // (at the middle of the wheel)
				}
				else
				{
					Wheel.LongLimit = P.MinBrakeFriction * Brake + Grip;
				}
			}
			if (Rows.size())
			{
				Torque += Turning * P.ChassisTorqueScale;
			}
			else
			{
				// (what slows its tumbling is there without air control too)
				const bool bControlled = P.bAirControl && Input.bDriven;
				const double Pitch = bControlled ? Input.Throttle * P.AirPitchTorque : 0.0;
				const double Roll = bControlled && Input.Rise > 0.0 ? -Input.Steer * P.AirRollTorque : 0.0, Yaw = bControlled && Input.Rise <= 0.0 ? -Input.Steer * P.AirTurnTorque : 0.0;
				Torque += X * (Roll - P.AirRollDamping * (Body.Spin | X)) + Y * (Pitch - P.AirPitchDamping * (Body.Spin | Y)) + Z * (Yaw - P.TurnDamping * (Body.Spin | Z));
			}
			double Spins = 0.0;
			for (size_t i = 0; i < Wheels.size(); ++i)
			{
				Spins += P.Wheels[i].bPowered ? Wheels[i].Spin * Even : 0.0;
			}
			Rpm = std::abs(Spins / Ratio) * 60.0 / (2.0 * Pi);
		}
		else
		{
			bOnGround = false;
			for (size_t i = 0; i < P.Thrusters.size(); ++i)
			{
				const FGround& Below = Ground[i];
				const double Depth = P.HoverCheck - Below.Distance;
				Touching[i] = Below.bHit && Depth > 0.0;
				if (Touching[i] && (Input.bDriven || P.Kind == EKind::Treads))
				{
					bOnGround = true;
					FRow Carry;
					// (straight up whatever the slope: they don't slide down one)
					Carry.Along = Up;
					Carry.Lever = (Turned(P.Thrusters[i]) - Arm) ^ Carry.Along;
					Carry.Goal = Gamma * Depth / Metre * P.HoverPenScale;
					Carry.Softness = P.HoverSoftness;
					Rows.push_back(Carry);
				}
			}
			const V3 Ahead = Unit({X.X, X.Y, 0}), Right = Unit({Y.X, Y.Y, 0});
			if (P.Kind == EKind::Treads)
			{
				const double Along = Body.Velocity | X, Across = Body.Velocity | Y;
				const double Park = Input.bDriven ? 0.0 : P.ParkingDamp;
				if (Input.bDriven)
				{
					Force += X * (Input.Throttle * P.MaxThrust);
					Torque += Up * (-Input.Steer * P.MaxSteerTorque * (Input.Throttle < P.InvertSteering ? -1.0 : 1.0));
				}
				Force += X * (-(P.ForwardDamp + Park) * Along) + Y * (-(P.LateralDamp + Park) * Across);
				Torque += Up * (-P.SteerDamp * Body.Spin.Z);
			}
			else if (P.Kind == EKind::Flying && !Input.bDriven)
			{
				// (measured: gravity doesn't pull a raptor, an empty one comes down with its full thrust, and nothing slows that)
				Force += Up * -P.RiseForce;
			}
			else if (Input.bDriven)
			{
				const auto Push = [&](const V3& Along, double In, double Most, double Damping, bool bShare)
				{
					Force += Along * (In * Most - Damping * (Body.Velocity | Along) * (bShare ? 1.0 - std::min(std::abs(In), 1.0) : In == 0.0 ? 1.0 : 0.0));
				};
				Push(Ahead, Input.Throttle, P.ThrustForce, P.LongDamping, true);
				Push(Right, -Input.Steer, P.StrafeForce, P.LatDamping, true);
				if (P.Kind == EKind::Flying)
				{
					Push(Up, Input.Rise, P.RiseForce, P.UpDamping, false);
				}
				const auto Wrap = [](double A) { return std::remainder(A, 2.0 * Pi); };
				const double Behind = Wrap(Input.ViewYaw - Heading), Rate = P.MaxYawRate * Dt;
				Heading = Wrap(Heading + Clamp(Behind, -Rate, Rate));
				const double Off = Wrap(Heading - std::atan2(X.Y, X.X)) / Pi;
				Torque += Up * (Clamp(P.TurnTorqueFactor * Off, -P.TurnTorqueMax, P.TurnTorqueMax) - P.TurnTorqueDamping * Body.Spin.Z);
				Torque += X * (Clamp(P.RollTorqueStrafe * Input.Steer - P.RollTorqueTurn * Off, -P.RollTorqueMax, P.RollTorqueMax) - P.RollDamping * (Body.Spin | X));
				Torque += Y * (Clamp(P.PitchTorqueFactor * Input.Throttle, -P.PitchTorqueMax, P.PitchTorqueMax) - P.PitchDamping * (Body.Spin | Y));
			}
		}

		// ---- the body: inertia, and the soft constraint that keeps it upright
		M3 Spins;
		const V3 I = P.Inertia * P.Mass;
		const auto Inertia = [&](const V3& V) { return X * (I.X * (X | V)) + Y * (I.Y * (Y | V)) + Z * (I.Z * (Z | V)); };
		// (measured on an SPMA's shot: its springs carry it at once, but its tyres go by how it moved before, and hardly hold it in this step)
		Body.Velocity += KickVelocity;
		Body.Spin += KickSpin;
		KickVelocity = KickSpin = V3{};
		V3 Momentum = Inertia(Body.Spin) * std::max(0.0, 1.0 - P.AngularDamping * Dt);
		double Damp = 0.0, Lean = 0.0;
		V3 Falls = {1, 0, 0};
		if (P.bStayUpright)
		{
			// (measured without gravity at 36 tilts, at rest and turning: with C the cosine of half the tilt, what pulls it back goes by twice the tangent of
			// that, what slows it by 1/C, and it gives by 1/C². So it is stronger the more it lies on its back. Not measured: what slows it across its tilt)
			const V3 Cross = Z ^ Up;
			const double Sine = std::sqrt(Cross | Cross), Tilt = std::atan2(Sine, Z | Up), C = std::max(std::cos(Tilt * 0.5), 0.02);
			Falls = Sine > 1e-6 ? Cross * (1.0 / Sine) : X;
			Falls.Z = 0.0;
			Falls = Unit(Falls);
			Damp = UprightDamps * P.UprightDamping * Dt;
			Lean = Damp * (1.0 / (C * C) - 1.0);
			Momentum += Falls * ((Body.Spin | Falls) * Damp * (1.0 / (C * C) - 1.0 / C));
			Torque += Falls * (2.0 * std::sin(Tilt * 0.5) / C * (UprightFromStiffness * P.UprightStiffness + UprightFromDamping * P.UprightDamping));
		}
		const V3 Cols[3] = {Inertia({1, 0, 0}), Inertia({0, 1, 0}), Inertia({0, 0, 1})};
		Spins.Row[0] = {Cols[0].X + Damp + Lean * Falls.X * Falls.X, Cols[1].X + Lean * Falls.X * Falls.Y, Cols[2].X};
		Spins.Row[1] = {Cols[0].Y + Lean * Falls.X * Falls.Y, Cols[1].Y + Damp + Lean * Falls.Y * Falls.Y, Cols[2].Y};
		Spins.Row[2] = {Cols[0].Z, Cols[1].Z, Cols[2].Z};
		const M3 Turns = Spins.Inverse();
		V3 Linear = Body.Velocity * (std::max(0.0, 1.0 - P.LinearDamping * Dt) / Metre) + Force * (Dt / P.Mass);
		V3 Angular = Turns * (Momentum + Torque * Dt);

		// ---- the contacts
		if (Impulses.size() != Rows.size())
		{
			Impulses.assign(Rows.size(), 0.0);
		}
		for (size_t i = 0; i < Rows.size(); ++i)
		{
			FRow& Row = Rows[i];
			Row.Lever = Row.Lever * (1.0 / Metre);
			Row.MLin = Row.Along * (Dt / P.Mass);
			Row.MAng = Turns * Row.Lever * Dt;
			Row.Diagonal = (Row.Along | Row.MLin) + (Row.Lever | Row.MAng) + Row.Softness;
			Row.Force = Clamp(Impulses[i], Row.Low, Row.High);
			Linear += Row.MLin * Row.Force;
			Angular += Row.MAng * Row.Force;
		}
		for (int Pass = 0; Pass < 60; ++Pass)
		{
			double Change = 0.0;
			for (FRow& Row : Rows)
			{
				const double Left = Row.Goal - (Row.Along | Linear) - (Row.Lever | Angular) - Row.Softness * Row.Force;
				const double Next = Clamp(Row.Force + Left / Row.Diagonal, Row.Low, Row.High), More = Next - Row.Force;
				Row.Force = Next;
				Linear += Row.MLin * More;
				Angular += Row.MAng * More;
				Change = std::max(Change, std::abs(More));
			}
			if (Change < 1e-5)
			{
				break;
			}
		}
		size_t At = 0;
		for (FRow& Row : Rows)
		{
			Impulses[At++] = Row.Force;
		}
		if (bWheels)
		{
			At = 0;
			for (FWheelState& Wheel : Wheels)
			{
				if (Wheel.bGround)
				{
					Wheel.Load = Rows[At].Force;
					At += 3;
				}
			}
		}

		Body.Velocity = Linear * Metre;
		Body.Spin = Angular;
		const double Speed = std::sqrt(Body.Velocity | Body.Velocity), Most = P.MaxAirSpeed > 0.0 && !bOnGround ? P.MaxAirSpeed : P.MaxSpeed;
		if (Speed > Most)
		{
			Body.Velocity = Body.Velocity * (Most / Speed);
		}
	}
}
