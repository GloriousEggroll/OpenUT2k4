#include "ArenaHits.h"
#include "ArenaONS_PowerNode.h"

#include "ArenaArt.h"
#include "ArenaCharacter.h"
#include "ArenaRuntimeContent.h"
#include "ArenaScriptEffects.h"
#include "ArenaSounds.h"
#include "ArenaTerrain.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaUserSettings.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponEffects.h"
#include "ArenaWorldZones.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstance.h"
#include "OpenUT2k4.h"

namespace ArenaHitsLocal
{
	using namespace ArenaHits;
	constexpr double S = ArenaUE2World::Scale;
	const FName SurfaceTag(TEXT("ArenaSurface"));

	/** HitEffect.GetHitEffect: one class for each ESurfaceTypes, in the order of that. */
	FString GetHitEffect(const AActor* Victim)
	{
		static const TCHAR* Names[] = { TEXT("HitEffectDefault"), TEXT("HitEffectRock"), TEXT("HitEffectDirt"), TEXT("HitEffectMetal"), TEXT("HitEffectWood"),
			TEXT("HitEffectPlant"), TEXT("HitEffectFlesh"), TEXT("HitEffectIce"), TEXT("HitEffectSnow"), TEXT("HitEffectWater"), TEXT("HitEffectGlass") };
		const int32 Surface = GetSurface(Victim);
		FArenaUE2ActorDesc Desc;
		return ArenaUE2Effects::GetClassDesc(TEXT("XWeapons.HitEffect"), Desc) ? Desc.Props.Str(Names[Surface < UE_ARRAY_COUNT(Names) ? Surface : 0]) : FString();
	}

	/** So near the viewer a hit is shown when somebody else fired (units). */
	double GetReach(EGun Gun)
	{
		return Gun == EGun::Minigun || Gun == EGun::MinigunBurst ? 2000.0 : Gun == EGun::AssaultRifle ? 4000.0 : 5000.0;
	}

	/** The way of the shot that water would stop it on; false where there's no such check. */
	bool GetWayToWater(UWorld* World, EGun Gun, const FShot& Shot, FVector& OutFrom)
	{
		if (Gun == EGun::Vehicle)
		{
			OutFrom = Shot.Start + (Shot.End - Shot.Start).GetSafeNormal() * 200.0 * S;
			return true;
		}
		if (Gun != EGun::AssaultRifle && Gun != EGun::Minigun && Gun != EGun::MinigunBurst)
		{
			return false;
		}
		// (not for one who shoots from the water)
		const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(World);
		const AArenaPhysicsVolume* Volume = Zones ? Zones->GetPhysicsVolumeAt(Shot.Start) : nullptr;
		OutFrom = Shot.Start;
		return !Volume || !Volume->bWaterVolume;
	}
}

void ArenaHits::SetSurface(AActor& Actor, int32 Surface)
{
	if (Surface > 0)
	{
		Actor.Tags.Add(FName(ArenaHitsLocal::SurfaceTag, Surface + 1));
	}
}

bool ArenaHits::IsPawn(const AActor* Actor)
{
	return Actor && Actor->IsA<APawn>() && !Actor->IsA<AArenaONS_PowerNode>();
}

int32 ArenaHits::GetSurface(const AActor* Actor)
{
	for (const FName Tag : Actor ? Actor->Tags : TArray<FName>())
	{
		if (Tag.GetComparisonIndex() == ArenaHitsLocal::SurfaceTag.GetComparisonIndex())
		{
			return FMath::Max(Tag.GetNumber() - 1, 0);
		}
	}
	return 0;
}

int32 ArenaHits::GetSurfaceAt(const FHitResult& Hit)
{
	UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(Hit.GetComponent());
	if (const UArenaTerrainFloor* Floor = Mesh ? Mesh->GetAssetUserData<UArenaTerrainFloor>() : nullptr)
	{
		return ArenaRuntimeContent::GetSurfaceType(Floor->GetMaterialAt(Hit.ImpactPoint));
	}
	int32 Section = 0;
	const FString Path = ArenaRuntimeContent::GetSourcePath(Mesh && Hit.FaceIndex != INDEX_NONE ? Mesh->GetMaterialFromCollisionFaceIndex(Hit.FaceIndex, Section) : nullptr);
	int32 Suffix = INDEX_NONE;
	return Path.IsEmpty() ? 0 : ArenaRuntimeContent::GetSurfaceType(Path.FindChar(TEXT('|'), Suffix) ? Path.Left(Suffix) : Path);
}

