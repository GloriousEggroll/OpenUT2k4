#include "ArenaVehicleDrive.h"

#include "ArenaONS_Vehicle.h"
#include "ArenaUE2World.h"
#include "ArenaWorldZones.h"
#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptCore.h"
#include "UScript/UScriptRuntime.h"
#include "UScript/UScriptWorld.h"
#include "Algo/Find.h"

namespace ArenaVehicleDriveLocal
{
	using USValues::Put;
	using USValues::Read;

	/** Units of UE2 in one of Karma's, in which forces and masses count. */
	constexpr float Karma = 50.f;
	/** Measured: what is turned is that much heavier, the brakes are that much stronger, and that much of ChassisTorqueScale lifts the bow. */
	constexpr float InertiaScale = 1.2f, BrakeScale = 1.3f, ChassisScale = 0.5f;
	/** Its acceleration, as the wheels feel it, follows in that time (s). */
	constexpr float Smoothing = 0.1f;
	constexpr float RpmOfSpin = 60.f / (2.f * UE_PI);

	TArray<FVector2f> ReadCurve(const FUSObject& O, const TCHAR* Name)
	{
		const FUSScriptArray Points = Read<FUSScriptArray>(&O, Name, FUSScriptArray());
		return Points.Data && Points.Num > 0 ? TArray<FVector2f>(reinterpret_cast<const FVector2f*>(Points.Data), Points.Num) : TArray<FVector2f>();
	}

	float Eval(const TArray<FVector2f>& Curve, float In)
	{
		if (Curve.IsEmpty())
		{
			return 0.f;
		}
		for (int32 i = 1; i < Curve.Num() && In > Curve[0].X; ++i)
		{
			if (In < Curve[i].X)
			{
				return FMath::Lerp(Curve[i - 1].Y, Curve[i].Y, (In - Curve[i - 1].X) / (Curve[i].X - Curve[i - 1].X));
			}
		}
		return In <= Curve[0].X ? Curve[0].Y : Curve.Last().Y;
	}

	FVector ReadVector(const FUSObject* O, const TCHAR* Name)
	{
		return Read<FUSVector>(O, Name, FUSVector(0.f, 0.f, 0.f)).ToFVector();
	}

	/** -1 .. 1 as a server tells it, a byte in one of the vehicle's structs. */
	void PutPedal(FUSObject& O, const TCHAR* Struct, const TCHAR* Member, float Value)
	{
		const FUSProperty* P = O.FindProperty(Struct);
		const FUSProperty* M = P && P->Struct ? P->Struct->FindPropertyByName(Member) : nullptr;
		if (M && M->Type == EUSType::Byte)
		{
			O.Data[P->Offset + M->Offset] = uint8(FMath::Clamp(FMath::RoundToInt32(128.f + 127.f * Value), 0, 255));
		}
	}

	/** What a trace from below a vehicle must not meet: itself, and who sits in it. */
	FCollisionQueryParams Ignoring(const AActor& Native)
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(ArenaVehicleDrive), false, &Native);
		if (const AArenaONS_Vehicle* Vehicle = Cast<AArenaONS_Vehicle>(&Native))
		{
			Vehicle->AddIgnoredActors(Params);
		}
		return Params;
	}
}

using namespace ArenaVehicleDriveLocal;

float ArenaVehicleDrive::GetMaxSteering(const FUSObject& ClassDefaults, float Speed, float& OutTurnRate)
{
	OutTurnRate = Read<float>(&ClassDefaults, TEXT("SteerSpeed"), 0.f);
	return Eval(ReadCurve(ClassDefaults, TEXT("MaxSteerAngleCurve")), Speed);
}

