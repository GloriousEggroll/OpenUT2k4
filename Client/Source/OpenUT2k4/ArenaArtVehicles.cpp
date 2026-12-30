#include "ArenaArtVehicles.h"
#include "OpenUT2k4.h"
#include "ArenaArt.h"
#include "ArenaAssets.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaCharacter.h"
#include "ArenaPawnAnim.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaRuntimeContent.h"
#include "ArenaSPData.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/MaterialBillboardComponent.h"
#include "Components/AudioComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture.h"
#include "Animation/AnimSequence.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundWave.h"
#include "GameFramework/Actor.h"
#include "Sound/SoundAttenuation.h"
#include "UObject/StrongObjectPtr.h"
#include "Misc/Paths.h"

// =================================================================================================
// Table
// =================================================================================================
//
// Coordinates are centimetres in the vehicle's actor space (X forward, Y right, Z up, origin = centre of the
// collision box) unless noted. Imported meshes keep the source game's convention (scale 2.0 baked in), so they are
// used at scale 1. Bone positions were taken from Content/ImportedData/Assets/SkeletalMeshes.json and the exported
// skeletons; MeshOffset moves the mesh so its collision box (fitted to the mesh) is centred on the actor.

namespace ArenaArtVehiclesPrivate
{
	using namespace ArenaArtVehicles;

	TArray<FVehicleArt> BuildTable()
	{
		TArray<FVehicleArt> T;
		T.SetNum(int32(EArenaONS_VehicleType::Num));

		// ---- Wisp: hover scout ----
		{
			FVehicleArt& A = T[int32(EArenaONS_VehicleType::Wisp)];
			A.UE2Class = TEXT("Onslaught.ONSHoverBike");
			A.BuildEffect = TEXT("Onslaught.ONSHoverBikeBuildEffect");
			A.Mesh = TEXT("SkeletalMeshes/ONSVehicles-A/HoverBike");
			A.MeshOffset = FVector(20.f, 0.f, -25.f);
			A.Skins = { { TEXT("Materials/VMVehicles-TX/HoverBikeGroup_HoverBikeChassisFinalRED"), TEXT("Materials/VMVehicles-TX/HoverBikeGroup_HoverBikeChassisFinalBLUE") } };
			{
				// (the mesh is invisible: it only says where the shots come from)
				FGun G;
				G.Mesh = TEXT("SkeletalMeshes/ONSWeapons-A/PlasmaGun");
				G.AttachBone = TEXT("PlasmaGunAttachment");
				G.Aim = EAim::Driver;
				G.YawBone = TEXT("PlasmaGunBarrel");
				G.PitchBone = TEXT("PlasmaGunBarrel");
				G.MuzzleBone = TEXT("PlasmaGunBarrel");
				G.MuzzleOffset = FVector(50.f, 0.f, 0.f);
				G.MuzzleSpread = 100.f;
				G.ServesGuns = { 0 };
				G.bTeamSkin = false;
				A.Guns.Add(G);
			}
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/HoverBikeDead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/HoverBike_HoverBikeStart01");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/HoverBike_HoverBikeStop01");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion02");
			A.GunSound[0] = TEXT("Sounds/ONSVehicleSounds-S/HoverBike_HoverBikeFire01");
			A.GunSoundInterval[0] = 0.3f;
			A.HalfExtent = FVector(175.f, 120.f, 50.f);
			A.SuspensionPoints = { FVector(100.f, 80.f, -45.f), FVector(100.f, -80.f, -45.f), FVector(-100.f, 80.f, -45.f), FVector(-100.f, -80.f, -45.f) };
			A.RestLength = 100.f;
			A.RestCompression = 0.4f;
			A.WheelRadius = 0.f;
			A.Muzzles[0] = { FVector(165.f, 30.f, -40.f), FVector(165.f, -30.f, -40.f) };
		}

