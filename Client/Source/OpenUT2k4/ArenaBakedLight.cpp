#include "ArenaBakedLight.h"
#include "ArenaCharacter.h"
#include "ArenaDrawOrder.h"
#include "ArenaEmitters.h"
#include "ArenaMenuGameMode.h"
#include "ArenaMover.h"
#include "OpenUT2k4.h"
#include "ArenaRayTracing.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaSkybox.h"
#include "ArenaUE2World.h"
#include "ArenaWorldZones.h"
#include "Camera/PlayerCameraManager.h"
#include "ArenaWeapon.h"
#include "Components/MeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/Light.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/Info.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Volume.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "SceneViewExtension.h"
#include "TextureResource.h"
#if !OPENUT2K4_SERVER_BINARY
#include "PostProcess/PostProcessMaterialInputs.h"
#endif

namespace ArenaBakedLightLocal
{
	/** Custom primitive data 7: the kind of surface; what UArenaDrawOrder has added stays. */
	float KindData(const UPrimitiveComponent& Comp, EArenaSurfaceKind Kind)
	{
		const TArray<float>& Data = Comp.GetCustomPrimitiveData().Data;
		const float Old = Data.Num() > 7 ? Data[7] : 0.f;
		return Old + float(int32(Kind) - (int32(Old) & 15));
	}

	TAutoConsoleVariable<int32> CVarBakedLighting(TEXT("arena.BakedLighting"), 1,
		TEXT("Light of UT2004 levels: 1 = the light UT2004 baked into the level, as the original shows it (default), 0 = UE5 lights in its place. Applies when the next level loads."));

#if !OPENUT2K4_SERVER_BINARY
	/**
	 * Draws M_ArenaUE2Picture before anything UE5 does with the picture. As a blendable of a post process volume it would write
	 * into the format of the scene, whose 10 bits are enough for UE2's gamma values, but not for linear ones.
	 */
	class FPicture final : public FWorldSceneViewExtension
	{
	public:
		FPicture(const FAutoRegister& Auto, UWorld* World, const UMaterialInterface* InMaterial)
			: FWorldSceneViewExtension(Auto, World), Material(InMaterial)
		{
		}

		virtual void SubscribeToPostProcessingPass(EPostProcessingPass Pass, const FSceneView& View, FPostProcessingPassDelegateArray& Callbacks, bool bIsPassEnabled) override
		{
			if (Pass == EPostProcessingPass::BeforeDOF)
			{
				Callbacks.Add(FPostProcessingPassDelegate::CreateRaw(this, &FPicture::Draw));
			}
		}

	private:
		FScreenPassTexture Draw(FRDGBuilder& GraphBuilder, const FSceneView& View, const FPostProcessMaterialInputs& Inputs)
		{
			FPostProcessMaterialInputs Own = Inputs;
			Own.OutputFormat = PF_FloatRGBA;
			return AddPostProcessMaterialPass(GraphBuilder, View, Own, Material);
		}

		const UMaterialInterface* Material;
	};
#endif

	UMaterialParameterCollection* LoadCollection()
	{
		return LoadObject<UMaterialParameterCollection>(nullptr, TEXT("/Game/Materials/UT2004/MPC_UE2.MPC_UE2"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}

	/** Floats of custom primitive data the materials read (ue2_light). */
	constexpr int32 NumData = 36;
	/**
	 * Light of a UE2 light on a surface that faces it, right at the light and at brightness 255, where 1 shows the texture as
	 * it is. Baked: UnrealEd stored 1.64 of 2 (measured on the vertex colours of 8 stock maps with N.L, the falloff and the
	 * brightness divided out), and the renderer doubles it. The renderer itself lights moving actors a bit brighter.
	 */
	constexpr float BakedScale = 2.f * 1.64f;
	constexpr float ActorScale = 4.094f;
	constexpr float SunScale = 3.6875f;
	/** Custom primitive data 6: an xEmitter's mesh particle (LightParticle). */
	constexpr int32 ParticleBit = 1 << 19;
	bool IsParticle(const UPrimitiveComponent& Comp)
	{
		const TArray<float>& Data = Comp.GetCustomPrimitiveData().Data;
		return Data.Num() > 6 && (int32(Data[6]) & ParticleBit) != 0;
	}

	/** Most lights drawn on the level at the same time. */
	constexpr int32 MaxVolumes = 32;
	/** UE2 lights a sector of terrain with the first eight lights that move it finds. */
	constexpr int32 MaxTerrainLights = 8;
	/** Seconds for a light to appear or vanish on an actor (measured). */
	constexpr float FadeTime = 0.36f;
	/** bDramaticLighting favours the level's own lights to those that appear in the game (see FTracked::FReach). */
	constexpr float LevelDrama = 1.2f;

	TSharedPtr<FJsonObject> Child(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return Obj.IsValid() && Obj->TryGetObjectField(Field, Out) ? *Out : nullptr;
	}

	const TArray<TSharedPtr<FJsonValue>>& List(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field)
	{
		static const TArray<TSharedPtr<FJsonValue>> Empty;
		const TArray<TSharedPtr<FJsonValue>>* Out = nullptr;
		return Obj.IsValid() && Obj->TryGetArrayField(Field, Out) ? *Out : Empty;
	}

	double Number(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, double Default)
	{
		double Out = Default;
		if (Obj.IsValid())
		{
			Obj->TryGetNumberField(Field, Out);
		}
		return Out;
	}

	bool Flag(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field)
	{
		bool bOut = false;
		return Obj.IsValid() && Obj->TryGetBoolField(Field, bOut) && bOut;
	}

	/** Radius of the bounding sphere UE2 has for a mesh, in cm: stored in it for skeletal ones, that of the box for others. */
	double SizeOf(const UMeshComponent& Comp)
	{
		const double Scale = Comp.GetComponentScale().GetAbsMax();
		if (const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(&Comp))
		{
			return Skinned->GetSkinnedAsset() ? ArenaRuntimeSkeletal::GetRenderRadius(Skinned->GetSkinnedAsset()) * Scale * ArenaUE2World::Scale : 0.0;
		}
		const UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(&Comp);
		return Static && Static->GetStaticMesh() ? Static->GetStaticMesh()->GetBounds().BoxExtent.Size() * Scale : Comp.Bounds.SphereRadius;
	}

	/**
	 * Where UE2 looks for the lights of an actor: in the middle of the bounds it knows of its mesh. Of a skeletal mesh that is the
	 * centre of the sphere stored with it, counted from the root bone of the current pose. (Measured with vehicles, turrets and
	 * players in several poses, step by step out of a sunlit floor.) The weapon in the player's hands is not drawn with the
	 * level, so UE2 never learns where its root bone is: there the centre counts alone (eight weapons, step by step into a wall).
	 */
	FVector LightPointOf(const UPrimitiveComponent& Comp, bool bInHands = false)
	{
		const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(&Comp);
		if (const USkinnedAsset* Mesh = Skinned ? Skinned->GetSkinnedAsset() : nullptr)
		{
			const TArray<FTransform>& Pose = Skinned->GetComponentSpaceTransforms();
			const FVector Root = bInHands ? FVector::ZeroVector : (Pose.Num() > 0 ? Pose[0] : Mesh->GetRefSkeleton().GetRefBonePose()[0]).GetLocation();
			return Skinned->GetComponentTransform().TransformPosition(ArenaRuntimeSkeletal::GetRenderCenter(Mesh) + Root);
		}
		return AArenaSkybox::GetPlacedBounds(Comp).Origin;
	}

	bool CanDraw()
	{
		return FApp::CanEverRender() && !IsRunningDedicatedServer();
	}
}

UArenaBakedLightSubsystem* UArenaBakedLightSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContext, EGetWorldErrorMode::ReturnNull) : nullptr;
	return World ? World->GetSubsystem<UArenaBakedLightSubsystem>() : nullptr;
}

const FName UArenaBakedLightSubsystem::OverlayTag(TEXT("ArenaUE2Overlay"));

bool UArenaBakedLightSubsystem::IsActive(const UObject* WorldContext)
{
	const UArenaBakedLightSubsystem* Light = Get(WorldContext);
	return Light && Light->bActive;
}

bool UArenaBakedLightSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UArenaBakedLightSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UArenaBakedLightSubsystem, STATGROUP_Tickables);
}

void UArenaBakedLightSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld(); World && SpawnHandle.IsValid())
	{
		World->RemoveOnActorSpawnedHandler(SpawnHandle);
	}
	SpawnHandle.Reset();
	PictureView.Reset();
	if (bActive)
	{
		ArenaRayTracing::SetBakedLevel(false);
	}
	bActive = false;
	Super::Deinitialize();
}

FVector3f UArenaBakedLightSubsystem::HueColor(double Hue, double Saturation)
{
	const FVector3d H = Hue < 86.0 ? FVector3d((85.0 - Hue) / 85.0, Hue / 85.0, 0.0)
		: Hue < 171.0 ? FVector3d(0.0, (170.0 - Hue) / 85.0, (Hue - 85.0) / 85.0) : FVector3d((Hue - 170.0) / 85.0, 0.0, (255.0 - Hue) / 84.0);
	const double S = FMath::Clamp(Saturation / 255.0, 0.0, 1.0);
	return FVector3f(H + S * (FVector3d::OneVector - H));
}

FVector3f UArenaBakedLightSubsystem::AmbientColor(double Hue, double Saturation, double Brightness)
{
	// (fitted to the ambient texels of 15 stock maps, see Convert/ArenaConvLevel.cpp LightHsv)
	const double B = Brightness * 1.4 / 255.0;
	const FVector3f Color = HueColor(Hue, Saturation) * float(FMath::Clamp(B * 0.7 / (0.01 + FMath::Sqrt(B)), 0.0, 1.0));
	// (UE2 adds it to the light as whole bytes, and the renderer doubles that)
	const auto Light = [](float V) { return 2.f / 255.f * FMath::FloorToFloat(V * 255.f); };
	return FVector3f(Light(Color.X), Light(Color.Y), Light(Color.Z));
}

