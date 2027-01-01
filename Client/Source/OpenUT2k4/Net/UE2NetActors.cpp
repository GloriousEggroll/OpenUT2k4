#include "UE2NetActors.h"
#include "UE2NetScriptMovement.h"
#include "UE2NetScriptVisuals.h"
#include "UE2NetWorld.h"
#include "../ArenaONS_PowerNode.h"
#include "../ArenaHitchLog.h"

#include "../ArenaArt.h"
#include "../ArenaArtFX.h"
#include "../ArenaAssets.h"
#include "../ArenaCharacterMovement.h"
#include "../ArenaContent.h"
#include "../ArenaFX.h"
#include "../ArenaDamage.h"
#include "../ArenaHitBoxes.h"
#include "../ArenaMover.h"
#include "../ArenaRuntimeMap.h"
#include "../ArenaONS_Vehicle.h"
#include "../ArenaPawnAnim.h"
#include "../ArenaPlayerState.h"
#include "../ArenaRagdoll.h"
#include "../ArenaRuntimeContent.h"
#include "../ArenaRuntimeSkeletal.h"
#include "../ArenaScriptEffects.h"
#include "../ArenaSPData.h"
#include "../ArenaSounds.h"
#include "../ArenaTypes.h"
#include "../ArenaBeams.h"
#include "../ArenaBakedLight.h"
#include "../ArenaUE2Effects.h"
#include "../ArenaUE2World.h"
#include "../ArenaViewShake.h"
#include "../ArenaWeaponEffects.h"
#include "../ArenaWeapons.h"
#include "../ArenaWeaponsExtra.h"
#include "../ArenaWorldZones.h"
#include "../ArenaBR_BallLauncher.h"
#include "../ArenaTranslocator.h"
#include "../UScript/UScriptCore.h"
#include "../UScript/UScriptRuntime.h"
#include "Camera/CameraTypes.h"
#include "Animation/AnimSequence.h"
#include "Components/AudioComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "Sound/SoundBase.h"
#include "UE2NetLog.h"
#include "UE2NetModWeapons.h"
#include "UE2NetModContent.h"
#include "../UScript/UScriptBridge.h"
#include "UE2NetScriptHUD.h"

bool AUE2NetPawn::bBehindView = false;
int32 AUE2NetProjectile::NumEnded = 0;
double AUE2NetProjectile::SumDistance = 0.0;
int32 AUE2NetPawn::NumCorrections = 0;
double AUE2NetPawn::SumCorrection = 0.0;
float AUE2NetPawn::MaxCorrection = 0.f;

namespace UE2NetActorsLocal
{
	/** UE2 units -> centimetres. */
	constexpr float S = ArenaUE2World::Scale;
	/** UE2 gravity (-950 UU/s^2) in cm/s^2. */
	/** So far before a wall it meets UE2 leaves an actor, on its way (measured). */
	constexpr double WallGap = 2.5 * S;
	/** Riders are drawn lower than they sit, whichever way the vehicle leans, like everybody else (xPawn.PrePivot). */
	const FVector RiderOffset(0.0, 0.0, AArenaCharacter::GetBodyOffset(ArenaTuning::CapsuleHalfHeight));

	/** A UT2004 character (System upl player list "Player=" record): mesh and body skin. */
	struct FCharRecord
	{
		FString Mesh;
		FString BodySkin;
		FString FaceSkin;
	};

	/**
	 * Object path ("Pkg.Group.Name") of a skin named without its group, as UPL records name them
	 * ("UT2004ECEPlayerSkins.MSkaarj_Body" is MechSkaarjSkins.MSkaarj_Body), from the content cache's materials /
	 * textures folders; empty when the cache has none.
	 */
	FString FindSkinObjectPath(const FString& Pkg, const FString& Name)
	{
		static TMap<FString, TMap<FString, FString>> Index;
		TMap<FString, FString>* Names = Index.Find(Pkg.ToLower());
		if (!Names)
		{
			Names = &Index.Add(Pkg.ToLower());
			for (const TCHAR* Kind : { TEXT("materials"), TEXT("textures") })
			{
				TArray<FString> Files;
				IFileManager::Get().FindFiles(Files, *(ArenaContent::GetCacheDir() / Kind / Pkg / TEXT("*.json")), true, false);
				for (const FString& F : Files)
				{
					const FString Stem = FPaths::GetBaseFilename(F);
					FString Short = Stem;
					int32 Dot = INDEX_NONE;
					if (Short.FindLastChar(TEXT('.'), Dot))
					{
						Short.RightChopInline(Dot + 1);
					}
					if (!Names->Contains(Short.ToLower()))
					{
						Names->Add(Short.ToLower(), Pkg + TEXT(".") + Stem);
					}
				}
			}
		}
		const FString* Found = Names->Find(Name.ToLower());
		return Found ? *Found : FString();
	}

	/** Character records of the player's install, by lower-case name (read once). */
	const TMap<FString, FCharRecord>& CharRecords()
	{
		static TMap<FString, FCharRecord> Records;
		static bool bLoaded = false;
		if (bLoaded)
		{
			return Records;
		}
		bLoaded = true;
		const FString Install = ArenaContent::FindUT2004Install();
		if (Install.IsEmpty())
		{
			return Records;
		}
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(Install / TEXT("System") / TEXT("*.upl")), true, false);
		auto Field = [](const FString& Line, const TCHAR* Key) -> FString
		{
			const int32 At = Line.Find(FString(Key) + TEXT("="), ESearchCase::IgnoreCase);
			if (At == INDEX_NONE)
			{
				return FString();
			}
			FString V = Line.Mid(At + FCString::Strlen(Key) + 1);
			int32 End = INDEX_NONE;
			if (V.StartsWith(TEXT("\"")))
			{
				V.RightChopInline(1);
				V.FindChar(TEXT('"'), End);
			}
			else
			{
				End = V.Find(TEXT(","));
				if (End == INDEX_NONE)
				{
					V.FindChar(TEXT(')'), End);
				}
			}
			return End == INDEX_NONE ? V : V.Left(End);
		};
		for (const FString& F : Files)
		{
			FString Text;
			if (!FFileHelper::LoadFileToString(Text, *(Install / TEXT("System") / F)))
			{
				continue;
			}
			TArray<FString> Lines;
			Text.ParseIntoArrayLines(Lines);
			for (const FString& Line : Lines)
			{
				if (!Line.StartsWith(TEXT("Player="), ESearchCase::IgnoreCase))
				{
					continue;
				}
				const FString Name = Field(Line, TEXT("DefaultName"));
				FCharRecord R;
				R.Mesh = Field(Line, TEXT("Mesh"));
				R.BodySkin = Field(Line, TEXT("BodySkin"));
				R.FaceSkin = Field(Line, TEXT("FaceSkin"));
				if (!Name.IsEmpty() && !R.Mesh.IsEmpty())
				{
					Records.Add(Name.ToLower(), R);
				}
			}
		}
		UE_LOG(LogUE2Net, Log, TEXT("UE2NetWorld: %d character records from the install's player lists"), Records.Num());
		return Records;
	}

	/** Models built for meshes that are not in ArenaArt's pool (strings kept alive for the session). */
	struct FDynModel
	{
		FString Mesh, Anim, Skin;
		ArenaArt::FCharacterModel Model;
	};

	/** Our player model for a UE2 mesh ("HumanMaleA.MercMaleD"), or null. */
	const ArenaArt::FCharacterModel* ModelForMesh(const FString& UE2Mesh)
	{
		FString Pkg, Name;
		if (!UE2Mesh.Split(TEXT("."), &Pkg, &Name))
		{
			return nullptr;
		}
		const FString Path = FString::Printf(TEXT("SkeletalMeshes/%s/%s"), *Pkg, *Name);
		for (const ArenaArt::FCharacterModel& M : ArenaArt::GetCharacterModels())
		{
			if (Path.Equals(M.Mesh, ESearchCase::IgnoreCase))
			{
				return &M;
			}
		}
		// a mesh outside the pool (the 2004 characters: Hellions, ThunderCrash ...): its animation set from the
		// content cache's mesh record ("animation": "HumanMaleA.BipedMaleA")
		static TMap<FString, TUniquePtr<FDynModel>> Dyn;
		if (TUniquePtr<FDynModel>* Found = Dyn.Find(Path.ToLower()))
		{
			return *Found ? &(*Found)->Model : nullptr;
		}
		TUniquePtr<FDynModel>& D = Dyn.Add(Path.ToLower());
		FString Json;
		const FString JsonPath = ArenaContent::GetCacheDir() / TEXT("skeletalmeshes") / Pkg / Name + TEXT(".json");
		if (!FFileHelper::LoadFileToString(Json, *JsonPath))
		{
			return nullptr;
		}
		TSharedPtr<FJsonObject> Root;
		FString AnimSet;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid() || !Root->TryGetStringField(TEXT("animation"), AnimSet))
		{
			return nullptr;
		}
		FString AnimPkg, AnimName;
		if (!AnimSet.Split(TEXT("."), &AnimPkg, &AnimName))
		{
			return nullptr;
		}
		D = MakeUnique<FDynModel>();
		D->Mesh = Path;
		D->Anim = FString::Printf(TEXT("Animations/%s/%s_"), *AnimPkg, *AnimName);
		D->Skin = Name;
		D->Model = { *D->Mesh, *D->Anim, *D->Skin, AnimName.Contains(TEXT("Female")) };
		return &D->Model;
	}

	/** A mod weapon shown by its fire-mode behaviour instead of its class ancestry. These mods graft a stock fire mode onto
	 *  an unrelated base: IK_STORM_V4b.Storm descends from the Shock Rifle, yet its alt fire is XWeapons.SniperZoom and its
	 *  primary an InstantFire -- a reskinned sniper. Shown by ancestry it would be our Shock Rifle (no zoom); shown by its
	 *  fire modes it is our sniper, which already has the zoom, scope and hitscan. Returns our stand-in, or null to fall
	 *  back to ancestry. Only a weapon class has FireModeClass, so this is a no-op for an attachment class name. */
	UClass* StandInByFireMode(FUSClass* WeaponClass)
	{
		FUSObject* Def = WeaponClass ? WeaponClass->GetDefaultObject() : nullptr;
		FUSProperty* P = Def && Def->Data ? Def->FindProperty(TEXT("FireModeClass")) : nullptr;
		if (!P || P->Type != EUSType::Class || P->ArrayDim < 2)
		{
			return nullptr;
		}
		auto ModeClass = [&](int32 i) -> FUSClass*
		{
			const FUSObject* Ref = *reinterpret_cast<FUSObject**>(Def->Data + P->Offset + i * P->ElementSize);
			return Ref ? FUSRuntime::Get().FindClass(Ref->GetPathName()) : nullptr;
		};
		FUSClass* const Alt = ModeClass(1);
		// the classic sniper's zoom extends the lightning gun's, so match it first for the right stand-in
		if (FUSClass* Z = FUSRuntime::Get().FindClass(TEXT("UTClassic.ClassicSniperZoom")); Alt && Z && Alt->IsChildOf(Z))
		{
			return AWeap_MarksmanRifle::StaticClass();
		}
		if (FUSClass* Z = FUSRuntime::Get().FindClass(TEXT("XWeapons.SniperZoom")); Alt && Z && Alt->IsChildOf(Z))
		{
			return AWeap_RailRifle::StaticClass();
		}
		return nullptr;
	}

	/** Our weapon class for a UE2 weapon attachment class name ("RocketAttachment"). */
	UClass* WeaponForAttachment(const FString& ClassName)
	{
		struct FMap { const TCHAR* Prefix; UClass* (*Class)(); };
		static const FMap Table[] = {
			{ TEXT("SuperShock"), [] { return AWeap_InstaRifle::StaticClass(); } },
			{ TEXT("ZoomSuperShock"), [] { return AWeap_ZoomInstaRifle::StaticClass(); } },
			{ TEXT("ClassicSniper"), [] { return AWeap_MarksmanRifle::StaticClass(); } },
			{ TEXT("Assault"), [] { return AWeap_Carbine::StaticClass(); } },
			{ TEXT("Bio"), [] { return AWeap_GooLauncher::StaticClass(); } },
			{ TEXT("Shock"), [] { return AWeap_PulseRifle::StaticClass(); } },
			{ TEXT("Link"), [] { return AWeap_ArcLinker::StaticClass(); } },
			{ TEXT("Minigun"), [] { return AWeap_RotaryGun::StaticClass(); } },
			{ TEXT("Flak"), [] { return AWeap_ShardCannon::StaticClass(); } },
			{ TEXT("Rocket"), [] { return AWeap_RocketLauncher::StaticClass(); } },
			{ TEXT("Sniper"), [] { return AWeap_RailRifle::StaticClass(); } },
			{ TEXT("Shield"), [] { return AWeap_Gauntlet::StaticClass(); } },
			{ TEXT("Redeemer"), [] { return AWeap_WarheadLauncher::StaticClass(); } },
			{ TEXT("Painter"), [] { return AWeap_OrbitalDesignator::StaticClass(); } },
			{ TEXT("ONSPainter"), [] { return AWeap_OrbitalDesignator::StaticClass(); } },
			{ TEXT("ONSAVRiL"), [] { return AWeap_SeekerLauncher::StaticClass(); } },
			{ TEXT("ONSGrenade"), [] { return AWeap_StickyLauncher::StaticClass(); } },
			{ TEXT("ONSMineLayer"), [] { return AWeap_CrawlerLayer::StaticClass(); } },
			{ TEXT("Ball"), [] { return AArenaBR_BallLauncher::StaticClass(); } },
			{ TEXT("Trans"), [] { return AWeap_Translocator::StaticClass(); } },
		};
		FString Short = ClassName;
		int32 Dot = INDEX_NONE;
		if (Short.FindLastChar(TEXT('.'), Dot))
		{
			Short.RightChopInline(Dot + 1);
		}
		// a stock class by its name; a mod's by its stock ancestor below (BallisticV25's BallisticAttachment is no BallLauncher)
		const bool bStockName = Dot == INDEX_NONE || UE2NetModWeapons::IsStockClass(ClassName);
		for (const FMap& M : Table)
		{
			if (bStockName && Short.StartsWith(M.Prefix, ESearchCase::IgnoreCase))
			{
				return M.Class();
			}
		}
		// a mod's class ("<NewNet package>.NewNet_ShockRifle", "WSUTComp_V6.UTComp_ShockAttachment"): its stock ancestor's
		if (ClassName.Contains(TEXT(".")))
		{
			static TMap<FString, UClass*> Cache;
			if (UClass** Found = Cache.Find(ClassName))
			{
				return *Found;
			}
			Cache.Add(ClassName, nullptr);
			UClass* Result = nullptr;
			auto FromChain = [](FUSClass* C) -> UClass*
			{
				for (; C; C = C->GetSuperClass())
				{
					// only UT2004's own classes are stock relatives: a mod's BallisticWeapon is no BallLauncher
					if (!UE2NetModWeapons::IsStockClass(C->GetPathName()))
					{
						continue;
					}
					const FString Name = C->Name.ToString();
					for (const FMap& M : Table)
					{
						if (Name.StartsWith(M.Prefix, ESearchCase::IgnoreCase))
						{
							return M.Class();
						}
					}
				}
				return nullptr;
			};
			FUSClass* const Class = FUSRuntime::Get().FindClass(ClassName);
			// behaviour over ancestry: a reskinned sniper is shown as our sniper even where it descends from another weapon
			if (UClass* ByMode = StandInByFireMode(Class))
			{
				UE_LOG(LogUE2Net, Log, TEXT("UE2NetActors: mod weapon %s shown as our %s (by its fire modes)"), *ClassName, *ByMode->GetName());
				Cache.Add(ClassName, ByMode);
				return ByMode;
			}
			Result = FromChain(Class ? Class->GetSuperClass() : nullptr);
			// a mod weapon that extends Weapon itself (ProSniperRifle_20_BETA3.ProSniperRifle): the stock weapon its
			// pickup, ammo or attachment class comes from (ProSniperPickup extends ClassicSniperRiflePickup)
			FUSObject* Def = Class && !Result ? Class->GetDefaultObject() : nullptr;
			for (const TCHAR* PropName : { TEXT("PickupClass"), TEXT("AmmoClass"), TEXT("AttachmentClass") })
			{
				FUSProperty* Prop = Def && Def->Data && !Result ? Def->FindProperty(PropName) : nullptr;
				if (!Prop || Prop->Type != EUSType::Class)
				{
					continue;
				}
				for (int32 i = 0; i < Prop->ArrayDim && !Result; ++i)
				{
					// the default names the class (its object may not be loaded yet): by path
					const FUSObject* Ref = *reinterpret_cast<FUSObject**>(Def->Data + Prop->Offset + i * Prop->ElementSize);
					Result = Ref ? FromChain(FUSRuntime::Get().FindClass(Ref->GetPathName())) : nullptr;
				}
			}
			// a mod attachment that extends xWeaponAttachment itself (ProSniperAttachment): the weapon of its package that
			// hands it out (Weapon.AttachmentClass)
			bool bAttachment = false;
			for (FUSClass* C = Class; C && !Result && !bAttachment; C = C->GetSuperClass())
			{
				bAttachment = C->Name == TEXT("WeaponAttachment");
			}
			FString Pkg;
			FUSLinker* Linker = bAttachment && ClassName.Split(TEXT("."), &Pkg, nullptr) ? FUSRuntime::Get().LoadPackage(FName(*Pkg)) : nullptr;
			for (int32 Ei = 0; Linker && !Result && Ei < Linker->NumExports(); ++Ei)
			{
				const FString WeaponPath = Pkg + TEXT(".") + Linker->GetExportName(Ei);
				FUSClass* WeaponClass = Linker->IsTopLevelClass(Ei) && WeaponPath != ClassName ? FUSRuntime::Get().FindClass(WeaponPath) : nullptr;
				FUSObject* WeaponDef = WeaponClass ? WeaponClass->GetDefaultObject() : nullptr;
				FUSProperty* Prop = WeaponDef && WeaponDef->Data ? WeaponDef->FindProperty(TEXT("AttachmentClass")) : nullptr;
				const FUSObject* Ref = Prop && Prop->Type == EUSType::Class ? *reinterpret_cast<FUSObject**>(WeaponDef->Data + Prop->Offset) : nullptr;
				if (Ref && Ref->GetPathName().Equals(ClassName, ESearchCase::IgnoreCase))
				{
					Result = WeaponForAttachment(WeaponPath);
				}
			}
			if (Result)
			{
				UE_LOG(LogUE2Net, Log, TEXT("UE2NetActors: mod weapon %s shown as our %s (its nearest stock relative)"), *ClassName, *Result->GetName());
			}
			Cache.Add(ClassName, Result);
			return Result;
		}
		return nullptr;
	}

	int32 CVarInt(const TCHAR* Name, int32 Default)
	{
		const IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name);
		return V ? V->GetInt() : Default;
	}
}