		// ---- Dustrunner: 4-wheel buggy ----
		{
			FVehicleArt& A = T[int32(EArenaONS_VehicleType::Dustrunner)];
			A.UE2Class = TEXT("Onslaught.ONSRV");
			A.BuildEffect = TEXT("Onslaught.ONSRVBuildEffect");
			A.Mesh = TEXT("SkeletalMeshes/ONSVehicles-A/RV");
			A.MeshOffset = FVector(10.f, 0.f, -10.f);
			A.Skins = { { TEXT("Materials/VMVehicles-TX/RVGroup_RVChassisFinalRED"), TEXT("Materials/VMVehicles-TX/RVGroup_RVChassisFinalBLUE") } };
			A.Wheels = { { TEXT("tire"), 0, true }, { TEXT("tire03"), 1, true }, { TEXT("tire02"), 2, false }, { TEXT("tire04"), 3, false } };
			{
				FGun G;
				G.Mesh = TEXT("SkeletalMeshes/ONSWeapons-A/RVnewGun");
				G.AttachBone = TEXT("ChainGunAttachment");
				G.Aim = EAim::Driver;
				G.YawBone = TEXT("rvGUNTurret");
				G.PitchBone = TEXT("rvGUNbody");
				G.MuzzleBone = TEXT("RVfirePoint");
				G.ServesGuns = { 0 };
				G.bTeamSkin = false;
				A.Guns.Add(G);
			}
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/RVDead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/RV_RVStart01");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/RV_RVStop01");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion01");
			A.GunSound[0] = TEXT("Sounds/ONSVehicleSounds-S/WebLauncher_WebFire");
			A.GunSoundInterval[0] = 0.25f;
			A.HalfExtent = FVector(180.f, 110.f, 40.f);
			// Same order as the wheel bones: front right, front left, rear right, rear left.
			A.SuspensionPoints = { FVector(130.6f, 114.9f, -40.f), FVector(130.6f, -111.7f, -40.f), FVector(-140.5f, 113.6f, -40.f), FVector(-140.3f, -111.7f, -40.f) };
			A.RestLength = 40.f;
			A.RestCompression = 0.45f;
			A.WheelRadius = 49.f;
			A.TurretPivot = FVector(-155.f, 0.f, 50.f);
			A.Muzzles[0] = { FVector(-50.f, 10.f, 87.f) };
		}

		// ---- Bulwark: tank ----
		{
			FVehicleArt& A = T[int32(EArenaONS_VehicleType::Bulwark)];
			A.UE2Class = TEXT("Onslaught.ONSHoverTank");
			A.BuildEffect = TEXT("Onslaught.ONSTankBuildEffect");
			A.Mesh = TEXT("SkeletalMeshes/ONSVehicles-A/HoverTank");
			A.MeshOffset = FVector(0.f, 0.f, -40.f);
			A.Skins = { { TEXT("Materials/VMVehicles-TX/HoverTankGroup_HoverTankChassisFinalRED"), TEXT("Materials/VMVehicles-TX/HoverTankGroup_HoverTankChassisFinalBLUE") } };
			for (const TCHAR* Bone : { TEXT("RollerR1"), TEXT("RollerR2"), TEXT("RollerR3"), TEXT("RollerR4"), TEXT("RollerR5") })
			{
				A.Spinners.Add({ Bone, 57.f, 1.f });
			}
			for (const TCHAR* Bone : { TEXT("RollerL1"), TEXT("RollerL2"), TEXT("RollerL3"), TEXT("RollerL4"), TEXT("RolleL5") })
			{
				A.Spinners.Add({ Bone, 57.f, -1.f });
			}
			{
				FGun G;
				G.Mesh = TEXT("SkeletalMeshes/ONSWeapons-A/HoverTankCannon");
				G.AttachBone = TEXT("TankCannonWeapon");
				G.Aim = EAim::Driver;
				G.YawBone = TEXT("TankTurret");
				G.PitchBone = TEXT("TankBarrel");
				G.MuzzleBone = TEXT("TankBarrel");
				G.MuzzleOffset = FVector(440.f, 0.f, 12.f);
				G.ServesGuns = { 0 };
				A.Guns.Add(G);
			}
			{
				// Coaxial repeater on the turret roof: yaws with the turret, pitches with the barrel.
				FGun G;
				G.Mesh = TEXT("SkeletalMeshes/ONSWeapons-A/TankMachineGun");
				G.AttachBone = TEXT("TankTurret");
				G.ParentGun = 0;
				G.AttachOffset = FVector(0.f, 0.f, 83.2f);
				G.Aim = EAim::Driver;
				G.PitchBone = TEXT("Object02");
				G.MuzzleBone = TEXT("Object02");
				G.MuzzleOffset = FVector(170.f, 0.f, 16.f);
				G.ServesGuns = { 1 };
				A.Guns.Add(G);
			}
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/TankDead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/Tank_TankStart01");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/Tank_TankStop01");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion01");
			A.GunSound[0] = TEXT("Sounds/ONSVehicleSounds-S/Tank_TankFire01");
			A.GunSound[1] = TEXT("Sounds/ONSVehicleSounds-S/Tank_TankMachineGun01");
			A.HalfExtent = FVector(400.f, 265.f, 60.f);
			A.SuspensionPoints = { FVector(300.f, 215.f, -60.f), FVector(300.f, -215.f, -60.f), FVector(0.f, 215.f, -60.f), FVector(0.f, -215.f, -60.f),
				FVector(-300.f, 215.f, -60.f), FVector(-300.f, -215.f, -60.f) };
			A.RestLength = 45.f;
			A.RestCompression = 0.45f;
			A.WheelRadius = 33.f;
			A.TurretPivot = FVector(-145.7f, 0.f, 133.3f);
			A.BarrelPivot = FVector(144.1f, 0.f, 16.3f);
			A.Muzzles[0] = { FVector(440.f, 0.f, 12.f) };
			A.Muzzles[1] = { FVector(26.f, 0.f, 88.f) };
		}

		// ---- Kestrel: gunship ----
		{
			FVehicleArt& A = T[int32(EArenaONS_VehicleType::Kestrel)];
			A.UE2Class = TEXT("Onslaught.ONSAttackCraft");
			A.BuildEffect = TEXT("Onslaught.ONSAttackCraftBuildEffect");
			A.Mesh = TEXT("SkeletalMeshes/ONSVehicles-A/AttackCraft");
			A.MeshOffset = FVector(110.f, 0.f, -10.f);
			A.Skins = { { TEXT("Materials/VMVehicles-TX/AttackCraftGroup_AttackCraftChassisFinalRED"), TEXT("Materials/VMVehicles-TX/AttackCraftGroup_AttackCraftChassisFInalBLUE") } };
			{
				// (the mesh is invisible: it only says where the shots come from)
				FGun G;
				G.Mesh = TEXT("SkeletalMeshes/ONSWeapons-A/PlasmaGun");
				G.AttachBone = TEXT("PlasmaGunAttachment");
				G.Aim = EAim::Driver;
				G.YawBone = TEXT("PlasmaGunBarrel");
				G.PitchBone = TEXT("PlasmaGunBarrel");
				G.MuzzleBone = TEXT("PlasmaGunBarrel");
				G.MuzzleOffset = FVector(0.f, 0.f, 0.f);
				G.MuzzleSpread = 200.f;
				G.ServesGuns = { 0, 1 };
				G.bTeamSkin = false;
				A.Guns.Add(G);
			}
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/AttackCraftDead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/AttackCraft_AttackCraftStartUp");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/AttackCraft_AttackCraftShutDown");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion03");
			A.GunSound[0] = TEXT("Sounds/ONSVehicleSounds-S/AttackCraft_AttackCraftFire01");
			A.GunSoundInterval[0] = 0.15f;
			A.HalfExtent = FVector(270.f, 155.f, 90.f);
			A.SuspensionPoints = { FVector(120.f, 70.f, -80.f), FVector(120.f, -70.f, -80.f), FVector(-160.f, 70.f, -80.f), FVector(-160.f, -70.f, -80.f) };
			A.RestLength = 110.f;
			A.RestCompression = 0.25f;
			A.WheelRadius = 0.f;
			A.Muzzles[0] = { FVector(250.f, 22.f, -100.f), FVector(250.f, -22.f, -100.f) };
			A.Muzzles[1] = { FVector(120.f, 150.f, -55.f), FVector(120.f, -150.f, -55.f) };
		}

		// ---- Caravan: transport with a rear gunner ----
		{
			FVehicleArt& A = T[int32(EArenaONS_VehicleType::Caravan)];
			A.UE2Class = TEXT("Onslaught.ONSPRV");
			A.SeatClass = TEXT("Onslaught.ONSPRVRearGunPawn");
			A.BuildEffect = TEXT("Onslaught.ONSPRVBuildEffect");
			A.Mesh = TEXT("SkeletalMeshes/ONSVehicles-A/PRVchassis");
			A.MeshOffset = FVector(40.f, 0.f, -32.f);
			A.Scale = 0.8f;
			A.Skins = { { TEXT("Materials/VMVehicles-TX/NEWprvGroup_newPRVredSHAD"), TEXT("Materials/VMVehicles-TX/NEWprvGroup_newPRVshad") } };
			// Licence tag panel: no material on the mesh (the source game fills it in from script).
			A.SlotMaterials = { { 3, TEXT("Materials/VMVehicles-TX/NEWprvGroup_PRVtag") } };
			A.Wheels = { { TEXT("RightFrontTIRE"), 0, true }, { TEXT("LeftFrontTIRE"), 1, true }, { TEXT("RightRearTIRe"), 2, false }, { TEXT("LeftRearTIRE"), 3, false } };
			{
				FGun G;
				G.Mesh = TEXT("SkeletalMeshes/ONSWeapons-A/PRVrearGUN");
				G.AttachBone = TEXT("Dummy02");
				G.Aim = EAim::Rear;
				G.YawBone = TEXT("REARgunBASE");
				G.PitchBone = TEXT("REARgunTURRET");
				G.MuzzleBone = TEXT("Dummy02");
				G.MuzzleSpread = 24.f;
				G.ServesGuns = { 0, 1 };
				A.Guns.Add(G);
			}
			{
				// Roof gun pod: decoration (the Caravan has one gunner seat).
				FGun G;
				G.Mesh = TEXT("SkeletalMeshes/ONSWeapons-A/PRVsideGun");
				G.AttachBone = TEXT("Dummy01");
				A.Guns.Add(G);
			}
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/newPRVdead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/PRV_PRVStart01");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/PRV_PRVStop01");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion04");
			A.GunSound[0] = TEXT("Sounds/ONSVehicleSounds-S/PRV_PRVFire02");
			A.GunSound[1] = TEXT("Sounds/ONSVehicleSounds-S/PRV_PRVFire04");
			A.GunSoundInterval[0] = 0.25f;
			A.HalfExtent = FVector(328.f, 184.f, 88.f);
			A.SuspensionPoints = { FVector(229.1f, 164.3f, -62.8f), FVector(229.1f, -164.3f, -62.8f), FVector(-194.9f, 164.3f, -62.8f), FVector(-194.9f, -164.3f, -62.8f) };
			A.RestLength = 36.f;
			A.RestCompression = 0.45f;
			A.WheelRadius = 71.f;
			A.RearTurretPivot = FVector(-213.9f, -6.6f, -16.7f);
			A.RearBarrelPivot = FVector(22.1f, -1.8f, 142.8f);
			A.RearSeatOffset = FVector(0.f, 0.f, 160.f);
			A.Muzzles[0] = { FVector(141.f, 9.6f, 41.6f), FVector(141.f, -9.6f, 41.6f) };
			A.Muzzles[1] = { FVector(141.f, 0.f, 48.f) };
		}
		return T;
	}

}

