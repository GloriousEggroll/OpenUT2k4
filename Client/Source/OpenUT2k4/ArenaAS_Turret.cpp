#include "ArenaAS_Turret.h"
#include "ArenaGameMode.h"
#include "Net/UE2ServerWorld.h"
#include "ArenaGameRules.h"

#include "OpenUT2k4.h"
#include "ArenaArt.h"
#include "ArenaAS_Objective.h"
#include "ArenaAssets.h"
#include "ArenaBeams.h"
#include "ArenaCharacter.h"
#include "ArenaDamage.h"
#include "ArenaFX.h"
#include "ArenaGameState.h"
#include "ArenaHitBoxes.h"
#include "ArenaLocalMessages.h"
#include "ArenaMover.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPlaceView.h"
#include "ArenaPlayerController.h"
#include "ArenaProjectile.h"
#include "ArenaRuntimeContent.h"
#include "ArenaSPData.h"
#include "ArenaScriptEffects.h"
#include "ArenaSounds.h"
#include "ArenaUE2World.h"
#include "ArenaWeaponActors.h"
#include "Animation/AnimSequence.h"
#include "Camera/CameraTypes.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/DamageEvents.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"
#include "UScript/ArenaUScript.h"
#include "UScript/UScriptCore.h"
#include "UScript/UScriptRuntime.h"

int32 AArenaAS_Turret::NumShots = 0;
int32 AArenaAS_Turret::NumDestroyed = 0;

namespace ArenaASTurretLocal
{
	constexpr float S = ArenaUE2World::Scale;

	FString Default(FUSClass* Class, const TCHAR* Key)
	{
		FUSObject* Def = Class ? Class->GetDefaultObject() : nullptr;
		FString Name = Key;
		int32 Index = 0, Bracket = INDEX_NONE;
		if (Name.FindChar(TEXT('['), Bracket))
		{
			Index = FCString::Atoi(*Name.Mid(Bracket + 1));
			Name.LeftInline(Bracket);
		}
		FUSProperty* P = Def && Def->Data ? Def->FindProperty(FName(*Name)) : nullptr;
		if (!P || Index >= P->ArrayDim)
		{
			return FString();
		}
		const uint8* Value = Def->Data + P->Offset + Index * P->ElementSize;
		if (P->Type == EUSType::Byte)
		{
			return FString::FromInt(*Value);
		}
		FString Out;
		P->ExportText(Out, Value, true);
		int32 Quote = INDEX_NONE;
		if (Out.FindChar(TEXT('\''), Quote) && Out.EndsWith(TEXT("'")))
		{
			Out = Out.Mid(Quote + 1, Out.Len() - Quote - 2);
		}
		return Out == TEXT("None") ? FString() : Out;
	}

	FUSClass* FindClass(const FString& Name)
	{
		if (Name.IsEmpty())
		{
			return nullptr;
		}
		if (Name.Contains(TEXT(".")))
		{
			return FUSRuntime::Get().FindClass(Name);
		}
		for (const TCHAR* Pkg : { TEXT("UT2k4Assault"), TEXT("UT2k4AssaultFull") })
		{
			if (FUSClass* C = FUSRuntime::Get().FindClass(FString(Pkg) + TEXT(".") + Name))
			{
				return C;
			}
		}
		return nullptr;
	}

	bool IsA(FUSClass* Class, const TCHAR* Name)
	{
		for (FUSClass* C = Class; C; C = C->GetSuperClass())
		{
			if (C->GetName().Equals(Name, ESearchCase::IgnoreCase))
			{
				return true;
			}
		}
		return false;
	}

	FString Content(const FString& ObjectPath, const TCHAR* Folder)
	{
		FString Pkg, Rest;
		if (ObjectPath.IsEmpty() || !ObjectPath.Split(TEXT("."), &Pkg, &Rest))
		{
			return FString();
		}
		return FString::Printf(TEXT("%s/%s/%s"), Folder, *Pkg, *Rest.Replace(TEXT("."), TEXT("_")));
	}

	FVector Vec(const FString& Text)
	{
		FVector V = FVector::ZeroVector;
		FParse::Value(*Text, TEXT("X="), V.X);
		FParse::Value(*Text, TEXT("Y="), V.Y);
		FParse::Value(*Text, TEXT("Z="), V.Z);
		return V;
	}

	float Num(FUSClass* Class, const TCHAR* Key, float Fallback)
	{
		const FString T = Default(Class, Key);
		return T.IsEmpty() ? Fallback : FCString::Atof(*T);
	}

	bool Bool(FUSClass* Class, const TCHAR* Key)
	{
		return Default(Class, Key).Equals(TEXT("True"), ESearchCase::IgnoreCase);
	}

	float RotDeg(float Units) { return FRotator::NormalizeAxis(Units * 360.f / 65536.f); }
}

FString ArenaASTurret::KillText(const FArenaASTurretDesc& Desc, const FString& Victim)
{
	// "Class'UT2k4Assault.DamTypeSentinelLaser'" -> package UT2k4Assault, section DamTypeSentinelLaser
	FString DamType = Desc.DamageType;
	int32 Quote = INDEX_NONE;
	if (DamType.FindChar(TEXT('\''), Quote))
	{
		DamType = DamType.Mid(Quote + 1).Replace(TEXT("'"), TEXT(""));
	}
	DamType.ReplaceInline(TEXT("\""), TEXT(""));
	FString Text, Pkg, Class;
	if (!DamType.Split(TEXT("."), &Pkg, &Class) || !ArenaLocalMessages::Localize(Pkg, Class, TEXT("DeathString"), Text) || Text.IsEmpty())
	{
		Text = TEXT("%o was killed by %k.");
	}
	Text.ReplaceInline(TEXT("%k"), *Desc.DisplayName);
	Text.ReplaceInline(TEXT("%o"), *Victim);
	return Text;
}