bool ArenaVehicleDrive::ReadRules(const FUSObject& Vehicle, FArenaVehicleRules& Out)
{
	using ArenaKarma::EKind;
	static const TPair<FName, EKind> Kinds[] = { { TEXT("ONSWheeledCraft"), EKind::Wheels }, { TEXT("ONSHoverCraft"), EKind::Hover },
		{ TEXT("ONSTreadCraft"), EKind::Treads }, { TEXT("ONSChopperCraft"), EKind::Flying } };
	const TPair<FName, EKind>* const Kind = Algo::FindByPredicate(Kinds, [&Vehicle](const TPair<FName, EKind>& It) { return Vehicle.IsA(It.Key); });
	const auto Open = [](FUSObject* Part) { return Part && FUSRuntime::Get().MaterializePlaceholder(Part) ? Part : nullptr; };
	const FUSObject* const Params = Open(Read<FUSObject*>(&Vehicle, TEXT("KParams"), nullptr));
	if (!Kind || !Params)
	{
		return false;
	}
	ArenaKarma::FParams& P = Out.Karma;
	P = ArenaKarma::FParams();
	P.Kind = Kind->Value;
	const auto Number = [](const FUSObject* From, const TCHAR* Name, auto& Value) { Value = Read<float>(From, Name, float(Value)); };
	const auto Own = [&Vehicle, &Number](const TCHAR* Name, auto& Value) { Number(&Vehicle, Name, Value); };
	const auto ToKarma = [](const FVector& V) { return ArenaKarma::V3{ V.X, V.Y, V.Z }; };

	// ---- the body
	Own(TEXT("VehicleMass"), P.Mass);
	P.Mass = FMath::Max(P.Mass, 0.1);
	if (const FUSProperty* const Tensor = Params->Data ? Params->FindProperty(TEXT("KInertiaTensor")) : nullptr; Tensor && Tensor->ArrayDim == 6)
	{
		const float* const T = reinterpret_cast<const float*>(Params->Data + Tensor->Offset); // xx, xy, xz, yy, yz, zz
		// (KarmaParams.bKNonSphericalInertia. Measured on tanks and bikes, which don't set it: all their axes turn as heavily as the upright one)
		P.Inertia = ToKarma((Read<uint32>(Params, TEXT("bKNonSphericalInertia"), 0u) ? FVector(T[0], T[3], T[5]) : FVector(T[5])).ComponentMax(FVector(0.01)));
	}
	P.MassCentre = ToKarma(ReadVector(Params, TEXT("KCOMOffset")));
	Number(Params, TEXT("KLinearDamping"), P.LinearDamping);
	Number(Params, TEXT("KAngularDamping"), P.AngularDamping);
	Number(Params, TEXT("KMaxSpeed"), P.MaxSpeed);
	Number(Params, TEXT("KMaxAngularSpeed"), Out.MaxSpin);
	Number(Params, TEXT("KActorGravScale"), Out.GravityScale);
	Number(Params, TEXT("KFriction"), Out.Friction);
	Number(Params, TEXT("KImpactThreshold"), Out.ImpactSpeed);
	P.bStayUpright = Read<uint32>(Params, TEXT("bKStayUpright"), 0u) != 0;
	Own(TEXT("UprightStiffness"), P.UprightStiffness);
	Own(TEXT("UprightDamping"), P.UprightDamping);
	Own(TEXT("DrawScale"), P.DrawScale);
	// (measured on a Hellbender, which is drawn at 0.8: it slides in a turn as if its middle lay 12 units back, not 15, and turns as lightly as 0.64 of its tensor)
	P.MassCentre = P.MassCentre * P.DrawScale;
	P.Inertia = P.Inertia * FMath::Square(P.DrawScale);
	Own(TEXT("ImpactDamageThreshold"), Out.ImpactSlowing);
	Own(TEXT("ImpactDamageMult"), Out.ImpactDamage);
	Out.ImpactTicks = int32(Read<float>(&Vehicle, TEXT("ImpactDamageTicks"), float(Out.ImpactTicks)));
	Own(TEXT("MomentumMult"), Out.Pushed);
	Own(TEXT("FlipTorque"), Out.FlipTorque);
	Own(TEXT("FlipTime"), Out.FlipTime);
	Out.bCanFlip = Read<uint32>(&Vehicle, TEXT("bCanFlip"), 0u) != 0;
	Out.bOnWater = Read<uint32>(&Vehicle, TEXT("bTraceWater"), 0u) != 0;
	Out.TimeScale = Read<float>(Read<FUSObject*>(&Vehicle, TEXT("Level"), nullptr), TEXT("KarmaTimeScale"), Out.TimeScale);

	// ---- wheels
	if (P.Kind == EKind::Wheels)
	{
		const auto Curve = [&Vehicle](const TCHAR* Name, ArenaKarma::FCurve& To)
		{
			for (const FVector2f& Point : ReadCurve(Vehicle, Name))
			{
				To.In.push_back(Point.X);
				To.Out.push_back(Point.Y);
			}
		};
		for (FUSObject* const Object : USValues::ReadObjects(&Vehicle, TEXT("Wheels")))
		{
			const FUSObject* const It = Open(Object);
			if (!It)
			{
				continue;
			}
			ArenaKarma::FParams::FWheel Wheel;
			Number(It, TEXT("WheelRadius"), Wheel.Radius);
			Wheel.bPowered = Read<uint32>(It, TEXT("bPoweredWheel"), 0u) != 0;
			Wheel.bHandbrake = Read<uint32>(It, TEXT("bHandbrakeWheel"), 0u) != 0;
			const uint8 Steers = Read<uint8>(It, TEXT("SteerType"), 0);
			Wheel.Steers = Steers == 1 ? 1 : Steers == 2 ? -1 : 0;
			Wheel.Place = ToKarma(ReadVector(It, TEXT("WheelPosition")));
			P.Wheels.push_back(Wheel);
			Out.WheelBones.Add(Read<FName>(It, TEXT("BoneName"), NAME_None));
			Out.WheelOffsets.Add(ReadVector(It, TEXT("BoneOffset")));
			const uint8 Axis = Read<uint8>(It, TEXT("SupportBoneAxis"), 1); // (AXIS_X, AXIS_Y, AXIS_Z)
			Out.Struts.Emplace(Read<FName>(It, TEXT("SupportBoneName"), NAME_None), Axis == 0 ? FVector::XAxisVector : Axis == 2 ? FVector::ZAxisVector : FVector::YAxisVector);
		}
		Own(TEXT("WheelSoftness"), P.Softness);
		Own(TEXT("WheelPenScale"), P.PenScale);
		Own(TEXT("WheelPenOffset"), P.PenOffset);
		Own(TEXT("WheelRestitution"), P.Restitution);
		Own(TEXT("WheelSuspensionOffset"), P.SuspensionOffset);
		Own(TEXT("WheelInertia"), P.WheelInertia);
		Own(TEXT("WheelLongFrictionScale"), P.LongFrictionScale);
		Own(TEXT("WheelLatFrictionScale"), P.LatFrictionScale);
		Own(TEXT("WheelLongSlip"), P.LongSlip);
		Own(TEXT("WheelHandbrakeSlip"), P.HandbrakeSlip);
		Own(TEXT("WheelHandbrakeFriction"), P.HandbrakeFriction);
		Own(TEXT("WheelSuspensionMaxRenderTravel"), Out.RenderTravel);
		Own(TEXT("FTScale"), P.FTScale);
		Own(TEXT("ChassisTorqueScale"), P.ChassisTorqueScale);
		Own(TEXT("MinBrakeFriction"), P.MinBrakeFriction);
		Curve(TEXT("WheelLongFrictionFunc"), P.LongFriction);
		Curve(TEXT("WheelLatSlipFunc"), P.LatSlip);
		Curve(TEXT("MaxSteerAngleCurve"), P.MaxSteer);
		Curve(TEXT("TorqueCurve"), P.Torque);
		for (int32 i = 0; i <= Read<int32>(&Vehicle, TEXT("NumForwardGears"), 4); ++i)
		{
			P.Gears.push_back(USValues::ReadAt<float>(&Vehicle, TEXT("GearRatios"), i, i == 0 ? -0.5f : 0.f));
		}
		Own(TEXT("TransRatio"), P.TransRatio);
		Own(TEXT("ChangeUpPoint"), P.ChangeUp);
		Own(TEXT("ChangeDownPoint"), P.ChangeDown);
		Own(TEXT("LSDFactor"), P.LSDFactor);
		Own(TEXT("EngineBrakeFactor"), P.EngineBrakeFactor);
		Own(TEXT("EngineBrakeRPMScale"), P.EngineBrakeRpmScale);
		Own(TEXT("EngineInertia"), P.EngineInertia);
		Own(TEXT("MaxBrakeTorque"), P.MaxBrakeTorque);
		Own(TEXT("SteerSpeed"), P.SteerSpeed);
		Own(TEXT("TurnDamping"), P.TurnDamping);
		Own(TEXT("StopThreshold"), P.StopThreshold);
		P.bAirControl = Read<uint32>(&Vehicle, TEXT("bAllowAirControl"), 0u) != 0;
		Own(TEXT("AirTurnTorque"), P.AirTurnTorque);
		Own(TEXT("AirPitchTorque"), P.AirPitchTorque);
		Own(TEXT("AirPitchDamping"), P.AirPitchDamping);
		Own(TEXT("AirRollTorque"), P.AirRollTorque);
		Own(TEXT("AirRollDamping"), P.AirRollDamping);
		Own(TEXT("MinAirControlDamping"), P.MinAirDamping);
		return !P.Wheels.empty();
	}

	// ---- thrusters and rotors
	const FUSScriptArray Places = Read<FUSScriptArray>(&Vehicle, TEXT("ThrusterOffsets"), FUSScriptArray());
	for (int32 i = 0; Places.Data && i < Places.Num; ++i)
	{
		P.Thrusters.push_back(ToKarma(reinterpret_cast<const FUSVector*>(Places.Data)[i].ToFVector()));
	}
	Own(TEXT("HoverSoftness"), P.HoverSoftness);
	Own(TEXT("HoverPenScale"), P.HoverPenScale);
	Own(TEXT("HoverCheckDist"), P.HoverCheck);
	if (P.Kind == EKind::Treads)
	{
		Own(TEXT("MaxGroundSpeed"), P.MaxSpeed);
		Own(TEXT("MaxAirSpeed"), P.MaxAirSpeed);
		Own(TEXT("MaxThrust"), P.MaxThrust);
		Own(TEXT("MaxSteerTorque"), P.MaxSteerTorque);
		Own(TEXT("ForwardDampFactor"), P.ForwardDamp);
		Own(TEXT("LateralDampFactor"), P.LateralDamp);
		Own(TEXT("ParkingDampFactor"), P.ParkingDamp);
		Own(TEXT("SteerDampFactor"), P.SteerDamp);
		Own(TEXT("InvertSteeringThrottleThreshold"), P.InvertSteering);
		return true;
	}
	Own(TEXT("MaxThrustForce"), P.ThrustForce);
	Own(TEXT("LongDamping"), P.LongDamping);
	Own(TEXT("MaxStrafeForce"), P.StrafeForce);
	Own(TEXT("LatDamping"), P.LatDamping);
	Own(TEXT("MaxRiseForce"), P.RiseForce);
	Own(TEXT("UpDamping"), P.UpDamping);
	Own(TEXT("TurnTorqueFactor"), P.TurnTorqueFactor);
	Own(TEXT("TurnTorqueMax"), P.TurnTorqueMax);
	Own(TEXT("TurnDamping"), P.TurnTorqueDamping);
	Own(TEXT("MaxYawRate"), P.MaxYawRate);
	Own(TEXT("PitchTorqueFactor"), P.PitchTorqueFactor);
	Own(TEXT("PitchTorqueMax"), P.PitchTorqueMax);
	Own(TEXT("PitchDamping"), P.PitchDamping);
	Own(TEXT("RollTorqueTurnFactor"), P.RollTorqueTurn);
	Own(TEXT("RollTorqueStrafeFactor"), P.RollTorqueStrafe);
	Own(TEXT("RollTorqueMax"), P.RollTorqueMax);
	Own(TEXT("RollDamping"), P.RollDamping);
	Own(TEXT("JumpForceMag"), Out.JumpForce);
	Own(TEXT("JumpDuration"), Out.JumpTime);
	Own(TEXT("JumpDelay"), Out.JumpDelay);
	Own(TEXT("DuckForceMag"), Out.DuckForce);
	return true;
}