UClass* UE2NetActors::WeaponClassFor(const FString& UE2Class)
{
	return UE2NetActorsLocal::WeaponForAttachment(UE2Class);
}

// =================================================================================================
// AUE2NetPawn
// =================================================================================================

AUE2NetPawn::AUE2NetPawn()
{
	PrimaryActorTick.bCanEverTick = true;
	bUseControllerRotationYaw = false;
	SetReplicates(false);
	// the server's pawn: no local damage, deaths, pickups or volume pain (ArenaDamage, ArenaPickup, ArenaWorldZones
	// go around TakeDamage); its death comes from the server (NetDie)
	bNetProxy = true;
	bStandsLow = false;
	Rise = 0.0;
}

void AUE2NetPawn::BeginPlay()
{
	// ACharacter's, not AArenaCharacter's: no spawn sound, no inventory; the body is built here
	ACharacter::BeginPlay();
	UCapsuleComponent* Capsule = GetCapsuleComponent();
	Capsule->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Capsule->SetGenerateOverlapEvents(false);
	if (UCharacterMovementComponent* Move = GetCharacterMovement())
	{
		Move->SetComponentTickEnabled(false);
		Move->MovementMode = MOVE_Walking;
	}
	bAllowPlayerModel = true;
	BuildBody();
	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (Part)
		{
			Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Part->SetOwnerNoSee(false);
		}
	}
	if (bCharacterKnown)
	{
		ApplyModel();
	}
	else if (ArenaArt::IsEnabled())
	{
		bAwaitModel = true;
		SetBodyShown(false);
	}
	UpdateTeamColors();
}

void AUE2NetPawn::SetBodyShown(bool bShown)
{
	if (USkeletalMeshComponent* SkelMesh = GetMesh())
	{
		SkelMesh->SetHiddenInGame(!bShown);
	}
	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (Part)
		{
			Part->SetVisibility(bShown);
		}
	}
	if (ThirdPersonWeapon)
	{
		ThirdPersonWeapon->SetHiddenInGame(!bShown);
	}
	if (OffhandWeapon)
	{
		OffhandWeapon->SetHiddenInGame(!bShown);
	}
}

void AUE2NetPawn::SetCharacter(const FString& CharacterName, int32 PlayerId)
{
	if (!bCharacterSettled && !CharacterName.IsEmpty())
	{
		bCharacterSettled = true;
		LookLike(CharacterName, PlayerId);
	}
}

void AUE2NetPawn::LookLike(const FString& CharacterName, int32 PlayerId)
{
	using namespace UE2NetActorsLocal;
	const ArenaArt::FCharacterModel* NewModel = nullptr;
	FString Skin, SkinPkg;
	if (const FCharRecord* R = CharRecords().Find(CharacterName.ToLower()))
	{
		NewModel = ModelForMesh(R->Mesh);
		R->BodySkin.Split(TEXT("."), &SkinPkg, &Skin, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
		FaceSkin = R->FaceSkin;
	}
	Record = ArenaSP::FindPlayer(CharacterName);
	ModelPlayerId = PlayerId;
	if (bCharacterKnown && NewModel == Model && Skin == CharSkin && SkinPkg == CharSkinPkg)
	{
		return;
	}
	bCharacterKnown = true;
	Model = NewModel;
	CharSkin = Skin;
	CharSkinPkg = SkinPkg;
	if (HasActorBegunPlay())
	{
		bModelApplied = false;
		ApplyModel();
	}
}

void AUE2NetPawn::SetKind(const FKindLook& InLook)
{
	Kind = InLook;
	bCharacterKnown = true;
	bModelApplied = false;
	if (HasActorBegunPlay())
	{
		ApplyModel();
	}
}

void AUE2NetPawn::SetKindPlace(const FVector& PrePivot, const FVector& Scale)
{
	KindPivot = PrePivot;
	KindScale = Scale;
	if (!Kind.Mesh.IsEmpty())
	{
		GetMesh()->SetRelativeLocation(FVector(0.0, 0.0, GetMeshHeight()));
		GetMesh()->SetRelativeScale3D(KindScale);
	}
}

double AUE2NetPawn::GetMeshHeight() const
{
	// (UE2 draws a mesh at Location + PrePivot, along the axes of the world and not scaled)
	return Kind.Mesh.IsEmpty() ? Super::GetMeshHeight() : KindPivot.Z * ArenaUE2World::Scale;
}

FString AUE2NetPawn::GetGibGroup() const
{
	const FString Its = IsOfOwnKind() ? ArenaSP::GetStockValue(Kind.Class, TEXT("GibGroupClass")) : FString();
	return Its.IsEmpty() ? Super::GetGibGroup() : Its;
}

void AUE2NetPawn::SetNetAnim(const FSimAnim& Anim)
{
	if (BodyAnim && bModelApplied)
	{
		BodyAnim->Take(Anim.Sequence, Anim.bLoop, Anim.Rate, Anim.Frame, Anim.TweenRate);
	}
	else
	{
		FirstAnim = Anim;
	}
}

bool AUE2NetPawn::ApplyKind()
{
	if (Kind.Mesh.IsEmpty())
	{
		return false;
	}
	UE2NetModContent::EnsureConverted(Kind.Mesh, TEXT("SkeletalMesh"));
	USkeletalMesh* const Its = ArenaArt::Load<USkeletalMesh>(UE2NetModWeapons::ArtPathOf(TEXT("SkeletalMeshes"), Kind.Mesh));
	USkeletalMeshComponent* const Body = GetMesh();
	if (!Its)
	{
		UE_LOG(LogUE2Net, Warning, TEXT("UE2NetWorld: no mesh %s for %s"), *Kind.Mesh, *UE2Class);
		return false;
	}
	Body->EmptyOverrideMaterials();
	Body->SetOverlayMaterial(nullptr);
	BodySkinMaterial = nullptr;
	Body->SetSkeletalMeshAsset(Its);
	if (!Animate(UE2NetModWeapons::AnimPrefixForMesh(Kind.Mesh), Kind.Class))
	{
		// (it is there all the same, and stands as it was modelled)
		Body->SetSkeletalMeshAsset(Its);
		UE_LOG(LogUE2Net, Log, TEXT("UE2NetWorld: %s (%s) has no animations"), *UE2Class, *Kind.Mesh);
	}
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Body->SetCanEverAffectNavigation(false);
	Body->SetGenerateOverlapEvents(false);
	Body->SetCastShadow(true);
	Body->SetBoundsScale(1.5f); // (the bounds of a vertex mesh are those of its first pose)
	Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	Body->SetVisibility(true);
	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (Part)
		{
			Part->SetHiddenInGame(true);
		}
	}
	bSkeletalBody = bModelApplied = true;
	bScriptSkinsApplied = false;
	LastTeam = GetTeam();
	GibKindValue = uint8(ArenaRagdoll::GetGibKind(*Kind.Mesh));
	const TArray<UMaterialInterface*> Skins = UE2NetModWeapons::LoadSkins(Kind.Skins);
	for (int32 i = 0; i < Skins.Num() && i < Body->GetNumMaterials(); ++i)
	{
		if (Skins[i])
		{
			Body->SetMaterial(i, Skins[i]);
		}
	}
	SetKindPlace(KindPivot, KindScale);
	UE_LOG(LogUE2Net, Verbose, TEXT("UE2NetWorld: %s is a %s, %s"), *GetName(), *UE2Class, *Kind.Mesh);
	if (!FirstAction.IsNone())
	{
		NetAnimAction(FName(FirstAction));
	}
	if (FirstAnim)
	{
		const FSimAnim First = *FirstAnim;
		FirstAnim.Reset();
		SetNetAnim(First);
	}
	return true;
}

bool AUE2NetPawn::PlayKindDeath(const FString& DamageType, const FVector& Place, const FVector& Velocity)
{
	UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
	FUSObject* const Its = Effects && BodyAnim ? Effects->GetPawn(*this) : nullptr;
	if (!Its)
	{
		return false;
	}
	// (Monster.PlayDying falls and plays a death by where it was hit; Skaarj and Krall, and what mods have made, bring their own way)
	USProps().Physics.Set<uint8>(Its, Sim.Physics == FUE2NetSimulatedPawn::PHYS_Flying ? 4 : 2);
	USProps().Velocity.Set<FUSVector>(Its, USUnits::ToUE2(Velocity));
	FUSClass* const Monster = FUSRuntime::Get().FindClass(TEXT("SkaarjPack.Monster"));
	const FUSFunction* const Dies = USVM::FindFunction(Its, TEXT("PlayDying"));
	const bool bOwnWay = !Monster || !Its->Class->IsChildOf(Monster) || !Dies || Dies != USVM::FindFunction(Monster->GetDefaultObject(), TEXT("PlayDying"));
	FUSClass* const Damage = FUSRuntime::Get().FindClass(DamageType);
	const uint32 Before = BodyAnim->GetChannel(0).Serial;
	Effects->RunPawnAsGame(*this, bOwnWay ? TEXT("PlayDying") : TEXT("PlayDirectionalDeath"), [&](FUSParms& Parms)
	{
		if (bOwnWay)
		{
			Parms.Object(Damage);
		}
		Parms.Vector(USUnits::ToUE2(Place));
	});
	if (!BodyAnim || BodyAnim->GetChannel(0).Serial == Before)
	{
		return false;
	}
	BodyAnim->End();
	bFalls = true;
	Sim.Velocity = Velocity / ArenaUE2World::Scale;
	Sim.Physics = FUE2NetSimulatedPawn::PHYS_Falling;
	Sim.bGravity = true;
	GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPose;
	return true;
}

void AUE2NetPawn::WearModel()
{
	if (!bModelApplied && !bCharacterKnown && !bNetMonster)
	{
		LookLike(TEXT("Jakob"), ModelPlayerId);
	}
	ApplyModel();
}

void AUE2NetPawn::ApplyModel()
{
	if (bModelApplied || bNetDead || !ArenaArt::IsEnabled())
	{
		return;
	}
	if (bAwaitModel)
	{
		bAwaitModel = false;
		SetBodyShown(true);
		UE_LOG(LogUE2Net, Verbose, TEXT("UE2NetWorld: %s shown %.0f ms after it spawned (%s)"), *GetName(), GetGameTimeSinceCreation() * 1000.f,
			bCharacterKnown ? TEXT("its character") : TEXT("a stock pick"));
	}
	if (ApplyKind())
	{
		return;
	}
	const ArenaArt::FCharacterModel* M = Model ? Model : ArenaArt::PickCharacterModel(ModelPlayerId);
	USkeletalMesh* BodyMesh = M ? ArenaArt::Load<USkeletalMesh>(M->Mesh) : nullptr;
	if (!BodyMesh && M != ArenaArt::PickCharacterModel(ModelPlayerId))
	{
		// the character's own mesh is not in the cache: a stock model
		M = ArenaArt::PickCharacterModel(ModelPlayerId);
		BodyMesh = M ? ArenaArt::Load<USkeletalMesh>(M->Mesh) : nullptr;
	}
	if (!BodyMesh)
	{
		bModelApplied = true; // the procedural body stays
		return;
	}
	USkeletalMeshComponent* SkelMesh = GetMesh();
	SkelMesh->EmptyOverrideMaterials();
	SkelMesh->SetOverlayMaterial(nullptr);
	BodySkinMaterial = nullptr;
	SkelMesh->SetSkeletalMeshAsset(BodyMesh);
	if (!Animate(M->AnimPrefix))
	{
		UE_LOG(LogUE2Net, Warning, TEXT("UE2NetWorld: player model %s has no usable animations (%s), procedural body"), M->Mesh, M->AnimPrefix);
		SkelMesh->SetVisibility(false);
		for (UStaticMeshComponent* Part : BodyParts)
		{
			if (Part)
			{
				Part->SetHiddenInGame(false);
			}
		}
		bSkeletalBody = false;
		bModelApplied = true;
		return;
	}
	AppliedModel = M;
	Record = Record ? Record : ArenaSP::FindPlayerByLook(M->Mesh, M->BodySkin);
	SkelMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SkelMesh->SetCanEverAffectNavigation(false);
	SkelMesh->SetGenerateOverlapEvents(false);
	SkelMesh->SetOwnerNoSee(false);
	SkelMesh->SetCastShadow(true);
	SkelMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	SkelMesh->SetVisibility(true);
	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (Part)
		{
			Part->SetHiddenInGame(true);
		}
	}
	bSkeletalBody = true;
	bModelApplied = true;
	BodySkinName = M->BodySkin;
	{
		GibKindValue = uint8(ArenaRagdoll::GetGibKind(M->Mesh));
	}
	AppliedSkinTeam = -100;
	// the skins with the mesh, before its first frame (not on the next tick: a frame of the bare mesh)
	LastTeam = GetTeam();
	bScriptSkinsApplied = false;
	UpdateTeamColors();
	ApplyCharacterSkin();
	UE_LOG(LogUE2Net, Verbose, TEXT("UE2NetWorld: %s uses %s, skin %s.%s"), GetPlayerState() ? *GetPlayerState()->GetPlayerName() : *GetName(), M->Mesh, *CharSkinPkg, *CharSkin);
	if (!WeaponClassName.IsEmpty())
	{
		const FString W = WeaponClassName;
		WeaponClassName.Reset();
		SetNetWeapon(W);
	}
	if (!FirstAction.IsNone())
	{
		NetAnimAction(FName(FirstAction));
	}
}