bool UArenaBakedLightSubsystem::Begin(const TSharedPtr<FJsonObject>& Map, const FString& MapDir)
{
	using namespace ArenaBakedLightLocal;
	const TSharedPtr<FJsonObject> Info = Child(Map, TEXT("lighting"));
	FString File;
	if (bActive || !CanDraw() || CVarBakedLighting.GetValueOnGameThread() == 0 || !Info.IsValid() || !Info->TryGetStringField(TEXT("file"), File) || File.IsEmpty())
	{
		return false;
	}
	const bool bAny = Flag(Info, TEXT("bsp")) || Number(Info, TEXT("lit_meshes"), 0.0) > 0.0 || Number(Info, TEXT("lit_terrains"), 0.0) > 0.0;
	Collection = LoadCollection();
	UMaterialParameterCollectionInstance* Parameters = GetParameters();
	if (!bAny || !Parameters || !FFileHelper::LoadFileToArray(Bin, *(MapDir / File), FILEREAD_Silent) || Bin.Num() < 4 || FMemory::Memcmp(Bin.GetData(), "ALT1", 4) != 0)
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("BakedLight: %s has no usable baked light (%s)"), *MapDir, !bAny ? TEXT("never lit") : !Parameters ? TEXT("MPC_UE2 missing") : *File);
		Bin.Empty();
		return false;
	}

	int32 NumAtlases = 0;
	for (const TSharedPtr<FJsonValue>& V : List(Info, TEXT("atlases")))
	{
		const TSharedPtr<FJsonObject> A = V->AsObject();
		FString Format;
		UTexture2D* Tex = nullptr;
		const int32 W = int32(Number(A, TEXT("width"), 0.0)), H = int32(Number(A, TEXT("height"), 0.0));
		if (A.IsValid() && A->TryGetStringField(TEXT("format"), Format) && W >= 4 && H >= 4 && W <= 4096 && H <= 4096)
		{
			const EPixelFormat Pixel = Format == TEXT("DXT1") ? PF_DXT1 : Format == TEXT("DXT3") ? PF_DXT3 : PF_DXT5;
			FTexturePlatformData* PD = new FTexturePlatformData();
			PD->SizeX = W;
			PD->SizeY = H;
			PD->PixelFormat = Pixel;
			int32 MW = W, MH = H;
			for (const TSharedPtr<FJsonValue>& M : List(A, TEXT("mips")))
			{
				const TArray<TSharedPtr<FJsonValue>>* Range = nullptr;
				const int64 Wanted = int64(FMath::DivideAndRoundUp(MW, 4)) * FMath::DivideAndRoundUp(MH, 4) * (Pixel == PF_DXT1 ? 8 : 16);
				if (!M->TryGetArray(Range) || Range->Num() != 2)
				{
					break;
				}
				const int64 Offset = int64((*Range)[0]->AsNumber()), Size = int64((*Range)[1]->AsNumber());
				if (Size != Wanted || Offset < 0 || Offset + Size > Bin.Num())
				{
					break;
				}
				FTexture2DMipMap* Mip = new FTexture2DMipMap(MW, MH, 1);
				PD->Mips.Add(Mip);
				Mip->BulkData.Lock(LOCK_READ_WRITE);
				FMemory::Memcpy(Mip->BulkData.Realloc(Size), Bin.GetData() + Offset, Size);
				Mip->BulkData.Unlock();
				MW = FMath::Max(1, MW / 2);
				MH = FMath::Max(1, MH / 2);
			}
			if (PD->Mips.Num() > 0)
			{
				Tex = NewObject<UTexture2D>(this, NAME_None, RF_Transient);
				Tex->SetPlatformData(PD);
				Tex->SRGB = false; // light, multiplied in gamma space by the materials
				Tex->LODGroup = TEXTUREGROUP_Lightmap;
				Tex->NeverStream = true;
				Tex->AddressX = TA_Clamp;
				Tex->AddressY = TA_Clamp;
				Tex->UpdateResource();
				++NumAtlases;
			}
			else
			{
				delete PD;
			}
		}
		Atlases.Add(Tex);
	}

	// the level's lights, for what has no baked light
	const TSharedPtr<FJsonObject> Defaults = Child(Map, TEXT("class_defaults"));
	TMap<int32, TSharedPtr<FJsonObject>> Actors;
	TMap<FString, FVector3f> InfoAmbient;
	for (const TSharedPtr<FJsonValue>& V : List(Map, TEXT("actors")))
	{
		const TSharedPtr<FJsonObject> A = V->AsObject();
		Actors.Add(int32(Number(A, TEXT("index"), -1.0)), A);
		FString Class;
		const TSharedPtr<FJsonObject> P = Child(A, TEXT("properties"));
		if (!A.IsValid() || !A->TryGetStringField(TEXT("class"), Class) || !(Class == TEXT("LevelInfo") || Class.Contains(TEXT("ZoneInfo"))))
		{
			continue;
		}
		const FVector3f Ambient = AmbientColor(Number(P, TEXT("AmbientHue"), 0.0), Number(P, TEXT("AmbientSaturation"), 255.0), Number(P, TEXT("AmbientBrightness"), 0.0));
		FString Name;
		if (Class == TEXT("LevelInfo"))
		{
			LevelAmbient = Ambient;
			LightScale = float(Number(P, TEXT("Brightness"), 1.0));
		}
		else if (A->TryGetStringField(TEXT("name"), Name))
		{
			InfoAmbient.Add(Name, Ambient);
		}
	}
	if (UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this))
	{
		const TSharedPtr<FJsonObject> Tree = Child(Child(Map, TEXT("bsp")), TEXT("tree"));
		FString TreeFile;
		if (Tree.IsValid() && Tree->TryGetStringField(TEXT("file"), TreeFile))
		{
			Zones->LoadBspTree(MapDir / TreeFile, Tree);
		}
		for (const FString& Zone : Zones->GetZoneActorNames())
		{
			const FVector3f* Ambient = InfoAmbient.Find(Zone);
			ZoneAmbient.Add(Ambient ? *Ambient : LevelAmbient);
		}
	}
	for (const TSharedPtr<FJsonValue>& V : List(Child(Map, TEXT("markers")), TEXT("lights")))
	{
		const TSharedPtr<FJsonObject> L = V->AsObject();
		FString Class, Effect;
		if (!L.IsValid() || !L->TryGetStringField(TEXT("class"), Class))
		{
			continue;
		}
		L->TryGetStringField(TEXT("light_effect"), Effect);
		const TSharedPtr<FJsonObject> Actor = Actors.FindRef(int32(Number(L, TEXT("actor_index"), -1.0)));
		const FArenaUE2Props P = FArenaUE2Props::Merge(Child(Defaults, *Class), Child(Actor, TEXT("properties")));
		const double Brightness = Number(L, TEXT("brightness"), 0.0);
		if (Brightness <= 0.0)
		{
			continue;
		}
		FString Type;
		L->TryGetStringField(TEXT("light_type"), Type);
		FArenaUE2Light Desc;
		Desc.Type = FArenaUE2Light::ParseType(Type);
		Desc.Type = Desc.Type == FArenaUE2Light::EType::None ? FArenaUE2Light::EType::Steady : Desc.Type;
		Desc.Effect = Flag(L, TEXT("sunlight")) ? FArenaUE2Light::EEffect::Sun : FArenaUE2Light::ParseEffect(Effect);
		Desc.Hue = float(Number(L, TEXT("hue"), 0.0));
		Desc.Saturation = float(Number(L, TEXT("saturation"), 255.0));
		Desc.Brightness = float(Brightness);
		Desc.Radius = float(Number(L, TEXT("radius"), 64.0));
		Desc.Cone = float(Number(L, TEXT("cone"), 128.0));
		Desc.Period = float(P.Num(TEXT("LightPeriod"), 32.0));
		Desc.Phase = float(P.Num(TEXT("LightPhase"), 0.0));
		FLight Light = MakeLight(Desc, FArenaUE2Props::ToVector(L->TryGetField(TEXT("location"))), P.Rot(TEXT("Rotation")).Vector());
		if (Effect == TEXT("Negative"))
		{
			Light.Color *= -1.f;
		}
		Light.bSpecialLit = P.Bool(TEXT("bSpecialLit"));
		Light.Actor = int32(Number(L, TEXT("actor_index"), -1.0));
		if (Flag(L, TEXT("dynamic")))
		{
			// not in the baked light: it shines on the level and on what takes moving lights
			AddSource().Light = Light;
		}
		else
		{
			Lights.Add(Light);
		}
	}
	// other actors shine too (LightType): emitters in lamps, which are neither bStatic nor bDynamicLight, but bNoDelete
	for (const TSharedPtr<FJsonValue>& V : List(Map, TEXT("actors")))
	{
		const TSharedPtr<FJsonObject> A = V->AsObject();
		FString Class;
		if (!A.IsValid() || !A->TryGetStringField(TEXT("class"), Class)
			|| List(A, TEXT("class_chain")).ContainsByPredicate([](const TSharedPtr<FJsonValue>& C) { return C->AsString() == TEXT("Light"); }))
		{
			continue;
		}
		const FArenaUE2Props P = FArenaUE2Props::Merge(Child(Defaults, *Class), Child(A, TEXT("properties")));
		FArenaUE2Light Desc;
		Desc.Type = FArenaUE2Light::ParseType(int32(P.Num(TEXT("LightType"))));
		Desc.Brightness = float(P.Num(TEXT("LightBrightness")));
		const bool bDynamic = P.Bool(TEXT("bDynamicLight"));
		if (Desc.Type == FArenaUE2Light::EType::None || Desc.Brightness <= 0.f || !(bDynamic || P.Bool(TEXT("bStatic")) || P.Bool(TEXT("bNoDelete"))))
		{
			continue;
		}
		const int32 Effect = int32(P.Num(TEXT("LightEffect")));
		Desc.Effect = FArenaUE2Light::ParseEffect(Effect);
		Desc.Hue = float(P.Num(TEXT("LightHue")));
		Desc.Saturation = float(P.Num(TEXT("LightSaturation")));
		Desc.Radius = float(P.Num(TEXT("LightRadius")));
		Desc.Cone = float(P.Num(TEXT("LightCone")));
		Desc.Period = float(P.Num(TEXT("LightPeriod")));
		Desc.Phase = float(P.Num(TEXT("LightPhase")));
		FLight Light = MakeLight(Desc, FArenaUE2Props::ToVector(A->TryGetField(TEXT("location"))), P.Rot(TEXT("Rotation")).Vector());
		if (Effect == 19) // LE_Negative
		{
			Light.Color *= -1.f;
		}
		Light.bSpecialLit = P.Bool(TEXT("bSpecialLit"));
		Light.Actor = int32(Number(A, TEXT("index"), -1.0));
		if (bDynamic)
		{
			AddSource().Light = Light;
		}
		else
		{
			Lights.Add(Light);
		}
	}

	if (const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this); Zones && Zones->HasBspTree())
	{
		for (FLight& Light : Lights)
		{
			const int32 Zone = Light.Desc.Effect == FArenaUE2Light::EEffect::Sun ? Zones->GetZoneNumberAt(Light.Location) : INDEX_NONE;
			Light.Zone = Zones->IsSkyZone(Zone) ? INDEX_NONE : Zone;
		}
	}

	bActive = true;
	ArenaRayTracing::SetBakedLevel(true);
	Parameters->SetScalarParameterValue(TEXT("Baked"), 1.f);
