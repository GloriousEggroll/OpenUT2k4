#include "ArenaWeaponEffects.h"
#include "OpenUT2k4.h"
#include "ArenaArtFX.h"
#include "ArenaBakedLight.h"
#include "ArenaCharacter.h"
#include "ArenaEmitters.h"
#include "ArenaFX.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaSPData.h"
#include "ArenaSounds.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponAnimInstance.h"
#include "ArenaWeaponHand.h"
#include "ArenaWeapons.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Net/UE2NetActors.h"
#include "Net/UE2NetModContent.h"
#include "Net/UE2NetModWeapons.h"
#include "Net/UE2NetScriptWeapon.h"
#include "UScript/ArenaUScript.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptCore.h"

#if OPENUT2K4_USCRIPT_ENABLED
#include "UScript/UScriptRuntime.h"
#endif

namespace ArenaWeaponEffectsLocal
{
	using namespace ArenaWeaponEffects;

	constexpr double S = ArenaUE2World::Scale;
	/** The bone of a player that carries the weapon. */
	const FName RightHand(TEXT("righthand"));

	/**
	 * Pawn.GetBoneCoords('righthand'), as far as script uses it: the Z axis points back along the gun and Y up. The gun itself hangs
	 * on that bone by other axes, which are those of our socket. (Measured: a player with a rocket launcher.)
	 */
	void GetHand(const AArenaCharacter& Pawn, FVector& Origin, FVector& Y, FVector& Z)
	{
		const FTransform Hand = Pawn.GetMesh()->GetSocketTransform(RightHand);
		Origin = Hand.GetLocation();
		Y = -Hand.GetUnitAxis(EAxis::Z);
		Z = Hand.GetUnitAxis(EAxis::X);
	}

	double Number(const FString& Class, const TCHAR* Prop, double Default = 0.0)
	{
		const FString Text = ArenaSP::GetStockValue(Class, Prop);
		return Text.IsEmpty() ? Default : FCString::Atod(*Text);
	}

	FVector Vector(const FString& Class, const TCHAR* Prop)
	{
		const FString Text = ArenaSP::GetStockValue(Class, Prop);
		return FVector(FCString::Atod(*ArenaSP::StructField(Text, TEXT("X"))), FCString::Atod(*ArenaSP::StructField(Text, TEXT("Y"))), FCString::Atod(*ArenaSP::StructField(Text, TEXT("Z"))));
	}

	/** A class reference ("Class'XEffects.ForceRing'", "XEffects.ForceRing", "None") as its path. */
	FString ClassRef(const FString& Text)
	{
		FString Path = Text.TrimStartAndEnd();
		int32 Quote;
		if (Path.FindChar(TEXT('\''), Quote))
		{
			Path = Path.Mid(Quote + 1).Replace(TEXT("'"), TEXT(""));
		}
		return Path == TEXT("None") ? FString() : Path;
	}

	FArenaUE2Light ReadLight(const FString& Class)
	{
		FArenaUE2Light Light;
		Light.Type = FArenaUE2Light::ParseType(ArenaSP::GetStockValue(Class, TEXT("LightType")));
		Light.Effect = FArenaUE2Light::ParseEffect(ArenaSP::GetStockValue(Class, TEXT("LightEffect")));
		Light.Hue = float(Number(Class, TEXT("LightHue")));
		Light.Saturation = float(Number(Class, TEXT("LightSaturation")));
		Light.Brightness = float(Number(Class, TEXT("LightBrightness")));
		Light.Radius = float(Number(Class, TEXT("LightRadius")));
		Light.Cone = float(Number(Class, TEXT("LightCone"), 128.0));
		Light.Period = float(Number(Class, TEXT("LightPeriod")));
		Light.Phase = float(Number(Class, TEXT("LightPhase")));
		return Light;
	}

#if OPENUT2K4_USCRIPT_ENABLED
	FUSClass* LoadClass(const FString& Path)
	{
		FUSClass* Class = !Path.IsEmpty() && ArenaUScript::EnsureRuntime() ? FUSRuntime::Get().FindClass(Path) : nullptr;
		return Class && Class->EnsureLoaded() ? Class : nullptr;
	}

	TArray<FName> ChainOf(const FUSClass* Class)
	{
		TArray<FName> Chain;
		for (; Class; Class = Class->GetSuperClass())
		{
			Chain.Add(Class->Name);
		}
		return Chain;
	}

	int32 Int32At(const TArray<uint8>& Code, int32 At)
	{
		int32 Value;
		FMemory::Memcpy(&Value, Code.GetData() + At, sizeof(Value));
		return Value;
	}

	/** What a function of a class calls. */
	TArray<FUSFunction*> CallsOf(FUSFunction& Function, FUSClass& Class)
	{
		TArray<FUSFunction*> Calls;
		USVM::ForEachCall(&Function, &Class, [&Calls](const USVM::FCallSite& Site)
		{
			if (Site.Function)
			{
				Calls.AddUnique(Site.Function);
			}
		}, [](FUSObject*) {});
		return Calls;
	}

	bool Contains(const TArray<FUSFunction*>& Calls, const TCHAR* Name)
	{
		const FName Wanted(Name);
		return Calls.ContainsByPredicate([Wanted](const FUSFunction* Call) { return Call->Name == Wanted; });
	}

	/** A function as a class has it, and that of the class it extends as long as they call it (Super). */
	void ForEachBody(FUSClass& Class, const TCHAR* Name, TFunctionRef<void(const TArray<uint8>& Code, const TArray<FUSFunction*>& Calls)> Do)
	{
		const FName Wanted(Name);
		TArray<const FUSFunction*> Seen;
		for (FUSFunction* Function = Class.FindFunction(Wanted); Function && !Seen.Contains(Function);)
		{
			Seen.Add(Function);
			const TArray<FUSFunction*> Calls = CallsOf(*Function, Class);
			Do(Function->Script, Calls);
			FUSFunction* const* Super = Calls.FindByPredicate([&](const FUSFunction* Call)
			{
				return Call->Name == Wanted && Call != Function && Call->GetOwnerClass() && Class.IsChildOf(Call->GetOwnerClass());
			});
			Function = Super ? *Super : nullptr;
		}
	}

	/** A name that is given to a function: a constant, or one of the object's. */
	FName NameAt(const TArray<uint8>& Code, int32 At, const FString& Class)
	{
		if (Code[At] == USToken::NameConst)
		{
			return FUSRuntime::Get().GetName(Int32At(Code, At + 1));
		}
		const FUSObject* Variable = Code[At] == USToken::InstanceVariable ? FUSRuntime::Get().ResolveRef(Int32At(Code, At + 1)) : nullptr;
		return Variable && Variable->Class && Variable->Class->Name == TEXT("NameProperty") ? FName(*ArenaSP::GetStockValue(Class, *Variable->GetName())) : FName();
	}

	/** A mod's class has a function of its own under that name. */
	bool HasOwnCode(const FUSClass& Class, const TCHAR* Name)
	{
		const FUSFunction* Function = Class.FindFunction(FName(Name));
		const FUSClass* Owner = Function ? Function->GetOwnerClass() : nullptr;
		return Owner && !UE2NetModWeapons::IsStockClass(Owner->GetPathName());
	}