void AUE2NetPawn::ApplyCharacterSkin()
{
	using namespace UE2NetActorsLocal;
	// the character's skins (xPawn Skins[0] = UPL BodySkin, Skins[1] = FaceSkin; team games: <skin>_0 / _1 when
	// they exist), else what ApplyBodySkin did (the model's skin, or a team tint)
	USkeletalMeshComponent* SkelMesh = GetMesh();
	if (!bSkeletalBody || CharSkin.IsEmpty() || CharSkinPkg.IsEmpty() || !SkelMesh)
	{
		return;
	}
	const int32 Team = GetTeam();
	const bool bTeam = Team == ArenaTeam::Red || Team == ArenaTeam::Blue;
	FString FacePkg, FaceName;
	FaceSkin.Split(TEXT("."), &FacePkg, &FaceName, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
	const TPair<FString, FString> Skins[2] = { { CharSkinPkg, CharSkin }, { FacePkg, FaceName } };
	bool bAny = false;
	for (int32 Slot = 0; Slot < 2 && Slot < FMath::Max(1, SkelMesh->GetNumMaterials()); ++Slot)
	{
		if (Skins[Slot].Value.IsEmpty())
		{
			continue;
		}
		FString Path = bTeam ? FindSkinObjectPath(Skins[Slot].Key, FString::Printf(TEXT("%s_%d"), *Skins[Slot].Value, Team)) : FString();
		if (Path.IsEmpty())
		{
			Path = FindSkinObjectPath(Skins[Slot].Key, Skins[Slot].Value);
		}
		UMaterialInterface* Mat = Path.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadMaterialByObjectPath(Path);
		if (Mat)
		{
			SkelMesh->SetMaterial(Slot, Mat);
			bAny = true;
		}
	}
	if (bAny)
	{
		SkelMesh->SetOverlayMaterial(nullptr);
		BodySkinMaterial = nullptr;
	}
}

int32 AUE2NetPawn::GetNetYaw() const
{
	return FMath::RoundToInt32(NetYaw * 65536.f / 360.f);
}

void AUE2NetPawn::Tell(FNetWord Word)
{
	if (bNetDead)
	{
		return; // the ragdoll owns the body now
	}
	NetYaw = Word.Yaw ? float(*Word.Yaw & 0xFFFF) * 360.f / 65536.f : NetYaw;
	if (!bHasNetPosition || Word.bFirst)
	{
		bHasNetPosition |= Word.Place.IsSet();
		Word.bFirst = true;
		Words.Reset();
		Sim.Place = GetActorLocation() / ArenaUE2World::Scale;
		Take(Word);
		SmoothYaw = NetYaw;
		ShowWhereHeIs();
		return;
	}
	if (NetVehicle.IsValid())
	{
		// what counts once he gets out again is only the last of it
		Sim.bGravity = Word.bGravity.Get(Sim.bGravity);
		Words.Reset();
	}
	Word.Time = GetWorld()->GetTimeSeconds();
	Words.Add(MoveTemp(Word));
}

void AUE2NetPawn::Take(const FNetWord& Word)
{
	constexpr double S = ArenaUE2World::Scale;
	Sim.bGravity = Word.bGravity.Get(Sim.bGravity);
	if (Word.Height)
	{
		bIsCrouched = Word.bCrouched;
		CollisionHalfHeight = *Word.Height * S;
		GetMesh()->SetRelativeLocation(FVector(0.0, 0.0, GetMeshHeight()));
		BodyRoot->SetRelativeLocation(FVector(0.f, 0.f, -CollisionHalfHeight));
	}
	Sim.Half = FVector(GetHalfWidth(), GetHalfWidth(), GetHalfHeight()) / S;
	const FVector Old = Sim.Place;
	if (AActor* const Base = Word.Place ? Word.Base.Get() : nullptr)
	{
		Sim.TakeOn(*Base, *Word.Place, Word.Velocity.GetPtrOrNull());
	}
	else if (Word.Base.IsExplicitlyNull())
	{
		Sim.Take(*GetWorld(), Word.Place.GetPtrOrNull(), Word.Velocity.GetPtrOrNull(), Word.bFirst);
	}
	if (Word.Place && !Word.bFirst)
	{
		const float Err = float(FVector::Dist(Old, Sim.Place) * S);
		++NumCorrections;
		SumCorrection += Err;
		MaxCorrection = FMath::Max(MaxCorrection, Err);
	}
}

void AUE2NetPawn::ShowWhereHeIs()
{
	constexpr double S = ArenaUE2World::Scale;
	if (AActor* const Old = Carrier.Get(), *const New = Sim.GetBase(); Old != New)
	{
		if (Old)
		{
			RemoveTickPrerequisiteActor(Old);
		}
		if (New && New->IsActorTickEnabled())
		{
			AddTickPrerequisiteActor(New);
		}
		Carrier = New;
	}
	SetActorLocationAndRotation(Sim.Place * S, FRotator(0.f, NetYaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
	if (UCharacterMovementComponent* const Move = GetCharacterMovement())
	{
		Move->Velocity = Sim.Velocity * S;
		Move->MovementMode = Sim.Physics == FUE2NetSimulatedPawn::PHYS_Falling ? MOVE_Falling : Sim.Physics == FUE2NetSimulatedPawn::PHYS_Swimming ? MOVE_Swimming
			: Sim.Physics == FUE2NetSimulatedPawn::PHYS_Flying ? MOVE_Flying : MOVE_Walking;
	}
}

void AUE2NetPawn::SetNetVehicle(AActor* Vehicle)
{
	if (NetVehicle.Get() == Vehicle)
	{
		return;
	}
	if (const AUE2NetVehicle* const Was = Vehicle ? nullptr : Cast<AUE2NetVehicle>(NetVehicle.Get()))
	{
		bool bShown = false;
		SeatLeftIn = Was->GetSeatOf(*this, SeatLeft, bShown) && bShown ? GFrameCounter : 0;
	}
	NetVehicle = Vehicle;
	SetActorHiddenInGame(Vehicle != nullptr || bNetHidden);
	if (Vehicle || (Words.Num() > 0 && GetWorld()->GetTimeSeconds() - Words[0].Time > 0.25))
	{
		Words.Reset(); // (that was still about his way in)
	}
	// (Vehicle.AttachDriver: he has no physics of his own, and gets them back when the server tells where he stands)
	Sim.Physics = FUE2NetSimulatedPawn::PHYS_None;
	Sim.Velocity = FVector::ZeroVector;
	Sim.LeaveBase();
}

void AUE2NetPawn::SetNetHidden(bool bInHidden)
{
	bNetHidden = bInHidden;
	SetActorHiddenInGame(NetVehicle.IsValid() || bNetHidden);
}

void AUE2NetPawn::SetNetWeapon(const FString& AttachmentClass)
{
	if (AttachmentClass == WeaponClassName && (WeaponArt || !bSkeletalBody))
	{
		return;
	}
	WeaponClassName = AttachmentClass;
	UClass* WeaponClass = AttachmentClass.IsEmpty() ? nullptr : UE2NetActorsLocal::WeaponForAttachment(AttachmentClass);
	// a mod attachment: its own mesh, skins and placement where they differ from the stock one (Net/UE2NetModWeapons.h)
	// (also one without a stock relative: Ballistic Weapons' attachments, the mod's mesh alone)
	const UE2NetModWeapons::FModAttachment* ModAttachment = AttachmentClass.IsEmpty() ? nullptr : UE2NetModWeapons::FindAttachment(AttachmentClass);
	WeaponArt = ModAttachment ? &ModAttachment->Art : WeaponClass ? ArenaArt::FindWeaponArt(WeaponClass) : nullptr;
	Hold(AttachmentClass, WeaponArt && WeaponArt->bHeavy);
	USkeletalMesh* WeaponMesh = (bSkeletalBody && !bNetDead && WeaponArt && WeaponArt->ThirdPersonMesh) ? ArenaArt::Load<USkeletalMesh>(WeaponArt->ThirdPersonMesh) : nullptr;
	if (!WeaponMesh)
	{
		if (ThirdPersonWeapon)
		{
			ThirdPersonWeapon->SetVisibility(false);
		}
		return;
	}
	if (!ThirdPersonWeapon)
	{
		ThirdPersonWeapon = NewObject<USkeletalMeshComponent>(this, TEXT("ThirdPersonWeapon"));
		ThirdPersonWeapon->SetupAttachment(GetMesh(), TEXT("righthand"));
		ThirdPersonWeapon->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ThirdPersonWeapon->SetGenerateOverlapEvents(false);
		ThirdPersonWeapon->SetCanEverAffectNavigation(false);
		ThirdPersonWeapon->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
		ThirdPersonWeapon->RegisterComponent();
	}
	if (ThirdPersonWeapon->GetSkeletalMeshAsset() != WeaponMesh)
	{
		ThirdPersonWeapon->SetSkeletalMeshAsset(WeaponMesh);
	}
	ThirdPersonWeapon->EmptyOverrideMaterials();
	if (ModAttachment)
	{
		const TArray<UMaterialInterface*> Skins = UE2NetModWeapons::LoadSkins(ModAttachment->Skins);
		for (int32 i = 0; i < Skins.Num(); ++i)
		{
			if (Skins[i])
			{
				ThirdPersonWeapon->SetMaterial(i, Skins[i]);
			}
		}
	}
	ArenaArt::PlaceInHand(*ThirdPersonWeapon, *WeaponArt, *GetMesh());
	ThirdPersonWeapon->SetVisibility(true);
}

void AUE2NetPawn::SetNetSecond(int32 Channel, const FString& AttachmentClass, const FVector& Place, const FRotator& Rotation, float Scale)
{
	UClass* const WeaponClass = UE2NetActorsLocal::WeaponForAttachment(AttachmentClass);
	const ArenaArt::FWeaponArt* const Its = WeaponClass && bSkeletalBody && !bNetDead ? ArenaArt::FindWeaponArt(WeaponClass) : nullptr;
	SecondChannel = Channel;
	HoldSecond(Its && Its->ThirdPersonMesh ? ArenaArt::Load<USkeletalMesh>(Its->ThirdPersonMesh) : nullptr, Place, Rotation, Scale);
}

bool AUE2NetPawn::LoseNetSecond(int32 Channel)
{
	if (!Channel || Channel != SecondChannel)
	{
		return false;
	}
	SecondChannel = 0;
	HoldSecond(nullptr);
	return true;
}

FVector AUE2NetPawn::GetMuzzleLocation() const
{
	FVector Loc;
	if (GetThirdPersonMuzzle(Loc))
	{
		return Loc;
	}
	return GetActorLocation() + FVector(0.f, 0.f, BaseEyeHeight) + GetActorForwardVector() * 30.f;
}

void AUE2NetPawn::NetFired(uint8 FiringMode, int32 Links, bool bOwnEffects)
{
	if (bNetDead)
	{
		return;
	}
	Shoot(WeaponClassName, FiringMode);
	if (UArenaHeldEffects* Effects = UArenaHeldEffects::Of(this))
	{
		Effects->Fire(WeaponClassName, FiringMode, Links, bOwnEffects);
		return;
	}
	// without the player's packages: a flash of ours
	UClass* WeaponClass = WeaponClassName.IsEmpty() ? nullptr : UE2NetActorsLocal::WeaponForAttachment(WeaponClassName);
	const ArenaArtFX::FWeaponFX* FX = WeaponClass ? ArenaArtFX::FindWeaponFX(WeaponClass, FiringMode) : nullptr;
	if (FX && FX->Muzzle && ThirdPersonWeapon && ThirdPersonWeapon->IsVisible())
	{
		static const FName Tip(TEXT("tip"));
		if (ThirdPersonWeapon->DoesSocketExist(Tip))
		{
			const FVector Offset = ThirdPersonWeapon->GetSocketTransform(Tip, RTS_Component).GetLocation();
			ArenaArtFX::SpawnAttachedEffect(ThirdPersonWeapon, FName(FX->Muzzle), Offset, FX->MuzzleScale * 0.6f, false, false, false);
		}
	}
}

void AUE2NetPawn::NetAnimAction(FName Action)
{
	UArenaScriptEffects* Effects = bNetDead || !BodyAnim ? nullptr : UArenaScriptEffects::Get(this);
	if (Effects)
	{
		Effects->RunPawn(*this, TEXT("SetAnimAction"), [Action](FUSParms& Parms) { Parms.Name(Action); });
	}
	FirstAction = BodyAnim ? NAME_None : Action;
}

void AUE2NetPawn::SetNetWalking(bool bWalking)
{
	if (UArenaCharacterMovement* Move = GetArenaMovement())
	{
		Move->bUE2Walking = bWalking;
	}
}

void AUE2NetPawn::NetDie(const FVector& MomentumUU, const FVector& HitLocationUU, bool bGib, const FString& DamageType)
{
	ArenaHitchLog::FScopedNote HitchNote(TEXT("player pawn died"));
	using namespace UE2NetActorsLocal;
	if (bNetDead)
	{
		return;
	}
	WearModel(); // (it was not waited long enough for)
	if (Words.Num() > 0 && !NetVehicle.IsValid())
	{
		for (const FNetWord& Word : Words)
		{
			Take(Word);
		}
		Words.Reset();
		ShowWhereHeIs();
	}
	if (SeatLeftIn == GFrameCounter && GetMesh())
	{
		// (Vehicle.DriverDied, ASVehicle.Destroyed_HandleDriver: he falls out of his seat as he sat there)
		if (BodyAnim)
		{
			BodyAnim->Play(0, TEXT("Vehicle_Driving"), 1.f, 0.f, true);
			TakePose();
		}
		SetActorLocation(SeatLeft.GetLocation());
		GetMesh()->SetWorldLocationAndRotation(SeatLeft.GetLocation() + UE2NetActorsLocal::RiderOffset, SeatLeft.GetRotation());
	}
	bNetDead = true;
	SetHum();
	if (bNetFrozen && GetMesh())
	{
		GetMesh()->bPauseAnims = false; // (a frozen body that is shattered: the ragdoll takes it, still icy)
	}
	bDead = true;
	const FVector Momentum = MomentumUU * S;
	const FVector Velocity = Sim.Velocity * S;
	const FVector HitLoc = HitLocationUU * S;
	const FVector FromHit = (GetActorLocation() - HitLoc).GetSafeNormal2D();
	if (BodyAnim && !IsOfOwnKind())
	{
		BodyAnim->Stop(false);
	}
	if (ThirdPersonWeapon)
	{
		ThirdPersonWeapon->SetVisibility(false);
	}
	HoldSecond(nullptr);
	USkeletalMeshComponent* SkelMesh = GetMesh();
	if (bSkeletalBody && !bGib)
	{
		UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
		ArenaRagdoll::FBlow Blow;
		Blow.Throw = Effects ? Effects->GetDeathThrow(DamageType) : Blow.Throw;
		Blow.Velocity = Velocity;
		Blow.Momentum = Momentum;
		Blow.Location = HitLoc;
		if (IsOfOwnKind() && PlayKindDeath(DamageType, HitLoc, Velocity + Momentum))
		{
			return;
		}
		if (!ArenaRagdoll::Drop(*SkelMesh, GetActorLocation(), Blow) && BodyAnim)
		{
			// (the death animation, which holds its last frame)
			BodyAnim->Die(*this, !Momentum.IsNearlyZero() ? Momentum : !FromHit.IsNearlyZero() ? FromHit : -GetActorForwardVector());
		}
		return;
	}
	const bool bArtGibs = !bGib || (bSkeletalBody && ArenaRagdoll::SpawnGibs(GetWorld(), GetActorLocation(), Velocity + Momentum, static_cast<ArenaRagdoll::EGibKind>(GibKindValue)));
	if (!bArtGibs)
	{
		ArenaFX::SpawnExplosion(GetWorld(), GetActorLocation(), FLinearColor(0.6f, 0.05f, 0.03f), 60.f);
	}
	SkelMesh->SetVisibility(false);
	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (Part)
		{
			Part->SetVisibility(false);
		}
	}
}

FRotator AUE2NetPawn::GetViewRotation() const
{
	// Pawn.ViewPitch (the pitch's high byte), blended in Tick
	return FRotator(SmoothPitch, SmoothYaw, 0.f);
}

FRotator AUE2NetPawn::GetBaseAimRotation() const
{
	return GetViewRotation();
}

void AUE2NetPawn::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	using namespace UE2NetActorsLocal;
	APawn::CalcCamera(DeltaTime, OutResult);
	OutResult.bUseFirstPersonParameters = false;
	const FRotator View = GetViewRotation();
	if (!bBehindView)
	{
		// (also when he falls: then the eyes go along with the body)
		const FBodyInstance* const Pelvis = bNetDead && bSkeletalBody && GetMesh()->IsSimulatingPhysics() ? GetMesh()->GetBodyInstance() : nullptr;
		OutResult.Location = (Pelvis ? Pelvis->GetUnrealWorldTransform().GetLocation() : GetActorLocation()) + FVector(0.f, 0.f, bIsCrouched ? CrouchedEyeHeight : BaseEyeHeight);
		OutResult.Rotation = View;
		return;
	}
	APlayerController* Watcher = GetWorld()->GetFirstPlayerController();
	FRotator Look = Watcher ? Watcher->GetControlRotation() : View;
	Look.Roll = 0.0;
	CalcBehindView(Watcher, Look, bNetDead, OutResult);
}

void AUE2NetPawn::SetScriptSkins(const TArray<UMaterialInterface*>& Skins)
{
	// a slot the script no longer sets goes back to the character's own skin
	bool bCleared = false;
	for (int32 i = 0; i < ScriptSkins.Num(); ++i)
	{
		bCleared |= ScriptSkins[i] && (!Skins.IsValidIndex(i) || !Skins[i]);
	}
	ScriptSkins.Reset();
	for (UMaterialInterface* M : Skins)
	{
		ScriptSkins.Add(M);
	}
	bScriptSkinsApplied = false;
	if (bCleared && bModelApplied)
	{
		ApplyCharacterSkin();
	}
}

void AUE2NetPawn::SetScriptUnlit(bool bInUnlit)
{
	if (bScriptUnlit != bInUnlit)
	{
		bScriptUnlit = bInUnlit;
		if (UArenaBakedLightSubsystem* Lights = UArenaBakedLightSubsystem::Get(this))
		{
			// (the weapon in his hands goes with him: WeaponAttachment.bUseLightingFromBase)
			for (UMeshComponent* Mesh : TInlineComponentArray<UMeshComponent*>(this))
			{
				if (!bInUnlit)
				{
					Lights->ClearFullBright(*Mesh);
				}
			}
			Lights->LookAgain(*this);
		}
	}
}

void AUE2NetPawn::SetNetFrozen(bool bFrozen, UMaterialInterface* Ice)
{
	if (bFrozen == bNetFrozen && (!bFrozen || Ice == IceOverlay))
	{
		return;
	}
	bNetFrozen = bFrozen;
	IceOverlay = bFrozen ? Ice : nullptr;
	if (USkeletalMeshComponent* SkelMesh = GetMesh())
	{
		// StopAnimating: the body keeps the pose it froze in; thawed, it animates again
		SkelMesh->bPauseAnims = bFrozen;
	}
	UpdateIce();
}

void AUE2NetPawn::SetNetStopped(bool bStop)
{
	if (!bStop && bNetStopped && GetMesh() && !bNetFrozen && !bNetDead)
	{
		GetMesh()->bPauseAnims = false;
	}
	bNetStopped = bStop && !bNetDead;
	Sim.Velocity = bNetStopped ? FVector::ZeroVector : Sim.Velocity;
}

void AUE2NetPawn::UpdateIce()
{
	USkeletalMeshComponent* SkelMesh = GetMesh();
	UMaterialInterface* Ice = bNetFrozen && ScriptSkins.Num() == 0 ? IceOverlay.Get() : nullptr;
	if (!SkelMesh || (!Ice && !ShownIce.IsValid()))
	{
		return;
	}
	UMaterialInterface* Has = SkelMesh->GetOverlayMaterial();
	if (!ShownIce.IsValid() || Has != ShownIce)
	{
		RestOverlay = Has;
	}
	ShownIce = Ice;
	if (UMaterialInterface* Want = Ice ? Ice : RestOverlay.Get(); Has != Want)
	{
		SkelMesh->SetOverlayMaterial(Want);
	}
}

void AUE2NetPawn::Tick(float DeltaSeconds)
{
	using namespace UE2NetActorsLocal;
	// ACharacter's tick only: no AArenaCharacter gameplay (combos, regeneration, spawn checks)
	ACharacter::Tick(DeltaSeconds);
	ON_SCOPE_EXIT
	{
		if (BodyAnim)
		{
			BodyAnim->Tick(*this, DeltaSeconds);
		}
	};
	UpdateOverlay();
	if (bSkeletalBody)
	{
		UpdateIce();
	}
	if (bNetDead)
	{
		TickDead(DeltaSeconds);
	}
	if (!bScriptSkinsApplied && bModelApplied && bSkeletalBody && GetMesh())
	{
		bScriptSkinsApplied = true;
		for (int32 i = 0; i < ScriptSkins.Num() && i < GetMesh()->GetNumMaterials(); ++i)
		{
			if (ScriptSkins[i])
			{
				GetMesh()->SetMaterial(i, ScriptSkins[i]);
			}
		}
	}
	// the player model once the PRI named the character (when it does not come, that of xPawn's class)
	if (!bModelApplied && (bCharacterKnown || GetGameTimeSinceCreation() > 1.f))
	{
		WearModel();
	}
	const int32 Team = GetTeam();
	if (Team != LastTeam && bModelApplied && Kind.Mesh.IsEmpty())
	{
		LastTeam = Team;
		bScriptSkinsApplied = false;
		UpdateTeamColors();
		ApplyCharacterSkin();
	}
	// first person through this pawn: hide the body and weapon from the viewer
	const bool bFirstPerson = IsViewedInFirstPerson();
	if (bSkeletalBody)
	{
		GetMesh()->SetOwnerNoSee(bFirstPerson);
		if (ThirdPersonWeapon)
		{
			ThirdPersonWeapon->SetVisibility(!bFirstPerson && !bNetDead && WeaponArt != nullptr);
		}
		if (OffhandWeapon)
		{
			OffhandWeapon->SetVisibility(!bFirstPerson && bHoldsSecond);
		}
	}
	// the view pitch arrives in 256 steps at the net rate: blend towards it like PlayerController.BlendRot does for
	// a spectator's TargetViewRotation (24 per second, a jump of more than 4096 UE2 units snaps)
	const auto Blend = [DeltaSeconds](float From, float To)
	{
		const float Left = FRotator::NormalizeAxis(To - From);
		return FRotator::NormalizeAxis(FMath::Abs(Left) > 22.5f ? To : From + Left * FMath::Min(1.f, DeltaSeconds * 24.f));
	};
	SmoothPitch = Blend(SmoothPitch, DemoLook ? float(DemoLook->Pitch) : float(ViewPitchByte) * 256.f * 360.f / 65536.f);
	SmoothYaw = Blend(SmoothYaw, DemoLook ? float(DemoLook->Yaw) : NetYaw);
	AActor* Vehicle = NetVehicle.Get();
	if (Vehicle && !bNetDead)
	{
		// (Vehicle.AttachDriver: he goes along with his seat)
		FTransform Seat = Vehicle->GetActorTransform();
		bool bShown = false;
		if (const AUE2NetVehicle* const V = Cast<AUE2NetVehicle>(Vehicle))
		{
			V->GetSeatOf(*this, Seat, bShown);
		}
		SetActorLocation(Seat.GetLocation());
		SeatRotation = Seat.Rotator();
		SmoothYaw = NetYaw = SeatRotation.Yaw;
		return;
	}
	if ((bNetDead && !bFalls) || !bHasNetPosition)
	{
		return;
	}
	if (bNetStopped && bModelApplied && GetMesh() && !GetMesh()->bPauseAnims)
	{
		TakePose();
		GetMesh()->bPauseAnims = true;
	}
	// he moves on as he did, and only then the server's word counts, as in UT2004's client
	Sim.Place = GetActorLocation() / S;
	Sim.Half = FVector(GetHalfWidth(), GetHalfWidth(), GetHalfHeight()) / S;
	if (!bNetStopped)
	{
		const uint8 Before = Sim.Physics;
		Sim.Move(*GetWorld(), DeltaSeconds, [this](const FVector& From, const FVector& To, const FVector& Half, FUE2NetSimulatedPawn::FMet& Out)
		{
			double Time = 0.0, Way = 0.0;
			FVector Normal;
			const bool bPlayer = ArenaDamage::TracePlayers(GetWorld(), From, To, Half, [this](const AArenaCharacter& Who) { return &Who == this; }, false, Time, Normal) != nullptr;
			if (bPlayer)
			{
				Out.Way = FMath::Max(0.0, Time - 0.001) * FVector::Dist(From, To);
				Out.Normal = Normal; // (nobody is taken along by him: Who)
			}
			bool bMet = bPlayer;
			for (TActorIterator<AUE2NetVehicle> It(GetWorld()); It; ++It)
			{
				if (It->HoldsPlayer(From, To, Half, Way, Normal) && (!bMet || Way < Out.Way))
				{
					bMet = true;
					Out = { Way, Normal, *It };
				}
			}
			return bMet;
		});
		UE_CLOG(Sim.Physics != Before, LogUE2Net, Verbose, TEXT("UE2NetWorld: %s physics %d -> %d (speed %.0f %.0f %.0f)"),
			*GetName(), Before, Sim.Physics, Sim.Velocity.X, Sim.Velocity.Y, Sim.Velocity.Z);
	}
	for (const FNetWord& Word : Words)
	{
		Take(Word);
	}
	Words.Reset();
	ShowWhereHeIs();
	if (bFalls && Sim.Physics != FUE2NetSimulatedPawn::PHYS_Falling)
	{
		// (Monster's state Dying: it stays where it has landed)
		bFalls = false;
		Sim.Velocity = FVector::ZeroVector;
		if (UArenaScriptEffects* const Effects = BodyAnim && !BodyAnim->IsPlaying(0) ? UArenaScriptEffects::Get(this) : nullptr)
		{
			Effects->RunPawnAsGame(*this, TEXT("LandThump"));
		}
	}
}

// =================================================================================================
// AUE2NetProjectile
// =================================================================================================

AUE2NetProjectile::AUE2NetProjectile()
{
	PrimaryActorTick.bCanEverTick = true;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	Light = CreateDefaultSubobject<UPointLightComponent>(TEXT("Light"));
	Light->SetupAttachment(Root);
	Light->SetCastShadows(false);
	Light->SetIntensity(2500.f);
	Light->SetAttenuationRadius(300.f);
	InitialLifeSpan = 20.f;
	SetReplicates(false);
}

void AUE2NetProjectile::Setup(FName InStyle, float InScale, const FLinearColor& InGlow, const FString& InClass, const UArenaProjectileLook::FShot& Shot)
{
	UE2Class = InClass;
	bGoop = InStyle == TEXT("Goo");
	Style = InStyle;
	Scale = InScale;
	GlowColor = InGlow;
	Light->SetLightColor(InGlow);
	Art = Style.IsNone() ? nullptr : ArenaArtFX::FindProjectileArt(Style);
	Look = bByScript ? nullptr : UArenaProjectileLook::Create(*this, UE2Class, Shot);
	if (bByScript || Look)
	{
		Light->SetVisibility(false);
		return;
	}
	int32 Built = 0;
	if (Art)
	{
		for (const ArenaArtFX::FMeshDesc& M : Art->Meshes)
		{
			if (UStaticMeshComponent* C = ArenaArtFX::AddMesh(this, Root, M, Scale))
			{
				Meshes.Add(C);
				Spin.Add(M.Spin);
				++Built;
			}
		}
		for (const ArenaArtFX::FSpriteDesc& D : Art->Sprites)
		{
			UArenaSpriteComponent* C = NewObject<UArenaSpriteComponent>(this);
			C->SetupAttachment(Root);
			if (C->SetupSprite(D, Scale))
			{
				C->RegisterComponent();
				++Built;
			}
			else
			{
				C->DestroyComponent();
			}
		}
		Light->SetIntensity(2500.f * Art->LightScale);
		Light->SetVisibility(Art->LightScale > 0.f);
	}
	if (Built == 0)
	{
		// procedural glow ball (no art for this class)
		Glow = NewObject<UStaticMeshComponent>(this, TEXT("Glow"));
		Glow->SetStaticMesh(ArenaAssets::Sphere());
		Glow->SetupAttachment(Root);
		Glow->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Glow->SetCastShadow(false);
		Glow->SetRelativeScale3D(FVector(0.18f * Scale));
		if (UMaterialInstanceDynamic* MID = ArenaAssets::MakeGlow(this, InGlow, 8.f, 1.f))
		{
			Glow->SetMaterial(0, MID);
		}
		Glow->RegisterComponent();
	}
}

void AUE2NetProjectile::SetLocalSimulation(bool bInTemporary, int32 InMaxBounces, float InDamping, float InLifeSpan)
{
	bTemporary = bInTemporary;
	BouncesLeft = InMaxBounces;
	Damping = InDamping;
	if (InLifeSpan > 0.f || !bInTemporary)
	{
		SetLifeSpan(InLifeSpan); // (0: until the server takes it away, a mine)
	}
}

void AUE2NetProjectile::SetScript(const AActor* InShooter, TArray<TPair<FName, FString>>&& InValues)
{
	Shooter = InShooter;
	Values = MoveTemp(InValues);
}

AUE2NetProjectile::FHit AUE2NetProjectile::FindHit(const FVector& From, const FVector& To, bool bLevel, bool bActors) const
{
	FHit Out;
	double First = 1.0;
	const FVector Way = To - From;
	const auto Take = [&](double Time, const FVector& Normal, const AActor* Other)
	{
		if (Time <= First)
		{
			First = Time;
			Out.bHit = true;
			Out.Time = Time;
			Out.Place = From + Way * Time;
			Out.Normal = Normal;
			Out.Other = Other;
			Out.bMesh = false;
		}
	};
	FHitResult Hit;
	const FCollisionQueryParams Query(SCENE_QUERY_STAT(UE2NetProjectile), false, this);
	bool bWall = false;
	if (bLevel && !Extent.IsZero())
	{
		bWall = GetWorld()->SweepSingleByChannel(Hit, From, To, FQuat::Identity, ECC_WorldStatic, FCollisionShape::MakeBox(Extent), Query);
		if (bWall && Hit.bStartPenetrating)
		{
			// (the server's places are whole units: what lies on a floor may reach into it by less than one)
			UE_LOG(LogUE2Net, Verbose, TEXT("%s starts %.3f cm inside, normal %s"), *GetName(), Hit.PenetrationDepth, *Hit.Normal.ToCompactString());
			bWall = Hit.PenetrationDepth < UE2NetActorsLocal::S && (Way | Hit.Normal) < 0.0;
			Hit.ImpactNormal = Hit.Normal;
		}
		bWall = bWall || GetWorld()->LineTraceSingleByChannel(Hit, From, To, ECC_WorldStatic, Query);
	}
	else if (bLevel)
	{
		bWall = ArenaDamage::TraceLevel(GetWorld(), From, To, Query, Hit);
	}
	if (bWall)
	{
		Take(Hit.Time, Hit.ImpactNormal, nullptr);
		Out.bMesh = Hit.GetComponent() && Hit.GetComponent()->ComponentHasTag(ArenaRuntimeMap::MeshTag);
	}
	if (!bActors)
	{
		return Out;
	}
	double When = 1.0;
	FVector Side;
	if (const AArenaCharacter* Player = ArenaDamage::TracePlayers(GetWorld(), From, To, Extent, [this](const AArenaCharacter& Who) { return &Who == Shooter || &Who == Touched; }, true, When, Side))
	{
		// (ProcessTouch: Normal(HitLocation - Other.Location))
		Take(When, (From + Way * When - Player->GetActorLocation()).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector), Player);
	}
	for (TActorIterator<AUE2NetVehicle> It(GetWorld()); It; ++It)
	{
		FVector Normal;
		double Time = 1.0;
		if (*It != Shooter && *It != Touched && !It->IsHidden() && It->FindShot(From, To, Extent, Time, Normal))
		{
			Take(Time, Normal, *It);
		}
	}
	for (TActorIterator<AUE2NetScriptVisual> It(GetWorld()); It; ++It)
	{
		// (a turret and its base are drawn by their script)
		FVector Normal;
		double Time = 1.0;
		const AActor* Stands = It->StandsFor.IsValid() ? It->StandsFor.Get() : *It;
		if (Stands != Shooter && Stands != Touched && It->FindShot(From, To, Extent, Time, Normal))
		{
			Take(Time, Normal, Stands);
		}
	}
	for (TActorIterator<AArenaONS_PowerNode> It(GetWorld()); It; ++It)
	{
		// (its base and the core itself are solid like the level)
		FVector Normal;
		double Time = 1.0;
		if (*It != Touched && !It->IsHidden() && It->FindShot(From, To, Extent, Time, Normal))
		{
			Take(Time, Normal, *It);
		}
	}
	for (TActorIterator<AUE2NetProjectile> It(GetWorld()); It && bGoop; ++It)
	{
		// (what has landed is GoopVolume x 10 units wide and high)
		if (const FVector There = It->GetActorLocation(); *It != this && *It != Touched && It->bGoop && It->bStopped && !It->bExploded
			&& FMath::PointDistToSegmentSquared(There, From, To) < FMath::Square(10.0 * UE2NetActorsLocal::S * (It->Look ? It->Look->GetGrowth() : 1.0) + Extent.X))
		{
			Take(FMath::Clamp(((There - From) | Way) / FMath::Max(Way.SizeSquared(), UE_SMALL_NUMBER), 0.0, 1.0), -Way.GetSafeNormal(), *It);
		}
	}
	return Out;
}