#if !OPENUT2K4_SERVER_BINARY
	Picture = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/UT2004/M_ArenaUE2Picture.M_ArenaUE2Picture"));
	if (Picture)
	{
		PictureView = FSceneViewExtensions::NewExtension<FPicture>(GetWorld(), Picture);
	}
#endif
	SpawnHandle = GetWorld()->AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateUObject(this, &UArenaBakedLightSubsystem::Track));
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		Track(*It);
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("BakedLight: %d lightmap atlases, %d lit meshes, %d lit terrains, %d lights, %d of them moving"), NumAtlases,
		int32(Number(Info, TEXT("lit_meshes"), 0.0)), int32(Number(Info, TEXT("lit_terrains"), 0.0)), Lights.Num() + Sources.Num(), Sources.Num());
	return true;
}

UTexture2D* UArenaBakedLightSubsystem::GetAtlas(int32 Index) const
{
	return Atlases.IsValidIndex(Index) ? Atlases[Index].Get() : nullptr;
}

bool UArenaBakedLightSubsystem::GetColors(const TSharedPtr<FJsonObject>& Record, TArray<FColor>& OutColors) const
{
	using namespace ArenaBakedLightLocal;
	const TSharedPtr<FJsonObject> Range = Child(Record, TEXT("baked_light"));
	const int64 Offset = int64(Number(Range, TEXT("offset"), -1.0)), Count = int64(Number(Range, TEXT("count"), 0.0));
	if (!bActive || Offset < 4 || Count <= 0 || Count > MAX_int32 / 4 || Offset + Count * 4 > Bin.Num())
	{
		return false;
	}
	OutColors.SetNumUninitialized(int32(Count));
	const uint8* Src = Bin.GetData() + Offset; // red, green, blue, alpha
	for (int64 i = 0; i < Count; ++i, Src += 4)
	{
		OutColors[i] = FColor(Src[0], Src[1], Src[2], Src[3]);
	}
	return true;
}

TConstArrayView<uint8> UArenaBakedLightSubsystem::GetBytes(int64 Offset, int64 Num) const
{
	return Offset >= 0 && Num > 0 && Offset + Num <= Bin.Num() ? MakeConstArrayView(Bin.GetData() + Offset, int32(Num)) : TConstArrayView<uint8>();
}

FLinearColor UArenaBakedLightSubsystem::GetAmbient(const TSharedPtr<FJsonObject>& Record)
{
	const TArray<TSharedPtr<FJsonValue>>& A = ArenaBakedLightLocal::List(Record, TEXT("ambient"));
	// (whole bytes that the renderer doubles, see AmbientColor)
	const auto Light = [](const TSharedPtr<FJsonValue>& V) { return 2.f / 255.f * FMath::FloorToFloat(float(V->AsNumber()) * 255.f); };
	return A.Num() == 3 ? FLinearColor(Light(A[0]), Light(A[1]), Light(A[2])) : FLinearColor::Black;
}

void UArenaBakedLightSubsystem::SetBaked(UPrimitiveComponent* Comp, EArenaSurfaceKind Kind, const FLinearColor& Ambient)
{
	if (bActive && Comp)
	{
		// (-1: the light comes from a lightmap)
		const float Data[8] = { 1.f, Ambient.R, Ambient.G, Ambient.B, Kind == EArenaSurfaceKind::Bsp ? -1.f : 0.f, 1.f, 0.f, ArenaBakedLightLocal::KindData(*Comp, Kind) };
		Comp->SetCustomPrimitiveDataFloatArray(0, MakeArrayView(Data));
		if (Kind == EArenaSurfaceKind::Terrain)
		{
			FReceiver& R = Receivers.AddDefaulted_GetRef();
			R.Comp = Comp;
			R.Kind = Kind;
			R.Box = Comp->CalcBounds(Comp->GetComponentTransform()).GetBox();
			R.MaxLights = ArenaBakedLightLocal::MaxTerrainLights;
		}
	}
}

void UArenaBakedLightSubsystem::SetFullBright(UPrimitiveComponent* Comp, EArenaSurfaceKind Kind)
{
	if (bActive && Comp)
	{
		const float Data[8] = { 2.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, ArenaBakedLightLocal::KindData(*Comp, Kind) };
		Comp->SetCustomPrimitiveDataFloatArray(0, MakeArrayView(Data));
	}
}

void UArenaBakedLightSubsystem::ClearFullBright(UPrimitiveComponent& Comp)
{
	if (const TArray<float>& Data = Comp.GetCustomPrimitiveData().Data; Data.Num() > 0 && Data[0] == 2.f)
	{
		Comp.SetCustomPrimitiveDataFloat(0, 0.f);
	}
}

bool UArenaBakedLightSubsystem::ShowPreview(UPrimitiveComponent& Comp)
{
	const float Data[8] = { 2.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, float(EArenaSurfaceKind::Preview) };
	Comp.SetCustomPrimitiveDataFloatArray(0, MakeArrayView(Data));
	UWorld* World = Comp.GetWorld();
	const UArenaBakedLightSubsystem* Level = World ? World->GetSubsystem<UArenaBakedLightSubsystem>() : nullptr;
	if (Level && Level->bActive)
	{
		return true;
	}
	// (nothing else is drawn in the world of the main menu)
	UMaterialParameterCollection* Values = World && World->GetAuthGameMode<AArenaMenuGameMode>() ? ArenaBakedLightLocal::LoadCollection() : nullptr;
	UMaterialParameterCollectionInstance* Parameters = Values ? World->GetParameterCollectionInstance(Values) : nullptr;
	return Parameters && Parameters->SetScalarParameterValue(TEXT("Baked"), 1.f);
}

void UArenaBakedLightSubsystem::SetKind(UPrimitiveComponent* Comp, EArenaSurfaceKind Kind)
{
	if (bActive && Comp)
	{
		Comp->SetCustomPrimitiveDataFloat(7, ArenaBakedLightLocal::KindData(*Comp, Kind));
		if (AActor* Owner = Comp->GetOwner(); Owner && Kind == EArenaSurfaceKind::Sky)
		{
			SkyActors.Add(Owner);
		}
	}
}

void UArenaBakedLightSubsystem::SetFog(bool bSky, const FLinearColor& Color, float Start, float End)
{
	if (UMaterialParameterCollectionInstance* Parameters = bActive ? GetParameters() : nullptr)
	{
		const float Size = bSky ? float(AArenaSkybox::Distance) : 1.f;
		Parameters->SetVectorParameterValue(bSky ? TEXT("SkyFogColor") : TEXT("FogColor"), Color);
		Parameters->SetVectorParameterValue(bSky ? TEXT("SkyFogRange") : TEXT("FogRange"), FLinearColor(Start * Size, 1.f / (FMath::Max(End - Start, 1.f) * Size), 0.f));
	}
}

void UArenaBakedLightSubsystem::SetSkyTurn(const FQuat& Turn)
{
	if (UMaterialParameterCollectionInstance* Parameters = bActive ? GetParameters() : nullptr)
	{
		Parameters->SetVectorParameterValue(TEXT("SkyTurn"), FLinearColor(float(Turn.X), float(Turn.Y), float(Turn.Z), float(Turn.W)));
	}
}

UMaterialParameterCollectionInstance* UArenaBakedLightSubsystem::GetParameters() const
{
	return Collection ? GetWorld()->GetParameterCollectionInstance(Collection) : nullptr;
}

void UArenaBakedLightSubsystem::LightActorMesh(UStaticMeshComponent* Comp, const TSharedPtr<FJsonObject>& Record, const FString& MeshPath)
{
	if (!bActive || !Comp)
	{
		return;
	}
	if (UArenaDrawOrder* Order = UArenaDrawOrder::Get(this))
	{
		Order->AddActorMesh(*Comp, Record);
	}
	const FArenaActorLook Look = ArenaUE2Looks::LookOfRecord(Record);
	const EArenaSurfaceKind Kind = Look.bDynamicLights ? (Look.bProjectors ? EArenaSurfaceKind::StaticMesh : EArenaSurfaceKind::NoProjectors)
		: Look.bProjectors ? EArenaSurfaceKind::NoMovingLights : EArenaSurfaceKind::Plain;
	TArray<FColor> Colors;
	if (Look.bUnlit)
	{
		SetFullBright(Comp, Kind);
	}
	else if (GetColors(Record, Colors) && ArenaRuntimeContent::SetVertexColors(Comp, MeshPath, Colors))
	{
		const FVector3f Ambient = GetAmbientIn(Comp->CalcBounds(Comp->GetComponentTransform()).GetBox());
		const float Glow = Look.GetGlow(GetWorld()->GetTimeSeconds());
		SetBaked(Comp, Kind, FLinearColor(Ambient.X + Glow, Ambient.Y + Glow, Ambient.Z + Glow));
		if (Look.bDynamicLights)
		{
			FReceiver& R = Receivers.AddDefaulted_GetRef();
			R.Comp = Comp;
			R.Kind = Kind;
			R.Box = Comp->CalcBounds(Comp->GetComponentTransform()).GetBox();
			R.Size = ArenaBakedLightLocal::SizeOf(*Comp);
			R.MaxLights = FMath::Min(int32(Look.MaxLights), FArenaActorLight::MaxLights);
			R.bSpecialLit = Look.bSpecialLit;
		}
		if (Look.Glow == 255)
		{
			Pulsing.Emplace(Comp, Ambient);
		}
	}
	else if (AActor* Owner = Comp->GetOwner())
	{
		MapLooks.Add(Owner, Look);
	}
}