	/** Reads what a fire mode does from its code: the calls are always written the same way, by name. */
	void ReadMode(FMode& Mode, const FString& Path)
	{
		FUSClass* Class = LoadClass(Path);
		if (!Class)
		{
			return;
		}
		FUSRuntime& Runtime = FUSRuntime::Get();
		Mode.Chain = ChainOf(Class);
		Mode.Flash = ClassRef(ArenaSP::GetStockValue(Path, TEXT("FlashEmitterClass")));
		Mode.Smoke = ClassRef(ArenaSP::GetStockValue(Path, TEXT("SmokeEmitterClass")));
		Mode.Beam = Mode.IsA(TEXT("ShockBeamFire")) || Mode.IsA(TEXT("LinkFire")) ? ClassRef(ArenaSP::GetStockValue(Path, TEXT("BeamEffectClass"))) : FString();
		Mode.SoundVolume = FCString::Atof(*ArenaSP::GetStockValue(Path, TEXT("TransientSoundVolume")));
		Mode.SoundRadius = FCString::Atof(*ArenaSP::GetStockValue(Path, TEXT("TransientSoundRadius")));
		if (Mode.IsA(TEXT("AssaultGrenade")))
		{
			Mode.SoundRadius = 512.f;
		}
		else if (Mode.IsA(TEXT("ClassicSniperFire")))
		{
			Mode.SoundRadius = ArenaSounds::DefaultRadius;
		}
		// (a shield hums as long as it is up)
		Mode.Sound = Mode.IsA(TEXT("ShieldAltFire")) ? FString() : ClassRef(ArenaSP::GetStockValue(Path, TEXT("FireSound")));
		Mode.LinkedSound = ClassRef(ArenaSP::GetStockValue(Path, TEXT("LinkedFireSound")));
		auto Hums = [&](const TCHAR* Sound, const TCHAR* Volume, int32 Num = 1)
		{
			for (int32 i = 0; i < Num; ++i)
			{
				Mode.Hums.Add(ClassRef(ArenaSP::GetStockValue(Path, Sound, i)));
			}
			Mode.HumVolume = uint8(FMath::Clamp(FCString::Atoi(*ArenaSP::GetStockValue(Path, Volume)), 0, 255));
		};
		if (Mode.IsA(TEXT("MinigunFire")))
		{
			Hums(TEXT("FiringSound"), TEXT("MinigunSoundVolume"));
			Mode.Winding = ClassRef(ArenaSP::GetStockValue(Path, TEXT("WindingSound")));
			Mode.WindUp = FCString::Atof(*ArenaSP::GetStockValue(Path, TEXT("WindUpTime")));
		}
		else if (Mode.IsA(TEXT("LinkFire")))
		{
			Hums(TEXT("BeamSounds"), TEXT("LinkVolume"), 4);
		}
		else if (Mode.IsA(TEXT("ShieldFire")))
		{
			Hums(TEXT("ChargingSound"), TEXT("ChargingSoundVolume"));
		}
		else if (Mode.IsA(TEXT("ShieldAltFire")))
		{
			Hums(TEXT("ChargingSound"), TEXT("ShieldSoundVolume"));
		}
		Mode.bCharges = Mode.IsA(TEXT("SniperFire"));
		Mode.bOnRelease = ArenaSP::GetStockValue(Path, TEXT("bFireOnRelease")).ToBool();
		Mode.bExclusive = !ArenaSP::GetStockValue(Path, TEXT("bModeExclusive")).Equals(TEXT("False"), ESearchCase::IgnoreCase);
		Mode.PreFireTime = FCString::Atof(*ArenaSP::GetStockValue(Path, TEXT("PreFireTime")));
		Mode.AmmoPerFire = FCString::Atoi(*ArenaSP::GetStockValue(Path, TEXT("AmmoPerFire")));
		Mode.Damage = ClassRef(ArenaSP::GetStockValue(Path, TEXT("DamageType")));
		Mode.HeadDamage = ClassRef(ArenaSP::GetStockValue(Path, TEXT("DamageTypeHeadShot")));

		// Weapon.AttachToBone(FlashEmitter, 'tip')
		ForEachBody(*Class, TEXT("InitEffects"), [&](const TArray<uint8>& Code, const TArray<FUSFunction*>& Calls)
		{
			Mode.bFirstModes |= Mode.Flash.IsEmpty() && Contains(Calls, TEXT("GetFireMode"));
			for (int32 i = 0; Contains(Calls, TEXT("AttachToBone")) && i + 10 <= Code.Num(); ++i)
			{
				if (Code[i] != USToken::InstanceVariable || (Code[i + 5] != USToken::NameConst && Code[i + 5] != USToken::InstanceVariable))
				{
					continue;
				}
				const FUSObject* What = Runtime.ResolveRef(Int32At(Code, i + 1));
				FName* Bone = !What ? nullptr : What->Name == TEXT("FlashEmitter") ? &Mode.FlashBone : What->Name == TEXT("SmokeEmitter") ? &Mode.SmokeBone : nullptr;
				if (Bone && Bone->IsNone())
				{
					*Bone = NameAt(Code, i + 5, Path);
				}
			}
		});

		// r.Roll = Rand(65536); Weapon.SetBoneRotation('Bone_Flash', r, 0, 1.f)
		ForEachBody(*Class, TEXT("FlashMuzzleFlash"), [&](const TArray<uint8>& Code, const TArray<FUSFunction*>& Calls)
		{
			if (!Mode.TurnBone.IsNone() || !Contains(Calls, TEXT("SetBoneRotation")))
			{
				return;
			}
			for (int32 i = 0; i + 10 <= Code.Num() && Mode.TurnBone.IsNone(); ++i)
			{
				if (Code[i] == USToken::NameConst && Code[i + 5] == USToken::LocalVariable)
				{
					Mode.TurnBone = NameAt(Code, i, Path);
				}
			}
			if (Contains(Calls, TEXT("Rand")))
			{
				return;
			}
			FRotator Turn = FRotator::ZeroRotator;
			for (int32 i = 0; i + 16 <= Code.Num(); ++i)
			{
				if (Code[i] != USToken::Let || Code[i + 1] != USToken::StructMember || Code[i + 6] != USToken::LocalVariable || Code[i + 11] != USToken::IntConst)
				{
					continue;
				}
				const FUSObject* Axis = Runtime.ResolveRef(Int32At(Code, i + 2));
				const double Degrees = Int32At(Code, i + 12) * 360.0 / 65536.0;
				if (Axis)
				{
					(Axis->Name == TEXT("Yaw") ? Turn.Yaw : Axis->Name == TEXT("Pitch") ? Turn.Pitch : Turn.Roll) = Degrees;
				}
			}
			Mode.Turn = Turn;
		});

		// FlashEmitter.SetRotation(Weapon.Rotation)
		ForEachBody(*Class, TEXT("DrawMuzzleFlash"), [&](const TArray<uint8>& Code, const TArray<FUSFunction*>& Calls)
		{
			Mode.bLikeGun |= Contains(Calls, TEXT("SetRotation"));
		});
	}

	/** Its Trigger is that of xEmitter, which pauses it or lets it go on. */
	bool HasOwnTrigger(const FString& Class)
	{
		const FUSClass* Script = LoadClass(Class);
		const FUSFunction* Trigger = Script ? Script->FindFunction(TEXT("Trigger")) : nullptr;
		return !Trigger || !Trigger->GetOwnerClass() || Trigger->GetOwnerClass()->Name != TEXT("xEmitter");
	}
#else
	bool HasOwnTrigger(const FString& Class) { return true; }
#endif

	/** A bone or tag of a gun under the name that scripts use; none if it has no such thing. */
	FName FindPlace(const USkeletalMeshComponent& Gun, FName Name)
	{
		return ArenaRuntimeSkeletal::FindBone(Gun, Name);
	}

	const TCHAR* LinkFlashSkin(int32 Links)
	{
		return Links > 0 ? TEXT("XEffectMat.Link.LinkMuzProjYellowFB") : TEXT("XEffectMat.Link.LinkMuzProjGreenFB");
	}

	APlayerController* FindViewer(const AArenaCharacter& Pawn)
	{
		for (FConstPlayerControllerIterator It = Pawn.GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			APlayerController* Player = It->Get();
			if (Player && Player->IsLocalController() && Player->GetViewTarget() == &Pawn)
			{
				return Player;
			}
		}
		return nullptr;
	}

	/** Where the player looks from who sees this pawn's gun in first person. */
	FVector GetEye(const AArenaCharacter& Pawn)
	{
		const APlayerController* Viewer = FindViewer(Pawn);
		return Viewer && Viewer->PlayerCameraManager ? Viewer->PlayerCameraManager->GetCameraLocation() : Pawn.Camera ? Pawn.Camera->GetComponentLocation() : Pawn.GetPawnViewLocation();
	}
}

// =================================================================================================
// Rules
// =================================================================================================

FString ArenaWeaponEffects::LinkBeamSkin(int32 Links, int32 Color)
{
	return FString::Printf(TEXT("XEffectMat.Link.link_muz_%s"), Color == 1 ? TEXT("red") : Color == 2 ? TEXT("blue") : Links > 0 ? TEXT("yellow") : TEXT("green"));
}

double ArenaWeaponEffects::LinkScale(int32 Links)
{
	static double Scales[6] = { -1.0 };
	if (Scales[0] < 0.0)
	{
		for (int32 i = 0; i < 6; ++i)
		{
			Scales[i] = FCString::Atod(*ArenaSP::GetStockValue(TEXT("XWeapons.LinkFire"), TEXT("LinkScale"), i));
		}
	}
	return Scales[FMath::Clamp(Links, 0, 5)];
}

const ArenaWeaponEffects::FHeldRules* ArenaWeaponEffects::FindHeldRules(const FString& AttachmentClass)
{
	static TMap<FString, TUniquePtr<FHeldRules>> Cache;
	const FString Key = AttachmentClass.ToLower();
	if (const TUniquePtr<FHeldRules>* Known = Cache.Find(Key))
	{
		return Known->Get();
	}
#if OPENUT2K4_USCRIPT_ENABLED
	using namespace ArenaWeaponEffectsLocal;
	if (FUSClass* Class = LoadClass(AttachmentClass))
	{
		FHeldRules& Rules = *Cache.Add(Key, MakeUnique<FHeldRules>());
		Rules.Class = AttachmentClass;
		Rules.Chain = ChainOf(Class);
		Rules.Light = ReadLight(AttachmentClass);
		ForEachBody(*Class, TEXT("ThirdPersonEffects"), [&Rules](const TArray<uint8>& Code, const TArray<FUSFunction*>& Calls)
		{
			Rules.bLit[0] |= Contains(Calls, TEXT("WeaponLight"));
		});
		// (these ask for the first mode; that of the shock rifle, which many mods extend, too)
		Rules.bLit[1] = Rules.bLit[0] && !Rules.IsA(TEXT("ShockAttachment")) && !Rules.IsA(TEXT("ClassicSniperAttachment"));
		Rules.bOwnCode = HasOwnCode(*Class, TEXT("ThirdPersonEffects"));
		const FUSObject* Its = Class->GetDefaultObject();
		Rules.bHeavy = USValues::Read<uint32>(Its, TEXT("bHeavy")) != 0;
		Rules.bRapid[0] = USValues::Read<uint32>(Its, TEXT("bRapidFire")) != 0;
		Rules.bRapid[1] = USValues::Read<uint32>(Its, TEXT("bAltRapidFire")) != 0;
		return &Rules;
	}
#endif
	return nullptr;
}

FString ArenaWeaponEffects::FindDamageType(const FString& ProjectileClass)
{
	static TMap<FString, FString> Cache;
	const FString* Known = Cache.Find(ProjectileClass);
	return Known ? *Known : Cache.Add(ProjectileClass, ProjectileClass.IsEmpty() ? FString()
		: ArenaWeaponEffectsLocal::ClassRef(ArenaSP::GetStockValue(ProjectileClass, TEXT("MyDamageType"))));
}

const ArenaWeaponEffects::FRules* ArenaWeaponEffects::FindRules(const FString& WeaponClass)
{
	static TMap<FString, TUniquePtr<FRules>> Cache;
	const FString Key = WeaponClass.ToLower();
	if (const TUniquePtr<FRules>* Known = Cache.Find(Key))
	{
		return Known->Get();
	}
#if OPENUT2K4_USCRIPT_ENABLED
	using namespace ArenaWeaponEffectsLocal;
	if (FUSClass* Class = LoadClass(WeaponClass))
	{
		FRules& Rules = *Cache.Add(Key, MakeUnique<FRules>());
		Rules.Class = WeaponClass;
		Rules.Chain = ChainOf(Class);
		Rules.Offset = Vector(WeaponClass, TEXT("EffectOffset"));
		Rules.bOwnStart = HasOwnCode(*Class, TEXT("GetEffectStart"));
		// (without an offset of its own for small weapons, the place on the gun stays the same)
		Rules.SmallOffset = Vector(WeaponClass, TEXT("SmallEffectOffset"));
		if (Rules.SmallOffset.IsZero())
		{
			Rules.SmallOffset = Rules.Offset + Vector(WeaponClass, TEXT("PlayerViewOffset")) - Vector(WeaponClass, TEXT("SmallViewOffset"));
		}
		Rules.Light = ReadLight(WeaponClass);
		FArenaUE2ActorDesc Desc;
		Rules.Energy = ArenaUE2Effects::GetAnyClassDesc(WeaponClass, Desc) ? Desc.Props.Color(TEXT("EffectColor"), FColor::Black) : FColor::Black;
		Rules.Attachment = ClassRef(ArenaSP::GetStockValue(WeaponClass, TEXT("AttachmentClass")));
		Rules.SelectSound = ClassRef(ArenaSP::GetStockValue(WeaponClass, TEXT("SelectSound")));
		Rules.MinReload = FCString::Atof(*ArenaSP::GetStockValue(WeaponClass, TEXT("MinReloadPct")));
		ForEachBody(*Class, TEXT("OutOfAmmo"), [&](const TArray<uint8>&, const TArray<FUSFunction*>& Calls) { Rules.bChangesWhenEmpty |= Contains(Calls, TEXT("DoAutoSwitch")); });
		for (int32 Mode = 0; Mode < 2; ++Mode)
		{
			ReadMode(Rules.Modes[Mode], ClassRef(ArenaSP::GetStockValue(WeaponClass, TEXT("FireModeClass"), Mode)));
		}
		UE_LOG(LogOpenUT2k4, Log, TEXT("WeaponEffects: %s"), *Rules.Describe());
		return &Rules;
	}
#endif
	return nullptr;
}

