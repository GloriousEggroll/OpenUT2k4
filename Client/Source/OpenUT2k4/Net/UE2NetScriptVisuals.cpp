#include "UE2NetScriptVisuals.h"

#include "../ArenaArt.h"
#include "../ArenaEmitters.h"
#include "../ArenaHitBoxes.h"
#include "../ArenaRuntimeContent.h"
#include "../ArenaRuntimeSkeletal.h"
#include "../ArenaScriptAnim.h"
#include "../ArenaUE2Effects.h"
#include "../ArenaUE2World.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptCore.h"
#include "../UScript/UScriptPresentation.h"
#include "../UScript/UScriptRuntime.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"
#include "Serialization/JsonSerializer.h"
#include "UE2NetLog.h"
#include "UE2NetModContent.h"
#include "UE2NetModWeapons.h"

namespace UE2NetScriptVisualsLocal
{
	// EDrawType, EPhysics
	constexpr uint8 PHYS_None = 0, PHYS_Rotating = 5, PHYS_Trailer = 10;
	constexpr uint8 DT_Sprite = 1;
	constexpr uint8 DT_Mesh = 2;
	constexpr uint8 DT_StaticMesh = 8;

	FUSProperty* Prop(FUSObject* O, const TCHAR* Name)
	{
		return O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
	}

	template <typename T>
	T Get(FUSObject* O, const TCHAR* Name, const T& Default = T())
	{
		FUSProperty* P = Prop(O, Name);
		return P && P->ElementSize >= int32(sizeof(T)) ? *reinterpret_cast<const T*>(O->Data + P->Offset) : Default;
	}

	FString ObjPath(FUSObject* O, const TCHAR* Name)
	{
		FUSProperty* P = Prop(O, Name);
		if (!P || (P->Type != EUSType::Object && P->Type != EUSType::Class))
		{
			return FString();
		}
		const FUSObject* V = *reinterpret_cast<FUSObject* const*>(O->Data + P->Offset);
		return V ? V->GetPathName() : FString();
	}

	TArray<FString> ObjPaths(FUSObject* O, const TCHAR* Name)
	{
		TArray<FString> Out;
		FUSProperty* P = Prop(O, Name);
		if (!P || P->Type != EUSType::Array || !P->Inner || P->Inner->Type != EUSType::Object)
		{
			return Out;
		}
		const FUSScriptArray& A = *reinterpret_cast<const FUSScriptArray*>(O->Data + P->Offset);
		for (int32 i = 0; i < A.Num && A.Data; ++i)
		{
			const FUSObject* V = *reinterpret_cast<FUSObject* const*>(A.Data + i * P->Inner->ElementSize);
			Out.Add(V ? V->GetPathName() : FString());
		}
		return Out;
	}

	/** The first of them, empty without. */
	FString ObjPath0(FUSObject* O, const TCHAR* Name)
	{
		const TArray<FString> All = ObjPaths(O, Name);
		return All.Num() > 0 ? All[0] : FString();
	}

	/** The actor's lighting properties: how it is lit, and what light it gives (bDynamicLight). */
	void ReadLighting(FUSObject* O, FArenaActorLook& Look, FArenaUE2Light& Light)
	{
		Look.Glow = Get<uint8>(O, TEXT("AmbientGlow"));
		Look.bUnlit = Get<uint32>(O, TEXT("bUnlit")) != 0;
		Look.MaxLights = FMath::Min<uint8>(Get<uint8>(O, TEXT("MaxLights"), 4), 8);
		Look.bDynamicLights = Get<uint32>(O, TEXT("bUseDynamicLights")) != 0;
		Look.bProjectors = Get<uint32>(O, TEXT("bAcceptsProjectors"), 1) != 0;
		Look.bSpecialLit = Get<uint32>(O, TEXT("bSpecialLit")) != 0;
		Look.bLineChecks = Get<uint32>(O, TEXT("bLightingVisibility"), 1) != 0;
		Look.bDramatic = Get<uint32>(O, TEXT("bDramaticLighting")) != 0;
		Light = FArenaUE2Light();
		if (Get<uint32>(O, TEXT("bDynamicLight")) == 0)
		{
			return;
		}
		// ELightType, ELightEffect (Engine.Actor)
		using EType = FArenaUE2Light::EType;
		static const EType Types[] = { EType::None, EType::Steady, EType::Pulse, EType::Blink, EType::Flicker, EType::Strobe, EType::Steady, EType::SubtlePulse, EType::Steady, EType::Steady, EType::FadeOut };
		const uint8 Type = Get<uint8>(O, TEXT("LightType")), Effect = Get<uint8>(O, TEXT("LightEffect"));
		Light.Type = Type < UE_ARRAY_COUNT(Types) ? Types[Type] : EType::None;
		Light.Effect = Effect == 21 ? FArenaUE2Light::EEffect::Quadratic : Effect == 8 || Effect == 12 ? FArenaUE2Light::EEffect::Spot : FArenaUE2Light::EEffect::Point;
		Light.Hue = Get<uint8>(O, TEXT("LightHue"));
		Light.Saturation = Get<uint8>(O, TEXT("LightSaturation"));
		Light.Brightness = Get<float>(O, TEXT("LightBrightness"));
		Light.Radius = Get<float>(O, TEXT("LightRadius"));
		Light.Cone = Get<uint8>(O, TEXT("LightCone"));
		Light.Period = Get<uint8>(O, TEXT("LightPeriod"));
		Light.Phase = Get<uint8>(O, TEXT("LightPhase"));
		if (Light.Type == EType::FadeOut)
		{
			Light.FadeSpan = O->Class ? Get<float>(O->Class->GetDefaultObject(), TEXT("LifeSpan")) : 0.f;
			Light.Life = Light.FadeSpan;
		}
	}

	bool IsEmitterClass(const FUSObject* O)
	{
		return O && (O->IsA(FName(TEXT("Emitter"))) || O->IsA(FName(TEXT("xEmitter"))));
	}

	/** Such an actor is gone with its last particle. */
	bool EndsWithParticles(FUSObject* O)
	{
		return O->IsA(FName(TEXT("xEmitter"))) ? Get<uint32>(O, TEXT("mRegen")) == 0 : Get<uint32>(O, TEXT("AutoDestroy")) != 0;
	}
}

using namespace UE2NetScriptVisualsLocal;

namespace UE2NetScriptVisualsLocal
{
	/** Reads Count floats of a property (floats, a vector, Range or RangeVector struct), false when it has none. */
	bool ReadFloats(FUSObject* O, const TCHAR* Name, int32 Count, float* Out)
	{
		FUSProperty* P = Prop(O, Name);
		if (!P || P->ElementSize * P->ArrayDim < int32(Count * sizeof(float)))
		{
			return false;
		}
		FMemory::Memcpy(Out, O->Data + P->Offset, Count * sizeof(float));
		return true;
	}

	/** A value as the converter writes those of packages (FConvExporter::Jsonify), for FArenaUE2Props. */
	TSharedPtr<FJsonValue> ToJson(const FUSProperty& P, const uint8* Value);