uint8 ArenaArtVehicles::GetEnginePitch(const FString& UE2Class, double Speed)
{
	struct FRule
	{
		double MaxSpeed = 0.0, From = 64.0, To = 128.0;
	};
	static TMap<FString, FRule> Rules;
	const FRule* Rule = Rules.Find(UE2Class);
	if (!Rule)
	{
		FRule Now;
		FArenaUE2ActorDesc Desc;
		if (ArenaUE2Effects::GetAnyClassDesc(UE2Class, Desc))
		{
			Now.MaxSpeed = Desc.Props.Num(TEXT("MaxPitchSpeed")) * ArenaUE2World::Scale;
			Now.From = Desc.IsA(TEXT("ONSBomber")) ? 96.0 : 64.0;
			Now.To = Desc.IsA(TEXT("ONSAttackCraft")) ? 96.0 : 128.0;
			if (Desc.IsA(TEXT("ONSWheeledCraft")))
			{
				// (by the engine's speed in the gear it is in, which is not known here)
				Now.MaxSpeed = 1600.0 * ArenaUE2World::Scale;
				Now.To = 96.0;
			}
		}
		Rule = &Rules.Add(UE2Class, Now);
	}
	return uint8(Rule->MaxSpeed > 0.0 ? FMath::Lerp(Rule->From, Rule->To, FMath::Min(Speed / Rule->MaxSpeed, 1.0)) : Rule->From);
}