// ---------------------------------------------------------------------------------------------
// Actors without baked light
// ---------------------------------------------------------------------------------------------

UArenaBakedLightSubsystem::FLight UArenaBakedLightSubsystem::MakeLight(const FArenaUE2Light& Desc, const FVector& Location, const FVector& Direction) const
{
	FLight Light;
	Light.Desc = Desc;
	Light.Location = Location;
	Light.Direction = Direction;
	Light.Color = HueColor(Desc.Hue, Desc.Saturation) * (Desc.Brightness / 255.f * LightScale);
	Light.Radius = float(25.0 * (Desc.Radius + 1.0) * ArenaUE2World::Scale);
	Light.ConeCos = FMath::Cos(Desc.Cone / 256.f * UE_HALF_PI);
	return Light;
}

float UArenaBakedLightSubsystem::Attenuate(const FLight& Light, const FVector& Point, FVector& OutDir)
{
	using EEffect = FArenaUE2Light::EEffect;
	if (Light.Desc.Effect == EEffect::Sun)
	{
		OutDir = -Light.Direction;
		return Light.Share;
	}
	const FVector To = Light.Location - Point;
	const double DistSq = To.SizeSquared();
	if (DistSq >= FMath::Square(double(Light.Radius)))
	{
		return 0.f;
	}
	const double Dist = FMath::Sqrt(DistSq);
	OutDir = Dist > 0.01 ? To / Dist : FVector::UpVector;
	const double A = Dist / Light.Radius;
	double Strength = Light.Desc.Effect == EEffect::Quadratic ? 0.05 / FMath::Max(A * A, 1e-4) : (2.0 * A - 3.0) * A * A + 1.0;
	if (Light.Desc.Effect == EEffect::Spot)
	{
		const double Cos = -(OutDir | Light.Direction);
		Strength *= Cos > Light.ConeCos ? Cos * Cos : 0.0;
	}
	return float(Strength) * Light.Share;
}

FVector3f FArenaActorLight::FBeam::At(const FVector& Point, FVector3f& OutDir, float& OutDistance) const
{
	if (bSun)
	{
		OutDir = FVector3f(Place);
		OutDistance = 0.f;
		return Color;
	}
	const FVector To = Place - Point;
	OutDistance = FMath::Max(float(To.Size()), 8.f);
	OutDir = FVector3f(To.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector));
	const float Weakness = Flat + Slope * OutDistance;
	return Color / (bQuadratic ? Weakness * Weakness : Weakness);
}

float FArenaActorLight::FBeam::GetCone(const FVector3f& Dir) const
{
	const float Cos = -(Dir | FVector3f(Axis));
	return Cone <= 0.f ? 1.f : Cos > FMath::Cos(Cone / 256.f * UE_HALF_PI) ? Cos * Cos : 0.f;
}

float UArenaBakedLightSubsystem::Shine(const FLight& Light, const FVector& Centre, double Size, float Boost, FArenaActorLight::FBeam& Out, const FArenaActorLook* Look)
{
	using namespace ArenaBakedLightLocal;
	using EEffect = FArenaUE2Light::EEffect;
	const EEffect Effect = Light.Desc.Effect;
	Out = FArenaActorLight::FBeam();
	if (Boost <= 0.f || Light.Share <= 0.f)
	{
		return 0.f;
	}
	Out.Color = Light.Color * (Light.Share * Boost * (Effect == EEffect::Sun ? SunScale : ActorScale));
	if (Effect == EEffect::Sun)
	{
		Out.bSun = true;
		Out.Place = -Light.Direction;
		return Out.Color.GetAbsMax();
	}
	const FVector To = Light.Location - Centre;
	const double Distance = To.Size(), Reach = double(Light.Radius) * Boost;
	Size = FMath::Max(Size, 1.0);
	if (Distance - Size >= Light.Radius)
	{
		return 0.f;
	}
	Out.Place = Light.Location;
	if (Effect == EEffect::Quadratic)
	{
		Out.bQuadratic = true;
		Out.Flat = 0.f;
		Out.Slope = float(FMath::Sqrt(20.0) / Reach); // 0.05 / (distance / reach)^2
	}
	else
	{
		// UE2 has a smooth falloff in mind, but its vertex lights only know 1 / (a + b * distance): it fits a and b at the near
		// and the far end of the actor (measured on spheres and boxes of all sizes: ArenaReferenceView.cpp)
		const auto Weakness = [Reach](double D)
		{
			const double A = D / Reach;
			return A < 1.0 ? 1.0 / FMath::Max((2.0 * A - 3.0) * A * A + 1.0, 0.007) : 1e6;
		};
		double Near = FMath::Max(Distance - Size, 0.1 * Reach), Far = FMath::Max(Distance + Size, Near + 1.0);
		if (Look && Look->LocalSize > 0.f)
		{
			// (measured on water, cloth and particles: most lamps are out of the reach of such a place)
			const double Apart = FVector::Dist(Light.Location, Look->LocalCentre);
			Near = FMath::Clamp(Apart - Look->LocalSize, 0.1 * Light.Radius, 0.95 * Light.Radius);
			Far = FMath::Max(Apart + Look->LocalSize, Near + 1.0);
		}
		if (Near >= Reach)
		{
			return 0.f;
		}
		const double AtNear = Weakness(Near), Slope = (Weakness(Far) - AtNear) / (Far - Near), Flat = AtNear - Slope * Near;
		Out.Flat = float(FMath::Max(Flat, 0.0));
		Out.Slope = float(Flat < 0.0 ? AtNear / Near : Slope);
	}
	if (Effect == EEffect::Spot)
	{
		Out.Axis = Light.Direction;
		Out.Cone = FMath::Max(Light.Desc.Cone, 1.f);
	}
	FVector3f Dir;
	float Dist = 0.f;
	return Out.At(Centre, Dir, Dist).GetAbsMax();
}

float UArenaBakedLightSubsystem::Rank(const FLight& Light, const FVector& Centre, double Size)
{
	using EType = FArenaUE2Light::EType;
	using EEffect = FArenaUE2Light::EEffect;
	const FArenaUE2Light& Desc = Light.Desc;
	// Measured by letting two lights compete for one place. Neither the colour nor the pulse of a light matters, and one that
	// flickers keeps its place while it is dark.
	const bool bFlickers = Desc.Type == EType::Blink || Desc.Type == EType::Flicker || Desc.Type == EType::Strobe;
	if (Light.Share <= 0.f && !bFlickers)
	{
		return 0.f;
	}
	const float Brightness = Desc.Course.Num() > 0 ? Desc.Brightness * Light.Share : Desc.Brightness;
	if (Desc.Effect == EEffect::Sun)
	{
		return 1e6f * Brightness;
	}
	const FVector To = Light.Location - Centre;
	if (Desc.Effect == EEffect::Spot && -(To.GetSafeNormal(UE_SMALL_NUMBER, -Light.Direction) | Light.Direction) < FMath::Square(1.0 - Desc.Cone / 256.0))
	{
		return 0.f;
	}
	return Brightness * float(FMath::Max(0.0, 1.0 - To.SizeSquared() / FMath::Square(double(Light.Radius) + Size)));
}

void UArenaBakedLightSubsystem::LogLights(const FVector& Place, double Within) const
{
	constexpr double Scale = ArenaUE2World::Scale;
	for (const FTracked& T : Tracked)
	{
		const AActor* Actor = T.Actor.Get();
		if (!Actor || FVector::DistSquared(Actor->GetActorLocation(), Place) > FMath::Square(Within))
		{
			continue;
		}
		if (T.Comps.Num() == 0)
		{
			TInlineComponentArray<UMeshComponent*> Meshes(Actor);
			for (const UMeshComponent* Mesh : Meshes)
			{
				const TArray<float>& Data = Mesh->GetCustomPrimitiveData().Data;
				UE_LOG(LogOpenUT2k4, Display, TEXT("Lights on %s: none on %s, source %.0f%s"), *Actor->GetName(), *Mesh->GetName(), Data.Num() > 0 ? Data[0] : -1.f, Mesh->IsRegistered() ? TEXT("") : TEXT(", not there"));
			}
			continue;
		}
		UE_LOG(LogOpenUT2k4, Display, TEXT("Lights on %s at %s, sphere %.1f, up to %d:"), *Actor->GetName(), *(T.Traced / Scale).ToString(), T.Size / Scale, T.Look.MaxLights);
		const FZones Touched = GetZonesOf(T, T.Traced);
		TArray<TPair<float, FString>> Lines;
		for (int32 i = 0; i < Lights.Num(); ++i)
		{
			const FLight& L = Lights[i];
			FArenaActorLight::FBeam Beam;
			if (const float Weight = IsFor(L, T.Look.bSpecialLit, Touched) ? Rank(L, T.Traced, T.Size) : 0.f; Weight > 0.f)
			{
				const float Strength = Shine(L, T.Traced, T.Size, 1.f, Beam);
				const FTracked::FReach* Used = T.Lights.FindByPredicate([i](const FTracked::FReach& R) { return R.Light == i; });
				FString Blocker;
				const bool bReaches = !T.Look.bLineChecks || Reaches(L, T.Traced, Beam.bSun ? Beam.Place : FVector::ZeroVector, &Blocker);
				Lines.Emplace(Weight, FString::Printf(TEXT("  rank %.1f light %.3f %s hue %.0f sat %.0f b %.0f r %.0f %s%s"), Weight, Strength, *(L.Location / Scale).ToString(), L.Desc.Hue, L.Desc.Saturation,
					L.Desc.Brightness, L.Desc.Radius, Used ? *FString::Printf(TEXT("SHINES %.2f"), Used->Fade) : TEXT("-"),
					bReaches ? TEXT("") : *Blocker));
			}
		}
		Lines.Sort([](const TPair<float, FString>& A, const TPair<float, FString>& B) { return A.Key > B.Key; });
		for (int32 i = 0; i < Lines.Num() && i < 14; ++i)
		{
			UE_LOG(LogOpenUT2k4, Display, TEXT("%s"), *Lines[i].Value);
		}
	}
}