bool ArenaASTurret::DescribeFactory(const FString& FactoryClass, const FString& VehicleClassOverride, FArenaASTurretDesc& Out)
{
	using namespace ArenaASTurretLocal;
	if (!ArenaUScript::EnsureRuntime())
	{
		return false;
	}
	FUSClass* Factory = FindClass(FactoryClass);
	FString VehicleName = VehicleClassOverride;
	if (VehicleName.IsEmpty())
	{
		VehicleName = Default(Factory, TEXT("VehicleClass"));
	}
	if (VehicleName.IsEmpty())
	{
		VehicleName = Default(Factory, TEXT("VehicleClassStr"));
	}
	FUSClass* Vehicle = FindClass(VehicleName);
	if (!Vehicle || !(IsA(Vehicle, TEXT("ASTurret")) || IsA(Vehicle, TEXT("ASVehicle_Sentinel"))))
	{
		return false;
	}
	Out.ClassName = Vehicle->GetName();
	Out.ClassPath = Vehicle->GetPathName();
	Out.DisplayName = Default(Vehicle, TEXT("VehicleNameString"));
	if (Out.DisplayName.IsEmpty())
	{
		Out.DisplayName = Out.ClassName;
	}
	const FString TeamText = Default(Factory, TEXT("VehicleTeam"));
	Out.Team = TeamText.IsEmpty() ? 1 : FMath::Clamp(FCString::Atoi(*TeamText), 0, 1);
	const float Health = Num(Factory, TEXT("VehicleHealth"), 0.f);
	Out.Health = Health >= 1.f ? Health : Num(Vehicle, TEXT("Health"), 500.f);
	Out.LinkHeal = Num(Factory, TEXT("VehicleLinkHealMult"), 0.f);
	const bool bSentinel = IsA(Vehicle, TEXT("ASVehicle_Sentinel"));
	Out.bKeepsOut = bSentinel && Bool(Factory, TEXT("bSpawnCampProtection"));
	Out.bLocked = Bool(Factory, TEXT("bVehicleTeamLock"));
	Out.bUnlocks = Bool(Factory, TEXT("bEnter_TeamUnlocks"));
	Out.bAuto = bSentinel || Bool(Vehicle, TEXT("bAutoTurret"));
	Out.bManned = !Bool(Vehicle, TEXT("bNonHumanControl")) && !bSentinel;
	Out.GunMesh = Content(Default(Vehicle, TEXT("Mesh")), TEXT("SkeletalMeshes"));
	Out.GunScale = Num(Vehicle, TEXT("DrawScale"), 1.f);
	const auto GlowOf = [](FUSClass* Class) { return uint8(FMath::Clamp(Num(Class, TEXT("AmbientGlow"), 0.f), 0.f, 254.f)); };
	Out.Glow[0] = GlowOf(Vehicle);
	if (const float Own = Num(Factory, TEXT("VehicleAmbientGlow"), 0.f); Own > 0.f)
	{
		Out.Glow[0] = uint8(FMath::Min(Own, 254.f));
	}
	// (UE2 draws a mesh at -PrePivot in its own, scaled frame)
	if (FUSClass* Base = FindClass(Default(Vehicle, TEXT("TurretBaseClass"))))
	{
		const FString DT = Default(Base, TEXT("DrawType"));
		Out.bBaseSkeletal = DT == TEXT("2") || DT.Contains(TEXT("DT_Mesh"));
		Out.BaseMesh = Out.bBaseSkeletal ? Content(Default(Base, TEXT("Mesh")), TEXT("SkeletalMeshes")) : Content(Default(Base, TEXT("StaticMesh")), TEXT("StaticMeshes"));
		Out.BaseScale = Num(Base, TEXT("DrawScale"), 1.f);
		Out.Glow[1] = GlowOf(Base);
		Out.BaseOffset = Vec(Default(Base, TEXT("PrePivot"))) * -S * Out.BaseScale;
	}
	if (FUSClass* Swivel = FindClass(Default(Vehicle, TEXT("TurretSwivelClass"))))
	{
		Out.bSwivelSkeletal = Default(Swivel, TEXT("DrawType")) == TEXT("2") || Default(Swivel, TEXT("DrawType")).Contains(TEXT("DT_Mesh"));
		Out.SwivelMesh = Out.bSwivelSkeletal ? Content(Default(Swivel, TEXT("Mesh")), TEXT("SkeletalMeshes")) : Content(Default(Swivel, TEXT("StaticMesh")), TEXT("StaticMeshes"));
		Out.SwivelScale = Num(Swivel, TEXT("DrawScale"), 1.f);
		Out.Glow[2] = GlowOf(Swivel);
		Out.SwivelOffset = Vec(Default(Swivel, TEXT("PrePivot"))) * -S * Out.SwivelScale;
	}
	Out.bDeploys = bSentinel;
	Out.OpenCloseSound = Default(Vehicle, TEXT("OpenCloseSound"));
	Out.PitchUp = FMath::Clamp(RotDeg(Num(Vehicle, TEXT("PitchUpLimit"), 18000.f)), 5.f, 89.f);
	Out.PitchDown = FMath::Clamp(RotDeg(Num(Vehicle, TEXT("PitchDownLimit"), 49153.f)), -89.f, -5.f);
	Out.EntryRadius = Num(Vehicle, TEXT("EntryRadius"), 120.f) * S;
	Out.Size = FVector2D(Num(Vehicle, TEXT("CollisionRadius"), 80.f), Num(Vehicle, TEXT("CollisionHeight"), 80.f)) * S;
	Out.ShieldEnergy = Num(Vehicle, TEXT("Energy"), 0.f);
	Out.RechargeWait = Num(Vehicle, TEXT("RechargeWait"), 4.f);
	Out.RechargeTime = FMath::Max(0.1f, Num(Vehicle, TEXT("RechargeSpeed"), 10.f));
	Out.Looks = bSentinel ? EArenaTurretLooks::Around : IsA(FindClass(Default(Vehicle, TEXT("AutoTurretControllerClass"))), TEXT("LinkTurretController"))
		? EArenaTurretLooks::ToAndFro : EArenaTurretLooks::UpAndDown;
	const FVector ProjOffset = Vec(Default(Vehicle, TEXT("VehicleProjSpawnOffset")));
	// the weapon: DefaultWeaponClassName -> FireModeClass[0] -> its projectile (TeamProjectileClasses / ProjectileClass)
	FUSClass* Weapon = FindClass(Default(Vehicle, TEXT("DefaultWeaponClassName")));
	FUSClass* Mode = FindClass(Default(Weapon, TEXT("FireModeClass[0]")));
	Out.AttachmentClass = Default(Weapon, TEXT("AttachmentClass"));
	if (Mode)
	{
		Out.FireInterval = FMath::Max(0.05f, Num(Mode, TEXT("FireRate"), 0.25f));
		Out.bHitscan = Bool(Mode, TEXT("bInstantHit"));
		Out.Spread = Num(Mode, TEXT("Spread"), 0.f);
		const FVector ModeOffset = Vec(Default(Mode, TEXT("ProjSpawnOffset")));
		Out.MuzzleOffset = (ProjOffset.IsNearlyZero() ? ModeOffset : ProjOffset) * S;
		Out.FireSound = Default(Mode, TEXT("FireSound"));
		Out.FireVolume = Num(Mode, TEXT("TransientSoundVolume"), 0.5f);
		Out.FireRadius = Num(Mode, TEXT("TransientSoundRadius"), 400.f);
		Out.bTwin = IsA(Mode, TEXT("FM_BallTurret_Fire"));
		Out.HoldTime = Bool(Mode, TEXT("bFireOnRelease")) ? Num(Mode, TEXT("MaxHoldTime"), 0.f) : 0.f;
		if (Out.bHitscan)
		{
			Out.DamageMin = Num(Mode, TEXT("DamageMin"), 0.f);
			Out.Damage = FMath::Max(Num(Mode, TEXT("DamageMax"), 0.f), Out.DamageMin);
			Out.Range = Num(Mode, TEXT("TraceRange"), 10000.f) * S;
			Out.DamageType = Default(Mode, TEXT("DamageType"));
		}
		if (FUSClass* Beam = Out.bHitscan ? FindClass(Default(Mode, TEXT("BeamEffectClass"))) : nullptr)
		{
			// (the shot itself does nothing: its beam does)
			Out.BeamClass = Default(Beam, TEXT("IonEffectClass"));
			Out.Damage = Num(Beam, TEXT("Damage"), 150.f);
			Out.DamageRadius = Num(Beam, TEXT("DamageRadius"), 2000.f) * S;
			Out.DamageType = Default(Beam, TEXT("DamageType"));
			Out.FireSound = Default(Beam, TEXT("FireSound"));
			Out.FireVolume = Num(Beam, TEXT("TransientSoundVolume"), 1.f);
			Out.FireRadius = Num(Beam, TEXT("TransientSoundRadius"), 2000.f);
		}
		for (int32 i = 0; i < UE_ARRAY_COUNT(Out.ProjectileClass) && !Out.bHitscan; ++i)
		{
			FString ProjName = Default(Mode, *FString::Printf(TEXT("TeamProjectileClasses[%d]"), i));
			if (ProjName.IsEmpty())
			{
				ProjName = Default(Mode, TEXT("ProjectileClass"));
			}
			if (FUSClass* Proj = FindClass(ProjName))
			{
				Out.Damage = Num(Proj, TEXT("Damage"), 20.f);
				if (IsA(Proj, TEXT("PROJ_LinkTurret_Plasma")))
				{
					// (the others hurt nothing but what they hit)
					Out.DamageRadius = Num(Proj, TEXT("DamageRadius"), 0.f) * S;
					Out.BlastShare = 0.5f;
					Out.OnVehicles = Num(Proj, TEXT("VehicleDamageMult"), 1.f);
				}
				Out.Momentum = Num(Proj, TEXT("MomentumTransfer"), 0.f) / 100.f * S; // (what it does to a player, who weighs 100)
				Out.ProjSpeed = Num(Proj, TEXT("Speed"), 4000.f) * S;
				Out.ProjMaxSpeed = Num(Proj, TEXT("MaxSpeed"), 4000.f) * S;
				Out.ProjThrust = AArenaProjectile::GetThrust([Proj](const TCHAR* Class) { return IsA(Proj, Class); }, [Proj](const TCHAR* Property) { return Num(Proj, Property, 0.f); }) * S;
				Out.ProjLifeSpan = Num(Proj, TEXT("LifeSpan"), 3.f);
				Out.ProjRadius = Num(Proj, TEXT("CollisionRadius"), 0.f) * S;
				Out.ProjectileClass[i] = Proj->GetPathName();
				Out.DamageType = Default(Proj, TEXT("MyDamageType"));
			}
		}
	}
	// ... and its other one
	FUSClass* Other = FindClass(Default(Weapon, TEXT("FireModeClass[1]")));
	FArenaASTurretDesc::FHeld& Held = Out.Held;
	if (IsA(Other, TEXT("LinkFire")))
	{
		Held.Beam = Default(Other, TEXT("BeamEffectClass"));
		Held.DamageType = Default(Other, TEXT("DamageType"));
		Held.Damage = Num(Other, TEXT("Damage"), 9.f);
		Held.VehicleDamage = Num(Other, TEXT("VehicleDamageMult"), 1.f);
		Held.Momentum = Num(Other, TEXT("MomentumTransfer"), 0.f) / 100.f * S;
		Held.Interval = FMath::Max(0.02f, Num(Other, TEXT("FireRate"), 0.12f));
		Held.Range = Num(Other, TEXT("TraceRange"), 1100.f) * S;
		Held.Hums = { Default(Other, TEXT("BeamSounds[0]")), Default(Other, TEXT("BeamSounds[1]")), Default(Other, TEXT("BeamSounds[2]")), Default(Other, TEXT("BeamSounds[3]")) };
		Held.HumVolume = uint8(Num(Other, TEXT("LinkVolume"), 0.f));
		Held.LinkedShot = Default(Mode, TEXT("LinkedFireSound"));
	}
	else if (IsA(Other, TEXT("FM_Turret_AltFire_Shield")))
	{
		Held.Power = FMath::RoundToInt(Num(FindClass(Default(Other, TEXT("AmmoClass"))), TEXT("InitialAmount"), 0.f));
		Held.Cost = FMath::RoundToInt(Num(Other, TEXT("AmmoPerFire"), 0.f));
		Held.Step = FMath::Max(0.02f, Num(Other, TEXT("AmmoRegenTime"), 0.2f));
		Held.FireSound = Default(Other, TEXT("FireSound"));
		Held.Hums = { Default(Other, TEXT("ChargingSound")) };
	}
	Out.Color = Out.Team == 0 ? FLinearColor(1.f, 0.35f, 0.25f) : FLinearColor(0.3f, 0.55f, 1.f);
	if (Out.ClassName.Contains(TEXT("Link")))
	{
		Out.Color = FLinearColor(0.3f, 1.f, 0.3f);
	}
	// (ASVehicleFactory.VehicleSpawned: Child.SightRadius = AIVisibilityDist)
	Out.SightRange = Num(Factory, TEXT("AIVisibilityDist"), 15000.f) * S;
	Out.BotSightRange = Num(Vehicle, TEXT("SightRadius"), 25000.f) * S;
	// (Controller.AcquisitionYawRate; measured: both ways at once, without a start or a stop)
	Out.TurnRate = RotDeg(Num(FindClass(Default(Vehicle, TEXT("AutoTurretControllerClass"))), TEXT("AcquisitionYawRate"), bSentinel ? 10000.f : 20000.f));
	return true;
}

// =================================================================================================
// AArenaAS_TurretController
// =================================================================================================

int32 AArenaAS_TurretController::TeamOf(const AController* C)
{
	const AArenaAS_TurretController* T = Cast<AArenaAS_TurretController>(C);
	return T ? T->Team : ArenaTeam::None;
}

