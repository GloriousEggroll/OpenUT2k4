#include "ArenaProjectileLook.h"
#include "ArenaArt.h"
#include "ArenaArtFX.h"
#include "ArenaBakedLight.h"
#include "ArenaEmitters.h"
#include "ArenaRuntimeContent.h"
#include "ArenaScriptEffects.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaViewShake.h"
#include "ArenaWeaponEffects.h"
#include "ArenaWorldZones.h"
#include "OpenUT2k4.h"
#include "Animation/AnimSequence.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"
#include "Net/UE2NetModContent.h"
#include "Net/UE2NetModWeapons.h"

namespace ArenaProjectileLookLocal
{
	constexpr double S = ArenaUE2World::Scale;
	const TCHAR* const YellowBolt = TEXT("XEffectMat.Link.LinkProjYellowFB");

	/** What a projectile's script spawns to follow it. How that is bound to it tells the class of the follower itself. */
	struct FRule
	{
		/** Its class, or the projectile's property that names it. */
		const TCHAR* Class;
		/** The script destroys it together with the projectile. Otherwise it only starts nothing new (mRegen = False, Kill). */
		bool bGoesAtOnce = false;
		/** So many units behind the projectile. */
		double Behind = 0.0;
		/** Only if the viewer is nearer than that when it appears (units, 0: always). */
		double ViewDistance = 0.0;
		bool bNotInWater = false;
		/** The projectile's property that names its skin. */
		const TCHAR* Skin = nullptr;
		/** It does not follow it, it stays where it was thrown. */
		bool bStays = false;
		/** The class with "Red" in its name is for that team (and for nobody's), the other team has one with "Blue". */
		bool bOfTeam = false;
	};
	/** Which light it is that a script lets its projectile keep. */
	enum class ELightOf : uint8 { All, OwnAndNear, Own };
	struct FRules
	{
		TArray<FRule, TInlineAllocator<2>> Followers;
		ELightOf Light = ELightOf::All;
		bool bFacesFlight = false;
		/** Its script starts the motor so many seconds after the shot, at the earliest and at the latest: what follows it comes only then. */
		FVector2D MotorDelay = FVector2D::ZeroVector;
		/** What flares up where the motor starts, and nothing is left of the body then. */
		const TCHAR* Ignition = nullptr;
	};

	/** A class, or the property of the projectile's that names it. */
	FString Resolve(const FString& Named, const FArenaUE2ActorDesc& Projectile)
	{
		return Named.Contains(TEXT(".")) ? Named : Projectile.Props.Str(Named);
	}

	/** By the class that spawns them; a class that overrides that has its own entry. */
	const FRules* FindRules(const TArray<FString>& Chain)
	{
		static const FRule Corona = { TEXT("XEffects.RocketCorona"), true };
		static const TMap<FString, FRules> Rules = {
			{ TEXT("RocketProj"), { { { TEXT("XEffects.RocketTrailSmoke") }, Corona }, ELightOf::OwnAndNear } },
			{ TEXT("SeekingRocketProj"), { { { TEXT("XEffects.RocketTrailSmoke") }, Corona }, ELightOf::OwnAndNear, true } },
			{ TEXT("ShockProjectile"), { { { TEXT("XEffects.ShockBall") } }, ELightOf::OwnAndNear } },
			{ TEXT("LinkProjectile"), { { { TEXT("XEffects.NewLinkTrail"), true } }, ELightOf::Own } },
			{ TEXT("FlakChunk"), { { { TEXT("XEffects.FlakTrail"), false, 0.0, 0.0, true } } } },
			{ TEXT("FlakShell"), { { { TEXT("XEffects.FlakShellTrail"), false, 0.0, 6000.0, true }, { TEXT("XEffects.FlakGlow"), true, 0.0, 0.0, true } } } },
			{ TEXT("Grenade"), { { { TEXT("XEffects.GrenadeSmokeTrail"), false, 0.0, 5500.0 } } } },
			{ TEXT("RedeemerProjectile"), { { { TEXT("XEffects.NewRedeemerTrail"), true, 40.0 } } } },
			{ TEXT("TransBeacon"), { { { TEXT("TransTrailClass") } } } },
			{ TEXT("TracerProjectile"), { { { TEXT("XEffects.FlakTrail"), false, 0.0, 0.0, true } } } },
			// Onslaught
			{ TEXT("ONSAVRiLRocket"), { { { TEXT("Onslaught.ONSAvrilSmokeTrail"), false, 15.0 }, Corona }, ELightOf::All, true } },
			{ TEXT("ONSAttackCraftMissle"), { { { TEXT("TrailClass"), false, 15.0 } }, ELightOf::All, true } },
			{ TEXT("ONSRocketProjectile"), { { { TEXT("Onslaught.ONSTankFireTrailEffect") }, Corona } } },
			{ TEXT("ONSMASRocketProjectile"), { { { TEXT("OnslaughtFull.ONSMASRocketTrailEffect") }, Corona }, ELightOf::All, true } },
			{ TEXT("ONSDualACRocket"), { { { TEXT("OnslaughtBP.ONSDualMissileSmokeTrail") } }, ELightOf::All, true, FVector2D(0.15, 0.3), TEXT("OnslaughtBP.ONSDualMissileIgnite") } },
			{ TEXT("ONSBomberRocketProjectile"), { { { TEXT("XEffects.RocketTrailSmoke") }, Corona }, ELightOf::All, true } },
			{ TEXT("ONSPlasmaProjectile"), { { { TEXT("PlasmaEffectClass"), true } } } },
			{ TEXT("ONSSkyMine"), { { { TEXT("ProjectileEffectClass"), true } }, ELightOf::OwnAndNear } },
			{ TEXT("ONSShockTankProjectile"), { { { TEXT("OnslaughtBP.ONSShockBall") } }, ELightOf::OwnAndNear } },
			{ TEXT("ONSRVWebProjectile"), { { { TEXT("ProjectileEffectClass"), true } } } },
			{ TEXT("ONSMortarShell"), { { { TEXT("XEffects.FlakShellTrail"), false, 0.0, 6000.0, true }, { TEXT("XEffects.FlakGlow"), true, 0.0, 0.0, true } } } },
			{ TEXT("ONSGrenadeProjectile"), { { { TEXT("XEffects.GrenadeSmokeTrail"), false, 0.0, 5500.0 },
				{ TEXT("Onslaught.ONSGrenadeBeaconRed"), true, 0.0, 0.0, false, nullptr, false, true } } } },
			{ TEXT("ONSBomb"), { { { TEXT("XEffects.GrenadeSmokeTrail"), false, 0.0, 5500.0 } } } },
			{ TEXT("ONSDecoy"), { { { TEXT("DecoyFlightSFXClass"), true }, { TEXT("DecoyLaunchSFXClass"), false, 0.0, 0.0, false, nullptr, true } } } },
			// monsters
			{ TEXT("KrallBolt"), { { { TEXT("XEffects.LinkProjEffect"), true, 0.0, 0.0, false, TEXT("TrailTex") } } } },
			{ TEXT("SkaarjProjectile"), { { { TEXT("SkaarjPack.SkaarjSparkles"), false, 0.0, 0.0, false, TEXT("Texture") } } } },
			{ TEXT("GasbagBelch"), { { { TEXT("SkaarjPack.BelchFlames") }, { TEXT("XEffects.RocketSmokeRing"), false, 0.0, 0.0, false, nullptr, true } } } },
			// Assault
			{ TEXT("PROJ_Sentinel_Laser"), { { { TEXT("LaserClass"), true } } } },
			{ TEXT("PROJ_LinkTurret_Plasma"), { { { TEXT("UT2k4AssaultFull.FX_LinkTurret_GreenPlasma"), true, 50.0 } } } },
			{ TEXT("PROJ_TurretSkaarjPlasma"), { { { TEXT("PlasmaClass"), true } } } },
			{ TEXT("FX_SpaceFighter_InstantHitLaser"), { { { TEXT("LaserClass"), true } } } },
			{ TEXT("PROJ_SpaceFighter_Rocket"), { { { TEXT("TrailClass"), true } }, ELightOf::All, true, FVector2D(0.33) } },
		};
		for (const FString& Class : Chain)
		{
			if (const FRules* Found = Rules.Find(Class))
			{
				return Found;
			}
		}
		return nullptr;
	}

