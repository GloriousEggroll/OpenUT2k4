#include "ArenaUE2Effects.h"
#include "ArenaEffectPreload.h"
#include "OpenUT2k4.h"
#include "ArenaArt.h"
#include "ArenaArtFX.h"
#include "ArenaContent.h"
#include "ArenaCharacter.h"
#include "ArenaEmitters.h"
#include "ArenaProjectileLook.h"
#include "ArenaRuntimeContent.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaWeaponActors.h"
#include "ArenaWeaponEffects.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "UnrealClient.h"
#include "Components/PointLightComponent.h"
#include "Convert/ArenaConvJson.h"
#include "Convert/ArenaConvPackage.h"
#include "Convert/ArenaConvExporter.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Net/UE2NetModContent.h"
#include "Net/UE2NetModWeapons.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace ArenaUE2EffectsLocal
{
	TAutoConsoleVariable<int32> CVarUE2Effects(TEXT("arena.UE2Effects"), 1,
		TEXT("Spawn UT2004's own effect classes (Redeemer / ion cannon blasts ...) from the cache's script packages (0 = our own effects)."));

	constexpr float S = ArenaUE2World::Scale;

	/** The cache's script packages, read with the converter's package reader (game thread only). */
	struct FReader
	{
		TUniquePtr<FConvPackageManager> Mgr;
		TUniquePtr<FConvExporter> Ex;
		FString Dir;
		bool bTried = false;
	};
	FReader& Reader()
	{
		static FReader R;
		return R;
	}

	TMap<FString, TSharedPtr<FArenaUE2ActorDesc>>& DescCache()
	{
		static TMap<FString, TSharedPtr<FArenaUE2ActorDesc>> C;
		return C;
	}

	TMap<FString, int32>& SpawnCounts()
	{
		static TMap<FString, int32> C;
		return C;
	}

	bool EnsureReader()
	{
		FReader& R = Reader();
		const FString Dir = FPaths::Combine(ArenaContent::GetCacheDir(), TEXT("scripts"));
		if (R.bTried && R.Dir == Dir)
		{
			return R.Mgr.IsValid();
		}
		R.bTried = true;
		R.Dir = Dir;
		R.Ex.Reset();
		R.Mgr.Reset();
		DescCache().Reset();
		if (ArenaContent::GetCacheDir().IsEmpty() || !FPaths::FileExists(FPaths::Combine(Dir, TEXT("System"), TEXT("XEffects.u"))))
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("UE2Effects: no script packages in %s: our own effects are used"), *Dir);
			return false;
		}
		R.Mgr = MakeUnique<FConvPackageManager>(Dir);
		FConvExporter::FOptions Opt;
		Opt.OutDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UE2EffectsUnused"));
		R.Ex = MakeUnique<FConvExporter>(*R.Mgr, Opt);
		return true;
	}

	TSharedPtr<FJsonObject> ToJsonObject(const FConvJson& J)
	{
		TArray<ANSICHAR> Text;
		J.Write(Text, -1);
		Text.Add(0); // Write does not terminate the text
		const FString Str(UTF8_TO_TCHAR(Text.GetData()));
		TSharedPtr<FJsonObject> Out;
		const TSharedRef<TJsonReader<>> JR = TJsonReaderFactory<>::Create(Str);
		if (!FJsonSerializer::Deserialize(JR, Out))
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("UE2Effects: json error %s"), *JR->GetErrorMessage());
			return nullptr;
		}
		return Out;
	}

	FConvJson PropsJson(FConvExporter& Ex, const FConvProps& Props)
	{
		FConvJson O = FConvJson::Object();
		for (const TPair<FString, FConvProp>& KV : Props)
		{
			O.O.Emplace(KV.Key, Ex.Jsonify(KV.Value));
		}
		return O;
	}

	/** Lifetime of an emitter description: the longest particle (delay + emission + life), 0 when it never ends. */
	float EstimateLife(const FArenaUE2ActorDesc& D)
	{
		float Life = 0.f;
		if (D.IsA(TEXT("xEmitter")))
		{
			FArenaParticleParams P;
			P.LoadXEmitter(D.Props, FString(), D.DrawScale);
			return P.bRespawnDeadParticles && P.Old->Rate.GetMax() > 0.0 ? 0.f : P.GetLongestLife() + float(P.Old->Delay.GetMax());
		}
		for (const TSharedPtr<FJsonValue>& V : D.Props.Array(TEXT("Emitters")))
		{
			FString Class;
			TArray<FString> Chain;
			FArenaUE2Props Props;
			if (!D.GetSubobject(FArenaUE2Props::ToString(V), Class, Chain, Props))
			{
				continue;
			}
			FArenaParticleParams P;
			P.Load(Class, Chain, Props);
			if (P.bDisabled)
			{
				continue;
			}
			if (P.bRespawnDeadParticles && !P.bAutoDestroy)
			{
				return 0.f;
			}
			if (P.GetFirstRate() > 0.f)
			{
				Life = FMath::Max(Life, float(P.InitialDelayRange.GetMax()) + float(P.MaxParticles) / P.GetFirstRate() + P.GetLongestLife());
			}
		}
		return Life;
	}

	/** The pictures and meshes that a mod's class brings along are in no cache yet. */
	void ConvertContent(const FArenaUE2ActorDesc& D)
	{
		const auto Convert = [](const FArenaUE2Props& Props, const TCHAR* Name, const TCHAR* Class)
		{
			UE2NetModContent::EnsureConverted(Props.Str(Name), Class);
			for (const TSharedPtr<FJsonValue>& V : Props.Array(Name))
			{
				UE2NetModContent::EnsureConverted(FArenaUE2Props::ToString(V), Class);
			}
		};
		for (const TCHAR* Picture : { TEXT("Skins"), TEXT("Texture"), TEXT("ProjTexture") })
		{
			Convert(D.Props, Picture, TEXT(""));
		}
		for (const TCHAR* Mesh : { TEXT("StaticMesh"), TEXT("mMeshNodes") })
		{
			Convert(D.Props, Mesh, TEXT("StaticMesh"));
		}
		for (const TSharedPtr<FJsonValue>& V : D.Props.Array(TEXT("Emitters")))
		{
			FString Class;
			TArray<FString> Chain;
			FArenaUE2Props Props;
			if (D.GetSubobject(FArenaUE2Props::ToString(V), Class, Chain, Props))
			{
				Convert(Props, TEXT("Texture"), TEXT(""));
				Convert(Props, TEXT("StaticMesh"), TEXT("StaticMesh"));
				Convert(Props, TEXT("MeshSpawningStaticMesh"), TEXT("StaticMesh"));
			}
		}
	}
}