FVector AUE2NetProjectile::Fly(float Seconds, FVector& OutVelocity) const
{
	// UE2 PHYS_Projectile flies straight, PHYS_Falling (flak chunks after a bounce, grenades, bio) with gravity
	OutVelocity = Velocity;
	if (Physics == 2)
	{
		OutVelocity = ArenaWorldZones::NewFallVelocity(GetWorld(), GetActorLocation(), Velocity, bBounces ? ArenaTuning::BounceGravityScale : ArenaTuning::GravityScale,
			Seconds, bBounces ? EArenaFalls::Bouncing : bUnlimited ? EArenaFalls::Unlimited : EArenaFalls::Limited);
		return GetActorLocation() + (Velocity + OutVelocity) * (0.5 * Seconds);
	}
	if (Thrust > 0.f)
	{
		const float Speed = float(Velocity.Size());
		OutVelocity *= FMath::Max(FMath::Min(Speed + Thrust * Seconds, TopSpeed), Speed) / FMath::Max(Speed, UE_KINDA_SMALL_NUMBER);
	}
	return GetActorLocation() + OutVelocity * Seconds;
}

void AUE2NetProjectile::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	ArenaTranslocator::CalcDiscCamera(*this, OutResult);
}

void AUE2NetProjectile::SetNetVelocity(const FVector& VelocityUU)
{
	if (bExploded)
	{
		return; // (it is over here, the server's word on that is under way)
	}
	Velocity = VelocityUU * ArenaUE2World::Scale;
	bStopped = Velocity.IsNearlyZero() && Physics != 2; // (what still falls here falls on, to the floor on which it lies there)
	if (!Velocity.IsNearlyZero() && !bByScript)
	{
		SetActorRotation(Velocity.Rotation());
	}
}

void AUE2NetProjectile::SetNetValue(FName Property, const FString& Value)
{
	if (TPair<FName, FString>* Known = Values.FindByPredicate([Property](const TPair<FName, FString>& P) { return P.Key == Property; }))
	{
		Known->Value = Value;
	}
	else
	{
		Values.Emplace(Property, Value);
	}
	if (UArenaScriptEffects* Effects = Script != 0 ? UArenaScriptEffects::Get(this) : nullptr)
	{
		Effects->SetValue(Script, Property, Value);
	}
}

void AUE2NetProjectile::SetNetLocation(const FVector& LocationUU)
{
	SetActorLocation(LocationUU * ArenaUE2World::Scale);
}

void AUE2NetProjectile::ShowStrand()
{
	if (!Web || WebNumber < 0 || !Look)
	{
		return;
	}
	if (!WebNext.IsValid())
	{
		for (TActorIterator<AUE2NetProjectile> It(GetWorld()); It; ++It)
		{
			if (It->Web == Web && It->WebNumber == WebNumber + 1)
			{
				WebNext = *It;
				AddTickPrerequisiteActor(*It); // (it ends where that one is now, not where it was)
				break;
			}
		}
	}
	const AUE2NetProjectile* Next = WebNext.Get();
	const FVector End = Next ? Next->GetActorLocation() : FVector::ZeroVector;
	Look->SetStrand(Next && !Next->IsActorBeingDestroyed() ? &End : nullptr);
}

void AUE2NetProjectile::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (ArenaArtFX::IsInView(GetWorld(), FBox::BuildAABB(GetActorLocation(), FVector(Extent.X + 10.0))))
	{
		LastInView = GetWorld()->GetTimeSeconds();
	}
	ShowStrand();
	for (int32 i = 0; i < Meshes.Num(); ++i)
	{
		if (Meshes[i] && Spin.IsValidIndex(i) && Spin[i] != 0.f && !bStopped)
		{
			Meshes[i]->AddLocalRotation(FRotator(0.f, 0.f, Spin[i] * DeltaSeconds));
		}
	}
	using EHappens = UArenaScriptEffects::EHappens;
	if (Fuse > 0.f && (Fuse -= DeltaSeconds) <= 0.f)
	{
		Fuse = 0.f;
		Happen(EHappens::Timer, FVector::UpVector);
	}
	if (UArenaScriptEffects* Effects = Script != 0 ? UArenaScriptEffects::Get(this) : nullptr)
	{
		Effects->Carry(Script, GetActorLocation());
	}
	FUE2NetScriptHUD::FFlight Steered;
	FUE2NetScriptHUD* Scripts = bByScript && !bExploded ? FUE2NetScriptHUD::Get() : nullptr;
	const bool bSteered = Scripts && Scripts->Fly(*this, DeltaSeconds, Steered);
	if (bExploded || (bStopped && !bSteered))
	{
		return;
	}
	if (bSteered)
	{
		const FVector From = GetActorLocation(), To = Steered.Location;
		Velocity = Steered.Velocity;
		Physics = Steered.Physics;
		bBounces = Steered.bBounces;
		Extent = Steered.Extent;
		bStopped = To.Equals(From, UE_KINDA_SMALL_NUMBER);
		SetActorRotation(Steered.Rotation);
		if (bStopped)
		{
			return;
		}
		if (const FHit Hit = FindHit(From, To, Steered.bMeetsLevel, Steered.bMeetsActors); Hit.bHit)
		{
			Meet(Hit);
			return;
		}
		SetActorLocation(To);
		FlightDistance += float(FVector::Dist(From, To));
		return;
	}
	float Left = DeltaSeconds;
	for (int32 Contacts = 0; Contacts < 8 && Left > 0.f && !bStopped && !bExploded; ++Contacts)
	{
		const FVector From = GetActorLocation();
		FVector Then;
		const FVector To = Fly(Left, Then);
		FHit Hit = FindHit(From, To);
		if (Hit.bHit && bShrinks && !Extent.IsZero() && (Hit.Other ? ArenaHitBoxes::IsWall(Hit.Other) : Physics != 2 || Hit.bMesh))
		{
			// Projectile.bSwitchToZeroCollision: where its box touches a wall (what falls: a mesh) it is but a point from now on, and flies on
			Extent = FVector::ZeroVector;
			Hit = FindHit(From, To);
		}
		if (!Hit.bHit)
		{
			Velocity = Then;
			SetActorLocation(To);
			FlightDistance += float(FVector::Dist(From, To));
			if (!Velocity.IsNearlyZero())
			{
				SetActorRotation(Velocity.Rotation());
			}
			return;
		}
		// (the rest of the time goes on from where Meet leaves it)
		const float Time = float(Hit.Other ? Hit.Time : FMath::Max(0.0, Hit.Time - UE2NetActorsLocal::WallGap / FVector::Dist(From, To)));
		Fly(Left * Time, Then);
		Velocity = Then;
		Left *= 1.f - Time;
		Meet(Hit);
	}
}