FString AArenaAS_TurretController::KillText(const AController* C, const FString& Victim, FString& OutKillerName)
{
	const AArenaAS_TurretController* TC = Cast<AArenaAS_TurretController>(C);
	if (!TC)
	{
		return FString();
	}
	if (const AArenaAS_Turret* T = TC->Turret.Get())
	{
		OutKillerName = T->GetTurretDesc().DisplayName;
		return ArenaASTurret::KillText(T->GetTurretDesc(), Victim);
	}
	FArenaASTurretDesc None;
	None.DisplayName = OutKillerName = TEXT("a turret");
	return ArenaASTurret::KillText(None, Victim);
}

// =================================================================================================
// AArenaAS_Turret
// =================================================================================================

AArenaAS_Turret::AArenaAS_Turret()
{
	PrimaryActorTick.bCanEverTick = true;
	Solid = CreateDefaultSubobject<UCapsuleComponent>(TEXT("Solid"));
	Solid->InitCapsuleSize(70.f, 90.f);
	Solid->SetCollisionProfileName(TEXT("Pawn"));
	Solid->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	RootComponent = Solid;
	bReplicates = true;
	AutoPossessAI = EAutoPossessAI::Disabled;
}

void AArenaAS_Turret::InitTurret(const FArenaASTurretDesc& InDesc)
{
	Desc = InDesc;
	Team = Desc.Team;
	bTeamLocked = Desc.bLocked;
	Health = Desc.Health;
	Energy = Desc.ShieldEnergy;
	HeldPower = Desc.Held.Power;
}

void AArenaAS_Turret::BeginPlay()
{
	Super::BeginPlay();
	HomeTransform = GetActorTransform();
	RestRotation = GetActorRotation();
	AimRotation = ScanRotation = FRotator(0.f, RestRotation.Yaw, 0.f);
	// what blocks the way: about as big as the gun
	if (const USkeletalMesh* M = Desc.GunMesh.IsEmpty() ? nullptr : ArenaArt::Load<USkeletalMesh>(Desc.GunMesh))
	{
		const FVector Extent = M->GetBounds().BoxExtent * Desc.GunScale;
		Solid->SetCapsuleSize(FMath::Clamp(float(FMath::Max(Extent.X, Extent.Y)) * 0.7f, 40.f, 250.f), FMath::Clamp(float(Extent.Z), 50.f, 300.f));
	}
	SetByScript(Show(UArenaScriptEffects::ETurret::Ready));
	if (!Desc.FireSound.IsEmpty())
	{
		FireSoundAsset = ArenaRuntimeContent::LoadSoundByObjectPath(Desc.FireSound);
	}
	if (!Desc.OpenCloseSound.IsEmpty())
	{
		OpenCloseSoundAsset = ArenaRuntimeContent::LoadSoundByObjectPath(Desc.OpenCloseSound);
	}
	if (HasAuthority() && GetWorld())
	{
		// the instigator of its own shots (UE2 AutoTurretController): its team, its kills
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		P.ObjectFlags |= RF_Transient;
		AutoController = GetWorld()->SpawnActor<AArenaAS_TurretController>(AArenaAS_TurretController::StaticClass(), GetActorTransform(), P);
		if (AutoController)
		{
			AutoController->Team = Team;
			AutoController->Turret = this;
		}
	}
}

void AArenaAS_Turret::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Show(UArenaScriptEffects::ETurret::Gone);
	if (AutoController)
	{
		AutoController->Destroy();
		AutoController = nullptr;
	}
	Super::EndPlay(EndPlayReason);
}

float AArenaAS_Turret::PlayTurretAnim(const TCHAR* Seq, bool bLoop, float Rate)
{
	float Length = 0.f;
	for (USkeletalMeshComponent* C : { GunComp.Get(), BaseSkel.Get(), SwivelSkel.Get() })
	{
		USkeletalMesh* M = C ? C->GetSkeletalMeshAsset() : nullptr;
		if (!M)
		{
			continue;
		}
		// the mesh's own animation set (the importer names it after the mesh: Animations/<Pkg>/<Mesh>_<Seq>)
		FString Path = C == GunComp ? Desc.GunMesh : (C == BaseSkel ? Desc.BaseMesh : Desc.SwivelMesh);
		Path = Path.Replace(TEXT("SkeletalMeshes/"), TEXT("Animations/")) + TEXT("_") + Seq;
		UAnimSequence* A = ArenaArt::Load<UAnimSequence>(Path);
		if (A && A->GetSkeleton() == M->GetSkeleton())
		{
			C->PlayAnimation(A, bLoop);
			C->SetPlayRate(Rate);
			Length = FMath::Max(Length, A->GetPlayLength());
		}
	}
	return Length;
}

bool AArenaAS_Turret::Show(UArenaScriptEffects::ETurret What, const FHitResult* Hit)
{
	UArenaScriptEffects* Effects = GetWorld() ? UArenaScriptEffects::Get(GetWorld()) : nullptr;
	return Effects && Effects->RunTurret(*this, What, Hit);
}

void AArenaAS_Turret::SetByScript(bool bNow)
{
	bByScript = bNow;
	// (what shots meet then are the boxes and triangles of its three parts)
	Solid->SetCollisionResponseToChannel(ECC_Weapon, bNow ? ECR_Ignore : ECR_Block);
	Solid->SetCollisionResponseToChannel(ECC_Projectile, bNow ? ECR_Ignore : ECR_Block);
	if (!bNow && !GunRoot)
	{
		BuildModel();
		const int32 Was = DeployState;
		DeployState = -1;
		SetDeployState(Desc.bDeploys ? Was : 0);
	}
}

void AArenaAS_Turret::SetDeployState(int32 NewState)
{
	if (NewState == DeployState)
	{
		return;
	}
	DeployState = NewState;
	DeployStateTime = GetWorld()->GetTimeSeconds();
	if (!Desc.bDeploys)
	{
		return;
	}
	if (bByScript)
	{
		// (it is done with that when its code says so: IsTurretSettled)
		if (NewState == 1 || NewState == 3)
		{
			Show(NewState == 1 ? UArenaScriptEffects::ETurret::Open : UArenaScriptEffects::ETurret::Close);
		}
		return;
	}
	switch (NewState)
	{
	case 1:
	case 3:
	{
		// UE2 ASVehicle_Sentinel: Open / Close at a third of their speed with OpenCloseSound; the state ends with the animation
		constexpr float Rate = 0.33f;
		DeployEndTime = DeployStateTime + FMath::Max(0.5f, PlayTurretAnim(NewState == 1 ? TEXT("Open") : TEXT("Close"), false, Rate) / Rate);
		if (OpenCloseSoundAsset)
		{
			ArenaSounds::Play(GetWorld(), OpenCloseSoundAsset, GetActorLocation(), 0.75f, 512.f);
		}
		break;
	}
	case 2:
		PlayTurretAnim(TEXT("IdleOpen"), true);
		break;
	default:
		PlayTurretAnim(TEXT("IdleClosed"), true);
		break;
	}
}

void AArenaAS_Turret::BuildModel()
{
	auto MakeStatic = [this](const FString& Path, float Scale, USceneComponent* Parent) -> UStaticMeshComponent*
	{
		UStaticMesh* M = Path.IsEmpty() ? nullptr : ArenaArt::Load<UStaticMesh>(Path);
		if (!M)
		{
			return nullptr;
		}
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
		C->SetStaticMesh(M);
		C->SetupAttachment(Parent);
		C->SetRelativeScale3D(FVector(Scale));
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->RegisterComponent();
		return C;
	};
	// UE2 ASTurret: the base stays, the swivel turns with the yaw, the gun (the turret's own mesh) with yaw and pitch;
	// all three at the turret's location
	if (Desc.bBaseSkeletal)
	{
		if (USkeletalMesh* M = Desc.BaseMesh.IsEmpty() ? nullptr : ArenaArt::Load<USkeletalMesh>(Desc.BaseMesh))
		{
			BaseSkel = NewObject<USkeletalMeshComponent>(this);
			BaseSkel->SetSkeletalMeshAsset(M);
			BaseSkel->SetupAttachment(Solid);
			BaseSkel->SetRelativeLocation(Desc.BaseOffset);
			BaseSkel->SetRelativeScale3D(FVector(Desc.BaseScale));
			BaseSkel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			BaseSkel->RegisterComponent();
		}
	}
	else
	{
		BaseComp = MakeStatic(Desc.BaseMesh, Desc.BaseScale, Solid);
		if (BaseComp)
		{
			BaseComp->SetRelativeLocation(Desc.BaseOffset);
		}
	}
	SwivelRoot = NewObject<USceneComponent>(this, TEXT("SwivelRoot"));
	SwivelRoot->SetupAttachment(Solid);
	SwivelRoot->SetUsingAbsoluteRotation(true);
	SwivelRoot->RegisterComponent();
	if (Desc.bSwivelSkeletal)
	{
		if (USkeletalMesh* M = Desc.SwivelMesh.IsEmpty() ? nullptr : ArenaArt::Load<USkeletalMesh>(Desc.SwivelMesh))
		{
			SwivelSkel = NewObject<USkeletalMeshComponent>(this);
			SwivelSkel->SetSkeletalMeshAsset(M);
			SwivelSkel->SetupAttachment(SwivelRoot);
			SwivelSkel->SetRelativeScale3D(FVector(Desc.SwivelScale));
			SwivelSkel->SetRelativeLocation(Desc.SwivelOffset);
			SwivelSkel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			SwivelSkel->RegisterComponent();
		}
	}
	else
	{
		SwivelStatic = MakeStatic(Desc.SwivelMesh, Desc.SwivelScale, SwivelRoot);
		if (SwivelStatic)
		{
			SwivelStatic->SetRelativeLocation(Desc.SwivelOffset);
		}
	}
	GunRoot = NewObject<USceneComponent>(this, TEXT("GunRoot"));
	GunRoot->SetupAttachment(Solid);
	GunRoot->SetUsingAbsoluteRotation(true);
	GunRoot->RegisterComponent();
	if (USkeletalMesh* M = Desc.GunMesh.IsEmpty() ? nullptr : ArenaArt::Load<USkeletalMesh>(Desc.GunMesh))
	{
		GunComp = NewObject<USkeletalMeshComponent>(this);
		GunComp->SetSkeletalMeshAsset(M);
		GunComp->SetupAttachment(GunRoot);
		GunComp->SetRelativeScale3D(FVector(Desc.GunScale));
		GunComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		GunComp->RegisterComponent();
	}
	if (!GunComp)
	{
		// no art: a stand-in
		StandIn = NewObject<UStaticMeshComponent>(this);
		StandIn->SetStaticMesh(ArenaAssets::Cylinder());
		StandIn->SetupAttachment(GunRoot);
		StandIn->SetRelativeScale3D(FVector(0.4f, 0.4f, 1.2f));
		StandIn->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		StandIn->RegisterComponent();
	}
	SwivelRoot->SetWorldRotation(FRotator(0.f, AimRotation.Yaw, 0.f));
	GunRoot->SetWorldRotation(AimRotation);
}

