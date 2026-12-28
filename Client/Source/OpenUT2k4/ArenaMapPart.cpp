#include "ArenaMapPart.h"
#include "ArenaArt.h"
#include "ArenaArtItems.h"
#include "ArenaRuntimeContent.h"
#include "ArenaUE2World.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"

AArenaMapPart::AArenaMapPart()
{
	PrimaryActorTick.bCanEverTick = false;
	SetActorEnableCollision(false);
}

FTransform AArenaMapPart::MeshPlace(const FVector& Location, const FRotator& Rotation, const FVector& Offset, const FVector& Scale, const FVector& PrePivot)
{
	const FQuat Turn = Rotation.Quaternion();
	return FTransform(Turn, Location + (Offset - Turn.RotateVector(PrePivot * Scale)) * ArenaUE2World::Scale, Scale);
}

void AArenaMapPart::SetUpMesh(UMeshComponent& Mesh)
{
	Mesh.SetMobility(EComponentMobility::Movable);
	Mesh.SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh.SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	Mesh.SetGenerateOverlapEvents(false);
	Mesh.SetCanEverAffectNavigation(false);
}

AArenaMapPart* AArenaMapPart::Spawn(AActor& Owner, const TCHAR* Path, const FTransform& Place, bool bAcceptsProjectors)
{
	UStaticMesh* Static = ArenaArt::Load<UStaticMesh>(Path);
	USkeletalMesh* Skeletal = Static ? nullptr : ArenaArt::Load<USkeletalMesh>(Path);
	if (!Static && !Skeletal)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.Owner = &Owner;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AArenaMapPart* Part = Owner.GetWorld()->SpawnActor<AArenaMapPart>(StaticClass(), FTransform::Identity, Params);
	if (!Part)
	{
		return nullptr;
	}
	Part->bProjectors = bAcceptsProjectors;
	if (Static)
	{
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Part);
		C->SetStaticMesh(Static);
		for (int32 Slot = 0; Slot < C->GetNumMaterials(); ++Slot)
		{
			C->SetMaterial(Slot, ArenaRuntimeContent::GetMovableMaterial(C->GetMaterial(Slot)));
		}
		Part->Mesh = C;
	}
	else
	{
		UPoseableMeshComponent* C = NewObject<UPoseableMeshComponent>(Part);
		C->SetSkinnedAssetAndUpdate(Skeletal);
		C->bComponentUseFixedSkelBounds = true;
		Part->Mesh = C;
	}
	SetUpMesh(*Part->Mesh);
	Part->SetRootComponent(Part->Mesh);
	Part->Mesh->SetWorldTransform(Place);
	Part->Mesh->RegisterComponent();
	return Part;
}

void AArenaMapPart::SetSkin(int32 Slot, const TCHAR* Material)
{
	Mesh->SetMaterial(Slot, Material ? ArenaRuntimeContent::GetMovableMaterial(ArenaArtItems::LoadMaterial(Material)) : nullptr);
}

void AArenaMapPart::TurnBone(FName Bone, const FRotator& Turn, const FVector& Offset)
{
	UPoseableMeshComponent* Posed = Cast<UPoseableMeshComponent>(Mesh);
	const int32 Index = Posed ? Posed->GetBoneIndex(Bone) : INDEX_NONE;
	if (Index != INDEX_NONE && Posed->BoneSpaceTransforms.IsValidIndex(Index))
	{
		FTransform Pose = Posed->GetSkinnedAsset()->GetRefSkeleton().GetRefBonePose()[Index];
		Pose.AddToTranslation(Offset);
		Posed->BoneSpaceTransforms[Index] = FTransform(Turn) * Pose;
		Posed->MarkRefreshTransformDirty();
	}
}