bool ArenaUE2Effects::IsAvailable()
{
	using namespace ArenaUE2EffectsLocal;
	const bool bOk = CVarUE2Effects.GetValueOnGameThread() != 0 && ArenaContent::UseRuntimeContent() && EnsureReader();
	static bool bLogged = false;
	if (!bLogged)
	{
		bLogged = true;
		UE_LOG(LogOpenUT2k4, Log, TEXT("UE2Effects: stock effect classes %s (cache %s)"), bOk ? TEXT("available") : TEXT("not available"), *ArenaContent::GetCacheDir());
	}
	return bOk;
}

void ArenaUE2Effects::AddPackageFile(const FString& File)
{
	using namespace ArenaUE2EffectsLocal;
	if (!IsAvailable() || File.IsEmpty())
	{
		return;
	}
	FReader& R = Reader();
	const FString Name = FPaths::GetBaseFilename(File);
	if (!R.Mgr.IsValid() || !R.Mgr->FindFile(Name).IsEmpty())
	{
		return;
	}
	R.Mgr->AddPackageFiles({ File });
	// classes of it that were looked for before
	for (auto It = DescCache().CreateIterator(); It; ++It)
	{
		if (!It.Value().IsValid() && It.Key().StartsWith(Name + TEXT("."), ESearchCase::IgnoreCase))
		{
			It.RemoveCurrent();
		}
	}
}

