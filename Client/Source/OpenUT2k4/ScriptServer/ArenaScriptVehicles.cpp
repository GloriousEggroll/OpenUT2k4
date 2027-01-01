// The script game server: what moves by Karma, what a vehicle's engine does, its guns, and where bones are. See ArenaScriptServer.h.

#include "ArenaScriptServer.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaScriptBodyAnim.h"
#include "ArenaScriptHull.h"
#include "ArenaScriptMinds.h"
#include "ArenaScriptProps.h"
#include "../ArenaHitBoxes.h"
#include "../ArenaKarmaHull.h"
#include "../ArenaRuntimeSkeletal.h"
#include "../ArenaUE2World.h"
#include "../ArenaVehicleGuns.h"
#include "../OpenUT2k4.h"
#include "../UScript/UScriptPresentation.h"
#include "../UScript/UScriptRuntime.h"
#include "Components/BoxComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/World.h"

namespace
{
	constexpr double S = ArenaUE2World::Scale;
	constexpr uint8 PhysKarma = 13;

	void Tell(FUSObject& Whom, const TCHAR* Event, TFunctionRef<void(FUSParms&)> Fill)
	{
		if (FUSFunction* const F = Whom.IsPendingKill() ? nullptr : USVM::FindFunction(&Whom, FName(Event)))
		{
			FUSParms Parms(F);
			Fill(Parms);
			Parms.Call(&Whom);
		}
	}
	bool Has(const FUSObject& O, const TCHAR* Name) { return USValues::Read<uint32>(&O, Name) != 0; }

	/** Rotator units of an angle, as UT2004 writes them where they have no sign. */
	int32 Unsigned(double Degrees) { return FMath::RoundToInt32(Degrees * 65536.0 / 360.0) & 65535; }

	/** One of the state structs that a vehicle has for its clients (CarState ...). */
	struct FState
	{
		FUSObject& O;
		const FUSProperty* Its = nullptr;
		bool bChanged = false;
		template <typename T>
		void Put(const TCHAR* Member, const T& Value)
		{
			const FUSProperty* const M = Its->Struct->FindPropertyByName(Member);
			if (M && M->ElementSize == int32(sizeof(T)))
			{
				void* const There = O.Data + Its->Offset + M->Offset;
				bChanged |= FMemory::Memcmp(There, &Value, sizeof(T)) != 0;
				FMemory::Memcpy(There, &Value, sizeof(T));
			}
		}
		/** -1 .. 1 */
		void PutPedal(const TCHAR* Member, double X) { Put<uint8>(Member, uint8(FMath::Clamp(FMath::FloorToInt32((X + 1.0) * 128.0), 0, 255))); }
	};
}

// =============================================================================================
// Bones
// =============================================================================================

USkeletalMesh* FUSServerGame::MeshOf(const FUSObject& Actor) const
{
	const FUSObject* const Its = USValues::Read<uint8>(&Actor, TEXT("DrawType")) == 2 ? USValues::Read<FUSObject*>(&Actor, TEXT("Mesh")) : nullptr; // (DT_Mesh)
	if (!Its)
	{
		return nullptr;
	}
	static TMap<FName, TWeakObjectPtr<USkeletalMesh>> Known;
	const FString Path = Its->GetPathName();
	if (const TWeakObjectPtr<USkeletalMesh>* const Found = Known.Find(FName(*Path)); Found && (Found->IsValid() || Found->IsExplicitlyNull()))
	{
		return Found->Get();
	}
	USkeletalMesh* const Mesh = ArenaRuntimeSkeletal::LoadSkeletalMeshByObjectPath(Path);
	if (Mesh)
	{
		Mesh->AddToRoot(); // (there are few of them, and they are asked for all the time)
	}
	Known.Add(FName(*Path), Mesh);
	return Mesh;
}

FArenaScriptBodyAnim* FUSServerGame::AnimOf(const FUSObject& Actor) const
{
	const TUniquePtr<FArenaScriptBodyAnim>* const Its = BodyAnims.Find(&Actor);
	return Its && (*Its)->IsOf(MeshOf(Actor)) ? Its->Get() : nullptr;
}

USPresentation::IBody* FUSServerGame::GetAnimBody(FUSObject* Actor)
{
	USkeletalMesh* const Mesh = Actor && !Actor->IsPendingKill() ? MeshOf(*Actor) : nullptr;
	if (!Mesh)
	{
		return nullptr;
	}
	TUniquePtr<FArenaScriptBodyAnim>& Its = BodyAnims.FindOrAdd(Actor);
	if (!Its || !Its->IsOf(Mesh))
	{
		if (Its)
		{
			OldAnims.Add(MoveTemp(Its));
		}
		// (another mesh, LinkMesh: it begins anew. Not measured: what bKeepAnim keeps)
		Its = MakeUnique<FArenaScriptBodyAnim>(*Mesh, USValues::Read<FUSObject*>(Actor, TEXT("Mesh"))->GetPathName());
	}
	return Its.Get();
}