int32 AArenaAS_Turret::GetPartOf(const UPrimitiveComponent& Comp) const
{
	return &Comp == BaseComp || &Comp == BaseSkel ? 1 : &Comp == SwivelStatic || &Comp == SwivelSkel ? 2 : 0;
}

FVector AArenaAS_Turret::GetTargetPoint() const
{
	const UPrimitiveComponent* Best = nullptr;
	double Largest = 0.0;
	TInlineComponentArray<UPrimitiveComponent*> Parts(this);
	for (const UPrimitiveComponent* Part : Parts)
	{
		const double Size = Part->ComponentHasTag(ARENA_SHOT_BLOCKER_TAG) ? Part->Bounds.BoxExtent.X * Part->Bounds.BoxExtent.Y * Part->Bounds.BoxExtent.Z : 0.0;
		if (Size > Largest)
		{
			Largest = Size;
			Best = Part;
		}
	}
	return Best ? Best->Bounds.Origin : GetActorLocation() + FVector(0.f, 0.f, 40.f);
}

void AArenaAS_Turret::ShowHit(const FString& DamageType)
{
	if (UArenaScriptEffects* Effects = bByScript ? UArenaScriptEffects::Get(GetWorld()) : nullptr)
	{
		Effects->HitTurret(*this, DamageType, nullptr);
	}
}

void AArenaAS_Turret::SetOrders(const FVector* AimPoint, bool bFire, bool bAltFire)
{
	bOrdered = true;
	bOrderedFire = bFire;
	bOrderedAlt = bAltFire;
	OrderedAim = AimPoint ? *AimPoint : OrderedAim.IsZero() ? GetActorLocation() + AimRotation.Vector() * 1000.f : OrderedAim;
}

void AArenaAS_Turret::AwakeSentinel()
{
	if (Desc.bDeploys && DeployState == 0 && !IsDestroyedTurret())
	{
		SetDeployState(1);
	}
}

void AArenaAS_Turret::Wake(bool bAwake)
{
	bOrdered = true;
	OrderedAim = OrderedAim.IsZero() ? GetActorLocation() + AimRotation.Vector() * 1000.f : OrderedAim;
	SetDeployState(bAwake ? 1 : 3);
}

void AArenaAS_Turret::SetLinkedObjective(AArenaAS_Objective* InObjective)
{
	LinkedObjective = InObjective;
}

void AArenaAS_Turret::SetTeam(int32 InTeam)
{
	Team = InTeam;
	if (AutoController)
	{
		AutoController->Team = InTeam;
	}
}

bool AArenaAS_Turret::CanBeEnteredBy(const AArenaCharacter* Char) const
{
	return Desc.bManned && !bWrecked && bActiveTurret && !Gunner.IsValid() && Char && Char->IsAlive() && Char->GetController()
		&& (Char->GetTeam() == Team || !bTeamLocked) && FVector::Dist(Char->GetActorLocation(), GetActorLocation()) < Desc.EntryRadius + 150.f;
}

bool AArenaAS_Turret::EnterTurret(AArenaCharacter* Char)
{
	AController* C = Char ? Char->GetController() : nullptr;
	if (!C || !HasAuthority() || !CanBeEnteredBy(Char))
	{
		return false;
	}
	GunnerCame = Char->GetPlace();
	ArenaONS::HideRider(Char, Solid, FVector(0.f, 0.f, -40.f), GunnerHidden);
	Gunner = Char;
	EnterTime = GetWorld()->GetTimeSeconds();
	bWasManned = true;
	// (Vehicle.TryToDrive, PossessedBy: one that is not locked is whose who sits in it)
	bTeamLocked = bTeamLocked && !Desc.bUnlocks;
	if (Char->GetTeam() != Team)
	{
		SetTeam(Char->GetTeam());
	}
	C->Possess(this);
	C->SetControlRotation(AimRotation);
	if (const AArenaGameMode* const Mode = GetWorld()->GetAuthGameMode<AArenaGameMode>(); Mode && Mode->GetRules())
	{
		Mode->GetRules()->OnVehicleTaken(*this);
	}
	ArenaAssets::PlaySoundAt(this, TEXT("S_WeaponSwitch"), GetActorLocation(), 0.8f, 0.7f);
	const APlayerState* PS = C->PlayerState;
	UE_LOG(LogOpenUT2k4, Log, TEXT("AS: %s manned the %s"), PS ? *PS->GetPlayerName() : TEXT("?"), *Desc.DisplayName);
	return true;
}

void AArenaAS_Turret::TurnOff()
{
	if (bWrecked || bTurnedOff)
	{
		return;
	}
	TickTrigger(false, nullptr);
	TickHeld(false, nullptr);
	bTurnedOff = true;
}

void AArenaAS_Turret::ShowRider()
{
	const AArenaCharacter* const Who = Gunner.IsValid() && ArenaSP::GetStockValue(Desc.ClassPath, TEXT("bDrawDriverInTP")).ToBool() ? Gunner.Get() : nullptr;
	FVector Pos = FVector::ZeroVector;
	if (Who)
	{
		Pos.InitFromString(ArenaSP::GetStockValue(Desc.ClassPath, TEXT("DrivePos")));
		if (!RiderRoot)
		{
			RiderRoot = NewObject<USceneComponent>(this, TEXT("RiderRoot"));
			RiderRoot->SetupAttachment(Solid);
			RiderRoot->SetUsingAbsoluteRotation(true);
			RiderRoot->RegisterComponent();
		}
		RiderRoot->SetWorldRotation(AimRotation);
	}
	Rider.Show(Who, RiderRoot, NAME_None, Pos * ArenaUE2World::Scale);
}

AArenaCharacter* AArenaAS_Turret::LeaveTurret(bool bForced)
{
	AArenaCharacter* Char = Gunner.Get();
	if (!Char || !HasAuthority())
	{
		Gunner.Reset();
		return nullptr;
	}
	AController* C = Controller;
	const float Yaw = AimRotation.Yaw;
	ArenaONS::FExit From;
	From.Vehicle = Desc.ClassPath;
	From.Entered = GunnerCame;
	UArenaScriptEffects::GetPlaceOf(*this, From.Location, From.Rotation);
	const FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaASTurretExit), false, this);
	FVector Exit;
	if (ArenaONS::FindExit(From, *Char, Q, Exit))
	{
		Exit.Z -= Char->GetRise();
	}
	else if (!bForced && ArenaONS::KnowsExits(From))
	{
		return nullptr; // (Vehicle.KDriverLeave: he stays in)
	}
	else
	{
		// beside the turret
		Exit = GetActorLocation() + FRotator(0.f, Yaw, 0.f).RotateVector(FVector(-Desc.EntryRadius * 0.5f, Desc.EntryRadius, 60.f));
		FHitResult Hit;
		if (GetWorld()->LineTraceSingleByChannel(Hit, GetActorLocation() + FVector(0.f, 0.f, 60.f), Exit, ECC_WorldStatic, Q))
		{
			Exit = Hit.Location - (Exit - GetActorLocation()).GetSafeNormal() * 60.f;
		}
	}
	ArenaONS::RestoreRider(Char, Exit, Yaw, GunnerHidden);
	GunnerHidden.Reset();
	Gunner.Reset();
	if (C)
	{
		C->Possess(Char);
		C->SetControlRotation(FRotator(C->IsA<APlayerController>() ? AimRotation.Pitch : 0.0, Yaw, 0.0));
	}
	return Char;
}

void AArenaAS_Turret::ResetTurret()
{
	if (Gunner.IsValid())
	{
		LeaveTurret(true);
	}
	bWrecked = bWasManned = false;
	Health = Desc.Health;
	Energy = Desc.ShieldEnergy;
	HeldPower = Desc.Held.Power;
	bHolding = false;
	FlashCount = 0;
	HeldSince = -1.f;
	SetActorHiddenInGame(false);
	SetActorEnableCollision(true);
	SetActorTransform(HomeTransform);
	AimRotation = ScanRotation = FRotator(0.f, HomeTransform.Rotator().Yaw, 0.f);
	Mind = EMind::Searching;
	Target.Reset();
	Target.Reset();
	// (a new one: UT2004 spawns it again)
	Show(UArenaScriptEffects::ETurret::Gone);
	DeployState = -1;
	SetByScript(Show(UArenaScriptEffects::ETurret::Ready));
	SetDeployState(0);
}

AArenaAS_Turret::FStatus AArenaAS_Turret::GetStatus() const
{
	const float Now = GetWorld()->GetTimeSeconds();
	return { HeldSince >= 0.f ? Now - HeldSince : 0.f, FMath::Max(0.f, NextFireTime - Now), Energy, HeldPower };
}