bool ArenaUE2Effects::GetClassDesc(const FString& PkgClass, FArenaUE2ActorDesc& Out)
{
	using namespace ArenaUE2EffectsLocal;
	if (!IsAvailable())
	{
		return false;
	}
	if (const TSharedPtr<FArenaUE2ActorDesc>* Hit = DescCache().Find(PkgClass))
	{
		if (Hit->IsValid())
		{
			Out = **Hit;
			return true;
		}
		return false;
	}
	DescCache().Add(PkgClass, nullptr);
	FString PkgName, ClassName;
	if (!PkgClass.Split(TEXT("."), &PkgName, &ClassName))
	{
		return false;
	}
	FReader& R = Reader();
	FConvPackage* Pkg = R.Mgr->LoadPackage(PkgName);
	const int32 Ei = Pkg ? Pkg->FindExport(ClassName, TEXT("Class")) : -1;
	if (Ei < 0)
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("UE2Effects: class %s not found in the cache's script packages"), *PkgClass);
		return false;
	}
	FConvExporter& Ex = *R.Ex;
	const FConvProps& Defaults = R.Mgr->ClassDefaults(Pkg, Ei + 1);
	const TArray<FString> Chain = R.Mgr->ClassChain(Pkg, Ei + 1);

	FConvJson Record = FConvJson::Object();
	FConvJson ClassDefaultsJson = FConvJson::Object();
	Record.Set(TEXT("name"), ClassName);
	Record.Set(TEXT("class"), ClassName);
	FConvJson ChainJ = FConvJson::Array();
	for (const FString& C : Chain)
	{
		ChainJ.Add(C);
	}
	Record.Set(TEXT("class_chain"), ChainJ);
	FConvJson Props = PropsJson(Ex, Defaults);
	ClassDefaultsJson.Set(ClassName, Props);
	Record.Set(TEXT("properties"), FConvJson::Object());
	// inline subobjects (Emitter.Emitters), keyed by the reference string used in the properties
	FConvJson Subs = FConvJson::Object();
	if (const FConvProp* Em = ConvFindProp(Defaults, TEXT("Emitters")))
	{
		TArray<const FConvProp*> Refs;
		if (Em->IsArray())
		{
			for (const FConvProp& X : Em->A)
			{
				Refs.Add(&X);
			}
		}
		else
		{
			Refs.Add(Em);
		}
		for (const FConvProp* X : Refs)
		{
			if (!X->IsRef() || !X->Ref.IsSet())
			{
				continue;
			}
			FConvObject* So = X->Ref.Load();
			if (!So)
			{
				continue;
			}
			const FConvJson RefKey = Ex.Jsonify(*X);
			if (RefKey.Type != FConvJson::EType::String)
			{
				continue;
			}
			FConvJson Sub = FConvJson::Object();
			Sub.Set(TEXT("name"), So->Name());
			Sub.Set(TEXT("class"), So->ClassName());
			FConvJson SChain = FConvJson::Array();
			for (const FString& C : So->ClassChain())
			{
				SChain.Add(C);
			}
			Sub.Set(TEXT("class_chain"), SChain);
			Sub.Set(TEXT("properties"), PropsJson(Ex, So->Props()));
			Subs.Set(RefKey.S, Sub);
			if (!ClassDefaultsJson.Has(So->ClassName()))
			{
				ClassDefaultsJson.Set(So->ClassName(), PropsJson(Ex, R.Mgr->ClassDefaults(So->Pkg, So->Export().ClassIndex)));
			}
		}
	}
	Record.Set(TEXT("subobjects"), Subs);

	TSharedPtr<FArenaUE2ActorDesc> D = MakeShared<FArenaUE2ActorDesc>();
	D->Json = ToJsonObject(Record);
	D->ClassDefaults = ToJsonObject(ClassDefaultsJson);
	if (!D->Json.IsValid() || !D->ClassDefaults.IsValid())
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("UE2Effects: %s: its default properties could not be read"), *PkgClass);
		return false;
	}
	D->Name = ClassName;
	D->Class = ClassName;
	D->ClassChain = Chain;
	const TSharedPtr<FJsonObject>* Def = nullptr;
	D->ClassDefaults->TryGetObjectField(ClassName, Def);
	D->Props = FArenaUE2Props::Merge(Def ? *Def : nullptr, nullptr);
	const double Ds = D->Props.Num(TEXT("DrawScale"), 1.0);
	D->DrawScale = Ds == 0.0 ? 1.f : float(Ds);
	for (const TSharedPtr<FJsonValue>& V : D->Props.Array(TEXT("Skins")))
	{
		D->Skins.Add(FArenaUE2Props::ToString(V));
	}
	DescCache()[PkgClass] = D;
	if (!UE2NetModWeapons::IsStockClass(PkgClass))
	{
		ConvertContent(*D);
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("UE2Effects: %s loaded (%d emitters)"), *PkgClass, D->Props.Array(TEXT("Emitters")).Num());
	Out = *D;
	return true;
}