void AUE2NetProjectile::Meet(const FHit& Hit)
{
	using EHappens = UArenaScriptEffects::EHappens;
	const FVector Way = Hit.Place - GetActorLocation();
	FlightDistance += float(Way.Size());
	UE_LOG(LogUE2Net, Verbose, TEXT("%s (%s) meets %s at %s, normal %s"), *GetName(), *UE2Class, Hit.Other ? *Hit.Other->GetName() : TEXT("the level"),
		*(Hit.Place / ArenaUE2World::Scale).ToCompactString(), *Hit.Normal.ToCompactString());
	SetActorLocation(Hit.Other ? Hit.Place : Hit.Place - Way.GetClampedToMaxSize(UE2NetActorsLocal::WallGap));
	if (Hit.Other)
	{
		Touched = Hit.Other;
		if (AUE2NetProjectile* Glob = Cast<AUE2NetProjectile>(const_cast<AActor*>(Hit.Other)))
		{
			Glob->Happen(EHappens::Merge, FVector::UpVector);
			bNoEffects = true;
			return;
		}
		Happen(ArenaHitBoxes::IsWall(Hit.Other) ? EHappens::Wall : EHappens::Touch, Hit.Normal, Hit.Other);
	}
	else
	{
		// (what falls and doesn't bounce lands on a floor)
		Happen(Physics == 2 && !bBounces && Hit.Normal.Z >= 0.7 ? EHappens::Land : EHappens::Wall, Hit.Normal);
	}
}

void AUE2NetProjectile::Happen(UArenaScriptEffects::EHappens What, const FVector& Normal, const AActor* Other)
{
	using EHappens = UArenaScriptEffects::EHappens;
	UArenaScriptEffects::FActor Now;
	Now.Class = UE2Class;
	Now.Location = GetActorLocation();
	Now.Rotation = GetActorRotation();
	Now.Velocity = Velocity;
	Now.Instigator = Shooter.Get();
	Now.Values = Values;
	Now.LastSeen = FMath::Max(UArenaScriptEffects::GetLastSeen(*this), LastInView);
	Now.bFromServer = true;
	UArenaScriptEffects::FAfter After;
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	FUE2NetScriptHUD* Mods = FUE2NetScriptHUD::Get();
	if (!(Mods && Mods->RunProjectile(*this, Now, What, Normal, Other, After)) && !(Effects && Effects->RunProjectile(Now, What, Normal, Other, true, Script, &After)))
	{
		HappenByRecipe(What, Normal);
		return;
	}
	if (After.bEnds)
	{
		bExploded = bStopped = true;
		if (After.bGone)
		{
			Destroy();
		}
		return;
	}
	Fuse = After.Timer;
	if (After.LifeSpan > 0.f)
	{
		SetLifeSpan(After.LifeSpan);
	}
	if (After.Turn.IsSet())
	{
		SetActorRotation(*After.Turn);
	}
	if (Look && After.DrawScale > 0.f)
	{
		Look->SetDrawScale(After.DrawScale);
	}
	if (What == EHappens::Merge && Look)
	{
		Look->HitWall(true, WallNormal);
	}
	if (What == EHappens::Timer && bGoop && Physics == 0 && After.Physics == 2)
	{
		// (a glob drips off a ceiling)
		Physics = After.Physics;
		Velocity = After.Velocity;
		bStopped = false;
		if (Look)
		{
			Look->Fall();
		}
	}
	if (What != EHappens::Wall && What != EHappens::Land)
	{
		return;
	}
	WallNormal = Normal;
	Physics = After.Physics;
	bBounces = After.bBounces;
	Velocity = After.Velocity;
	bStopped = Physics != 2 && (Physics == 0 || !bBounces);
	if (!bBounces)
	{
		Velocity -= FMath::Min(Velocity | Normal, 0.0) * Normal; // along the wall from here
	}
	if (Look)
	{
		Look->HitWall(!bBounces, Normal);
	}
	if (After.bRides)
	{
		AttachToActor(const_cast<AActor*>(Other), FAttachmentTransformRules::KeepWorldTransform);
	}
}

void AUE2NetProjectile::HappenByRecipe(UArenaScriptEffects::EHappens What, const FVector& Normal)
{
	using EHappens = UArenaScriptEffects::EHappens;
	const bool bWall = What == EHappens::Wall || What == EHappens::Land;
	if (bWall && BouncesLeft > 0 && Velocity.SizeSquared() > FMath::Square(100.f))
	{
		--BouncesLeft;
		Velocity = Damping * (Velocity - 2.0 * (Velocity | Normal) * Normal);
		Physics = 2;
		if (Look)
		{
			Look->HitWall(false, Normal);
		}
		return;
	}
	const bool bChunk = Style == TEXT("FlakChunk");
	if (bWall && bChunk)
	{
		// it lies there for a second
		bStopped = true;
		if (Look)
		{
			Look->HitWall(true, Normal);
		}
		SetLifeSpan(1.f);
		return;
	}
	if (!bExploded && !bChunk)
	{
		const TCHAR* Effect = Art ? (Art->Explosion ? Art->Explosion : Art->Impact) : nullptr;
		if (!Effect || !ArenaArtFX::SpawnEffect(GetWorld(), FName(Effect), GetActorLocation(), Normal.Rotation(), Scale))
		{
			ArenaFX::SpawnImpact(GetWorld(), GetActorLocation(), Normal, GlowColor, 30.f * Scale);
		}
	}
	bExploded = bStopped = true;
	if (bTemporary)
	{
		Destroy();
	}
}

void AUE2NetProjectile::NetClosed()
{
	bExploded = true; // (gone without having hit anything here)
	if (!bNoEffects)
	{
		Happen(UArenaScriptEffects::EHappens::Gone, FVector::UpVector);
	}
	Destroy();
}

void AUE2NetProjectile::LifeSpanExpired()
{
	Happen(UArenaScriptEffects::EHappens::Gone, FVector::UpVector);
	Super::LifeSpanExpired();
}

void AUE2NetProjectile::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (EndPlayReason == EEndPlayReason::Destroyed)
	{
		++NumEnded;
		SumDistance += FlightDistance;
	}
	if (UArenaScriptEffects* Effects = Script != 0 ? UArenaScriptEffects::Get(this) : nullptr)
	{
		Effects->Drop(Script);
	}
	Super::EndPlay(EndPlayReason);
}

// =================================================================================================
// AUE2NetBeam
// =================================================================================================

AUE2NetBeam::AUE2NetBeam()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetReplicates(false);
}

void AUE2NetBeam::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this))
	{
		if (State.bCancel)
		{
			Effects->LetGo(Effect); // (torn off: it fades by itself)
		}
		Effects->Drop(Effect);
	}
	Super::EndPlay(EndPlayReason);
}

void AUE2NetBeam::Update(const FString& UE2Class, bool bLink, const FState& Now)
{
	const FVector OwnEnd = State.End;
	State = Now;
	if (bStarted && State.Weapon.IsValid())
	{
		State.End = OwnEnd; // (nobody waits for the server to say where one aims oneself)
	}
	if (bStarted || (State.End.IsNearlyZero() && !State.OwnBeam))
	{
		return;
	}
	bStarted = true;
	Class = UE2Class;
	if (bLink)
	{
		LinkBeam = AArenaLinkBeam::Make(GetWorld(), Class, [Beam = TWeakObjectPtr<AUE2NetBeam>(this)](AArenaLinkBeam::FState& Out)
		{
			const AUE2NetBeam* It = Beam.Get();
			if (!It)
			{
				return false;
			}
			const FState& S = It->State;
			AArenaCharacter* Holder = S.Holder.Get();
			Out.Holder = Holder && !Holder->IsHidden() ? Holder : nullptr;
			Out.Start = S.Start;
			// (the server says that too, but the gun turns in between)
			const FUE2NetScriptHUD* Scripts = S.Turret ? FUE2NetScriptHUD::Get() : nullptr;
			Out.bTurret = Scripts && Scripts->GetFireStart(S.Turret, Out.Start);
			Out.End = S.End;
			if (S.OwnBeam && (!Scripts || !Scripts->GetOwnBeam(S.OwnBeam, Out.Start, Out.End, Out.bInside)))
			{
				return false;
			}
			Out.Links = S.Links;
			Out.Color = S.LinkColor;
			Out.bLockedOn = S.bLockedOn;
			Out.bHitSomething = S.bHitSomething;
			Out.Linked = S.Linked.Get();
			Out.bNet = true;
			return true;
		});
		return;
	}
	if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this))
	{
		UArenaScriptEffects::FActor Actor;
		Actor.Class = Class;
		Actor.Location = State.Start;
		Effects->Keep(Actor, Effect, [Beam = TWeakObjectPtr<AUE2NetBeam>(this)](FArenaKeptEffect& Out)
		{
			AUE2NetBeam* It = Beam.Get();
			if (It)
			{
				It->Tell(Out);
			}
			return It != nullptr;
		});
	}
}

void AUE2NetBeam::Tell(FArenaKeptEffect& Out)
{
	const AArenaCharacter* Holder = State.Holder.Get();
	if (const AArenaWeapon* Weapon = State.Weapon.Get())
	{
		if (Weapon->IsNetFireHeld(State.Mode))
		{
			FHitResult Hit;
			Weapon->GetAimedPlace(Weapon->FireModes[State.Mode].Range, State.End, Hit);
		}
		Out.Muzzle = Weapon->GetKeptEffectStart(Class);
	}
	else if (Holder)
	{
		Out.Muzzle = ArenaBeams::GetStart(*Holder, State.End);
	}
	Out.Shooter = Holder;
	Out.Places.Emplace(TEXT("StartEffect"), State.Start);
	Out.Places.Emplace(TEXT("EndEffect"), State.End);
	Out.Numbers.Emplace(TEXT("TargetState"), int32(State.TargetState));
	Out.Numbers.Emplace(TEXT("bCancel"), State.bCancel ? 1 : 0);
}

// =================================================================================================
// AUE2NetPlaceholder
// =================================================================================================

AUE2NetPlaceholder::AUE2NetPlaceholder()
{
	PrimaryActorTick.bCanEverTick = true;
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetGenerateOverlapEvents(false);
	SetReplicates(false);
}

void AUE2NetPlaceholder::Setup(const FString& Label, float RadiusUU, float HeightUU, int32 Team, const FString& StaticMeshPath,
	const FString& SkeletalMeshPath)
{
	UStaticMesh* Art = StaticMeshPath.IsEmpty() ? nullptr : ArenaArt::Load<UStaticMesh>(StaticMeshPath);
	USkeletalMesh* SkelArt = (Art || SkeletalMeshPath.IsEmpty()) ? nullptr : ArenaArt::Load<USkeletalMesh>(SkeletalMeshPath);
	if (SkelArt)
	{
		// the vehicle's own model (no animation: wheels and turrets stay in their bind pose)
		bArtMesh = true;
		Mesh->SetVisibility(false);
		Skel = NewObject<USkeletalMeshComponent>(this, TEXT("Skel"));
		Skel->SetupAttachment(Mesh);
		Skel->SetSkeletalMeshAsset(SkelArt);
		Skel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Skel->SetGenerateOverlapEvents(false);
		Skel->SetUsingAbsoluteScale(true);
		Skel->RegisterComponent();
	}
	else if (Art)
	{
		bArtMesh = true;
		Mesh->SetStaticMesh(Art);
		Mesh->SetWorldScale3D(FVector(1.f));
	}
	else
	{
		Mesh->SetStaticMesh(ArenaAssets::Cube());
		const float R = FMath::Max(10.f, RadiusUU) * ArenaUE2World::Scale;
		const float H = FMath::Max(10.f, HeightUU) * ArenaUE2World::Scale;
		Mesh->SetWorldScale3D(FVector(R * 2.f / 100.f, R * 2.f / 100.f, H * 2.f / 100.f));
	}
	SetTeam(Team);
}

void AUE2NetPlaceholder::SetTeam(int32 Team)
{
	if (bArtMesh)
	{
		return;
	}
	if (UMaterialInstanceDynamic* MID = ArenaAssets::MakeSurface(this, ArenaTeam::Color(Team) * 0.6f, 0.5f, 0.3f))
	{
		Mesh->SetMaterial(0, MID);
	}
}

void AUE2NetPlaceholder::SetNetLocation(const FVector& LocationUU, const FVector& VelocityUU, const FRotator& Rotation)
{
	NetLocation = LocationUU * ArenaUE2World::Scale;
	NetVelocity = VelocityUU * ArenaUE2World::Scale;
	NetTime = GetWorld()->GetTimeSeconds();
	if (!bHasNet)
	{
		bHasNet = true;
		SetActorLocation(NetLocation);
	}
	SetActorRotation(Rotation);
}

void AUE2NetPlaceholder::SetNetRigidBody(const FVector& LocationUU, const FQuat& Rotation, const FVector& VelocityUU)
{
	bRigidBody = true;
	NetRotation = Rotation;
	const FVector NewLocation = LocationUU * ArenaUE2World::Scale;
	const double Now = GetWorld()->GetTimeSeconds();
	// the replicated ChassisLinVel is not in UU/s (Karma units); the velocity comes from successive positions
	const double Dt = Now - NetTime;
	NetVelocity = (bHasNet && Dt > 0.02 && Dt < 0.5) ? FVector((NewLocation - NetLocation) / Dt).GetClampedToMaxSize(8000.f) : FVector::ZeroVector;
	NetLocation = NewLocation;
	NetTime = Now;
	if (!bHasNet)
	{
		bHasNet = true;
		SetActorLocationAndRotation(NetLocation, NetRotation);
	}
}

void AUE2NetPlaceholder::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bHasNet)
	{
		return;
	}
	const float Age = float(FMath::Min(GetWorld()->GetTimeSeconds() - NetTime, 0.3));
	const FVector Target = NetLocation + NetVelocity * Age;
	const FVector Cur = GetActorLocation();
	SetActorLocation((Target - Cur).SizeSquared() > FMath::Square(500.f) ? Target : Cur + (Target - Cur) * FMath::Min(1.f, DeltaSeconds * 10.f));
	if (bRigidBody)
	{
		SetActorRotation(FQuat::Slerp(GetActorQuat(), NetRotation, FMath::Min(1.f, DeltaSeconds * 10.f)));
	}
}

// =================================================================================================
// AUE2NetVehicle
// =================================================================================================

int32 AUE2NetVehicle::NumAimUpdates = 0;
int32 AUE2NetVehicle::NumFlashes = 0;
int32 AUE2NetVehicle::NumSeatsShown = 0;
int32 AUE2NetVehicle::NumWrecks = 0;
int32 AUE2NetVehicle::NumAimChecks = 0;
double AUE2NetVehicle::SumAimError = 0.0;
float AUE2NetVehicle::MaxAimError = 0.f;

namespace UE2NetVehicleLocal
{
	/** Reference pose of a bone in component space. */
	FTransform RefComponentSpace(const UPoseableMeshComponent* Mesh, int32 BoneIndex)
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