float AArenaAS_Turret::TakeDamage(float DamageAmount, FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser)
{
	if (!HasAuthority() || bWrecked || DamageAmount <= 0.f)
	{
		return 0.f;
	}
	const AArenaGameState* GS = GetWorld()->GetGameState<AArenaGameState>();
	if (GS && !GS->IsPlaying())
	{
		return 0.f;
	}
	if (EventInstigator && ArenaONS::TeamOfController(EventInstigator) == Team)
	{
		return 0.f; // no friendly fire on turrets
	}
	if (Desc.bDeploys && DeployState != 2)
	{
		// (ASVehicle_Sentinel: nothing hurts it but when it is open; being shot at wakes it)
		if (DeployState == 0)
		{
			LastTargetTime = GetWorld()->GetTimeSeconds();
			SetDeployState(1);
		}
		return 0.f;
	}
	AArenaAS_Objective* const Obj = LinkedObjective.Get();
	if ((Desc.bProtected && !bWasManned && EventInstigator) || (Obj && !Obj->IsActive()))
	{
		return 0.f; // (an objective whose turn has not come could not be done any more)
	}
	const float Now = GetWorld()->GetTimeSeconds();
	if (Now == LastDamageTime && EventInstigator == LastDamager)
	{
		return 0.f; // (ASVehicle.TakeDamage: "Prevent multiple damage the same tick")
	}
	LastDamageTime = Now;
	LastDamager = EventInstigator;
	DamageAmount = FMath::FloorToFloat(FMath::FloorToFloat(DamageAmount) * ArenaDamage::GetVehicleScale(ArenaDamage::GetTypeDealt()));
	DamageAmount = FMath::FloorToFloat(DamageAmount * ArenaDamage::GetSkillScale(EventInstigator, *this));
	if (DamageAmount <= 0.f)
	{
		return 0.f;
	}
	FVector Place = DamageEvent.IsOfType(FPointDamageEvent::ClassID) ? FVector(static_cast<const FPointDamageEvent&>(DamageEvent).HitInfo.ImpactPoint) : GetActorLocation();
	if (bHolding && Desc.Held.Power > 0)
	{
		// Weapon_Turret.AdjustPlayerDamage: the shield takes what comes from within 68 degrees of where the gunner looks, two points for one of its power
		const FVector Looks = (Controller && Controller->IsA<APlayerController>() ? Controller->GetControlRotation() : AimRotation).Vector();
		if ((Looks | (GetActorLocation() - Place + FVector(0.0, 0.0, 8.0 * ArenaASTurretLocal::S)).GetSafeNormal()) < -0.37)
		{
			const float Drain = FMath::Min3(DamageAmount, float(HeldPower * 2), Desc.Health);
			HeldPower = FMath::Max(0, HeldPower - FMath::FloorToInt(Drain * 0.5f));
			Show(UArenaScriptEffects::ETurret::Parry);
			DamageAmount -= Drain;
			if (DamageAmount <= 0.f)
			{
				return 0.f;
			}
		}
	}
	if (Energy > 0.f)
	{
		// ASTurret_LinkTurret.TakeDamage: two thirds of what comes from the front are for the shield
		if (Place.Equals(GetActorLocation(), 0.1))
		{
			Place = GetActorLocation() + AimRotation.Vector() * 50.f * ArenaASTurretLocal::S;
		}
		if (((Place - GetActorLocation()) | AimRotation.Vector()) >= 0.0)
		{
			Energy = FMath::Max(0.f, Energy - FMath::Max(FMath::FloorToFloat(DamageAmount * 0.67f), 1.f));
			DamageAmount = FMath::Max(FMath::FloorToFloat(DamageAmount * 0.33f), 1.f);
			LastEnergyUse = Now;
			if (UArenaScriptEffects* Effects = bByScript ? UArenaScriptEffects::Get(GetWorld()) : nullptr)
			{
				Effects->HitTurret(*this, FString(), &Place);
			}
		}
	}
	Health -= DamageAmount;
	if (Obj)
	{
		Obj->SetVehicleHealth(GetHealthFraction(), EventInstigator);
	}
	LastDamageType = ArenaDamage::GetTypeDealt();
	if (Health <= 0.f)
	{
		Wreck(EventInstigator);
	}
	return DamageAmount;
}

bool AArenaAS_Turret::Mend(int32 Amount, AController* Healer)
{
	const float Most = Desc.Health;
	if (!HasAuthority() || Health >= Most || Amount <= 0 || !Healer || !CanMend(ArenaONS::TeamOfController(Healer)))
	{
		return false;
	}
	Health = FMath::Min(FMath::FloorToFloat(Health + float(Amount) * Desc.LinkHeal), Most);
	if (AArenaAS_Objective* const Obj = LinkedObjective.Get())
	{
		Obj->SetVehicleHealth(GetHealthFraction());
	}
	return true;
}

void AArenaAS_Turret::Wreck(AController* Killer)
{
	bWrecked = true;
	bHolding = false;
	Link.LetGo();
	Health = 0.f;
	++NumDestroyed;
	UWorld* World = GetWorld();
	const AController* const Lost = Gunner.IsValid() ? GetController() : AutoController.Get();
	ArenaDamage::ScoreVehicle(*this, Team, Killer, Lost, false, Desc.bScores);
	if (Gunner.IsValid())
	{
		AArenaPlayerController* const Player = Cast<AArenaPlayerController>(GetController());
		const TOptional<FTransform> Sat = Rider.GetPlace();
		AArenaCharacter* Char = LeaveTurret(true);
		// (Vehicle.Died: who only steers it from afar gets away, bRemoteControlled)
		if (Char && Char->IsAlive() && !ArenaSP::GetStockValue(Desc.ClassPath, TEXT("bRemoteControlled")).ToBool())
		{
			FArenaHitInfo Info;
			Info.WeaponName = Desc.DisplayName;
			Info.DamageType = LastDamageType;
			Char->KilledInside = Desc.ClassPath;
			// (Vehicle.Destroyed_HandleDriver: who was not to be seen in it is gone with it)
			Char->KilledSeat = AArenaCharacter::FKilledSeat{ Sat, FVector::ZeroVector, !Sat.IsSet() };
			Char->ReceiveArenaDamage(10000.f, Killer, this, Info);
			if (Char->IsAlive())
			{
				Char->Suicide();
			}
			if (Player && Player->IsLocalController() && !Sat.IsSet())
			{
				// (ASVehicle, state Dying: he goes on looking as it did)
				FVector Place, LookAt = FVector::ZeroVector, Above = FVector::ZeroVector;
				FRotator Way;
				UArenaScriptEffects::GetPlaceOf(*this, Place, Way);
				LookAt.InitFromString(ArenaSP::GetStockValue(Desc.ClassPath, TEXT("TPCamLookat")));
				Above.InitFromString(ArenaSP::GetStockValue(Desc.ClassPath, TEXT("TPCamWorldOffset")));
				const FVector At = Place + Way.RotateVector(LookAt * ArenaUE2World::Scale);
				Player->SeeWreck(*this, Desc.ClassPath, GetActorQuat().UnrotateVector(At - GetActorLocation()), Above * ArenaUE2World::Scale, 0.0, &Way);
			}
		}
	}
	Rider.Show(nullptr);
	if (!Show(UArenaScriptEffects::ETurret::Dies))
	{
		ArenaFX::SpawnExplosion(World, GetActorLocation() + FVector(0.f, 0.f, 60.f), FLinearColor(1.f, 0.5f, 0.15f), 450.f, TEXT("Explosion.Rocket"));
		ArenaAssets::PlaySoundAt(this, TEXT("S_ExplosionBig"), GetActorLocation(), 1.2f, 0.9f);
	}
	FlashCount = 0;
	HeldSince = -1.f;
	SetActorHiddenInGame(true);
	SetActorEnableCollision(false);
	const APlayerState* KPS = Killer ? Killer->PlayerState.Get() : nullptr;
	UE_LOG(LogOpenUT2k4, Log, TEXT("AS: %s (team %d) destroyed by %s"), *Desc.DisplayName, Team, KPS ? *KPS->GetPlayerName() : TEXT("nobody"));
}

bool AArenaAS_Turret::CanSee(const AActor* InTarget) const
{
	if (!InTarget)
	{
		return false;
	}
	const bool bOwn = !Gunner.IsValid();
	const FVector Where = InTarget->GetActorLocation(), Way = Where - GetActorLocation();
	// (Pawn.PeripheralVision: 0 for a turret, all around for one that keeps others out, -0.7 for a bot in it. Who is being watched already may leave that)
	const double Side = bOwn ? (Desc.bKeepsOut ? -1.0 : 0.0) : -0.7;
	const bool bKnown = InTarget == Target.Get();
	if (Way.Size() > (bOwn ? Desc.SightRange * (bKnown ? 1.25f : 1.f) : Desc.BotSightRange) || (!bKnown && (Way.GetSafeNormal() | AimRotation.Vector()) < Side))
	{
		return false;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaASTurretSight), false, this);
	Q.AddIgnoredActor(InTarget);
	float Eyes = 0.f;
	if (const APawn* P = Cast<APawn>(InTarget))
	{
		TArray<AActor*> Attached;
		P->GetAttachedActors(Attached);
		Q.AddIgnoredActors(Attached);
		Eyes = P->BaseEyeHeight;
	}
	// (measured: its eyes are at 0.8 of its height; those of sentinels, which have none, in the middle)
	const FVector From = GetActorLocation() + FVector(0.0, 0.0, 0.8 * Desc.Size.Y);
	const UWorld* const World = GetWorld();
	return !World->LineTraceTestByChannel(From, Where, ECC_Visibility, Q) || (Eyes > 0.f && !World->LineTraceTestByChannel(From, Where + FVector(0.f, 0.f, Eyes), ECC_Visibility, Q));
}