	/** Whether the viewer is within so many units of a place. */
	bool IsViewerNear(const UWorld* World, const FVector& Place, double Units)
	{
		FVector View;
		return ArenaArtFX::GetViewLocation(World, View) && FVector::DistSquared(View, Place) < FMath::Square(Units * S);
	}

	/** Actor.AmbientSound: plays it where that is. Volume: another SoundVolume than that of its class (negative: that one). */
	void Sound(TWeakObjectPtr<AArenaAmbientSound>& Hum, USceneComponent* At, const FArenaUE2Props& P, int32 Volume = -1)
	{
		const auto Byte = [&P](const TCHAR* Name, double Default) { return uint8(FMath::Clamp(P.Num(Name, Default), 0.0, 255.0)); };
		if (const FString Path = P.Str(TEXT("AmbientSound")); At && !Path.IsEmpty())
		{
			AArenaAmbientSound::Play(Hum, *At, { Path, float(P.Num(TEXT("SoundRadius"), 64.0)), Volume < 0 ? Byte(TEXT("SoundVolume"), 128.0) : uint8(FMath::Min(Volume, 255)),
				Byte(TEXT("SoundPitch"), 64.0) });
		}
	}

	/** One of the ways a rotator can turn, at random. */
	double RandomTurn()
	{
		return FMath::FRand() * 360.0;
	}

	/** A material without the far side of what it is on, null if it shows only the near one anyway. */
	UMaterialInterface* WithoutFarSide(UMaterialInterface* Material, UObject* Outer)
	{
		UMaterialInstanceDynamic* Source = Cast<UMaterialInstanceDynamic>(Material);
		const FString Both = Source && Source->Parent ? Source->Parent->GetPathName() : FString();
		UMaterialInterface* Master = Both.EndsWith(TEXT("_2S")) ? LoadObject<UMaterialInterface>(nullptr, *Both.Replace(TEXT("_2S"), TEXT("")), nullptr, LOAD_NoWarn | LOAD_Quiet) : nullptr;
		UMaterialInstanceDynamic* Near = Master ? UMaterialInstanceDynamic::Create(Master, Outer) : nullptr;
		if (Near)
		{
			Near->CopyParameterOverrides(Source);
		}
		return Near;
	}

	/**
	 * EliteKrallBolt.PostBeginPlay gives the yellow material of the bolts another picture. That is the one of all of them: once an elite
	 * Krall has shot, the bolts of the others are blue too, and those of link guns that are linked.
	 */
	void RecolorBolts(const FString& Texture)
	{
		UMaterialInstanceDynamic* Bolt = Cast<UMaterialInstanceDynamic>(ArenaRuntimeContent::LoadMaterialByObjectPath(YellowBolt));
		if (UTexture2D* Picture = Bolt && !Texture.IsEmpty() ? ArenaRuntimeContent::LoadTextureByObjectPath(Texture, true) : nullptr)
		{
			ArenaRuntimeContent::SetMaterialTexture(*Bolt, TEXT("Base"), Picture);
		}
	}

