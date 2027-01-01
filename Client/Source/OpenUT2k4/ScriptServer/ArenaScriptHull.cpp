#include "ArenaScriptHull.h"

#include "../ArenaArtVehicles.h"
#include "../ArenaHitBoxes.h"
#include "../ArenaKarmaHull.h"
#include "../ArenaKarmaShape.h"
#include "../ArenaRuntimeContent.h"
#include "../ArenaRuntimeSkeletal.h"
#include "../ArenaUE2World.h"
#include "../OpenUT2k4.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptRuntime.h"
#include "Components/BoxComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"

namespace
{
	constexpr double S = ArenaUE2World::Scale;

	FTransform RestPlace(const USkinnedAsset& Mesh, int32 Bone)
	{
		const FReferenceSkeleton& Ref = Mesh.GetRefSkeleton();
		FTransform Out = Ref.GetRefBonePose()[Bone];
		for (int32 Up = Ref.GetParentIndex(Bone); Up != INDEX_NONE; Up = Ref.GetParentIndex(Up))
		{
			Out = Out * Ref.GetRefBonePose()[Up];
		}
		return Out;
	}
}

AArenaScriptHull::AArenaScriptHull()
{
	PrimaryActorTick.bCanEverTick = false;
	bReplicates = false;
	SpawnCollisionHandlingMethod = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Body = CreateDefaultSubobject<UBoxComponent>(TEXT("Body"));
	RootComponent = Body;
	Body->SetCollisionObjectType(ECC_Vehicle); // (what blocks Karma blocks that)
	Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Body->SetCollisionResponseToAllChannels(ECR_Block);
	for (const ECollisionChannel Channel : { ECC_Pawn, ECC_Camera, ECC_Visibility, ECC_Weapon, ECC_Projectile })
	{
		Body->SetCollisionResponseToChannel(Channel, ECR_Ignore);
	}
	Body->SetCanEverAffectNavigation(false);
	Body->SetGenerateOverlapEvents(false);
	Body->SetHiddenInGame(true);
}

#if OPENUT2K4_USCRIPT_ENABLED

