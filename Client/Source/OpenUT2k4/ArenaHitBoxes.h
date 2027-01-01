#pragma once

#include "CoreMinimal.h"

class AActor;
class UBoxComponent;
class UPrimitiveComponent;
class USceneComponent;
class USkinnedMeshComponent;
class UStaticMeshComponent;

/**
 * What a shot meets of a skeletal mesh of UT2004 that isn't a player: not its triangles, but the boxes that its mesh has on some
 * of its bones (a tank: one for the hull, one for the turret that turns with it). Measured on nine vehicles with traces from six
 * sides: these boxes and nothing else, also where the mesh names a static mesh for its collisions. Of a static mesh (a wreck) it
 * meets the triangles. A mesh without boxes (a ball turret's) is met at its actor's collision cylinder.
 */
namespace ArenaHitBoxes
{
	/**
	 * Puts a mesh's boxes on its bones. Shots and projectiles meet them, and players if BlockPlayers says so. They are parts of
	 * Owner (null: of whom the mesh belongs to), which is what is hit then. False: it has none.
	 */
	OPENUT2K4_API bool Attach(USkinnedMeshComponent& Mesh, TArray<TObjectPtr<UBoxComponent>>& Out, AActor* Owner = nullptr);
	/** Shots and projectiles meet the triangles of that mesh. False: it has none for that. */
	OPENUT2K4_API bool MeetShots(UStaticMeshComponent& Mesh);
	/** The same with a part of Owner that is where the mesh is, and is not seen. Null: it has none for that. */
	OPENUT2K4_API UStaticMeshComponent* AttachCopy(UStaticMeshComponent& Mesh, AActor& Owner);
	/** An upright cylinder about that place as a part of Owner, not seen either: a radius, and half its height, in units of UE2. */
	OPENUT2K4_API UStaticMeshComponent* AttachCylinder(USceneComponent& At, const FVector2D& Size, AActor& Owner);
	/**
	 * Players are held by that part, too, and may stand on it. (Measured on five vehicles, turned any way: UT2004 moves a player's box
	 * against the same boxes as a shot, turned with the vehicle, and no others.)
	 */
	OPENUT2K4_API void BlockPlayers(UPrimitiveComponent& Part);
	/** Is it one of these: there to be met, never to be seen? */
	OPENUT2K4_API bool IsPart(const UPrimitiveComponent& Component);
	/**
	 * Where something meets the first of these on its way (0 .. 1). Extent: half its size, or zero. UE2 says it does a little
	 * before the box: 0.5 units for a line (4 before the triangles of a static mesh), 4 for something with a size.
	 */
	OPENUT2K4_API bool Find(TConstArrayView<UPrimitiveComponent*> Parts, const FVector& From, const FVector& To, const FVector& Extent, double& OutTime, FVector& OutNormal);
	/** How far it is until something touches the first of these (cm), without such a distance. */
	OPENUT2K4_API bool Touch(TConstArrayView<UPrimitiveComponent*> Parts, const FVector& From, const FVector& To, const FVector& Extent, double& OutWay, FVector& OutNormal,
		const UPrimitiveComponent** OutPart = nullptr);
	/**
	 * What moves by Karma is a wall to a projectile (HitWall, with its normal and the vehicle: a grenade explodes, goop sticks to it);
	 * players, turrets and whatever else is in the way are touched (ProcessTouch). Measured with eleven kinds of targets.
	 */
	OPENUT2K4_API bool IsWall(const AActor* Other);
}