const ArenaWeaponEffects::FRules* ArenaWeaponEffects::FindRules(const AArenaWeapon& Weapon)
{
	if (Weapon.IsA<AWeap_UE2Script>())
	{
		return nullptr; // (its script does it all)
	}
	const FString& Mod = Weapon.GetNetStandIn().UE2Class;
	const FRules* Rules = Mod.IsEmpty() ? nullptr : FindRules(Mod);
	const FString Stock = Rules ? FString() : ArenaWeaponHand::UE2WeaponClass(Weapon.GetClass());
	return Rules || Stock.IsEmpty() ? Rules : FindRules(Stock);
}

FString ArenaWeaponEffects::FRules::Describe() const
{
	FString Out = FString::Printf(TEXT("%s effects at %s (small %s), light %d hue %.0f sat %.0f b %.0f r %.0f, held %s"), *Class, *Offset.ToCompactString(), *SmallOffset.ToCompactString(),
		int32(Light.Type), Light.Hue, Light.Saturation, Light.Brightness, Light.Radius, *Attachment);
	for (int32 i = 0; i < 2; ++i)
	{
		const FMode& M = Modes[i];
		Out += FString::Printf(TEXT("; mode %d %s:"), i, M.Chain.Num() > 0 ? *M.Chain[0].ToString() : TEXT("-"));
		if (!M.Flash.IsEmpty() || M.bFirstModes)
		{
			Out += FString::Printf(TEXT(" flash %s"), M.bFirstModes ? TEXT("of mode 0") : *M.Flash);
			Out += !M.FlashBone.IsNone() ? FString::Printf(TEXT(" on %s"), *M.FlashBone.ToString()) : M.bLikeGun ? TEXT(" like the gun") : TEXT("");
		}
		if (!M.TurnBone.IsNone())
		{
			Out += FString::Printf(TEXT(" turns %s %s"), *M.TurnBone.ToString(), M.Turn ? *M.Turn->ToCompactString() : TEXT("by chance"));
		}
		if (!M.Beam.IsEmpty())
		{
			Out += FString::Printf(TEXT(" beam %s"), *M.Beam);
		}
		if (!M.Smoke.IsEmpty())
		{
			Out += FString::Printf(TEXT(" smoke %s%s%s"), *M.Smoke, M.SmokeBone.IsNone() ? TEXT("") : TEXT(" on "), M.SmokeBone.IsNone() ? TEXT("") : *M.SmokeBone.ToString());
		}
	}
	return Out;
}

// =================================================================================================
// Shots
// =================================================================================================

bool ArenaWeaponEffects::Fire(AArenaWeapon& Weapon, uint8 Mode)
{
	AArenaCharacter* Pawn = Weapon.GetArenaOwner();
	const FRules* Rules = Pawn && Mode < 2 && ArenaUE2Effects::IsAvailable() ? FindRules(Weapon) : nullptr;
	if (!Rules)
	{
		return false;
	}
	if (!Pawn->IsViewedInFirstPerson())
	{
		if (UArenaHeldEffects* Held = UArenaHeldEffects::Of(Pawn))
		{
			Held->Fire(Rules->Attachment, Mode, Weapon.GetLinkCount());
		}
		return true;
	}
	UArenaViewEffects* View = Weapon.GetViewEffects();
	if (!View)
	{
		return false;
	}
	View->Fire(Mode);
	const FHeldRules* Held = FindHeldRules(Rules->Attachment);
	if (Held && Held->bLit[Mode])
	{
		StartLight(Rules->Light, *Weapon.GetViewMesh());
	}
	if (Held && !Held->bOwnCode && Held->IsA(TEXT("ClassicSniperAttachment")))
	{
		// (in the world, so that it is seen with the scope too)
		const FVector Smoke = Pawn->GetPawnViewLocation() + Pawn->GetViewRotation().Vector() * Pawn->GetCapsuleComponent()->GetScaledCapsuleRadius();
		const double Up = ArenaWeaponEffectsLocal::Number(Held->Class, TEXT("SmokeOffsetZ")) * ArenaUE2World::Scale;
		ArenaUE2Effects::SpawnEmitter(Weapon.GetWorld(), TEXT("UTClassic.ClassicSniperSmoke"), Smoke + FVector::UpVector * Up, FRotator::ZeroRotator);
	}
	return true;
}

bool ArenaWeaponEffects::Trace(const AArenaWeapon& Weapon, uint8 Mode, const FVector& End)
{
	AArenaCharacter* Pawn = Weapon.GetArenaOwner();
	const FRules* Rules = Pawn && Mode < 2 && ArenaUE2Effects::IsAvailable() ? FindRules(Weapon) : nullptr;
	if (!Rules || !Rules->Modes[Mode].Beam.IsEmpty())
	{
		return false;
	}
	const FHeldRules* Held = FindHeldRules(Rules->Attachment);
	if (!Held || !Held->IsA(TEXT("MinigunAttachment")))
	{
		return true;
	}
	if (!Pawn->IsViewedInFirstPerson())
	{
		if (UArenaHeldEffects* Effects = UArenaHeldEffects::Of(Pawn))
		{
			Effects->Tracer(Rules->Attachment, Mode, End);
		}
	}
	else if (UArenaViewEffects* View = Weapon.GetViewEffects())
	{
		View->Tracers.Shoot(Weapon.GetWorld(), Rules->Attachment, Mode, View->GetEffectStart(), End);
	}
	return true;
}

bool ArenaWeaponEffects::Bolt(UWorld* World, const FString& Class, const FVector& From, const FVector& To, const FRotator& Rotation)
{
	AArenaEmitter* E = ArenaUE2Effects::IsAvailable() ? ArenaUE2Effects::SpawnEmitter(World, Class, From, Rotation) : nullptr;
	if (!E)
	{
		return false;
	}
	E->SetEnd(To);
	if (!Class.Contains(TEXT("Child")))
	{
		// (the sound of its impact, which plays where the bolt is: at the gun)
		ArenaArtFX::PlayEffectSound(World, TEXT("Impact.Lightning"), From);
	}
	return true;
}

FVector ArenaWeaponEffects::GetBoltStart(const AArenaWeapon& Weapon)
{
	const AArenaCharacter* Pawn = Weapon.GetArenaOwner();
	const UArenaViewEffects* View = Weapon.GetViewEffects();
	if (View && Pawn && Pawn->IsViewedInFirstPerson())
	{
		return View->GetBoltStart();
	}
	FVector Start = Weapon.GetEffectStart();
	if (Pawn && !Pawn->IsViewedInFirstPerson())
	{
		GetHeldBoltStart(*Pawn, Start);
	}
	return Start;
}

bool ArenaWeaponEffects::GetHeldBoltStart(const AArenaCharacter& Pawn, FVector& Start)
{
	const USkeletalMeshComponent* Gun = Pawn.GetThirdPersonWeapon();
	if (!Gun || !Gun->IsVisible() || !Gun->WasRecentlyRendered(0.1f))
	{
		return false;
	}
	const FTransform At = Gun->GetComponentTransform();
	Start = At.GetLocation() + At.TransformVectorNoScale(FVector(-40.0, 0.0, -10.0) * ArenaUE2World::Scale);
	return true;
}

void ArenaWeaponEffects::StartLight(const FArenaUE2Light& Light, USceneComponent& On)
{
	UWorld* World = On.GetWorld();
	if (Light.Type == FArenaUE2Light::EType::None || Light.Brightness <= 0.f || !World)
	{
		return;
	}
	constexpr float Seconds = 0.15f;
	static const FName Slot(TEXT("Muzzle"));
	if (UArenaBakedLightSubsystem::IsActive(World))
	{
		FArenaUE2Light Shot = Light;
		Shot.Life = Seconds;
		UArenaBakedLightSubsystem::Get(World)->AddLight(Shot, On.GetComponentLocation(), &On, Slot);
		return;
	}
	// a level without baked light: a lamp of ours in the same colour
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.ObjectFlags |= RF_Transient;
	if (AArenaFXActor* Lamp = World->SpawnActor<AArenaFXActor>(AArenaFXActor::StaticClass(), On.GetComponentLocation(), FRotator::ZeroRotator, Params))
	{
		Lamp->AttachToComponent(&On, FAttachmentTransformRules::KeepWorldTransform);
		const float Share = FMath::Min(Light.Brightness / 255.f, 1.f);
		Lamp->InitFX(nullptr, FLinearColor(UArenaBakedLightSubsystem::HueColor(Light.Hue, Light.Saturation)), Seconds, FVector::OneVector, FVector::OneVector, 0.f, 2500.f * Share,
			float(25.0 * (Light.Radius + 1.0) * ArenaUE2World::Scale * 1.4));
	}
}

void ArenaWeaponEffects::Preload()
{
	using namespace ArenaWeaponEffectsLocal;
	if (!ArenaUE2Effects::IsAvailable())
	{
		return;
	}
	const double Start = FPlatformTime::Seconds();
	FArenaUE2ActorDesc Desc;
	for (const TSubclassOf<AArenaWeapon>& Weapon : ArenaWeaponList::AllWeapons())
	{
		const FString Class = ArenaWeaponHand::UE2WeaponClass(Weapon);
		const FRules* Rules = Class.IsEmpty() ? nullptr : FindRules(Class);
		if (!Rules)
		{
			continue;
		}
		FindHeldRules(Rules->Attachment);
		for (const FMode& Mode : Rules->Modes)
		{
			ArenaUE2Effects::GetAnyClassDesc(Mode.Flash, Desc);
			ArenaUE2Effects::GetAnyClassDesc(Mode.Smoke, Desc);
		}
	}
	for (const TCHAR* Effect : { TEXT("XEffects.ShieldCharge"), TEXT("XEffects.LightningCharge"), TEXT("XEffects.LightningCharge3rd"), TEXT("XEffects.ShellSpewer"),
		TEXT("XEffects.AssaultMuzFlash3rd"), TEXT("XEffects.FlakMuzFlash3rd"), TEXT("XEffects.RocketMuzFlash3rd"), TEXT("XEffects.ShockProjMuzFlash3rd"),
		TEXT("XEffects.LinkMuzFlashProj3rd"), TEXT("XEffects.NewMinigunMFlash"), TEXT("XEffects.NewTracer"), TEXT("XEffects.ForceRing"),
		TEXT("XWeapons.NewLightningBolt"), TEXT("XEffects.ChildLightningBolt"), TEXT("XEffects.ChildBlueSparks"), TEXT("UTClassic.ClassicSniperSmoke") })
	{
		ArenaUE2Effects::GetClassDesc(Effect, Desc);
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("WeaponEffects: rules of the stock weapons read in %.2f s"), FPlatformTime::Seconds() - Start);
}