bool AArenaScriptHull::Make(const FUSObject& Actor)
{
	using USValues::Read;
	static const FName Vehicle(TEXT("ONSVehicle"));
	const uint8 DrawType = Read<uint8>(&Actor, TEXT("DrawType"), 0);
	const FString Class = Actor.Class->GetPathName();
	const double Scale = Read<float>(&Actor, TEXT("DrawScale"), 1.f);
	bLoose = DrawType == 8 || !Actor.IsA(Vehicle); // (DT_StaticMesh)
	if (!bLoose)
	{
		const TOptional<EArenaONS_VehicleType> Type = ArenaArtVehicles::FindType(Class);
		const ArenaArtVehicles::FVehicleArt* const Art = Type ? ArenaArtVehicles::Find(*Type) : nullptr;
		USkeletalMesh* const Mesh = Type ? ArenaArtVehicles::LoadChassis(*Type) : nullptr;
		if (!Art || !Mesh || Art->Hull.IsEmpty())
		{
			return false;
		}
		Hull = Art->Hull;
		MeshOffset = Art->MeshOffset;
		Shape = NewObject<UPoseableMeshComponent>(this);
		Shape->SetSkinnedAssetAndUpdate(Mesh);
		Shape->SetupAttachment(Body);
		Shape->SetRelativeLocation(MeshOffset);
		Shape->SetRelativeScale3D(FVector(Art->Scale));
		Shape->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Shape->SetHiddenInGame(true);
		Shape->RegisterComponent();
		ArenaHitBoxes::Attach(*Shape, HitBoxes);
		// (SVehicleWheel.WheelPosition, which its engine works out that way: FArenaVehicleArtRig::GetWheelPlace)
		FArenaVehicleRules First;
		if (ArenaVehicleDrive::ReadRules(Actor, First))
		{
			for (int32 i = 0; i < First.WheelBones.Num(); ++i)
			{
				FVector At = First.WheelOffsets[i];
				if (const int32 Bone = Mesh->GetRefSkeleton().FindBoneIndex(First.WheelBones[i]); Bone != INDEX_NONE)
				{
					const FTransform Rest = RestPlace(*Mesh, Bone);
					At = Rest.GetLocation() / S + Rest.GetRotation().RotateVector(At) * ArenaRuntimeSkeletal::GetMeshScale(Mesh);
				}
				WheelPlaces.Add({ At.X, At.Y, At.Z });
			}
		}
	}
	const FArenaKarmaShape* OfMesh = nullptr;
	const FVector Large = Read<FUSVector>(&Actor, TEXT("DrawScale3D"), FUSVector(1.f, 1.f, 1.f)).ToFVector() * Scale;
	if (bLoose)
	{
		const FUSObject* const Its = Read<FUSObject*>(&Actor, TEXT("StaticMesh"));
		UStaticMesh* const Mesh = Its ? ArenaRuntimeContent::LoadStaticMeshByObjectPath(Its->GetPathName()) : nullptr;
		if (!Mesh)
		{
			return false;
		}
		OfMesh = FArenaKarmaShape::Find(Its->GetPathName());
		// (one whose mesh has no such shape: the box that the vehicle was, or that is about it)
		const TOptional<EArenaONS_VehicleType> Type = Actor.IsA(Vehicle) ? ArenaArtVehicles::FindType(Class) : TOptional<EArenaONS_VehicleType>();
		if (OfMesh)
		{
			const FBox About(OfMesh->Bounds.Min * Large * S, OfMesh->Bounds.Max * Large * S);
			MeshOffset = -About.GetCenter();
			Hull = { About.ShiftBy(MeshOffset) };
		}
		else if (const ArenaArtVehicles::FVehicleArt* const Art = Type ? ArenaArtVehicles::Find(*Type) : nullptr; Art && Art->Hull.Num())
		{
			Hull = { Art->Hull[0] };
			MeshOffset = Art->MeshOffset;
		}
		else
		{
			const FBox Box = Mesh->GetBoundingBox();
			const FBox About(Box.Min * Large, Box.Max * Large);
			MeshOffset = -About.GetCenter();
			Hull = { About.ShiftBy(MeshOffset) };
		}
		Solid = NewObject<UStaticMeshComponent>(this);
		Solid->SetStaticMesh(Mesh);
		Solid->SetupAttachment(Body);
		Solid->SetRelativeLocation(MeshOffset);
		Solid->SetRelativeScale3D(Large);
		Solid->SetHiddenInGame(true);
		Solid->RegisterComponent();
		ArenaHitBoxes::MeetShots(*Solid);
	}
	for (UPrimitiveComponent* const Part : GetParts())
	{
		ArenaHitBoxes::BlockPlayers(*Part);
	}
	Body->SetBoxExtent(Hull[0].GetExtent());
	if (OfMesh)
	{
		Rules.Karma.Inertia = { OfMesh->Inertia.X, OfMesh->Inertia.Y, OfMesh->Inertia.Z };
		Rules.Karma.MassCentre = { OfMesh->Centre.X, OfMesh->Centre.Y, OfMesh->Centre.Z };
	}
	ReadNumbers(Actor);
	ArenaKarmaHull::AddParts(*Body, Hull, Rules);
	if (OfMesh)
	{
		ArenaKarmaHull::AddShape(*Body, *OfMesh, Large, MeshOffset);
	}
	ArenaKarmaHull::Weigh(*Body, Rules, MeshOffset);
	Body->SetNotifyRigidBodyCollision(true);
	Body->OnComponentHit.AddUniqueDynamic(this, &AArenaScriptHull::OnHit);
	return true;
}