	/** The values of a struct or an object, those that are the same Before left out. */
	TSharedRef<FJsonObject> ToJson(const FUSStruct& Type, const uint8* Values, const uint8* Before = nullptr)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		for (const FUSProperty* P : Type.AllProps)
		{
			for (int32 i = 0; i < P->ArrayDim; ++i)
			{
				const int32 Offset = P->Offset + i * P->ElementSize;
				if (!Before || !P->IdenticalSingle(Values + Offset, Before + Offset))
				{
					Out->SetField(i == 0 ? P->GetName() : FString::Printf(TEXT("%s[%d]"), *P->GetName(), i), ToJson(*P, Values + Offset));
				}
			}
		}
		return Out;
	}

	TSharedPtr<FJsonValue> ToJson(const FUSProperty& P, const uint8* Value)
	{
		switch (P.Type)
		{
			case EUSType::Byte: return MakeShared<FJsonValueNumber>(*Value);
			case EUSType::Int: return MakeShared<FJsonValueNumber>(*reinterpret_cast<const int32*>(Value));
			case EUSType::Float: return MakeShared<FJsonValueNumber>(*reinterpret_cast<const float*>(Value));
			case EUSType::Bool: return MakeShared<FJsonValueBoolean>(*reinterpret_cast<const uint32*>(Value) != 0);
			case EUSType::Name: return MakeShared<FJsonValueString>(reinterpret_cast<const FName*>(Value)->ToString());
			case EUSType::Str: return MakeShared<FJsonValueString>(*reinterpret_cast<const FString*>(Value));
			case EUSType::Object:
			case EUSType::Class:
			{
				static const FName Material(TEXT("Material"));
				const FUSObject* Object = *reinterpret_cast<FUSObject* const*>(Value);
				return MakeShared<FJsonValueString>(!Object ? FString(TEXT("None")) : Object->IsA(Material) ? FUE2NetScriptVisuals::GetMaterialPath(Object) : Object->GetPathName());
			}
			case EUSType::Struct:
			{
				static const FName Vector(TEXT("Vector"));
				if (P.Struct && P.Struct->Name == Vector)
				{
					const FUSVector& V = *reinterpret_cast<const FUSVector*>(Value);
					return MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{ MakeShared<FJsonValueNumber>(V.X), MakeShared<FJsonValueNumber>(V.Y), MakeShared<FJsonValueNumber>(V.Z) });
				}
				return P.Struct ? MakeShared<FJsonValueObject>(ToJson(*P.Struct, Value)) : TSharedPtr<FJsonValue>(MakeShared<FJsonValueNull>());
			}
			case EUSType::Array:
			{
				TArray<TSharedPtr<FJsonValue>> Items;
				const FUSScriptArray& A = *reinterpret_cast<const FUSScriptArray*>(Value);
				for (int32 i = 0; P.Inner && A.Data && i < A.Num; ++i)
				{
					Items.Add(ToJson(*P.Inner, A.Data + i * P.Inner->ElementSize));
				}
				return MakeShared<FJsonValueArray>(Items);
			}
			default: return MakeShared<FJsonValueNull>();
		}
	}

	/** A material that no package has. */
	FString DescribeMaterial(const FUSObject& M)
	{
		static const FName Texture(TEXT("Texture")), Object(TEXT("Object"));
		static int32 Depth = 0;
		const TGuardValue<int32> Deeper(Depth, Depth + 1);
		if (Depth > 16 || M.IsA(Texture))
		{
			return TEXT("None"); // (a ring, or a ScriptedTexture ...: no picture)
		}
		// (what is not said has the value of the class)
		TSharedRef<FJsonObject> Props = MakeShared<FJsonObject>();
		const FUSObject* Default = M.Class->GetDefaultObject();
		for (const FUSProperty* P : M.Class->AllProps)
		{
			for (int32 i = 0; i < P->ArrayDim && P->Outer && P->Outer->Name != Object && (P->PropertyFlags & USFlags::CPF_Transient) == 0; ++i)
			{
				const int32 Offset = P->Offset + i * P->ElementSize;
				if (!Default || !Default->Data || !P->IdenticalSingle(M.Data + Offset, Default->Data + Offset))
				{
					Props->SetField(i == 0 ? P->GetName() : FString::Printf(TEXT("%s[%d]"), *P->GetName(), i), ToJson(*P, M.Data + Offset));
				}
			}
		}
		// the same content is the same material, whichever object holds it
		FString Content;
		FJsonSerializer::Serialize(Props, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Content));
		static TMap<FString, FString> Known;
		FString& Path = Known.FindOrAdd(M.Class->GetName() + Content);
		if (Path.IsEmpty())
		{
			Path = FString::Printf(TEXT("MadeByScript.%s%d"), *M.Class->GetName(), Known.Num());
			TArray<TSharedPtr<FJsonValue>> Chain;
			for (const FUSClass* C = M.Class; C; C = C->GetSuperClass())
			{
				Chain.Add(MakeShared<FJsonValueString>(C->GetName()));
			}
			TSharedRef<FJsonObject> Record = MakeShared<FJsonObject>();
			Record->SetStringField(TEXT("path"), Path);
			Record->SetStringField(TEXT("class"), M.Class->GetName());
			Record->SetArrayField(TEXT("class_chain"), Chain);
			Record->SetObjectField(TEXT("properties"), Props);
			ArenaRuntimeContent::AddMaterial(Path, Record);
			UE_LOG(LogUE2Net, Log, TEXT("UE2NetScriptVisuals: %s is made of %s"), *Path, *Content);
		}
		return Path;
	}

	/** One of an actor's Emitters, null without. */
	FUSObject* GetEmitter(FUSObject* O, int32 Index)
	{
		const FUSProperty* P = Prop(O, TEXT("Emitters"));
		const FUSScriptArray* A = P && P->Type == EUSType::Array && P->Inner && P->Inner->Type == EUSType::Object ? reinterpret_cast<const FUSScriptArray*>(O->Data + P->Offset) : nullptr;
		FUSObject* E = A && A->Data && Index < A->Num ? *reinterpret_cast<FUSObject* const*>(A->Data + Index * P->Inner->ElementSize) : nullptr;
		return E && E->Data ? E : nullptr;
	}

	/** All that an object holds, its arrays included, to see whether script changed something. */
	TArray<uint8> GetBytes(const FUSObject& E)
	{
		TArray<uint8> Bytes(E.Data, E.Class->PropertiesSize);
		for (const FUSProperty* P : E.Class->CtorProps)
		{
			if (P->Type == EUSType::Array && P->Inner)
			{
				const FUSScriptArray& A = *reinterpret_cast<const FUSScriptArray*>(E.Data + P->Offset);
				Bytes.Append(A.Data, A.Data ? A.Num * P->Inner->ElementSize : 0);
			}
		}
		return Bytes;
	}

	/** What script changed on one of the actor's Emitters, whose other values are those its class gave it. Null: nothing. */
	TSharedPtr<FJsonObject> GetChanges(const FUSObject* O, int32 Index, const FUSObject& E)
	{
		const FUSObject* Saved = USActors::GetSavedSubobject(O, TEXT("Emitters"), Index);
		if (!Saved || Saved->Class != E.Class)
		{
			return nullptr;
		}
		TSharedRef<FJsonObject> Changes = ToJson(*E.Class, E.Data, Saved->Data);
		for (const TCHAR* Identity : { TEXT("Name"), TEXT("Outer"), TEXT("ObjectFlags") })
		{
			Changes->RemoveField(Identity);
		}
		return Changes->Values.Num() > 0 ? TSharedPtr<FJsonObject>(Changes) : nullptr;
	}

	/** The description of an emitter's class with what script changed on its Emitters. Seen: what they hold now. */
	bool DescribeEmitter(FUSObject* O, FArenaUE2ActorDesc& Out, TArray<TArray<uint8>>& Seen)
	{
		if (!ArenaUE2Effects::GetAnyClassDesc(O->Class->GetPathName(), Out))
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>& Refs = Out.Props.Array(TEXT("Emitters"));
		Seen.SetNum(Refs.Num());
		TSharedPtr<FJsonObject> Subobjects;
		for (int32 i = 0; i < Refs.Num(); ++i)
		{
			const FUSObject* E = GetEmitter(O, i);
			Seen[i] = E ? GetBytes(*E) : TArray<uint8>();
			const TSharedPtr<FJsonObject> Changes = E ? GetChanges(O, i, *E) : nullptr;
			const TSharedPtr<FJsonObject>* Record = nullptr;
			if (!Changes)
			{
				continue;
			}
			if (!Subobjects)
			{
				// (the description belongs to the class: this is a copy as far as it changes)
				const TSharedPtr<FJsonObject>* Of = nullptr;
				if (!Out.Json->TryGetObjectField(TEXT("subobjects"), Of))
				{
					break;
				}
				Subobjects = MakeShared<FJsonObject>(**Of);
				Out.Json = MakeShared<FJsonObject>(*Out.Json);
				Out.Json->SetObjectField(TEXT("subobjects"), Subobjects);
			}
			const FString Ref = FArenaUE2Props::ToString(Refs[i]);
			if (Subobjects->TryGetObjectField(Ref, Record))
			{
				const TSharedPtr<FJsonObject>* Values = nullptr;
				const TSharedPtr<FJsonObject> Changed = MakeShared<FJsonObject>(**Record);
				Changed->SetObjectField(TEXT("properties"), FArenaUE2Props::Merge((*Record)->TryGetObjectField(TEXT("properties"), Values) ? *Values : nullptr, Changes).Obj);
				Subobjects->SetObjectField(Ref, Changed);
			}
		}
		return true;
	}

	/**
	 * What script changes on an emitter's ParticleEmitters while it plays (IonTurretAttachment.UpdateChargeBeam: the beam's
	 * BeamDistanceRange and the sprites' StartSizeRange growing with the charge) goes to our emitter.
	 */
	void SyncEmitterValues(FUSObject* O, AArenaEmitter& Native, TArray<TArray<uint8>>& Seen)
	{
		for (int32 i = 0; i < Seen.Num(); ++i)
		{
			// (it says that all its particles are dead, and is woken by who takes that back)
			FUSObject* E = GetEmitter(O, i);
			const FUSProperty* P = E ? Prop(E, TEXT("AllParticlesDead")) : nullptr;
			if (!P || Seen[i].Num() < P->Offset + int32(sizeof(uint32)))
			{
				continue;
			}
			uint32& Now = *reinterpret_cast<uint32*>(E->Data + P->Offset);
			uint32& Told = *reinterpret_cast<uint32*>(Seen[i].GetData() + P->Offset);
			if (Told && !Now)
			{
				Native.WakeEmitter(i);
			}
			Now = Told = Native.IsEmitterDead(i) ? 1 : 0;
		}
		bool bChanged = false;
		for (int32 i = 0; i < Seen.Num() && !bChanged; ++i)
		{
			const FUSObject* E = GetEmitter(O, i);
			bChanged = E && GetBytes(*E) != Seen[i];
		}
		if (!bChanged)
		{
			return;
		}
		const TArray<TArray<uint8>> Before = Seen;
		FArenaUE2ActorDesc Desc;
		if (!DescribeEmitter(O, Desc, Seen))
		{
			return;
		}
		const TArray<TSharedPtr<FJsonValue>>& Refs = Desc.Props.Array(TEXT("Emitters"));
		for (int32 i = 0; i < Seen.Num(); ++i)
		{
			FString Class;
			TArray<FString> Chain;
			FArenaUE2Props Props;
			if (Seen[i] != Before[i] && Desc.GetSubobject(FArenaUE2Props::ToString(Refs[i]), Class, Chain, Props))
			{
				FArenaParticleParams Params;
				Params.Load(Class, Chain, Props);
				Native.ChangeEmitter(i, Params);
			}
		}
	}

	/** The same for an xEmitter. Last: its values as they were, empty as long as it has those of its class. */
	void SyncOldEmitter(FUSObject* O, AArenaEmitter& Native, TArray<uint8>& Last)
	{
		FArenaParticleParams* P = Native.GetEmitterParams(0);
		if (!P || !P->Old)
		{
			return;
		}
		FUSObject* Class = O->Class->GetDefaultObject();
		const bool bNew = Last.Num() == 0;
		if (FUSProperty* Start = Prop(O, TEXT("mStartParticles")))
		{
			// so many start with the next tick, then it is 0 again (those of its class start by themselves)
			int32& Num = *reinterpret_cast<int32*>(O->Data + Start->Offset);
			if (const int32 More = Num - (bNew ? Get<int32>(Class, TEXT("mStartParticles")) : 0); More > 0)
			{
				Native.Burst(More);
			}
			Num = 0;
		}
		const auto Read = [](FUSObject* From)
		{
			static const TCHAR* const Names[] = { TEXT("mRegen"), TEXT("mRegenPause"), TEXT("mRegenRange"), TEXT("mLifeRange"), TEXT("mSpeedRange"), TEXT("mSizeRange"),
				TEXT("mGrowthRate"), TEXT("mColorRange"), TEXT("mSpawnVecA"), TEXT("Skins"), TEXT("DrawScale"), TEXT("mRegenDist"), TEXT("mBendStrength"), TEXT("mWaveAmplitude"),
				TEXT("mWaveFrequency"), TEXT("mWaveShift"), TEXT("mWaveLockEnd"), TEXT("ScaleGlow"), TEXT("mMeshNodes"), TEXT("mAttenuate") };
			TArray<uint8> Values;
			for (const TCHAR* Name : Names)
			{
				if (const FUSProperty* Value = Prop(From, Name); Value && Value->Type != EUSType::Array)
				{
					Values.Append(From->Data + Value->Offset, Value->ElementSize * Value->ArrayDim);
				}
			}
			const FString Skin = ObjPath0(From, TEXT("Skins"));
			Values.Append(reinterpret_cast<const uint8*>(*Skin), Skin.Len() * sizeof(TCHAR));
			return Values;
		};
		TArray<uint8> Now = Read(O);
		if (Now == (bNew ? Read(Class) : Last))
		{
			Last = MoveTemp(Now);
			return;
		}
		Last = MoveTemp(Now);
		const auto Pair = [O](const TCHAR* Name)
		{
			float V[2] = {};
			ReadFloats(O, Name, 2, V);
			return FVector2D(V[0], V[1]);
		};
		FArenaParticleParams::FXEmitter& X = *P->Old;
		X.bRegen = P->bRespawnDeadParticles = Get<uint32>(O, TEXT("mRegen")) != 0;
		Native.SetPaused(Get<uint32>(O, TEXT("mRegenPause")) != 0);
		X.Rate = Pair(TEXT("mRegenRange"));
		P->LifetimeRange = Pair(TEXT("mLifeRange"));
		if (P->Kind == FArenaParticleParams::EKind::Ray)
		{
			P->LifetimeRange.Y = P->LifetimeRange.X;
		}
		X.Glow = FMath::Max(Get<float>(O, TEXT("ScaleGlow"), 1.f), 0.f);
		X.Speed = Pair(TEXT("mSpeedRange")) * ArenaUE2World::Scale;
		P->SetOldSize(Pair(TEXT("mSizeRange")), Get<float>(O, TEXT("mGrowthRate")), Get<float>(O, TEXT("DrawScale"), 1.f));
		if (const FUSProperty* Colors = Prop(O, TEXT("mColorRange")); Colors && Colors->ArrayDim == 2 && Colors->ElementSize == 4 && P->Kind != FArenaParticleParams::EKind::Bolt)
		{
			const uint8* C = O->Data + Colors->Offset; // (blue first)
			X.ColorA = FLinearColor(C[2] / 255.f, C[1] / 255.f, C[0] / 255.f, C[3] / 255.f);
			X.ColorB = FLinearColor(C[6] / 255.f, C[5] / 255.f, C[4] / 255.f, C[7] / 255.f);
		}
		if (const FUSVector End = Get<FUSVector>(O, TEXT("mSpawnVecA")); FMath::Abs(End.X) + FMath::Abs(End.Y) + FMath::Abs(End.Z) > 0.f)
		{
			Native.SetEnd(FVector(End.X, End.Y, End.Z) * ArenaUE2World::Scale);
		}
		using EFade = FArenaParticleParams::FXEmitter::EFade;
		const bool bFades = Get<uint32>(O, TEXT("mAttenuate"), 1u) != 0;
		if (P->Kind != FArenaParticleParams::EKind::Ray && P->Kind != FArenaParticleParams::EKind::Bolt)
		{
			X.Fade = bFades ? EFade(FMath::Min(Get<uint8>(O, TEXT("mAttenFunc")), uint8(EFade::None))) : EFade::None;
		}
		if (P->Kind == FArenaParticleParams::EKind::Ray)
		{
			X.Fade = bFades ? EFade::Ray : EFade::None;
			P->LifetimeRange.Y = P->LifetimeRange.X;
			P->SetOldRay(Get<float>(O, TEXT("mRegenDist")), Get<float>(O, TEXT("mBendStrength")), Get<float>(O, TEXT("mWaveAmplitude")), Get<float>(O, TEXT("mWaveFrequency")),
				Get<float>(O, TEXT("mWaveShift")), Get<uint32>(O, TEXT("mWaveLockEnd")) != 0);
		}
		if (const FString Skin = ObjPath0(O, TEXT("Skins")); !Skin.IsEmpty() && Skin != ObjPath0(Class, TEXT("Skins")))
		{
			Native.SetSkin(Skin);
		}
		if (const FString Mesh = ObjPath(O, TEXT("mMeshNodes")); !Mesh.IsEmpty() && Mesh != ObjPath(Class, TEXT("mMeshNodes")))
		{
			Native.SetMesh(Mesh);
		}
	}
}

