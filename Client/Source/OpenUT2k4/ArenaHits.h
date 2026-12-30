#pragma once

#include "CoreMinimal.h"

class AActor;
class AArenaWeapon;
class UWorld;
struct FHitResult;

/**
 * Where UT2004's instant shots end. What a rocket leaves is in the code of the rocket, but a bullet has no class of its own: the gun
 * that fired it, or what the others see of that gun, says what is spawned at its end, for whom, and whether it splashed into water on
 * the way (MinigunAttachment and AssaultAttachment.ThirdPersonEffects, WeaponAttachment.CheckForSplash, ONSWeapon.SpawnHitEffects,
 * WA_Turret_Minigun, WA_SpaceFighter.PlayFireFX, ClassicSniperFire.DoTrace). Those rules are here. The effects themselves, with their
 * sounds, lights and marks, run as UT2004's own code (UArenaScriptEffects).
 */
namespace ArenaHits
{
	enum class EGun : uint8
	{
		AssaultRifle,
		Minigun,
		/** Its second mode, whose bullets burst. */
		MinigunBurst,
		/** A machine gun on a vehicle (ONSWeapon's InstantFireMode). */
		Vehicle,
		TurretMinigun,
		SpaceFighter,
		/** ClassicSniperFire: SniperWallHitEffect, for players too. */
		Sniper
	};

	struct FShot
	{
		/** The middle of the pawn that fired it, or where a vehicle's gun is. */
		FVector Start = FVector::ZeroVector;
		FVector End = FVector::ZeroVector;
		/** Of what it hit, zero: nothing. */
		FVector Normal = FVector::ZeroVector;
		const AActor* Other = nullptr;
		/** A server says where it ended, and no more: what is there is for its clients to find (xWeaponAttachment.GetHitInfo). */
		bool bFind = false;
		/** Who fired it: a pawn or a server's vehicle. */
		const AActor* Shooter = nullptr;
		/** It is the viewer's own. */
		bool bOwn = false;
		int32 Team = 0;
	};
	/** False: none of this can be shown, the caller shows something itself. */
	OPENUT2K4_API bool Show(UWorld* World, EGun Gun, const FShot& Shot);
	/** The same for a shot of one of our weapons that ends at End. Hit: what it hit, null if it's nothing. False also for a gun without such rules. */
	OPENUT2K4_API bool Show(const AArenaWeapon& Weapon, uint8 Mode, const FHitResult* Hit, const FVector& End);

	/** Whether that is a Pawn for UT2004 too: a power node or core is one here only for the damage it takes. */
	OPENUT2K4_API bool IsPawn(const AActor* Actor);

	/** Actor.SurfaceType (ESurfaceTypes), which an actor of the map has as a tag when it isn't the default. */
	OPENUT2K4_API void SetSurface(AActor& Actor, int32 Surface);
	OPENUT2K4_API int32 GetSurface(const AActor* Actor);
	/** Material.SurfaceType of what a line has hit there (its query must have asked for the index of the face); 0 for whatever has none. */
	OPENUT2K4_API int32 GetSurfaceAt(const FHitResult& Hit);
}