bool FUSServerGame::GetPresentationBone(FUSObject* Actor, FName Bone, FTransform& Out)
{
	static const FName VehicleGun(TEXT("ONSWeapon"));
	const USkeletalMesh* const Mesh = Actor ? MeshOf(*Actor) : nullptr;
	if (!Mesh)
	{
		return false;
	}
	const FArenaScriptBodyAnim* const Anim = AnimOf(*Actor);
	if (Anim ? Anim->IsOfVertices() : ArenaRuntimeSkeletal::IsVertexMesh(USValues::Read<FUSObject*>(Actor, TEXT("Mesh"))->GetPathName()))
	{
		Out = FTransform::Identity; // (measured: it has no bones, and they are in the middle of the world)
		return true;
	}
	const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
	const auto Find = [&Ref](FName Name)
	{
		const int32 Its = Ref.FindBoneIndex(Name);
		return Its != INDEX_NONE || Name.IsNone() ? Its : Ref.FindBoneIndex(FName(*Name.ToString().Replace(TEXT(" "), TEXT("-"))));
	};
	int32 Index = Find(Bone);
	FTransform Local = FTransform::Identity;
	if (Index == INDEX_NONE)
	{
		const USkeletalMeshSocket* const Socket = Bone.IsNone() ? nullptr : Mesh->FindSocket(Bone);
		Index = Socket ? Find(Socket->BoneName) : Bone.IsNone() ? 0 : INDEX_NONE;
		if (Index == INDEX_NONE)
		{
			return false;
		}
		Local = Socket ? Socket->GetSocketLocalTransform() : FTransform::Identity;
	}
	// how its bones are turned: as script has asked for, and a gun by its aim
	const TMap<FName, FQuat>* const Turns = USPresentation::FindTurns(Actor);
	int32 Yaws = INDEX_NONE, Pitches = INDEX_NONE;
	FRotator Aim = FRotator::ZeroRotator;
	if (Actor->IsA(VehicleGun))
	{
		Yaws = Find(USValues::Read<FName>(Actor, TEXT("YawBone")));
		Pitches = Find(USValues::Read<FName>(Actor, TEXT("PitchBone")));
		Aim = USUnits::FromUE2(USValues::Read<FUSRotator>(Actor, TEXT("CurrentAim")));
	}
	const auto RestOf = [&Ref](int32 i)
	{
		FTransform At = Ref.GetRefBonePose()[i];
		for (int32 Up = Ref.GetParentIndex(i); Up != INDEX_NONE; Up = Ref.GetParentIndex(Up))
		{
			At = At * Ref.GetRefBonePose()[Up];
		}
		return At;
	};
	for (int32 i = Index; i != INDEX_NONE; i = Ref.GetParentIndex(i))
	{
		FTransform Its = Anim ? Anim->GetBone(i) : Ref.GetRefBonePose()[i];
		if (const FQuat* const Turn = Turns ? Turns->Find(Ref.GetBoneName(i)) : nullptr)
		{
			Its.SetRotation((Its.GetRotation() * *Turn).GetNormalized());
		}
		Local = Local * Its;
		if (i == Yaws || i == Pitches)
		{
			// (about the gun's own axes, wherever that bone points: FArenaVehicleArtRig::PoseMoving)
			const int32 Up = Ref.GetParentIndex(i);
			const FTransform Parent = Up != INDEX_NONE ? RestOf(Up) : FTransform::Identity;
			const FQuat Turn = (i == Yaws ? FRotator(0.0, Aim.Yaw, 0.0) : FRotator(Aim.Pitch, 0.0, 0.0)).Quaternion();
			const FVector Pivot = RestOf(i).GetLocation();
			FTransform InMesh = Local * Parent;
			InMesh.SetLocation(Pivot + Turn.RotateVector(InMesh.GetLocation() - Pivot));
			InMesh.SetRotation(Turn * InMesh.GetRotation());
			Local = InMesh.GetRelativeTransform(Parent);
		}
	}
	const double Scale = USValues::Read<float>(Actor, TEXT("DrawScale"), 1.f);
	const FVector Scale3D = USValues::Read<FUSVector>(Actor, TEXT("DrawScale3D"), FUSVector(1.f, 1.f, 1.f)).ToFVector();
	const FQuat Turned = USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Actor)).Quaternion();
	const FVector Pivot = USValues::Read<FUSVector>(Actor, TEXT("PrePivot"), FUSVector(0.f, 0.f, 0.f)).ToFVector();
	const FVector At = (ServerProps().At(*Actor) + (ServerProps().IsPawn(*Actor) ? Pivot : Turned.RotateVector(Pivot))) * S;
	Out = FTransform(Turned * Local.GetRotation(), At + Turned.RotateVector(Local.GetLocation() * Scale3D * Scale), FVector(Scale * ArenaRuntimeSkeletal::GetMeshScale(Mesh)));
	return true;
}

bool FUSServerGame::GetPresentationBones(FUSObject* Actor, TArray<TPair<FName, FVector>>& OutBones)
{
	const USkeletalMesh* const Mesh = Actor ? MeshOf(*Actor) : nullptr;
	if (Mesh)
	{
		for (const USkeletalMeshSocket* const Socket : const_cast<USkeletalMesh*>(Mesh)->GetMeshOnlySocketList())
		{
			if (FTransform At; GetPresentationBone(Actor, Socket->SocketName, At))
			{
				OutBones.Emplace(Socket->SocketName, At.GetLocation());
			}
		}
	}
	return OutBones.Num() > 0;
}

void FUSServerGame::PlaceOnBone(FUSObject& Attached, FUSObject& Carrier)
{
	const FUSEngineProps& E = USProps();
	FTransform Bone;
	if (!GetPresentationBone(&Carrier, USValues::Read<FName>(&Attached, TEXT("AttachmentBone")), Bone))
	{
		Bone = FTransform(USUnits::FromUE2(E.Rotation.Get<FUSRotator>(&Carrier)), ServerProps().At(Carrier) * S);
	}
	const FVector Off = USValues::Read<FUSVector>(&Attached, TEXT("RelativeLocation"), FUSVector(0.f, 0.f, 0.f)).ToFVector();
	const FRotator Turn = USUnits::FromUE2(USValues::Read<FUSRotator>(&Attached, TEXT("RelativeRotation")));
	const FVector Was = ServerProps().At(Attached), Now = Bone.TransformPosition(Off * S) / S;
	const FUSRotator Before = E.Rotation.Get<FUSRotator>(&Attached), After = USUnits::ToUE2((Bone.GetRotation() * Turn.Quaternion()).Rotator());
	if (Was.Equals(Now, 0.001) && Before == After)
	{
		return;
	}
	E.Location.Set<FUSVector>(&Attached, FUSVector(Now));
	E.Rotation.Set<FUSRotator>(&Attached, After);
	CarryAlong(Attached, Was, Before);
	if (!Attached.IsPendingKill() && ServerProps().bCollideActors.Get(&Attached))
	{
		Moved(Attached, Was);
	}
}