	USkeletalMesh* LoadAnimated(const FString& Path)
	{
		if (Path.IsEmpty())
		{
			return nullptr;
		}
		UE2NetModContent::EnsureConverted(Path, TEXT("SkeletalMesh"));
		return ArenaArt::Load<USkeletalMesh>(UE2NetModWeapons::ArtPathOf(TEXT("SkeletalMeshes"), Path));
	}

	/** Projectile.RandSpin. */
	FRotator RandSpin(double Units)
	{
		const auto Axis = [Units] { return FMath::FRandRange(-Units, Units) * 360.0 / 65536.0; };
		return FRotator(Axis(), Axis(), Axis());
	}
}

FString UArenaProjectileLook::ClassOfStyle(FName Style)
{
	static const TMap<FName, FString> Classes = {
		{ TEXT("Rocket"), TEXT("XWeapons.RocketProj") },
		{ TEXT("PulseCore"), TEXT("XWeapons.ShockProjectile") },
		{ TEXT("LinkBolt"), TEXT("XWeapons.LinkProjectile") },
		{ TEXT("FlakChunk"), TEXT("XWeapons.FlakChunk") },
		{ TEXT("FlakShell"), TEXT("XWeapons.FlakShell") },
		{ TEXT("Grenade"), TEXT("XWeapons.Grenade") },
		{ TEXT("KrallBolt"), TEXT("SkaarjPack.KrallBolt") },
		{ TEXT("EliteKrallBolt"), TEXT("SkaarjPack.EliteKrallBolt") },
		{ TEXT("SkaarjBolt"), TEXT("SkaarjPack.SkaarjProjectile") },
		{ TEXT("IceSkaarjBolt"), TEXT("SkaarjPack.IceSkaarjProjectile") },
		{ TEXT("FireSkaarjBolt"), TEXT("SkaarjPack.FireSkaarjProjectile") },
		{ TEXT("GasbagBelch"), TEXT("SkaarjPack.GasbagBelch") },
	};
	return Classes.FindRef(Style);
}

void UArenaProjectileLook::Preload()
{
	using namespace ArenaProjectileLookLocal;
	const double Start = FPlatformTime::Seconds();
	const auto LoadPicture = [](const FString& Path)
	{
		if (!Path.IsEmpty() && !ArenaRuntimeContent::LoadTextureByObjectPath(Path, true))
		{
			ArenaRuntimeContent::LoadMaterialByObjectPath(Path);
		}
	};
	for (const TCHAR* Class : { TEXT("XWeapons.RocketProj"), TEXT("XWeapons.SeekingRocketProj"), TEXT("XWeapons.ShockProjectile"), TEXT("XWeapons.LinkProjectile"),
		TEXT("XWeapons.FlakChunk"), TEXT("XWeapons.FlakShell"), TEXT("XWeapons.Grenade"), TEXT("XWeapons.BioGlob"), TEXT("XWeapons.TransBeacon") })
	{
		FArenaUE2ActorDesc Desc;
		if (!ArenaUE2Effects::GetClassDesc(Class, Desc))
		{
			continue;
		}
		if (const FString Body = Desc.Props.Str(TEXT("Mesh")); LoadAnimated(Body))
		{
			ArenaArt::Load<UAnimSequence>(UE2NetModWeapons::AnimPrefixForMesh(Body) + TEXT("Hit"));
		}
		else
		{
			ArenaRuntimeContent::LoadStaticMeshByObjectPath(Desc.Props.Str(TEXT("StaticMesh")));
		}
		const FRules* Rules = FindRules(Desc.ClassChain);
		for (const FRule& Rule : Rules ? TArray<FRule>(Rules->Followers) : TArray<FRule>())
		{
			FArenaUE2ActorDesc Effect;
			if (!ArenaUE2Effects::GetClassDesc(Resolve(Rule.Class, Desc), Effect))
			{
				continue;
			}
			LoadPicture(Effect.Skins.Num() > 0 ? Effect.Skins[0] : Effect.Props.Str(TEXT("Texture")));
			for (const TSharedPtr<FJsonValue>& Ref : Effect.Props.Array(TEXT("Emitters")))
			{
				FString Kind;
				TArray<FString> Chain;
				FArenaUE2Props Part;
				if (Effect.GetSubobject(FArenaUE2Props::ToString(Ref), Kind, Chain, Part))
				{
					LoadPicture(Part.Str(TEXT("Texture")));
				}
			}
		}
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("ProjectileLook: what the weapons shoot loaded in %.2f s"), FPlatformTime::Seconds() - Start);
}