bool ArenaUE2Effects::GetAnyClassDesc(const FString& PkgClass, FArenaUE2ActorDesc& Out)
{
	FString Package;
	if (PkgClass.Split(TEXT("."), &Package, nullptr) && !UE2NetModWeapons::IsStockClass(PkgClass))
	{
		AddPackageFile(UE2NetModContent::PackageFile(Package));
	}
	return !PkgClass.IsEmpty() && GetClassDesc(PkgClass, Out);
}

AArenaEmitter* ArenaUE2Effects::SpawnEmitter(UWorld* World, const FString& PkgClass, const FVector& Location, const FRotator& Rotation, float MaxLife, const FString& Skin,
	TOptional<float> DrawScale)
{
	FArenaUE2ActorDesc D;
	if (!GetClassDesc(PkgClass, D))
	{
		return nullptr;
	}
	D.Location = Location;
	D.Rotation = Rotation;
	if (!Skin.IsEmpty())
	{
		D.Skins = { Skin };
	}
	D.DrawScale = DrawScale.Get(D.DrawScale);
	AArenaEmitter* E = SpawnEmitter(World, D, MaxLife);
	if (E)
	{
		++ArenaUE2EffectsLocal::SpawnCounts().FindOrAdd(PkgClass);
	}
	return E;
}

AArenaEmitter* ArenaUE2Effects::SpawnEmitter(UWorld* World, const FArenaUE2ActorDesc& D, float MaxLife)
{
	const FTransform Xf(D.Rotation, D.Location);
	AArenaEmitter* E = World ? World->SpawnActorDeferred<AArenaEmitter>(AArenaEmitter::StaticClass(), Xf, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn) : nullptr;
	if (!E)
	{
		return nullptr;
	}
	E->InitFromUE2(D);
	E->FinishSpawning(Xf);
	if (MaxLife > 0.f)
	{
		// UE2 Emitter.AutoDestroy (all emitters done) / the class's LifeSpan
		const float Particles = ArenaUE2EffectsLocal::EstimateLife(D);
		const float ClassLife = float(D.Props.Num(TEXT("LifeSpan"), 0.0));
		const float Life = FMath::Min(Particles > 0.f ? Particles + 0.25f : MaxLife, ClassLife > 0.f ? ClassLife : MaxLife);
		E->SetLifeSpan(FMath::Clamp(Life, 0.05f, MaxLife));
	}
	return E;
}