bool UArenaBakedLightSubsystem::Reaches(const FLight& Light, const FVector& Point, const FVector& Dir, FString* OutBlocker) const
{
	// Measured: UE2 only asks the level's own BSP, seen or invisible (many maps put an invisible brush into a hill or a tower
	// for this). No static mesh, no mover and no terrain keeps a light from what moves. An actor whose middle is in a wall
	// gets none of the level's lights, and a sun shines through the surfaces of the sky.
	const bool bSun = Light.Desc.Effect == FArenaUE2Light::EEffect::Sun;
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this);
	bool bSky = false;
	FVector At = Point;
	if (!Zones || !Zones->EntersSolid(Point, bSun ? Point + Dir * 200000.0 : Light.Location, bSky, At) || (bSun && bSky))
	{
		return true;
	}
	if (OutBlocker)
	{
		*OutBlocker = FString::Printf(TEXT(" (hidden by the level at %s)"), *(At / ArenaUE2World::Scale).ToString());
	}
	return false;
}

FVector3f UArenaBakedLightSubsystem::GetAmbientOf(const FZones& Touched) const
{
	bool bAny = false;
	FVector3f Brightest = FVector3f::ZeroVector;
	for (const int32 Zone : Touched)
	{
		if (Zone == 0) // (solid space: it does not count, although it belongs to the LevelInfo)
		{
			continue;
		}
		bAny = true;
		if (ZoneAmbient.IsValidIndex(Zone) && (ZoneAmbient[Zone] | FVector3f::OneVector) > (Brightest | FVector3f::OneVector))
		{
			Brightest = ZoneAmbient[Zone];
		}
	}
	return bAny ? Brightest : LevelAmbient;
}

FVector3f UArenaBakedLightSubsystem::GetAmbientIn(const FBox& Box) const
{
	FZones Touched;
	if (const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this))
	{
		Zones->GetZonesIn(Box, Touched);
	}
	return GetAmbientOf(Touched);
}

FBox UArenaBakedLightSubsystem::GetBoxOf(const FTracked& T, const FVector& Point) const
{
	FBox Box(ForceInit);
	for (const TWeakObjectPtr<UPrimitiveComponent>& Comp : T.Comps)
	{
		if (const UPrimitiveComponent* C = Comp.Get(); C && C->IsRegistered() && C->Bounds.SphereRadius > 0.0)
		{
			Box += AArenaSkybox::GetPlacedBounds(*C).GetBox();
		}
	}
	return Box.IsValid ? Box : FBox(Point, Point);
}

UArenaBakedLightSubsystem::FZones UArenaBakedLightSubsystem::GetZonesOf(const FTracked& T, const FVector& Point) const
{
	FZones Touched;
	if (const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this))
	{
		Zones->GetZonesIn(GetBoxOf(T, Point), Touched);
	}
	return Touched;
}

FArenaActorLight UArenaBakedLightSubsystem::GetLightAt(const FVector& Point) const
{
	FArenaActorLight Out;
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this);
	const FZones Touched = { Zones ? Zones->GetZoneNumberAt(Point) : 0 };
	Out.Ambient = GetAmbientOf(Touched);
	constexpr double Size = 40.0;
	struct FHit { float Rank; FArenaActorLight::FBeam Beam; int32 Light; };
	TArray<FHit, TInlineAllocator<32>> Found;
	for (int32 i = 0; i < Lights.Num(); ++i)
	{
		if (const float Place = IsFor(Lights[i], false, Touched) ? Rank(Lights[i], Point, Size) : 0.f; Place > 0.f)
		{
			FHit& Hit = Found.AddDefaulted_GetRef();
			Hit.Rank = Place;
			Hit.Light = i;
			Shine(Lights[i], Point, Size, 1.f, Hit.Beam);
		}
	}
	Found.Sort([](const FHit& A, const FHit& B) { return A.Rank > B.Rank; });
	for (int32 i = 0; i < Found.Num() && i < 24 && Out.Num < FArenaActorLight::MaxLights; ++i)
	{
		if (Reaches(Lights[Found[i].Light], Point, Found[i].Beam.bSun ? Found[i].Beam.Place : FVector::ZeroVector))
		{
			Out.Lights[Out.Num++] = Found[i].Beam;
		}
	}
	return Out;
}

FVector3f UArenaBakedLightSubsystem::GetSurfaceLight(const FVector& Point, const FVector& Normal) const
{
	FVector3f Out = FVector3f::ZeroVector;
	const UArenaWorldZoneSubsystem* Zones = UArenaWorldZoneSubsystem::Get(this);
	const FZones Touched = { Zones ? Zones->GetZoneNumberAt(Point + Normal) : 0 };
	for (const FLight& Light : Lights)
	{
		FVector Dir = FVector::UpVector;
		if (const float Strength = IsFor(Light, false, Touched) ? Attenuate(Light, Point, Dir) : 0.f; Strength > 0.f)
		{
			Out += Light.Color * (ArenaBakedLightLocal::BakedScale * Strength * FMath::Max(0.f, float(Dir | Normal)));
		}
	}
	return Out.ComponentMax(FVector3f::ZeroVector);
}

// ---------------------------------------------------------------------------------------------
// Lights that move or appear
// ---------------------------------------------------------------------------------------------

void UArenaBakedLightSubsystem::AddLight(const FArenaUE2Light& Light, const FVector& Location, const USceneComponent* Follow, FName Slot)
{
	if (!bActive || Light.Type == FArenaUE2Light::EType::None)
	{
		return;
	}
	const AActor* Owner = Follow ? Follow->GetOwner() : nullptr;
	FSource* Source = Slot.IsNone() || !Owner ? nullptr : Sources.FindByPredicate([&](const FSource& S) { return S.Slot == Slot && S.Actor == Owner; });
	if (!Source)
	{
		Source = &AddSource();
	}
	Source->Light = MakeLight(Light, Location);
	Source->Actor = Owner;
	Source->Follow = Follow;
	Source->bFollows = Follow != nullptr;
	Source->Slot = Slot;
	Source->Start = GetWorld()->GetTimeSeconds();
}

UArenaBakedLightSubsystem::FSource& UArenaBakedLightSubsystem::AddSource()
{
	FSource& Source = Sources.AddDefaulted_GetRef();
	Source.Id = --LastSource;
	return Source;
}

void UArenaBakedLightSubsystem::UpdateSources(double Now)
{
	for (int32 i = Sources.Num() - 1; i >= 0; --i)
	{
		FSource& S = Sources[i];
		const double Age = Now - S.Start;
		if (S.bOfActor)
		{
			const AActor* Actor = S.Actor.Get();
			if (!Actor)
			{
				Sources.RemoveAtSwap(i, EAllowShrinking::No);
				continue;
			}
			FArenaUE2Light Desc;
			const bool bShines = ArenaUE2Looks::LightOf(*Actor, Desc);
			S.Light = MakeLight(Desc, ArenaUE2Looks::LightPlaceOf(*Actor), Actor->GetActorForwardVector());
			S.Light.Share = bShines ? Desc.GetShare(Now, Age) : 0.f;
			continue;
		}
		if ((S.bFollows && !S.Follow.IsValid()) || (S.Light.Desc.Life > 0.f && Age > S.Light.Desc.Life))
		{
			Sources.RemoveAtSwap(i, EAllowShrinking::No);
			continue;
		}
		if (S.bFollows)
		{
			S.Light.Location = S.Follow->GetComponentLocation();
			S.Light.Direction = S.Follow->GetForwardVector();
		}
		S.Light.Share = S.Light.Desc.GetShare(Now, Age);
	}
}

bool UArenaBakedLightSubsystem::FReceiver::IsNear(const FLight& Light, double More) const
{
	// UE2 compares the boxes of a light and a terrain sector, and the bounding spheres of all others
	const double Reach = Light.Radius + More;
	return Kind == EArenaSurfaceKind::Terrain ? Box.ExpandBy(Reach).IsInside(Light.Location)
		: FVector::DistSquared(Box.GetCenter(), Light.Location) < FMath::Square(Reach + Size);
}