void FArenaVehicleDriver::Start(FUSObject& Vehicle)
{
	bStarted = true;
	static const FName Wheeled(TEXT("ONSWheeledCraft")), Hover(TEXT("ONSHoverCraft"));
	if (const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(Vehicle.World->GetPresentationWorld()))
	{
		FUSObject* Level = USProps().Level.Get<FUSObject*>(&Vehicle);
		const auto PutColor = [Level](const TCHAR* Name, const FColor& Color)
		{
			FUSColor Out;
			Out.R = Color.R;
			Out.G = Color.G;
			Out.B = Color.B;
			Put<FUSColor>(Level, Name, Out);
		};
		PutColor(TEXT("DustColor"), Zones->DustColor);
		PutColor(TEXT("WaterDustColor"), Zones->WaterDustColor);
	}
	// (the class's own objects are shared by all of them)
	USActors::InstanceSubobjects(&Vehicle, TEXT("KParams"));
	FUSObject* Params = Read<FUSObject*>(&Vehicle, TEXT("KParams"), nullptr);
	if (Vehicle.IsA(Wheeled))
	{
		Put<uint32>(&Vehicle, TEXT("bMakeBrakeLights"), 0u); // (FArenaVehicleLook shows them)
		USActors::InstanceSubobjects(&Vehicle, TEXT("Wheels"));
		for (FUSObject* Object : USValues::ReadObjects(&Vehicle, TEXT("Wheels")))
		{
			FWheel& Wheel = Wheels.AddDefaulted_GetRef();
			Wheel.Object = Object;
			Wheel.Bone = Read<FName>(Object, TEXT("BoneName"), NAME_None);
			Wheel.Radius = Read<float>(Object, TEXT("WheelRadius"), 0.f);
			Wheel.bPowered = Read<uint32>(Object, TEXT("bPoweredWheel"), 0u) != 0;
			const uint8 Steers = Read<uint8>(Object, TEXT("SteerType"), 0);
			Wheel.Steers = Steers == 1 ? 1 : Steers == 2 ? -1 : 0;
		}
		Torque = ReadCurve(Vehicle, TEXT("TorqueCurve"));
		Friction = ReadCurve(Vehicle, TEXT("WheelLongFrictionFunc"));
		const float Grip = Read<float>(&Vehicle, TEXT("WheelLongFrictionScale"), 1.f);
		for (FVector2f& Point : Friction)
		{
			Point.Y *= Grip;
		}
		for (int32 i = 0; i <= Read<int32>(&Vehicle, TEXT("NumForwardGears"), 4); ++i)
		{
			Gears.Add(USValues::ReadAt<float>(&Vehicle, TEXT("GearRatios"), i, i == 0 ? -0.5f : 0.f));
		}
		GearScale = Read<float>(&Vehicle, TEXT("TransRatio"), GearScale);
		EngineInertia = Read<float>(&Vehicle, TEXT("EngineInertia"), EngineInertia);
		WheelInertia = Read<float>(&Vehicle, TEXT("WheelInertia"), WheelInertia);
		FrictionTorque = Read<float>(&Vehicle, TEXT("FTScale"), FrictionTorque);
		BrakeTorque = Read<float>(&Vehicle, TEXT("MaxBrakeTorque"), BrakeTorque);
		ChassisTorque = Read<float>(&Vehicle, TEXT("ChassisTorqueScale"), ChassisTorque);
		ShiftUp = Read<float>(&Vehicle, TEXT("ChangeUpPoint"), ShiftUp);
		ShiftDown = Read<float>(&Vehicle, TEXT("ChangeDownPoint"), ShiftDown);
		SlowingFactor = Read<float>(&Vehicle, TEXT("EngineBrakeFactor"), SlowingFactor);
		SlowingScale = Read<float>(&Vehicle, TEXT("EngineBrakeRPMScale"), SlowingScale);
		Mass = Read<float>(&Vehicle, TEXT("VehicleMass"), Mass);
		MassCentre = ReadVector(Params, TEXT("KCOMOffset")) * Karma;
	}
	if (Vehicle.IsA(Hover) && Params)
	{
		// ONSHoverCraft.PostNetBeginPlay
		const FUSScriptArray Places = Read<FUSScriptArray>(&Vehicle, TEXT("ThrusterOffsets"), FUSScriptArray());
		FUSClass* Class = FUSRuntime::Get().FindClass(TEXT("Engine.KRepulsor"));
		for (int32 i = 0; Class && Places.Data && i < Places.Num; ++i)
		{
			if (FUSObject* Repulsor = Vehicle.World->ConstructObject(Class, &Vehicle))
			{
				Thrusters.Add(reinterpret_cast<const FUSVector*>(Places.Data)[i].ToFVector());
				Repulsors.Add(Repulsor);
			}
		}
		Reach = Read<float>(&Vehicle, TEXT("HoverCheckDist"), 0.f);
		USValues::PutObjects(Params, TEXT("Repulsors"), Repulsors);
	}
}