void AArenaScriptHull::ReadNumbers(const FUSObject& Actor)
{
	using USValues::Read;
	const double Mass = Rules.Karma.Mass;
	const ArenaKarma::V3 Middle = Rules.Karma.MassCentre;
	const bool bDriven = ArenaVehicleDrive::ReadRules(Actor, Rules);
	FUSObject* const Params = Read<FUSObject*>(&Actor, TEXT("KParams"));
	if (Params && FUSRuntime::Get().MaterializePlaceholder(Params))
	{
		// (KSetMass has the last word)
		Rules.Karma.Mass = FMath::Max(double(Read<float>(Params, TEXT("KMass"), float(Rules.Karma.Mass))), 0.05);
		if (!bDriven)
		{
			Rules.Friction = Read<float>(Params, TEXT("KFriction"), Rules.Friction);
			Rules.GravityScale = Read<float>(Params, TEXT("KActorGravScale"), Rules.GravityScale);
			Rules.MaxSpin = Read<float>(Params, TEXT("KMaxAngularSpeed"), Rules.MaxSpin);
			Rules.ImpactSpeed = Read<float>(Params, TEXT("KImpactThreshold"), Rules.ImpactSpeed);
			Rules.Karma.LinearDamping = Read<float>(Params, TEXT("KLinearDamping"), 0.f);
			Rules.Karma.AngularDamping = Read<float>(Params, TEXT("KAngularDamping"), 0.f);
			Rules.Karma.MaxSpeed = Read<float>(Params, TEXT("KMaxSpeed"), 2500.f);
			// (one without a tensor of its own turns as its mesh does)
			for (int32 i = 0; i < 3 && Params->FindProperty(TEXT("KInertiaTensor")); ++i)
			{
				static constexpr int32 Diagonal[] = { 0, 3, 5 };
				(i == 0 ? Rules.Karma.Inertia.X : i == 1 ? Rules.Karma.Inertia.Y : Rules.Karma.Inertia.Z) = FMath::Max(double(USValues::ReadAt<float>(Params, TEXT("KInertiaTensor"), Diagonal[i], 1.f)), 0.01);
			}
		}
	}
	if (bLoose)
	{
		// (measured on wrecks that sink in deep water: a new body stands itself up no more, its spin only fades. A tank's comes to lie on its side, and
		// what slows it sideways lets it down at less than half the speed)
		Rules.Karma.bStayUpright = false;
		// (a tank's wreck still glides on its thrusters; the wreck of what hovers has none, and no wheel turns)
		Rules.Karma.Wheels.clear();
		if (Rules.Karma.Kind != ArenaKarma::EKind::Treads)
		{
			Rules.Karma.Thrusters.clear();
		}
	}
	for (int32 i = 0; i < WheelPlaces.Num() && i < int32(Rules.Karma.Wheels.size()); ++i)
	{
		Rules.Karma.Wheels[i].Place = WheelPlaces[i];
	}
	const bool bFirst = Solver.P.Wheels.size() != Rules.Karma.Wheels.size() || Solver.P.Thrusters.size() != Rules.Karma.Thrusters.size() || !Body->IsSimulatingPhysics();
	Solver.P = Rules.Karma;
	if (bFirst)
	{
		Solver.Reset();
	}
	if (Body->IsSimulatingPhysics() && (Mass != Rules.Karma.Mass || Middle.X != Rules.Karma.MassCentre.X || Middle.Y != Rules.Karma.MassCentre.Y || Middle.Z != Rules.Karma.MassCentre.Z))
	{
		ArenaKarmaHull::Weigh(*Body, Rules, MeshOffset);
	}
}

#else

bool AArenaScriptHull::Make(const FUSObject&) { return false; }
void AArenaScriptHull::ReadNumbers(const FUSObject&) {}

#endif

void AArenaScriptHull::Put(const FVector& Origin, const FQuat& Turn)
{
	SetActorLocationAndRotation(Origin * S - Turn.RotateVector(MeshOffset), Turn, false, nullptr, ETeleportType::TeleportPhysics);
}

FVector AArenaScriptHull::GetOrigin() const
{
	return Body->GetComponentTransform().TransformPosition(MeshOffset) / S;
}

FQuat AArenaScriptHull::GetTurn() const
{
	return Body->GetComponentQuat();
}

FVector AArenaScriptHull::GetKarmaVelocity() const
{
	return Body->GetPhysicsLinearVelocity() / (S * Rules.TimeScale);
}

