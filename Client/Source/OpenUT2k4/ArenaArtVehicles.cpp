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
#include "ArenaVehicleDrive.h"
#include "ArenaVehicleGuns.h"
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
#include "Net/UE2NetModContent.h"
#include "Net/UE2NetModWeapons.h"
#include "UScript/ArenaUScript.h"
#include "UScript/UScriptRuntime.h"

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
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/HoverBikeDead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/HoverBike_HoverBikeStart01");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/HoverBike_HoverBikeStop01");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion02");
			A.HalfExtent = FVector(175.f, 120.f, 50.f);
			A.SuspensionPoints = { FVector(100.f, 80.f, -45.f), FVector(100.f, -80.f, -45.f), FVector(-100.f, 80.f, -45.f), FVector(-100.f, -80.f, -45.f) };
			A.RestLength = 100.f;
			A.RestCompression = 0.4f;
			A.WheelRadius = 0.f;
		}

		// ---- Dustrunner: 4-wheel buggy ----
		{
			FVehicleArt& A = T[int32(EArenaONS_VehicleType::Dustrunner)];
			A.UE2Class = TEXT("Onslaught.ONSRV");
			A.BuildEffect = TEXT("Onslaught.ONSRVBuildEffect");
			A.Mesh = TEXT("SkeletalMeshes/ONSVehicles-A/RV");
			A.MeshOffset = FVector(10.f, 0.f, -10.f);
			A.Skins = { { TEXT("Materials/VMVehicles-TX/RVGroup_RVChassisFinalRED"), TEXT("Materials/VMVehicles-TX/RVGroup_RVChassisFinalBLUE") } };
			A.Wheels = { { TEXT("tire"), 0, 1 }, { TEXT("tire03"), 1, 1 }, { TEXT("tire02"), 2, 0 }, { TEXT("tire04"), 3, 0 } };
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/RVDead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/RV_RVStart01");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/RV_RVStop01");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion01");
			A.HalfExtent = FVector(180.f, 110.f, 40.f);
			// Same order as the wheel bones: front right, front left, rear right, rear left.
			A.SuspensionPoints = { FVector(130.6f, 114.9f, -40.f), FVector(130.6f, -111.7f, -40.f), FVector(-140.5f, 113.6f, -40.f), FVector(-140.3f, -111.7f, -40.f) };
			A.RestLength = 40.f;
			A.RestCompression = 0.45f;
			A.WheelRadius = 49.f;
		}

		// ---- Bulwark: tank ----
		{
			FVehicleArt& A = T[int32(EArenaONS_VehicleType::Bulwark)];
			A.UE2Class = TEXT("Onslaught.ONSHoverTank");
			A.BuildEffect = TEXT("Onslaught.ONSTankBuildEffect");
			A.Mesh = TEXT("SkeletalMeshes/ONSNewTank-A/HoverTank");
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
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/TankDead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/Tank_TankStart01");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/Tank_TankStop01");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion01");
			A.HalfExtent = FVector(400.f, 265.f, 60.f);
			A.SuspensionPoints = { FVector(300.f, 215.f, -60.f), FVector(300.f, -215.f, -60.f), FVector(0.f, 215.f, -60.f), FVector(0.f, -215.f, -60.f),
				FVector(-300.f, 215.f, -60.f), FVector(-300.f, -215.f, -60.f) };
			A.RestLength = 45.f;
			A.RestCompression = 0.45f;
			A.WheelRadius = 33.f;
		}

		// ---- Kestrel: gunship ----
		{
			FVehicleArt& A = T[int32(EArenaONS_VehicleType::Kestrel)];
			A.UE2Class = TEXT("Onslaught.ONSAttackCraft");
			A.BuildEffect = TEXT("Onslaught.ONSAttackCraftBuildEffect");
			A.Mesh = TEXT("SkeletalMeshes/ONSVehicles-A/AttackCraft");
			A.MeshOffset = FVector(110.f, 0.f, -10.f);
			A.Skins = { { TEXT("Materials/VMVehicles-TX/AttackCraftGroup_AttackCraftChassisFinalRED"), TEXT("Materials/VMVehicles-TX/AttackCraftGroup_AttackCraftChassisFInalBLUE") } };
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/AttackCraftDead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/AttackCraft_AttackCraftStartUp");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/AttackCraft_AttackCraftShutDown");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion03");
			A.HalfExtent = FVector(270.f, 155.f, 90.f);
			A.SuspensionPoints = { FVector(120.f, 70.f, -80.f), FVector(120.f, -70.f, -80.f), FVector(-160.f, 70.f, -80.f), FVector(-160.f, -70.f, -80.f) };
			A.RestLength = 110.f;
			A.RestCompression = 0.25f;
			A.WheelRadius = 0.f;
		}

		// ---- Caravan: transport with a rear gunner ----
		{
			FVehicleArt& A = T[int32(EArenaONS_VehicleType::Caravan)];
			A.UE2Class = TEXT("Onslaught.ONSPRV");
			A.BuildEffect = TEXT("Onslaught.ONSPRVBuildEffect");
			A.Mesh = TEXT("SkeletalMeshes/ONSVehicles-A/PRVchassis");
			A.MeshOffset = FVector(40.f, 0.f, -32.f);
			A.Scale = 0.8f;
			A.Skins = { { TEXT("Materials/VMVehicles-TX/NEWprvGroup_newPRVredSHAD"), TEXT("Materials/VMVehicles-TX/NEWprvGroup_newPRVshad") } };
			// Licence tag panel: no material on the mesh (the source game fills it in from script).
			A.SlotMaterials = { { 3, TEXT("Materials/VMVehicles-TX/NEWprvGroup_PRVtag") } };
			A.Wheels = { { TEXT("RightFrontTIRE"), 0, 1 }, { TEXT("LeftFrontTIRE"), 1, 1 }, { TEXT("RightRearTIRe"), 2, 0 }, { TEXT("LeftRearTIRE"), 3, 0 } };
			A.Wreck = TEXT("StaticMeshes/ONSDeadVehicles-SM/newPRVdead");
			A.StartSound = TEXT("Sounds/ONSVehicleSounds-S/PRV_PRVStart01");
			A.StopSound = TEXT("Sounds/ONSVehicleSounds-S/PRV_PRVStop01");
			A.ExplodeSound = TEXT("Sounds/ONSVehicleSounds-S/Explosions_VehicleExplosion04");
			A.HalfExtent = FVector(328.f, 184.f, 88.f);
			A.SuspensionPoints = { FVector(229.1f, 164.3f, -62.8f), FVector(229.1f, -164.3f, -62.8f), FVector(-194.9f, 164.3f, -62.8f), FVector(-194.9f, -164.3f, -62.8f) };
			A.RestLength = 36.f;
			A.RestCompression = 0.45f;
			A.WheelRadius = 71.f;
		}
		return T;
	}

	struct FEntry
	{
		FVehicleArt Art;
		bool bFitted = false;
	};

	/** Those of the table, then what FindType has read (each stays where it is). */
	TArray<TUniquePtr<FEntry>>& GetEntries()
	{
		static TArray<TUniquePtr<FEntry>> Entries = []
		{
			TArray<TUniquePtr<FEntry>> Out;
			for (FVehicleArt& Art : BuildTable())
			{
				Out.Add_GetRef(MakeUnique<FEntry>())->Art = MoveTemp(Art);
			}
			return Out;
		}();
		return Entries;
	}

	const TCHAR* Keep(const FString& Text)
	{
		static TArray<TUniquePtr<FString>> Kept;
		return Text.IsEmpty() ? nullptr : **Kept.Add_GetRef(MakeUnique<FString>(Text));
	}

	/** "ONSBPAnimations.ArtilleryMesh" as a path of ArenaArt; empty for None. */
	FString ContentPath(const TCHAR* Folder, const FString& Object)
	{
		FString Package, Name;
		return Object.Split(TEXT("."), &Package, &Name) ? FString::Printf(TEXT("%s/%s/%s"), Folder, *Package, *Name.Replace(TEXT("."), TEXT("_"))) : FString();
	}

	bool ReadClass(const FString& Class, FVehicleArt& Out)
	{
		const auto Value = [&Class](const TCHAR* Name) { const FString Text = ArenaSP::GetStockValue(Class, Name); return Text == TEXT("None") ? FString() : Text; };
		const FString Mesh = Value(TEXT("Mesh"));
		if (Mesh.IsEmpty() || Value(TEXT("HealthMax")).IsEmpty())
		{
			return false;
		}
		UE2NetModContent::EnsureConverted(Mesh, TEXT("SkeletalMesh"));
		Out.Mesh = Keep(ContentPath(TEXT("SkeletalMeshes"), Mesh));
		if (!Out.Mesh || !ArenaArt::Load<USkeletalMesh>(Out.Mesh))
		{
			return false;
		}
		FUSClass* const Its = ArenaUScript::EnsureRuntime() ? FUSRuntime::Get().FindClass(Class) : nullptr;
		FArenaVehicleRules Rules;
		const bool bStands = ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSStationaryWeaponPawn"));
		if (!Its || !Its->GetDefaultObject() || !(bStands || ArenaVehicleDrive::ReadRules(*Its->GetDefaultObject(), Rules)))
		{
			return false;
		}
		if (bStands)
		{
			Rules = FArenaVehicleRules();
		}
		using ArenaKarma::EKind;
		Out.Mode = bStands ? EArenaONS_DriveMode::Stands : Rules.Karma.Kind == EKind::Wheels ? EArenaONS_DriveMode::Wheeled : Rules.Karma.Kind == EKind::Hover ? EArenaONS_DriveMode::Hover
			: Rules.Karma.Kind == EKind::Treads ? EArenaONS_DriveMode::Tracked : EArenaONS_DriveMode::Flyer;
		for (int32 i = 0; i < Rules.WheelBones.Num(); ++i)
		{
			Out.Wheels.Add({ Keep(Rules.WheelBones[i].ToString()), i, Rules.Karma.Wheels[i].Steers });
		}
		Out.UE2Class = Keep(Class);
		Out.Name = Value(TEXT("VehicleNameString"));
		const FString Scale = Value(TEXT("DrawScale"));
		Out.Scale = Scale.IsEmpty() ? 1.f : FMath::Max(FCString::Atof(*Scale), 0.01f);
		const UE2NetModWeapons::FLook& Look = UE2NetModWeapons::FindLook(Class);
		Out.OwnSkins = Look.Skins;
		Out.TeamSkins[0] = Look.RedSkin;
		Out.TeamSkins[1] = Look.BlueSkin;
		if (const FString Wreck = Value(bStands ? TEXT("StaticMesh") : TEXT("DestroyedVehicleMesh")); !Wreck.IsEmpty())
		{
			UE2NetModContent::EnsureConverted(Wreck, TEXT("StaticMesh"));
			Out.Wreck = Keep(ContentPath(TEXT("StaticMeshes"), Wreck));
		}
		Out.StartSound = Keep(ContentPath(TEXT("Sounds"), Value(TEXT("StartUpSound"))));
		Out.StopSound = Keep(ContentPath(TEXT("Sounds"), Value(TEXT("ShutDownSound"))));
		const TArray<FString> Bangs = ArenaSP::GetStockArray(Class, TEXT("ExplosionSounds"));
		Out.ExplodeSound = Bangs.Num() ? Keep(ContentPath(TEXT("Sounds"), Bangs[0])) : nullptr;
		if (ArenaSP::IsKindOf(Class, TEXT("Onslaught.ONSHoverTank")))
		{
			Out.Spinners = BuildTable()[int32(EArenaONS_VehicleType::Bulwark)].Spinners;
		}
		return true;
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

namespace ArenaArtVehiclesPrivate
{
	FTransform GetStoredPlace(const USkinnedAsset& Mesh, int32 Bone)
	{
		const FReferenceSkeleton& Ref = Mesh.GetRefSkeleton();
		FTransform T = Ref.GetRefBonePose()[Bone];
		for (int32 P = Ref.GetParentIndex(Bone); P != INDEX_NONE; P = Ref.GetParentIndex(P))
		{
			T = T * Ref.GetRefBonePose()[P];
		}
		return T;
	}

	/** The guns that its class puts on it. False: there is no such class yet. */
	bool FitGuns(FVehicleArt& A)
	{
		const FArenaVehicleArms& Arms = ArenaVehicleGuns::Get(A.UE2Class);
		A.Guns.Reset();
		for (const FArenaVehicleGun& Gun : Arms.Guns)
		{
			FGun& Its = A.Guns.Add_GetRef({ Gun.Mesh, Gun.At, Gun.Scale, Gun.YawBone, Gun.PitchBone });
			if (!A.Name.IsEmpty())
			{
				const UE2NetModWeapons::FLook& Look = UE2NetModWeapons::FindLook(Gun.Class);
				Its.TeamSkins[0] = Look.RedSkin;
				Its.TeamSkins[1] = Look.BlueSkin;
			}
		}
		return Arms.Seats.Num() > 0;
	}

	/** UT2004 moves a vehicle as the boxes that its mesh has for Karma. False: its mesh isn't there. */
	bool FitHull(FVehicleArt& A)
	{
		const USkeletalMesh* const Mesh = ArenaArt::IsEnabled() && A.Mesh ? ArenaArt::Load<USkeletalMesh>(A.Mesh) : nullptr;
		if (!Mesh)
		{
			return false;
		}
		TArray<FBox> Boxes;
		for (const ArenaRuntimeSkeletal::FHitBox& It : ArenaRuntimeSkeletal::GetHitBoxes(Mesh))
		{
			const int32 Bone = It.bKarma ? Mesh->GetRefSkeleton().FindBoneIndex(It.Bone) : INDEX_NONE;
			if (Bone != INDEX_NONE)
			{
				const FBox Box = FBox(It.Center - It.Half, It.Center + It.Half).TransformBy(GetStoredPlace(*Mesh, Bone));
				Boxes.Add(FBox(Box.Min * A.Scale, Box.Max * A.Scale));
			}
		}
		if (Boxes.IsEmpty())
		{
			return true;
		}
		Boxes.StableSort([](const FBox& X, const FBox& Y) { return X.GetVolume() > Y.GetVolume(); });
		const FVector Middle = Boxes[0].GetCenter();
		A.MeshOffset = -Middle;
		A.HalfExtent = FVector::ZeroVector;
		for (FBox& Box : Boxes)
		{
			Box = Box.ShiftBy(-Middle);
			A.HalfExtent = A.HalfExtent.ComponentMax(Box.Min.GetAbs()).ComponentMax(Box.Max.GetAbs());
			UE_LOG(LogOpenUT2k4, Verbose, TEXT("Vehicle art: hull of %s: %s .. %s, its origin at %s"), A.UE2Class, *Box.Min.ToCompactString(), *Box.Max.ToCompactString(), *A.MeshOffset.ToCompactString());
		}
		A.Hull = MoveTemp(Boxes);
		return true;
	}
}

const ArenaArtVehicles::FVehicleArt* ArenaArtVehicles::Find(EArenaONS_VehicleType Type)
{
	TArray<TUniquePtr<ArenaArtVehiclesPrivate::FEntry>>& Entries = ArenaArtVehiclesPrivate::GetEntries();
	if (!Entries.IsValidIndex(int32(Type)))
	{
		return nullptr;
	}
	ArenaArtVehiclesPrivate::FEntry& Its = *Entries[int32(Type)];
	if (!Its.bFitted)
	{
		const bool bHull = ArenaArtVehiclesPrivate::FitHull(Its.Art), bGuns = ArenaArtVehiclesPrivate::FitGuns(Its.Art);
		Its.bFitted = bHull && bGuns;
	}
	return &Its.Art;
}

TOptional<EArenaONS_VehicleType> ArenaArtVehicles::FindType(const FString& UE2Class)
{
	TArray<TUniquePtr<ArenaArtVehiclesPrivate::FEntry>>& Entries = ArenaArtVehiclesPrivate::GetEntries();
	for (int32 i = 0; i < Entries.Num(); ++i)
	{
		if (UE2Class.Equals(Entries[i]->Art.UE2Class, ESearchCase::IgnoreCase))
		{
			return EArenaONS_VehicleType(i);
		}
	}
	bool bMoves = false;
	for (const TCHAR* const Kind : { TEXT("Onslaught.ONSWheeledCraft"), TEXT("Onslaught.ONSHoverCraft"), TEXT("Onslaught.ONSTreadCraft"), TEXT("Onslaught.ONSChopperCraft"), TEXT("Onslaught.ONSStationaryWeaponPawn") })
	{
		bMoves |= !UE2Class.IsEmpty() && ArenaSP::IsKindOf(UE2Class, Kind);
	}
	FVehicleArt Art;
	if (!bMoves || !ArenaArt::IsEnabled() || Entries.Num() > MAX_uint8 || !ArenaArtVehiclesPrivate::ReadClass(UE2Class, Art))
	{
		return TOptional<EArenaONS_VehicleType>();
	}
	Art.Name = Art.Name.IsEmpty() ? UE2Class.RightChop(UE2Class.Find(TEXT(".")) + 1) : Art.Name;
	UE_LOG(LogOpenUT2k4, Log, TEXT("Vehicle art: %s (%s) is type %d: %s"), *UE2Class, *Art.Name, Entries.Num(), Art.Mesh);
	Entries.Add_GetRef(MakeUnique<ArenaArtVehiclesPrivate::FEntry>())->Art = MoveTemp(Art);
	return EArenaONS_VehicleType(Entries.Num() - 1);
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

	int32 BoneIndexOf(const UPoseableMeshComponent* C, FName Bone)
	{
		return C && !Bone.IsNone() ? C->GetBoneIndex(Bone) : INDEX_NONE;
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
	Chassis->SetVisibility(A->Mode != EArenaONS_DriveMode::Stands); // (the pawn behind the gun is hidden)
	for (const TPair<int32, const TCHAR*>& SM : A->SlotMaterials)
	{
		if (UMaterialInterface* M = ArenaArt::Load<UMaterialInterface>(SM.Value))
		{
			Chassis->SetMaterial(SM.Key, M);
		}
	}
	for (int32 i = 0; i < A->OwnSkins.Num(); ++i)
	{
		if (UMaterialInterface* M = A->OwnSkins[i].IsEmpty() ? nullptr : ArenaRuntimeContent::LoadMaterialByObjectPath(A->OwnSkins[i]))
		{
			Chassis->SetMaterial(i, M);
		}
	}

	WheelBones.Reset();
	for (const FWheel& W : A->Wheels)
	{
		WheelBones.Add(BoneIndexOf(Chassis, FName(W.Bone)));
	}
	Struts.Reset();
	Moving = FMoving();
	FUSClass* const Its = A->UE2Class && ArenaUScript::EnsureRuntime() ? FUSRuntime::Get().FindClass(A->UE2Class) : nullptr;
	FArenaVehicleRules Rules;
	if (Its && Its->GetDefaultObject() && ArenaVehicleDrive::ReadRules(*Its->GetDefaultObject(), Rules))
	{
		for (int32 i = 0; i < A->Wheels.Num(); ++i)
		{
			FStrut& Strut = Struts.AddDefaulted_GetRef();
			const int32 Wheel = Rules.WheelBones.IndexOfByKey(FName(A->Wheels[i].Bone));
			Strut.Bone = Wheel != INDEX_NONE && !Rules.Struts[Wheel].Key.IsNone() ? BoneIndexOf(Chassis, Rules.Struts[Wheel].Key) : INDEX_NONE;
			if (Strut.Bone != INDEX_NONE && WheelBones[i] != INDEX_NONE)
			{
				// SupportPivotDistance, as measured: from its middle to the wheel's (WheelPosition), sideways
				const FTransform Rest = GetRefComponentSpace(Chassis, Strut.Bone);
				Strut.Axis = Rest.GetRotation().RotateVector(Rules.Struts[Wheel].Value);
				Strut.Arm = GetWheelPlace(Rules.WheelBones[Wheel], Rules.WheelOffsets[Wheel]).Y * ArenaUE2World::Scale - Rest.GetLocation().Y;
			}
		}
	}
	if (ArenaSP::IsKindOf(A->UE2Class, TEXT("OnslaughtBP.ONSDualAttackCraft")))
	{
		Moving.Engines = BoneIndexOf(Chassis, TEXT("Engines"));
		Moving.Fans[0] = BoneIndexOf(Chassis, TEXT("Fans_Left"));
		Moving.Fans[1] = BoneIndexOf(Chassis, TEXT("Fans_Right"));
		Moving.Rudder = BoneIndexOf(Chassis, TEXT("Rudder"));
		Moving.FanRate = FCString::Atod(*ArenaSP::GetStockValue(A->UE2Class, TEXT("FanYawRate"))) * 360.0 / 65536.0;
	}
	SpinnerBones.Reset();
	for (const FSpinner& S : A->Spinners)
	{
		SpinnerBones.Add(BoneIndexOf(Chassis, FName(S.Bone)));
	}

	Guns.Reset();
	GunYawBones.Reset();
	GunPitchBones.Reset();
	for (const FGun& G : A->Guns)
	{
		USkeletalMesh* GunMesh = G.Mesh.IsEmpty() ? nullptr : ArenaArt::Load<USkeletalMesh>(*G.Mesh);
		UPoseableMeshComponent* GC = GunMesh ? MakePoseable(Owner, Chassis, GunMesh, G.AttachBone, FVector::ZeroVector) : nullptr;
		if (GC)
		{
			GC->SetRelativeScale3D(FVector(G.Scale / A->Scale)); // (the chassis's scale moves the bone, not the gun's size)
		}
		Guns.Add(GC);
		GunYawBones.Add(BoneIndexOf(GC, G.YawBone));
		GunPitchBones.Add(BoneIndexOf(GC, G.PitchBone));
	}

	Riders.SetNum(FMath::Max(ArenaVehicleGuns::Get(A->UE2Class).Seats.Num(), 1));
	Places.SetNum(Riders.Num());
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
	const auto Dress = [Team](UPoseableMeshComponent* C, const FString (&Skins)[2])
	{
		const FString& Skin = Skins[Team == 1 ? 1 : 0];
		if (UMaterialInterface* M = C && !Skin.IsEmpty() ? ArenaRuntimeContent::LoadMaterialByObjectPath(Skin) : nullptr)
		{
			C->SetMaterial(0, M);
		}
	};
	Apply(Chassis);
	Dress(Chassis, Art->TeamSkins);
	for (int32 i = 0; i < Guns.Num(); ++i)
	{
		Apply(Guns[i]);
		if (Art->Guns.IsValidIndex(i))
		{
			Dress(Guns[i], Art->Guns[i].TeamSkins);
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

void FArenaVehicleArtRig::PoseBone(UPoseableMeshComponent* Mesh, int32 BoneIndex, const FTransform& ComponentSpace, TMap<int32, FTransform>& Posed, const TArray<FTransform>* Base) const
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
		ParentCS = (Base ? (*Base)[Chain[i]] : Ref.GetRefBonePose()[Chain[i]]) * ParentCS;
	}
	Mesh->BoneSpaceTransforms[BoneIndex] = ComponentSpace.GetRelativeTransform(ParentCS);
	Posed.Add(BoneIndex, ComponentSpace);
}

void FArenaVehicleArtRig::PoseMoving(const FArenaVehicleArtPose& Pose, TMap<int32, FTransform>& Posed)
{
	// ONSDualAttackCraft.Tick
	FMoving& M = Moving;
	constexpr double Unit = 360.0 / 65536.0;
	const double Step = Pose.DeltaSeconds;
	const auto Follow = [Step](double& Now, double& Want, double& Left)
	{
		if (Now != Want && Left > 0.0)
		{
			Now += (Want - Now) * (Step / Left);
			Left -= Step;
			if (Left <= 0.0)
			{
				Left = 0.0;
				Want = Now;
			}
		}
	};
	if (M.Thrust != Pose.Thrust)
	{
		M.Thrust = Pose.Thrust;
		M.WantPitch = 10240.0 * Unit * Pose.Thrust;
		M.PitchTime = 1.0;
	}
	Follow(M.Pitch, M.WantPitch, M.PitchTime);
	M.Fan = FMath::Fmod(M.Fan + M.FanRate * Step, 360.0);
	const int32 Yaw = FMath::RoundToInt32(Chassis->GetComponentRotation().Yaw / Unit) & 65535;
	if (Yaw != M.LastYaw)
	{
		if (Yaw > 0 && M.LastYaw > 0)
		{
			M.WantTail = (M.LastYaw > Yaw ? -6144.0 : 6144.0) * Unit;
			M.TailTime = 1.0;
		}
	}
	else
	{
		M.WantTail = 0.0;
		M.TailTime = 1.0;
	}
	M.LastYaw = Yaw;
	Follow(M.Tail, M.WantTail, M.TailTime);
	const double Dead = 2048.0 * Unit;
	const double Tail = FMath::Abs(M.Tail) > Dead ? M.Tail - FMath::Sign(M.Tail) * Dead : 0.0;
	// (SetBoneRotation turns the other way round, as measured: with 8192 of pitch a bone's X axis points down, with 8192 of yaw to the left)
	const auto Turn = [&](int32 Bone, const FRotator& By)
	{
		if (Bone != INDEX_NONE)
		{
			FTransform CS = GetRefComponentSpace(Chassis, Bone);
			CS.SetRotation(CS.GetRotation() * By.Quaternion());
			PoseBone(Chassis, Bone, CS, Posed);
		}
	};
	Turn(M.Engines, FRotator(-M.Pitch, 0.0, 0.0));
	Turn(M.Fans[0], FRotator(0.0, -M.Fan, 0.0));
	Turn(M.Fans[1], FRotator(0.0, -M.Fan, 0.0));
	Turn(M.Rudder, FRotator(0.0, -Tail, 0.0));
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
		if (Pose.Anim)
		{
			const FString Set = ArenaSP::GetStockValue(Art->UE2Class, TEXT("Mesh"));
			const UArenaRuntimeAnimSequence* const Sequence = Cast<UArenaRuntimeAnimSequence>(ArenaRuntimeSkeletal::LoadAnimationByObjectPath(Set, Pose.Anim));
			const FReferenceSkeleton& Ref = Chassis->GetSkinnedAsset()->GetRefSkeleton();
			for (int32 Bone = 1; Sequence && Bone < Ref.GetNum() && Bone < Chassis->BoneSpaceTransforms.Num(); ++Bone)
			{
				FTransform Place = Ref.GetRefBonePose()[Bone];
				if (WheelBones.Contains(Bone) || !Sequence->GetBoneAt(Ref.GetBoneName(Bone), Pose.AnimTime, Place))
				{
					continue;
				}
				if (Pose.Lost.Contains(Ref.GetBoneName(Bone)))
				{
					Place.SetScale3D(FVector(UE_KINDA_SMALL_NUMBER)); // (SetBoneScale 0)
				}
				Chassis->BoneSpaceTransforms[Bone] = Place;
				Posed.Add(Bone, FTransform::Identity);
			}
			Posed.Reset();
			Chassis->MarkRefreshTransformDirty();
		}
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
			if (const FStrut Strut = Struts.IsValidIndex(i) ? Struts[i] : FStrut(); Strut.Bone != INDEX_NONE && FMath::Abs(Strut.Arm) > 1.0)
			{
				// (measured with all four that have them: up by the arc tangent, and the wheels that hang on it go with it)
				const FTransform Rest = GetRefComponentSpace(Chassis, Strut.Bone);
				const double Up = (Strut.Axis ^ FVector(0.0, Strut.Arm, 0.0)).Z >= 0.0 ? 1.0 : -1.0;
				FTransform Turned = Rest;
				Turned.SetRotation(FQuat(Strut.Axis, Up * FMath::Atan2(double(Offset), FMath::Abs(Strut.Arm))) * Rest.GetRotation());
				PoseBone(Chassis, Strut.Bone, Turned, Posed);
				const FReferenceSkeleton& Ref = Chassis->GetSkinnedAsset()->GetRefSkeleton();
				if (Ref.BoneIsChildOf(Bone, Strut.Bone))
				{
					CS = CS.GetRelativeTransform(Rest) * Turned;
				}
			}
			const float Rolled = Pose.WheelSpins.IsValidIndex(W.SuspensionIndex) ? Pose.WheelSpins[W.SuspensionIndex] : Pose.WheelSpin;
			const FQuat Delta = FRotator(0.f, W.Steers * Pose.SteerDegrees, 0.f).Quaternion() * FRotator(-Rolled, 0.f, 0.f).Quaternion();
			CS.SetRotation(Delta * CS.GetRotation());
			CS.AddToTranslation(FVector(0.f, 0.f, Offset / Art->Scale));
			PoseBone(Chassis, Bone, CS, Posed);
		}
		if (Moving.Engines != INDEX_NONE || Moving.Rudder != INDEX_NONE)
		{
			PoseMoving(Pose, Posed);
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
		if (!GC || !Pose.Aims.IsValidIndex(g))
		{
			continue;
		}
		const float Yaw = float(Pose.Aims[g].X), Pitch = float(Pose.Aims[g].Y);
		TMap<int32, FTransform> Posed;
		// (what turns does so from where its animation has it)
		TArray<FTransform> Base = GC->GetSkinnedAsset()->GetRefSkeleton().GetRefBonePose();
		if (const FReferenceSkeleton& Ref = GC->GetSkinnedAsset()->GetRefSkeleton(); Pose.GunAnims.IsValidIndex(g) && Pose.GunAnims[g].Key)
		{
			// ("SkeletalMeshes/ONSBPAnimations/ArtilleryCannonMesh")
			FString Set = Art->Guns[g].Mesh;
			Set.RemoveFromStart(TEXT("SkeletalMeshes/"));
			Set.ReplaceCharInline(TEXT('/'), TEXT('.'));
			if (const UArenaRuntimeAnimSequence* const Sequence = Cast<UArenaRuntimeAnimSequence>(ArenaRuntimeSkeletal::LoadAnimationByObjectPath(Set, Pose.GunAnims[g].Key)))
			{
				for (int32 Bone = 0; Bone < Base.Num() && Bone < GC->BoneSpaceTransforms.Num(); ++Bone)
				{
					if (Sequence->GetBoneAt(Ref.GetBoneName(Bone), Pose.GunAnims[g].Value, Base[Bone]))
					{
						GC->BoneSpaceTransforms[Bone] = Base[Bone];
					}
				}
			}
		}
		const auto GetBase = [&Base, GC](int32 Bone)
		{
			const FReferenceSkeleton& Ref = GC->GetSkinnedAsset()->GetRefSkeleton();
			FTransform T = Base[Bone];
			for (int32 P = Ref.GetParentIndex(Bone); P != INDEX_NONE; P = Ref.GetParentIndex(P))
			{
				T = T * Base[P];
			}
			return T;
		};
		const int32 YawBone = GunYawBones[g];
		const int32 PitchBone = GunPitchBones[g];
		const FQuat YawQ = FRotator(0.f, YawBone != INDEX_NONE ? Yaw : 0.f, 0.f).Quaternion();
		FVector YawPivot = FVector::ZeroVector;
		if (YawBone != INDEX_NONE)
		{
			FTransform CS = GetBase(YawBone);
			YawPivot = CS.GetLocation();
			// (one bone for both: the barrel of a Manta)
			CS.SetRotation((PitchBone == YawBone ? FRotator(Pitch, Yaw, 0.f).Quaternion() : YawQ) * CS.GetRotation());
			PoseBone(GC, YawBone, CS, Posed, &Base);
		}
		if (PitchBone != INDEX_NONE && PitchBone != YawBone)
		{
			FTransform CS = GetBase(PitchBone);
			const FQuat Full = FRotator(Pitch, YawBone != INDEX_NONE ? Yaw : 0.f, 0.f).Quaternion();
			CS.SetRotation(Full * CS.GetRotation());
			CS.SetLocation(YawPivot + YawQ.RotateVector(CS.GetLocation() - YawPivot));
			PoseBone(GC, PitchBone, CS, Posed, &Base);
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

TOptional<FVector> FArenaRider::GetHead() const
{
	const FName Bone = Body && Sits.IsValid() ? ArenaRuntimeSkeletal::FindBone(*Body, FName(TEXT("Bip01 Head"))) : NAME_None;
	if (Bone.IsNone())
	{
		return TOptional<FVector>();
	}
	const FTransform Head = Body->GetSocketTransform(Bone);
	return Head.GetLocation() + Head.GetUnitAxis(EAxis::X) * 6.0 * ArenaUE2World::Scale;
}

void FArenaRider::HideFromHimself(bool bNow)
{
	if (Body && Body->bOwnerNoSee != bNow)
	{
		Body->SetOwnerNoSee(bNow);
	}
}

void FArenaVehicleArtRig::SetRider(int32 Seat, const AArenaCharacter* Who)
{
	const FArenaVehicleArms& Arms = ArenaVehicleGuns::Get(IsValid() ? Art->UE2Class : TEXT(""));
	if (!IsValid() || Seat < 0 || Seat >= FMath::Min(Riders.Num(), Arms.Seats.Num()))
	{
		return;
	}
	// a gunner sits on his gun and turns with it (ONSWeaponPawn.AttachDriver)
	USceneComponent* At = Chassis;
	const bool bOnGun = Seat > 0 || Art->Mode == EArenaONS_DriveMode::Stands;
	if (bOnGun)
	{
		At = Guns.IsValidIndex(Arms.Seats[Seat].Gun) ? Guns[Arms.Seats[Seat].Gun].Get() : nullptr;
	}
	FPlace& Place = Places[Seat];
	if (!Place.bKnown && Who && At)
	{
		Place.bKnown = true;
		const FString& Class = Arms.Seats[Seat].Class;
		Place.bShows = ArenaSP::GetStockValue(Class, TEXT("bDrawDriverInTP")).ToBool();
		Place.Offset.InitFromString(ArenaSP::GetStockValue(Class, TEXT("DrivePos")));
		if (bOnGun)
		{
			Place.Bone = ArenaRuntimeSkeletal::FindBone(*At, Arms.Guns[Arms.Seats[Seat].Gun].RiderBone);
		}
		Place.Offset = ArenaRuntimeSkeletal::GetAttachOffset(Place.Offset, *At, !Place.Bone.IsNone()) * (bOnGun ? At->GetComponentScale().X : 1.0);
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Vehicle art: seat %d of %s: %s at %s of %s"), Seat, *Class, Place.bShows ? TEXT("shown") : TEXT("not shown"), *Place.Offset.ToCompactString(), *Place.Bone.ToString());
	}
	Riders[Seat].Show(Place.bShows ? Who : nullptr, At, Place.Bone, Place.Offset, Place.Turn);
	Riders[Seat].HideFromHimself(Art->Mode == EArenaONS_DriveMode::Stands); // (he looks out of it)
}

TOptional<FVector> FArenaVehicleArtRig::GetBonePlace(FName Bone) const
{
	const USkinnedAsset* const Mesh = Chassis ? Chassis->GetSkinnedAsset() : nullptr;
	const int32 Index = Mesh ? Mesh->GetRefSkeleton().FindBoneIndex(Bone) : INDEX_NONE;
	return Index != INDEX_NONE ? TOptional<FVector>(GetRefComponentSpace(Chassis, Index).GetLocation()) : TOptional<FVector>();
}

FVector FArenaVehicleArtRig::GetWheelPlace(FName Bone, const FVector& Offset) const
{
	const USkinnedAsset* const Mesh = Chassis ? Chassis->GetSkinnedAsset() : nullptr;
	const int32 Index = Mesh ? Mesh->GetRefSkeleton().FindBoneIndex(Bone) : INDEX_NONE;
	if (Index == INDEX_NONE)
	{
		return Offset;
	}
	// (measured with all five that have wheels: a Hellbender's 15 along X go sideways, a Paladin's 7 become 11.2)
	const FTransform Rest = GetRefComponentSpace(Chassis, Index);
	return Rest.GetLocation() / ArenaUE2World::Scale + Rest.GetRotation().RotateVector(Offset) * ArenaRuntimeSkeletal::GetMeshScale(Mesh);
}

FTransform FArenaVehicleArtRig::GetChassisTransform() const
{
	return Chassis ? Chassis->GetComponentTransform() : FTransform::Identity;
}
