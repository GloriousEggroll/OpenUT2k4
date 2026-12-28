#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaMapPart.generated.h"

class UMeshComponent;

/**
 * A mesh that belongs to something of a UT2004 map but is an actor of its own there (the shield and the energy of a power
 * core, the pad under a flag): it is lit for itself.
 */
UCLASS(NotPlaceable, Transient)
class OPENUT2K4_API AArenaMapPart : public AActor
{
	GENERATED_BODY()

public:
	AArenaMapPart();
	/** Path: "StaticMeshes/..." or "SkeletalMeshes/...", shown like a UE2 actor's mesh. Null when it is missing. */
	static AArenaMapPart* Spawn(AActor& Owner, const TCHAR* Path, const FTransform& Place, bool bAcceptsProjectors = true);
	/** Null: the mesh's own material. */
	void SetSkin(int32 Slot, const TCHAR* Material);
	/** Turns a bone of a skeletal mesh about itself, after moving it by Offset (cm). */
	void TurnBone(FName Bone, const FRotator& Turn, const FVector& Offset = FVector::ZeroVector);

	/** Where UE2 draws an actor's mesh, (vertex - PrePivot) * DrawScale turned and moved with the actor (cm; Offset and PrePivot in UE2 units). */
	static FTransform MeshPlace(const FVector& Location, const FRotator& Rotation, const FVector& Offset, const FVector& Scale, const FVector& PrePivot);
	/** A mesh that is only looked at. */
	static void SetUpMesh(UMeshComponent& Mesh);

	UPROPERTY() TObjectPtr<UMeshComponent> Mesh;
	bool bProjectors = true;
	/** bUseDynamicLights: lights that move, and those of the level's objects, shine on it. */
	bool bMovingLights = false;
	bool bUnlit = false;
};