	/** Sets a bone's component-space transform (as ArenaArtVehicles' rig: relative to its posed / reference parent). */
	void PoseBone(UPoseableMeshComponent* Mesh, int32 BoneIndex, const FTransform& ComponentSpace, TMap<int32, FTransform>& Posed)
	{
		const USkinnedAsset* Asset = Mesh ? Mesh->GetSkinnedAsset() : nullptr;
		if (!Asset || BoneIndex == INDEX_NONE || !Mesh->BoneSpaceTransforms.IsValidIndex(BoneIndex))
		{
			return;
		}
		const FReferenceSkeleton& Ref = Asset->GetRefSkeleton();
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

	UPoseableMeshComponent* MakePoseable(AActor* Owner, USceneComponent* Parent, USkeletalMesh* Mesh, FName Socket)
	{
		UPoseableMeshComponent* C = NewObject<UPoseableMeshComponent>(Owner);
		C->SetSkinnedAssetAndUpdate(Mesh);
		C->SetupAttachment(Parent, Socket);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCollisionResponseToAllChannels(ECR_Ignore);
		C->SetGenerateOverlapEvents(false);
		C->SetCanEverAffectNavigation(false);
		C->SetCastShadow(true);
		C->bComponentUseFixedSkelBounds = true;
		C->RegisterComponent();
		return C;
	}

	/** UE2 draws an actor at Location + PrePivot along the world axes (not turned with it): the component's offset from its
	 *  attachment frame for the current orientation. */
	void PlacePrePivot(USceneComponent* C, const FVector& PrePivotUU)
	{
		if (!C || PrePivotUU.IsNearlyZero())
		{
			return;
		}
		const USceneComponent* P = C->GetAttachParent();
		const FTransform Frame = P ? P->GetSocketTransform(C->GetAttachSocketName()) : FTransform::Identity;
		C->SetRelativeLocation(Frame.InverseTransformVector(PrePivotUU * ArenaUE2World::Scale));
	}

	FLinearColor TeamFlash(int32 Team)
	{
		return Team == 0 ? FLinearColor(1.f, 0.55f, 0.35f) : (Team == 1 ? FLinearColor(0.45f, 0.65f, 1.f) : FLinearColor(1.f, 0.85f, 0.5f));
	}
}

AUE2NetVehicle::AUE2NetVehicle()
{
	PrimaryActorTick.bCanEverTick = true;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	SetReplicates(false);
}

void AUE2NetVehicle::Setup(const FString& InLabel, const FString& SkeletalMeshPath, const FString& StaticMeshPath, const UE2NetModWeapons::FLook& Look,
	const FString& DestroyedMeshPath, float RadiusUU, float HeightUU)
{
	using namespace UE2NetVehicleLocal;
	Label = InLabel;
	ChassisLook = Look;
	DestroyedMesh = DestroyedMeshPath;
	// our art rig when the class's mesh is the mesh of one of our vehicle types: its chassis sits on the UE2 actor
	// origin (the rig places it MeshOffset from the collision box centre). A mod class with skins or a scale of its own
	// (a Manta with other team colours) is drawn with the UE2 mesh and its own look instead.
	if (!SkeletalMeshPath.IsEmpty() && ArenaArt::IsEnabled() && !Look.bOwn)
	{
		for (int32 T = 0; T < int32(EArenaONS_VehicleType::Num) && !bRig; ++T)
		{
			const ArenaArtVehicles::FVehicleArt* Art = ArenaArtVehicles::Find(EArenaONS_VehicleType(T));
			// (a turret that stands for itself is shown by the gun that its server names, and has no rig)
			if (!Art || !Art->Mesh || Art->Mode == EArenaONS_DriveMode::Stands || !SkeletalMeshPath.Equals(Art->Mesh, ESearchCase::IgnoreCase))
			{
				continue;
			}
			RigRoot = NewObject<USceneComponent>(this, TEXT("RigRoot"));
			RigRoot->SetupAttachment(Root);
			RigRoot->SetRelativeLocation(-Art->MeshOffset);
			RigRoot->RegisterComponent();
			bRig = Rig.Build(this, RigRoot, EArenaONS_VehicleType(T), ArenaTeam::None);
			if (!bRig)
			{
				RigRoot->DestroyComponent();
				RigRoot = nullptr;
			}
			else if (Rig.Chassis)
			{
				// the rig's wheels get our suspension (offsets per suspension point)
				for (const ArenaArtVehicles::FWheel& W : Art->Wheels)
				{
					FWheelState WS;
					WS.BoneIndex = W.Bone ? Rig.Chassis->GetBoneIndex(FName(W.Bone)) : INDEX_NONE;
					WS.Radius = Art->WheelRadius > 0.f ? Art->WheelRadius : 40.f;
					WS.Travel = FMath::Clamp(WS.Radius * 0.6f, 15.f, 60.f);
					WS.RigSuspension = W.SuspensionIndex;
					if (WS.BoneIndex != INDEX_NONE)
					{
						WheelStates.Add(WS);
					}
				}
			}
		}
	}
	if (!bRig)
	{
		if (USkeletalMesh* M = SkeletalMeshPath.IsEmpty() ? nullptr : ArenaArt::Load<USkeletalMesh>(SkeletalMeshPath))
		{
			Chassis = MakePoseable(this, Root, M, NAME_None);
			Chassis->SetRelativeScale3D(Look.Scale);
		}
		else if (RadiusUU >= 0.f) // (negative: DT_None, nothing drawn)
		{
			BaseMesh = NewObject<UStaticMeshComponent>(this, TEXT("BaseMesh"));
			BaseMesh->SetupAttachment(Root);
			BaseMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			BaseMesh->SetGenerateOverlapEvents(false);
			if (UStaticMesh* SM = StaticMeshPath.IsEmpty() ? nullptr : ArenaArt::Load<UStaticMesh>(StaticMeshPath))
			{
				BaseMesh->SetStaticMesh(SM);
				BaseMesh->SetRelativeScale3D(Look.Scale);
			}
			else
			{
				// no art: a box of the collision size
				BaseMesh->SetStaticMesh(ArenaAssets::Cube());
				const float R = FMath::Max(10.f, RadiusUU) * ArenaUE2World::Scale;
				const float H = FMath::Max(10.f, HeightUU) * ArenaUE2World::Scale;
				BaseMesh->SetRelativeScale3D(FVector(R * 2.f / 100.f, R * 2.f / 100.f, H * 2.f / 100.f));
				if (UMaterialInstanceDynamic* MID = ArenaAssets::MakeSurface(this, FLinearColor(0.4f, 0.4f, 0.4f), 0.5f, 0.3f))
				{
					BaseMesh->SetMaterial(0, MID);
				}
			}
			BaseMesh->RegisterComponent();
			ArenaHitBoxes::MeetShots(*BaseMesh);
		}
	}
	if (USceneComponent* const Body = bStands ? GetChassisComponent() : nullptr; Body && Body != Root)
	{
		Body->SetUsingAbsoluteRotation(true);
		TurnBody(GetActorRotation());
	}
	if (USkinnedMeshComponent* Body = Cast<USkinnedMeshComponent>(GetChassisComponent()))
	{
		ArenaHitBoxes::Attach(*Body, HitBoxes);
	}
	if (BlocksPlayers())
	{
		for (UPrimitiveComponent* const Part : GetShotParts())
		{
			ArenaHitBoxes::BlockPlayers(*Part);
		}
	}
	static TSet<FString> Logged;
	if (!Logged.Contains(Label))
	{
		Logged.Add(Label);
		UE_LOG(LogUE2Net, Log, TEXT("UE2NetWorld: vehicle %s: %s%s"), *Label, bRig ? TEXT("our art rig, ") : TEXT(""), SkeletalMeshPath.IsEmpty() ? *StaticMeshPath : *SkeletalMeshPath);
	}
}

void AUE2NetVehicle::SetWheels(const TArray<FNetWheel>& InWheels)
{
	if (bRig || !Chassis)
	{
		return;
	}
	WheelStates.Reset();
	for (const FNetWheel& W : InWheels)
	{
		FWheelState WS;
		WS.BoneIndex = W.Bone.IsNone() ? INDEX_NONE : Chassis->GetBoneIndex(W.Bone);
		WS.Radius = FMath::Max(10.f, W.RadiusUU * ArenaUE2World::Scale);
		WS.Travel = FMath::Clamp(WS.Radius * 0.6f, 15.f, 60.f);
		WS.SteerSign = W.SteerType == 1 ? 1 : (W.SteerType == 2 ? -1 : 0);
		if (WS.BoneIndex != INDEX_NONE)
		{
			WheelStates.Add(WS);
		}
	}
	UE_LOG(LogUE2Net, Log, TEXT("UE2NetWorld: vehicle %s: %d of %d wheels found on its mesh"), *Label, WheelStates.Num(), InWheels.Num());
}

void AUE2NetVehicle::UpdateSuspension(UPoseableMeshComponent* C, float DeltaSeconds)
{
	UWorld* World = GetWorld();
	if (!C || !World)
	{
		return;
	}
	const FTransform CT = C->GetComponentTransform();
	const FVector Up = C->GetUpVector();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(UE2NetVehicleWheel), false, this);
	for (FWheelState& W : WheelStates)
	{
		const FVector Center = CT.TransformPosition(UE2NetVehicleLocal::RefComponentSpace(C, W.BoneIndex).GetLocation());
		FHitResult Hit;
		float Target = -W.Travel * 0.5f; // in the air: hanging
		if (World->LineTraceSingleByChannel(Hit, Center + Up * W.Travel, Center - Up * (W.Travel + W.Radius), ECC_WorldStatic, Q))
		{
			Target = FMath::Clamp(float(FVector::DotProduct(Hit.ImpactPoint + Up * W.Radius - Center, Up)), -W.Travel, W.Travel);
		}
		W.Offset = FMath::FInterpTo(W.Offset, Target, DeltaSeconds, 15.f);
	}
}

void AUE2NetVehicle::ApplySkins(UMeshComponent* C, const UE2NetModWeapons::FLook& Look)
{
	if (!C)
	{
		return;
	}
	TArray<FString> Skins = Look.Skins;
	const FString& TeamSkin = (Team == 1 && !Look.BlueSkin.IsEmpty()) ? Look.BlueSkin : Look.RedSkin;
	if (!TeamSkin.IsEmpty())
	{
		if (Skins.Num() == 0)
		{
			Skins.Add(FString());
		}
		Skins[0] = TeamSkin;
	}
	const TArray<UMaterialInterface*> Materials = UE2NetModWeapons::LoadSkins(Skins);
	for (int32 i = 0; i < Materials.Num() && i < C->GetNumMaterials(); ++i)
	{
		if (Materials[i])
		{
			C->SetMaterial(i, Materials[i]);
		}
	}
}

void AUE2NetVehicle::SetTeam(int32 InTeam)
{
	if (InTeam == Team)
	{
		return;
	}
	Team = InTeam;
	if (bRig)
	{
		Rig.SetTeam(Team);
	}
	else
	{
		ApplySkins(Chassis ? static_cast<UMeshComponent*>(Chassis) : BaseMesh.Get(), ChassisLook);
	}
	for (TPair<int32, FGun>& P : Guns)
	{
		if (P.Value.RigGun == INDEX_NONE)
		{
			ApplySkins(P.Value.Comp.Get(), P.Value.Look);
		}
		for (int32 i = 0; i < P.Value.Extras.Num() && i < P.Value.ExtraDefs.Num(); ++i)
		{
			ApplyExtraSkins(P.Value.Extras[i].Get(), P.Value.ExtraDefs[i]);
		}
	}
}

void AUE2NetVehicle::TurnBody(const FRotator& Rotation)
{
	if (USceneComponent* const Body = bStands ? GetChassisComponent() : nullptr; Body && Body != Root)
	{
		Body->SetWorldRotation(Rotation);
	}
}

void AUE2NetVehicle::SetBodyHidden(bool bInHidden)
{
	if (bInHidden != bBodyHidden)
	{
		bBodyHidden = bInHidden;
		ShowBody();
	}
}

void AUE2NetVehicle::ShowBody()
{
	// the guns on its bones stay as they are (their own bHidden)
	const bool bShown = !bBodyHidden && !bHiddenFromInside;
	for (USceneComponent* C : TArray<USceneComponent*>{ RigRoot, Chassis, BaseMesh })
	{
		if (C && !bDestroyed)
		{
			C->SetVisibility(bShown, C == RigRoot);
		}
	}
}

void AUE2NetVehicle::SetSeenFromInside(int32 Seat, bool bHideBody, bool bHideDriver)
{
	const int32 Hides = bHideDriver ? Seat : 0;
	if (Hides != SeatHiddenFromInside)
	{
		const int32 Before = SeatHiddenFromInside;
		SeatHiddenFromInside = Hides;
		for (const int32 Key : { Before, Hides })
		{
			if (FSeat* S = Key ? Seats.Find(Key) : nullptr)
			{
				UpdateSeat(*S);
			}
		}
	}
	if (bHideBody != bHiddenFromInside)
	{
		bHiddenFromInside = bHideBody;
		ShowBody();
	}
}

void AUE2NetVehicle::SetWatched(bool bFromInside)
{
	WatchedFrame = GFrameCounter;
	Drive.bFromInside = bFromInside;
}

void AUE2NetVehicle::SetWeaponHidden(int32 Key, bool bInHidden)
{
	FGun* G = Guns.Find(Key);
	if (!G || G->bHidden == bInHidden)
	{
		return;
	}
	G->bHidden = bInHidden;
	if (UPoseableMeshComponent* C = G->Comp.Get(); C && !bDestroyed)
	{
		C->SetVisibility(!bInHidden, true); // (with what is attached to it)
	}
}

void AUE2NetVehicle::SetNetRigidBody(const FVector& LocationUU, const FQuat& Rotation, const FVector& VelocityUU)
{
	bRigidBody = true;
	NetRotation = Rotation;
	NetLocation = LocationUU * ArenaUE2World::Scale;
	NetVelocity = (VelocityUU * ArenaUE2World::Scale).GetClampedToMaxSize(12000.f);
	NetTime = GetWorld()->GetTimeSeconds();
	if (!bHasNet)
	{
		bHasNet = true;
		SetActorLocationAndRotation(NetLocation, NetRotation);
		LastYaw = GetActorRotation().Yaw;
	}
}

void AUE2NetVehicle::SetNetLocation(const FVector& LocationUU, const FVector& VelocityUU, const FRotator& Rotation, bool bTeleport)
{
	NetLocation = LocationUU * ArenaUE2World::Scale;
	NetVelocity = VelocityUU * ArenaUE2World::Scale;
	NetRotation = Rotation.Quaternion();
	NetTime = GetWorld()->GetTimeSeconds();
	if (!bHasNet || bTeleport)
	{
		bHasNet = true;
		SetActorLocationAndRotation(NetLocation, NetRotation);
		LastYaw = GetActorRotation().Yaw;
	}
	else if (!bRigidBody)
	{
		// (measured: Assault's turrets are turned from one of the server's updates to the next, without anything in between)
		SetActorRotation(NetRotation);
		if (NetVelocity.IsNearlyZero())
		{
			SetActorLocation(NetLocation);
		}
	}
}

void AUE2NetVehicle::SetNetFlight(const FVector* LocationUU, const FVector& VelocityUU, const FRotator& Rotation)
{
	NetRotation = Rotation.Quaternion();
	SetActorRotation(NetRotation);
	FlightWords.Add({ LocationUU ? *LocationUU : TOptional<FVector>(), VelocityUU });
}

void AUE2NetVehicle::SetOwnFlight(const FVector& LocationUU, const FVector& VelocityUU, const FRotator& Rotation)
{
	SetNetLocation(LocationUU, VelocityUU, Rotation, true);
	FlightWords.Reset();
	FlownIn = GFrameCounter;
}

USceneComponent* AUE2NetVehicle::GetChassisComponent() const
{
	if (bRig && Rig.Chassis)
	{
		return Rig.Chassis;
	}
	if (Chassis)
	{
		return Chassis;
	}
	return BaseMesh ? static_cast<USceneComponent*>(BaseMesh) : Root.Get();
}

UPoseableMeshComponent* AUE2NetVehicle::GetGunComponent(const FGun& G) const
{
	if (G.RigGun != INDEX_NONE)
	{
		return Rig.Guns.IsValidIndex(G.RigGun) ? Rig.Guns[G.RigGun].Get() : nullptr;
	}
	return G.Comp.Get();
}

void AUE2NetVehicle::SetWeapon(int32 Key, const FString& MeshPath, FName AttachBone, FName YawBone, FName PitchBone, FName FireBone, float FireOffsetUU,
	const UE2NetModWeapons::FLook& Look)
{
	using namespace UE2NetVehicleLocal;
	if (const FGun* Old = Guns.Find(Key); Old && (Old->Comp.IsValid() || Old->RigGun != INDEX_NONE))
	{
		return;
	}
	FGun G;
	G.FireBone = FireBone;
	G.FireOffset = FireOffsetUU * ArenaUE2World::Scale;
	G.Look = Look;
	// our rig's gun of the same mesh: aimed through the rig's driver / rear turret slot; a fixed rig gun (the rig has it
	// as decoration) is replaced by our own aimed copy
	if (bRig && Rig.Art)
	{
		for (int32 g = 0; g < Rig.Art->Guns.Num() && g < Rig.Guns.Num(); ++g)
		{
			const ArenaArtVehicles::FGun& RG = Rig.Art->Guns[g];
			if (RigGunsUsed.Contains(g) || !Rig.Guns[g] || RG.Mesh.IsEmpty() || !MeshPath.Equals(RG.Mesh, ESearchCase::IgnoreCase))
			{
				continue;
			}
			RigGunsUsed.Add(g);
			G.RigGun = g;
			G.YawBone = Rig.Guns[g]->GetBoneIndex(RG.YawBone.IsNone() ? YawBone : RG.YawBone);
			Guns.Add(Key, G);
			return;
		}
	}
	USkeletalMesh* M = MeshPath.IsEmpty() ? nullptr : ArenaArt::Load<USkeletalMesh>(MeshPath);
	if (!M)
	{
		Guns.Add(Key, G); // no art: the aim and flashes still work from the chassis
		return;
	}
	USceneComponent* Parent = bStands ? Root.Get() : GetChassisComponent();
	const USkinnedMeshComponent* ParentSkin = Cast<USkinnedMeshComponent>(Parent);
	const FName Socket = (ParentSkin && !AttachBone.IsNone() && ParentSkin->GetBoneIndex(AttachBone) != INDEX_NONE) ? AttachBone : NAME_None;
	UPoseableMeshComponent* C = MakePoseable(this, Parent, M, Socket);
	// UE2 attachments keep their own DrawScale (the chassis's scale moves the bone, not the gun's size)
	C->SetUsingAbsoluteScale(true);
	C->SetRelativeScale3D(Look.Scale);
	GunComps.Add(C);
	G.Comp = C;
	G.YawBone = YawBone.IsNone() ? INDEX_NONE : C->GetBoneIndex(YawBone);
	G.PitchBone = PitchBone.IsNone() ? INDEX_NONE : C->GetBoneIndex(PitchBone);
	Guns.Add(Key, G);
	ApplySkins(C, Look);
	if (bDestroyed)
	{
		C->SetVisibility(false);
	}
}

void AUE2NetVehicle::RemoveWeapon(int32 Key)
{
	FGun G;
	if (!Guns.RemoveAndCopyValue(Key, G))
	{
		return;
	}
	if (G.RigGun != INDEX_NONE)
	{
		RigGunsUsed.Remove(G.RigGun);
	}
	else if (UPoseableMeshComponent* C = G.Comp.Get())
	{
		GunComps.Remove(C);
		C->DestroyComponent();
	}
	for (const TWeakObjectPtr<UMeshComponent>& X : G.Extras)
	{
		if (X.IsValid())
		{
			X->DestroyComponent();
		}
	}
}

void AUE2NetVehicle::SetWeaponAttachments(int32 Key, const TArray<UE2NetModWeapons::FClientAttachment>& Attachments)
{
	FGun* G = Guns.Find(Key);
	UPoseableMeshComponent* Gun = G ? G->Comp.Get() : nullptr;
	if (!Gun || G->ExtraDefs.Num() > 0)
	{
		return;
	}
	for (const UE2NetModWeapons::FClientAttachment& A : Attachments)
	{
		UMeshComponent* C = nullptr;
		if (A.bSkeletal)
		{
			USkeletalMesh* M = ArenaArt::Load<USkeletalMesh>(A.Mesh);
			C = M ? UE2NetVehicleLocal::MakePoseable(this, Gun, M, Gun->GetBoneIndex(A.Bone) != INDEX_NONE ? A.Bone : NAME_None) : nullptr;
		}
		else if (UStaticMesh* M = ArenaArt::Load<UStaticMesh>(A.Mesh))
		{
			UStaticMeshComponent* S = NewObject<UStaticMeshComponent>(this);
			S->SetStaticMesh(M);
			S->SetupAttachment(Gun, Gun->GetBoneIndex(A.Bone) != INDEX_NONE ? A.Bone : NAME_None);
			S->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			S->SetGenerateOverlapEvents(false);
			S->RegisterComponent();
			C = S;
		}
		if (!C)
		{
			continue;
		}
		C->SetUsingAbsoluteScale(true);
		C->SetRelativeScale3D(A.Scale);
		C->SetRelativeLocationAndRotation(ArenaRuntimeSkeletal::GetAttachOffset(A.Offset, *Gun, !C->GetAttachSocketName().IsNone()), A.Rotation);
		C->SetVisibility(!G->bHidden && !bDestroyed);
		ApplyExtraSkins(C, A);
		G->Extras.Add(C);
		G->ExtraDefs.Add(A);
	}
}