// =============================================================================================
// What moves by Karma
// =============================================================================================

AArenaScriptHull* FUSServerGame::HullOf(const FUSObject& Actor) const
{
	const TWeakObjectPtr<AArenaScriptHull>* const Its = Hulls.Find(&Actor);
	return Its ? Its->Get() : nullptr;
}

AArenaScriptSolid* FUSServerGame::SolidOf(const FUSObject& Actor) const
{
	const TWeakObjectPtr<AArenaScriptSolid>* const Its = Solids.Find(&Actor);
	return Its ? Its->Get() : nullptr;
}

void FUSServerGame::ForgetSolid(const FUSObject& Actor)
{
	TWeakObjectPtr<AArenaScriptSolid> Its;
	if (Solids.RemoveAndCopyValue(&Actor, Its) && Its.IsValid())
	{
		OfMap.Remove(Its.Get());
		Bodies.Remove(Its.Get());
		Its->Destroy();
	}
}

void FUSServerGame::RefreshSolids(bool bForget)
{
	if (!World.IsValid())
	{
		return;
	}
	TSet<const FUSObject*> Met;
	for (FUSObject* const Actor : GetColliding())
	{
		if (Actor->IsPendingKill() || NativeOf(*Actor) || HullOf(*Actor) || !AArenaScriptSolid::Is(*Actor))
		{
			continue;
		}
		Met.Add(Actor);
		AArenaScriptSolid* Its = SolidOf(*Actor);
		if (!Its && !Solids.Contains(Actor))
		{
			FActorSpawnParameters How;
			How.ObjectFlags |= RF_Transient;
			How.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Its = World->SpawnActor<AArenaScriptSolid>(How);
			Solids.Add(Actor, Its);
			OfMap.Add(Its, Actor);
			Bodies.Add(Its);
		}
		if (Its)
		{
			Its->Follow(*Actor, MeshOf(*Actor));
		}
	}
	if (!bForget)
	{
		return;
	}
	TArray<const FUSObject*> Gone;
	for (const TPair<const FUSObject*, TWeakObjectPtr<AArenaScriptSolid>>& Its : Solids)
	{
		if (!Met.Contains(Its.Key))
		{
			Gone.Add(Its.Key);
		}
	}
	for (const FUSObject* const Its : Gone)
	{
		ForgetSolid(*Its);
	}
}

void FUSServerGame::ForgetHull(const FUSObject& Actor)
{
	TWeakObjectPtr<AArenaScriptHull> Its;
	Shapeless.Remove(&Actor);
	if (Hulls.RemoveAndCopyValue(&Actor, Its) && Its.IsValid())
	{
		OfMap.Remove(Its.Get());
		Bodies.Remove(Its.Get());
		Its->Destroy();
	}
}

void FUSServerGame::RenewHull(FUSObject& Actor)
{
	if (AArenaScriptHull* const Hull = HullOf(Actor))
	{
		Hull->ReadNumbers(Actor);
	}
}

AArenaScriptHull* FUSServerGame::MakeHull(FUSObject& Actor)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	if (AArenaScriptHull* const Its = HullOf(Actor))
	{
		return Its;
	}
	if (Shapeless.Contains(&Actor) || !World.IsValid())
	{
		return nullptr;
	}
	FActorSpawnParameters How;
	How.ObjectFlags |= RF_Transient;
	How.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AArenaScriptHull* const Hull = World->SpawnActor<AArenaScriptHull>(P.At(Actor) * S, FRotator::ZeroRotator, How);
	if (!Hull || !Hull->Make(Actor))
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Script server: %s has no shape to move with"), *Actor.Class->GetPathName());
		Shapeless.Add(&Actor);
		if (Hull)
		{
			Hull->Destroy();
		}
		return nullptr;
	}
	Hulls.Add(&Actor, Hull);
	OfMap.Add(Hull, &Actor);
	Bodies.Add(Hull);
	Hull->Put(P.At(Actor), USUnits::FromUE2(E.Rotation.Get<FUSRotator>(&Actor)).Quaternion());
	FUSObject* const Params = USValues::Read<FUSObject*>(&Actor, TEXT("KParams"));
	const FVector Goes = USValues::Read<FUSVector>(Params, TEXT("KStartLinVel"), FUSVector(0.f, 0.f, 0.f)).ToFVector();
	const FVector Spins = USValues::Read<FUSVector>(Params, TEXT("KStartAngVel"), FUSVector(0.f, 0.f, 0.f)).ToFVector();
	Hull->Rest();
	if (USValues::Read<uint32>(Params, TEXT("KStartEnabled")) != 0 || !Goes.IsZero() || !Spins.IsZero())
	{
		Hull->SetKarmaVelocity(Goes, Spins);
		Hull->Wake();
	}
	return Hull;
}

void FUSServerGame::PushHull(FUSObject& Actor, const FVector& Impulse, const FVector* At)
{
	// (one that has only just become a body, like a wreck in its explosion, is one already)
	AArenaScriptHull* const Hull = USProps().Physics.Get<uint8>(&Actor) == PhysKarma ? MakeHull(Actor) : nullptr;
	if (Hull && !Impulse.IsNearlyZero())
	{
		const FVector There = At ? *At * S : FVector::ZeroVector;
		ArenaKarmaHull::Push(*Hull->Body, Hull->Rules, Hull->Solver, Impulse, At ? &There : nullptr);
		Hull->Wake();
	}
}