const ArenaArtVehicles::FVehicleArt* ArenaArtVehicles::Find(EArenaONS_VehicleType Type)
{
	static const TArray<FVehicleArt> Table = ArenaArtVehiclesPrivate::BuildTable();
	return Table.IsValidIndex(int32(Type)) ? &Table[int32(Type)] : nullptr;
}

USkeletalMesh* ArenaArtVehicles::LoadChassis(EArenaONS_VehicleType Type)
{
	const FVehicleArt* Art = Find(Type);
	return (Art && Art->Mesh) ? ArenaArt::Load<USkeletalMesh>(Art->Mesh) : nullptr;
}

bool ArenaArtVehicles::IsAvailable(EArenaONS_VehicleType Type)
{
	return ArenaArt::IsEnabled() && LoadChassis(Type) != nullptr;
}

void ArenaArtVehicles::ApplyToSpec(const FVehicleArt& Art, FArenaONS_VehicleSpec& S)
{
	S.HalfExtent = Art.HalfExtent;
	S.SuspensionPoints = Art.SuspensionPoints;
	S.RestLength = Art.RestLength;
	S.RestCompression = Art.RestCompression;
	S.WheelRadius = Art.WheelRadius;
	// what its class in UT2004 says
	const auto Value = [](const FString& Class, const TCHAR* Property, float Default)
	{
		const FString Text = ArenaSP::GetStockValue(Class, Property);
		return Text.IsEmpty() ? Default : FCString::Atof(*Text);
	};
	const auto Place = [&Art](const TCHAR* Property, const FVector& Default)
	{
		FVector Out;
		return Out.InitFromString(ArenaSP::GetStockValue(Art.UE2Class, Property)) ? Out * ArenaUE2World::Scale : Default;
	};
	S.MaxHealth = Value(Art.UE2Class, TEXT("HealthMax"), S.MaxHealth);
	S.CameraDistance = Value(Art.UE2Class, TEXT("TPCamDistance"), S.CameraDistance / ArenaUE2World::Scale) * ArenaUE2World::Scale;
	S.CameraHeight = Place(TEXT("TPCamWorldOffset"), FVector(0.0, 0.0, S.CameraHeight)).Z;
	S.CameraLookAt = Art.MeshOffset + Place(TEXT("TPCamLookat"), FVector::ZeroVector);
	if (const FArenaONS_GunSpec* const Turret = S.Guns.FindByPredicate([](const FArenaONS_GunSpec& Gun) { return Gun.bTurret && !Gun.UE2Class.IsEmpty(); }))
	{
		constexpr float Degrees = 360.f / 65536.f;
		S.TurretMaxPitch = Value(Turret->UE2Class, TEXT("PitchUpLimit"), S.TurretMaxPitch / Degrees) * Degrees;
		S.TurretMinPitch = (Value(Turret->UE2Class, TEXT("PitchDownLimit"), S.TurretMinPitch / Degrees + 65536.f) - 65536.f) * Degrees;
		S.TurretRate = Value(Turret->UE2Class, TEXT("RotationsPerSecond"), S.TurretRate / 360.f) * 360.f;
	}
	for (int32 i = 0; i < S.Guns.Num() && i < 4; ++i)
	{
		if (Art.Muzzles[i].Num() > 0)
		{
			S.Guns[i].Muzzles = Art.Muzzles[i];
		}
	}
}