void UArenaBakedLightSubsystem::LightReceivers()
{
	// how far a light moves before the parts of the level around it are looked for again
	constexpr double Margin = 400.0;
	struct FHit { int32 Receiver; int32 Source; float Rank; };
	TArray<FHit, TInlineAllocator<256>> Hits;
	for (int32 i = 0; i < Sources.Num(); ++i)
	{
		FSource& S = Sources[i];
		const FLight& L = S.Light;
		if (L.Share <= 0.f || L.Color.GetAbsMax() <= 0.f)
		{
			continue;
		}
		if (S.NearOf != Receivers.Num() || S.NearRadius != L.Radius || FVector::DistSquared(S.NearPlace, L.Location) > FMath::Square(Margin))
		{
			S.NearOf = Receivers.Num();
			S.NearRadius = L.Radius;
			S.NearPlace = L.Location;
			S.Near.Reset();
			for (int32 R = 0; R < Receivers.Num(); ++R)
			{
				if (Receivers[R].IsNear(L, Margin))
				{
					S.Near.Add(R);
				}
			}
		}
		for (const int32 R : S.Near)
		{
			const FReceiver& Part = Receivers[R];
			if (L.bSpecialLit == Part.bSpecialLit && Part.IsNear(L, 0.0))
			{
				const float Place = Part.Kind == EArenaSurfaceKind::Terrain ? 1.f : Rank(L, Part.Box.GetCenter(), Part.Size);
				if (Place > 0.f)
				{
					Hits.Add({ R, i, Place });
				}
			}
		}
	}
	Hits.StableSort([](const FHit& A, const FHit& B) { return A.Receiver != B.Receiver ? A.Receiver < B.Receiver : A.Rank > B.Rank; });
	const TArray<int32> Before = MoveTemp(LitReceivers);
	LitReceivers.Reset();
	for (const int32 R : Before)
	{
		Receivers[R].bLit = false;
	}
	for (int32 First = 0, End = 0; First < Hits.Num(); First = End)
	{
		const int32 Index = Hits[First].Receiver;
		FReceiver& Part = Receivers[Index];
		while (End < Hits.Num() && Hits[End].Receiver == Index)
		{
			++End;
		}
		UPrimitiveComponent* Comp = Part.Comp.Get();
		const EArenaSurfaceKind Kind = Comp ? EArenaSurfaceKind(int32(Comp->GetCustomPrimitiveData().Data[7]) & 15) : Part.Kind;
		if (!Comp || (Part.Kind == EArenaSurfaceKind::Terrain && Kind != Part.Kind))
		{
			continue; // (terrain of the sky zone: the shader does not know it as terrain)
		}
		FArenaActorLight Light;
		for (int32 i = First; i < End && Light.Num < Part.MaxLights; ++i)
		{
			const FLight& L = Sources[Hits[i].Source].Light;
			FArenaActorLight::FBeam& Beam = Light.Lights[Light.Num];
			if (Part.Kind == EArenaSurfaceKind::Terrain)
			{
				Beam.Place = L.Location;
				Beam.Color = L.Color * (L.Share * ArenaBakedLightLocal::ActorScale);
				Beam.GroundRadius = L.Radius;
				Beam.bQuadratic = L.Desc.Effect == FArenaUE2Light::EEffect::Quadratic;
				Beam.Axis = L.Direction;
				Beam.Cone = L.Desc.Effect == FArenaUE2Light::EEffect::Spot ? FMath::Max(L.Desc.Cone, 1.f) : 0.f;
				++Light.Num;
			}
			else if (Shine(L, Part.Box.GetCenter(), Part.Size, 1.f, Beam) > 0.f)
			{
				++Light.Num;
			}
		}
		Write(*Comp, Light, Kind, true);
		Part.bLit = true;
		LitReceivers.Add(Index);
	}
	for (const int32 R : Before)
	{
		if (UPrimitiveComponent* Comp = Receivers[R].bLit ? nullptr : Receivers[R].Comp.Get())
		{
			Comp->SetCustomPrimitiveDataFloat(4, 0.f);
		}
	}
}