void FArenaVehicleDriver::Step(FUSObject& Vehicle, const FArenaDrive& Now, const AActor& Native, float DeltaSeconds, TFunctionRef<void(const TCHAR*)> Call)
{
	if (!bStarted)
	{
		if (!Now.bDriving)
		{
			return;
		}
		Start(Vehicle);
	}
	const FUSVector Velocity = USProps().Velocity.Get<FUSVector>(&Vehicle);
	if (Now.bDriving != bDriven)
	{
		bDriven = Now.bDriving;
		for (FWheel& Wheel : Wheels)
		{
			Wheel.Spin = 0.f;
		}
		LastVelocity = Velocity.ToFVector();
		Acceleration = FVector::ZeroVector;
		Put<uint32>(&Vehicle, TEXT("OldDoBikeJump"), Now.bJumpFlag ? 1u : 0u);
		Put<uint32>(&Vehicle, TEXT("bDriving"), bDriven ? 1u : 0u);
		Call(TEXT("DrivingStatusChanged"));
	}
	if (!bDriven || DeltaSeconds <= 0.f)
	{
		return;
	}
	Put<float>(&Vehicle, TEXT("OutputThrust"), Now.Thrust);
	Put<float>(&Vehicle, TEXT("OutputStrafe"), Now.Strafe);
	Put<float>(&Vehicle, TEXT("OutputRise"), Now.Rise);
	Put<float>(&Vehicle, TEXT("Rise"), Now.Rise);
	PutPedal(Vehicle, TEXT("CopState"), TEXT("ServerThrust"), Now.Thrust);
	Put<uint32>(&Vehicle, TEXT("DoBikeJump"), Now.bJumpFlag ? 1u : 0u);
	if (!Wheels.IsEmpty() && Now.Solved && int32(Now.Solved->Wheels.size()) == Wheels.Num())
	{
		TellWheels(Vehicle, *Now.Solved);
	}
	else if (!Wheels.IsEmpty())
	{
		TurnWheels(Vehicle, Now, Native, DeltaSeconds);
	}
	if (!Thrusters.IsEmpty())
	{
		FeelGround(Vehicle, Now, Native);
	}
}

