#include "ArenaKarmaHull.h"

#include "ArenaDamage.h"
#include "ArenaKarmaShape.h"

#include "ArenaUE2World.h"
#include "ArenaVehicleDrive.h"
#include "ArenaWorldZones.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Physics/PhysicsInterfaceCore.h"

namespace
{
	/** Karma's metre, in cm. */
	constexpr double Metre = 50.0 * ArenaUE2World::Scale;

	ArenaKarma::V3 ToKarma(const FVector& V)
	{
		return { V.X, V.Y, V.Z };
	}
	FVector FromKarma(const ArenaKarma::V3& V)
	{
		return FVector(V.X, V.Y, V.Z);
	}
}

void ArenaKarmaHull::SetFriction(UPhysicalMaterial& Surface, float Friction)
{
	Surface.Friction = Friction * 0.5f;
	Surface.bOverrideFrictionCombineMode = true;
	Surface.FrictionCombineMode = EFrictionCombineMode::Min;
}

void ArenaKarmaHull::AddParts(UBoxComponent& Body, const TArray<FBox>& Hull, const FArenaVehicleRules& Rules)
{
	UPhysicalMaterial* const Surface = NewObject<UPhysicalMaterial>(&Body);
	SetFriction(*Surface, Rules.Friction);
	Surface->Restitution = 0.f;
	Surface->bOverrideRestitutionCombineMode = true;
	Surface->RestitutionCombineMode = EFrictionCombineMode::Min;
	for (int32 i = 1; i < Hull.Num(); ++i)
	{
		UBoxComponent* const Part = NewObject<UBoxComponent>(Body.GetOwner());
		Part->SetupAttachment(&Body);
		Part->SetRelativeLocation(Hull[i].GetCenter());
		Part->SetBoxExtent(Hull[i].GetExtent());
		Part->SetCollisionObjectType(ECC_Vehicle);
		Part->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Part->SetCollisionResponseToChannels(Body.GetCollisionResponseToChannels());
		Part->SetPhysMaterialOverride(Surface);
		Part->SetGenerateOverlapEvents(false);
		Part->SetCanEverAffectNavigation(false);
		Part->SetHiddenInGame(true);
		Part->BodyInstance.bAutoWeld = true;
		Part->RegisterComponent();
	}
	Body.SetPhysMaterialOverride(Surface);
}

void ArenaKarmaHull::AddShape(UBoxComponent& Body, const FArenaKarmaShape& Shape, const FVector& Scale, const FVector& MeshOffset)
{
	Body.SetBoxExtent(FVector(0.5));
	UArenaKarmaShapeComponent* const Part = NewObject<UArenaKarmaShapeComponent>(Body.GetOwner());
	Part->SetShape(Shape, Scale);
	Part->SetupAttachment(&Body);
	Part->SetRelativeLocation(MeshOffset);
	Part->SetCollisionObjectType(Body.GetCollisionObjectType());
	Part->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Part->SetCollisionResponseToChannels(Body.GetCollisionResponseToChannels());
	Part->ComponentTags = Body.ComponentTags;
	Part->SetPhysMaterialOverride(Body.BodyInstance.GetSimplePhysicalMaterial());
	Part->RegisterComponent();
}

void ArenaKarmaHull::Weigh(UBoxComponent& Body, const FArenaVehicleRules& Rules, const FVector& MeshOffset)
{
	const ArenaKarma::FParams& P = Rules.Karma;
	Body.SetSimulatePhysics(true);
	Body.SetEnableGravity(false); // (Step)
	Body.SetLinearDamping(0.f);
	Body.SetAngularDamping(0.f);
	Body.SetPhysicsMaxAngularVelocityInRadians(Rules.MaxSpin * Rules.TimeScale);
	const double Mass = 100.0 * P.Mass;
	Body.SetMassOverrideInKg(NAME_None, float(Mass), true);
	Body.BodyInstance.SetInertiaConditioningEnabled(false);
	const FVector Middle = MeshOffset + FromKarma(P.MassCentre) * Metre;
	const FVector Wanted = FromKarma(P.Inertia) * Mass * FMath::Square(100.0);
	FPhysicsCommand::ExecuteWrite(Body.BodyInstance.GetPhysicsActor(), [&](const FPhysicsActorHandle& Actor)
	{
		// (as they are written, not what its boxes would weigh)
		FPhysicsInterface::SetComLocalPose_AssumesLocked(Actor, FTransform(Middle));
		FPhysicsInterface::SetMass_AssumesLocked(Actor, float(Mass));
		FPhysicsInterface::SetMassSpaceInertiaTensor_AssumesLocked(Actor, Wanted);
	});
}