struct FUE2NetScriptVisuals::FVisual
{
	TWeakObjectPtr<AUE2NetScriptVisual> Actor;
	/** What it shows (for the log). */
	FString Class;
	FString Mesh;
	bool bStatic = false;
	TArray<FString> Skins;
	/** The sprite's texture and style. */
	FString Picture;
	uint8 Style = 0;
	FString AnimPrefix;
	FArenaScriptAnim Anim;
	/** What glowed on it, and for how long still, when its script was read last. */
	FString Glow;
	float GlowLeft = 0.f;
	bool bEmitterTried = false;
	/** What the script emitter's ParticleEmitters held when ours was last told of them, and the same of an xEmitter. */
	TArray<TArray<uint8>> EmitterValues;
	TArray<uint8> OldValues;
};

AUE2NetScriptVisual::AUE2NetScriptVisual()
{
	// (after everything has moved, for what trails it and for sprites, which are placed by hand)
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	SetReplicates(false);
}

void AUE2NetScriptVisual::DropHitParts()
{
	for (UBoxComponent* Box : HitBoxes)
	{
		if (IsValid(Box))
		{
			Box->DestroyComponent();
		}
	}
	HitBoxes.Reset();
	if (IsValid(HitMesh))
	{
		HitMesh->DestroyComponent();
	}
	HitMesh = nullptr;
}