void FUSServerGame::SpinHull(FUSObject& Actor, const FVector& Impulse)
{
	if (AArenaScriptHull* const Hull = USProps().Physics.Get<uint8>(&Actor) == PhysKarma ? MakeHull(Actor) : nullptr)
	{
		// (as a wreck of our own games is thrown about, a tank's half as much: AArenaONS_VehicleWreck)
		const ArenaKarma::FParams& P = Hull->Rules.Karma;
		const FQuat Turn = Hull->GetTurn();
		const FVector Turned = Turn.UnrotateVector(Impulse) / (FVector(P.Inertia.X, P.Inertia.Y, P.Inertia.Z) * P.Mass);
		const FVector Spin = Hull->GetKarmaSpin() + Turn.RotateVector(Turned) * (P.Kind == ArenaKarma::EKind::Treads ? 0.5 : 1.0);
		Hull->SetKarmaVelocity(Hull->GetKarmaVelocity(), Spin.GetClampedToMaxSize(Hull->Rules.MaxSpin));
		Hull->Wake();
	}
}

void FUSServerGame::MoveHull(FUSObject& Actor, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	AArenaScriptHull* const Hull = MakeHull(Actor);
	if (!Hull)
	{
		return;
	}
	const bool bDriven = Has(Actor, TEXT("bDriving"));
	if (Hull->bAsleep && !bDriven && !Hull->Body->IsAnyRigidBodyAwake())
	{
		USValues::Put<uint32>(&Actor, TEXT("bIsAwake"), 0u);
		return;
	}
	if (Hull->bAsleep || !Hull->Body->IsAnyRigidBodyAwake())
	{
		Hull->Wake();
	}
	USValues::Put<uint32>(&Actor, TEXT("bIsAwake"), 1u);
	USValues::Put<uint32>(&Actor, TEXT("bHasBeenAwake"), 1u);

	// ---- where Karma has brought it ----
	const FVector Was = P.At(Actor), Now = Hull->GetOrigin();
	const FUSRotator Before = E.Rotation.Get<FUSRotator>(&Actor);
	E.Location.Set<FUSVector>(&Actor, FUSVector(Now));
	E.Rotation.Set<FUSRotator>(&Actor, USUnits::ToUE2(Hull->GetTurn().Rotator()));
	E.Velocity.Set<FUSVector>(&Actor, FUSVector(Hull->GetKarmaVelocity()));
	CarryAlong(Actor, Was, Before);
	if (!Actor.IsPendingKill())
	{
		Moved(Actor, Was);
	}
	if (!Actor.IsPendingKill() && HullOf(Actor) == Hull)
	{
		DriveHull(Actor, *Hull, DeltaSeconds);
	}
}