// =================================================================================================
// FArenaGunEmitter
// =================================================================================================

void FArenaGunEmitter::SetClass(const FString& InClass, const FArenaUE2ActorDesc& Desc)
{
	Class = InClass;
	Offset = Desc.Props.Vec(TEXT("RelativeLocation"));
	Own = Desc.Props.Rot(TEXT("RelativeRotation"));
	PerShot = FMath::Max(1, int32(Desc.Props.Num(TEXT("mNumPerFlash"), 1.0)));
	Trigger = !Desc.IsA(TEXT("xEmitter")) ? ETrigger::Emitters : Desc.IsA(TEXT("ForceRing")) || Desc.IsA(TEXT("ForceRingA")) ? ETrigger::Ring : Desc.IsA(TEXT("MuzzleSmoke")) ? ETrigger::Smoke
		: ArenaWeaponEffectsLocal::HasOwnTrigger(InClass) ? ETrigger::Particles : ETrigger::Pause;
	RingRate = Desc.IsA(TEXT("ForceRing")) ? 24.0 : 16.0;
	bPaused = Desc.Props.Bool(TEXT("mRegenPause"));
}

FTransform FArenaGunEmitter::PlaceOn(const USkeletalMeshComponent& Gun) const
{
	const FTransform Bone = Gun.GetSocketTransform(Carrier);
	// the bone's axes as they are seen: a gun in the left hand is mirrored, which no rotation alone can say
	const FQuat Axes = FRotationMatrix::MakeFromXZ(Bone.TransformVector(FVector::ForwardVector), Bone.TransformVector(FVector::UpVector)).ToQuat();
	const FQuat Turned = Axes * Turn.Quaternion().Inverse(); // (SetBoneRotation: the bone's old axes are what the rotation says)
	return FTransform(Turned * Own.Quaternion(), Bone.GetLocation() + Turned.RotateVector(ArenaRuntimeSkeletal::GetAttachOffset(Offset, Gun, true) * Gun.GetComponentScale().GetAbsMax()));
}

void FArenaGunEmitter::TurnBone(const USkeletalMeshComponent& Gun, FName Bone, const TOptional<FRotator>& To)
{
	const FName Turned = ArenaWeaponEffectsLocal::FindPlace(Gun, Bone);
	if (!Turned.IsNone() && !Carrier.IsNone() && Gun.GetSocketBoneName(Carrier) == Gun.GetSocketBoneName(Turned))
	{
		Turn = To.Get(FRotator(0.0, 0.0, FMath::FRand() * 360.0));
	}
}

void FArenaGunEmitter::Fire(double Now)
{
	switch (Trigger)
	{
	case ETrigger::Particles: ForEach([this](AArenaEmitter& E) { E.Burst(PerShot); }); break;
	case ETrigger::Ring: RingEnd = Now + 0.2; SetRate(RingRate); break;
	case ETrigger::Smoke: SetRate(30.0); break;
	case ETrigger::Pause: bPaused = !bPaused; ForEach([this](AArenaEmitter& E) { E.SetPaused(bPaused); }); break;
	case ETrigger::Emitters: ForEach([](AArenaEmitter& E) { E.Trigger(nullptr, nullptr); }); break;
	}
}

void FArenaGunEmitter::Advance(double Now, double DeltaSeconds)
{
	if (Trigger == ETrigger::Ring && RingEnd >= 0.0 && Now >= RingEnd)
	{
		RingEnd = -1.0;
		SetRate(0.0);
	}
	else if (Trigger == ETrigger::Smoke && Rate > 0.0)
	{
		SetRate(Rate > 1.0 ? Rate * FMath::Max(0.0, 1.0 - DeltaSeconds) : 0.0);
	}
}

void FArenaGunEmitter::SetRate(double PerSecond)
{
	Rate = PerSecond;
	ForEach([PerSecond](AArenaEmitter& E) { E.SetRate(PerSecond); });
}

void FArenaGunEmitter::Destroy()
{
	ForEach([](AArenaEmitter& E) { E.Destroy(); });
	Emitter = Twin = InWorld = nullptr;
}

void FArenaTracers::Shoot(UWorld* World, const FString& Attachment, uint8 Mode, const FVector& Start, const FVector& End)
{
	using namespace ArenaWeaponEffectsLocal;
	const double Now = World->GetTimeSeconds();
	if (Now <= Last + Number(Attachment, Mode == 0 ? TEXT("mTracerIntervalPrimary") : TEXT("mTracerIntervalSecondary")))
	{
		return;
	}
	Last = Now;
	const FString Class = ClassRef(ArenaSP::GetStockValue(Attachment, TEXT("mTracerClass")));
	FArenaUE2ActorDesc Desc;
	if (!Emitter.IsValid() && ArenaUE2Effects::GetAnyClassDesc(Class, Desc))
	{
		Emitter = ArenaUE2Effects::SpawnEmitter(World, Class, Start, FRotator::ZeroRotator, 0.f);
	}
	// one that flies at mTracerSpeed and is gone mTracerPullback before the place that was hit
	AArenaEmitter* E = Emitter.Get();
	FArenaParticleParams* Params = E ? E->GetEmitterParams(0) : nullptr;
	const double Speed = Number(Attachment, TEXT("mTracerSpeed"), 10000.0) * S;
	const double Way = FVector::Dist(Start, End) - Number(Attachment, TEXT("mTracerPullback")) * S;
	if (Params && Speed > 0.0 && Way > Number(Attachment, TEXT("mTracerMinDistance")) * S)
	{
		Params->StartVelocityMin = Params->StartVelocityMax = (End - Start).GetSafeNormal() * Speed;
		Params->LifetimeRange = FVector2D(Way / Speed);
		E->SetActorLocation(Start);
		E->SpawnParticles(1);
	}
}

void FArenaTracers::Destroy()
{
	if (AArenaEmitter* E = Emitter.Get())
	{
		E->Destroy();
	}
}

// =================================================================================================
// First person
// =================================================================================================

UArenaViewEffects::UArenaViewEffects()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	// (the camera is moved right before this group)
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

void UArenaViewEffects::OnRegister()
{
	Super::OnRegister();
	Rules = ArenaUE2Effects::IsAvailable() ? ArenaWeaponEffects::FindRules(*GetWeapon()) : nullptr;
}

AArenaWeapon* UArenaViewEffects::GetWeapon() const
{
	return CastChecked<AArenaWeapon>(GetOwner());
}

FVector UArenaViewEffects::GetEffectStart() const
{
	using namespace ArenaWeaponEffectsLocal;
	const AArenaWeapon& Weapon = *GetWeapon();
	const AArenaCharacter* Pawn = Weapon.GetArenaOwner();
	const USkeletalMeshComponent* Gun = Weapon.GetViewMesh();
	if (!Pawn || !Gun || !Rules)
	{
		return Weapon.GetActorLocation();
	}
	const float Hand = Weapon.GetHand();
	const ArenaWeaponHand::FClassic* Classic = Weapon.GetClassic();
	const bool bSmall = ArenaWeaponHand::UseSmallWeapons(Pawn->GetController());
	FVector Offset = !bSmall ? Rules->Offset : Classic ? Rules->Offset + Classic->View.Offset - Classic->View.SmallOffset : Rules->SmallOffset;
	Offset.Y *= FMath::Clamp(Hand, -1.f, 1.f);
	if (Hand > 1.f)
	{
		// Weapon.WeaponCentered
		if (!Rules->IsA(TEXT("ShieldGun")))
		{
			return Pawn->GetPlace();
		}
		Offset.Y = 0.0;
	}
	else if (Rules->bOwnStart)
	{
		for (const ArenaWeaponEffects::FMode& Mode : Rules->Modes)
		{
			const FName Carrier = FindPlace(*Gun, Mode.FlashBone);
			if (!Carrier.IsNone())
			{
				return Gun->GetSocketLocation(Carrier);
			}
		}
	}
	else if (Rules->IsA(TEXT("ShockRifle")))
	{
		static const FName Tip(TEXT("tip"));
		const FTransform Place = Gun->GetSocketTransform(Tip);
		return Place.GetLocation() - Place.TransformVector(FVector::ForwardVector).GetSafeNormal() * 15.0 * S;
	}
	else if (Rules->IsA(TEXT("LinkGun")))
	{
		Offset += Hand == 0.f ? FVector(0.0, 3.0, Classic ? -10.0 : -14.0) : FVector(0.0, 0.0, Classic ? 0.0 : -10.0);
	}
	return Weapon.ViewRoot->GetComponentTransform().TransformPosition(Gun->GetRelativeLocation() + Offset * S);
}

FVector UArenaViewEffects::GetBoltStart() const
{
	const AArenaWeapon& Weapon = *GetWeapon();
	const AArenaCharacter* Pawn = Weapon.GetArenaOwner();
	const float Hand = Weapon.GetHand();
	const bool bFromBody = Hand > 1.f || Weapon.GetZoomFOV() > 0.f;
	if (!Pawn || !Rules || (!bFromBody && Hand != 0.f))
	{
		return GetEffectStart();
	}
	const bool bSmall = ArenaWeaponHand::UseSmallWeapons(Pawn->GetController());
	const FVector& Offset = bSmall ? Rules->SmallOffset : Rules->Offset;
	const FVector Way = bFromBody ? FVector(0.0, 0.0, Offset.Z) : FVector(Offset.X, 0.0, bSmall ? 0.0 : -0.5 * Offset.Z);
	return Pawn->GetPlace() + Pawn->GetViewRotation().RotateVector(Way * ArenaUE2World::Scale);
}