void UArenaBakedLightSubsystem::DrawSources()
{
	using namespace ArenaBakedLightLocal;
	TArray<const FLight*, TInlineAllocator<32>> Shown;
	const APlayerController* PC = GetWorld()->GetFirstPlayerController();
	const FVector Camera = PC && PC->PlayerCameraManager ? PC->PlayerCameraManager->GetCameraLocation() : FVector::ZeroVector;
	for (const FSource& S : Sources)
	{
		if (S.Light.Share > 0.f && S.Light.Color.GetMax() > 0.f && !S.Light.bSpecialLit && S.Light.Desc.Effect != FArenaUE2Light::EEffect::Spot)
		{
			Shown.Add(&S.Light);
		}
	}
	if (Shown.Num() > MaxVolumes)
	{
		Shown.Sort([&](const FLight& A, const FLight& B) { return FVector::DistSquared(A.Location, Camera) < FVector::DistSquared(B.Location, Camera); });
		Shown.SetNum(MaxVolumes);
	}
	if (Shown.Num() > Volumes.Num())
	{
		UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/UT2004/M_ArenaDynamicLight.M_ArenaDynamicLight"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!VolumeMesh)
		{
			// an icosahedron around the unit sphere, seen from inside: drawn wherever the camera is
			const float T = float(UE_GOLDEN_RATIO), Out = 1.f / 0.79465f / FMath::Sqrt(1.f + T * T);
			ArenaRuntimeContent::FMeshSection Section;
			Section.Material = TEXT("None");
			Section.bCollides = false;
			Section.Positions = { { -1, T, 0 }, { 1, T, 0 }, { -1, -T, 0 }, { 1, -T, 0 }, { 0, -1, T }, { 0, 1, T }, { 0, -1, -T }, { 0, 1, -T }, { T, 0, -1 }, { T, 0, 1 }, { -T, 0, -1 }, { -T, 0, 1 } };
			Section.Indices = { 0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11, 1, 5, 9, 5, 11, 4, 11, 10, 2, 10, 7, 6, 7, 1, 8, 3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9, 4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1 };
			for (FVector3f& P : Section.Positions)
			{
				P *= Out;
				Section.Normals.Add(-P.GetSafeNormal());
				Section.UV0.Add(FVector2f::ZeroVector);
			}
			// (Unreal's front faces are clockwise)
			for (int32 i = 0; i + 2 < Section.Indices.Num(); i += 3)
			{
				const FVector3f &A = Section.Positions[Section.Indices[i]], &B = Section.Positions[Section.Indices[i + 1]], &C = Section.Positions[Section.Indices[i + 2]];
				if ((((C - A) ^ (B - A)) | A) > 0.f)
				{
					Swap(Section.Indices[i + 1], Section.Indices[i + 2]);
				}
			}
			VolumeMesh = ArenaRuntimeContent::BuildStaticMesh(TEXT("UE2LightVolume"), { Section });
		}
		if (!VolumeActor)
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transient;
			VolumeActor = GetWorld()->SpawnActor<AActor>(Params);
			if (VolumeActor)
			{
				VolumeActor->Tags.Add(OverlayTag);
			}
		}
		while (Material && VolumeMesh && VolumeActor && Volumes.Num() < Shown.Num())
		{
			UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(VolumeActor);
			C->SetStaticMesh(VolumeMesh);
			C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			C->SetGenerateOverlapEvents(false);
			C->SetCastShadow(false);
			C->SetCanEverAffectNavigation(false);
			C->bUseAsOccluder = false;
			C->bVisibleInRayTracing = false;
			C->SetTranslucentSortPriority(ArenaUE2World::DrawLights);
			UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Material, this);
			for (int32 i = 0; i < FMath::Max(1, C->GetNumMaterials()); ++i)
			{
				C->SetMaterial(i, MID);
			}
			C->RegisterComponent();
			Volumes.Add(C);
			VolumeMaterials.Add(MID);
		}
	}
	for (int32 i = 0; i < Volumes.Num(); ++i)
	{
		UStaticMeshComponent* C = Volumes[i];
		const bool bOn = i < Shown.Num();
		if (!IsValid(C) || !VolumeMaterials[i])
		{
			continue;
		}
		C->SetVisibility(bOn);
		if (bOn)
		{
			const FLight& L = *Shown[i];
			C->SetWorldTransform(FTransform(FQuat::Identity, L.Location, FVector(L.Radius)));
			const FVector3f Color = L.Color * L.Share;
			VolumeMaterials[i]->SetVectorParameterValue(TEXT("LightColor"), FLinearColor(Color.X, Color.Y, Color.Z));
			VolumeMaterials[i]->SetScalarParameterValue(TEXT("Quadratic"), L.Desc.Effect == FArenaUE2Light::EEffect::Quadratic ? 1.f : 0.f);
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Actors
// ---------------------------------------------------------------------------------------------

void UArenaBakedLightSubsystem::Track(AActor* Actor)
{
	if (!Actor || Actor->IsA<AController>() || Actor->IsA<APlayerCameraManager>() || Actor->IsA<ALight>() || Actor->IsA<AVolume>() || Actor->IsA<AInfo>())
	{
		return;
	}
	for (int32 Part = 0; Part < ArenaUE2Looks::GetNumParts(*Actor); ++Part)
	{
		FTracked& T = Tracked.AddDefaulted_GetRef();
		T.Actor = Actor;
		T.Part = Part;
	}
	if (ArenaUE2Looks::CanBeLight(*Actor))
	{
		FSource& Source = AddSource();
		Source.Actor = Actor;
		Source.bOfActor = true;
		Source.Start = GetWorld()->GetTimeSeconds();
		Source.Light.Share = 0.f;
	}
}

void UArenaBakedLightSubsystem::LookAgain(const AActor& Actor)
{
	for (FTracked& T : Tracked)
	{
		if (T.Actor == &Actor)
		{
			T.NextScan = 0.0;
			T.bNew = true;
		}
	}
}

void UArenaBakedLightSubsystem::Scan(FTracked& T, double Now)
{
	AActor* Actor = T.Actor.Get();
	T.Comps.Reset();
	T.Visible.Reset();
	if (Actor->ActorHasTag(OverlayTag))
	{
		T.Actor = nullptr;
		return;
	}
	const FArenaActorLook* MapLook = MapLooks.Find(T.Actor);
	T.Look = MapLook ? *MapLook : ArenaUE2Looks::LookOf(*Actor, T.Part);
	T.Kind = SkyActors.Contains(T.Actor) ? EArenaSurfaceKind::Sky : T.Look.bProjectors ? EArenaSurfaceKind::Moving : EArenaSurfaceKind::Plain;
	T.Size = 0.0;
	T.Main = nullptr;
	bool bMainSeen = false;
	UArenaDrawOrder* Order = UArenaDrawOrder::Get(this);
	TInlineComponentArray<UMeshComponent*> Meshes(Actor);
	for (UMeshComponent* Mesh : Meshes)
	{
		if (ArenaUE2Looks::GetPartOf(*Actor, *Mesh) != T.Part)
		{
			continue;
		}
		if (Order && Mesh->IsRegistered())
		{
			Order->Add(*Mesh);
		}
		// (baked and full bright components and the particles of xEmitters keep theirs)
		const TArray<float>& Data = Mesh->GetCustomPrimitiveData().Data;
		if (Mesh->IsRegistered() && (Data.Num() == 0 || Data[0] != 1.f))
		{
			T.Visible.Add(Mesh);
		}
		if (!Mesh->IsRegistered() || (Data.Num() > 0 && (Data[0] == 1.f || Data[0] == 2.f)) || ArenaBakedLightLocal::IsParticle(*Mesh))
		{
			continue;
		}
		if (T.Look.bUnlit)
		{
			SetFullBright(Mesh, T.Kind);
		}
		else
		{
			T.Comps.Add(Mesh);
			// (in UE2 an actor is the mesh it shows; ours has others that are never seen, for what shots and bodies meet)
			const bool bSeen = Mesh->IsVisible();
			if (const double Size = ArenaBakedLightLocal::SizeOf(*Mesh); bSeen != bMainSeen ? bSeen : Size > T.Size)
			{
				T.Size = Size;
				T.Main = Mesh;
				bMainSeen = bSeen;
			}
		}
	}
	T.bBusy = true;
	T.NextScan = Now + (T.Comps.Num() > 0 || T.Look.bUnlit ? 0.5 : 2.0) + FMath::FRand() * 0.25;
	if (T.Comps.Num() == 0 && Actor->IsA<AStaticMeshActor>())
	{
		T.Actor = nullptr; // a lit part of the level
	}
}

void UArenaBakedLightSubsystem::Write(UPrimitiveComponent& Comp, const FArenaActorLight& Light, EArenaSurfaceKind Kind, bool bOnBaked, bool bParticle)
{
	// everything as seen from the middle of the component, which the material knows
	const FVector Middle = AArenaSkybox::GetPlacedBounds(Comp).Origin;
	// spotlights first
	constexpr int32 MaxSpots = 4;
	TArray<const FArenaActorLight::FBeam*, TInlineAllocator<FArenaActorLight::MaxLights>> Beams;
	int32 Spots = 0;
	for (int32 i = 0; i < Light.Num; ++i)
	{
		const bool bSpot = Light.Lights[i].Cone > 0.f && Spots < MaxSpots;
		Beams.Insert(&Light.Lights[i], bSpot ? Spots++ : Beams.Num());
	}
	FVector3f Colors[FArenaActorLight::MaxLights], Dirs[FArenaActorLight::MaxLights];
	float Distances[FArenaActorLight::MaxLights], Scale = 1.f / 255.f;
	for (int32 i = 0; i < Beams.Num(); ++i)
	{
		Colors[i] = Beams[i]->At(Middle, Dirs[i], Distances[i]);
		if (Beams[i]->GroundRadius > 0.f)
		{
			Colors[i] = Beams[i]->Color;
		}
		if (i >= Spots)
		{
			Colors[i] *= Beams[i]->GetCone(Dirs[i]); // (more spotlights than there is room for)
		}
		Scale = FMath::Max(Scale, Colors[i].GetAbsMax());
	}
	// numbers of 24 bits, as much as a float holds exactly
	const auto Octahedral = [](const FVector3f& Dir, float Half, int32 Second)
	{
		const FVector3f D = Dir / FMath::Max(FMath::Abs(Dir.X) + FMath::Abs(Dir.Y) + FMath::Abs(Dir.Z), 1e-6f);
		FVector2f O(D.X, D.Y);
		if (D.Z < 0.f)
		{
			O = FVector2f((1.f - FMath::Abs(D.Y)) * (D.X >= 0.f ? 1.f : -1.f), (1.f - FMath::Abs(D.X)) * (D.Y >= 0.f ? 1.f : -1.f));
		}
		return FMath::RoundToInt((O.X + 1.f) * Half) + Second * FMath::RoundToInt((O.Y + 1.f) * Half);
	};
	int32 Kinds = Spots | (bParticle ? ArenaBakedLightLocal::ParticleBit : 0);
	float Data[ArenaBakedLightLocal::NumData] = { 3.f, Light.Ambient.X, Light.Ambient.Y, Light.Ambient.Z, float(Beams.Num()), Scale, 0.f, ArenaBakedLightLocal::KindData(Comp, Kind) };
	const TArray<float>& Old = Comp.GetCustomPrimitiveData().Data;
	if (bOnBaked && Old.Num() >= 4)
	{
		FMemory::Memcpy(Data, Old.GetData(), 4 * sizeof(float));
	}
	const auto DistanceCode = [](float Distance) { return FMath::Clamp(FMath::RoundToInt(FMath::Log2(Distance / 8.f) * (4094.f / 14.f)), 0, 4094); };
	for (int32 i = 0; i < Beams.Num(); ++i)
	{
		// direction (octahedral, 12 bits each), colour (3 x 8) and distance (12 bits: log2 of 8 cm * 2^(n * 14 / 4094), 4095 =
		// the sun; 12 bits: the share of the strength that is the same everywhere on the actor, 4095 =
		// LE_QuadraticNonIncidence; on terrain the radius)
		const FArenaActorLight::FBeam& Beam = *Beams[i];
		Data[8 + i] = float(Octahedral(Dirs[i], 2047.f, 4096));
		const auto Byte = [&](float V) { return FMath::Clamp(FMath::RoundToInt(FMath::Abs(V) / Scale * 255.f), 0, 255); };
		Data[16 + i] = float(Byte(Colors[i].X) + 256 * Byte(Colors[i].Y) + 65536 * Byte(Colors[i].Z));
		const int32 Far = Beam.bSun ? 4095 : DistanceCode(Distances[i]);
		const int32 Same = Beam.GroundRadius > 0.f ? DistanceCode(Beam.GroundRadius) : Beam.bQuadratic ? 4095 : FMath::Clamp(FMath::RoundToInt(Beam.Flat / FMath::Max(Beam.Flat + Beam.Slope * Distances[i], 1e-6f) * 4094.f), 0, 4094);
		Data[24 + i] = float(Far + 4096 * Same);
		if (i < Spots)
		{
			// where it points (octahedral, 9 bits each) and its cone (6 bits)
			Data[32 + i] = float(Octahedral(FVector3f(Beam.Axis), 255.f, 512) + 262144 * FMath::Clamp(FMath::RoundToInt(Beam.Cone / 4.f), 0, 63));
		}
		Kinds |= (Colors[i].GetMin() < 0.f ? 8 << i : 0) | (Beam.GroundRadius > 0.f && Beam.bQuadratic ? 2048 << i : 0); // (one that darkens)
	}
	Data[6] = float(Kinds);
	if (Old.Num() < UE_ARRAY_COUNT(Data) || FMemory::Memcmp(Old.GetData(), Data, sizeof(Data)) != 0)
	{
		Comp.SetCustomPrimitiveDataFloatArray(0, MakeArrayView(Data));
	}
}

const FArenaActorLight* UArenaBakedLightSubsystem::GetLightOf(const USceneComponent& Comp) const
{
	const AActor* Actor = Comp.GetOwner();
	const FTracked* T = bActive && Actor ? Tracked.FindByPredicate([Actor](const FTracked& Other) { return Other.Actor == Actor; }) : nullptr;
	return T && T->Shown.Num > 0 ? &T->Shown : nullptr;
}

void UArenaBakedLightSubsystem::LightParticle(UPrimitiveComponent& Comp, const FLinearColor& Color, const FArenaActorLight* Carrier) const
{
	if (!bActive)
	{
		return;
	}
	FArenaActorLight Light;
	if (Carrier)
	{
		Light = *Carrier;
		for (int32 i = 0; i < Light.Num; ++i)
		{
			Light.Lights[i].Color *= 0.5f;
		}
	}
	Light.Ambient = FVector3f(Color.R, Color.G, Color.B);
	Write(Comp, Light, EArenaSurfaceKind::Plain, false, true);
}

void UArenaBakedLightSubsystem::Update(FTracked& T, double Now, float DeltaTime, int32& TraceBudget)
{
	using namespace ArenaBakedLightLocal;
	const AActor* Actor = T.Actor.Get();
	if (Now >= T.NextScan)
	{
		Scan(T, Now);
	}
	if (T.Comps.Num() == 0 || !T.Actor.IsValid())
	{
		return;
	}
	if (const AArenaCharacter* Dead = Cast<AArenaCharacter>(Actor); Dead && Dead->GetCorpse().IsDissolving())
	{
		T.Look.Glow = Dead->GetCorpse().GetGlow();
		T.bBusy = true;
	}
	const AActor* Lit = Actor;
	FVector Point;
	if (const AArenaEmitter* Emitter = Cast<AArenaEmitter>(Actor))
	{
		const FBox Box = Emitter->GetSeenBox();
		Point = Box.GetCenter();
		T.Size = Box.GetExtent().Size();
		const FBox Local = Emitter->GetLocalMeshBox();
		T.Look.LocalCentre = Local.IsValid ? Local.GetCenter() : FVector::ZeroVector;
		T.Look.LocalSize = Local.IsValid ? float(Local.GetExtent().Size()) : 0.f;
	}
	else if (const AArenaWeapon* Weapon = Cast<AArenaWeapon>(Actor); Weapon && Weapon->GetViewMesh())
	{
		// the weapon in the player's hands by its own mesh too: as soon as its point is below the floor the lamps are gone
		Point = LightPointOf(*Weapon->GetViewMesh(), /*bInHands=*/true);
		Lit = Weapon->GetOwner() ? Weapon->GetOwner() : Actor;
	}
	else
	{
		// what is attached (a held weapon, a flag) is lit like what carries it, but not what rides on a mover
		for (const AActor* Parent = Lit->GetAttachParentActor(); Parent && !Parent->IsA<AArenaMover>(); Parent = Lit->GetAttachParentActor())
		{
			Lit = Parent;
		}
		// (in UE2 an actor is one mesh: of a player or vehicle its body)
		const ACharacter* Figure = Cast<ACharacter>(Lit);
		const UPrimitiveComponent* Body = Figure && Figure->GetMesh() && Figure->GetMesh()->GetSkeletalMeshAsset() ? Figure->GetMesh() : nullptr;
		if (!Body && !Figure && ArenaUE2Looks::GetNumParts(*Lit) == 1)
		{
			Body = ArenaUE2Looks::VehicleBodyOf(*Lit);
		}
		if (!Body && (Lit != Actor || Figure))
		{
			Body = Cast<UPrimitiveComponent>(Lit->GetRootComponent());
		}
		Body = Body ? Body : T.Main.Get();
		Point = Body && Body->IsRegistered() ? LightPointOf(*Body) : Lit->GetActorLocation();
		if (const AArenaCharacter* Dead = Cast<AArenaCharacter>(Lit); Dead && Dead->IsDead() && Body && Body->IsSimulatingPhysics())
		{
			// (a limp body stands upright in UE2, however it lies: Actor.Rotation is none)
			Point = Dead->GetPlace() + ArenaRuntimeSkeletal::GetRenderCenter(Dead->GetMesh()->GetSkeletalMeshAsset()) * Body->GetComponentScale();
		}
	}
	const bool bWasNew = T.bNew, bMoved = FVector::DistSquared(Point, T.Traced) > FMath::Square(2.0);
	const auto Known = [&T](int32 Light) { return T.Lights.FindByPredicate([Light](const FTracked::FReach& R) { return R.Light == Light; }); };
	const auto SetVisible = [&](int32 Light)
	{
		if (FTracked::FReach* R = Known(Light))
		{
			R->bVisible = true;
			return;
		}
		FTracked::FReach& R = T.Lights.AddDefaulted_GetRef();
		R.Light = Light;
		R.Fade = bWasNew ? 1.f : 0.f;
	};
	FArenaActorLight::FBeam Beam;
	if (T.bNew || (TraceBudget > 0 && Now >= T.NextTrace && (bMoved || Now >= T.NextTrace + 1.5)))
	{
		const FZones Touched = GetZonesOf(T, Point);
		struct FNear { int32 Light; float Rank; FVector Dir; };
		TArray<FNear, TInlineAllocator<32>> Near;
		for (int32 i = 0; i < Lights.Num(); ++i)
		{
			if (const float Place = IsFor(Lights[i], T.Look.bSpecialLit, Touched) ? Rank(Lights[i], Point, T.Size) : 0.f; Place > 0.f)
			{
				Near.Add({ i, Place, -Lights[i].Direction });
			}
		}
		Near.Sort([](const FNear& A, const FNear& B) { return A.Rank > B.Rank; });
		for (FTracked::FReach& R : T.Lights)
		{
			R.bVisible &= R.Light < 0;
		}
		// Without line checks UE2 takes what UnrealEd found to reach into the leaves of the BSP tree the actor touches. (It looks
		// there with them too, but no light that reaches an actor is missing in these lists: measured on 447 places.)
		TSet<int32> Listed;
		const UArenaWorldZoneSubsystem* Zones = T.Look.bLineChecks ? nullptr : UArenaWorldZoneSubsystem::Get(this);
		const bool bListed = Zones && Zones->GetLightsIn(GetBoxOf(T, Point), Listed);
		int32 Visible = 0;
		for (int32 i = 0; i < Near.Num() && i < 64 && Visible < T.Look.MaxLights; ++i)
		{
			const FLight& L = Lights[Near[i].Light];
			TraceBudget -= bListed ? 0 : 1;
			if (bListed ? Listed.Contains(L.Actor) : Reaches(L, Point, Near[i].Dir))
			{
				++Visible;
				SetVisible(Near[i].Light);
			}
		}
		T.bNew = false;
		T.bBusy = true;
		T.Traced = Point;
		T.NextTrace = Now + 0.1;
	}
	// lights that move
	bool bLitByMoving = false;
	if (T.Look.bDynamicLights)
	{
		for (FTracked::FReach& R : T.Lights)
		{
			R.bVisible &= R.Light >= 0;
		}
		for (const FSource& S : Sources)
		{
			if (S.Light.bSpecialLit == T.Look.bSpecialLit && Rank(S.Light, Point, T.Size) > 0.f)
			{
				SetVisible(S.Id);
				bLitByMoving = true;
			}
		}
	}
	if (!T.bBusy && !bLitByMoving && T.Look.Glow != 255 && Point.Equals(T.Point, 1.0))
	{
		return; // nothing changed
	}
	T.Point = Point;
	T.bBusy = bLitByMoving; // (once more when they are gone)
	struct FLitBy { FTracked::FReach* Reach; const FLight* Light; float Rank; };
	TArray<FLitBy, TInlineAllocator<16>> By;
	for (int32 i = T.Lights.Num() - 1; i >= 0; --i)
	{
		FTracked::FReach& R = T.Lights[i];
		const FSource* Source = R.Light < 0 ? Sources.FindByPredicate([&](const FSource& S) { return S.Id == R.Light; }) : nullptr;
		R.Fade = FMath::Clamp(R.Fade + (R.bVisible ? DeltaTime : -DeltaTime) / FadeTime, 0.f, 1.f);
		if ((R.Fade <= 0.f && !R.bVisible) || (R.Light < 0 && !Source))
		{
			T.Lights.RemoveAtSwap(i, EAllowShrinking::No);
		}
		else
		{
			T.bBusy |= R.Fade < 1.f || !R.bVisible;
		}
	}
	for (FTracked::FReach& R : T.Lights)
	{
		const FSource* Source = R.Light < 0 ? Sources.FindByPredicate([&](const FSource& S) { return S.Id == R.Light; }) : nullptr;
		const FLight& L = Source ? Source->Light : Lights[R.Light];
		T.bBusy |= L.Desc.Type != FArenaUE2Light::EType::Steady;
		By.Add({ &R, &L, Rank(L, Point, T.Size) * R.Fade });
	}
	By.Sort([](const FLitBy& A, const FLitBy& B) { return A.Rank > B.Rank; });
	FArenaActorLight Light;
	Light.Ambient = FVector3f(T.Look.GetGlow(Now));
	if (T.Look.bZoneLight)
	{
		Light.Ambient += GetAmbientOf(GetZonesOf(T, Point));
	}
	const bool bInView = T.Look.bDramatic && Lit->WasRecentlyRendered(0.2f);
	for (int32 i = 0; i < By.Num() && i < FMath::Min(int32(T.Look.MaxLights), FArenaActorLight::MaxLights); ++i)
	{
		float Boost = 1.f;
		if (T.Look.bDramatic)
		{
			float& Drama = By[i].Reach->Drama;
			const float Goal = 1.f - 0.5f * float(FMath::Min(i, 4));
			if (bInView)
			{
				Drama = FMath::Lerp(Goal, Drama, FMath::Exp(-DeltaTime));
			}
			T.bBusy |= FMath::Abs(Goal - Drama) > 0.004f;
			Boost = (1.f + Drama) * (By[i].Reach->Light < 0 ? 1.f : LevelDrama);
		}
		const float Strength = Shine(*By[i].Light, Point, T.Size, Boost, Beam, &T.Look);
		if (Strength <= 0.f)
		{
			continue;
		}
		Beam.Color *= By[i].Reach->Fade;
		Light.Lights[Light.Num++] = Beam;
	}
	T.Shown = Light;
	for (const TWeakObjectPtr<UPrimitiveComponent>& Comp : T.Comps)
	{
		if (UPrimitiveComponent* C = Comp.Get())
		{
			Write(*C, Light, T.Kind);
		}
	}
}

void UArenaBakedLightSubsystem::GetProjectorTargets(TArray<TPair<AActor*, FBox>>& Out) const
{
	for (const FTracked& T : Tracked)
	{
		AActor* Actor = T.Actor.Get();
		if (!Actor || Actor->IsHidden() || T.Kind != EArenaSurfaceKind::Moving)
		{
			continue;
		}
		FBox Box(ForceInit);
		for (const TWeakObjectPtr<UPrimitiveComponent>& P : T.Visible)
		{
			const UPrimitiveComponent* Comp = P.Get();
			if (Comp && Comp->IsVisible() && Comp->WasRecentlyRendered(0.2f))
			{
				Box += Comp->Bounds.GetBox();
			}
		}
		if (Box.IsValid)
		{
			Out.Emplace(Actor, Box);
		}
	}
}

void UArenaBakedLightSubsystem::Tick(float DeltaTime)
{
	UWorld* World = GetWorld();
	if (!bActive || !World)
	{
		return;
	}
	const double Now = World->GetTimeSeconds();
	if (Bin.Num() > 0 && Now > 20.0)
	{
		Bin.Empty(); // everything that comes with the level is lit
	}
	for (FLight& Light : Lights)
	{
		Light.Share = Light.Desc.GetShare(Now, Now);
	}
	UpdateSources(Now);
	DrawSources();
	LightReceivers();
	FArenaActorLook Pulse;
	Pulse.Glow = 255;
	const float Glow = Pulse.GetGlow(Now);
	for (const TPair<TWeakObjectPtr<UPrimitiveComponent>, FVector3f>& P : Pulsing)
	{
		if (UPrimitiveComponent* Comp = P.Key.Get(); Comp && Comp->WasRecentlyRendered(0.5f))
		{
			Comp->SetCustomPrimitiveDataVector3(1, FVector(P.Value.X + Glow, P.Value.Y + Glow, P.Value.Z + Glow));
		}
	}
	int32 TraceBudget = 96;
	const int32 Num = Tracked.Num();
	for (int32 i = 0; i < Num; ++i)
	{
		FTracked& T = Tracked[(NextTracked + i) % Num];
		if (T.Actor.IsValid())
		{
			Update(T, Now, World->DeltaRealTimeSeconds, TraceBudget); // (lights come and grow in real time, in slow motion too)
		}
	}
	NextTracked = Num > 0 ? (NextTracked + 7) % Num : 0;
	Tracked.RemoveAllSwap([](const FTracked& T) { return !T.Actor.IsValid(); }, EAllowShrinking::No);

	// anything drawn without light of its own
	const APlayerController* PC = World->GetFirstPlayerController();
	UMaterialParameterCollectionInstance* Parameters = GetParameters();
	if (PC && PC->PlayerCameraManager && Parameters)
	{
		const FVector View = PC->PlayerCameraManager->GetCameraLocation();
		const FArenaActorLight Light = GetLightAt(View);
		FVector3f Ambient = Light.Ambient, Dir = FVector3f::UpVector, Color = FVector3f::ZeroVector, Any;
		float Distance = 0.f;
		for (int32 i = 0; i < Light.Num; ++i)
		{
			if (i == 0)
			{
				Color = Light.Lights[0].At(View, Dir, Distance);
				Color *= Light.Lights[0].GetCone(Dir);
			}
			else
			{
				const FVector3f More = Light.Lights[i].At(View, Any, Distance);
				Ambient += More * (0.4f * Light.Lights[i].GetCone(Any));
			}
		}
		Parameters->SetVectorParameterValue(TEXT("ViewAmbient"), FLinearColor(Ambient.X, Ambient.Y, Ambient.Z));
		Parameters->SetVectorParameterValue(TEXT("ViewLightDir"), FLinearColor(Dir.X, Dir.Y, Dir.Z));
		Parameters->SetVectorParameterValue(TEXT("ViewLightColor"), FLinearColor(Color.X, Color.Y, Color.Z));
	}
}