void FUSServerGame::DriveHull(FUSObject& Actor, AArenaScriptHull& Hull, float DeltaSeconds)
{
	static const FName ArmedVehicle(TEXT("ONSVehicle"));
	const FUSEngineProps& E = USProps();
	const TWeakObjectPtr<AArenaScriptHull> Still(&Hull);
	const bool bVehicle = Actor.IsA(ArmedVehicle), bDriven = Has(Actor, TEXT("bDriving"));

	// ---- what it has run into, and what that does to it (ONSVehicle.KImpact, TakeImpactDamage) ----
	const TArray<AArenaScriptHull::FImpact> Impacts = MoveTemp(Hull.Impacts);
	Hull.Impacts.Reset();
	for (const AArenaScriptHull::FImpact& Its : Impacts)
	{
		FUSObject* const Other = FindScript(Its.Other.Get());
		Tell(Actor, TEXT("KImpact"), [&](FUSParms& Parms) { Parms.Object(Other).Vector(FUSVector(Its.Place)).Vector(FUSVector(Its.Velocity)).Vector(FUSVector(Its.Normal)); });
		if (Actor.IsPendingKill() || !Still.IsValid())
		{
			return;
		}
	}
	const FVector Velocity = Hull.Body->GetPhysicsLinearVelocity();
	// (here, when what it lies on has pushed back)
	const bool bDozes = !Hull.Solver.IsKicked() && ArenaKarmaHull::Dozes(Hull.WentAt, Velocity, Hull.Body->GetPhysicsAngularVelocityInRadians(), Hull.Rules.TimeScale, DeltaSeconds);
	Hull.WentAt = Velocity;
	const FVector Slows = (Velocity - Hull.LastVelocity) / (S * FMath::Square(double(Hull.Rules.TimeScale)) * DeltaSeconds);
	if (FUSObject* const Params = USValues::Read<FUSObject*>(&Actor, TEXT("KParams")))
	{
		USValues::Put<FUSVector>(Params, TEXT("KAcceleration"), FUSVector(Slows));
	}
	if (const int32 Left = bVehicle ? USValues::Read<int32>(&Actor, TEXT("ImpactTicksLeft")) : 0; Left > 0)
	{
		USValues::Put<int32>(&Actor, TEXT("ImpactTicksLeft"), Left - 1);
		if (Slows.Size() > Hull.Rules.ImpactSlowing)
		{
			Tell(Actor, TEXT("TakeImpactDamage"), [&Slows](FUSParms& Parms) { Parms.Float(float(Slows.Size())); });
			if (Actor.IsPendingKill() || !Still.IsValid())
			{
				return;
			}
		}
	}
	RunOver(Actor, Hull, DeltaSeconds);
	if (Actor.IsPendingKill() || !Still.IsValid())
	{
		return;
	}

	// ---- what pulls it: the gravity of where it is, what slows it down there, and what its script pushes it with ----
	ArenaKarmaHull::FPull Pull;
	const FUSObject* const Volume = E.PhysicsVolume.Get<FUSObject*>(&Actor);
	Pull.Gravity = USValues::Read<FUSVector>(Volume, TEXT("Gravity"), FUSVector(0.f, 0.f, -950.f)).ToFVector() * Hull.Rules.GravityScale;
	Hull.Solver.P.LinearDamping = Hull.Rules.Karma.LinearDamping + FMath::Max(USValues::Read<float>(Volume, TEXT("KExtraLinearDamping")), 0.f);
	Hull.Solver.P.AngularDamping = Hull.Rules.Karma.AngularDamping + FMath::Max(USValues::Read<float>(Volume, TEXT("KExtraAngularDamping")), 0.f);
	if (USValues::Read<uint32>(Volume, TEXT("bWaterVolume")) != 0)
	{
		Pull.Gravity *= 1.0 - USValues::Read<float>(USValues::Read<FUSObject*>(&Actor, TEXT("KParams")), TEXT("KBuoyancy")) * USValues::Read<float>(Volume, TEXT("KBuoyancy"), 1.f);
	}
	if (FUSFunction* const F = USVM::FindFunction(&Actor, TEXT("KApplyForce")))
	{
		FUSParms Parms(F);
		Parms.Vector(FUSVector(0.f, 0.f, 0.f)).Vector(FUSVector(0.f, 0.f, 0.f)).Call(&Actor);
		Pull.Force = Parms.GetVector(0).ToFVector();
		Pull.Torque = Parms.GetVector(1).ToFVector();
	}

	// ---- its driver ----
	ArenaKarma::FInput Drive;
	Drive.bDriven = bDriven && !Hull.bLoose;
	Drive.Throttle = USValues::Read<float>(&Actor, TEXT("Throttle"));
	Drive.Steer = USValues::Read<float>(&Actor, TEXT("Steering"));
	Drive.Rise = USValues::Read<float>(&Actor, TEXT("Rise"));
	Drive.ViewYaw = USValues::Read<int32>(&Actor, TEXT("DriverViewYaw")) * UE_DOUBLE_PI / 32768.0;
	if (Hull.Rules.Karma.Kind == ArenaKarma::EKind::Flying && !Hull.bLoose)
	{
		const bool bHigh = ServerProps().At(Actor).Z > USValues::Read<float>(Level, TEXT("StallZ"), 1000000.f);
		if (bHigh != Has(Actor, TEXT("bStalled")))
		{
			USValues::Put<uint32>(&Actor, TEXT("bStalled"), bHigh ? 1u : 0u);
			USActors::CallEvent(&Actor, bHigh ? TEXT("Stalled") : TEXT("UnStalled"));
		}
		Drive.Rise = bHigh ? -1.0 : Drive.Rise;
	}
	if (Actor.IsPendingKill() || !Still.IsValid())
	{
		return;
	}
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ScriptVehicleGround), false, &Hull);
	ArenaKarmaHull::Step(*Hull.Body, Hull.Rules, Hull.Solver, Hull.MeshOffset, Drive, Pull, Query, DeltaSeconds);
	Hull.LastVelocity = Hull.Body->GetPhysicsLinearVelocity();
	Hull.LastSpin = Hull.Body->GetPhysicsAngularVelocityInRadians();

	// ---- what its script and its clients are told ----
	const ArenaKarma::FVehicle& Does = Hull.Solver;
	USValues::Put<uint32>(&Actor, TEXT("bVehicleOnGround"), Does.bOnGround ? 1u : 0u);
	if (Hull.Rules.Karma.Kind == ArenaKarma::EKind::Wheels && !Hull.bLoose)
	{
		USValues::Put<int32>(&Actor, TEXT("Gear"), Does.Gear);
		USValues::Put<float>(&Actor, TEXT("OutputGas"), float(Does.Gas));
		USValues::Put<float>(&Actor, TEXT("OutputBrake"), float(Does.Brake));
		USValues::Put<float>(&Actor, TEXT("EngineRPM"), float(Does.Rpm));
		USValues::Put<uint32>(&Actor, TEXT("bOutputHandbrake"), Does.bHandbrake ? 1u : 0u);
		const TArray<FUSObject*> Wheels = USValues::ReadObjects(&Actor, TEXT("Wheels"));
		for (int32 i = 0; i < Wheels.Num() && i < int32(Does.Wheels.size()); ++i)
		{
			if (Wheels[i])
			{
				USValues::Put<uint32>(Wheels[i], TEXT("bWheelOnGround"), Does.Wheels[i].bGround ? 1u : 0u);
				USValues::Put<float>(Wheels[i], TEXT("SpinVel"), float(Does.Wheels[i].Spin));
				USValues::Put<float>(Wheels[i], TEXT("TireLoad"), float(Does.Wheels[i].Load));
				USValues::Put<float>(Wheels[i], TEXT("SlipVel"), float(Does.Wheels[i].Slip));
				USValues::Put<float>(Wheels[i], TEXT("SlipAngle"), float(Does.Wheels[i].SlipAngle));
				USValues::Put<float>(Wheels[i], TEXT("SuspensionPosition"), float(Does.Wheels[i].Suspension));
			}
		}
	}
	if (!Does.Touching.empty())
	{
		// (a hover bike jumps only off what holds it up: ONSHoverBike.CheckJumpDuck)
		const TArray<FUSObject*> Repulsors = USValues::ReadObjects(USValues::Read<FUSObject*>(&Actor, TEXT("KParams")), TEXT("Repulsors"));
		int32 Thruster = 0;
		for (FUSObject* const Repulsor : Repulsors)
		{
			if (Repulsor && Thruster < int32(Does.Touching.size()))
			{
				USValues::Put<uint32>(Repulsor, TEXT("bRepulsorInContact"), Does.Touching[Thruster++] ? 1u : 0u);
			}
		}
	}
	for (const TCHAR* const Name : { TEXT("CarState"), TEXT("HoverState"), TEXT("TreadState"), TEXT("CopState"), TEXT("PlaneState") })
	{
		const FUSProperty* const Its = Actor.FindProperty(Name);
		if (!Its || !Its->Struct)
		{
			continue;
		}
		// (as the original packs them: Karma's velocity x 10 and spin x 1000, what the driver does as (x + 1) x 128)
		FState State{ Actor, Its };
		const FQuat Turn = Hull.GetTurn();
		const FUSPlane Q{ float(Turn.X), float(Turn.Y), float(Turn.Z), float(Turn.W) }; // (a quat is four floats there as well)
		State.Put(TEXT("ChassisPosition"), E.Location.Get<FUSVector>(&Actor));
		State.Put(TEXT("ChassisQuaternion"), Q);
		State.Put(TEXT("ChassisLinVel"), FUSVector(Hull.GetKarmaVelocity() * 10.0));
		State.Put(TEXT("ChassisAngVel"), FUSVector(Hull.GetKarmaSpin() * 1000.0));
		State.PutPedal(TEXT("ServerHandbrake"), Does.bHandbrake ? 1.0 : 0.0);
		State.PutPedal(TEXT("ServerBrake"), Does.Brake);
		State.PutPedal(TEXT("ServerGas"), Does.Gas);
		State.Put(TEXT("ServerGear"), uint8(FMath::Clamp(Does.Gear, 0, 255)));
		State.PutPedal(TEXT("ServerSteering"), Drive.Steer);
		State.PutPedal(TEXT("ServerThrust"), Drive.Throttle);
		State.PutPedal(TEXT("ServerTurn"), Drive.Steer);
		State.PutPedal(TEXT("ServerStrafe"), Drive.Steer);
		State.PutPedal(TEXT("ServerRise"), USValues::Read<float>(&Actor, TEXT("Rise")));
		State.Put(TEXT("ServerViewPitch"), USValues::Read<int32>(&Actor, TEXT("DriverViewPitch")));
		State.Put(TEXT("ServerViewYaw"), USValues::Read<int32>(&Actor, TEXT("DriverViewYaw")));
		if (State.bChanged)
		{
			ServerProps().bNetDirty.Set(&Actor, true);
		}
		break;
	}

	// ---- what stands still stays there until something moves it ----
	Hull.StillFor = bDozes && !bDriven ? Hull.StillFor + DeltaSeconds : 0.0;
	if (Hull.StillFor > 0.05)
	{
		Hull.Rest();
		E.Velocity.Set<FUSVector>(&Actor, FUSVector(0.f, 0.f, 0.f));
	}
}