double UArenaViewEffects::GetDepth(const FVector& Place) const
{
	// Canvas.DrawActor draws a flash that no bone carries before the gun, which covers it then
	const AArenaWeapon& Weapon = *GetWeapon();
	return FMath::Max(1.0, 1.1 * Weapon.GetViewReach() / FMath::Max(FVector::Dist(ArenaWeaponEffectsLocal::GetEye(*Weapon.GetArenaOwner()), Place), 1.0));
}

AArenaEmitter* UArenaViewEffects::Spawn(const FString& Class, bool bInView, const AArenaEmitter* Like, float MaxLife, TOptional<float> DrawScale)
{
	AArenaWeapon& Weapon = *GetWeapon();
	AArenaEmitter* E = ArenaUE2Effects::SpawnEmitter(GetWorld(), Class, GetEffectStart(), Weapon.GetViewMesh()->GetComponentRotation(), MaxLife, FString(), DrawScale);
	if (E)
	{
		E->SetOwner(&Weapon);
		E->SetOnGun(bInView);
		E->ForEachComponent<UPrimitiveComponent>(false, [](UPrimitiveComponent* Comp) { Comp->SetOnlyOwnerSee(true); });
		E->AddTickPrerequisiteComponent(this);
		if (Like)
		{
			E->RunLike(*Like);
		}
	}
	return E;
}

void UArenaViewEffects::MakeItem(FItem& Item, const FString& Class, FName Bone, bool bLikeGun)
{
	FArenaUE2ActorDesc Desc;
	if (!ArenaUE2Effects::GetAnyClassDesc(Class, Desc))
	{
		return;
	}
	Item.SetClass(Class, Desc);
	Item.Carrier = ArenaWeaponEffectsLocal::FindPlace(*GetWeapon()->GetViewMesh(), Bone);
	const bool bHidden = Desc.Props.Bool(TEXT("bHidden"));
	if (bHidden && !Item.Carrier.IsNone())
	{
		return; // (what a gun carries is drawn with it unless it is hidden)
	}
	Item.bLikeGun = bLikeGun;
	Item.Stand = GetWeapon()->GetViewMesh()->GetComponentRotation();
	Item.Turning = Desc.Props.Str(TEXT("Physics")) == TEXT("PHYS_Rotating") ? Desc.Props.Rot(TEXT("RotationRate")) : FRotator::ZeroRotator;
	Item.Emitter = Spawn(Class, true);
	// (nobody owns it: it is the weapon that draws one that is bOnlyOwnerSee, not the world)
	if (Item.Emitter.IsValid() && Item.Carrier.IsNone() && !bHidden && !Desc.Props.Bool(TEXT("bOnlyOwnerSee")))
	{
		Item.InWorld = Spawn(Class, false, Item.Emitter.Get());
	}
}

void UArenaViewEffects::Make()
{
	AArenaWeapon& Weapon = *GetWeapon();
	bMade = true;
	if (!Rules)
	{
		return;
	}
	for (int32 i = 0; i < 2; ++i)
	{
		const ArenaWeaponEffects::FMode& Mode = Rules->Modes[i];
		MakeItem(Flash[i], Mode.Flash, Mode.FlashBone, Mode.bLikeGun);
		MakeItem(Smoke[i], Mode.Smoke, Mode.SmokeBone, false);
	}
	if (AArenaEmitter* E = Rules->Modes[1].bFirstModes && Flash[0].Carrier.IsNone() ? Flash[0].Emitter.Get() : nullptr)
	{
		E->SetTimesDrawn(2); // (the bio rifle's: each mode draws the one it has, also when it is the same; what the gun carries is drawn with it)
	}
	if (Rules->Modes[0].IsA(TEXT("ShieldFire")))
	{
		MakeItem(Charge, TEXT("XEffects.ShieldCharge"), NAME_None, false);
	}
	else if (Rules->IsA(TEXT("SniperRifle")))
	{
		MakeItem(Charge, TEXT("XEffects.LightningCharge"), TEXT("tip"), false);
	}
	Charge.ForEach([](AArenaEmitter& E) { E.SetPaused(true); });
	// Weapon.RenderOverlays: each mode draws its smoke and its flash (WeaponFire.DrawMuzzleFlash, ShieldFire's the charge before
	// that) unless the gun carries them, then comes the gun with all it carries
	int32 Number = 5;
	for (const FItem* Item : { &Charge, &Smoke[0], &Flash[0], &Smoke[1], &Flash[1] })
	{
		if (AArenaEmitter* E = Item->Carrier.IsNone() ? Item->Emitter.Get() : nullptr)
		{
			E->SetBeforeGun(Number);
		}
		--Number;
	}
	if (Rules->IsA(TEXT("Minigun")))
	{
		MakeItem(Shells, TEXT("XEffects.ShellSpewer"), TEXT("shell"), false);
	}
	if (Rules->Modes[1].IsA(TEXT("ShieldAltFire")))
	{
		Shield.Make(Weapon, TEXT("XWeapons.ShieldEffect"));
		if (Shield.Mesh)
		{
			Shield.Mesh->SetOnlyOwnerSee(true);
			ArenaUE2World::SetFirstPerson(*Shield.Mesh);
			Shield.Mesh->SetTranslucentSortPriority(ArenaUE2World::DrawFirstPerson - 1); // (ShieldAltFire.DrawMuzzleFlash: before the gun)
		}
	}
	// (that of the shells does not matter: they are small and fall)
	Reach = 0.0;
	const FVector Eye = ArenaWeaponEffectsLocal::GetEye(*Weapon.GetArenaOwner());
	for (const FItem* Item : { &Flash[0], &Flash[1], &Smoke[0], &Smoke[1], &Charge })
	{
		if (const AArenaEmitter* E = Item->Emitter.Get())
		{
			const FVector Place = Item->Carrier.IsNone() ? GetEffectStart() : Item->PlaceOn(*Weapon.GetViewMesh()).GetLocation();
			Reach = FMath::Max(Reach, (FVector::Dist(Eye, Place) + E->GetReach()) * (Item->Carrier.IsNone() ? GetDepth(Place) : 1.0));
		}
	}
}

void UArenaViewEffects::Fire(uint8 Mode)
{
	AArenaWeapon& Weapon = *GetWeapon();
	if (Mode > 1 || !Weapon.GetViewMesh() || !Weapon.GetArenaOwner())
	{
		return;
	}
	if (!bMade)
	{
		Make();
	}
	if (!Rules)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	const ArenaWeaponEffects::FMode& Rule = Rules->Modes[Mode];
	const AWeap_Carbine* Rifles = Cast<AWeap_Carbine>(&Weapon);
	if (Rule.IsA(TEXT("AssaultGrenade")) && Rifles && Rifles->IsDualMode() && !Weapon.NetState.bValid)
	{
		// AssaultGrenade.DoFireEffect: the two take turns; a client does not know (it does not run there)
		bSecondThrew = !bSecondThrew;
	}
	if (Rule.IsA(TEXT("LinkAltFire")))
	{
		Flash[Mode].ForEach([&Weapon](AArenaEmitter& E) { E.SetSkin(ArenaWeaponEffectsLocal::LinkFlashSkin(Weapon.GetLinkCount())); });
	}
	else if (Rule.IsA(TEXT("LinkFire")))
	{
		const FString Skin = ArenaWeaponEffects::LinkBeamSkin(Weapon.GetLinkCount(), Weapon.GetLinkTeam() + 1);
		Flash[Mode].ForEach([&Skin](AArenaEmitter& E) { E.SetSkin(Skin); });
	}
	if (!Rule.TurnBone.IsNone())
	{
		// (with everything that it carries)
		const FRotator& Turn = Turns.Add(Rule.TurnBone, Rule.Turn.Get(FRotator(0.0, 0.0, FMath::FRand() * 360.0)));
		ForEachItem([&](FItem& Item) { Item.TurnBone(*Weapon.GetViewMesh(), Rule.TurnBone, Turn); });
	}
	Flash[Rule.bFirstModes ? 0 : Mode].Fire(Now);
	Smoke[Mode].Fire(Now);
}

void UArenaViewEffects::AnimationStarts(bool bLastEnded)
{
	if (bLastEnded && bMade && Rules)
	{
		FollowAnimation(true);
	}
	Followed = -1.f;
}

void UArenaViewEffects::FollowAnimation(bool bToEnd)
{
	auto* Player = Cast<UArenaWeaponAnimInstance>(GetWeapon()->GetViewMesh()->GetSingleNodeInstance());
	const auto* Sequence = Player ? Cast<UArenaRuntimeAnimSequence>(Player->GetCurrentAsset()) : nullptr;
	if (!Sequence || Sequence->UE2Notifies.IsEmpty() || (!bToEnd && Player->IsTweening()))
	{
		return;
	}
	const auto Pass = [this, Sequence](float From, float To)
	{
		for (const FArenaAnimNotify& Its : Sequence->UE2Notifies)
		{
			if (Its.Time > From && Its.Time <= To)
			{
				Notify(Its);
			}
		}
	};
	const float Now = bToEnd ? Sequence->GetPlayLength() : Player->GetCurrentTime();
	if (Now < Followed)
	{
		Pass(Followed, TNumericLimits<float>::Max()); // (a loop has begun again)
		Followed = -1.f;
	}
	Pass(Followed, Now);
	Followed = Now;
}