FVector AArenaScriptHull::GetKarmaSpin() const
{
	return Body->GetPhysicsAngularVelocityInRadians() / Rules.TimeScale;
}

void AArenaScriptHull::SetKarmaVelocity(const FVector& Velocity, const FVector& Spin)
{
	Body->SetPhysicsLinearVelocity(Velocity * (S * Rules.TimeScale));
	Body->SetPhysicsAngularVelocityInRadians(Spin * Rules.TimeScale);
}

bool AArenaScriptHull::IsAwake() const
{
	return !bAsleep;
}

void AArenaScriptHull::Wake()
{
	bAsleep = false;
	StillFor = 0.0;
	Body->WakeAllRigidBodies();
}

void AArenaScriptHull::Rest()
{
	StillFor = 0.0;
	bAsleep = true;
	Body->SetPhysicsLinearVelocity(FVector::ZeroVector);
	Body->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	Body->PutAllRigidBodiesToSleep();
}

TArray<UPrimitiveComponent*> AArenaScriptHull::GetParts() const
{
	TArray<UPrimitiveComponent*> Out(HitBoxes);
	if (Solid)
	{
		Out.Add(Solid);
	}
	return Out;
}

void AArenaScriptHull::OnHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	// (KarmaParamsCollision.KImpactThreshold: how fast the two come together there)
	const FVector Arm = FVector(Hit.ImpactPoint) - Body->GetCenterOfMass(), Speed = (LastVelocity + (LastSpin ^ Arm)) / (S * Rules.TimeScale);
	if (FMath::Abs(Speed | FVector(Hit.ImpactNormal)) > Rules.ImpactSpeed && Impacts.Num() < 4)
	{
		// (away from what it hit)
		const FVector Normal = FVector(Hit.ImpactNormal) * ((Hit.ImpactNormal | Arm) > 0.0 ? -1.0 : 1.0);
		Impacts.Add({ OtherActor, FVector(Hit.ImpactPoint) / S, Speed, Normal });
	}
}

// =============================================================================================
// What stands there and is a static mesh
// =============================================================================================