void FUSServerGame::RunOver(FUSObject& Vehicle, AArenaScriptHull& Hull, float DeltaSeconds)
{
	const FArenaServerProps& P = ServerProps();
	const FVector Velocity = Hull.Body->GetPhysicsLinearVelocity();
	if (!P.IsPawn(Vehicle) || Velocity.SizeSquared() < 1.0)
	{
		return;
	}
	// whom it meets on its way in this frame (a little less than it is, for those that stand on it or right beside it): AArenaONS_Vehicle::UpdateRoadkill
	constexpr double Skin = 4.0;
	const FTransform At = Hull.Body->GetComponentTransform();
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(ScriptVehicleRunOver), false, &Hull);
	TArray<FUSObject*, TInlineAllocator<8>> Met;
	for (const FBox& Box : Hull.Hull)
	{
		TArray<FOverlapResult> Overlaps;
		World->OverlapMultiByObjectType(Overlaps, At.TransformPosition(Box.GetCenter()) + Velocity * DeltaSeconds, At.GetRotation(), FCollisionObjectQueryParams(ECC_Pawn),
			FCollisionShape::MakeBox((Box.GetExtent() - FVector(Skin)).ComponentMax(FVector(1.0))), Query);
		for (const FOverlapResult& O : Overlaps)
		{
			FUSObject* const Who = FindScript(O.GetActor());
			if (Who && Who != Level && P.IsPawn(*Who) && P.bBlockActors.Get(Who) && !IsJoined(&Vehicle, Who) && !USProps().Base.Get<FUSObject*>(Who))
			{
				Met.AddUnique(Who);
			}
			else if (Who && Who != Level && P.IsPawn(*Who) && P.bBlockActors.Get(Who) && !IsJoined(&Vehicle, Who))
			{
				Met.AddUnique(Who);
			}
		}
	}
	for (FUSObject* const Who : Met)
	{
		// they are pushed along; who cannot give way is crushed (EncroachingOn), who can is run into (RanInto)
		if (Vehicle.IsPendingKill() || Who->IsPendingKill())
		{
			continue;
		}
		const FVector Way = (Velocity + (Hull.Body->GetPhysicsAngularVelocityInRadians() ^ (P.At(*Who) * S - Hull.Body->GetCenterOfMass()))) * DeltaSeconds / S;
		const FVector Goes(Way.X, Way.Y, FMath::Max(Way.Z, 0.0));
		FHit Wall;
		const FVector From = P.At(*Who);
		if (TraceLevel(Who, From, From + Goes, P.Size(*Who), Wall))
		{
			Tell(Vehicle, TEXT("EncroachingOn"), [Who](FUSParms& Parms) { Parms.Object(Who); });
			continue;
		}
		USProps().Location.Set<FUSVector>(Who, FUSVector(From + Goes));
		PlaceBody(*Who);
		Moved(*Who, From);
		Tell(Vehicle, TEXT("RanInto"), [Who](FUSParms& Parms) { Parms.Object(Who); });
	}
}

// =============================================================================================
// Vehicles and their guns
// =============================================================================================