void FArenaVehicleDriver::TellWheels(FUSObject& Vehicle, const ArenaKarma::FVehicle& Its)
{
	Gear = Its.Gear;
	Put<int32>(&Vehicle, TEXT("Gear"), Gear);
	Put<float>(&Vehicle, TEXT("OutputGas"), float(Its.Gas));
	Put<float>(&Vehicle, TEXT("OutputBrake"), float(Its.Brake));
	Put<float>(&Vehicle, TEXT("EngineRPM"), float(Its.Rpm));
	Put<uint32>(&Vehicle, TEXT("bOutputHandbrake"), Its.bHandbrake ? 1u : 0u);
	Put<uint32>(&Vehicle, TEXT("bVehicleOnGround"), Its.bOnGround ? 1u : 0u);
	for (int32 i = 0; i < Wheels.Num(); ++i)
	{
		const ArenaKarma::FVehicle::FWheelState& Wheel = Its.Wheels[i];
		Wheels[i].Spin = float(Wheel.Spin);
		Put<uint32>(Wheels[i].Object, TEXT("bWheelOnGround"), Wheel.bGround ? 1u : 0u);
		Put<float>(Wheels[i].Object, TEXT("SpinVel"), float(Wheel.Spin));
		Put<float>(Wheels[i].Object, TEXT("TireLoad"), float(Wheel.Load));
		Put<float>(Wheels[i].Object, TEXT("SlipVel"), float(Wheel.Slip));
		Put<float>(Wheels[i].Object, TEXT("SlipAngle"), float(Wheel.SlipAngle));
	}
}