UMaterialInterface* ArenaArtVehicles::LoadSkin(const FSkin& Skin, int32 Team)
{
	const TCHAR* Path = (Team == 1 && Skin.Blue) ? Skin.Blue : Skin.Red;
	return Path ? ArenaArt::Load<UMaterialInterface>(Path) : nullptr;
}

USoundBase* ArenaArtVehicles::LoadSound(const TCHAR* Path)
{
	return Path ? ArenaArt::Load<USoundBase>(Path) : nullptr;
}

UAnimSequence* ArenaArtVehicles::FindDrivingAnim(const AArenaCharacter& Who)
{
	// (Vehicle.AttachDriver: a model without that animation stays as it last stood)
	const FArenaPawnAnim* const Its = Who.GetBodyAnim();
	for (const TCHAR* const Name : { TEXT("Vehicle_Driving"), TEXT("Idle_Rest"), TEXT("Idle_Rifle"), TEXT("Crouch") })
	{
		if (const UAnimSequence* const Found = Its ? Its->GetSequence(Name) : nullptr)
		{
			return const_cast<UAnimSequence*>(Found);
		}
	}
	return nullptr;
}

// =================================================================================================
// Rig
// =================================================================================================

namespace
{
	UPoseableMeshComponent* MakePoseable(AActor* Owner, USceneComponent* Parent, USkeletalMesh* Mesh, FName Socket, const FVector& Offset)
	{
		UPoseableMeshComponent* C = NewObject<UPoseableMeshComponent>(Owner);
		C->SetSkinnedAssetAndUpdate(Mesh);
		C->SetupAttachment(Parent, Socket);
		C->SetRelativeLocation(Offset);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCollisionResponseToAllChannels(ECR_Ignore);
		C->SetGenerateOverlapEvents(false);
		C->SetCanEverAffectNavigation(false);
		C->SetCastShadow(true);
		C->bComponentUseFixedSkelBounds = true;
		C->RegisterComponent();
		return C;
	}

	int32 BoneIndexOf(const UPoseableMeshComponent* C, const TCHAR* Bone)
	{
		return (C && Bone) ? C->GetBoneIndex(FName(Bone)) : INDEX_NONE;
	}
}

bool FArenaVehicleArtRig::Build(AActor* Owner, USceneComponent* Parent, EArenaONS_VehicleType Type, int32 Team)
{
	using namespace ArenaArtVehicles;
	const FVehicleArt* A = Find(Type);
	USkeletalMesh* Mesh = LoadChassis(Type);
	if (!Owner || !Parent || !A || !Mesh || !ArenaArt::IsEnabled())
	{
		return false;
	}
	Art = A;
	Chassis = MakePoseable(Owner, Parent, Mesh, NAME_None, A->MeshOffset);
	Chassis->SetRelativeScale3D(FVector(A->Scale));
	for (const TPair<int32, const TCHAR*>& SM : A->SlotMaterials)
	{
		if (UMaterialInterface* M = ArenaArt::Load<UMaterialInterface>(SM.Value))
		{
			Chassis->SetMaterial(SM.Key, M);
		}
	}

	WheelBones.Reset();
	for (const FWheel& W : A->Wheels)
	{
		WheelBones.Add(BoneIndexOf(Chassis, W.Bone));
	}
	SpinnerBones.Reset();
	for (const FSpinner& S : A->Spinners)
	{
		SpinnerBones.Add(BoneIndexOf(Chassis, S.Bone));
	}

	Guns.Reset();
	GunYawBones.Reset();
	GunPitchBones.Reset();
	for (const FGun& G : A->Guns)
	{
		USkeletalMesh* GunMesh = ArenaArt::Load<USkeletalMesh>(G.Mesh);
		USceneComponent* GunParent = Chassis;
		if (G.ParentGun >= 0)
		{
			GunParent = Guns.IsValidIndex(G.ParentGun) ? Guns[G.ParentGun].Get() : nullptr;
		}
		UPoseableMeshComponent* GC = (GunMesh && GunParent) ? MakePoseable(Owner, GunParent, GunMesh, G.AttachBone ? FName(G.AttachBone) : NAME_None, G.AttachOffset) : nullptr;
		Guns.Add(GC);
		GunYawBones.Add(BoneIndexOf(GC, G.YawBone));
		GunPitchBones.Add(BoneIndexOf(GC, G.PitchBone));
	}

	SkinTeam = -2;
	SetTeam(Team);
	UpdatePose(FArenaVehicleArtPose());
	return true;
}