void AUE2NetScriptVisual::SetMeetsShots(bool bMeets, AActor* Whole, const FVector2D& Cylinder)
{
	if (bMeets == bMeetsShots && (!bMeets || Whole == StandsFor.Get()))
	{
		return;
	}
	bMeetsShots = bMeets;
	StandsFor = Whole;
	DropHitParts();
	AActor& Hit = Whole ? *Whole : *this;
	if (bMeets && Static && Static->GetVisibleFlag())
	{
		HitMesh = ArenaHitBoxes::AttachCopy(*Static, Hit);
	}
	else if (bMeets && Skeletal && Skeletal->GetVisibleFlag() && !ArenaHitBoxes::Attach(*Skeletal, HitBoxes, &Hit) && Cylinder.GetMin() > 0.0)
	{
		HitMesh = ArenaHitBoxes::AttachCylinder(*Root, Cylinder, Hit);
	}
}

void AUE2NetScriptVisual::SetBlocksPawns(bool bBlocks, const FVector2D& Cylinder)
{
	const auto Block = [](UStaticMeshComponent& Part, bool bNow)
	{
		if (bNow != Part.IsCollisionEnabled())
		{
			Part.SetCollisionObjectType(ECC_WorldDynamic);
			Part.SetCollisionResponseToAllChannels(ECR_Ignore);
			Part.SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
			Part.SetCollisionEnabled(bNow ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
		}
	};
	if (Static)
	{
		Block(*Static, bBlocks && Cylinder.IsZero() && Static->GetVisibleFlag());
	}
	const bool bCylinder = bBlocks && Cylinder.GetMin() > 0.0;
	if (bCylinder && !Blocker)
	{
		Blocker = ArenaHitBoxes::AttachCylinder(*Root, Cylinder, *this);
		Blocker->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Block(*Blocker, true);
	}
	else if (!bCylinder && IsValid(Blocker))
	{
		Blocker->DestroyComponent();
		Blocker = nullptr;
	}
}

bool AUE2NetScriptVisual::FindShot(const FVector& From, const FVector& To, const FVector& Extent, double& OutTime, FVector& OutNormal) const
{
	TArray<UPrimitiveComponent*, TInlineAllocator<4>> Parts;
	if (bMeetsShots && !IsHidden())
	{
		Parts.Append(HitBoxes);
		Parts.Add(HitMesh);
	}
	return ArenaHitBoxes::Find(Parts, From, To, Extent, OutTime, OutNormal);
}

FTransform AUE2NetScriptVisual::FTrailer::Place(const FVector& Owner, const FQuat& Looks, const FVector& Velocity, const FQuat& Own) const
{
	if (bSprite)
	{
		return FTransform(Own, Owner + (bPrePivot ? PrePivot * ArenaUE2World::Scale : bSameRotation ? Looks.GetForwardVector() * (-Mass * ArenaUE2World::Scale) : FVector::ZeroVector));
	}
	const FVector Back = -Velocity.GetSafeNormal();
	return FTransform(bAllowRotation ? Own : bSameRotation ? Looks : (Back.IsZero() ? FVector::UpVector : Back).ToOrientationQuat(), Owner);
}

void AUE2NetScriptVisual::SetLeader(USceneComponent* Leader, const FTrailer& How)
{
	const bool bNew = Leader && Leads != Leader;
	Leads = Leader;
	Trailer = How;
	SetActorTickEnabled(Leader || Sprite || bEndsWithParticles || bFacesViewer);
	if (bNew)
	{
		Trail();
	}
}

void AUE2NetScriptVisual::Trail()
{
	const USceneComponent* Leader = Leads.Get();
	const AActor* Owner = Leader ? Leader->GetOwner() : nullptr;
	if (!Owner)
	{
		return;
	}
	// of a pawn or a projectile its own place, not that of its mesh
	const ACharacter* Pawn = Cast<ACharacter>(Owner);
	const bool bWhole = Leader == Owner->GetRootComponent() || (Pawn && Leader == Pawn->GetMesh());
	const FTransform At = Trailer.Place(bWhole ? Owner->GetActorLocation() : Leader->GetComponentLocation(), bWhole ? Owner->GetActorQuat() : Leader->GetComponentQuat(),
		Owner->GetVelocity(), Root->GetComponentQuat());
	SetActorLocationAndRotation(At.GetLocation(), At.GetRotation());
}

void AUE2NetScriptVisual::SetFacesViewer(bool bFaces)
{
	if (bFaces == bFacesViewer)
	{
		return;
	}
	bFacesViewer = bFaces;
	SetTickGroup(bFaces ? TG_PostUpdateWork : TG_PostPhysics); // (when the viewer has moved, too)
	if (Skeletal && !bFaces)
	{
		Skeletal->SetRelativeRotation(FRotator::ZeroRotator);
		Skeletal->SetHiddenInGame(false);
	}
}

void AUE2NetScriptVisual::FaceViewer()
{
	const APlayerController* PC = bFacesViewer && Skeletal ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!PC || !PC->PlayerCameraManager)
	{
		return;
	}
	const FVector Near = (PC->PlayerCameraManager->GetCameraLocation() - Root->GetComponentLocation()).GetSafeNormal(), Right = (Near ^ FVector::UpVector).GetSafeNormal();
	Skeletal->SetHiddenInGame(Right.IsZero());
	if (!Right.IsZero())
	{
		Skeletal->SetWorldRotation(FMatrix(Right, Near ^ Right, Near, FVector::ZeroVector).ToQuat() * Root->GetComponentQuat());
	}
}