void UArenaViewEffects::Notify(const FArenaAnimNotify& Its)
{
	const FArenaUE2Props& P = Its.Props;
	const USkeletalMeshComponent& Gun = *GetWeapon()->GetViewMesh();
	if (Its.Class == TEXT("AnimNotify_Effect"))
	{
		FArenaUE2ActorDesc Desc;
		FItem Item;
		const FString Class = P.Str(TEXT("EffectClass"));
		if (!GetWeapon()->GetArenaOwner()->IsViewedInFirstPerson() || !ArenaUE2Effects::GetAnyClassDesc(Class, Desc))
		{
			return;
		}
		Item.SetClass(Class, Desc);
		Item.Carrier = ArenaWeaponEffectsLocal::FindPlace(Gun, P.Name(TEXT("Bone")));
		Item.Offset = P.Vec(TEXT("OffsetLocation"));
		Item.Own = P.Rot(TEXT("OffsetRotation"));
		Item.Tag = P.Name(TEXT("Tag"));
		for (const TPair<FName, FRotator>& Turn : Turns)
		{
			Item.TurnBone(Gun, Turn.Key, Turn.Value);
		}
		const FTransform Place = Item.PlaceOn(Gun);
		const float DrawScale = float(P.Num(TEXT("DrawScale"), 1.0));
		constexpr float MaxLife = 60.f;
		if (!P.Bool(TEXT("Attach")) || Item.Carrier.IsNone())
		{
			// it stays where it started, in the world
			ArenaUE2Effects::SpawnEmitter(GetWorld(), Class, Place.GetLocation(), Place.Rotator(), MaxLife, FString(), DrawScale);
		}
		else if (!Desc.Props.Bool(TEXT("bHidden")))
		{
			Item.Emitter = Spawn(Class, true, nullptr, MaxLife, DrawScale);
			if (const AArenaEmitter* E = Item.Emitter.Get())
			{
				Reach = FMath::Max(Reach, FVector::Dist(ArenaWeaponEffectsLocal::GetEye(*GetWeapon()->GetArenaOwner()), Place.GetLocation()) + E->GetReach());
				Brought.Add(Item);
			}
		}
	}
	else if (Its.Class == TEXT("AnimNotify_DestroyEffect"))
	{
		for (const FItem& Item : Brought)
		{
			AArenaEmitter* E = Item.Tag == P.Name(TEXT("DestroyTag")) ? Item.Emitter.Get() : nullptr;
			if (E && P.Bool(TEXT("bExpireParticles"), true))
			{
				E->Kill();
			}
			else if (E)
			{
				E->Destroy();
			}
		}
	}
	else if (Its.Class == TEXT("AnimNotify_Sound"))
	{
		if (USoundBase* Sound = ArenaRuntimeContent::LoadSoundByObjectPath(P.Str(TEXT("Sound"))))
		{
			ArenaSounds::PlayOfAnimation(GetWorld(), Sound, GetWeapon()->GetArenaOwner()->GetPawnViewLocation(), float(P.Num(TEXT("Volume"), 1.0)), float(P.Num(TEXT("Radius"))));
		}
	}
}

void UArenaViewEffects::HitShield()
{
	Shield.Hit(GetWorld()->GetTimeSeconds());
}

void UArenaViewEffects::Place(FItem& Item, bool bWithGun, bool bInWorld, EGuns Guns)
{
	AArenaEmitter* E = Item.Emitter.Get();
	if (!E)
	{
		return;
	}
	const AArenaWeapon& Weapon = *GetWeapon();
	const AArenaCharacter& Pawn = *Weapon.GetArenaOwner();
	const AWeap_Carbine* Rifles = Cast<AWeap_Carbine>(&Weapon);
	const USkeletalMeshComponent* Gun = Weapon.GetViewMesh();
	const USkeletalMeshComponent* Second = Rifles && Rifles->IsDualMode() ? Rifles->GetOffhandViewMesh() : nullptr;
	const auto Show = [](AArenaEmitter& Shown, const FTransform& At, bool bShow)
	{
		Shown.SetActorLocationAndRotation(At.GetLocation(), At.GetRotation());
		Shown.SetActorHiddenInGame(!bShow);
	};
	if (!Item.Carrier.IsNone())
	{
		if (Second && Guns == EGuns::Both && !Item.Twin.IsValid())
		{
			Item.Twin = Spawn(Item.Class, true, E);
		}
		const USkeletalMeshComponent& First = Second && Guns == EGuns::Second ? *Second : *Gun;
		E->SetCarrier(&First);
		Show(*E, Item.PlaceOn(First), bWithGun);
		if (AArenaEmitter* Twin = Item.Twin.Get())
		{
			Twin->SetCarrier(Second ? Second : Gun);
			Show(*Twin, Item.PlaceOn(Second ? *Second : *Gun), bWithGun && Second);
		}
		return;
	}
	const FVector Location = GetEffectStart();
	const FQuat Rotation = !Item.bLikeGun ? Item.Stand.Quaternion() : Weapon.GetHand() > 1.f ? Pawn.GetViewRotation().Quaternion() : Gun->GetComponentQuat();
	E->SetDepth(ArenaWeaponEffectsLocal::GetEye(Pawn), GetDepth(Location));
	Show(*E, FTransform(Rotation, Location), bWithGun);
	if (AArenaEmitter* World = Item.InWorld.Get())
	{
		Show(*World, FTransform(Rotation, Location), bInWorld);
	}
}

bool UArenaViewEffects::UpdateShieldCharge()
{
	// ShieldFire.Timer, every 0.15 s (AutoFireTestFreq) while the button is held
	const AArenaWeapon& Weapon = *GetWeapon();
	const bool bHeld = Weapon.IsEquipped() && (Weapon.IsFiring(0) || Weapon.IsNetFireHeld(0));
	const double Held = bHeld ? GetWorld()->GetTimeSeconds() - Weapon.GetHoldStart(0) : 0.0;
	const double Scale = FMath::Min(FMath::FloorToDouble(Held / 0.15) * 0.15, double(Weapon.FireModes[0].MaxChargeTime));
	Charge.ForEach([Scale](AArenaEmitter& E)
	{
		E.SetPaused(Scale <= 0.0);
		FArenaParticleParams* Params = Scale > 0.0 ? E.GetEmitterParams(0) : nullptr;
		if (Params && Params->Old)
		{
			Params->Old->Rate = FVector2D(Scale * 10.0 + 20.0);
			Params->Old->Speed = FVector2D(Scale * -15.0 * ArenaUE2World::Scale);
			Params->LifetimeRange = FVector2D(FMath::Max(Scale / 30.0, 0.2));
		}
	});
	return Held > 0.0;
}

void UArenaViewEffects::PlaceShield(bool bSeen)
{
	const AArenaWeapon& Weapon = *GetWeapon();
	if (!bSeen || !Weapon.IsShieldUp())
	{
		Shield.Hide();
		return;
	}
	const FVector Location = GetEffectStart();
	const FVector Eye = ArenaWeaponEffectsLocal::GetEye(*Weapon.GetArenaOwner());
	const double Depth = GetDepth(Location);
	Shield.Show(Eye + (Location - Eye) * Depth, Weapon.GetArenaOwner()->GetViewRotation(), Depth);
}

void UArenaViewEffects::ShowEnergy() const
{
	// its glass is empty right after a shot, and half as strong as what is in it when the rifle is ready again
	const AArenaWeapon& Weapon = *GetWeapon();
	double Missing = 0.0;
	for (uint8 Mode = 0; Mode < 2; ++Mode)
	{
		const double Rate = FMath::Max(0.01, double(Weapon.FireModes[Mode].RefireTime * Weapon.GetRefireScale(Mode)));
		Missing = FMath::Max(Missing, (Weapon.LastShotTime[Mode] + Rate - GetWorld()->GetTimeSeconds()) / Rate);
	}
	FColor Color = Rules->Energy;
	if (Rules->IsA(TEXT("SuperShockRifle")))
	{
		Color = Weapon.GetArenaOwner()->GetTeam() == 1 ? FColor::Blue : FColor::Red;
	}
	ArenaRuntimeContent::SetConstantColor(*Weapon.GetViewMesh(), TEXT("UT2004Weapons.Shaders.ShockControl"),
		FLinearColor(Color.R / 255.f, Color.G / 255.f, Color.B / 255.f, FMath::FloorToFloat(float(128.0 * FMath::Clamp(1.0 - Missing, 0.0, 1.0))) / 255.f));
}

void UArenaViewEffects::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	AArenaWeapon& Weapon = *GetWeapon();
	const AArenaCharacter* Pawn = Weapon.GetArenaOwner();
	const USkeletalMeshComponent* Gun = Weapon.GetViewMesh();
	const bool bFirstPerson = Pawn && Gun && Pawn->IsViewedInFirstPerson();
	// Weapon.RenderOverlays draws the flashes right before the gun, and none of them when it does not draw the gun
	const bool bGun = bFirstPerson && Gun->IsVisible();
	if (!bMade)
	{
		if (!bGun)
		{
			return;
		}
		Make();
	}
	if (!Rules || !Pawn || !Gun)
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	// (ShieldGun.RenderOverlays: its effects also when the gun is not shown at all)
	const bool bHidden = bFirstPerson && Weapon.IsEquipped() && Weapon.GetHand() > 1.f;
	const bool bWithGun = bGun || (bHidden && Rules->IsA(TEXT("ShieldGun")));
	const bool bInWorld = bGun || bHidden;
	for (FItem* Item : { &Flash[0], &Flash[1], &Smoke[0], &Smoke[1] })
	{
		Item->Advance(Now, DeltaTime);
	}
	FollowAnimation();
	Brought.RemoveAll([](const FItem& Item) { return !Item.Emitter.IsValid(); });
	ForEachItem([DeltaTime](FItem& Item) { Item.Stand += Item.Turning * DeltaTime; });
	for (FItem& Item : Brought)
	{
		Place(Item, bWithGun, false);
	}
	Place(Flash[0], bWithGun, bInWorld, EGuns::Both);
	Place(Flash[1], bWithGun, bInWorld, bSecondThrew ? EGuns::Second : EGuns::First);
	Place(Smoke[0], bWithGun, bInWorld);
	Place(Smoke[1], bWithGun, bInWorld);
	if (bGun && Rules->IsA(TEXT("ShockRifle")))
	{
		ShowEnergy();
	}
	if (Rules->Modes[0].IsA(TEXT("ShieldFire")))
	{
		const bool bCharging = UpdateShieldCharge();
		Place(Charge, bWithGun && bCharging, bInWorld);
	}
	else if (Charge.Emitter.IsValid())
	{
		// SniperRifle.TickEffects
		const bool bReady = Weapon.IsReadyToFire(0) && Weapon.Ammo > 0;
		Charge.ForEach([bReady](AArenaEmitter& E) { E.SetPaused(!bReady); });
		Place(Charge, bWithGun, false);
	}
	if (const AWeap_RotaryGun* Minigun = Cast<AWeap_RotaryGun>(&Weapon))
	{
		// MinigunFire.FireLoop: Gun.SpawnShells(RoundsPerRotation * BarrelRotationsPerSec)
		const int32 Mode = bFirstPerson ? Minigun->GetFireLoop() : INDEX_NONE;
		const double PerSecond = Mode == 0 ? 15.0 : Mode == 1 ? 5.0 : 0.0;
		if (PerSecond != Shells.Rate)
		{
			Shells.SetRate(PerSecond);
		}
		Place(Shells, bWithGun, false);
	}
	PlaceShield(bWithGun);
}

void UArenaViewEffects::EndPlay(const EEndPlayReason::Type Reason)
{
	ForEachItem([](FItem& Item) { Item.Destroy(); });
	Tracers.Destroy();
	Super::EndPlay(Reason);
}