void ArenaUE2Effects::Preload()
{
	if (!IsAvailable())
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	FArenaUE2ActorDesc D;
	for (const TCHAR* C : { TEXT("XEffects.RedeemerExplosion"), TEXT("XEffects.SmallRedeemerExplosion"), TEXT("XEffects.NewRedeemerTrail"),
		TEXT("XEffects.RedeemerTrail"), TEXT("XEffects.IonCore"), TEXT("XEffects.IonEffect"), TEXT("XEffects.IonShaft"), TEXT("XEffects.IonLightBeam"),
		TEXT("XEffects.NewIonEffect"), TEXT("Onslaught.ONSAVRiLRocketExplosion"), TEXT("Onslaught.ONSGrenadeExplosionEffect"),
		TEXT("Onslaught.ONSVehicleExplosionEffect"), TEXT("Onslaught.ONSSmallVehicleExplosionEffect"), TEXT("XWeapons.PainterBeamEffect"),
		TEXT("Onslaught.ONSMineLayerTargetBeamEffect") })
	{
		GetClassDesc(C, D);
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("UE2Effects: stock effect classes read in %.2f s"), FPlatformTime::Seconds() - T0);
}

bool UArenaUE2EffectsSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UArenaUE2EffectsSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	ArenaUE2Effects::Preload();
	ArenaWeaponEffects::Preload();
	UArenaProjectileLook::Preload();
	// (once the match has made its vehicles, and actors that are made begin at once)
	InWorld.OnWorldBeginPlay.AddWeakLambda(this, [World = TWeakObjectPtr<UWorld>(&InWorld)]()
	{
		if (UWorld* Now = World.Get(); Now && !Now->URL.HasOption(TEXT("UE2Net"))) // (for a server's game that is done with its mods')
		{
			ArenaEffectPreload::Load(*Now);
		}
	});
}

int32 ArenaUE2Effects::GetSpawnCount(const FString& PkgClass)
{
	const int32* N = ArenaUE2EffectsLocal::SpawnCounts().Find(PkgClass);
	return N ? *N : 0;
}

FString ArenaUE2Effects::SpriteTexturePath(const FString& UE2Path)
{
	// "Pkg.Group.Name" -> textures/<Pkg>/<Group.Name>.png, or a material's base texture (materials/<Pkg>/<Group.Name>.json)
	FString Pkg, Rest;
	if (!UE2Path.Split(TEXT("."), &Pkg, &Rest))
	{
		return FString();
	}
	const FString Cache = ArenaContent::GetCacheDir();
	FString TexPath = UE2Path;
	if (!FPaths::FileExists(FPaths::Combine(Cache, TEXT("textures"), Pkg, Rest + TEXT(".png"))))
	{
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *FPaths::Combine(Cache, TEXT("materials"), Pkg, Rest + TEXT(".json"))))
		{
			return FString();
		}
		TSharedPtr<FJsonObject> J;
		const TSharedRef<TJsonReader<>> JR = TJsonReaderFactory<>::Create(Text);
		if (!FJsonSerializer::Deserialize(JR, J) || !J.IsValid() || !J->TryGetStringField(TEXT("base_texture"), TexPath))
		{
			return FString();
		}
		if (!TexPath.Split(TEXT("."), &Pkg, &Rest))
		{
			return FString();
		}
	}
	return FString::Printf(TEXT("Textures/%s/%s"), *Pkg, *Rest.Replace(TEXT("."), TEXT("_")));
}

// ---------------------------------------------------------------------------------------------
// Test hook: -UE2FXTest
// ---------------------------------------------------------------------------------------------

bool UArenaUE2FXTestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
#if UE_BUILD_SHIPPING
	return false;
#else
	return FCString::Strifind(FCommandLine::Get(), TEXT("-UE2FXTest")) != nullptr;
#endif
}

bool UArenaUE2FXTestSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UArenaUE2FXTestSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UArenaUE2FXTestSubsystem, STATGROUP_Tickables);
}