void AUE2NetScriptVisual::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Trail();
	FaceViewer();
	if (Sprite)
	{
		Sprite->Show(Root->GetComponentLocation(), SpriteScale, SpriteScale3D);
	}
	if (bEndsWithParticles && (!IsValid(Emitter) || Emitter->IsDone()))
	{
		Destroy();
	}
}

void AUE2NetScriptVisual::LetGo(float Seconds, bool bWithParticles)
{
	bEndsWithParticles = bWithParticles;
	SetActorTickEnabled(IsActorTickEnabled() || bWithParticles);
	if (Seconds > 0.f)
	{
		SetLifeSpan(Seconds);
	}
}

void AUE2NetScriptVisual::EndPlay(const EEndPlayReason::Type Reason)
{
	DropHitParts(); // (they may be another one's)
	if (IsValid(Emitter))
	{
		Emitter->Destroy();
	}
	Emitter = nullptr;
	if (Hum.IsValid())
	{
		Hum->Destroy();
	}
	Super::EndPlay(Reason);
}

FString FUE2NetScriptVisuals::GetMaterialPath(const FUSObject* M)
{
	const bool bMade = M && M->World && M->Data && (M->Flags & USF_Placeholder) == 0;
	return bMade ? DescribeMaterial(*M) : M ? M->GetPathName() : FString();
}

TArray<FString> FUE2NetScriptVisuals::GetSkins(FUSObject* O)
{
	TArray<FString> Out;
	const FUSProperty* P = Prop(O, TEXT("Skins"));
	const FUSScriptArray* A = P && P->Type == EUSType::Array && P->Inner && P->Inner->Type == EUSType::Object ? reinterpret_cast<const FUSScriptArray*>(O->Data + P->Offset) : nullptr;
	for (int32 i = 0; A && A->Data && i < A->Num; ++i)
	{
		Out.Add(GetMaterialPath(*reinterpret_cast<FUSObject* const*>(A->Data + i * P->Inner->ElementSize)));
	}
	return Out;
}

FUE2NetScriptVisuals::FUE2NetScriptVisuals(UWorld* InWorld) : World(InWorld)
{
}

FUE2NetScriptVisuals::~FUE2NetScriptVisuals()
{
	for (const TPair<FUSObject*, TSharedPtr<FVisual>>& KV : Visuals)
	{
		if (AUE2NetScriptVisual* A = KV.Value->Actor.Get())
		{
			A->Destroy();
		}
	}
}

void FUE2NetScriptVisuals::Forget(FUSObject* Obj)
{
	TSharedPtr<FVisual> Gone;
	if (Visuals.RemoveAndCopyValue(Obj, Gone))
	{
		if (AUE2NetScriptVisual* A = Gone->Actor.Get())
		{
			A->Destroy();
		}
	}
}

bool FUE2NetScriptVisuals::Release(FUSObject* Obj)
{
	const TSharedPtr<FVisual>* V = Visuals.Find(Obj);
	const float Seconds = USProps().LifeSpan.Get<float>(Obj);
	const bool bWithParticles = IsEmitterClass(Obj) && EndsWithParticles(Obj);
	if (Seconds <= 0.f && !bWithParticles)
	{
		return false;
	}
	if (AUE2NetScriptVisual* A = V ? (*V)->Actor.Get() : nullptr)
	{
		A->LetGo(Seconds, bWithParticles);
	}
	Visuals.Remove(Obj);
	return true;
}

void FUE2NetScriptVisuals::FAnimStep::Tell() const
{
	if (Event)
	{
		USActors::AnimEvent(Actor, *Event);
	}
	else
	{
		USActors::AnimEnd(Actor);
	}
}

AActor* FUE2NetScriptVisuals::Find(FUSObject* Obj) const
{
	const TSharedPtr<FVisual>* V = Visuals.Find(Obj);
	return V ? (*V)->Actor.Get() : nullptr;
}

USceneComponent* FUE2NetScriptVisuals::FindBody(FUSObject* Obj) const
{
	const AUE2NetScriptVisual* A = Cast<AUE2NetScriptVisual>(Find(Obj));
	return !A ? nullptr : A->Skeletal ? static_cast<USceneComponent*>(A->Skeletal) : A->Static ? static_cast<USceneComponent*>(A->Static) : A->Root.Get();
}

FString FUE2NetScriptVisuals::Describe() const
{
	TMap<FString, int32> ByClass;
	for (const TPair<FUSObject*, TSharedPtr<FVisual>>& KV : Visuals)
	{
		++ByClass.FindOrAdd(KV.Value->Class);
	}
	ByClass.ValueSort([](int32 A, int32 B) { return A > B; });
	FString Top;
	int32 n = 0;
	for (const TPair<FString, int32>& KV : ByClass)
	{
		if (n++ == 5)
		{
			break;
		}
		Top += FString::Printf(TEXT("%s%s x%d"), Top.IsEmpty() ? TEXT("") : TEXT(", "), *KV.Key, KV.Value);
	}
	return FString::Printf(TEXT("%d shown (%s; made: %d meshes, %d static meshes, %d emitters; %d animations played)"), Visuals.Num(), *Top, MadeMeshes, MadeStaticMeshes,
		MadeEmitters, AnimsPlayed);
}

void FUE2NetScriptVisuals::Play(FUSObject* O, TWeakObjectPtr<AArenaAmbientSound>& Hum, USceneComponent* At)
{
	if (ArenaSounds::FHum Its = O && At ? GetHum(*O) : ArenaSounds::FHum(); !Its.Sound.IsEmpty())
	{
		Its.bOurs = O->World && O->World->HearsUpClose(*O);
		AArenaAmbientSound::Play(Hum, *At, Its);
	}
	else if (Hum.IsValid())
	{
		Hum->Destroy();
	}
}

FArenaActorLook FUE2NetScriptVisuals::GetLook(FUSObject* Obj)
{
	FArenaActorLook Look;
	FArenaUE2Light Light;
	ReadLighting(Obj, Look, Light);
	return Look;
}

FArenaActorLook FUE2NetScriptVisuals::GetLight(FUSClass* Class)
{
	FArenaActorLook Look;
	FArenaUE2Light Given;
	if (FUSObject* const Defaults = Class ? Class->GetDefaultObject() : nullptr; Defaults && Defaults->Data)
	{
		ReadLighting(Defaults, Look, Given);
	}
	return Look;
}