FString UArenaViewEffects::Describe() const
{
	if (!bMade || !Rules)
	{
		return bMade ? TEXT("no rules") : TEXT("not made yet");
	}
	FString Out = FString::Printf(TEXT("%s\n  start %s UU, reach %.0f cm, gun %.0f cm"), *Rules->Describe(), *(GetEffectStart() / ArenaUE2World::Scale).ToCompactString(), Reach, GetWeapon()->GetViewReach());
	if (const UStaticMeshComponent* Its = Shield.Mesh)
	{
		Out += FString::Printf(TEXT("\n  shield: %s at %s UU, %s, %s"), Its->IsVisible() ? TEXT("up") : TEXT("down"), *(Its->GetComponentLocation() / ArenaUE2World::Scale).ToCompactString(),
			*GetNameSafe(Its->GetStaticMesh()), *GetNameSafe(Its->GetMaterial(0)));
	}
	if (UAnimSingleNodeInstance* Animation = GetWeapon()->GetViewMesh() ? GetWeapon()->GetViewMesh()->GetSingleNodeInstance() : nullptr)
	{
		Out += FString::Printf(TEXT("\n  gun: %s at %.2f s"), *GetNameSafe(Animation->GetCurrentAsset()), Animation->GetCurrentTime());
	}
	TArray<TPair<const TCHAR*, const FItem*>> All = { { TEXT("flash 0"), &Flash[0] }, { TEXT("flash 1"), &Flash[1] }, { TEXT("smoke 0"), &Smoke[0] }, { TEXT("smoke 1"), &Smoke[1] },
		{ TEXT("charge"), &Charge }, { TEXT("shells"), &Shells } };
	for (const FItem& Item : Brought)
	{
		All.Emplace(TEXT("by animation"), &Item);
	}
	for (const auto& [Name, Item] : All)
	{
		if (const AArenaEmitter* E = Item->Emitter.Get())
		{
			Out += FString::Printf(TEXT("\n  %s: %s on %s at %s UU rot %s, %d particles, reach %.0f cm%s%s%s"), Name, *Item->Class, *Item->Carrier.ToString(),
				*(E->GetActorLocation() / ArenaUE2World::Scale).ToCompactString(), *E->GetActorRotation().ToCompactString(), E->NumLiveParticles(), E->GetReach(), E->IsHidden() ? TEXT(", hidden") : TEXT(""),
				Item->Twin.IsValid() ? TEXT(", on both guns") : TEXT(""), Item->InWorld.IsValid() ? TEXT(", also in the world") : TEXT(""));
		}
	}
	return Out;
}

// =================================================================================================
// The shield of a shield gun
// =================================================================================================

void FArenaShield::Make(AActor& Owner, const FString& Class)
{
	Destroy();
	FArenaUE2ActorDesc Desc;
	if (!ArenaUE2Effects::GetAnyClassDesc(Class, Desc))
	{
		return;
	}
	const FString Path = Desc.Props.Str(TEXT("StaticMesh"));
	UE2NetModContent::EnsureConverted(Path, TEXT("StaticMesh"));
	UStaticMesh* Asset = ArenaRuntimeContent::LoadStaticMeshByObjectPath(Path);
	if (!Asset)
	{
		return;
	}
	Skins = UE2NetModWeapons::LoadSkins(Desc.Skins);
	Scale = Desc.Props.Vec(TEXT("DrawScale3D"), FVector::OneVector) * Desc.DrawScale;
	BaseOffset = Desc.Props.Vec(TEXT("BaseOffset"));
	AimedOffset = Desc.Props.Vec(TEXT("AimedOffset"));
	DownwardBias = Desc.Props.Num(TEXT("DownwardBias"));
	Mesh = NewObject<UStaticMeshComponent>(&Owner);
	Mesh->SetStaticMesh(Asset);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetGenerateOverlapEvents(false);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->SetCastShadow(false);
	Mesh->SetReceivesDecals(false);
	Mesh->SetUsingAbsoluteLocation(true);
	Mesh->SetUsingAbsoluteRotation(true);
	Mesh->SetUsingAbsoluteScale(true);
	Mesh->SetupAttachment(Owner.GetRootComponent());
	Mesh->SetVisibility(false);
	Mesh->RegisterComponent();
	if (UArenaBakedLightSubsystem* Lights = Desc.Props.Bool(TEXT("bUnlit")) ? UArenaBakedLightSubsystem::Get(&Owner) : nullptr)
	{
		Lights->SetFullBright(Mesh, Desc.Props.Bool(TEXT("bAcceptsProjectors"), true) ? EArenaSurfaceKind::Moving : EArenaSurfaceKind::Plain);
	}
}

void FArenaShield::Destroy()
{
	if (Mesh)
	{
		Mesh->DestroyComponent();
	}
	Mesh = nullptr;
	Skins.Reset();
	Shown = INDEX_NONE;
}

void FArenaShield::Show(const FVector& Location, const FRotator& Rotation, double Size)
{
	if (!Mesh)
	{
		return;
	}
	const int32 Skin = Mesh->GetWorld()->GetTimeSeconds() < HitEnd && Skins.Num() > 1 ? 1 : 0;
	if (Skin != Shown && Skins.IsValidIndex(Skin) && Skins[Skin])
	{
		Mesh->SetMaterial(0, Skins[Skin]);
	}
	Shown = Skin;
	Mesh->SetWorldTransform(FTransform(Rotation, Location, Scale * Size));
	Mesh->SetVisibility(true);
}

void FArenaShield::Hide()
{
	if (Mesh)
	{
		Mesh->SetVisibility(false);
	}
}

FTransform FArenaShield::PlaceAround(const FVector& Center, float Yaw, uint8 ViewPitch) const
{
	// AimedAttachment is native code. Measured: it is on an ellipsoid about its owner, where they look, and sinks the more they
	// look down.
	const double Pitch = int8(ViewPitch) * (360.0 / 256.0);
	const FRotator Look(Pitch, Yaw, 0.0);
	FVector At = Look.Vector() * AimedOffset + BaseOffset;
	At.Z -= FMath::Max(0.0, -Pitch) / 90.0 * DownwardBias;
	return FTransform(Look, Center + At * ArenaUE2World::Scale);
}

// =================================================================================================
// Third person
// =================================================================================================

UArenaHeldEffects::UArenaHeldEffects()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
}

AArenaCharacter* UArenaHeldEffects::GetPawn() const
{
	return CastChecked<AArenaCharacter>(GetOwner());
}

UArenaHeldEffects* UArenaHeldEffects::Of(AArenaCharacter* Pawn)
{
	if (!Pawn || Pawn->IsActorBeingDestroyed() || !ArenaUE2Effects::IsAvailable())
	{
		return nullptr;
	}
	UArenaHeldEffects* Effects = Pawn->FindComponentByClass<UArenaHeldEffects>();
	if (!Effects)
	{
		Effects = NewObject<UArenaHeldEffects>(Pawn, NAME_None, RF_Transient);
		Effects->RegisterComponent();
	}
	return Effects;
}

void UArenaHeldEffects::Clear()
{
	for (FItem& Item : Items)
	{
		Item.Destroy();
	}
	Items.Reset();
}

UArenaHeldEffects::FItem* UArenaHeldEffects::Find(const FString& EmitterClass, FName Bone, bool bOnSecond, TOptional<float> DrawScale)
{
	const AArenaCharacter& Pawn = *GetPawn();
	const USkeletalMeshComponent* Gun = bOnSecond ? Pawn.GetOffhandWeapon() : Pawn.GetThirdPersonWeapon();
	const FName Carrier = Gun ? ArenaWeaponEffectsLocal::FindPlace(*Gun, Bone) : FName();
	if (!Gun || (Carrier.IsNone() && !Bone.IsNone()))
	{
		return nullptr;
	}
	for (FItem& Item : Items)
	{
		if (Item.bOnSecond == bOnSecond && Item.Carrier == Carrier && Item.Class == EmitterClass && Item.Emitter.IsValid())
		{
			return &Item;
		}
	}
	FArenaUE2ActorDesc Desc;
	if (!ArenaUE2Effects::GetAnyClassDesc(EmitterClass, Desc))
	{
		return nullptr;
	}
	AArenaEmitter* E = ArenaUE2Effects::SpawnEmitter(GetWorld(), EmitterClass, Gun->GetComponentLocation(), Gun->GetComponentRotation(), 0.f, FString(), DrawScale);
	if (!E)
	{
		return nullptr;
	}
	FItem& Item = Items.AddDefaulted_GetRef();
	Item.SetClass(EmitterClass, Desc);
	Item.Carrier = Carrier;
	Item.bOnSecond = bOnSecond;
	Item.Emitter = E;
	if (const FArenaParticleParams* Params = E->GetEmitterParams(0))
	{
		Item.SizeMin = Params->StartSizeMin;
		Item.SizeMax = Params->StartSizeMax;
	}
	E->SetOwner(GetOwner());
	E->SetOnGun(false);
	E->AddTickPrerequisiteComponent(this);
	return &Item;
}

UArenaHeldEffects::FItem* UArenaHeldEffects::Flash(const FString& EmitterClass, FName Bone, FName TurnBone, bool bOnSecond)
{
	FItem* Item = Find(EmitterClass, Bone, bOnSecond);
	if (Item)
	{
		Item->TurnBone(bOnSecond ? *GetPawn()->GetOffhandWeapon() : *GetPawn()->GetThirdPersonWeapon(), TurnBone);
		if (Item->Trigger == FArenaGunEmitter::ETrigger::Ring)
		{
			Item->Fire(GetWorld()->GetTimeSeconds());
		}
		else
		{
			Item->Emitter->Burst(1); // (mStartParticles++, not its Trigger)
		}
	}
	return Item;
}

void UArenaHeldEffects::Tracer(const FString& Attachment, uint8 Mode, const FVector& End)
{
	const AArenaCharacter& Pawn = *GetPawn();
	const USkeletalMeshComponent* Gun = Pawn.GetThirdPersonWeapon();
	FVector Start;
	if (Gun && Gun->IsVisible() && (Gun->WasRecentlyRendered(0.2f) || Pawn.IsPlayerControlled()) && Pawn.GetThirdPersonMuzzle(Start))
	{
		Tracers.Shoot(GetWorld(), Attachment, Mode, Start, End);
	}
}