void UArenaUE2FXTestSubsystem::Fire(bool bIonStrike)
{
	UWorld* World = GetWorld();
	APlayerController* PC = World->GetFirstPlayerController();
	if (!PC || !PC->PlayerCameraManager)
	{
		return;
	}
	// the viewer survives the blast (screenshots of the whole effect)
	if (AArenaCharacter* Me = Cast<AArenaCharacter>(PC->GetPawn()))
	{
		Me->Health = 100000.f;
	}
	const FVector Eye = PC->PlayerCameraManager->GetCameraLocation();
	const FRotator View = PC->PlayerCameraManager->GetCameraRotation();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaUE2FXTest), false, PC->GetPawn());
	// ground points in front of the view (yaw -60 .. 60, 20 .. 50 m); the ion strike needs open sky above the point
	bool bFound = false;
	for (float Dist : { 3000.f, 2200.f, 4000.f, 5000.f })
	{
		for (float Yaw : { 0.f, -20.f, 20.f, -40.f, 40.f, -60.f, 60.f })
		{
			const FVector Dir = FRotator(0.f, View.Yaw + Yaw, 0.f).Vector();
			FHitResult Wall;
			const FVector Ahead = World->LineTraceSingleByChannel(Wall, Eye, Eye + Dir * Dist, ECC_Visibility, Q) ? Wall.Location - Dir * 100.f : Eye + Dir * Dist;
			FHitResult Ground;
			if (!World->LineTraceSingleByChannel(Ground, Ahead, Ahead - FVector(0.f, 0.f, 4000.f), ECC_Visibility, Q))
			{
				continue;
			}
			Point = Ground.ImpactPoint;
			if (!bIonStrike)
			{
				bFound = FVector::Dist(Point, Eye) > 1500.f;
			}
			else if (AArenaIonCannon* C = AArenaIonCannon::FindOrSpawn(World, Point))
			{
				bFound = C->CheckMark(nullptr, Point, false, FString());
			}
			if (bFound)
			{
				break;
			}
		}
		if (bFound)
		{
			break;
		}
	}
	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	if (!bIonStrike && Kind.Equals(TEXT("warhead"), ESearchCase::IgnoreCase))
	{
		// an unguided warhead (no instigator: team 255) coming in high from 80 m behind the point, towards it
		const FVector From = Point + FVector(0.f, 0.f, 600.f) + FRotator(0.f, View.Yaw, 0.f).Vector() * 6000.f;
		AArenaWarheadShell* W = World->SpawnActor<AArenaWarheadShell>(AArenaWarheadShell::StaticClass(), From, (Point - From).Rotation(), SP);
		if (W)
		{
			W->Launch(nullptr, TEXT("Warhead Launcher"), Point - From);
		}
		UE_LOG(LogOpenUT2k4, Log, TEXT("UE2FXTest: incoming warhead from %s to %s"), *From.ToCompactString(), *Point.ToCompactString());
		return;
	}
	if (!bIonStrike)
	{
		AArenaWarheadShell* W = World->SpawnActor<AArenaWarheadShell>(AArenaWarheadShell::StaticClass(), Point + FVector(0.f, 0.f, 400.f), FRotator(-60.f, 0.f, 0.f), SP);
		UE_LOG(LogOpenUT2k4, Log, TEXT("UE2FXTest: warhead %s"), W ? *W->GetName() : TEXT("not spawned"));
		if (W)
		{
			W->Launch(nullptr, TEXT("Warhead Launcher"), FVector(0.5f, 0.f, -1.f));
			W->BlowUp(Point);
		}
	}
	else if (AArenaIonCannon* C = AArenaIonCannon::FindOrSpawn(World, Point))
	{
		const bool bOk = C->CheckMark(nullptr, Point, true, TEXT("Orbital Designator"));
		UE_LOG(LogOpenUT2k4, Log, TEXT("UE2FXTest: ion cannon at %s marks %s: %s"), *C->GetActorLocation().ToCompactString(), *Point.ToCompactString(), bOk ? TEXT("firing") : TEXT("no clear sky"));
	}
	int32 Live = 0;
	for (TActorIterator<AArenaEmitter> It(World); It; ++It)
	{
		++Live;
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("UE2FXTest: %s at %s (view %s): RedeemerExplosion %d, IonCore %d, emitters in the world %d"), bIonStrike ? TEXT("ion strike") : TEXT("nuke"),
		*Point.ToCompactString(), *Eye.ToCompactString(), ArenaUE2Effects::GetSpawnCount(TEXT("XEffects.RedeemerExplosion")), ArenaUE2Effects::GetSpawnCount(TEXT("XEffects.IonCore")), Live);
}