AActor* AArenaAS_Turret::FindTarget() const
{
	const bool bOwn = !Gunner.IsValid();
	TArray<TPair<double, AActor*>> All;
	const auto Add = [this, bOwn, &All](AActor* Its)
	{
		All.Emplace(bOwn ? double(FMath::FRand()) : FVector::DistSquared(Its->GetActorLocation(), GetActorLocation()), Its);
	};
	for (TActorIterator<AArenaCharacter> It(GetWorld()); It; ++It)
	{
		if (It->IsAlive() && !It->IsHidden() && It->GetTeam() != Team && (It->GetTeam() == 0 || It->GetTeam() == 1))
		{
			Add(*It);
		}
	}
	for (TActorIterator<AArenaONS_Vehicle> It(GetWorld()); It; ++It)
	{
		if (!It->IsEmpty() && It->GetTeam() != Team)
		{
			Add(*It);
		}
	}
	All.Sort([](const TPair<double, AActor*>& A, const TPair<double, AActor*>& B) { return A.Key < B.Key; });
	for (const TPair<double, AActor*>& Its : All)
	{
		if (CanSee(Its.Value))
		{
			return Its.Value;
		}
	}
	return nullptr;
}

bool AArenaAS_Turret::TickOwnMind(float DeltaSeconds)
{
	const float Now = GetWorld()->GetTimeSeconds();
	const auto IsRelevant = [this]()
	{
		const AArenaCharacter* const Who = Cast<AArenaCharacter>(Target.Get());
		const AArenaONS_Vehicle* const What = Cast<AArenaONS_Vehicle>(Target.Get());
		return ((Who && Who->IsAlive() && !Who->IsHidden() && Who->GetTeam() != Team) || (What && !What->IsEmpty() && What->GetTeam() != Team))
			&& FVector::Dist(Target->GetActorLocation(), GetActorLocation()) < Desc.SightRange * 1.25f;
	};
	const auto Engage = [this, Now](AActor* Whom)
	{
		Target = Whom;
		Mind = EMind::Engaged;
		NextMindTime = Now + 1.f;
		LastSeen = Whom->GetActorLocation();
	};
	if (Desc.bDeploys && Desc.bKeepsOut && DeployState == 0)
	{
		SetDeployState(1); // (they never sleep)
	}
	if (Now >= NextTargetTime)
	{
		NextTargetTime = Now + 0.15f + 0.1f * FMath::FRand();
		if (Mind != EMind::Engaged)
		{
			if (AActor* const Seen = FindTarget())
			{
				Engage(Seen);
			}
		}
		else if (CanSee(Target.Get()))
		{
			LastSeen = Target->GetActorLocation();
		}
		else if (IsRelevant())
		{
			Mind = EMind::Waiting;
			NextMindTime = Now + (Desc.bKeepsOut ? 2.f : 3.f + 5.f * FMath::FRand());
		}
		else
		{
			Mind = EMind::Searching;
		}
	}
	if (Mind != EMind::Searching && Now >= NextMindTime)
	{
		NextMindTime = Now + 1.f;
		Mind = Mind == EMind::Engaged && IsRelevant() ? EMind::Engaged : EMind::Searching;
	}
	if (Mind == EMind::Searching)
	{
		Target.Reset();
		if (DeployState != 1 && DeployState != 3)
		{
			LookAbout(DeltaSeconds);
		}
		return false;
	}
	LastTargetTime = Now;
	bLevels = false;
	if (Desc.bDeploys && DeployState != 2)
	{
		if (DeployState == 0)
		{
			SetDeployState(1);
		}
		return false;
	}
	FVector Mark = LastSeen;
	if (Mind == EMind::Engaged && Target.IsValid())
	{
		// TurretController.Possess: how far it aims ahead of who runs, for each unit that is between them. That is a fifth of what its plasma would need,
		// and nothing at all in a game of one's own up to skill 3 (measured at the original, 1000 to 24000 units away: this, and the last frame's place)
		float Lead = 0.000042f;
		if (Desc.bKeepsOut)
		{
			Lead = 0.f;
		}
		else if (!UE2ServerHooks::IsHosting())
		{
			const AArenaGameMode* const Game = GetWorld()->GetAuthGameMode<AArenaGameMode>();
			const float Skill = Game ? float(Game->GetBotSkill()) : 3.f;
			Lead = Skill > 3.f ? 0.07f * FMath::Min(Skill, 7.f) / 10000.f : 0.f;
		}
		Mark = Target->GetActorLocation();
		Mark += Target->GetVelocity() * (Lead * FVector::Dist(Mark, GetActorLocation()) / ArenaASTurretLocal::S);
	}
	AimAt((Mark - GetActorLocation()).Rotation(), DeltaSeconds);
	return true; // (also while it still turns)
}

FVector AArenaAS_Turret::GetAimError() const
{
	const AActor* const Whom = Target.Get();
	if (!Whom)
	{
		return FVector::ZeroVector;
	}
	const AArenaGameMode* const Game = GetWorld()->GetAuthGameMode<AArenaGameMode>();
	const double Most = 1500.0 - 100.0 * (Game ? Game->GetBotSkill() : 3);
	// (measured: with almost every shot another way, and as far as it may be)
	return FMath::VRand() * FMath::Min(Most, 0.2 * FVector::Dist(Whom->GetActorLocation(), GetActorLocation()) / ArenaASTurretLocal::S);
}

void AArenaAS_Turret::AimAt(const FRotator& Desired, float DeltaSeconds)
{
	const float Step = Desc.TurnRate * DeltaSeconds * (Desc.bKeepsOut ? 100.f : 1.f);
	AimRotation.Yaw = FMath::FixedTurn(AimRotation.Yaw, Desired.Yaw, Step);
	// (FixedTurn answers with 0 to 360 degrees)
	AimRotation.Pitch = FMath::Clamp(FRotator::NormalizeAxis(FMath::FixedTurn(AimRotation.Pitch, Desired.Pitch, Step)), Desc.PitchDown, Desc.PitchUp);
	AimRotation.Roll = 0.f;
}

void AArenaAS_Turret::LookAbout(float DeltaSeconds)
{
	const UWorld* World = GetWorld();
	const float Now = World->GetTimeSeconds();
	if (Now >= NextScanTime)
	{
		NextScanTime = Now + (Desc.bKeepsOut ? 2.f : 2.f + 3.f * FMath::FRand());
		if (bLevels)
		{
			// (ASSentinelController.Closing: half a second to get level)
			bLevels = false;
			SetDeployState(3);
		}
		else if (DeployState == 2 && !Desc.bKeepsOut && Now - LastTargetTime > 10.f)
		{
			bLevels = true;
			ScanRotation = FRotator(0.f, AimRotation.Yaw, 0.f);
			NextScanTime = Now + 0.5f;
		}
		else if (Desc.Looks == EArenaTurretLooks::ToAndFro)
		{
			const float Left = FRotator::NormalizeAxis(RestRotation.Yaw + 45.f);
			ScanRotation = FRotator(0.f, FMath::IsNearlyEqual(ScanRotation.Yaw, Left, 0.1f) ? FRotator::NormalizeAxis(Left - 90.f) : Left, 0.f);
		}
		else
		{
			// one of four ways, the first that is free for 2000 units, or else the farthest
			const float First = (Desc.Looks == EArenaTurretLooks::Around ? AimRotation.Yaw : AimRotation.Pitch) + 90.f + 180.f * FMath::FRand();
			const FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaASTurretScan), false, this);
			double Farthest = -1.0;
			for (const float Turn : { 0.f, 180.f, 270.f, 90.f })
			{
				const FRotator Way = Desc.Looks == EArenaTurretLooks::Around ? FRotator(0.f, First + Turn, 0.f) : FRotator(First + Turn, 0.f, 0.f);
				FHitResult Hit;
				const bool bBlocked = World->LineTraceSingleByChannel(Hit, GetActorLocation(), GetActorLocation() + Way.Vector() * 2000.f * ArenaASTurretLocal::S, ECC_Visibility, Q);
				if (const double Far = bBlocked ? Hit.Distance : UE_BIG_NUMBER; Far > Farthest)
				{
					Farthest = Far;
					ScanRotation = Way.Vector().Rotation(); // (it turns to a point out there)
				}
				if (!bBlocked)
				{
					break;
				}
			}
		}
	}
	AimAt(ScanRotation, DeltaSeconds);
}

FVector AArenaAS_Turret::GetMuzzle() const
{
	const bool bRight = Desc.bTwin && FlashCount % 2 == 1; // (FM_BallTurret_Fire.bSwitch)
	return GetActorLocation() + AimRotation.RotateVector(bRight ? Desc.MuzzleOffset * FVector(1.0, -1.0, 1.0) : Desc.MuzzleOffset);
}

FVector AArenaAS_Turret::GetMark(const AController* InstigatorController) const
{
	// GetCrosshairWorldLocation is far out, right ahead of the gun; what is in the way there, as the gun or a player's eyes see it
	const FVector Gun = GetActorLocation() + AimRotation.RotateVector(Desc.MuzzleOffset);
	const APlayerController* PC = Cast<APlayerController>(InstigatorController);
	const FVector Far = Gun + (AimRotation.Vector() * 65536.0 + (PC || bOrdered ? FVector::ZeroVector : GetAimError())) * ArenaASTurretLocal::S;
	const bool bEyes = PC && PC->PlayerCameraManager;
	const FVector Ahead = bEyes ? PC->PlayerCameraManager->GetCameraRotation().Vector() : AimRotation.Vector();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaASTurretMark), false, this);
	Q.AddIgnoredActor(Gunner.Get());
	FHitResult Hit;
	return ArenaDamage::TraceShot(GetWorld(), bEyes ? PC->PlayerCameraManager->GetCameraLocation() : Gun, Far, Q, Hit) && ((Hit.ImpactPoint - Gun) | Ahead) >= 0.0 ? FVector(Hit.ImpactPoint) : Far;
}