void FUSServerGame::TickVehicle(FUSObject& Vehicle, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	static const FName GunSeat(TEXT("ONSWeaponPawn")), ArmedVehicle(TEXT("ONSVehicle"));
	// (measured: a wreck that has lost much more than it had is blown to bits, a tick after its explosion)
	if (Vehicle.IsA(ArmedVehicle) && Has(Vehicle, TEXT("bDestroyAppearance")) && !Has(Vehicle, TEXT("bDisintegrateVehicle")) && E.Health.Get<int32>(&Vehicle) < USValues::Read<float>(&Vehicle, TEXT("DisintegrationHealth")))
	{
		USValues::Put<uint32>(&Vehicle, TEXT("bDisintegrateVehicle"), 1u);
		if (FUSFunction* const F = USVM::FindFunction(&Vehicle, TEXT("ClientVehicleExplosion")))
		{
			FUSParms(F).Bool(true).Call(&Vehicle);
		}
	}
	const float Now = E.TimeSeconds.Get<float>(Level);
	FUSObject* const Controller = E.PawnController.Get<FUSObject*>(&Vehicle);
	if (Controller)
	{
		// (measured: a bot looks at its FocalPoint, from the origin of the vehicle. That is where its Focus is also when it stands, and its vehicle wants to
		// look there: else a bike that stops to shoot at a node never turns to it)
		const bool bBot = !FArenaServerProps::Is(*Controller, P.PlayerController);
		if (const FUSObject* const Focus = bBot ? USValues::Read<FUSObject*>(Controller, TEXT("Focus")) : nullptr; Focus && !Focus->IsPendingKill())
		{
			USValues::Put<FUSVector>(Controller, TEXT("FocalPoint"), FUSVector(P.At(*Focus)));
		}
		const FUSRotator Look = FArenaServerProps::Is(*Controller, P.PlayerController) ? E.Rotation.Get<FUSRotator>(Controller)
			: USUnits::ToUE2((USValues::Read<FUSVector>(Controller, TEXT("FocalPoint")).ToFVector() - P.At(Vehicle)).Rotation());
		USValues::Put<int32>(&Vehicle, TEXT("DriverViewYaw"), Look.Yaw);
		USValues::Put<int32>(&Vehicle, TEXT("DriverViewPitch"), Look.Pitch);
		const bool bFollowsLook = Has(Vehicle, TEXT("bFollowLookDir"));
		if (bBot && bFollowsLook)
		{
			USValues::Put<FUSRotator>(&Vehicle, TEXT("DesiredRotation"), FUSRotator(Look.Pitch & 65535, Look.Yaw & 65535, 0));
		}
		// (a bot without a way to go lets go of everything; what has wheels or tracks turns first)
		if (bBot && !bFollowsLook && E.Physics.Get<uint8>(&Vehicle) == 13 && Minds)
		{
			if (!FArenaScriptMinds::IsMoving(*Controller))
			{
				Minds->Drive(*Controller, Vehicle, DeltaSeconds);
			}
		}
		else if (bBot && !FArenaScriptMinds::IsMoving(*Controller) && Now > USValues::Read<float>(&Vehicle, TEXT("VehicleMovingTime")))
		{
			USValues::Put<float>(&Vehicle, TEXT("Throttle"), 0.f);
			USValues::Put<float>(&Vehicle, TEXT("Steering"), 0.f);
			// (measured: a hover bike keeps wanting to jump. It is off the ground's reach while it pushes against a wall, so it hops as its move is given up,
			// and that is how it gets free)
			if (!Has(Vehicle, TEXT("bScriptedRise")))
			{
				USValues::Put<float>(&Vehicle, TEXT("Rise"), 0.f);
			}
		}
	}
	// (the seat of a gun is where that is, and turned like it)
	if (Vehicle.IsA(GunSeat))
	{
		const FUSObject* const Base = USValues::Read<FUSObject*>(&Vehicle, TEXT("VehicleBase"));
		if (FUSObject* const Gun = USValues::Read<FUSObject*>(&Vehicle, TEXT("Gun")); Gun && Base)
		{
			E.Location.Set<FUSVector>(&Vehicle, FUSVector(P.At(*Gun)));
			if (!Controller)
			{
				E.Rotation.Set<FUSRotator>(&Vehicle, E.Rotation.Get<FUSRotator>(Gun));
			}
			UpdateVolume(Vehicle);
		}
		if (Base && !Has(Vehicle, TEXT("bHasOwnHealth")))
		{
			// (measured: it has as much health as its vehicle, always)
			E.Health.Set<int32>(&Vehicle, E.Health.Get<int32>(const_cast<FUSObject*>(Base)));
		}
	}
	// ONSVehicle.CheckReset: "if vehicle has no driver, CheckReset() will be called at this time"
	if (const float Reset = USValues::Read<float>(&Vehicle, TEXT("ResetTime")); Reset > 0.f && Reset <= Now && Reset > Now - DeltaSeconds && !USValues::Read<FUSObject*>(&Vehicle, TEXT("Driver")))
	{
		USActors::CallEvent(&Vehicle, TEXT("CheckReset"));
	}
	const FUSObject* const Within = Vehicle.IsPendingKill() ? nullptr : E.PhysicsVolume.Get<FUSObject*>(&Vehicle);
	if (Within && USValues::Read<float>(&Vehicle, TEXT("WaterDamage")) > 0.f && USValues::Read<uint32>(Within, TEXT("bWaterVolume")) != 0
		&& USValues::Read<uint32>(Within, TEXT("bDamagesVehicles"), 1u) != 0)
	{
		Tell(Vehicle, TEXT("TakeWaterDamage"), [DeltaSeconds](FUSParms& Parms) { Parms.Float(DeltaSeconds); });
	}
	if (!Vehicle.IsPendingKill() && Has(Vehicle, TEXT("bEnemyLockedOn")) && Controller && FArenaServerProps::Is(*Controller, P.PlayerController)
		&& Now - USValues::Read<float>(&Vehicle, TEXT("LastLockWarningTime")) > USValues::Read<float>(&Vehicle, TEXT("LockWarningInterval"), 1.f))
	{
		USActors::CallEvent(&Vehicle, TEXT("LockOnWarning"));
	}
}