USceneComponent* AUE2NetVehicle::GetWeaponComponent(int32 Key) const
{
	const FGun* G = Guns.Find(Key);
	return G ? GetGunComponent(*G) : nullptr;
}

bool AUE2NetVehicle::RemoveWeaponAttachment(int32 Key, const FString& Class)
{
	FGun* G = Guns.Find(Key);
	bool bRemoved = false;
	for (int32 i = G ? G->ExtraDefs.Num() - 1 : -1; i >= 0; --i)
	{
		if (G->ExtraDefs[i].UE2Class.Equals(Class, ESearchCase::IgnoreCase))
		{
			if (G->Extras.IsValidIndex(i) && G->Extras[i].IsValid())
			{
				G->Extras[i]->DestroyComponent();
			}
			if (G->Extras.IsValidIndex(i))
			{
				G->Extras.RemoveAt(i);
			}
			G->ExtraDefs.RemoveAt(i);
			bRemoved = true;
		}
	}
	return bRemoved;
}

void AUE2NetVehicle::ApplyExtraSkins(UMeshComponent* C, const UE2NetModWeapons::FClientAttachment& A)
{
	const TArray<FString>& TeamSkins = Team == 1 ? A.BlueSkins : A.RedSkins;
	const TArray<UMaterialInterface*> Materials = UE2NetModWeapons::LoadSkins((Team == 0 || Team == 1) && TeamSkins.Num() ? TeamSkins : A.Skins);
	for (int32 i = 0; C && i < Materials.Num() && i < C->GetNumMaterials(); ++i)
	{
		if (Materials[i])
		{
			C->SetMaterial(i, Materials[i]);
		}
	}
}

void AUE2NetVehicle::SetWeaponLimits(int32 Key, float PitchMin, float PitchMax, bool bLimitYaw, float YawMin, float YawMax, float TurnRate)
{
	if (FGun* G = Guns.Find(Key))
	{
		G->PitchMin = FMath::Min(PitchMin, PitchMax);
		G->PitchMax = FMath::Max(PitchMin, PitchMax);
		G->bLimitYaw = bLimitYaw;
		G->YawMin = YawMin;
		G->YawMax = YawMax;
		G->TurnRate = TurnRate;
	}
}

void AUE2NetVehicle::SetWeaponAim(int32 Key, const FVector& TargetUU)
{
	if (FGun* G = Guns.Find(Key))
	{
		G->Target = TargetUU * ArenaUE2World::Scale;
		G->bHasTarget = !TargetUU.IsNearlyZero();
		++NumAimUpdates;
	}
}

bool AUE2NetVehicle::GetMuzzle(int32 Key, FVector& Place, FVector& Way) const
{
	const FGun* const G = Guns.Find(Key);
	const UPoseableMeshComponent* const C = G ? GetGunComponent(*G) : nullptr;
	if (!C)
	{
		return false;
	}
	Place = !G->FireBone.IsNone() && C->DoesSocketExist(G->FireBone) ? C->GetSocketLocation(G->FireBone) : C->GetComponentLocation();
	Way = C->GetComponentTransform().TransformVectorNoScale(FRotator(G->Pitch, G->Yaw, 0.0).Vector());
	return true;
}

bool AUE2NetVehicle::AimAngles(const FGun& G, float& OutYaw, float& OutPitch) const
{
	const UPoseableMeshComponent* C = GetGunComponent(G);
	const USceneComponent* At = C ? static_cast<const USceneComponent*>(C) : GetChassisComponent();
	const FVector From = C && !G.FireBone.IsNone() && C->DoesSocketExist(G.FireBone) ? C->GetSocketLocation(G.FireBone) : At->GetComponentLocation();
	const FVector Way = At->GetComponentTransform().InverseTransformVectorNoScale(G.Target - From);
	if (Way.SizeSquared() < 1.f)
	{
		return false;
	}
	OutYaw = FMath::RadiansToDegrees(FMath::Atan2(Way.Y, Way.X));
	OutPitch = FMath::RadiansToDegrees(FMath::Atan2(Way.Z, FVector2D(Way.X, Way.Y).Size()));
	return true;
}

void AUE2NetVehicle::TurnGun(FGun& G, float DeltaSeconds) const
{
	// ONSWeapon.CurrentAim, which the engine turns towards CurrentHitLocation (measured with the guns of all stock vehicles): yaw and
	// pitch go there each on its own with RotationsPerSecond, and stop at their limits. Those of the pitch tilt with the vehicle
	float Yaw = 0.f, Pitch = 0.f;
	if (!G.bHasTarget || !AimAngles(G, Yaw, Pitch))
	{
		return;
	}
	const float FreeYaw = Yaw, FreePitch = Pitch;
	if (G.bLimitYaw)
	{
		Yaw = FMath::Clamp(Yaw, G.YawMin, G.YawMax);
	}
	const USceneComponent* At = GetGunComponent(G);
	const FVector Level = (At ? At : GetChassisComponent())->GetComponentQuat().RotateVector(FRotator(0.f, Yaw, 0.f).Vector());
	const float Tilt = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(float(Level.Z), -1.f, 1.f)));
	Pitch = FMath::Clamp(Pitch, G.PitchMin + Tilt, G.PitchMax + Tilt);
	G.bClamped = FMath::Abs(FRotator::NormalizeAxis(FreeYaw - Yaw)) > 1.f || FMath::Abs(FreePitch - Pitch) > 1.f;
	const float Step = G.TurnRate * DeltaSeconds;
	const float WayYaw = G.bLimitYaw ? Yaw - G.Yaw : FRotator::NormalizeAxis(Yaw - G.Yaw);
	G.Yaw = FRotator::NormalizeAxis(G.Yaw + FMath::Clamp(WayYaw, -Step, Step));
	G.Pitch += FMath::Clamp(Pitch - G.Pitch, -Step, Step);
	G.bSettled = FMath::Abs(WayYaw) < 3.f && FMath::Abs(Pitch - G.Pitch) < 3.f;
	G.bOnTarget = FMath::Abs(FRotator::NormalizeAxis(FreeYaw - G.Yaw)) < 0.02f && FMath::Abs(FreePitch - G.Pitch) < 0.02f;
}

bool AUE2NetVehicle::IsOnTarget(int32 Key) const
{
	const FGun* G = Guns.Find(Key);
	return G && G->bHasTarget && G->bOnTarget;
}

void AUE2NetVehicle::PoseGun(UPoseableMeshComponent* C, int32 YawBone, int32 PitchBone, float Yaw, float Pitch) const
{
	using namespace UE2NetVehicleLocal;
	if (!C || (YawBone == INDEX_NONE && PitchBone == INDEX_NONE))
	{
		return;
	}
	// ArenaArtVehicles' rig convention: yaw about the component's Z at the yaw bone, pitch on the pitch bone
	TMap<int32, FTransform> Posed;
	const FQuat YawQ = FRotator(0.f, YawBone != INDEX_NONE ? Yaw : 0.f, 0.f).Quaternion();
	FVector YawPivot = FVector::ZeroVector;
	if (YawBone != INDEX_NONE)
	{
		// one bone for both (the Manta's and Raptor's gun barrels): yaw and pitch on it
		FTransform CS = RefComponentSpace(C, YawBone);
		YawPivot = CS.GetLocation();
		CS.SetRotation((PitchBone == YawBone ? FRotator(Pitch, Yaw, 0.f).Quaternion() : YawQ) * CS.GetRotation());
		PoseBone(C, YawBone, CS, Posed);
	}
	if (PitchBone != INDEX_NONE && PitchBone != YawBone)
	{
		FTransform CS = RefComponentSpace(C, PitchBone);
		const FQuat Full = FRotator(Pitch, YawBone != INDEX_NONE ? Yaw : 0.f, 0.f).Quaternion();
		CS.SetRotation(Full * CS.GetRotation());
		CS.SetLocation(YawPivot + YawQ.RotateVector(CS.GetLocation() - YawPivot));
		PoseBone(C, PitchBone, CS, Posed);
	}
	if (Posed.Num() > 0)
	{
		C->MarkRefreshTransformDirty();
		C->RefreshBoneTransforms();
	}
}

FVector AUE2NetVehicle::GetMuzzle(const FGun& G, FVector& OutDir) const
{
	const UPoseableMeshComponent* C = GetGunComponent(G);
	const USceneComponent* At = C ? static_cast<const USceneComponent*>(C) : GetChassisComponent();
	FVector Loc = At ? At->GetComponentLocation() : GetActorLocation();
	if (C && !G.FireBone.IsNone() && C->GetBoneIndex(G.FireBone) != INDEX_NONE)
	{
		Loc = C->GetSocketLocation(G.FireBone);
	}
	OutDir = G.bHasTarget ? (G.Target - Loc).GetSafeNormal() : (At ? At->GetForwardVector() : GetActorForwardVector());
	if (OutDir.IsNearlyZero())
	{
		OutDir = GetActorForwardVector();
	}
	return Loc + OutDir * G.FireOffset;
}

void AUE2NetVehicle::WeaponFired(int32 Key, const FVector& HitUU, bool bInstantHit, bool bHasHit)
{
	using namespace UE2NetVehicleLocal;
	FGun* G = Guns.Find(Key);
	UWorld* World = GetWorld();
	if (!G || !World || bDestroyed)
	{
		return;
	}
	++NumFlashes;
	++G->Shots;
	FVector Dir;
	const FVector Muzzle = GetMuzzle(*G, Dir);
	const FLinearColor Color = TeamFlash(Team);
	ArenaFX::SpawnImpact(World, Muzzle, Dir, Color, bInstantHit ? 14.f : 34.f, bInstantHit ? TEXT("Muzzle.Minigun") : TEXT("Muzzle.Rocket"));
	if (bInstantHit && bHasHit)
	{
		const FVector Hit = HitUU * ArenaUE2World::Scale;
		ArenaFX::SpawnBeam(World, Muzzle, Hit, Color, 2.f, 0.07f, TEXT("Tracer.Bullet"));
		ArenaFX::SpawnImpact(World, Hit, (Muzzle - Hit).GetSafeNormal(), Color, 12.f, TEXT("Impact.Bullet"));
	}
}

void AUE2NetVehicle::WeaponHit(int32 Key, const FVector& HitUU)
{
	UWorld* World = GetWorld();
	const FGun* G = Guns.Find(Key);
	if (!World || !G || HitUU.IsNearlyZero())
	{
		return;
	}
	FVector Dir;
	const FVector Muzzle = GetMuzzle(*G, Dir);
	const FVector Hit = HitUU * ArenaUE2World::Scale;
	ArenaFX::SpawnImpact(World, Hit, (Muzzle - Hit).GetSafeNormal(), UE2NetVehicleLocal::TeamFlash(Team), 14.f, TEXT("Impact.Bullet"));
}

void AUE2NetVehicle::SetSeat(int32 Key, AUE2NetPawn* Pawn, bool bShow, const FVector& DrivePosUU, const FRotator& DriveRot, int32 WeaponKey)
{
	if (!Pawn)
	{
		FSeat Old;
		if (Seats.RemoveAndCopyValue(Key, Old) && Old.Body.IsValid())
		{
			Old.Body->SetVisibility(false);
			SeatBodies.Remove(Old.Body.Get());
			Old.Body->DestroyComponent();
		}
		return;
	}
	FSeat& S = Seats.FindOrAdd(Key);
	if (S.Pawn.Get() != Pawn)
	{
		S.ShownMesh.Reset();
	}
	S.Pawn = Pawn;
	S.bShow = bShow;
	S.Pos = DrivePosUU;
	S.Rot = DriveRot;
	S.WeaponKey = WeaponKey;
	UpdateSeat(S);
}

void AUE2NetVehicle::SetGunnerBone(int32 Key, FName Bone)
{
	if (FGun* const G = Guns.Find(Key))
	{
		G->GunnerBone = Bone;
	}
}

USceneComponent* AUE2NetVehicle::GetSeatParent(const FSeat& S, FName& OutBone) const
{
	const FGun* const G = S.WeaponKey ? Guns.Find(S.WeaponKey) : nullptr;
	UPoseableMeshComponent* const C = G ? GetGunComponent(*G) : nullptr;
	OutBone = C ? ArenaRuntimeSkeletal::FindBone(*C, G->GunnerBone) : FName();
	return C ? static_cast<USceneComponent*>(C) : Root.Get();
}

bool AUE2NetVehicle::GetSeatOf(const AUE2NetPawn& Pawn, FTransform& OutPlace, bool& bOutShown) const
{
	for (const TPair<int32, FSeat>& P : Seats)
	{
		const FSeat& S = P.Value;
		if (S.Pawn.Get() == &Pawn)
		{
			FName Bone;
			const USceneComponent* const Parent = GetSeatParent(S, Bone);
			const FTransform At = Bone.IsNone() ? Parent->GetComponentTransform() : Parent->GetSocketTransform(Bone);
			OutPlace = FTransform(At.GetRotation() * S.Rot.Quaternion(), At.TransformPosition(ArenaRuntimeSkeletal::GetAttachOffset(S.Pos, *Parent, !Bone.IsNone())));
			bOutShown = S.bShow;
			return true;
		}
	}
	return false;
}

void AUE2NetVehicle::UpdateSeat(FSeat& S)
{
	AUE2NetPawn* P = S.Pawn.Get();
	USkeletalMesh* BodyMesh = P && P->GetMesh() ? P->GetMesh()->GetSkeletalMeshAsset() : nullptr;
	const bool bInside = SeatHiddenFromInside && Seats.Find(SeatHiddenFromInside) == &S;
	const bool bVisible = S.bShow && P && !P->IsNetDead() && !bDestroyed && BodyMesh && !bInside;
	USkeletalMeshComponent* Body = S.Body.Get();
	if (!bVisible)
	{
		if (Body)
		{
			Body->SetVisibility(false);
		}
		return;
	}
	FName Bone;
	USceneComponent* const Parent = GetSeatParent(S, Bone);
	if (!Body)
	{
		Body = NewObject<USkeletalMeshComponent>(this);
		Body->SetUsingAbsoluteScale(true); // (guns are drawn smaller than they are made, who mans them isn't)
		Body->SetupAttachment(Parent, Bone);
		Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Body->SetGenerateOverlapEvents(false);
		Body->SetCanEverAffectNavigation(false);
		Body->RegisterComponent();
		SeatBodies.Add(Body);
		S.Body = Body;
	}
	else if (Body->GetAttachParent() != Parent || Body->GetAttachSocketName() != Bone)
	{
		Body->AttachToComponent(Parent, FAttachmentTransformRules::KeepRelativeTransform, Bone);
	}
	Body->SetRelativeLocationAndRotation(ArenaRuntimeSkeletal::GetAttachOffset(S.Pos, *Parent, !Bone.IsNone())
		+ Parent->GetSocketTransform(Bone).InverseTransformVector(UE2NetActorsLocal::RiderOffset), S.Rot);
	Body->SetRelativeScale3D(P->GetMesh()->GetComponentScale());
	if (S.ShownMesh.Get() != BodyMesh)
	{
		S.ShownMesh = BodyMesh;
		Body->SetSkeletalMeshAsset(BodyMesh);
		const USkeletalMeshComponent* Src = P->GetMesh();
		for (int32 i = 0; i < Src->GetNumMaterials(); ++i)
		{
			Body->SetMaterial(i, Src->GetMaterial(i));
		}
		UAnimSequence* const Seq = ArenaArtVehicles::FindDrivingAnim(*P);
		S.bNoPose = Seq == nullptr; // no animation at all for this model: not drawn (a reference pose would show)
		if (Seq)
		{
			Body->PlayAnimation(Seq, true);
		}
		++NumSeatsShown;
		UE_LOG(LogUE2Net, Log, TEXT("UE2NetWorld: %s seat: %s (%s) at %s (vehicle at %s), driving animation %s"), *Label, *BodyMesh->GetName(),
			P->GetPlayerState() ? *P->GetPlayerState()->GetPlayerName() : TEXT("?"), *Body->GetComponentLocation().ToCompactString(),
			*GetActorLocation().ToCompactString(), Seq ? *Seq->GetName() : TEXT("none"));
	}
	Body->SetVisibility(!S.bNoPose);
}