AArenaScriptSolid::AArenaScriptSolid()
{
	PrimaryActorTick.bCanEverTick = false;
	bReplicates = false;
	SpawnCollisionHandlingMethod = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Solid = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Solid"));
	Solid->SetMobility(EComponentMobility::Movable);
	Solid->SetHiddenInGame(true);
	Solid->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	RootComponent = Solid;
	Model = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Model"));
	Model->SetupAttachment(Solid);
	Model->SetHiddenInGame(true);
	Model->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

TArray<UPrimitiveComponent*> AArenaScriptSolid::GetParts(bool bLine) const
{
	if (HitBoxes.Num())
	{
		return TArray<UPrimitiveComponent*>(HitBoxes);
	}
	return { (bLine ? bModelLine : bModelBox) ? Model : Solid };
}

#if OPENUT2K4_USCRIPT_ENABLED
bool AArenaScriptSolid::Is(const FUSObject& Actor)
{
	using USValues::Read;
	const uint8 Drawn = Read<uint8>(&Actor, TEXT("DrawType"), 0);
	return Read<uint32>(&Actor, TEXT("bUseCylinderCollision")) == 0 && ((Drawn == 8 && Read<FUSObject*>(&Actor, TEXT("StaticMesh"))) || (Drawn == 2 && Read<FUSObject*>(&Actor, TEXT("Mesh")))); // (DT_StaticMesh, DT_Mesh)
}

bool AArenaScriptSolid::Follow(const FUSObject& Actor, USkeletalMesh* Skeletal)
{
	using USValues::Read;
	const FUSEngineProps& E = USProps();
	FUSObject& Its = const_cast<FUSObject&>(Actor);
	const bool bBones = Read<uint8>(&Actor, TEXT("DrawType"), 0) == 2;
	const FUSObject* const Now = Read<FUSObject*>(&Actor, bBones ? TEXT("Mesh") : TEXT("StaticMesh"));
	if (Now != Mesh)
	{
		Mesh = Now;
		for (UBoxComponent* const Box : HitBoxes)
		{
			Box->DestroyComponent();
		}
		HitBoxes.Reset();
	}
	else
	{
		Skeletal = nullptr;
	}
	if (bBones && Skeletal)
	{
		Solid->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Model->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		if (!Shape)
		{
			Shape = NewObject<UPoseableMeshComponent>(this);
			Shape->SetupAttachment(Solid);
			Shape->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Shape->SetHiddenInGame(true);
			Shape->RegisterComponent();
		}
		Shape->SetSkinnedAssetAndUpdate(Skeletal);
		bAny = ArenaHitBoxes::Attach(*Shape, HitBoxes);
		bBlocks = false;
	}
	else if (!bBones && Now != Drawn)
	{
		Drawn = Now;
		UStaticMesh* const Asset = Now ? ArenaRuntimeContent::LoadStaticMeshByObjectPath(Now->GetPathName()) : nullptr;
		Solid->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Solid->SetStaticMesh(Asset);
		bModelBox = bModelLine = false;
		UStaticMesh* const Simple = Asset ? ArenaRuntimeContent::LoadStaticMeshCollisionModel(Now->GetPathName(), bModelBox, bModelLine) : nullptr;
		Model->SetStaticMesh(Simple);
		if (!Simple || !ArenaHitBoxes::MeetShots(*Model))
		{
			bModelBox = bModelLine = false;
		}
		bAny = Asset && ArenaHitBoxes::MeetShots(*Solid);
		bBlocks = bKarma = false;
	}
	if (!bAny)
	{
		return false;
	}
	const FVector Where = E.Location.Get<FUSVector>(&Its).ToFVector();
	const FUSRotator Turn = E.Rotation.Get<FUSRotator>(&Its);
	const FVector Large = Read<FUSVector>(&Actor, TEXT("DrawScale3D"), FUSVector(1.f, 1.f, 1.f)).ToFVector() * Read<float>(&Actor, TEXT("DrawScale"), 1.f);
	if (Where != At || FIntVector(Turn.Pitch, Turn.Yaw, Turn.Roll) != Turned || Large != Size)
	{
		At = Where;
		Turned = FIntVector(Turn.Pitch, Turn.Yaw, Turn.Roll);
		Size = Large;
		const FQuat Q = USUnits::FromUE2(Turn).Quaternion();
		const FVector Pivot = Read<FUSVector>(&Actor, TEXT("PrePivot"), FUSVector(0.f, 0.f, 0.f)).ToFVector();
		SetActorTransform(FTransform(Q, (Where - Q.RotateVector(Pivot * Large)) * S, Large), false, nullptr, ETeleportType::TeleportPhysics);
	}
	if (const bool bNow = Read<uint32>(&Actor, TEXT("bBlockActors")) != 0; bNow != bBlocks)
	{
		bBlocks = bNow;
		Solid->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
		Model->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
		for (UBoxComponent* const Box : HitBoxes)
		{
			Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
		}
		if (bNow)
		{
			for (UPrimitiveComponent* const Part : GetParts(false))
			{
				ArenaHitBoxes::BlockPlayers(*Part);
			}
		}
	}
	if (const bool bNow = !bBones && Read<uint32>(&Actor, TEXT("bBlockKarma")) != 0; bNow != bKarma)
	{
		bKarma = bNow;
		for (UStaticMeshComponent* const Part : { Solid.Get(), Model.Get() })
		{
			const bool bThis = bNow && GetParts(false).Contains(Part);
			for (const ECollisionChannel Channel : { ECC_Vehicle, ECC_PhysicsBody, ECC_Destructible })
			{
				Part->SetCollisionResponseToChannel(Channel, bThis ? ECR_Block : ECR_Ignore);
			}
			if (Part->GetCollisionEnabled() != ECollisionEnabled::NoCollision)
			{
				Part->SetCollisionEnabled(bThis ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::QueryOnly);
			}
		}
	}
	return true;
}
#else
bool AArenaScriptSolid::Is(const FUSObject&) { return false; }
bool AArenaScriptSolid::Follow(const FUSObject&, USkeletalMesh*) { return false; }
#endif