void UArenaHeldEffects::Fire(const FString& Attachment, uint8 Mode, int32 Links, bool bOnlyLight)
{
	using namespace ArenaWeaponEffectsLocal;
	const FHeldRules* Rules = Mode < 2 ? FindHeldRules(Attachment) : nullptr;
	AArenaCharacter& Pawn = *GetPawn();
	USkeletalMeshComponent* Gun = Pawn.GetThirdPersonWeapon();
	if (!Rules || !Gun || !Gun->IsVisible())
	{
		return;
	}
	if (Class != Attachment)
	{
		Clear();
		Class = Attachment;
	}
	const bool bSeen = Gun->WasRecentlyRendered(0.2f);
	if (Rules->bLit[Mode] && (bSeen || Pawn.IsPlayerControlled()))
	{
		StartLight(Rules->Light, *Gun);
	}
	if (bOnlyLight)
	{
		return;
	}
	static const FName Tip(TEXT("tip")), Tip2(TEXT("tip2")), Bone(TEXT("Bone_Flash")), Bone2(TEXT("Bone_Flash02"));
	const auto Its = [&Attachment](const TCHAR* Prop, const TCHAR* Default)
	{
		const FString Path = ClassRef(ArenaSP::GetStockValue(Attachment, Prop));
		return Path.IsEmpty() ? FString(Default) : Path;
	};
	if (Rules->IsA(TEXT("AssaultAttachment")))
	{
		const FString Orange = Its(TEXT("mMuzFlashClass"), TEXT("XEffects.AssaultMuzFlash3rd"));
		Flash(Orange, Mode == 0 ? Tip : Tip2, Mode == 0 ? Bone : Bone2);
		if (Mode == 0 && Pawn.GetOffhandWeapon() && Pawn.GetOffhandWeapon()->IsVisible())
		{
			Flash(Orange, Tip, Bone, true);
		}
	}
	else if (Rules->IsA(TEXT("FlakAttachment")))
	{
		Flash(Its(TEXT("mMuzFlashClass"), TEXT("XEffects.FlakMuzFlash3rd")), Tip, Bone);
	}
	else if (Rules->IsA(TEXT("BioAttachment")))
	{
		Flash(TEXT("XEffects.BioMuzFlash1st"), Tip, Bone);
	}
	else if (Rules->IsA(TEXT("RocketAttachment")))
	{
		Flash(Its(TEXT("MuzFlashClass"), TEXT("XEffects.RocketMuzFlash3rd")), Tip, Bone);
	}
	else if (Rules->IsA(TEXT("ShockAttachment")))
	{
		if (Mode == 1)
		{
			Flash(Its(TEXT("MuzFlashClass"), TEXT("XEffects.ShockProjMuzFlash3rd")), Tip, Bone);
		}
	}
	else if (Rules->IsA(TEXT("LinkAttachment")))
	{
		FItem* Item = Mode == 0 ? Find(TEXT("XEffects.LinkMuzFlashProj3rd"), Tip) : nullptr;
		if (Item)
		{
			const double Size = ArenaWeaponEffects::LinkScale(Links) + 1.0;
			if (FArenaParticleParams* Params = Item->Emitter->GetEmitterParams(0))
			{
				Params->StartSizeMin = Params->StartSizeMax = Item->SizeMin * Size;
			}
			Item->Emitter->SetSkin(LinkFlashSkin(Links));
			Flash(Item->Class, Tip, TEXT("bone flashA"));
		}
	}
	else if (Rules->IsA(TEXT("MinigunAttachment")))
	{
		// (as long as somebody sees it)
		if (FItem* Item = bSeen || Pawn.IsPlayerControlled() ? Find(Its(TEXT("mMuzFlashClass"), TEXT("XEffects.NewMinigunMFlash")), Tip) : nullptr)
		{
			Item->Emitter->SpawnParticles(1);
			if (FItem* Casings = Find(Its(TEXT("mShellCaseEmitterClass"), TEXT("XEffects.ShellSpewer")), TEXT("shell")))
			{
				Casings->Emitter->Burst(1);
			}
		}
	}
	else if (Rules->IsA(TEXT("ShieldAttachment")))
	{
		if (Mode == 0)
		{
			Flash(TEXT("XEffects.ForceRing"), Tip);
		}
	}
	else if (Rules->IsA(TEXT("SniperAttachment")))
	{
		Find(TEXT("XEffects.LightningCharge3rd"), Tip); // (it sparks from then on)
	}
	else if (Rules->IsA(TEXT("ClassicSniperAttachment")) && Mode == 0 && bSeen)
	{
		if (FItem* Item = Find(TEXT("XEffects.AssaultMuzFlash3rd"), NAME_None, false, 1.f))
		{
			FVector Hand, Y, Z;
			GetHand(Pawn, Hand, Y, Z);
			const FVector Before = Hand - Z * (Pawn.GetCapsuleComponent()->GetScaledCapsuleRadius() + 35.0 * S);
			Item->bStays = true;
			Item->Emitter->SetActorLocationAndRotation(Before + (Z * 23.0 + Y * 4.5) * S, (-Z).ToOrientationQuat());
			Item->Emitter->Burst(1);
			Place(*Item);
			ArenaUE2Effects::SpawnEmitter(GetWorld(), TEXT("UTClassic.ClassicSniperSmoke"), Before, FRotator::ZeroRotator);
		}
	}
}

void UArenaHeldEffects::HoldBeam(const FVector& Start, int32 Links, int32 Color)
{
	BeamFrame = GFrameCounter;
	AArenaEmitter* E = BeamFlash.Get();
	if (!E)
	{
		E = ArenaUE2Effects::SpawnEmitter(GetWorld(), TEXT("XEffects.LinkMuzFlashBeam3rd"), Start, FRotator::ZeroRotator, 0.f);
		BeamFlash = E;
		if (!E)
		{
			return;
		}
		E->SetOwner(GetOwner());
		E->SetOnGun(false);
		if (const FArenaParticleParams* Params = E->GetEmitterParams(0))
		{
			BeamSizeMin = Params->StartSizeMin;
			BeamSizeMax = Params->StartSizeMax;
		}
	}
	E->SetActorLocation(Start);
	E->SetPaused(false);
	E->SetSkin(ArenaWeaponEffects::LinkBeamSkin(Links, Color));
	if (FArenaParticleParams* Params = E->GetEmitterParams(0))
	{
		// (both ends of the range get the size of the lower one)
		Params->StartSizeMin = Params->StartSizeMax = BeamSizeMin * (ArenaWeaponEffects::LinkScale(Links) * 0.5 + 1.0);
	}
}

FString UArenaHeldEffects::ShieldOf(int32 Team)
{
	// ShieldAttachment.InitFor
	return Team == 0 ? TEXT("XWeapons.ShieldEffect3rdRED") : Team == 1 ? TEXT("XWeapons.ShieldEffect3rdBLUE") : TEXT("XWeapons.ShieldEffect3rd");
}

void UArenaHeldEffects::HoldShield(const FString& Its, bool bUp)
{
	if (bUp && Its != ShieldClass)
	{
		ShieldClass = Its;
		Shield.Make(*GetPawn(), Its);
	}
	bShieldUp = bUp;
}

FTransform UArenaHeldEffects::PlaceShield() const
{
	const AArenaCharacter& Pawn = *GetPawn();
	const AUE2NetPawn* Net = Cast<AUE2NetPawn>(&Pawn);
	const uint8 ViewPitch = Net ? Net->GetNetViewPitch() : uint8((FMath::FloorToInt(Pawn.GetViewRotation().Pitch * (65536.0 / 360.0)) >> 8) & 255);
	return Shield.PlaceAround(Pawn.GetPlace(), Pawn.GetActorRotation().Yaw, ViewPitch);
}

void UArenaHeldEffects::HitShield()
{
	Shield.Hit(GetWorld()->GetTimeSeconds());
	FTransform At = PlaceShield();
	At.AddToTranslation((GetPawn()->IsViewedInFirstPerson() ? FVector(0.0, 0.0, 20.0) + FMath::VRand() * 12.0 : FMath::VRand() * 8.0) * ArenaUE2World::Scale);
	AArenaEmitter* E = ShieldSparks.Get();
	if (!E)
	{
		E = ArenaUE2Effects::SpawnEmitter(GetWorld(), TEXT("XEffects.ShieldSparks"), At.GetLocation(), At.Rotator(), 0.f);
		ShieldSparks = E;
		if (!E)
		{
			return;
		}
		E->SetOwner(GetOwner());
	}
	E->SetActorLocationAndRotation(At.GetLocation(), At.GetRotation());
	E->Burst(16);
}

void UArenaHeldEffects::Place(FItem& Item)
{
	AArenaEmitter* E = Item.Emitter.Get();
	const AArenaCharacter& Pawn = *GetPawn();
	const USkeletalMeshComponent* Gun = Item.bOnSecond ? Pawn.GetOffhandWeapon() : Pawn.GetThirdPersonWeapon();
	if (!E || !Gun)
	{
		return;
	}
	if (!Item.bStays)
	{
		const FTransform At = Item.PlaceOn(*Gun);
		E->SetActorLocationAndRotation(At.GetLocation(), At.GetRotation());
		E->SetOnBone(*Gun);
	}
	// (the owner does not see what they hold)
	E->SetActorHiddenInGame(!Gun->IsVisible() || Pawn.IsViewedInFirstPerson());
}

void UArenaHeldEffects::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	const double Now = GetWorld()->GetTimeSeconds();
	for (FItem& Item : Items)
	{
		Item.Advance(Now, DeltaTime);
		Place(Item);
	}
	if (AArenaEmitter* E = BeamFlash.Get())
	{
		// (what flies when the beam goes, flies on)
		// (the beam may have its turn after this in a frame: then what it said in the last one counts)
		E->SetPaused(BeamFrame + 1 < GFrameCounter);
		E->SetActorHiddenInGame(GetPawn()->IsViewedInFirstPerson());
	}
	// (bOwnerNoSee)
	if (bShieldUp && !GetPawn()->IsViewedInFirstPerson())
	{
		const FTransform At = PlaceShield();
		Shield.Show(At.GetLocation(), At.Rotator());
	}
	else
	{
		Shield.Hide();
	}
}

void UArenaHeldEffects::EndPlay(const EEndPlayReason::Type Reason)
{
	Clear();
	Tracers.Destroy();
	Shield.Destroy();
	for (const TWeakObjectPtr<AArenaEmitter>& Its : { BeamFlash, ShieldSparks })
	{
		if (AArenaEmitter* E = Its.Get())
		{
			E->Destroy();
		}
	}
	Super::EndPlay(Reason);
}