void FArenaVehicleDriver::TurnWheels(FUSObject& Vehicle, const FArenaDrive& Now, const AActor& Native, float DeltaSeconds)
{
	const FUSEngineProps& P = USProps();
	const FTransform Hull(USUnits::FromUE2(P.Rotation.Get<FUSRotator>(&Vehicle)), USUnits::FromUE2(P.Location.Get<FUSVector>(&Vehicle)));
	const FVector Velocity = P.Velocity.Get<FUSVector>(&Vehicle).ToFVector();
	const FVector Forward = Hull.GetUnitAxis(EAxis::X), Right = Hull.GetUnitAxis(EAxis::Y), Up = Hull.GetUnitAxis(EAxis::Z);
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	Acceleration += ((Velocity - LastVelocity) / Dt - Acceleration) * FMath::Min(1.f, Dt / Smoothing);
	LastVelocity = Velocity;

	// where they are and touch the ground
	struct FPlace
	{
		FVector At = FVector::ZeroVector;
		bool bGrounded = false;
		float Load = 0.f, Speed = 0.f;
	};
	TArray<FPlace, TInlineAllocator<8>> Places;
	Places.SetNum(Wheels.Num());
	const UWorld* World = Native.GetWorld();
	const FCollisionQueryParams Params = Ignoring(Native);
	int32 NumPowered = 0, NumGrounded = 0;
	float Spin = 0.f;
	for (int32 i = 0; i < Wheels.Num(); ++i)
	{
		const FWheel& Wheel = Wheels[i];
		FTransform Bone;
		if (World && Vehicle.World->GetPresentationBone(&Vehicle, Wheel.Bone, Bone))
		{
			const FVector Centre = Bone.GetLocation();
			const FVector Reaches = Up * Wheel.Radius * ArenaUE2World::Scale;
			FHitResult Hit;
			Places[i].At = Hull.InverseTransformPosition(Centre) / ArenaUE2World::Scale;
			Places[i].bGrounded = World->LineTraceSingleByChannel(Hit, Centre + Reaches * 0.5, Centre - Reaches * 1.25, ECC_Visibility, Params);
		}
		NumGrounded += Places[i].bGrounded ? 1 : 0;
		if (Wheel.bPowered)
		{
			Spin += Wheel.Spin;
			++NumPowered;
		}
	}
	Spin /= FMath::Max(NumPowered, 1);

	// the pedals and the gears
	const float Way = float(Velocity | Forward);
	float Gas = 0.f, Brake = 0.f;
	int32 Next = Gear;
	if (Now.Engine)
	{
		Gas = Now.Engine->Gas;
		Brake = Now.Engine->Brake;
		Next = Now.Engine->Gear;
	}
	else
	{
		// (against its way it brakes first)
		constexpr float Still = 40.f;
		const float Pedal = FMath::Clamp(Now.Thrust, -1.f, 1.f);
		const bool bAgainst = Pedal > 0.f ? Way < -Still : Way > Still;
		(bAgainst ? Brake : Gas) = FMath::Abs(Pedal);
		const float Rpm = Gears.IsValidIndex(Gear) ? FMath::Abs(Spin / (Gears[Gear] * GearScale)) * RpmOfSpin : 0.f;
		Next = Pedal == 0.f || bAgainst ? Gear : Pedal < 0.f ? 0 : FMath::Max(Gear, 1);
		Next += Next == 0 || Next != Gear ? 0 : Rpm > ShiftUp && Gears.IsValidIndex(Next + 1) ? 1 : Rpm < ShiftDown && Next > 1 ? -1 : 0;
	}
	Next = FMath::Clamp(Next, 0, FMath::Max(Gears.Num() - 1, 0));
	if ((Next == 0) != (Gear == 0))
	{
		// (as there: they stand for a moment)
		Spin = 0.f;
		for (FWheel& Wheel : Wheels)
		{
			Wheel.Spin = 0.f;
		}
	}
	Gear = Next;
	Put<int32>(&Vehicle, TEXT("Gear"), Gear);
	Put<float>(&Vehicle, TEXT("OutputGas"), Gas);
	Put<float>(&Vehicle, TEXT("OutputBrake"), Brake);
	const float Ratio = Gears.IsValidIndex(Gear) ? Gears[Gear] * GearScale : 0.f;
	if (FMath::IsNearlyZero(Ratio) || NumPowered == 0)
	{
		return;
	}
	const float Rpm = FMath::Abs(Spin / Ratio) * RpmOfSpin;
	const float Drive = (Gas > 0.f ? Eval(Torque, Rpm) * Gas : -SlowingFactor * FMath::Square(Rpm * SlowingScale)) / Ratio;

	// what weighs on each: all of it together, more on the rear when it speeds up, more outside in a turn
	FVector Middle = FVector::ZeroVector;
	for (const FPlace& Place : Places)
	{
		Middle += Place.At / Places.Num();
	}
	FVector2D Spread(ForceInitToZero);
	for (const FPlace& Place : Places)
	{
		Spread += FVector2D(FMath::Square(Place.At.X - Middle.X), FMath::Square(Place.At.Y - Middle.Y));
	}
	const FUSObject* Volume = P.PhysicsVolume.Get<FUSObject*>(&Vehicle);
	const FVector Pull = Acceleration - Read<FUSVector>(Volume, TEXT("Gravity"), FUSVector(0.f, 0.f, -950.f)).ToFVector();
	const float Weight = Mass / Karma * FMath::Max(float(Pull | Up), 0.f);
	const float Height = float(MassCentre.Z - Middle.Z) + Wheels[0].Radius;
	const float Nose = Mass / Karma * float(Pull | Forward) * Height + Karma * ChassisScale * ChassisTorque * Drive;
	const float Side = Mass / Karma * float(Pull | Right) * Height;
	float Total = 0.f;
	for (FPlace& Place : Places)
	{
		const FVector Off = Place.At - Middle, Lever = Middle - MassCentre;
		Place.Load = Weight / Places.Num();
		Place.Load -= Spread.X > 1.0 ? float((Nose + Weight * Lever.X) * Off.X / Spread.X) : 0.f;
		Place.Load -= Spread.Y > 1.0 ? float((Side + Weight * Lever.Y) * Off.Y / Spread.Y) : 0.f;
		Place.Load = Place.bGrounded ? FMath::Max(Place.Load, 0.f) : 0.f;
		// (our own don't lean in a turn: where nothing weighs on a wheel it is in the air)
		Place.bGrounded &= Now.Engine || Place.Load > 0.f;
		Total += Place.Load;
	}
	const float Share = Total > 0.f ? Weight / Total : 0.f;
	// (vehicles of our own games start faster than this engine could move them: the least slip whose friction does that)
	float LeastSlip = 0.f;
	const float Push = float(Acceleration | Forward) * FMath::Sign(Ratio);
	if (!Now.Engine && Gas > 0.f && Push > 0.f && Weight > 0.f)
	{
		constexpr float Step = 2.f, Most = 200.f;
		while (LeastSlip < Most && Eval(Friction, LeastSlip) * Weight < Push * Mass / Karma)
		{
			LeastSlip += Step;
		}
	}

	const float Inertia = InertiaScale * (WheelInertia + EngineInertia / FMath::Abs(Ratio));
	const float Turn = FMath::DegreesToRadians(Now.YawRate);
	const int32 Steps = FMath::Clamp(FMath::CeilToInt32(Dt / 0.005f), 1, 20);
	for (int32 i = 0; i < Wheels.Num(); ++i)
	{
		FWheel& Wheel = Wheels[i];
		FPlace& Place = Places[i];
		// how fast the ground goes by below it, the way it points
		const float Angle = FMath::DegreesToRadians(Now.Steering * Wheel.Steers);
		Place.Speed = (Way - Turn * float(Place.At.Y)) * FMath::Cos(Angle) + (float(Velocity | Right) + Turn * float(Place.At.X)) * FMath::Sin(Angle);
		for (int32 Step = 0; Step < Steps; ++Step)
		{
			const float Slip = Wheel.Spin * Wheel.Radius - Place.Speed;
			const float Held = FMath::Sign(Slip) * Eval(Friction, FMath::Abs(Slip)) * Place.Load * Share * FrictionTorque * Wheel.Radius;
			Wheel.Spin += ((Wheel.bPowered ? Drive / NumPowered : 0.f) - Held) / Inertia * Dt / Steps;
			const float Stops = Brake * BrakeScale * BrakeTorque / Inertia * Dt / Steps;
			Wheel.Spin = FMath::Abs(Wheel.Spin) <= Stops ? 0.f : Wheel.Spin - FMath::Sign(Wheel.Spin) * Stops;
		}
		if (LeastSlip > 0.f && Place.bGrounded)
		{
			Wheel.Spin = Ratio > 0.f ? FMath::Max(Wheel.Spin, (Place.Speed + LeastSlip) / Wheel.Radius) : FMath::Min(Wheel.Spin, (Place.Speed - LeastSlip) / Wheel.Radius);
		}
		if (!Now.Engine && Brake > 0.f)
		{
			// (they stop faster than their tyres could, too)
			const float Rolling = Place.Speed / Wheel.Radius;
			Wheel.Spin = FMath::Clamp(Wheel.Spin, FMath::Min(Rolling, 0.f), FMath::Max(Rolling, 0.f));
		}
		Put<uint32>(Wheel.Object, TEXT("bWheelOnGround"), Place.bGrounded ? 1u : 0u);
		Put<float>(Wheel.Object, TEXT("SpinVel"), Wheel.Spin);
		Put<float>(Wheel.Object, TEXT("TireLoad"), Place.Load * Share);
		Put<float>(Wheel.Object, TEXT("SlipVel"), Place.bGrounded ? Wheel.Spin * Wheel.Radius - Place.Speed : 0.f);
	}
	Put<uint32>(&Vehicle, TEXT("bVehicleOnGround"), NumGrounded > 0 ? 1u : 0u);
}