void FArenaVehicleArtRig::SetTeam(int32 Team)
{
	using namespace ArenaArtVehicles;
	if (!IsValid() || SkinTeam == Team)
	{
		return;
	}
	SkinTeam = Team;
	// ONSVehicle.TeamChanged and ONSWeapon.SetTeam only change Skins[0]
	auto Apply = [this, Team](UPoseableMeshComponent* C)
	{
		const USkeletalMesh* Mesh = C ? Cast<USkeletalMesh>(C->GetSkinnedAsset()) : nullptr;
		const UMaterialInterface* Own = Mesh && Mesh->GetMaterials().Num() ? Mesh->GetMaterials()[0].MaterialInterface.Get() : nullptr;
		const FString Path = ArenaRuntimeContent::GetSourcePath(Own);
		const auto IsOwn = [Own, &Path](const UMaterialInterface* M) { return M && (M == Own || (!Path.IsEmpty() && Path.Equals(ArenaRuntimeContent::GetSourcePath(M), ESearchCase::IgnoreCase))); };
		for (const FSkin& S : Art->Skins)
		{
			if (Own && (IsOwn(LoadSkin(S, 0)) || IsOwn(LoadSkin(S, 1))))
			{
				if (UMaterialInterface* M = LoadSkin(S, Team))
				{
					C->SetMaterial(0, M);
				}
			}
		}
	};
	Apply(Chassis);
	for (int32 g = 0; g < Guns.Num(); ++g)
	{
		if (Art->Guns.IsValidIndex(g) && Art->Guns[g].bTeamSkin)
		{
			Apply(Guns[g]);
		}
	}
}

FTransform FArenaVehicleArtRig::GetRefComponentSpace(const UPoseableMeshComponent* Mesh, int32 BoneIndex) const
{
	const USkinnedAsset* Asset = Mesh ? Mesh->GetSkinnedAsset() : nullptr;
	if (!Asset || BoneIndex == INDEX_NONE)
	{
		return FTransform::Identity;
	}
	const FReferenceSkeleton& Ref = Asset->GetRefSkeleton();
	FTransform T = Ref.GetRefBonePose()[BoneIndex];
	for (int32 P = Ref.GetParentIndex(BoneIndex); P != INDEX_NONE; P = Ref.GetParentIndex(P))
	{
		T = T * Ref.GetRefBonePose()[P];
	}
	return T;
}

void FArenaVehicleArtRig::PoseBone(UPoseableMeshComponent* Mesh, int32 BoneIndex, const FTransform& ComponentSpace, TMap<int32, FTransform>& Posed) const
{
	const USkinnedAsset* Asset = Mesh ? Mesh->GetSkinnedAsset() : nullptr;
	if (!Asset || BoneIndex == INDEX_NONE || !Mesh->BoneSpaceTransforms.IsValidIndex(BoneIndex))
	{
		return;
	}
	const FReferenceSkeleton& Ref = Asset->GetRefSkeleton();
	// Current component-space transform of the parent: posed this frame, or reference pose under posed ancestors.
	FTransform ParentCS = FTransform::Identity;
	TArray<int32, TInlineAllocator<8>> Chain;
	for (int32 P = Ref.GetParentIndex(BoneIndex); P != INDEX_NONE; P = Ref.GetParentIndex(P))
	{
		if (const FTransform* Found = Posed.Find(P))
		{
			ParentCS = *Found;
			break;
		}
		Chain.Add(P);
	}
	for (int32 i = Chain.Num() - 1; i >= 0; --i)
	{
		ParentCS = Ref.GetRefBonePose()[Chain[i]] * ParentCS;
	}
	Mesh->BoneSpaceTransforms[BoneIndex] = ComponentSpace.GetRelativeTransform(ParentCS);
	Posed.Add(BoneIndex, ComponentSpace);
}