UArenaProjectileLook::UArenaProjectileLook()
{
	// after everything has moved; what follows it comes later still
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

UArenaProjectileLook* UArenaProjectileLook::Create(AActor& Projectile, const FString& UE2Class, const FShot& Shot)
{
	const UWorld* World = Projectile.GetWorld();
	FArenaUE2ActorDesc Desc;
	if (!World || World->GetNetMode() == NM_DedicatedServer || !ArenaUE2Effects::GetAnyClassDesc(UE2Class, Desc))
	{
		return nullptr;
	}
	UArenaProjectileLook* Look = NewObject<UArenaProjectileLook>(&Projectile);
	Look->AddTickPrerequisiteActor(&Projectile);
	Look->ClassPath = UE2Class;
	if (!Look->Build(Desc, Shot))
	{
		Look->DestroyComponent();
		return nullptr;
	}
	Look->RegisterComponent();
	Look->Place(0.f);
	return Look;
}

bool UArenaProjectileLook::Build(const FArenaUE2ActorDesc& Desc, const FShot& Shot)
{
	using namespace ArenaProjectileLookLocal;
	AActor& Owner = *GetOwner();
	const FArenaUE2Props& P = Desc.Props;
	const FRules* Rules = FindRules(Desc.ClassChain);
	Turn = Owner.GetActorRotation();
	Flight = Owner.GetActorForwardVector();
	Proportions = P.Vec(TEXT("DrawScale3D"), FVector::OneVector);
	ClassScale = DrawScale = Desc.DrawScale;
	Pivot = P.Vec(TEXT("PrePivot")) * S;
	CullDistance = float(P.Num(TEXT("CullDistance")) * S);
	ActorLook.Glow = uint8(FMath::Clamp(P.Num(TEXT("AmbientGlow")), 0.0, 255.0));
	ActorLook.bUnlit = P.Bool(TEXT("bUnlit"));
	ActorLook.bProjectors = P.Bool(TEXT("bAcceptsProjectors"), true);

	enum { None = 0, Picture = 1, Animated = 2, StaticMesh = 8 }; // EDrawType
	switch (P.Bool(TEXT("bHidden")) ? None : int32(P.Num(TEXT("DrawType"), Picture)))
	{
	case None:
		if (!Rules)
		{
			return false;
		}
		break;
	case Picture:
		Sprite = NewObject<UArenaActorSpriteComponent>(&Owner);
		if (!Sprite->SetSprite(P.Str(TEXT("Texture")), int32(P.Num(TEXT("Style"), 1.0))))
		{
			Sprite->DestroyComponent();
			return false;
		}
		Sprite->RegisterComponent();
		break;
	case Animated:
		if (!AddMesh(FString(), P.Str(TEXT("Mesh")), Desc.Skins))
		{
			return false;
		}
		break;
	case StaticMesh:
		// (LinkProjectile.LinkAdjust)
		if (!AddMesh(P.Str(TEXT("StaticMesh")), FString(), Shot.Links > 0 && Desc.IsA(TEXT("LinkProjectile")) ? TArray<FString>{ YellowBolt } : Desc.Skins))
		{
			return false;
		}
		if (Desc.IsA(TEXT("EliteKrallBolt")))
		{
			RecolorBolts(P.Str(TEXT("TrailTex")));
		}
		break;
	default:
		return false;
	}

	if (Mesh)
	{
		Mesh->SetOwnerNoSee(P.Bool(TEXT("bOwnerNoSee")));
	}
	Sound(Hum, Owner.GetRootComponent(), P);

	// ---- how it turns (PostBeginPlay) ----
	if (P.Bool(TEXT("bFixedRotationDir")))
	{
		TurnRate = P.Rot(TEXT("RotationRate"));
	}
	bFacesFlight = Rules && Rules->bFacesFlight;
	bTumbles = Desc.IsA(TEXT("Grenade"));
	bSticks = Desc.IsA(TEXT("ONSGrenadeProjectile"));
	bGoop = Desc.IsA(TEXT("BioGlob"));
	if (bGoop)
	{
		Fall();
		BothSides = Mesh ? Mesh->GetMaterial(0) : nullptr;
		NearSide = WithoutFarSide(BothSides, this);
	}
	if (bSticks || (bTumbles && !Shot.bNet))
	{
		TurnRate = RandSpin(25000.0); // (what a server throws starts to with its first bounce)
	}
	else if (Desc.IsA(TEXT("FlakShell")) || Desc.IsA(TEXT("ONSMortarShell")))
	{
		Turn.Roll = 180.0;
	}
	else if (Desc.IsA(TEXT("FlakChunk")))
	{
		Turn = FRotator(RandomTurn(), RandomTurn(), 0.0);
	}
	else if (Desc.IsA(TEXT("LinkProjectile")) || Desc.IsA(TEXT("KrallBolt")))
	{
		Turn.Roll = RandomTurn();
	}

	const FVector Here = Owner.GetActorLocation();
	const ELightOf LightRule = Rules ? Rules->Light : ELightOf::All;
	if (LightRule == ELightOf::All || Shot.bOwn || (LightRule == ELightOf::OwnAndNear && IsViewerNear(GetWorld(), Here, 3000.0)))
	{
		Light = ArenaUE2Looks::ReadLight(P);
		if (Shot.Links > 0)
		{
			Light.Hue = 40.f;
		}
	}
	MotorDelay = Rules ? float(FMath::FRandRange(Rules->MotorDelay.X, Rules->MotorDelay.Y)) : 0.f;
	if (MotorDelay > 0.f)
	{
		ShotBy = Shot;
	}
	else
	{
		AddFollowers(Desc, Shot);
	}
	return true;
}

bool UArenaProjectileLook::AddMesh(const FString& StaticMesh, const FString& AnimatedMesh, const TArray<FString>& Skins)
{
	AActor& Owner = *GetOwner();
	if (!AnimatedMesh.IsEmpty())
	{
		USkeletalMesh* Asset = ArenaProjectileLookLocal::LoadAnimated(AnimatedMesh);
		if (!Asset)
		{
			return false;
		}
		USkeletalMeshComponent* Comp = NewObject<USkeletalMeshComponent>(&Owner);
		Comp->SetSkeletalMeshAsset(Asset);
		Comp->bComponentUseFixedSkelBounds = true;
		Comp->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		Anims = UE2NetModWeapons::AnimPrefixForMesh(AnimatedMesh);
		Mesh = Comp;
	}
	else
	{
		UE2NetModContent::EnsureConverted(StaticMesh, TEXT("StaticMesh"));
		UStaticMesh* Asset = ArenaRuntimeContent::LoadStaticMeshByObjectPath(StaticMesh);
		if (!Asset)
		{
			return false;
		}
		UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(&Owner);
		Comp->SetStaticMesh(Asset);
		Mesh = Comp;
	}
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetGenerateOverlapEvents(false);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->SetCastShadow(false);
	Mesh->SetReceivesDecals(false);
	const TArray<UMaterialInterface*> Materials = UE2NetModWeapons::LoadSkins(Skins);
	for (int32 i = 0; i < Materials.Num() && i < Mesh->GetNumMaterials(); ++i)
	{
		if (Materials[i])
		{
			Mesh->SetMaterial(i, Materials[i]);
		}
	}
	Mesh->SetupAttachment(Owner.GetRootComponent());
	Mesh->SetUsingAbsoluteLocation(true);
	Mesh->SetUsingAbsoluteRotation(true);
	Mesh->SetUsingAbsoluteScale(true);
	Mesh->RegisterComponent();
	if (UArenaBakedLightSubsystem* Lights = ActorLook.bUnlit ? UArenaBakedLightSubsystem::Get(&Owner) : nullptr)
	{
		Lights->SetFullBright(Mesh, ActorLook.bProjectors ? EArenaSurfaceKind::Moving : EArenaSurfaceKind::Plain);
	}
	return true;
}

float UArenaProjectileLook::GetLength(const TCHAR* Sequence) const
{
	const UAnimSequence* Anim = Cast<USkeletalMeshComponent>(Mesh) ? ArenaArt::Load<UAnimSequence>(Anims + Sequence) : nullptr;
	return Anim ? Anim->GetPlayLength() : 0.f;
}

void UArenaProjectileLook::PlayAnim(const TCHAR* Sequence, bool bLoop, float Rate, const TCHAR* Next, float NextRate)
{
	USkeletalMeshComponent* Body = Cast<USkeletalMeshComponent>(Mesh);
	if (UAnimSequence* Anim = Body ? ArenaArt::Load<UAnimSequence>(Anims + Sequence) : nullptr)
	{
		Body->PlayAnimation(Anim, bLoop);
		Body->SetPlayRate(Rate);
	}
	NextAnim = Next;
	NextAnimRate = NextRate;
}

void UArenaProjectileLook::Fall()
{
	PlayAnim(TEXT("Flying"), true);
}

void UArenaProjectileLook::SetGoopLevel(int32 Level)
{
	SetDrawScale(ClassScale * FMath::Sqrt(double(Level)));
}

void UArenaProjectileLook::SetDrawScale(double NewScale)
{
	DrawScale = NewScale;
	if (bGoop)
	{
		const float Level = float(FMath::Square(GetGrowth()));
		SetLight(FMath::Min(100.f + 15.f * Level, 255.f), 1.7f + 0.2f * Level);
	}
}

void UArenaProjectileLook::SetSoundVolume(int32 Volume)
{
	PlaySoundOf(ClassPath, Hum, *GetOwner()->GetRootComponent(), Volume);
}

void UArenaProjectileLook::PlaySoundOf(const FString& UE2Class, TWeakObjectPtr<AArenaAmbientSound>& Hum, USceneComponent& At, int32 Volume)
{
	FArenaUE2ActorDesc Desc;
	if (ArenaUE2Effects::GetAnyClassDesc(UE2Class, Desc))
	{
		ArenaProjectileLookLocal::Sound(Hum, &At, Desc.Props, Volume);
	}
}

void UArenaProjectileLook::SetLight(float Brightness, float Radius)
{
	Light.Brightness = Brightness;
	Light.Radius = Radius;
}

void UArenaProjectileLook::AddFollowers(const FArenaUE2ActorDesc& Desc, const FShot& Shot)
{
	using namespace ArenaProjectileLookLocal;
	const FRules* Rules = FindRules(Desc.ClassChain);
	if (!Rules)
	{
		return;
	}
	const FVector Here = GetOwner()->GetActorLocation();
	const bool bWater = IsInWater();
	for (const FRule& Rule : Rules->Followers)
	{
		if ((Rule.bNotInWater && bWater) || (Rule.ViewDistance > 0.0 && !IsViewerNear(GetWorld(), Here, Rule.ViewDistance)))
		{
			continue;
		}
		FString Named(Rule.Class);
		if (Desc.IsA(TEXT("FX_SpaceFighter_InstantHitLaser")))
		{
			// (the Skaarj's fighters and turrets shoot plasma)
			FArenaUE2ActorDesc Shooter;
			const bool bKnown = Shot.From.IsValid() && ArenaUE2Effects::GetAnyClassDesc(UArenaScriptEffects::GetClassOf(*Shot.From), Shooter);
			Named = bKnown && (Shooter.IsA(TEXT("ASVehicle_SpaceFighter_Skaarj")) || Shooter.IsA(TEXT("ASTurret"))) ? TEXT("PlasmaClass") : TEXT("LaserClass");
		}
		if (Rule.bOfTeam && Shot.Team == 1)
		{
			Named.ReplaceInline(TEXT("Red"), TEXT("Blue"), ESearchCase::CaseSensitive);
		}
		const FString Class = Resolve(Named, Desc);
		if (Rule.bStays)
		{
			ArenaUE2Effects::SpawnEmitter(GetWorld(), Class, Here, Turn);
			continue;
		}
		FFollower F;
		F.bGoesAtOnce = Rule.bGoesAtOnce;
		F.Behind = Rule.Behind * S;
		F.bNotInWater = Rule.bNotInWater;
		Follow(Desc, Class, Rule.Skin ? Desc.Props.Str(Rule.Skin) : FString(), F, Shot);
	}
}

void UArenaProjectileLook::StartMotor()
{
	using namespace ArenaProjectileLookLocal;
	MotorDelay = 0.f;
	FArenaUE2ActorDesc Desc;
	if (!ArenaUE2Effects::GetAnyClassDesc(ClassPath, Desc))
	{
		return;
	}
	AddFollowers(Desc, ShotBy);
	if (const FRules* Rules = FindRules(Desc.ClassChain); Rules && Rules->Ignition)
	{
		if (const FVector Here = GetOwner()->GetActorLocation(); IsViewerNear(GetWorld(), Here, 3000.0))
		{
			ArenaUE2Effects::SpawnEmitter(GetWorld(), Rules->Ignition, Here, Turn);
		}
		if (Mesh)
		{
			Mesh->DestroyComponent();
			Mesh = nullptr;
		}
	}
}

void UArenaProjectileLook::Adjust(AArenaEmitter& Emitter, const FArenaUE2ActorDesc& Desc, const FArenaUE2ActorDesc& Projectile, const FShot& Shot)
{
	using namespace ArenaProjectileLookLocal;
	const FVector Here = Emitter.GetActorLocation();
	const auto SetColor = [&Emitter](int32 Index, int32 Point, int32 R, int32 G, int32 B)
	{
		if (FArenaParticleParams* P = Emitter.GetEmitterParams(Index); P && P->ColorScale.Points.IsValidIndex(Point))
		{
			P->ColorScale.Points[Point].Value = FLinearColor(R / 255.f, G / 255.f, B / 255.f, P->ColorScale.Points[Point].Value.A);
		}
	};
	const auto SetSize = [&Emitter](int32 Index, double Min, double Max)
	{
		if (FArenaParticleParams* P = Emitter.GetEmitterParams(Index))
		{
			P->StartSizeMin.X = Min;
			P->StartSizeMax.X = Max;
		}
	};
	if (Desc.IsA(TEXT("NewLinkTrail")))
	{
		if (FArenaParticleParams* Puffs = Shot.Links > 0 ? Emitter.GetEmitterParams(1) : nullptr)
		{
			// MakeYellow
			for (int32 i = 1; i <= 2 && i < Puffs->ColorScale.Points.Num(); ++i)
			{
				Puffs->ColorScale.Points[i].Value.R = 1.f;
			}
		}
		// Delay: the shooter shall not have it in their face
		const double Way = Shot.From.IsValid() ? FVector::Dist(Here, Shot.From->GetActorLocation()) / S : 0.0;
		const double Delay = !Shot.bOwn ? 0.0 : !Shot.bNet ? 0.1 : Way < 100.0 ? 0.1 - Way / 1000.0 : 0.0;
		for (int32 i = 0; i < 2 && Delay > 0.0; ++i)
		{
			if (FArenaParticleParams* Part = Emitter.GetEmitterParams(i))
			{
				Part->InitialDelayRange = FVector2D(Delay);
				Emitter.ResetEmitter(i);
			}
		}
	}
	else if (Desc.IsA(TEXT("ShockBall")) && !IsViewerNear(Emitter.GetWorld(), Here, 4000.0))
	{
		Emitter.SetEmitterDisabled(2, true);
	}
	else if (Desc.IsA(TEXT("ONSShockBall")) && !IsViewerNear(Emitter.GetWorld(), Here, 6000.0))
	{
		for (const int32 i : { 0, 1, 2, 6 })
		{
			Emitter.SetEmitterDisabled(i, true);
		}
	}
	else if (Desc.IsA(TEXT("FX_SpaceFighter_Rocket_Trail")) && Shot.Team == 0)
	{
		Emitter.SetTexture(0, TEXT("AS_FX_TX.Trails.Trail_Red"));
		SetColor(1, 0, 200, 64, 64);
		SetColor(1, 1, 200, 64, 64);
	}
	else if (Desc.IsA(TEXT("FX_Laser_Blue")))
	{
		// SetScale, SetRedColor
		const bool bSentinel = Projectile.IsA(TEXT("PROJ_Sentinel_Laser")), bRed = bSentinel ? Projectile.IsA(TEXT("PROJ_Sentinel_Laser_Red")) : Shot.Team == 0;
		const double Size = bSentinel ? 0.67 : 1.5, Length = bSentinel ? 0.67 : 6.0;
		SetSize(0, 150.0 * Size, 150.0 * Size);
		SetSize(1, 30.0 * Size, 30.0 * Size);
		if (FArenaParticleParams* Flare = Emitter.GetEmitterParams(0))
		{
			Flare->StartLocationOffset.X = 150.0 * Size * Length * S;
		}
		if (FArenaParticleParams* Beam = Emitter.GetEmitterParams(1))
		{
			Beam->StartLocationOffset.X = (-120.0 - 30.0 * Size * Length) * S;
			if (Beam->BeamEndPoints.Num() > 0)
			{
				Beam->BeamEndPoints[0].Min.X = Beam->BeamEndPoints[0].Max.X = 600.0 * Size * Length * S;
			}
		}
		for (int32 i = 0; i < 4 && bRed; ++i)
		{
			SetColor(i / 2, i % 2, 200, 80, 48);
		}
	}
	else if (Desc.IsA(TEXT("FX_SpaceFighter_SkaarjPlasma")))
	{
		if (Projectile.IsA(TEXT("PROJ_TurretSkaarjPlasma_Red")) || (Projectile.IsA(TEXT("FX_SpaceFighter_InstantHitLaser")) && Shot.Team == 0))
		{
			// SetRedColor
			SetColor(0, 0, 255, 64, 0);
			SetColor(0, 1, 255, 64, 0);
			SetColor(1, 0, 255, 128, 96);
			SetColor(1, 1, 255, 64, 48);
			SetColor(2, 0, 200, 64, 64);
			SetColor(2, 1, 200, 64, 64);
		}
	}
	else if (Desc.IsA(TEXT("FX_LinkTurret_GreenPlasma")))
	{
		if (Shot.Links <= 0)
		{
			// SetGreenColor
			SetColor(0, 0, 96, 200, 64);
			SetColor(0, 1, 96, 200, 64);
			SetColor(1, 0, 128, 200, 96);
			SetColor(1, 1, 64, 160, 48);
			SetColor(2, 0, 64, 200, 48);
			SetColor(2, 1, 64, 200, 48);
			return;
		}
		// SetYellowColor, SetSize
		SetColor(0, 0, 160, 192, 64);
		SetColor(0, 1, 160, 192, 64);
		SetColor(1, 0, 160, 192, 64);
		SetColor(1, 1, 96, 128, 32);
		SetColor(2, 0, 96, 144, 48);
		SetColor(2, 1, 96, 144, 48);
		const double Size = 1.0 + ArenaWeaponEffects::LinkScale(Shot.Links);
		SetSize(0, 80.0 * Size, 96.0 * Size);
		SetSize(1, 12.0 * Size, 28.0 * Size);
		SetSize(2, 1.5 * Size, 1.5 * Size);
		if (FArenaParticleParams* Smoke = Emitter.GetEmitterParams(1))
		{
			Smoke->LifetimeRange = FVector2D(1.7 * Size);
		}
		if (FArenaParticleParams* Body = Emitter.GetEmitterParams(2))
		{
			Body->StartSizeMin.Y = Body->StartSizeMax.Y = Body->StartSizeMin.Z = Body->StartSizeMax.Z = 3.0 * Size;
		}
	}
}

void UArenaProjectileLook::Follow(const FArenaUE2ActorDesc& Projectile, const FString& UE2Class, const FString& Skin, FFollower F, const FShot& Shot)
{
	using namespace ArenaProjectileLookLocal;
	AActor& Owner = *GetOwner();
	FArenaUE2ActorDesc Desc;
	if (!ArenaUE2Effects::GetAnyClassDesc(UE2Class, Desc))
	{
		return;
	}
	const FArenaUE2Props& P = Desc.Props;
	constexpr int32 PhysTrailer = 10;
	F.bTrailer = int32(P.Num(TEXT("Physics"))) == PhysTrailer;
	F.bSameRotation = P.Bool(TEXT("bTrailerSameRotation"));
	const FVector Here = Owner.GetActorLocation();
	if (Desc.IsA(TEXT("Emitter")) || Desc.IsA(TEXT("xEmitter")))
	{
		F.Behind = F.bTrailer ? 0.0 : F.Behind;
		AArenaEmitter* E = ArenaUE2Effects::SpawnEmitter(GetWorld(), UE2Class, Here - Turn.Vector() * F.Behind, Turn, 0.f, Skin);
		if (!E)
		{
			return;
		}
		E->AddTickPrerequisiteComponent(this);
		F.Emitter = E;
		F.bOwnerNoSee = P.Bool(TEXT("bOwnerNoSee"));
		Sound(F.Hum, E->GetRootComponent(), P);
		Adjust(*E, Desc, Projectile, Shot);
	}
	else
	{
		UArenaActorSpriteComponent* Comp = NewObject<UArenaActorSpriteComponent>(&Owner);
		if (!Comp->SetSprite(P.Str(TEXT("Texture")), int32(P.Num(TEXT("Style"), 1.0))))
		{
			Comp->DestroyComponent();
			return;
		}
		Comp->RegisterComponent();
		F.Behind = !F.bTrailer ? F.Behind : F.bSameRotation ? P.Num(TEXT("Mass")) * S : 0.0;
		F.Sprite = Comp;
		F.DrawScale = Desc.DrawScale;
		F.DrawScale3D = P.Vec(TEXT("DrawScale3D"), FVector::OneVector);
		F.bFlares = Desc.IsA(TEXT("RocketCorona"));
	}
	Followers.Add(F);
}

bool UArenaProjectileLook::IsInWater() const
{
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this);
	const AArenaPhysicsVolume* Volume = Zones ? Zones->GetPhysicsVolumeAt(GetOwner()->GetActorLocation()) : nullptr;
	return Volume && Volume->bWaterVolume;
}