ArenaSounds::FHum FUE2NetScriptVisuals::GetHum(const FUSObject& O)
{
	ArenaSounds::FHum Its;
	if (const FUSObject* const Sound = USValues::Read<FUSObject*>(&O, TEXT("AmbientSound"), nullptr))
	{
		Its.Sound = Sound->GetPathName();
		Its.Radius = USValues::Read<float>(&O, TEXT("SoundRadius"), 64.f);
		Its.Volume = USValues::Read<uint8>(&O, TEXT("SoundVolume"), 128);
		Its.Pitch = USValues::Read<uint8>(&O, TEXT("SoundPitch"), 64);
		// (measured: a vehicle's gun hums as loudly as a sound that is played once, everything else half as loudly; what
		// pawns are scaled by comes to just that half with the 0.8 that all of them have)
		const float Scaling = USValues::Read<float>(&O, TEXT("AmbientSoundScaling"), 1.f);
		Its.Gain = O.IsA(TEXT("ONSWeapon")) ? 2.f * Scaling : O.IsA(TEXT("Pawn")) ? Scaling / 0.8f : 1.f;
	}
	return Its;
}

void FUE2NetScriptVisuals::Sync(const TArray<FUSObject*>& Actors, TFunctionRef<USceneComponent*(FUSObject*)> Mirrored)
{
	TSet<FUSObject*> Seen;
	for (FUSObject* O : Actors)
	{
		if (O && !O->IsPendingKill() && Show(O, Mirrored))
		{
			Seen.Add(O);
		}
	}
	// script actors that are gone (destroyed, or nothing to draw any more)
	for (auto It = Visuals.CreateIterator(); It; ++It)
	{
		if (!Seen.Contains(It.Key()))
		{
			if (AUE2NetScriptVisual* A = It.Value()->Actor.Get())
			{
				A->Destroy();
			}
			It.RemoveCurrent();
		}
	}
}