void AArenaAS_Turret::TickTrigger(bool bPressed, AController* InstigatorController)
{
	const float Now = GetWorld()->GetTimeSeconds();
	if (Desc.HoldTime > 0.f)
	{
		// FM_Turret_IonCannon_Fire: it charges while the trigger is held, and fires when that is done
		if (HeldSince < 0.f && bPressed && Now >= NextFireTime)
		{
			HeldSince = Now;
			Show(UArenaScriptEffects::ETurret::Charge);
		}
		if (HeldSince >= 0.f && Now - HeldSince >= Desc.HoldTime)
		{
			HeldSince = -1.f;
			NextFireTime = Now + Desc.FireInterval;
			Fire(InstigatorController);
		}
		else if (HeldSince >= 0.f && !bPressed)
		{
			HeldSince = -1.f;
			Show(UArenaScriptEffects::ETurret::Release);
		}
		return;
	}
	if (bPressed && Now >= NextFireTime)
	{
		NextFireTime = Now + Desc.FireInterval;
		Fire(InstigatorController);
	}
	else if (!bPressed && FlashCount > 0)
	{
		FlashCount = 0;
		Show(UArenaScriptEffects::ETurret::Stop);
	}
}

void AArenaAS_Turret::SetHolding(bool bNow)
{
	const FArenaASTurretDesc::FHeld& Mode = Desc.Held;
	bHolding = bNow;
	HeldLinks = FArenaLinkFire::GetLinks(*this);
	NextHeldTime = GetWorld()->GetTimeSeconds() + (Mode.Power > 0 ? Mode.Step : 0.f);
	Show(bNow ? UArenaScriptEffects::ETurret::Hold : UArenaScriptEffects::ETurret::LetGo);
	if (!bNow)
	{
		return;
	}
	if (USoundBase* Sound = Mode.FireSound.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadSoundByObjectPath(Mode.FireSound))
	{
		ArenaSounds::Play(GetWorld(), Sound, GetActorLocation(), Desc.FireVolume, Desc.FireRadius, 1.f, AArenaPlaceView::GetWatched(GetWorld()) == this);
	}
	if (!Mode.Beam.IsEmpty() && !HeldBeam.IsValid())
	{
		HeldBeam = AArenaLinkBeam::Make(GetWorld(), Mode.Beam, [Turret = TWeakObjectPtr<AArenaAS_Turret>(this)](AArenaLinkBeam::FState& Out)
		{
			const AArenaAS_Turret* It = Turret.Get();
			if (!It || !It->bHolding)
			{
				return false;
			}
			// (FX_LinkTurret_BeamEffect.SetBeamLocation)
			Out.bTurret = true;
			Out.Start = It->GetMuzzle();
			Out.End = It->Link.End;
			Out.bHitSomething = It->Link.bHitSomething;
			Out.bLockedOn = It->Link.bLockedOn;
			Out.Links = FArenaLinkFire::GetLinks(*It);
			Out.Color = It->Link.bOfTeam ? It->Team + 1 : 0;
			Out.Linked = It->Link.GetLinked();
			Out.bOwn = It->Controller && It->Controller->IsLocalPlayerController();
			return true;
		});
	}
}

void AArenaAS_Turret::TickHeld(bool bPressed, AController* InstigatorController)
{
	const FArenaASTurretDesc::FHeld& Mode = Desc.Held;
	UWorld* World = GetWorld();
	const float Now = World->GetTimeSeconds();
	if (!Mode.Beam.IsEmpty())
	{
		if (!bPressed)
		{
			if (bHolding)
			{
				SetHolding(false);
				Link.LetGo();
			}
			return;
		}
		if (!bHolding)
		{
			SetHolding(true);
		}
		else if (const int32 Links = FArenaLinkFire::GetLinks(*this); Links != HeldLinks)
		{
			HeldLinks = Links;
			Show(UArenaScriptEffects::ETurret::Hold);
		}
		const bool bShot = Now >= NextHeldTime;
		NextHeldTime = bShot ? Now + Mode.Interval : NextHeldTime;
		FArenaLinkFire::FHolder Holder;
		Holder.Pawn = this;
		Holder.Controller = InstigatorController;
		Holder.Team = Team;
		Holder.Start = GetMuzzle();
		Holder.Looks = (Controller && Controller->IsA<APlayerController>() ? Controller->GetControlRotation() : AimRotation).Vector();
		Holder.Aim = GetShotDirection(Holder.Start, InstigatorController);
		Holder.Range = Mode.Range;
		Holder.Damage = FMath::FloorToInt32(Mode.Damage);
		Holder.OnVehicles = Mode.VehicleDamage;
		Link.Tick(Holder, World->GetDeltaSeconds(), bShot, [this, World, &Holder](const FVector& End, FHitResult& Out)
		{
			FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaASTurretBeam), false, this);
			Q.AddIgnoredActor(Gunner.Get());
			return ArenaDamage::TraceShot(World, Holder.Start, End, Q, Out);
		}, [this, InstigatorController, &Mode](const FHitResult& Hit, const FVector& Way, float Damage)
		{
			FArenaHitInfo Info;
			Info.WeaponName = Desc.DisplayName;
			Info.DamageType = Mode.DamageType;
			Info.HitLocation = Hit.ImpactPoint;
			Info.Momentum = Way * Mode.Momentum;
			ArenaDamage::ApplyDamage(Hit.GetActor(), Damage, InstigatorController, this, Info);
		});
		return;
	}
	if (Mode.Power <= 0)
	{
		return;
	}
	// FM_Turret_AltFire_Shield
	bAltReleased |= !bPressed;
	if (bHolding && !bPressed)
	{
		SetHolding(false);
	}
	else if (!bHolding && bPressed && bAltReleased && HeldPower >= Mode.Cost)
	{
		bAltReleased = false;
		HeldPower -= Mode.Cost;
		SetHolding(true);
	}
	if (Now >= NextHeldTime)
	{
		NextHeldTime = Now + Mode.Step;
		if (!bHolding)
		{
			HeldPower = bPressed ? HeldPower : FMath::Min(HeldPower + 1, Mode.Power);
		}
		else if (HeldPower > 0)
		{
			--HeldPower;
		}
		else
		{
			SetHolding(false);
		}
	}
}

void AArenaAS_Turret::Fire(AController* InstigatorController)
{
	UWorld* World = GetWorld();
	const FVector Muzzle = GetMuzzle();
	const FVector Dir = (GetShotDirection(Muzzle, InstigatorController) + FMath::VRand() * FMath::FRand() * Desc.Spread).GetSafeNormal();
	FHitResult Hit(Muzzle, Muzzle + Dir * Desc.Range);
	++NumShots;
	const int32 Links = Desc.Held.Beam.IsEmpty() ? 0 : FArenaLinkFire::GetLinks(*this);
	if (USoundBase* const Sound = Links > 0 && !Desc.Held.LinkedShot.IsEmpty() ? ArenaRuntimeContent::LoadSoundByObjectPath(Desc.Held.LinkedShot) : FireSoundAsset.Get())
	{
		ArenaSounds::Play(World, Sound, GetActorLocation(), Desc.FireVolume, Desc.FireRadius, 1.f, AArenaPlaceView::GetWatched(World) == this); // (PlayOwnedSound)
	}
	if (!Desc.bHitscan)
	{
		FArenaProjectileParams P;
		P.Speed = Desc.ProjSpeed;
		P.MaxSpeed = FMath::Max(Desc.ProjSpeed, Desc.ProjMaxSpeed) + 350.f * ArenaASTurretLocal::S * float(Links);
		P.Acceleration = Desc.ProjThrust;
		P.Damage = Desc.Damage * float(1 + Links) * (Desc.bKeepsOut ? 10.f : 1.f);
		P.DamageRadius = Desc.DamageRadius;
		P.BlastShare = Desc.BlastShare;
		P.OnVehicles = Desc.OnVehicles;
		P.Links = Links;
		P.Momentum = Desc.Momentum;
		P.LifeSpan = Desc.ProjLifeSpan;
		P.Size = 14.f;
		P.CollisionRadius = Desc.ProjRadius;
		P.Color = Desc.Color;
		P.UE2Class = Desc.ProjectileClass[Team == 0 ? 0 : 1];
		P.WeaponName = Desc.DisplayName;
		const FTransform T(Dir.Rotation(), Muzzle + Dir * 10.0 * ArenaASTurretLocal::S * Links);
		if (AArenaProjectile* Proj = World->SpawnActorDeferred<AArenaProjectile>(AArenaProjectile::StaticClass(), T, this, this, ESpawnActorCollisionHandlingMethod::AlwaysSpawn))
		{
			Proj->Init(P, InstigatorController, 1.f);
			Proj->FinishSpawning(T);
		}
	}
	else
	{
		FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaASTurretShot), false, this);
		Q.AddIgnoredActor(Gunner.Get());
		ArenaDamage::TraceShot(World, Muzzle, Hit.TraceEnd, Q, Hit);
		if (Desc.DamageRadius > 0.f)
		{
			FireBeam(Muzzle, Hit, InstigatorController);
		}
		else if (Hit.bBlockingHit && Hit.GetActor())
		{
			FArenaHitInfo Info;
			Info.WeaponName = Desc.DisplayName;
			Info.DamageType = Desc.DamageType;
			Info.HitLocation = Hit.ImpactPoint;
			// InstantFire.DoTrace: every other shot does the least it can
			const bool bMore = FMath::FRand() > 0.5f;
			ArenaDamage::ApplyDamage(Hit.GetActor(), Desc.DamageMin + (bMore ? FMath::RandRange(0, FMath::RoundToInt(Desc.Damage - Desc.DamageMin)) : 0), InstigatorController, this, Info);
		}
	}
	if (!Show(UArenaScriptEffects::ETurret::Shot, Desc.bHitscan ? &Hit : nullptr))
	{
		ArenaFX::SpawnImpact(World, Muzzle, Dir, Desc.Color, Desc.bHitscan ? 14.f : 28.f, Desc.bHitscan ? TEXT("Muzzle.Minigun") : TEXT("Muzzle.Rocket"));
		if (Desc.bHitscan && Desc.DamageRadius <= 0.f)
		{
			if (Hit.bBlockingHit)
			{
				ArenaFX::SpawnImpact(World, Hit.ImpactPoint, Hit.ImpactNormal, Desc.Color, 10.f, TEXT("Impact.Bullet"));
			}
			ArenaFX::SpawnBeam(World, Muzzle, Hit.bBlockingHit ? FVector(Hit.ImpactPoint) : FVector(Hit.TraceEnd), Desc.Color, 2.f, 0.07f, TEXT("Tracer.Bullet"));
		}
		if (Desc.bDeploys)
		{
			PlayTurretAnim(TEXT("Fire"), false, 0.75f);
		}
	}
	++FlashCount;
}