void ArenaKarmaHull::Step(UBoxComponent& Body, const FArenaVehicleRules& Rules, ArenaKarma::FVehicle& Solver, const FVector& MeshOffset, const ArenaKarma::FInput& Drive,
	const FPull& Pull, const FCollisionQueryParams& Query, float DeltaSeconds, TArray<float>* Spins)
{
	using ArenaKarma::V3;
	const UWorld* const World = Body.GetWorld();
	const UArenaWorldZoneSubsystem* const Zones = Rules.bOnWater ? UArenaWorldZoneSubsystem::Get(&Body) : nullptr;
	constexpr double Scale = ArenaUE2World::Scale;
	const double Time = Rules.TimeScale;
	const FTransform Hull = Body.GetComponentTransform();
	ArenaKarma::FBody It;
	FQuat Turn = Hull.GetRotation();
	const FVector Arm = FromKarma(Solver.P.MassCentre) * 50.0;
	FVector Centre = Hull.TransformPosition(MeshOffset) / Scale + Turn.RotateVector(Arm);
	It.Velocity = ToKarma(Body.GetPhysicsLinearVelocity() / (Scale * Time));
	const FVector Turning = Body.GetPhysicsAngularVelocityInRadians() / Time;
	It.Spin = ToKarma(Turning);
	// (never faster than KMaxAngularSpeed, also where it stands: its hull would beat the ground)
	Solver.KickSpin = ToKarma((Turning + FromKarma(Solver.KickSpin)).GetClampedToMaxSize(Rules.MaxSpin) - Turning);
	// (measured at nine frame rates: the original takes frames of up to 1/40 second whole, those from 0.0262 s in two)
	const int32 Steps = FMath::Clamp(FMath::CeilToInt32(DeltaSeconds * 40.f - 0.01f), 1, 6);
	const double Dt = double(DeltaSeconds) * Time / Steps;
	std::vector<ArenaKarma::FGround> Ground(size_t(Solver.NumProbes()));
	for (int32 Step = 0; Step < Steps; ++Step)
	{
		It.X = ToKarma(Turn.GetAxisX());
		It.Y = ToKarma(Turn.GetAxisY());
		It.Z = ToKarma(Turn.GetAxisZ());
		It.Location = ToKarma(Centre - Turn.RotateVector(Arm));
		for (int32 i = 0; i < Solver.NumProbes(); ++i)
		{
			V3 Start, Down;
			double Reach = 0.0;
			Solver.GetProbe(It, i, Start, Down, Reach);
			// (a line says it has met something a little before it. That of a thruster is as long as it reaches: measured, it feels a floor of BSP from half a
			// unit nearer than that, and one of a mesh from four. For a wheel what is said lies within its reach; with a shorter line one that hardly presses,
			// as at rest, would lose and find the ground from one step to the next, and UT2004's stand still)
			const double Before = Solver.P.Kind == ArenaKarma::EKind::Wheels ? 4.0 : 0.0;
			const FVector From = FromKarma(Start) * Scale, To = From + FromKarma(Down) * (Reach * Scale), Beyond = To + FromKarma(Down) * (Before * Scale);
			FHitResult Hit;
			Ground[i] = ArenaKarma::FGround();
			if (World->LineTraceSingleByChannel(Hit, From, Beyond, ECC_Vehicle, Query))
			{
				Ground[i].Distance = FMath::Max(Hit.Distance - ArenaDamage::GetLineGap(Hit), 0.0) / Scale;
				Ground[i].bHit = Ground[i].Distance < Reach;
				Ground[i].Normal = ToKarma(Hit.ImpactNormal);
			}
			else if (Solver.P.Kind == ArenaKarma::EKind::Wheels && It.Z.Z > 0.0)
			{
				// (a hard landing can press its hubs into the ground, where a line from there meets nothing: without this it would lie on its belly for good)
				const FVector Above = From - FromKarma(Down) * (FMath::Max((It.Location - Start) | It.Z, 0.0) + 20.0) * Scale;
				if (World->LineTraceSingleByChannel(Hit, Above, From, ECC_Vehicle, Query) && !Hit.bStartPenetrating && (Hit.ImpactNormal | FromKarma(It.Z)) > 0.7)
				{
					Ground[i].bHit = true;
					Ground[i].Distance = 0.0;
					Ground[i].Normal = ToKarma(Hit.ImpactNormal);
				}
			}
			FVector Water, WaterUp;
			if (Zones && Zones->TraceWater(From, Ground[i].bHit ? FVector(Hit.ImpactPoint) : To, Water, WaterUp))
			{
				Ground[i].bHit = true;
				Ground[i].Distance = FVector::Dist(From, Water) / Scale;
				Ground[i].Normal = { 0, 0, 1 };
			}
		}
		Solver.Step(It, Drive, Ground, ToKarma(Pull.Gravity), ToKarma(Pull.Force), ToKarma(Pull.Torque), Dt, Step == 0 ? Dt * Steps : 0.0);
		Centre += FromKarma(It.Velocity) * Dt;
		const FVector Spin = FromKarma(It.Spin);
		Turn = (FQuat(Spin.GetSafeNormal(), Spin.Size() * Dt) * Turn).GetNormalized();
		for (int32 i = 0; Spins && i < Spins->Num(); ++i)
		{
			(*Spins)[i] = FMath::Fmod((*Spins)[i] + float(FMath::RadiansToDegrees(Solver.Wheels[i].Spin * Dt)), 360.f);
		}
	}
	if (Steps > 1)
	{
		// (the physics will move it by its last speed for the whole frame: it starts from where that leads to where the steps did)
		const double Frame = Dt * Steps;
		const FVector Spin = FromKarma(It.Spin);
		const FQuat Start = (FQuat(Spin.GetSafeNormal(), Spin.Size() * Frame).Inverse() * Turn).GetNormalized();
		const FVector Middle = (Centre - FromKarma(It.Velocity) * Frame) * Scale;
		const FVector Place = Middle - Start.RotateVector(MeshOffset + Arm * Scale);
		if (FVector::Dist(Place, Hull.GetLocation()) > 0.05 || Start.AngularDistance(Hull.GetRotation()) > 0.0005)
		{
			Body.SetWorldLocationAndRotation(Place, Start, false, nullptr, ETeleportType::TeleportPhysics);
		}
	}
	Body.SetPhysicsLinearVelocity(FromKarma(It.Velocity) * (Scale * Time));
	Body.SetPhysicsAngularVelocityInRadians(FromKarma(It.Spin) * Time);
}