bool FUE2NetScriptVisuals::Show(FUSObject* O, TFunctionRef<USceneComponent*(FUSObject*)> Mirrored)
{
	UWorld* W = World.Get();
	if (!W || !O->Data || !(O->Flags & USF_Actor))
	{
		return false;
	}
	FUSEngineProps& P = USProps();
	const uint8 DrawType = Get<uint8>(O, TEXT("DrawType"));
	const bool bEmitter = IsEmitterClass(O);
	const FString Mesh = DrawType == DT_Mesh ? ObjPath(O, TEXT("Mesh")) : (DrawType == DT_StaticMesh ? ObjPath(O, TEXT("StaticMesh")) : FString());
	FString Picture = DrawType == DT_Sprite && !bEmitter ? ObjPath(O, TEXT("Texture")) : FString();
	if (Picture.StartsWith(TEXT("Engine.S_")))
	{
		Picture.Reset();
	}
	const bool bLight = Get<uint32>(O, TEXT("bDynamicLight")) != 0 && Get<uint8>(O, TEXT("LightType")) != 0;
	if (!bEmitter && Mesh.IsEmpty() && Picture.IsEmpty() && !bLight && !Get<FUSObject*>(O, TEXT("AmbientSound")))
	{
		return false;
	}
	TSharedPtr<FVisual>& VP = Visuals.FindOrAdd(O);
	if (!VP.IsValid())
	{
		VP = MakeShared<FVisual>();
		VP->Class = O->Class->GetPathName();
	}
	FVisual& V = *VP;
	// what of ours stands for another actor, or moves it
	const auto GetNativeOf = [&](FUSObject* Other)
	{
		USceneComponent* Native = Mirrored(Other);
		return Native || !MovedBy ? Native : MovedBy(Other);
	};
	AUE2NetScriptVisual* A = V.Actor.Get();
	if (!A)
	{
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		SP.ObjectFlags |= RF_Transient;
		A = W->SpawnActor<AUE2NetScriptVisual>(AUE2NetScriptVisual::StaticClass(), USUnits::FromUE2(P.Location.Get<FUSVector>(O)), USUnits::FromUE2(P.Rotation.Get<FUSRotator>(O)), SP);
		if (!A)
		{
			return false;
		}
		V.Actor = A;
	}
	else if (const float Life = P.LifeSpan.Get<float>(O), Full = Get<float>(O->Class->GetDefaultObject(), TEXT("LifeSpan")); bLight && Life > 0.f && Full > 0.f && Get<uint32>(O, TEXT("bAttenByLife")) != 0)
	{
		// UE2 does so in every frame, and what is left is a byte
		*reinterpret_cast<float*>(O->Data + Prop(O, TEXT("LightBrightness"))->Offset) = float(int32(Get<float>(O, TEXT("LightBrightness")) * (Life / Full)) & 255);
	}
	ReadLighting(O, A->Look, A->Light);
	Play(O, A->Hum, A->Root);
	// ---- what it draws ----
	const bool bStatic = DrawType == DT_StaticMesh;
	if (!Mesh.IsEmpty() && (Mesh != V.Mesh || bStatic != V.bStatic))
	{
		V.Mesh = Mesh;
		V.bStatic = bStatic;
		V.Skins.Reset();
		V.Anim = FArenaScriptAnim();
		A->SetMeetsShots(false);
		if (bStatic)
		{
			UE2NetModContent::EnsureConverted(Mesh, TEXT("StaticMesh"));
			if (UStaticMesh* SM = ArenaRuntimeContent::LoadStaticMeshByObjectPath(Mesh))
			{
				if (!A->Static)
				{
					A->Static = NewObject<UStaticMeshComponent>(A, TEXT("Static"));
					A->Static->SetupAttachment(A->Root);
					A->Static->SetCollisionEnabled(ECollisionEnabled::NoCollision);
					A->Static->SetGenerateOverlapEvents(false);
					A->Static->RegisterComponent();
				}
				A->Static->SetStaticMesh(SM);
				++MadeStaticMeshes;
			}
		}
		else
		{
			UE2NetModContent::EnsureConverted(Mesh, TEXT("SkeletalMesh"));
			if (USkeletalMesh* SK = ArenaArt::Load<USkeletalMesh>(UE2NetModWeapons::ArtPathOf(TEXT("SkeletalMeshes"), Mesh)))
			{
				if (!A->Skeletal)
				{
					A->Skeletal = NewObject<USkeletalMeshComponent>(A, TEXT("Skeletal"));
					A->Skeletal->SetupAttachment(A->Root);
					A->Skeletal->SetCollisionEnabled(ECollisionEnabled::NoCollision);
					A->Skeletal->SetGenerateOverlapEvents(false);
					FArenaScriptAnim::Prepare(*A->Skeletal);
					// (scripts ask for its bones, seen or not)
					A->Skeletal->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
					A->Skeletal->RegisterComponent();
				}
				A->Skeletal->SetSkeletalMeshAsset(SK);
				V.AnimPrefix = UE2NetModWeapons::AnimPrefixForMesh(Mesh);
				++MadeMeshes;
			}
		}
		if (A->Static)
		{
			A->Static->SetVisibility(bStatic);
		}
		if (A->Skeletal)
		{
			A->Skeletal->SetVisibility(!bStatic);
		}
	}
	else if (Mesh.IsEmpty() && !V.Mesh.IsEmpty())
	{
		// (its script lets it be seen no more, SetDrawType(DT_None), though it goes on)
		V.Mesh.Reset();
		A->SetMeetsShots(false);
		for (USceneComponent* Body : { static_cast<USceneComponent*>(A->Static), static_cast<USceneComponent*>(A->Skeletal) })
		{
			if (Body)
			{
				Body->SetVisibility(false);
			}
		}
	}
	if (const uint8 Style = Get<uint8>(O, TEXT("Style"), 1); Picture != V.Picture || (Style != V.Style && !Picture.IsEmpty()))
	{
		V.Picture = Picture;
		V.Style = Style;
		if (A->Sprite)
		{
			A->Sprite->DestroyComponent();
			A->Sprite = nullptr;
		}
		UArenaActorSpriteComponent* Sprite = Picture.IsEmpty() ? nullptr : NewObject<UArenaActorSpriteComponent>(A);
		if (Sprite && Sprite->SetSprite(Picture, Style))
		{
			Sprite->RegisterComponent();
			A->Sprite = Sprite;
		}
		else if (Sprite)
		{
			Sprite->DestroyComponent();
		}
	}
	if (bEmitter)
	{
		if (!V.bEmitterTried)
		{
			V.bEmitterTried = true;
			FArenaUE2ActorDesc Desc;
			if (DescribeEmitter(O, Desc, V.EmitterValues))
			{
				Desc.Location = A->GetActorLocation();
				Desc.Rotation = A->GetActorRotation();
				Desc.DrawScale = P.DrawScale.Get<float>(O, 1.f);
				A->Emitter = ArenaUE2Effects::SpawnEmitter(W, Desc, 0.f);
			}
			if (AArenaEmitter* E = A->Emitter)
			{
				E->AttachToComponent(A->Root, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
				E->AddTickPrerequisiteActor(A);
				E->SetTickGroup(TG_PostUpdateWork); // (its script puts it into its place after everything else has moved)
				++MadeEmitters;
			}
		}
		if (!IsValid(A->Emitter))
		{
			A->Emitter = nullptr; // (killed, and its particles are gone)
		}
		if (AArenaEmitter* E = A->Emitter)
		{
			using EKind = USPresentation::FEmitterCall::EKind;
			SyncEmitterValues(O, *E, V.EmitterValues);
			SyncOldEmitter(O, *E, V.OldValues);
			for (int32 i = 0; i < V.EmitterValues.Num(); ++i)
			{
				if (FUSObject* Part = E->StartsOnBones(i) ? GetEmitter(O, i) : nullptr)
				{
					FUSObject* Of = Get<FUSObject*>(Part, TEXT("SkeletalMeshActor"));
					E->SetSkeleton(i, Cast<USkeletalMeshComponent>(Of && !Of->IsPendingKill() && Of->Data ? GetNativeOf(Of) : nullptr));
				}
			}
			if (FUSObject* Of = P.Owner.Get<FUSObject*>(O); Of && !Of->IsPendingKill() && Of->Data)
			{
				const USceneComponent* Native = GetNativeOf(Of);
				const FUSVector Speed = P.Velocity.Get<FUSVector>(Of);
				E->SetOwnerVelocity(Native && Native->GetOwner() ? Native->GetOwner()->GetVelocity() : FVector(Speed.X, Speed.Y, Speed.Z) * ArenaUE2World::Scale);
			}
			for (const USPresentation::FEmitterCall& Call : USPresentation::TakeCalls(O))
			{
				switch (Call.Kind)
				{
					case EKind::Spawn: E->SpawnParticles(Call.Num, Call.Index); break;
					case EKind::Trigger: E->TriggerEmitter(Call.Index); break;
					case EKind::Reset: E->ResetEmitter(Call.Index); break;
					case EKind::ResetTrail: E->ResetTrail(Call.Index); break;
					case EKind::Kill: E->Kill(); break;
				}
			}
		}
		if ((!A->Emitter || A->Emitter->IsDone()) && EndsWithParticles(O))
		{
			Finished.Add(O);
		}
	}
	// ---- skins ----
	UMeshComponent* MeshComp = V.bStatic ? static_cast<UMeshComponent*>(A->Static.Get()) : static_cast<UMeshComponent*>(A->Skeletal.Get());
	if (MeshComp)
	{
		const TArray<FString> Skins = GetSkins(O);
		if (Skins != V.Skins)
		{
			V.Skins = Skins;
			MeshComp->EmptyOverrideMaterials();
			const TArray<UMaterialInterface*> Materials = UE2NetModWeapons::LoadSkins(Skins);
			for (int32 i = 0; i < MeshComp->GetNumMaterials(); ++i)
			{
				if (UMaterialInterface* Skin = Materials.IsValidIndex(i) ? Materials[i] : nullptr)
				{
					MeshComp->SetMaterial(i, V.bStatic ? ArenaRuntimeContent::GetMovableMaterial(Skin) : Skin);
				}
			}
		}
		// (UE2 draws a mesh by so much beside its actor's place, in its own axes and size)
		const FUSVector PrePivot = Get<FUSVector>(O, TEXT("PrePivot"));
		MeshComp->SetRelativeLocation(FVector(PrePivot.X, PrePivot.Y, PrePivot.Z) * -ArenaUE2World::Scale);
		const FString Glow = GetMaterialPath(Get<FUSObject*>(O, TEXT("OverlayMaterial")));
		const float GlowLeft = Get<float>(O, TEXT("OverlayTimer"));
		if (Glow != V.Glow || GlowLeft > V.GlowLeft)
		{
			A->Overlay.Set(Glow, GlowLeft, true, W->GetTimeSeconds());
		}
		V.Glow = Glow;
		V.GlowLeft = GlowLeft;
		A->Overlay.Show(MeshComp, W->GetTimeSeconds());
		if (Get<uint32>(O, TEXT("bCollideActors")) != 0 && Get<uint32>(O, TEXT("bBlockActors")) != 0 && Get<uint32>(O, TEXT("bBlockZeroExtentTraces")) != 0)
		{
			A->SetMeetsShots(true, StandsFor ? StandsFor(O) : nullptr, FVector2D(Get<float>(O, TEXT("CollisionRadius")), Get<float>(O, TEXT("CollisionHeight"))));
		}
		else
		{
			A->SetMeetsShots(false);
		}
		// (what moves is on the server where it will be here only later: walking against that is left to the server's corrections)
		const uint8 Physics = P.Physics.Get<uint8>(O);
		const bool bBlocks = Get<uint32>(O, TEXT("bCollideActors")) != 0 && Get<uint32>(O, TEXT("bBlockActors")) != 0 && Get<uint32>(O, TEXT("bBlockNonZeroExtentTraces")) != 0
			&& (Physics == PHYS_None || Physics == PHYS_Rotating);
		A->SetBlocksPawns(bBlocks, bStatic && Get<uint32>(O, TEXT("bUseCylinderCollision")) == 0 ? FVector2D::ZeroVector
			: FVector2D(Get<float>(O, TEXT("CollisionRadius")), Get<float>(O, TEXT("CollisionHeight"))));
	}
	A->SetFacesViewer(A->Skeletal && !bStatic && Get<uint32>(O, TEXT("bAlwaysFaceCamera")) != 0 && ArenaRuntimeSkeletal::IsVertexMesh(Mesh));
	// ---- where ----
	FUSObject* Base = P.Base.Get<FUSObject*>(O);
	USceneComponent* Parent = Base && !Base->IsPendingKill() ? Mirrored(Base) : nullptr;
	if (!Parent && Base)
	{
		if (const TSharedPtr<FVisual>* BV = Visuals.Find(Base))
		{
			if (AUE2NetScriptVisual* BA = (*BV)->Actor.Get())
			{
				Parent = BA->Skeletal ? static_cast<USceneComponent*>(BA->Skeletal) : BA->Root.Get();
			}
		}
	}
	A->Root->SetUsingAbsoluteScale(true);
	const FUSVector S3 = Get<FUSVector>(O, TEXT("DrawScale3D"), FUSVector(1.f, 1.f, 1.f));
	A->Root->SetRelativeScale3D(FVector(S3.X, S3.Y, S3.Z) * P.DrawScale.Get<float>(O, 1.f));
	A->SpriteScale = P.DrawScale.Get<float>(O, 1.f);
	A->SpriteScale3D = FVector(S3.X, S3.Y, S3.Z);
	// (measured in UT2004: what has a base goes with that, a trailer too)
	FUSObject* Owner = !Parent && !(Base && !Base->IsPendingKill()) && P.Physics.Get<uint8>(O) == PHYS_Trailer ? P.Owner.Get<FUSObject*>(O) : nullptr;
	USceneComponent* Leader = nullptr;
	AUE2NetScriptVisual::FTrailer How;
	if (Owner && !Owner->IsPendingKill())
	{
		const FUSVector PrePivot = Get<FUSVector>(O, TEXT("PrePivot"));
		How = { DrawType == DT_Sprite && !bEmitter, Get<uint32>(O, TEXT("bTrailerSameRotation")) != 0, Get<uint32>(O, TEXT("bTrailerAllowRotation")) != 0,
			Get<uint32>(O, TEXT("bTrailerPrePivot")) != 0, Get<float>(O, TEXT("Mass")), FVector(PrePivot.X, PrePivot.Y, PrePivot.Z) };
		Leader = GetNativeOf(Owner);
		if (!Leader)
		{
			// a script actor: it has moved already
			const FUSVector Flight = P.Velocity.Get<FUSVector>(Owner);
			const FTransform At = How.Place(USUnits::FromUE2(P.Location.Get<FUSVector>(Owner)), USUnits::FromUE2(P.Rotation.Get<FUSRotator>(Owner)).Quaternion(),
				FVector(Flight.X, Flight.Y, Flight.Z), USUnits::FromUE2(P.Rotation.Get<FUSRotator>(O)).Quaternion());
			P.Location.Set<FUSVector>(O, USUnits::ToUE2(At.GetLocation()));
			P.Rotation.Set<FUSRotator>(O, USUnits::ToUE2(At.Rotator()));
		}
	}
	A->SetLeader(Leader, How);
	USceneComponent* const View = OnView.Obj == O ? OnView.View.Get() : nullptr;
	if (View)
	{
		if (A->Root->GetAttachParent() != View)
		{
			A->Root->AttachToComponent(View, FAttachmentTransformRules::KeepRelativeTransform);
		}
		A->Root->SetRelativeLocationAndRotation(OnView.Offset, OnView.Turn);
		TInlineComponentArray<UPrimitiveComponent*> Prims(A);
		for (UPrimitiveComponent* Prim : Prims)
		{
			ArenaUE2World::SetFirstPerson(*Prim, true);
			Prim->SetCastShadow(false);
		}
	}
	else if (Parent)
	{
		const FName Bone = Get<FName>(O, TEXT("AttachmentBone"));
		const FName Socket = ArenaRuntimeSkeletal::FindBone(*Parent, Bone);
		if (const ACharacter* Pawn = Socket.IsNone() ? Cast<ACharacter>(Parent->GetOwner()) : nullptr; Pawn && Parent == Pawn->GetMesh())
		{
			Parent = Pawn->GetRootComponent(); // (that has the pawn's place)
		}
		if (A->Root->GetAttachParent() != Parent || A->Root->GetAttachSocketName() != Socket)
		{
			A->Root->AttachToComponent(Parent, FAttachmentTransformRules::KeepRelativeTransform, Socket);
			// on a first-person view model (a weapon running as script): drawn with it, in its field of view
			const UPrimitiveComponent* PP = Cast<UPrimitiveComponent>(Parent);
			const bool bFirstPerson = PP && PP->IsFirstPersonRelevant();
			TInlineComponentArray<UPrimitiveComponent*> Prims(A);
			for (UPrimitiveComponent* Prim : Prims)
			{
				ArenaUE2World::SetFirstPerson(*Prim, bFirstPerson);
			}
			if (AArenaEmitter* E = A->Emitter)
			{
				E->SetOnGun(bFirstPerson); // (it moves after what carries it)
				const UMeshComponent* Carrier = Socket.IsNone() ? nullptr : Cast<UMeshComponent>(Parent);
				if (Carrier && !bFirstPerson)
				{
					E->SetOnBone(*Carrier);
				}
				else
				{
					E->SetCarrier(Carrier);
				}
			}
		}
		const FUSVector RL = Get<FUSVector>(O, TEXT("RelativeLocation"));
		FVector Offset = ArenaRuntimeSkeletal::GetAttachOffset(FVector(RL.X, RL.Y, RL.Z), *Parent, !Socket.IsNone());
		if (Socket.IsNone())
		{
			// (from its Base's place, whatever the size of that)
			Offset /= Parent->GetComponentScale().ComponentMax(FVector(UE_KINDA_SMALL_NUMBER));
		}
		A->Root->SetRelativeLocationAndRotation(Offset, USUnits::FromUE2(Get<FUSRotator>(O, TEXT("RelativeRotation"))));
		// UE2 moves attached actors: script reads their Location
		P.Location.Set<FUSVector>(O, USUnits::ToUE2(A->Root->GetComponentLocation()));
		P.Rotation.Set<FUSRotator>(O, USUnits::ToUE2(A->Root->GetComponentRotation()));
	}
	else if (USceneComponent* Mover = MovedBy ? MovedBy(O) : nullptr)
	{
		if (A->Root->GetAttachParent() != Mover)
		{
			A->Root->AttachToComponent(Mover, FAttachmentTransformRules::KeepRelativeTransform);
		}
		A->Root->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
	}
	else
	{
		if (A->Root->GetAttachParent())
		{
			A->Root->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
		}
		if (Leader)
		{
			// (script reads where it is, and turns what may turn itself)
			if (How.KeepsRotation())
			{
				A->SetActorRotation(USUnits::FromUE2(P.Rotation.Get<FUSRotator>(O)));
			}
			else
			{
				P.Rotation.Set<FUSRotator>(O, USUnits::ToUE2(A->GetActorRotation()));
			}
			P.Location.Set<FUSVector>(O, USUnits::ToUE2(A->GetActorLocation()));
		}
		else
		{
			A->SetActorLocationAndRotation(USUnits::FromUE2(P.Location.Get<FUSVector>(O)), USUnits::FromUE2(P.Rotation.Get<FUSRotator>(O)));
		}
	}
	// (what hangs on the gun in the hand is drawn with it only: neither while it zooms nor with the hidden hand)
	const UPrimitiveComponent* On = Cast<UPrimitiveComponent>(A->Root->GetAttachParent());
	bool bUnseen = P.bHidden.Get<uint32>(O) != 0 || (On && On->IsFirstPersonRelevant() && !On->IsVisible());
	// (and what hangs on a bone, with what has that bone: nobody sees the flash on the gun of the body that they look out of)
	if (On && !bUnseen && !On->IsFirstPersonRelevant() && !A->Root->GetAttachSocketName().IsNone())
	{
		const APlayerController* const Viewer = On->GetWorld()->GetFirstPlayerController();
		const AActor* const Eyes = Viewer ? Viewer->GetViewTarget() : nullptr;
		bUnseen = !On->IsVisible() || (On->GetOwner() && On->GetOwner()->IsHidden()) || (On->bOwnerNoSee && Eyes && On->GetOwner() && On->GetOwner()->IsOwnedBy(Eyes));
	}
	if (SeenFrom && Get<uint32>(O, TEXT("bOwnerNoSee")) != 0)
	{
		for (FUSObject* Of = O; Of && Of->Data && !bUnseen; Of = P.Owner.Get<FUSObject*>(Of))
		{
			bUnseen = Of == SeenFrom;
		}
	}
	A->SetActorHiddenInGame(!View && bUnseen);
	if (A->Emitter)
	{
		A->Emitter->SetActorHiddenInGame(A->IsHidden());
	}
	// ---- animation ----
	if (A->Skeletal && !V.bStatic)
	{
		const int32 Before = V.Anim.NumPlayed;
		if (V.Anim.Show(*A->Skeletal, *O, V.AnimPrefix, [this, O](const FArenaAnimNotify& Event) { AnimSteps.Add({ O, Event }); }))
		{
			AnimSteps.Add({ O });
		}
		AnimsPlayed += V.Anim.NumPlayed - Before;
		ArenaRuntimeSkeletal::CoverPose(*A->Skeletal);
	}
	return true;
}