void UArenaProjectileLook::SetStrand(const FVector* End)
{
	// (UT2004 does that natively: the effect's part is off in its class, and its end is told as a place in the world)
	constexpr int32 BeamSubEmitterIndex = 2;
	for (const FFollower& F : Followers)
	{
		AArenaEmitter* Emitter = F.Emitter.Get();
		FArenaParticleParams* Beam = Emitter ? Emitter->GetEmitterParams(BeamSubEmitterIndex) : nullptr;
		if (!Beam || Beam->BeamEnd != FArenaParticleParams::EBeamEnd::Absolute || Beam->BeamEndPoints.Num() == 0)
		{
			continue;
		}
		Emitter->SetEmitterDisabled(BeamSubEmitterIndex, !End);
		if (End)
		{
			Beam->BeamEndPoints[0].Min = Beam->BeamEndPoints[0].Max = *End;
		}
	}
}

void UArenaProjectileLook::HitWall(bool bStays, const FVector& Normal)
{
	if (bStays)
	{
		StopTrails();
		TurnRate = FRotator::ZeroRotator;
	}
	if (bStays && bGoop)
	{
		// Landed, and AnimEnd: from a ceiling it hangs down, on a wall it slides
		Turn = Normal.Rotation();
		Turn.Roll += 180.0;
		PlayAnim(TEXT("Hit"), false, 1.f, Normal.Z < -0.7 ? TEXT("Drip") : Normal.Z < 0.5 ? TEXT("Slide") : nullptr, Normal.Z < -0.7 ? 0.66f : 1.f);
	}
	if (bSticks && !bStays)
	{
		TurnRate = ArenaProjectileLookLocal::RandSpin(100000.0); // (ONSGrenadeProjectile.HitWall)
	}
	if (bTumbles)
	{
		// Grenade.HitWall
		TurnRate = bStays ? FRotator::ZeroRotator : ArenaProjectileLookLocal::RandSpin(100000.0);
		TurnRate.Roll = 0.0;
		if (bStays)
		{
			Turn.Pitch = Turn.Roll = 0.0;
			Pivot.Z = -1.5 * ArenaProjectileLookLocal::S;
		}
	}
}

