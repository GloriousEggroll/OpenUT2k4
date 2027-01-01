#include "ArenaHitBoxes.h"
#include "OpenUT2k4.h"
#include "ArenaAssets.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaVehicleShots.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaUE2World.h"
#include "Components/BoxComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Net/UE2NetActors.h"
#include "PhysicsEngine/BodySetup.h"

namespace ArenaHitBoxesLocal
{
	void MeetOnlyShots(UPrimitiveComponent& C)
	{
		C.SetCollisionObjectType(ECC_WorldDynamic);
		C.SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		C.SetCollisionResponseToAllChannels(ECR_Ignore);
		C.SetCollisionResponseToChannel(ECC_Weapon, ECR_Block);
		C.SetCollisionResponseToChannel(ECC_Projectile, ECR_Block);
		C.ComponentTags.AddUnique(ARENA_SHOT_BLOCKER_TAG);
		C.SetGenerateOverlapEvents(false);
		C.SetCanEverAffectNavigation(false);
	}

	/** A mesh that is there to be met and not to be seen. */
	UStaticMeshComponent* MakePart(UStaticMesh* Mesh, USceneComponent& At, AActor& Owner)
	{
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(&Owner);
		C->SetStaticMesh(Mesh);
		C->SetupAttachment(&At);
		C->SetVisibility(false);
		C->SetHiddenInGame(true);
		C->SetCastShadow(false);
		MeetOnlyShots(*C);
		return C;
	}

	bool HasTriangles(UStaticMesh* Mesh)
	{
		return Mesh && Mesh->GetBodySetup() && Mesh->GetBodySetup()->CollisionTraceFlag == CTF_UseComplexAsSimple;
	}
}

bool ArenaHitBoxes::Attach(USkinnedMeshComponent& Mesh, TArray<TObjectPtr<UBoxComponent>>& Out, AActor* Owner)
{
	bool bAny = false;
	for (const ArenaRuntimeSkeletal::FHitBox& Box : ArenaRuntimeSkeletal::GetHitBoxes(Mesh.GetSkinnedAsset()))
	{
		if (!Box.bShots || Mesh.GetBoneIndex(Box.Bone) == INDEX_NONE)
		{
			continue;
		}
		UBoxComponent* C = NewObject<UBoxComponent>(Owner ? Owner : Mesh.GetOwner());
		C->SetupAttachment(&Mesh, Box.Bone);
		C->SetRelativeLocation(Box.Center);
		C->SetBoxExtent(Box.Half);
		ArenaHitBoxesLocal::MeetOnlyShots(*C);
		C->SetHiddenInGame(true);
		C->RegisterComponent();
		Out.Add(C);
		bAny = true;
	}
	return bAny;
}

bool ArenaHitBoxes::MeetShots(UStaticMeshComponent& Mesh)
{
	UStaticMesh* Asset = Mesh.GetStaticMesh();
	if (!ArenaHitBoxesLocal::HasTriangles(Asset))
	{
		return false;
	}
	ArenaRuntimeContent::CookCollision({ Asset });
	ArenaHitBoxesLocal::MeetOnlyShots(Mesh);
	return true;
}

UStaticMeshComponent* ArenaHitBoxes::AttachCopy(UStaticMeshComponent& Mesh, AActor& Owner)
{
	UStaticMesh* Asset = Mesh.GetStaticMesh();
	if (!ArenaHitBoxesLocal::HasTriangles(Asset))
	{
		return nullptr;
	}
	ArenaRuntimeContent::CookCollision({ Asset });
	UStaticMeshComponent* C = ArenaHitBoxesLocal::MakePart(Asset, Mesh, Owner);
	C->RegisterComponent();
	return C;
}

UStaticMeshComponent* ArenaHitBoxes::AttachCylinder(USceneComponent& At, const FVector2D& Size, AActor& Owner)
{
	UStaticMeshComponent* C = ArenaHitBoxesLocal::MakePart(ArenaAssets::Cylinder(), At, Owner);
	C->SetUsingAbsoluteRotation(true);
	C->SetUsingAbsoluteScale(true);
	C->SetRelativeScale3D(FVector(Size.X, Size.X, Size.Y) * 2.0 * ArenaUE2World::Scale / 100.0); // (that one is 1 m wide and high)
	C->RegisterComponent();
	return C;
}

void ArenaHitBoxes::BlockPlayers(UPrimitiveComponent& Part)
{
	Part.SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	Part.CanCharacterStepUpOn = ECB_Yes;
}

bool ArenaHitBoxes::IsPart(const UPrimitiveComponent& Component)
{
	return Component.GetCollisionResponseToChannel(ECC_Weapon) == ECR_Block && Component.GetCollisionResponseToChannel(ECC_Visibility) == ECR_Ignore
		&& Component.GetCollisionResponseToChannel(ECC_WorldStatic) == ECR_Ignore;
}

bool ArenaHitBoxes::IsWall(const AActor* Other)
{
	const AUE2NetVehicle* Net = Cast<AUE2NetVehicle>(Other);
	return Net ? Net->bKarma : Other && (Other->IsA<AArenaONS_Vehicle>() || Other->IsA<AArenaONS_VehicleWreck>() || Other->IsA<AArenaVehicleShield>());
}

bool ArenaHitBoxes::Find(TConstArrayView<UPrimitiveComponent*> Parts, const FVector& From, const FVector& To, const FVector& Extent, double& OutTime, FVector& OutNormal)
{
	double Way = 0.0;
	const UPrimitiveComponent* Part = nullptr;
	if (!Touch(Parts, From, To, Extent, Way, OutNormal, &Part))
	{
		return false;
	}
	OutTime = FMath::Max(0.0, Way - (Extent.IsZero() && !Part->IsA<UStaticMeshComponent>() ? 0.5 : 4.0) * ArenaUE2World::Scale) / FVector::Dist(From, To);
	return true;
}

bool ArenaHitBoxes::Touch(TConstArrayView<UPrimitiveComponent*> Parts, const FVector& From, const FVector& To, const FVector& Extent, double& OutWay, FVector& OutNormal,
	const UPrimitiveComponent** OutPart)
{
	const double Length = FVector::Dist(From, To);
	bool bHit = false;
	for (UPrimitiveComponent* Part : Parts)
	{
		if (!Part || !Part->IsRegistered() || !Part->IsQueryCollisionEnabled() || Length <= 0.0
			|| FMath::PointDistToSegment(Part->Bounds.Origin, From, To) > Part->Bounds.SphereRadius + Extent.Size())
		{
			continue;
		}
		FHitResult Hit;
		const bool bMet = Extent.IsZero() ? Part->LineTraceComponent(Hit, From, To, FCollisionQueryParams(SCENE_QUERY_STAT(ArenaHitBoxes), true))
			: Part->SweepComponent(Hit, From, To, FQuat::Identity, FCollisionShape::MakeBox(Extent), true);
		// (what starts inside of it is on its way out)
		if (!bMet || Hit.bStartPenetrating)
		{
			continue;
		}
		if (!bHit || Hit.Time * Length < OutWay)
		{
			bHit = true;
			OutWay = Hit.Time * Length;
			OutNormal = Hit.ImpactNormal;
			if (OutPart)
			{
				*OutPart = Part;
			}
		}
	}
	return bHit;
}