void FArenaVehicleArtRig::UpdatePose(const FArenaVehicleArtPose& Pose)
{
	using namespace ArenaArtVehicles;
	if (!IsValid())
	{
		return;
	}

	// ---- chassis: wheels and rollers ----
	{
		TMap<int32, FTransform> Posed;
		for (int32 i = 0; i < Art->Wheels.Num() && i < WheelBones.Num(); ++i)
		{
			const int32 Bone = WheelBones[i];
			if (Bone == INDEX_NONE)
			{
				continue;
			}
			const FWheel& W = Art->Wheels[i];
			FTransform CS = GetRefComponentSpace(Chassis, Bone);
			const float Offset = Pose.WheelOffsets.IsValidIndex(W.SuspensionIndex) ? Pose.WheelOffsets[W.SuspensionIndex] : 0.f;
			const FQuat Delta = FRotator(0.f, W.bSteer ? Pose.SteerDegrees : 0.f, 0.f).Quaternion() * FRotator(-Pose.WheelSpin, 0.f, 0.f).Quaternion();
			CS.SetRotation(Delta * CS.GetRotation());
			CS.AddToTranslation(FVector(0.f, 0.f, Offset / Art->Scale));
			PoseBone(Chassis, Bone, CS, Posed);
		}
		if (Art->Spinners.Num() > 0)
		{
			// Each side rolls with its own ground speed (pivot turns spin the sides in opposite directions).
			const float YawRad = FMath::DegreesToRadians(Pose.YawRate);
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const float SideSign = Side == 0 ? 1.f : -1.f;
				const float Radius = Art->Spinners[0].Radius;
				const float V = Pose.ForwardSpeed - SideSign * YawRad * 215.f;
				RollerSpin[Side] = FMath::Fmod(RollerSpin[Side] + V * Pose.DeltaSeconds / (Radius * 2.f * PI) * 360.f, 360.f);
			}
			for (int32 i = 0; i < Art->Spinners.Num() && i < SpinnerBones.Num(); ++i)
			{
				const int32 Bone = SpinnerBones[i];
				if (Bone == INDEX_NONE)
				{
					continue;
				}
				FTransform CS = GetRefComponentSpace(Chassis, Bone);
				const float Spin = RollerSpin[Art->Spinners[i].Side > 0.f ? 0 : 1];
				CS.SetRotation(FRotator(-Spin, 0.f, 0.f).Quaternion() * CS.GetRotation());
				PoseBone(Chassis, Bone, CS, Posed);
			}
		}
		if (Posed.Num() > 0)
		{
			Chassis->MarkRefreshTransformDirty();
			Chassis->RefreshBoneTransforms();
		}
	}

	// ---- guns: yaw / pitch bones follow the aim ----
	for (int32 g = 0; g < Guns.Num() && g < Art->Guns.Num(); ++g)
	{
		UPoseableMeshComponent* GC = Guns[g];
		const FGun& G = Art->Guns[g];
		if (!GC || G.Aim == EAim::None)
		{
			continue;
		}
		const float Yaw = G.Aim == EAim::Rear ? Pose.RearTurretYaw : Pose.TurretYaw;
		const float Pitch = G.Aim == EAim::Rear ? Pose.RearTurretPitch : Pose.TurretPitch;
		TMap<int32, FTransform> Posed;
		const int32 YawBone = GunYawBones[g];
		const int32 PitchBone = GunPitchBones[g];
		const FQuat YawQ = FRotator(0.f, YawBone != INDEX_NONE ? Yaw : 0.f, 0.f).Quaternion();
		FVector YawPivot = FVector::ZeroVector;
		if (YawBone != INDEX_NONE)
		{
			FTransform CS = GetRefComponentSpace(GC, YawBone);
			YawPivot = CS.GetLocation();
			CS.SetRotation(YawQ * CS.GetRotation());
			PoseBone(GC, YawBone, CS, Posed);
		}
		if (PitchBone != INDEX_NONE)
		{
			FTransform CS = GetRefComponentSpace(GC, PitchBone);
			const FQuat Full = FRotator(Pitch, YawBone != INDEX_NONE ? Yaw : 0.f, 0.f).Quaternion();
			CS.SetRotation(Full * CS.GetRotation());
			CS.SetLocation(YawPivot + YawQ.RotateVector(CS.GetLocation() - YawPivot));
			PoseBone(GC, PitchBone, CS, Posed);
		}
		if (Posed.Num() > 0)
		{
			GC->MarkRefreshTransformDirty();
			GC->RefreshBoneTransforms();
		}
	}
}

void FArenaVehicleArtRig::UpdateEngine(bool bRunning, double Speed)
{
	// (ONSVehicle.KDriverEnter: AmbientSound = IdleSound)
	FArenaUE2ActorDesc Desc;
	if (bRunning && IsValid() && ArenaUE2Effects::GetAnyClassDesc(Art->UE2Class, Desc))
	{
		AArenaAmbientSound::Play(EngineHum, *Chassis, { Desc.Props.Str(TEXT("IdleSound")), float(Desc.Props.Num(TEXT("SoundRadius"), 64.0)), uint8(Desc.Props.Num(TEXT("SoundVolume"), 128.0)),
			ArenaArtVehicles::GetEnginePitch(Art->UE2Class, Speed) });
	}
	else if (EngineHum.IsValid())
	{
		EngineHum->Destroy();
	}
}

void FArenaRider::Show(const AArenaCharacter* Who, USceneComponent* At, FName Bone, const FVector& Offset, const FRotator& Turn)
{
	const USkeletalMeshComponent* const Its = Who && At ? Who->GetMesh() : nullptr;
	USkeletalMesh* const Mesh = Its ? Its->GetSkeletalMeshAsset() : nullptr;
	UAnimSequence* const Pose = Mesh ? ArenaArtVehicles::FindDrivingAnim(*Who) : nullptr;
	if (!Pose)
	{
		Sits.Reset();
		if (Body)
		{
			Body->SetVisibility(false);
		}
		return;
	}
	if (!Body)
	{
		Body = NewObject<USkeletalMeshComponent>(At->GetOwner());
		Body->SetUsingAbsoluteScale(true); // (a gun is drawn smaller than it was made, who mans it isn't)
		Body->SetupAttachment(At, Bone);
		Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Body->SetGenerateOverlapEvents(false);
		Body->SetCanEverAffectNavigation(false);
		Body->RegisterComponent();
	}
	if (Sits.Get() != Who || Body->GetSkeletalMeshAsset() != Mesh)
	{
		Sits = Who;
		Body->SetSkeletalMeshAsset(Mesh);
		for (int32 i = 0; i < Its->GetNumMaterials(); ++i)
		{
			Body->SetMaterial(i, Its->GetMaterial(i));
		}
		Body->SetRelativeScale3D(Its->GetComponentScale());
		Body->PlayAnimation(Pose, true);
		Body->SetVisibility(true);
	}
	// (UE2 draws a pawn a little below its place, whichever way what it sits in leans)
	const FTransform Frame = At->GetSocketTransform(Bone);
	const FVector Lower(0.0, 0.0, AArenaCharacter::GetBodyOffset(ArenaTuning::CapsuleHalfHeight));
	Body->SetRelativeLocationAndRotation(Frame.InverseTransformVector(Frame.TransformVectorNoScale(Offset) + Lower), Turn);
}