void FArenaVehicleDriver::FeelGround(FUSObject& Vehicle, const FArenaDrive& Now, const AActor& Native)
{
	const FUSEngineProps& P = USProps();
	const FTransform Hull(USUnits::FromUE2(P.Rotation.Get<FUSRotator>(&Vehicle)), USUnits::FromUE2(P.Location.Get<FUSVector>(&Vehicle)));
	const FVector Down = Hull.GetUnitAxis(EAxis::Z) * -Reach * ArenaUE2World::Scale;
	const UWorld* World = Native.GetWorld();
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(World);
	const FCollisionQueryParams Params = Ignoring(Native);
	for (int32 i = 0; Now.Solved && i < Thrusters.Num(); ++i)
	{
		const bool bTouches = i < int32(Now.Solved->Touching.size()) && Now.Solved->Touching[i];
		const FVector From = Hull.TransformPosition(Thrusters[i] * ArenaUE2World::Scale);
		FVector Place, Normal;
		Put<uint32>(Repulsors[i], TEXT("bRepulsorInContact"), bTouches || Now.bJumps ? 1u : 0u);
		Put<uint32>(Repulsors[i], TEXT("bRepulsorOnWater"), bTouches && Zones && Zones->TraceWater(From, From + Down, Place, Normal) ? 1u : 0u);
	}
	for (int32 i = 0; World && !Now.Solved && i < Thrusters.Num(); ++i)
	{
		const FVector From = Hull.TransformPosition(Thrusters[i] * ArenaUE2World::Scale), To = From + Down;
		FHitResult Hit;
		FVector Place, Normal;
		const bool bGround = World->LineTraceSingleByChannel(Hit, From, To, ECC_Visibility, Params);
		const bool bWater = Zones && Zones->TraceWater(From, bGround ? Hit.ImpactPoint : To, Place, Normal); // (KRepulsor.bRepulseWater)
		Put<uint32>(Repulsors[i], TEXT("bRepulsorInContact"), bGround || bWater || Now.bJumps ? 1u : 0u);
		Put<uint32>(Repulsors[i], TEXT("bRepulsorOnWater"), bWater ? 1u : 0u);
	}
	if (Now.bJumps)
	{
		Put<float>(&Vehicle, TEXT("Rise"), 1.f);
		Put<float>(&Vehicle, TEXT("JumpCountdown"), 0.f);
		Put<float>(&Vehicle, TEXT("LastJumpTime"), -1000.f);
	}
}