void UArenaProjectileLook::StopTrails()
{
	for (int32 i = Followers.Num() - 1; i >= 0; --i)
	{
		if (!Followers[i].bGoesAtOnce)
		{
			if (AArenaEmitter* E = Followers[i].Emitter.Get())
			{
				E->Kill();
			}
			Followers.RemoveAt(i);
		}
	}
}

void UArenaProjectileLook::ShowFarSide(const FVector& Here)
{
	if (!NearSide)
	{
		return;
	}
	// The original draws the triangles in the order of the mesh, here from the back of the glob (-X) to its front, and each writes its
	// depth: what comes later and lies behind is not drawn. So the far side is there for those who see its front, not its back.
	FVector View;
	if (ArenaArtFX::GetViewLocation(GetWorld(), View))
	{
		UMaterialInterface* Now = ((View - Here) | Turn.Vector()) > 0.0 ? BothSides : NearSide;
		if (Mesh->GetMaterial(0) != Now)
		{
			Mesh->SetMaterial(0, Now);
		}
	}
}

void UArenaProjectileLook::Place(float DeltaTime)
{
	using namespace ArenaProjectileLookLocal;
	const AActor& Owner = *GetOwner();
	const FVector Here = Owner.GetActorLocation();
	Flight = Owner.GetVelocity().GetSafeNormal(UE_SMALL_NUMBER, Flight);
	if (bFacesFlight)
	{
		const FRotator Ahead = Flight.Rotation();
		Turn = FRotator(Ahead.Pitch, Ahead.Yaw, Turn.Roll);
	}
	Turn = (Turn + TurnRate * DeltaTime).GetNormalized();
	const USceneComponent* Under = Owner.GetRootComponent() ? Owner.GetRootComponent()->GetAttachParent() : nullptr;
	if (Under && Under == RidesOn.Get())
	{
		Turn = (Under->GetComponentQuat() * RideTurn).Rotator(); // (what it sticks to takes it round)
	}
	else if (Under)
	{
		RideTurn = Under->GetComponentQuat().Inverse() * Turn.Quaternion();
	}
	RidesOn = Under;
	const FQuat Turned = Turn.Quaternion();
	const FVector Scale = Proportions * DrawScale;
	if (Mesh)
	{
		Mesh->SetWorldTransform(FTransform(Turned, Here - Turned.RotateVector(Pivot * Scale), Scale));
		ShowFarSide(Here);
	}
	if (Sprite)
	{
		Sprite->Show(Here, 1.0, Scale);
	}
	if (FVector View; CullDistance > 0.f && ArenaArtFX::GetViewLocation(GetWorld(), View))
	{
		const double FOV = AArenaPlayerCameraManager::GetFOV43(GetWorld());
		for (UPrimitiveComponent* Comp : { static_cast<UPrimitiveComponent*>(Mesh), static_cast<UPrimitiveComponent*>(Sprite) })
		{
			if (Comp)
			{
				Comp->SetVisibility(!ArenaUE2World::IsTooFar(Comp->Bounds.GetBox(), CullDistance, View, FOV));
			}
		}
	}
	const APlayerController* Viewer = GetWorld()->GetFirstPlayerController();
	const bool bLooksThrough = Viewer && Viewer->GetViewTarget() == &Owner;
	for (FFollower& F : Followers)
	{
		const FVector At = Here - Turned.GetForwardVector() * F.Behind;
		if (AArenaEmitter* E = F.Emitter.Get())
		{
			if (F.bOwnerNoSee)
			{
				E->SetActorHiddenInGame(bLooksThrough);
			}
			E->SetActorLocationAndRotation(At, F.bTrailer ? (F.bSameRotation ? Turned : (-Flight).ToOrientationQuat()) : Turned);
			E->SetOwnerVelocity(Owner.GetVelocity());
		}
		else if (UArenaActorSpriteComponent* Comp = F.Sprite.Get())
		{
			if (F.bFlares && DeltaTime > 0.f)
			{
				F.DrawScale = F.bShrinks ? FMath::Max(F.DrawScale - DeltaTime * 12.0, 0.9) : FMath::Min(F.DrawScale + DeltaTime * 12.0, 1.5);
				F.bShrinks |= F.DrawScale >= 1.5;
			}
			Comp->Show(At, F.DrawScale, F.DrawScale3D);
		}
	}
}

void UArenaProjectileLook::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (MotorDelay > 0.f && (MotorDelay -= DeltaTime) <= 0.f)
	{
		StartMotor();
	}
	if (const USkeletalMeshComponent* Body = NextAnim ? Cast<USkeletalMeshComponent>(Mesh) : nullptr; Body && !Body->IsPlaying())
	{
		PlayAnim(NextAnim, false, NextAnimRate);
	}
	Place(DeltaTime);
	// PhysicsVolumeChange
	if (Followers.ContainsByPredicate([](const FFollower& F) { return F.bNotInWater && !F.bGoesAtOnce; }) && IsInWater())
	{
		StopTrails();
	}
}

void UArenaProjectileLook::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Reason == EEndPlayReason::Destroyed)
	{
		if (AArenaAmbientSound* Loop = Hum.Get())
		{
			Loop->Destroy();
		}
		for (const FFollower& F : Followers)
		{
			if (AArenaEmitter* E = F.Emitter.Get())
			{
				if (F.bGoesAtOnce || bGoesAtOnce)
				{
					E->Destroy();
				}
				else
				{
					E->Kill();
				}
			}
		}
	}
	Followers.Reset();
	Super::EndPlay(Reason);
}