TOptional<FTransform> FArenaRider::GetPlace() const
{
	return Body && Sits.IsValid() ? TOptional<FTransform>(Body->GetComponentTransform()) : TOptional<FTransform>();
}

TOptional<FVector> FArenaRider::GetSeat() const
{
	// (his model hangs a little below his place: Show)
	return Body && Sits.IsValid() ? TOptional<FVector>(Body->GetComponentLocation() - FVector(0.0, 0.0, AArenaCharacter::GetBodyOffset(ArenaTuning::CapsuleHalfHeight))) : TOptional<FVector>();
}

void FArenaVehicleArtRig::SetRider(int32 Seat, const AArenaCharacter* Who)
{
	if (!IsValid() || Seat < 0 || Seat >= int32(UE_ARRAY_COUNT(Riders)))
	{
		return;
	}
	// a gunner sits on his gun and turns with it (ONSWeaponPawn.AttachDriver)
	USceneComponent* At = Chassis;
	if (Seat > 0)
	{
		const int32 Gun = Art->Guns.IndexOfByPredicate([](const ArenaArtVehicles::FGun& G) { return G.Aim == ArenaArtVehicles::EAim::Rear; });
		At = Guns.IsValidIndex(Gun) ? Guns[Gun].Get() : nullptr;
	}
	FPlace& Place = Places[Seat];
	if (!Place.bKnown && Who && At)
	{
		Place.bKnown = true;
		const FString Class = Seat == 0 ? Art->UE2Class : Art->SeatClass;
		Place.bShows = ArenaSP::GetStockValue(Class, TEXT("bDrawDriverInTP")).ToBool();
		Place.Offset.InitFromString(ArenaSP::GetStockValue(Class, TEXT("DrivePos")));
		if (Seat > 0)
		{
			Place.Bone = ArenaRuntimeSkeletal::FindBone(*At, FName(*ArenaSP::GetStockValue(ArenaSP::GetStockValue(Class, TEXT("GunClass")), TEXT("GunnerAttachmentBone"))));
		}
		Place.Offset = ArenaRuntimeSkeletal::GetAttachOffset(Place.Offset, *At, !Place.Bone.IsNone()) * (Seat > 0 ? At->GetComponentScale().X : 1.0);
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Vehicle art: seat %d of %s: %s at %s of %s"), Seat, *Class, Place.bShows ? TEXT("shown") : TEXT("not shown"), *Place.Offset.ToCompactString(), *Place.Bone.ToString());
	}
	Riders[Seat].Show(Place.bShows ? Who : nullptr, At, Place.Bone, Place.Offset, Place.Turn);
}

bool FArenaVehicleArtRig::GetMuzzle(int32 GunIndex, int32 Shot, FVector& OutLocation) const
{
	if (!IsValid())
	{
		return false;
	}
	for (int32 g = 0; g < Guns.Num() && g < Art->Guns.Num(); ++g)
	{
		const ArenaArtVehicles::FGun& G = Art->Guns[g];
		const UPoseableMeshComponent* GC = Guns[g];
		if (!GC || !G.MuzzleBone || !G.ServesGuns.Contains(GunIndex))
		{
			continue;
		}
		const FName Bone(G.MuzzleBone);
		if (GC->GetBoneIndex(Bone) == INDEX_NONE)
		{
			return false;
		}
		const FTransform T = GC->GetSocketTransform(Bone, RTS_World);
		FVector Local = G.MuzzleOffset;
		if (G.MuzzleSpread > 0.f)
		{
			Local.Y += (Shot % 2 == 0 ? 0.5f : -0.5f) * G.MuzzleSpread;
		}
		OutLocation = T.TransformPosition(Local);
		return true;
	}
	return false;
}

UPoseableMeshComponent* FArenaVehicleArtRig::GetGun(int32 GunIndex) const
{
	for (int32 g = 0; IsValid() && g < Guns.Num() && g < Art->Guns.Num(); ++g)
	{
		if (Guns[g] && Art->Guns[g].ServesGuns.Contains(GunIndex))
		{
			return Guns[g];
		}
	}
	return nullptr;
}

FTransform FArenaVehicleArtRig::GetChassisTransform() const
{
	return Chassis ? Chassis->GetComponentTransform() : FTransform::Identity;
}