void FUSServerGame::TickGun(FUSObject& Gun, float DeltaSeconds)
{
	using USValues::Read;
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FUSObject* const Holder = E.Owner.Get<FUSObject*>(&Gun);
	FUSObject* const Controller = Holder && !Holder->IsPendingKill() && P.IsPawn(*Holder) ? E.PawnController.Get<FUSObject*>(Holder) : nullptr;
	const float Now = E.TimeSeconds.Get<float>(Level);
	if (!Has(Gun, TEXT("bActive")) || !Controller || Controller->IsPendingKill())
	{
		if (Read<float>(&Gun, TEXT("FireCountdown")) > 0.f)
		{
			USValues::Put<float>(&Gun, TEXT("FireCountdown"), FMath::Max(Read<float>(&Gun, TEXT("FireCountdown")) - DeltaSeconds, 0.f));
		}
		return;
	}

	// ---- what it is to point at ----
	FVector Target;
	if (FArenaServerProps::Is(*Controller, P.PlayerController))
	{
		// (what is in the middle of the picture, as far as AimTraceRange)
		FVector From = P.At(*Holder);
		FUSRotator Look = E.Rotation.Get<FUSRotator>(Controller);
		if (FUSFunction* const F = USVM::FindFunction(Controller, TEXT("PlayerCalcView")))
		{
			FUSParms Parms(F);
			Parms.Object(nullptr).Vector(FUSVector(From)).Skip().Call(Controller);
			From = Parms.GetVector(1).ToFVector();
			Look = Parms.GetRotator(2);
		}
		Target = From + USUnits::FromUE2(Look).Vector() * FMath::Max(Read<float>(&Gun, TEXT("AimTraceRange")), 1000.f);
		FHit Hit;
		if (Trace(Holder, From, Target, FVector::ZeroVector, true, Hit))
		{
			Target = FMath::Lerp(From, Target, Hit.Time);
		}
	}
	else
	{
		Target = Read<FUSVector>(Controller, TEXT("FocalPoint")).ToFVector();
	}
	USValues::Put<FUSVector>(&Gun, TEXT("CurrentHitLocation"), FUSVector(Target));

	// ---- it turns there (ArenaVehicleGuns::Turn) ----
	FArenaVehicleGun Its;
	const auto Turned = [](double Units) { return float(FRotator::NormalizeAxis(Units * 360.0 / 65536.0)); };
	const float YawFrom = Read<float>(&Gun, TEXT("YawStartConstraint")), YawTo = Read<float>(&Gun, TEXT("YawEndConstraint"), 65535.f);
	const int32 Room = FMath::RoundToInt(YawTo - YawFrom) & 65535;
	Its.bLimitYaw = Room > 0 && Room < 65535;
	Its.YawFrom = Turned(YawFrom);
	Its.YawTo = Its.YawFrom + Room * 360.f / 65536.f;
	Its.PitchMost = Turned(Read<int32>(&Gun, TEXT("PitchUpLimit"), 18000));
	Its.PitchLeast = Turned(Read<int32>(&Gun, TEXT("PitchDownLimit"), 49153));
	Its.TurnRate = Read<float>(&Gun, TEXT("RotationsPerSecond"), 0.75f) * 360.f;
	Its.bTurnsAtOnce = Has(Gun, TEXT("bInstantRotation"));
	FArenaVehicleGunState State;
	const FUSRotator Aim = Read<FUSRotator>(&Gun, TEXT("CurrentAim"));
	State.Yaw = Turned(Aim.Yaw);
	State.Pitch = Turned(Aim.Pitch);
	State.Turns = Read<float>(&Gun, TEXT("AimLockReleaseTime"));
	const FTransform At(USUnits::FromUE2(E.Rotation.Get<FUSRotator>(&Gun)), P.At(Gun) * S);
	const bool bCustom = Has(*Holder, TEXT("bCustomAiming"));
	if (Has(Gun, TEXT("bForceCenterAim")))
	{
		State.Yaw = State.Pitch = 0.0;
	}
	else if (Has(Gun, TEXT("bAimable")) || !Gun.FindProperty(TEXT("bAimable")))
	{
		USActors::CallEvent(&Gun, TEXT("CalcWeaponFire"));
		FVector From = Read<FUSVector>(&Gun, TEXT("WeaponFireLocation")).ToFVector() * S;
		if (bCustom)
		{
			From = At.GetLocation();
			Target = P.At(Gun) + At.TransformVectorNoScale(USUnits::FromUE2(Read<FUSRotator>(Holder, TEXT("CustomAim"))).Vector()) * 10000.0;
		}
		ArenaVehicleGuns::Turn(Its, State, At, From, Target * S, Now, DeltaSeconds);
	}
	USValues::Put<FUSRotator>(&Gun, TEXT("CurrentAim"), FUSRotator(Unsigned(State.Pitch), Unsigned(State.Yaw), 0));
	USValues::Put<uint32>(&Gun, TEXT("bCorrectAim"), State.bOnTarget ? 1u : 0u);

	// ---- and shoots (measured: the shot that is due comes first, then the time to the next one runs) ----
	const bool bFire = Has(*Holder, TEXT("bWeaponIsFiring")), bAlt = !bFire && Has(*Holder, TEXT("bWeaponIsAltFiring")) && Has(*Holder, TEXT("bHasAltFire"));
	if (bFire || bAlt)
	{
		bool bShot = false;
		if (FUSFunction* const F = USVM::FindFunction(&Gun, TEXT("AttemptFire")))
		{
			FUSParms Parms(F);
			Parms.Object(Controller).Bool(bAlt).Call(&Gun);
			bShot = Parms.ReturnBool();
		}
		if (bShot && !Holder->IsPendingKill() && !Gun.IsPendingKill() && Has(*Holder, bAlt ? TEXT("bHasAltFireImpulse") : TEXT("bHasFireImpulse")))
		{
			Tell(*Holder, TEXT("ApplyFireImpulse"), [bAlt](FUSParms& Parms) { Parms.Bool(bAlt); });
		}
	}
	if (!Gun.IsPendingKill())
	{
		const float Left = Read<float>(&Gun, TEXT("FireCountdown"));
		USValues::Put<float>(&Gun, TEXT("FireCountdown"), Left > 0.f ? Left - DeltaSeconds : bFire || bAlt ? Left : 0.f);
	}
}

#endif // OPENUT2K4_USCRIPT_ENABLED