void ArenaKarmaHull::Push(const UBoxComponent& Body, const FArenaVehicleRules& Rules, ArenaKarma::FVehicle& Solver, const FVector& Impulse, const FVector* At)
{
	// (UE2 counts 100 for one of Karma's masses)
	const ArenaKarma::FParams& P = Rules.Karma;
	Solver.KickVelocity = ToKarma(FromKarma(Solver.KickVelocity) + Impulse / (100.0 * P.Mass));
	if (At)
	{
		const FQuat Turn = Body.GetComponentQuat();
		const FVector Lever = (*At - Body.GetCenterOfMass()) / Metre;
		const FVector Turned = Turn.UnrotateVector(Lever ^ (Impulse / (100.0 * 50.0))) / (FromKarma(P.Inertia) * P.Mass);
		Solver.KickSpin = ToKarma(FromKarma(Solver.KickSpin) + Turn.RotateVector(Turned));
	}
}

bool ArenaKarmaHull::Dozes(const FVector& Was, const FVector& Velocity, const FVector& Spin, double TimeScale, float DeltaSeconds)
{
	const double Unit = ArenaUE2World::Scale * TimeScale;
	return DeltaSeconds > 0.f && Velocity.SizeSquared() < FMath::Square(7.0 * Unit) && Spin.SizeSquared() < FMath::Square(0.03 * TimeScale)
		&& (Velocity - Was).SizeSquared() < FMath::Square(12.0 * Unit * DeltaSeconds);
}