void UArenaUE2FXTestSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	UWorld* World = GetWorld();
	if (!World || !World->HasBegunPlay() || Step < 0)
	{
		return;
	}
	if (Kind.IsEmpty())
	{
		FParse::Value(FCommandLine::Get(), TEXT("-UE2FXTest="), Kind);
		if (Kind.IsEmpty())
		{
			Kind = TEXT("both");
		}
		FParse::Value(FCommandLine::Get(), TEXT("-UE2FXTestTime="), StartTime);
		NextTime = StartTime;
	}
	const float Now = World->GetTimeSeconds();
	if (Kind.Equals(TEXT("walkinto"), ESearchCase::IgnoreCase))
	{
		// -UE2FXWalk=x,y,z (UE2 units; with -UE2FXWalkDir=yaw degrees, else towards the nearest surface): the player's
		// pawn is put there at -UE2FXTestTime and walks forward at full input for 4 s; logs its path in UE2 units
		APlayerController* PC = World->GetFirstPlayerController();
		AArenaCharacter* Me = PC ? Cast<AArenaCharacter>(PC->GetPawn()) : nullptr;
		if (!Me || Now < StartTime)
		{
			return;
		}
		if (Step == 0)
		{
			FString P;
			FParse::Value(FCommandLine::Get(), TEXT("-UE2FXWalk="), P, false);
			TArray<FString> Parts;
			P.ParseIntoArray(Parts, TEXT(","));
			if (Parts.Num() < 3)
			{
				Step = -1;
				return;
			}
			const FVector At(FCString::Atof(*Parts[0]) * 2.f, FCString::Atof(*Parts[1]) * 2.f, FCString::Atof(*Parts[2]) * 2.f);
			Me->SetActorLocation(At, false, nullptr, ETeleportType::TeleportPhysics);
			Me->GetCharacterMovement()->Velocity = FVector::ZeroVector;
			float Yaw = 0.f;
			if (!FParse::Value(FCommandLine::Get(), TEXT("-UE2FXWalkDir="), Yaw))
			{
				float Best = 1e9f;
				FCollisionQueryParams Q(SCENE_QUERY_STAT(ArenaWalkInto), false, Me);
				for (int32 i = 0; i < 32; ++i)
				{
					const FVector Dir = FRotator(0.f, i * 11.25f, 0.f).Vector();
					FHitResult H;
					if (World->LineTraceSingleByChannel(H, At, At + Dir * 300.f, ECC_Pawn, Q) && H.Distance < Best)
					{
						Best = H.Distance;
						Yaw = (-H.ImpactNormal).GetSafeNormal2D().Rotation().Yaw;
						UE_LOG(LogOpenUT2k4, Log, TEXT("UE2FXTest: walkinto: surface %.0f UU away, normal %s (%s)"), H.Distance / 2.f, *H.ImpactNormal.ToCompactString(), *GetNameSafe(H.GetComponent()));
					}
				}
			}
			WalkYaw = Yaw;
			PC->SetControlRotation(FRotator(0.f, Yaw, 0.f));
			NextTime = Now;
			Step = 1;
			MarkTime = Now;
			return;
		}
		if (Step == 1)
		{
			Me->AddMovementInput(FRotator(0.f, WalkYaw, 0.f).Vector(), 1.f);
			if (Now >= NextTime)
			{
				NextTime = Now + 0.1f;
				const FVector L = Me->GetActorLocation() / 2.f;
				const FFindFloorResult& Fl = Me->GetCharacterMovement()->CurrentFloor;
				UE_LOG(LogOpenUT2k4, Log, TEXT("UE2FXTest: walkinto t=%.1f at (%.1f, %.1f, %.1f) UU vel %s mode %d floor %d dist %.1f normal %s impact %s line %d on %s"), Now - MarkTime, L.X, L.Y, L.Z,
					*(Me->GetVelocity() / 2.f).ToCompactString(), int32(Me->GetCharacterMovement()->MovementMode.GetValue()), Fl.IsWalkableFloor() ? 1 : 0,
					Fl.FloorDist, *Fl.HitResult.ImpactNormal.ToCompactString(), *(Fl.HitResult.ImpactPoint / 2.f).ToCompactString(), Fl.bLineTrace ? 1 : 0,
					*GetNameSafe(Fl.HitResult.GetComponent()));
			}
			if (Now - MarkTime > 4.f)
			{
				Step = -1;
			}
		}
		return;
	}
	if (Kind.Equals(TEXT("vehrest"), ESearchCase::IgnoreCase))
	{
		// every 10 s: how far each empty vehicle moved since the last check (parked vehicles must not creep)
		if (Now >= NextTime)
		{
			NextTime = Now + 10.f;
			for (TActorIterator<AArenaONS_Vehicle> It(World); It; ++It)
			{
				FVector* Last = RestPositions.Find(It->GetFName());
				if (Last && !It->HasDriver())
				{
					UE_LOG(LogOpenUT2k4, Log, TEXT("UE2FXTest: %s %s moved %.1f cm in 10 s"), *It->GetVehicleName(), *It->GetName(), FVector::Dist(*Last, It->GetActorLocation()));
				}
				RestPositions.Add(It->GetFName(), It->GetActorLocation());
			}
		}
		return;
	}
	if (Kind.Equals(TEXT("bighead"), ESearchCase::IgnoreCase))
	{
		// follow the character with the biggest head from behind (Big Head mutator checks with -AutoScreenshot)
		APlayerController* PC = World->GetFirstPlayerController();
		if (PC && Now >= NextTime)
		{
			NextTime = Now + 3.f;
			AArenaCharacter* Best = nullptr;
			for (TActorIterator<AArenaCharacter> It(World); It; ++It)
			{
				if (*It != PC->GetPawn() && It->IsAlive() && (!Best || It->HeadScale > Best->HeadScale))
				{
					Best = *It;
				}
			}
			if (Best)
			{
				PC->SetViewTarget(Best);
				if (IConsoleVariable* CV = IConsoleManager::Get().FindConsoleVariable(TEXT("arena.BehindView")))
				{
					CV->Set(1, ECVF_SetByCode);
				}
				UE_LOG(LogOpenUT2k4, Log, TEXT("UE2FXTest: viewing %s, head scale %.2f"), *Best->GetName(), Best->HeadScale);
			}
		}
		return;
	}
	if (Now < NextTime)
	{
		return;
	}
	// steps: fire, then shots at +0.15, 0.4, 0.8, 1.3, 2.0 s; "both": the ion strike 6 s after the nuke
	static const float ShotDelays[] = { 0.15f, 0.25f, 0.4f, 0.5f, 0.7f };
	if (Step == 0)
	{
		bIon = Kind.Equals(TEXT("ion"), ESearchCase::IgnoreCase);
		Fire(bIon);
		ShotIndex = Kind.Equals(TEXT("warhead"), ESearchCase::IgnoreCase) ? ShotIndex : 0;
		// the ion beam comes 0.5 s after the strike starts
		NextTime = Now + (bIon ? 0.55f : 0.f) + ShotDelays[0];
		Step = 1;
		return;
	}
	if (Step >= 1 && Step <= 5)
	{
		FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("ue2fx_%s_%d"), bIon ? TEXT("ion") : *Kind.ToLower(), ShotIndex++), false, false);
		NextTime = Now + (Step < 5 ? ShotDelays[Step] : 0.f);
		++Step;
		return;
	}
	if (Kind.Equals(TEXT("warhead"), ESearchCase::IgnoreCase) && ++ShotIndex < 30)
	{
		// five incoming warheads, 6 s apart (ShotIndex counts 5 shots per warhead)
		Step = 0;
		NextTime = Now + 6.f;
		return;
	}
	if (!bIon && Kind.Equals(TEXT("both"), ESearchCase::IgnoreCase))
	{
		bIon = true;
		Step = 0;
		Kind = TEXT("ion");
		NextTime = Now + 5.f;
		return;
	}
	Step = -1;
}