void AArenaAS_Turret::FireBeam(const FVector& Muzzle, const FHitResult& Hit, AController* InstigatorController)
{
	// FX_Turret_IonCannon_BeamFire: the beam goes to what the shot has met, and blasts 200 units before that
	UWorld* World = GetWorld();
	const FVector Way = (Hit.TraceEnd - Hit.TraceStart).GetSafeNormal();
	const FVector Mark = Hit.bBlockingHit ? FVector(Hit.ImpactPoint) - Way * 0.5 * ArenaASTurretLocal::S : FVector(Hit.TraceEnd);
	UArenaScriptEffects::FActor Beam;
	Beam.Class = Desc.BeamClass;
	Beam.Location = Muzzle;
	Beam.Rotation = Way.Rotation();
	Beam.Instigator = this;
	UArenaScriptEffects::FCall AimAt;
	AimAt.Function = TEXT("AimAt");
	const bool bWorld = Hit.bBlockingHit && !(Hit.GetActor() && Hit.GetActor()->IsA<APawn>());
	AimAt.Vectors = { Mark / ArenaUE2World::Scale, bWorld ? FVector(Hit.ImpactNormal) : FVector::ZeroVector };
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(World);
	AArenaIonBlast::FBeam Blast;
	Blast.At = Mark - Way * 200.0 * ArenaASTurretLocal::S;
	Blast.Instigator = InstigatorController;
	Blast.WeaponName = Desc.DisplayName;
	Blast.DamageType = Desc.DamageType;
	Blast.Spared = this;
	Blast.SoundAt = Muzzle;
	Blast.SoundRadius = Desc.FireRadius;
	Blast.bShown = Effects && !Desc.BeamClass.IsEmpty() && Effects->Spawn(Beam, MakeConstArrayView(&AimAt, 1));
	if (!Blast.bShown)
	{
		ArenaFX::SpawnBeam(World, Muzzle, Mark, Desc.Color, 12.f, 0.5f, TEXT("Beam.Shock"));
	}
	AArenaIonBlast::Start(World, Blast);
}

FRotator AArenaAS_Turret::GetViewRotation() const
{
	if (Controller && Controller->IsA<APlayerController>())
	{
		return Controller->GetControlRotation();
	}
	return AimRotation;
}

FVector AArenaAS_Turret::GetPawnViewLocation() const
{
	return (GunRoot ? GunRoot->GetComponentLocation() : GetActorLocation()) + FRotator(0.f, AimRotation.Yaw, 0.f).RotateVector(Desc.CameraOffset);
}

void AArenaAS_Turret::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	// (ASTurret.SpecialCalcView, seen from behind)
	const auto Value = [this](const TCHAR* Property)
	{
		FVector Out;
		return Out.InitFromString(ArenaSP::GetStockValue(Desc.ClassPath, Property)) ? Out * ArenaUE2World::Scale : FVector::ZeroVector;
	};
	FVector Place;
	FRotator Way;
	UArenaScriptEffects::GetPlaceOf(*this, Place, Way);
	const FVector Focus = Place + Value(TEXT("CamAbsLocation")) + Way.RotateVector(Value(TEXT("CamRelLocation")));
	const FVector Desired = Focus + FRotator(Way.Pitch, Way.Yaw, 0.0).RotateVector(Value(TEXT("CamDistance")));
	constexpr double Room = 10.0 * ArenaUE2World::Scale;
	FHitResult Hit;
	const bool bInWay = ArenaDamage::TraceBox(GetWorld(), Focus, Desired, FVector(Room), FCollisionQueryParams(SCENE_QUERY_STAT(ArenaASTurretCam), false, this), Hit, false, TEXT("Engine.Vehicle"));
	OutResult.Location = bInWay ? Hit.Location + Hit.Normal * Room : Desired;
	OutResult.Rotation = FRotator(Way.Pitch, Way.Yaw, 0.0);
	const APlayerController* const Viewer = Cast<APlayerController>(GetController());
	OutResult.FOV = Viewer && Viewer->PlayerCameraManager ? Viewer->PlayerCameraManager->GetFOVAngle() : 90.f;
}

void AArenaAS_Turret::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UWorld* World = GetWorld();
	if (!World || bWrecked)
	{
		return;
	}
	if (const AArenaAS_Objective* Obj = LinkedObjective.Get(); Obj && Obj->IsCompleted() && HasAuthority())
	{
		Wreck(nullptr); // destroyed through its objective
		return;
	}
	if (bTurnedOff)
	{
		return;
	}
	const float Now = World->GetTimeSeconds();
	const AArenaGameState* GS = World->GetGameState<AArenaGameState>();
	const bool bPlaying = !GS || GS->IsPlaying();
	APlayerController* PC = Cast<APlayerController>(Controller);
	const UArenaScriptEffects* Effects = bByScript ? UArenaScriptEffects::Get(World) : nullptr;
	if (bByScript && !(Effects && Effects->ShowsTurret(*this)))
	{
		SetByScript(false); // (its code has failed)
		Effects = nullptr;
	}
	if (Energy < Desc.ShieldEnergy && Now > LastEnergyUse + Desc.RechargeWait)
	{
		Energy = FMath::Min(Desc.ShieldEnergy, Energy + Desc.ShieldEnergy * DeltaSeconds / Desc.RechargeTime);
	}
	if ((DeployState == 1 || DeployState == 3) && (Effects ? Effects->IsTurretSettled(*this) : Now >= DeployEndTime))
	{
		SetDeployState(DeployState == 1 ? 2 : 0);
	}
	bool bPressed = false, bAltPressed = false;
	AController* Shooter = Controller;
	if (HasAuthority() && Gunner.IsValid() && (!Gunner->IsAlive() || !Controller))
	{
		Gunner.Reset();
	}
	if (bOrdered)
	{
		AimAt((OrderedAim - GetActorLocation()).Rotation(), DeltaSeconds);
		bPressed = bOrderedFire && (!Desc.bDeploys || DeployState == 2);
		bAltPressed = bOrderedAlt;
		Shooter = AutoController;
	}
	else if (HasAuthority() && PC && Gunner.IsValid())
	{
		// the gunner: aim with the view, fire with fire, get out with use
		const AArenaPlayerController* APC = Cast<AArenaPlayerController>(PC);
		if (!(APC && APC->IsPauseMenuOpen()))
		{
			AimAt(PC->GetControlRotation(), DeltaSeconds * 4.f);
			bPressed = bPlaying && (PC->IsInputKeyDown(EKeys::LeftMouseButton) || PC->IsInputKeyDown(EKeys::Gamepad_RightTrigger));
			bAltPressed = bPlaying && (PC->IsInputKeyDown(EKeys::RightMouseButton) || PC->IsInputKeyDown(EKeys::Gamepad_LeftTrigger));
			if ((PC->WasInputKeyJustPressed(EKeys::E) || PC->WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Left)) && Now - EnterTime > 0.5f)
			{
				LeaveTurret(false);
				bPressed = bAltPressed = false;
			}
		}
	}
	else if (HasAuthority() && bPlaying && bActiveTurret && (Gunner.IsValid() || Desc.bAuto))
	{
		if (!Gunner.IsValid())
		{
			bPressed = TickOwnMind(DeltaSeconds);
			Shooter = AutoController.Get();
		}
		else
		{
			// a bot in it: the nearest enemy it sees
			if (Now >= NextTargetTime)
			{
				NextTargetTime = Now + 0.2f;
				const AArenaCharacter* const Who = Cast<AArenaCharacter>(Target.Get());
				if (!CanSee(Target.Get()) || (Who && !Who->IsAlive()))
				{
					Target = FindTarget();
				}
			}
			if (const AActor* const T = Target.Get())
			{
				// (Bot.ResetSkill: AcquisitionYawRate; it doesn't aim ahead, for no turret asks its AdjustAim)
				const AArenaGameMode* const Game = World->GetAuthGameMode<AArenaGameMode>();
				const float Skill = Game ? float(Game->GetBotSkill()) : 3.f;
				const float Rate = 0.75f * (Skill > 7.f ? 90000.f : Skill >= 4.f ? 7000.f + 10000.f * Skill : 30000.f + 4000.f * Skill) * 360.f / 65536.f;
				const FRotator Desired = (T->GetActorLocation() - GetActorLocation()).Rotation();
				AimAt(Desired, DeltaSeconds * Rate / FMath::Max(Desc.TurnRate, 1.f));
				const float Off = FMath::Abs(FRotator::NormalizeAxis(Desired.Yaw - AimRotation.Yaw)) + FMath::Abs(FRotator::NormalizeAxis(Desired.Pitch - AimRotation.Pitch));
				// (once it fires it goes on while it follows its target)
				bPressed = Off < (FlashCount > 0 || HeldSince >= 0.f || bHolding ? 25.f : 6.f);
				if (bPressed && !Desc.Held.Beam.IsEmpty() && FVector::Dist(T->GetActorLocation(), GetActorLocation()) <= Desc.Held.Range)
				{
					// (Weapon_LinkTurret.BestMode: a bot takes the beam as far as it reaches)
					bPressed = false;
					bAltPressed = true;
				}
			}
		}
	}
	if (HasAuthority())
	{
		// (one mode at a time: the one that is on goes first)
		TickTrigger(bPressed && !bHolding, Shooter);
		TickHeld(bAltPressed && !(bPressed && !bHolding), Shooter);
	}
	if (SwivelRoot)
	{
		SwivelRoot->SetWorldRotation(FRotator(0.f, AimRotation.Yaw, 0.f));
	}
	if (GunRoot)
	{
		GunRoot->SetWorldRotation(AimRotation);
	}
	ShowRider();
}