void AUE2NetVehicle::HideBody(bool bKeepBoxes)
{
	if (Humming.IsValid())
	{
		Humming->Destroy();
	}
	// (not what hangs on it: its smoke and fire, the blast)
	TArray<USceneComponent*> Parts = { RigRoot, Chassis, BaseMesh, Wreck };
	Parts.Append(GunComps);
	while (Parts.Num() > 0)
	{
		if (USceneComponent* Part = Parts.Pop(); Part && Part->GetOwner() == this)
		{
			Part->SetVisibility(false);
			Parts.Append(Part->GetAttachChildren());
		}
	}
	for (USkeletalMeshComponent* Body : SeatBodies)
	{
		if (Body)
		{
			Body->SetVisibility(false);
		}
	}
	for (UPrimitiveComponent* Part : GetShotParts())
	{
		if (!bKeepBoxes || Part == BaseMesh || Part == Wreck)
		{
			Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
	}
}

TArray<UPrimitiveComponent*, TInlineAllocator<4>> AUE2NetVehicle::GetShotParts() const
{
	TArray<UPrimitiveComponent*, TInlineAllocator<4>> Parts;
	Parts.Append(HitBoxes);
	Parts.Add(BaseMesh);
	Parts.Add(Wreck);
	Parts.RemoveAll([](const UPrimitiveComponent* Part) { return !Part; });
	return Parts;
}

bool AUE2NetVehicle::FindShot(const FVector& From, const FVector& To, const FVector& Extent, double& OutTime, FVector& OutNormal) const
{
	return ArenaHitBoxes::Find(GetShotParts(), From, To, Extent, OutTime, OutNormal);
}

bool AUE2NetVehicle::HoldsPlayer(const FVector& From, const FVector& To, const FVector& Half, double& OutWay, FVector& OutNormal) const
{
	const double Length = FVector::Dist(From, To);
	if (bByScript || bGone || Length <= 0.0 || FVector::DistSquared(GetActorLocation(), From) > FMath::Square(3000.0 + Length))
	{
		return false;
	}
	// (no nearer than that, which also counts for what lies behind the end: ArenaDamage::TraceBox)
	const double Gap = FMath::Min(4.0 * ArenaUE2World::Scale, Length * 0.1);
	if (!ArenaHitBoxes::Touch(GetShotParts(), From, To + (To - From) * (Gap / Length), Half, OutWay, OutNormal))
	{
		return false;
	}
	OutWay = FMath::Max(0.0, OutWay - Gap);
	return true;
}

bool AUE2NetVehicle::BlocksPlayers() const
{
	static const bool bNone = FParse::Param(FCommandLine::Get(), TEXT("UE2NetNoVehicleBlocks")); // test hook (A/B)
	return !bByScript && !bNone; // (else the actor of its script does: AUE2NetScriptVisual::SetBlocksPawns)
}

void AUE2NetVehicle::ShowWreck()
{
	if (bDestroyed)
	{
		return;
	}
	bDestroyed = true;
	Glows.Reset();
	// (what players and shots meet of a wreck are still the boxes of the vehicle, not the triangles of what is seen: measured)
	HideBody(true);
	// (still moved by its rigid body)
	UStaticMesh* WreckMesh = DestroyedMesh.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadStaticMeshByObjectPath(DestroyedMesh);
	if (!WreckMesh && bRig && Rig.Art && Rig.Art->Wreck)
	{
		WreckMesh = ArenaArt::Load<UStaticMesh>(Rig.Art->Wreck);
	}
	if (WreckMesh)
	{
		Wreck = NewObject<UStaticMeshComponent>(this, TEXT("Wreck"));
		Wreck->SetupAttachment(Root);
		Wreck->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Wreck->SetGenerateOverlapEvents(false);
		Wreck->SetStaticMesh(WreckMesh);
		Wreck->SetRelativeScale3D(ChassisLook.Scale);
		Wreck->RegisterComponent();
		if (HitBoxes.Num() == 0 && ArenaHitBoxes::MeetShots(*Wreck) && BlocksPlayers())
		{
			ArenaHitBoxes::BlockPlayers(*Wreck);
		}
		++NumWrecks;
	}
	SetHealth(0.f);
}

void AUE2NetVehicle::NetExplosion(bool bAll)
{
	if (bGone)
	{
		return;
	}
	bool bHides = true;
	if (UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this); !Effects || !Effects->Explode(*this, bAll, &bHides))
	{
		const FVector Loc = GetActorLocation();
		ArenaFX::SpawnExplosion(GetWorld(), Loc, FLinearColor(1.f, 0.45f, 0.1f), bAll ? 800.f : 550.f, TEXT("Explosion.Rocket"));
		ArenaFX::SpawnExplosion(GetWorld(), Loc + FVector(0.f, 0.f, 60.f), FLinearColor(1.f, 0.85f, 0.5f), 300.f, TEXT("Explosion.Grenade"));
		if (USoundBase* Sound = bRig && Rig.Art && Rig.Art->ExplodeSound ? ArenaArtVehicles::LoadSound(Rig.Art->ExplodeSound) : nullptr)
		{
			ArenaSounds::Play(GetWorld(), Sound, Loc, 1.5f, 200.f);
		}
		else
		{
			ArenaAssets::PlaySoundAt(this, TEXT("S_ExplosionBig"), Loc, 1.4f, 0.85f);
		}
	}
	// (ExplosionRadius of ONSVehicle)
	ArenaViewShake::ShakeViewersNear(GetWorld(), GetActorLocation(), 300.f * ArenaUE2World::Scale, 2.5f, ArenaViewShake::Blast());
	if (bAll)
	{
		bGone = true;
		// (a Leviathan stays in sight until its server takes it away)
		if (bHides)
		{
			bDestroyed = true;
			Glows.Reset();
			HideBody();
			SetHealth(1.f);
		}
	}
}

void AUE2NetVehicle::SetArms(bool bOut, float Share)
{
	constexpr double Seconds = 17.0 / 30.0;
	const TCHAR* const Now = bOut ? TEXT("RVArmExtend") : TEXT("RVArmRetract");
	const double Since = GetWorld()->GetTimeSeconds() - Share * Seconds;
	// (one that runs goes on by itself; what the server says of it comes late)
	if (!BodyAnim || FCString::Strcmp(BodyAnim, Now) != 0 || FMath::Abs(Since - BodyAnimSince) > Seconds)
	{
		BodyAnim = Now;
		BodyAnimSince = Since;
	}
}

void AUE2NetVehicle::LoseArm(int32 Side, bool bShow)
{
	if (bArmLost[Side])
	{
		return;
	}
	bArmLost[Side] = true;
	if (bShow && !bByScript)
	{
		// ONSRV.BladeBreakOff
		ArenaSounds::Play(GetWorld(), ArenaRuntimeContent::LoadSoundByObjectPath(ArenaSP::GetStockValue(UE2Class, TEXT("BladeBreakSound"))), GetActorLocation(), 2.f, 300.f);
		UArenaScriptEffects::SpawnAt(this, Side == 0 ? TEXT("Onslaught.ONSRVRightBladeBreakOffEffect") : TEXT("Onslaught.ONSRVLeftBladeBreakOffEffect"), GetActorLocation(), GetActorRotation(), this);
	}
}

void AUE2NetVehicle::SetHealth(float Share)
{
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(this);
	if (Effects && !(bDestroyed && !bGone && Share > 0.f)) // (a wreck burns on)
	{
		Effects->SetHealth(*this, Share);
	}
}

void AUE2NetVehicle::SetOverlay(int32 Key, const FString& Material, float Seconds)
{
	if (!bDestroyed)
	{
		Glows.FindOrAdd(Key).Set(Material, Seconds, true, GetWorld()->GetTimeSeconds());
	}
}

void AUE2NetVehicle::GetWeaponAim(int32 Key, FVector& OutDirection, FVector& OutTarget) const
{
	const FGun* Gun = Guns.Find(Key);
	const USceneComponent* Body = Gun ? GetGunComponent(*Gun) : nullptr;
	Body = Body ? Body : GetChassisComponent();
	OutDirection = Body->GetComponentQuat().RotateVector(Gun ? FRotator(Gun->Pitch, Gun->Yaw, 0.f).Vector() : FVector::ForwardVector);
	OutTarget = Gun && Gun->bHasTarget ? Gun->Target : Body->GetComponentLocation() + OutDirection * 10000.0 * ArenaUE2World::Scale;
}

void AUE2NetVehicle::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Humming.IsValid())
	{
		Humming->Destroy();
	}
	Super::EndPlay(EndPlayReason);
}

void AUE2NetVehicle::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bFlies && GFrameCounter > FlownIn + 1)
	{
		constexpr double S = ArenaUE2World::Scale;
		Sim.Place = GetActorLocation() / S;
		Sim.Velocity = NetVelocity / S;
		Sim.Physics = FUE2NetSimulatedPawn::PHYS_Flying;
		Sim.bGravity = false;
		Sim.Class = UE2Class;
		Sim.Move(*GetWorld(), DeltaSeconds, [](const FVector&, const FVector&, const FVector&, FUE2NetSimulatedPawn::FMet&) { return false; });
		for (const FFlightWord& Word : FlightWords)
		{
			Sim.Take(*GetWorld(), Word.Place.GetPtrOrNull(), &Word.Velocity, false);
		}
		FlightWords.Reset();
		NetVelocity = Sim.Velocity * S;
		SetActorLocation(Sim.Place * S);
	}
	else if (bHasNet && !bFlies && (bRigidBody || !NetVelocity.IsNearlyZero()))
	{
		// extrapolate the last state along its velocity (at most 0.3 s) and ease the shown transform towards it
		const float Age = float(FMath::Min(GetWorld()->GetTimeSeconds() - NetTime, 0.3));
		const FVector Target = NetLocation + NetVelocity * Age;
		const FVector Cur = GetActorLocation() + NetVelocity * DeltaSeconds;
		const FVector NewLoc = (Target - Cur).SizeSquared() > FMath::Square(500.f) ? Target : Cur + (Target - Cur) * FMath::Min(1.f, DeltaSeconds * 10.f);
		SetActorLocationAndRotation(NewLoc, bRigidBody ? FQuat::Slerp(GetActorQuat(), NetRotation, FMath::Min(1.f, DeltaSeconds * 10.f)) : GetActorQuat());
	}
	for (USceneComponent* C : TArray<USceneComponent*>{ Chassis, BaseMesh, Wreck })
	{
		UE2NetVehicleLocal::PlacePrePivot(C, ChassisLook.PrePivot);
	}
	for (const TPair<int32, FGun>& P : Guns)
	{
		if (P.Value.RigGun == INDEX_NONE)
		{
			UE2NetVehicleLocal::PlacePrePivot(P.Value.Comp.Get(), P.Value.Look.PrePivot);
		}
	}
	const float Dt = FMath::Max(DeltaSeconds, 1e-3f);
	const FRotator R = GetActorRotation();
	YawRate = FMath::FInterpTo(YawRate, FRotator::NormalizeAxis(R.Yaw - LastYaw) / Dt, DeltaSeconds, 8.f);
	LastYaw = R.Yaw;
	const float Forward = float(FVector::DotProduct(NetVelocity, GetActorForwardVector()));
	if (MaxSteering)
	{
		float TurnRate = 0.f;
		const float Most = MaxSteering(float(NetVelocity.Size() / ArenaUE2World::Scale), TurnRate);
		SteerDegrees = FMath::FInterpConstantTo(SteerDegrees, -NetSteering * Most, DeltaSeconds, TurnRate);
	}
	else
	{
		// steering from the turn the hull makes: tan(angle) = wheelbase * yaw rate / speed, a 3 m wheelbase
		const float TargetSteer = FMath::Abs(Forward) > 100.f
			? FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan(300.f * FMath::DegreesToRadians(YawRate) / Forward)), -30.f, 30.f) : 0.f;
		SteerDegrees = FMath::FInterpTo(SteerDegrees, TargetSteer, DeltaSeconds, 6.f);
	}
	const float SpinRadius = WheelStates.Num() > 0 ? WheelStates[0].Radius : 50.f;
	WheelSpin = FMath::Fmod(WheelSpin + Forward * DeltaSeconds / (SpinRadius * 2.f * PI) * 360.f, 360.f);
	if (!bDestroyed && WheelStates.Num() > 0)
	{
		UpdateSuspension(bRig ? Rig.Chassis.Get() : Chassis.Get(), DeltaSeconds);
	}
	if (!bRig && Chassis && !bDestroyed && WheelStates.Num() > 0)
	{
		// UE2 SVehicleWheel bones: roll about their Y axis, steer about Z, move with the suspension
		TMap<int32, FTransform> Posed;
		for (const FWheelState& W : WheelStates)
		{
			FTransform CS = UE2NetVehicleLocal::RefComponentSpace(Chassis, W.BoneIndex);
			const FQuat Delta = FRotator(0.f, SteerDegrees * W.SteerSign, 0.f).Quaternion() * FRotator(-WheelSpin, 0.f, 0.f).Quaternion();
			CS.SetRotation(Delta * CS.GetRotation());
			CS.AddToTranslation(FVector(0.f, 0.f, W.Offset));
			UE2NetVehicleLocal::PoseBone(Chassis, W.BoneIndex, CS, Posed);
		}
		Chassis->MarkRefreshTransformDirty();
		Chassis->RefreshBoneTransforms();
	}

	for (TPair<int32, FGun>& P : Guns)
	{
		FGun& G = P.Value;
		TurnGun(G, DeltaSeconds);
		if (UPoseableMeshComponent* C = GetGunComponent(G); C && G.RigGun == INDEX_NONE && !bDestroyed)
		{
			PoseGun(C, G.YawBone, G.PitchBone, G.Yaw, G.Pitch);
		}
	}

	// aim check (test evidence): once the turret has settled on a held aim point, the barrel bone's X axis should point
	// at it; logged per gun for the first checks, averaged in the world summary
	const double NowCheck = FPlatformTime::Seconds();
	if (NowCheck >= NextAimCheck && !bDestroyed)
	{
		NextAimCheck = NowCheck + 2.0;
		for (const TPair<int32, FGun>& P : Guns)
		{
			const FGun& G = P.Value;
			const UPoseableMeshComponent* C = GetGunComponent(G);
			const int32 Bone = G.PitchBone != INDEX_NONE ? G.PitchBone : G.YawBone;
			if (!G.bHasTarget || !C || Bone == INDEX_NONE || G.bClamped || !G.bSettled)
			{
				continue; // only aim points within the gun's limits, once the barrel has caught up
			}
			const FTransform BT = C->GetBoneTransform(Bone);
			const FVector ToTarget = (G.Target - BT.GetLocation()).GetSafeNormal();
			if (ToTarget.IsNearlyZero() || FVector::Dist(G.Target, BT.GetLocation()) < 300.f)
			{
				continue;
			}
			const float Err = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(float(FVector::DotProduct(BT.GetUnitAxis(EAxis::X), ToTarget)), -1.f, 1.f)));
			++NumAimChecks;
			SumAimError += Err;
			MaxAimError = FMath::Max(MaxAimError, Err);
			if (NumAimChecks <= 12)
			{
				UE_LOG(LogUE2Net, Log, TEXT("UE2NetWorld: aim check %s gun %s: barrel X axis %.1f deg off the aim point %.0f m away (yaw %.0f, pitch %.0f)"), *Label,
					*C->GetSkinnedAsset()->GetName(), Err, FVector::Dist(G.Target, BT.GetLocation()) / 100.f, G.Yaw, G.Pitch);
			}
		}
	}

	if (bRig && !bDestroyed)
	{
		FArenaVehicleArtPose Pose;
		Pose.SteerDegrees = SteerDegrees;
		Pose.WheelSpin = WheelSpin;
		for (const FWheelState& W : WheelStates)
		{
			if (W.RigSuspension >= 0)
			{
				if (Pose.WheelOffsets.Num() <= W.RigSuspension)
				{
					Pose.WheelOffsets.SetNumZeroed(W.RigSuspension + 1);
				}
				Pose.WheelOffsets[W.RigSuspension] = W.Offset;
			}
		}
		Pose.Thrust = int32(FMath::Sign(Drive.Thrust));
		Pose.ForwardSpeed = Forward;
		Pose.YawRate = YawRate;
		Pose.DeltaSeconds = DeltaSeconds;
		Pose.Anim = BodyAnim;
		Pose.AnimTime = float(GetWorld()->GetTimeSeconds() - BodyAnimSince);
		Pose.Lost = { bArmLost[0] ? FName(TEXT("CARRslider")) : FName(), bArmLost[1] ? FName(TEXT("CARLslider")) : FName() };
		for (const TPair<int32, FGun>& P : Guns)
		{
			if (P.Value.RigGun != INDEX_NONE)
			{
				Pose.Aims.SetNumZeroed(FMath::Max(Pose.Aims.Num(), P.Value.RigGun + 1));
				Pose.Aims[P.Value.RigGun] = FVector2D(P.Value.Yaw, P.Value.Pitch);
			}
		}
		Rig.UpdatePose(Pose);
	}
	for (TPair<int32, FSeat>& P : Seats)
	{
		UpdateSeat(P.Value);
	}
	for (auto It = Glows.CreateIterator(); It; ++It)
	{
		const FGun* Gun = Guns.Find(It.Key());
		It.Value().Show(Cast<UMeshComponent>(It.Key() == 0 ? GetChassisComponent() : Gun ? GetGunComponent(*Gun) : nullptr), GetWorld()->GetTimeSeconds());
		if (!It.Value().IsOn())
		{
			It.RemoveCurrent();
		}
	}
	if (!bDestroyed && (!Hum.Sound.IsEmpty() || Humming.IsValid()))
	{
		AArenaAmbientSound::FHum Now = Hum;
		Now.Pitch = FMath::Max(Now.Pitch, ArenaArtVehicles::GetEnginePitch(UE2Class, NetVelocity.Size()));
		AArenaAmbientSound::Play(Humming, *Root, Now);
	}
	Drive.bDriving = bDriving && !bDestroyed;
	Drive.bOurs = GFrameCounter - WatchedFrame <= 2;
	Drive.Steering = SteerDegrees;
	Drive.YawRate = YawRate;
	UArenaScriptEffects* Effects = bRunsItself ? nullptr : UArenaScriptEffects::Get(this);
	if (Effects)
	{
		Effects->Drive(*this, Drive);
	}
	const FUE2NetScriptHUD* Scripts = bRunsItself ? FUE2NetScriptHUD::Get() : nullptr;
	if (const TMap<FName, FQuat>* Turns = Effects ? Effects->GetTurns(*this) : Scripts ? Scripts->GetTurns(*this) : nullptr; Turns && !bDestroyed)
	{
		TurnBones(*Turns);
	}
}

void AUE2NetVehicle::TurnBones(const TMap<FName, FQuat>& Turns)
{
	UPoseableMeshComponent* Body = bRig ? Rig.Chassis.Get() : Chassis.Get();
	const USkinnedAsset* Asset = Body ? Body->GetSkinnedAsset() : nullptr;
	if (!Asset)
	{
		return;
	}
	for (const TPair<FName, FQuat>& Turn : Turns)
	{
		const USkeletalMeshSocket* Alias = Body->GetBoneIndex(Turn.Key) == INDEX_NONE ? Body->GetSocketByName(Turn.Key) : nullptr;
		const int32 Bone = Body->GetBoneIndex(Alias ? Alias->BoneName : Turn.Key);
		if (Body->BoneSpaceTransforms.IsValidIndex(Bone))
		{
			Body->BoneSpaceTransforms[Bone].SetRotation(Asset->GetRefSkeleton().GetRefBonePose()[Bone].GetRotation() * Turn.Value);
		}
	}
	Body->MarkRefreshTransformDirty();
	Body->RefreshBoneTransforms();
}