bool ArenaHits::Show(UWorld* World, EGun Gun, const FShot& Shot)
{
	using namespace ArenaHitsLocal;
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(World);
	if (!Effects)
	{
		return false;
	}
	UArenaScriptEffects::FActor Effect;
	Effect.Instigator = Shot.Shooter;
	Effect.Location = Shot.End;
	Effect.Rotation = Shot.Normal.Rotation();
	if (Gun == EGun::Sniper)
	{
		Effect.Class = TEXT("UTClassic.SniperWallHitEffect");
		Effect.Rotation = (-Shot.Normal).Rotation();
		const FVector From = Shot.Start / S;
		Effect.Values.Emplace(TEXT("FireStart"), FString::Printf(TEXT("(X=%f,Y=%f,Z=%f)"), From.X, From.Y, From.Z));
		return Shot.Normal.IsNearlyZero() || Effects->Spawn(Effect);
	}

	const APlayerController* Player = World->GetFirstPlayerController();
	const AActor* Viewer = Player ? Player->GetViewTarget() : nullptr;
	if (!Shot.bOwn && !(Viewer && FVector::DistSquared(Viewer->GetActorLocation(), Shot.End) < FMath::Square(GetReach(Gun) * S)))
	{
		return true;
	}
	const AActor* Other = Shot.Other;
	FVector Normal = Shot.Normal;
	if (!Shot.bFind && !Other && Normal.IsNearlyZero())
	{
		return true; // (UT2004 shows this one too, in the sky where the shot's range ends)
	}
	if (Shot.bFind)
	{
		// (only the level is looked at: a bullet in a vehicle counts as one in nothing)
		const FVector Offset = (Shot.Start - Shot.End).GetSafeNormal() * 20.0 * S;
		FHitResult Hit;
		const bool bHit = World->LineTraceSingleByChannel(Hit, Shot.End + Offset, Shot.End - Offset, ECC_WorldStatic, FCollisionQueryParams(SCENE_QUERY_STAT(ArenaHitsFind), false));
		Other = bHit ? Hit.GetActor() : nullptr;
		Normal = bHit ? FVector(Hit.ImpactNormal) : FVector::ZeroVector;
		Effect.Rotation = Normal.Rotation();
	}
	if (Gun == EGun::SpaceFighter)
	{
		if (Normal.IsNearlyZero())
		{
			return true;
		}
		Effect.Class = TEXT("UT2k4Assault.FX_PlasmaImpact");
		Effect.Location += Normal * 2.0 * S;
		TArray<UArenaScriptEffects::FCall> Then;
		if (Shot.Team == 0)
		{
			Then.Add({ TEXT("SetRedColor") });
		}
		Then.Add({ TEXT("SetScale"), {}, { 1.5f } });
		if (!Effects->Spawn(Effect, Then))
		{
			return false;
		}
		ArenaSounds::Play(World, ArenaArt::LoadOneShotSound(TEXT("Sounds/WeaponSounds/BioRifle_BioRifleGoo2")), Effect.Location, 0.3f);
		return true;
	}
	Effect.Class = Gun == EGun::MinigunBurst ? FString(TEXT("XEffects.ExploWallHit")) : GetHitEffect(Other);
	if (!Effects->Spawn(Effect))
	{
		return false;
	}
	FVector From, Place, WaterNormal;
	const UArenaWorldZoneSubsystem* Zones = UArenaUserSettings::Get()->EffectsDetail > 0 && GetWayToWater(World, Gun, Shot, From) ? UArenaWorldZoneSubsystem::Get(World) : nullptr;
	if (Zones && Zones->TraceWater(From, Shot.End, Place, WaterNormal))
	{
		Effect.Class = TEXT("XGame.BulletSplash");
		Effect.Location = Place;
		Effect.Rotation = FRotator(90.0, 0.0, 0.0);
		Effects->Spawn(Effect);
	}
	return true;
}

bool ArenaHits::Show(const AArenaWeapon& Weapon, uint8 Mode, const FHitResult* Hit, const FVector& End)
{
	const AArenaCharacter* Pawn = Weapon.GetArenaOwner();
	const ArenaWeaponEffects::FRules* Rules = Pawn && Mode < 2 && ArenaUE2Effects::IsAvailable() ? ArenaWeaponEffects::FindRules(Weapon) : nullptr;
	const ArenaWeaponEffects::FHeldRules* Held = Rules ? ArenaWeaponEffects::FindHeldRules(Rules->Attachment) : nullptr;
	if (!Held)
	{
		return false;
	}
	FShot Shot;
	Shot.Start = Pawn->GetPlace();
	Shot.End = End;
	Shot.Normal = Hit ? FVector(Hit->ImpactNormal) : FVector::ZeroVector;
	Shot.Other = Hit ? Hit->GetActor() : nullptr;
	Shot.Shooter = Pawn;
	Shot.bOwn = Pawn->IsPlayerControlled() && Pawn->IsLocallyControlled();
	if (Rules->Modes[Mode].IsA(TEXT("ClassicSniperFire")))
	{
		const bool bWall = Hit && (!Shot.Other || Shot.Other->IsRootComponentStatic());
		Shot.Start = Pawn->GetPawnViewLocation();
		Shot.End += bWall ? Shot.Normal * 2.0 * ArenaHitsLocal::S : FVector::ZeroVector;
		Shot.Normal = Hit ? Shot.Normal : (Shot.Start - End).GetSafeNormal();
		return Show(Weapon.GetWorld(), EGun::Sniper, Shot);
	}
	const bool bMinigun = Held->IsA(TEXT("MinigunAttachment"));
	if (!bMinigun && !(Held->IsA(TEXT("AssaultAttachment")) && Mode == 0))
	{
		return false;
	}
	// (InstantFire.DoTrace: players bleed, that is all)
	return Cast<AArenaCharacter>(Shot.Other) || Show(Weapon.GetWorld(), !bMinigun ? EGun::AssaultRifle : Mode == 0 ? EGun::Minigun : EGun::MinigunBurst, Shot);
}
