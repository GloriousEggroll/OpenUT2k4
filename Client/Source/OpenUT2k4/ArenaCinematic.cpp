#include "ArenaCinematic.h"

#include "Algo/AnyOf.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "ArenaArt.h"
#include "ArenaContent.h"
#include "ArenaEmitters.h"
#include "ArenaHUD.h"
#include "ArenaLevelBuilder.h"
#include "ArenaMaterialAnim.h"
#include "ArenaMover.h"
#include "ArenaMusic.h"
#include "ArenaPerformanceOverlay.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeMap.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaSceneWay.h"
#include "ArenaScriptCanvas.h"
#include "ArenaTriggers.h"
#include "ArenaUE2Effects.h"
#include "ArenaUE2World.h"
#include "ArenaUserContent.h"
#include "ArenaUserSettings.h"
#include "ArenaViewShake.h"
#include "Camera/CameraTypes.h"
#include "Components/SkeletalMeshComponent.h"
#include "Convert/ArenaConvPackage.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "InputKeyEventArgs.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Net/UE2NetModWeapons.h"
#include "Net/UE2NetScriptMovement.h"
#include "Net/UE2NetScriptVisuals.h"
#include "OpenUT2k4.h"
#include "PipelineStateCache.h"
#include "UScript/ArenaUScript.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptCore.h"
#include "UScript/UScriptPresentation.h"
#include "UScript/UScriptRuntime.h"
#include "UScript/UScriptWorld.h"
#include "UObject/UObjectIterator.h"

namespace ArenaCinematicLocal
{
	using USValues::Put;
	using USValues::Read;
	using USValues::ReadObjects;

	// ENetMode, ENetRole, EDrawType
	constexpr uint8 UE2_NM_Standalone = 0, UE2_ROLE_Authority = 4, UE2_DT_Mesh = 2;

	/** Before a scene runs it stands still in the dark for at least so many pictures and at most so long (seconds), until all of it can be drawn. */
	constexpr int32 MinFrames = 4;
	constexpr double MaxWait = 3.0;

	/** The package of a map, if there is a scene in it. */
	FUSLinker* FindScene(const FString& Map, FString* OutError = nullptr)
	{
		FUSLinker* L = ArenaUScript::EnsureRuntime(OutError) ? FUSRuntime::Get().LoadPackage(FName(*Map), OutError) : nullptr;
		for (int32 Ei = 0; L && Ei < L->NumExports(); ++Ei)
		{
			const FUSClass* Class = L->GetExportClass(Ei);
			if (Class && Class->Name == TEXT("SceneManager"))
			{
				return L;
			}
		}
		return nullptr;
	}

	/** The map that UT2004 starts with on this computer ([URL] LocalMap): as its player has set it, else as it came. */
	FString GetFirstMap()
	{
		TArray<FString> Own;
#if PLATFORM_LINUX || PLATFORM_MAC
		Own.Add(FPaths::Combine(FPlatformProcess::UserHomeDir(), TEXT(".ut2004/System/UT2004.ini")));
#endif
		if (const FString Install = ArenaContent::FindUT2004Install(); !Install.IsEmpty())
		{
			Own.Add(Install / TEXT("System/UT2004.ini"));
		}
		for (const FString& File : Own)
		{
			FConfigFile Settings;
			FString Map;
			if (FPaths::FileExists(File))
			{
				Settings.Read(File);
				if (Settings.GetString(TEXT("URL"), TEXT("LocalMap"), Map))
				{
					return Map;
				}
			}
		}
		TArray<FString> Maps;
		return FUSRuntime::Get().GetConfigValue(TEXT("URL"), TEXT("LocalMap"), Maps, FUSRuntime::EConfigSource::System) && Maps.Num() ? Maps.Last() : FString();
	}

	/** The command line gives the game something else to do than to show its opening: a test, a tool, a server to join. */
	bool HasOtherPlans()
	{
		for (const TCHAR* Option : { TEXT("-NoOpening"), TEXT("-UE2Connect="), TEXT("-Auto"), TEXT("-Convert"), TEXT("-Setup"), TEXT("-UScript"), TEXT("-ArenaWindowTest="), TEXT("-unattended") })
		{
			if (FCString::Stristr(FCommandLine::Get(), Option))
			{
				return true;
			}
		}
		return false;
	}
}

using namespace ArenaCinematicLocal;

// =============================================================================================
// FArenaCinematicScene
// =============================================================================================

/**
 * The script world of a filmed scene: the map's own actors with their actions and scenes, as UT2004's engine makes them when it
 * loads the map, and what comes from them. There is nobody else in it: the level's game and its player are there for the
 * scripts to find, nothing of theirs runs.
 */
class FArenaCinematicScene final : public FUSWorld
{
public:
	explicit FArenaCinematicScene(UWorld& InWorld) : World(&InWorld), Visuals(&InWorld)
	{
	}

	virtual ~FArenaCinematicScene() override
	{
		for (const FUSObject* O : GetObjects())
		{
			if (O->Linker)
			{
				O->Linker->DetachExportObject(O);
			}
		}
	}

	/** Makes the actors of the map, which is built already, and runs their first events. False: it cannot be shown. */
	bool Load(const FString& Map, FString& OutError)
	{
		FUSLinker* L = FindScene(Map, &OutError);
		if (!L)
		{
			OutError = OutError.IsEmpty() ? TEXT("there is no scene in it") : OutError;
			return false;
		}
		USProps().Resolve();
		const FUSEngineProps& P = USProps();
		FUSRuntime& RT = FUSRuntime::Get();
		XLevel = ConstructObject(RT.FindClass(TEXT("Engine.Level")), L->PackageObject, TEXT("MyLevel"));

		// ---- what script works with are objects of this world; the content that they name stays the package's ----
		const FUSClass* const Kinds[] = { RT.ActorClass, RT.FindClass(TEXT("GamePlay.ScriptedAction")), RT.FindClass(TEXT("Engine.MatObject")) };
		TMap<int32, FUSObject*> Own;
		for (int32 Ei = 0; Ei < L->NumExports(); ++Ei)
		{
			FUSClass* Class = L->GetExportClass(Ei);
			if (!Class || !Class->EnsureLoaded() || Class->Name == TEXT("Brush") || Class->Name == TEXT("Camera")
				|| !Algo::AnyOf(Kinds, [Class](const FUSClass* Kind) { return Kind && Class->IsChildOf(Kind); }))
			{
				continue;
			}
			if (FUSObject* O = ConstructObject(Class, L->PackageObject, FName(*L->GetExportName(Ei))))
			{
				L->SetExportObject(Ei, O);
				Own.Add(Ei, O);
			}
		}
		for (const TPair<int32, FUSObject*>& Each : Own)
		{
			L->LoadInstanceProperties(Each.Key, Each.Value);
		}
		// (the level's own order: a trigger's first actions reach only what starts before it)
		TArray<int32> Order;
		FConvReader Rest;
		if (!L->Pkg->ReadActors(Order, Rest))
		{
			OutError = Rest.Error;
			return false;
		}
		for (const int32 Index : Order)
		{
			FUSObject* O = Own.FindRef(Index - 1);
			if (!O)
			{
				continue;
			}
			if (O->IsA(TEXT("LevelInfo")))
			{
				Level = Level ? Level : O;
			}
			else if (O->IsA(TEXT("DefaultPhysicsVolume")))
			{
				Volume = O;
			}
			else
			{
				Actors.Add(O);
			}
		}
		Volume = Volume ? Volume : ConstructObject(RT.FindClass(TEXT("Engine.DefaultPhysicsVolume")), L->PackageObject);
		static const FName GameKind(TEXT("CinematicGame"));
		Game = Level ? ConstructObject(RT.FindClass(Read<FString>(Level, TEXT("DefaultGameType"))), L->PackageObject) : nullptr;
		if (!XLevel || !Volume || !Game || !Game->IsA(GameKind))
		{
			OutError = TEXT("it is a map to play on");
			return false;
		}
		for (FUSObject* O : Actors)
		{
			Enter(*O);
		}
		for (FUSObject* O : { Level, Volume, Game })
		{
			Enter(*O);
		}
		if (const FString Unknown = FindUnknown(); !Unknown.IsEmpty())
		{
			OutError = FString::Printf(TEXT("%s is not implemented"), *Unknown);
			return false;
		}
		P.NetMode.Set<uint8>(Level, UE2_NM_Standalone);
		P.TimeDilation.Set<float>(Level, 1.f); // (CinematicGame.SetGameSpeed)
		P.TimeSeconds.Set<float>(Level, 0.f);
		P.Game.Set<FUSObject*>(Level, Game);
		Put<uint8>(Level, TEXT("DetailMode"), uint8(FMath::Clamp(UArenaUserSettings::Get()->EffectsDetail, 0, 2)));

		// ---- what the map builder shows of them ----
		TMap<FName, AStaticMeshActor*> Things;
		for (TActorIterator<AStaticMeshActor> It(World.Get()); It; ++It)
		{
			for (const FName Tag : It->Tags)
			{
				Things.Add(Tag, *It);
			}
		}
		for (FUSObject* O : Actors)
		{
			AActor* Native = ArenaUE2World::FindActorByName(World.Get(), O->GetName());
			if (O->IsA(TEXT("Mover")))
			{
				if (AArenaMover* Mover = Cast<AArenaMover>(Native))
				{
					Built.Add(O).Actor = Mover;
				}
			}
			else if (O->IsA(TEXT("KActor")) || O->IsA(TEXT("StaticMeshActor")))
			{
				if (AStaticMeshActor* Thing = Things.FindRef(O->Name))
				{
					Built.Add(O).Actor = Thing;
				}
			}
			else if (Native && Native->IsA<AArenaEmitter>())
			{
				Built.Add(O).Actor = Native;
			}
			else
			{
				if (Native && Native->IsA<AArenaUE2EventActor>())
				{
					Native->Destroy(); // (it stands in for this one's script)
					Native = nullptr;
				}
				if (Read<uint8>(O, TEXT("DrawType")) == UE2_DT_Mesh && !Native)
				{
					Drawn.Add(O);
				}
			}
		}

		// ---- the level starts ----
		for (TPair<FUSObject*, FBuilt>& Each : Built)
		{
			Each.Value.bHidden = P.bHidden.Get<uint32>(Each.Key) != 0;
		}
		P.bBegunPlay.Set<uint32>(Level, 1u);
		Put<uint32>(Level, TEXT("bStartup"), 1u);
		const TArray<FUSObject*> Placed = Actors;
		for (const TCHAR* Event : { TEXT("PreBeginPlay"), TEXT("BeginPlay"), TEXT("PostBeginPlay"), TEXT("SetInitialState"), TEXT("PostNetBeginPlay") })
		{
			for (FUSObject* O : Placed)
			{
				// (the map's projectors are up already, UArenaProjectorSubsystem: their own code would attach them once more)
				if (!O->IsPendingKill() && !O->IsA(TEXT("Projector")))
				{
					USActors::CallEvent(O, Event);
				}
			}
		}
		for (FUSObject* O : Placed)
		{
			P.bScriptInitialized.Set<uint32>(O, 1u);
			if (!O->IsPendingKill())
			{
				FindCarrier(*O);
				Riding.Add(O, GetPose(*O));
			}
		}
		Put<uint32>(Level, TEXT("bStartup"), 0u);

		// ---- the viewer ----
		Player = ConstructObject(RT.FindClass(Read<FString>(Game, TEXT("PlayerControllerClassName"))), L->PackageObject);
		FUSObject* HUD = ConstructObject(RT.FindClass(Read<FString>(Game, TEXT("HUDType"))), L->PackageObject);
		FUSObject* Viewport = ConstructObject(RT.FindClass(TEXT("Engine.Viewport")), ConstructObject(RT.FindClass(TEXT("Engine.Client"))));
		if (!Player || !HUD || !Viewport)
		{
			OutError = TEXT("classes of the game are missing");
			return false;
		}
		Enter(*Player);
		Enter(*HUD);
		Put(Viewport, TEXT("Actor"), Player);
		Put(Player, TEXT("Player"), Viewport);
		Put(Player, TEXT("ViewTarget"), Player);
		Put(Player, TEXT("MyHud"), HUD);
		Put(HUD, TEXT("PlayerOwner"), Player);
		P.SetActorOwner(HUD, Player);
		if (FUSObject* const Info = ConstructObject(RT.FindClass(TEXT("Engine.GameReplicationInfo")), L->PackageObject))
		{
			// (without one the player takes no messages)
			Enter(*Info);
			Put(Game, TEXT("GameReplicationInfo"), Info);
			Put(Player, TEXT("GameReplicationInfo"), Info);
		}
		if (FUSObject* const Teller = ConstructObject(RT.FindClass(TEXT("Engine.BroadcastHandler")), L->PackageObject))
		{
			Enter(*Teller);
			Put(Game, TEXT("BroadcastHandler"), Teller);
		}
		P.LinkController(Level, Player, true);
		CleanupDestroyed();
		UE_LOG(LogOpenUT2k4, Log, TEXT("Cinematic: %s: %d actors, %d shown by their script"), *Map, Actors.Num(), Drawn.Num());
		return true;
	}

	/** Shows it as it stands at the beginning, and loads what comes only later, so that nothing has to wait for it then. */
	void Prepare()
	{
		FindSwitches();
		Show();
		TSet<FName> Sequences;
		for (const FUSObject* O : GetObjects())
		{
			if (!O->IsA(TEXT("ScriptedAction")))
			{
				continue;
			}
			for (const FUSProperty* P : O->Class->RefProps)
			{
				P->VisitReferences(O->Data + P->Offset, [](const FUSObject* Ref)
				{
					if (Ref && Ref->IsA(TEXT("Sound")))
					{
						ArenaRuntimeContent::LoadSoundByObjectPath(Ref->GetPathName());
					}
				});
			}
			if (O->IsA(TEXT("ACTION_PlayAnim")))
			{
				Sequences.Add(Read<FName>(O, TEXT("BaseAnim")));
			}
		}
		// what the animations bring along: sounds, and effects, of which each is there for a moment, in the dark
		FVector Eye;
		FRotator Looks;
		GetView(Eye, Looks);
		TSet<FString> Effects;
		for (FUSObject* O : Drawn)
		{
			for (const FName Sequence : Sequences)
			{
				const UArenaRuntimeAnimSequence* Anim = Cast<UArenaRuntimeAnimSequence>(FindAnim(O, Sequence));
				for (const FArenaAnimNotify& Event : Anim ? Anim->UE2Notifies : TArray<FArenaAnimNotify>())
				{
					if (Event.Class == TEXT("AnimNotify_Sound"))
					{
						ArenaRuntimeContent::LoadSoundByObjectPath(Event.Props.Str(TEXT("Sound")));
					}
					else if (Event.Class == TEXT("AnimNotify_Effect"))
					{
						Effects.Add(Event.Props.Str(TEXT("EffectClass")));
					}
				}
			}
		}
		for (const FString& Effect : Effects)
		{
			Samples.Add(ArenaUE2Effects::SpawnEmitter(World.Get(), Effect, Eye + Looks.Vector() * 1000.0, FRotator::ZeroRotator));
		}
	}

	/** The viewer is there: from now on it runs (CinematicGame.PostLogin). */
	void Start()
	{
		// (by now the level can be asked what is where)
		for (FUSObject* O : TArray<FUSObject*>(Actors))
		{
			if (O->IsA(TEXT("Pawn")) && !USProps().Base.Get<FUSObject*>(O))
			{
				FindCarrier(*O);
			}
		}
		if (const FString Song = Read<FString>(Level, TEXT("Song")); !Song.IsEmpty() && Song != TEXT("None"))
		{
			PlayMusic(Song, 0.f);
		}
		for (const TWeakObjectPtr<AArenaEmitter>& Sample : Samples)
		{
			if (Sample.IsValid())
			{
				Sample->Destroy();
			}
		}
		Samples.Empty();
		SendEvent(Player, TEXT("startgame"), Player, nullptr, true);
	}

	void Tick(float DeltaSeconds)
	{
		const FUSEngineProps& P = USProps();
		static const FName FilmKind(TEXT("SceneManager"));
		TimeSeconds += DeltaSeconds;
		P.TimeSeconds.Set<float>(Level, TimeSeconds);
		USActors::FRound Round;
		while (Round.Run(Actors, [&](FUSObject* O)
		{
			USActors::Tick(O, DeltaSeconds);
			if (O->IsA(FilmKind))
			{
				TickFilm(*O, DeltaSeconds); // (in its turn: what starts after it hears its events in the same frame)
			}
			if (!O->IsPendingKill() && USActors::Age(O, DeltaSeconds))
			{
				UE2NetScriptMovement::Move(O, DeltaSeconds, World.Get(), Level);
			}
			if (!O->IsPendingKill())
			{
				Carry(*O);
			}
		}))
		{
		}
#if !UE_BUILD_SHIPPING
		static const bool bLog = FParse::Param(FCommandLine::Get(), TEXT("SceneObjects"));
		if (static double Next = 0.0; bLog && TimeSeconds >= Next)
		{
			// (as the test mutator writes it with the original)
			Next = TimeSeconds + 0.5;
			for (FUSObject* O : Actors)
			{
				if (O->IsA(TEXT("Mover")) || O->IsA(TEXT("Pawn")) || O->IsA(TEXT("Emitter")) || O->IsA(TEXT("KActor")))
				{
					const FUSVector At = P.Location.Get<FUSVector>(O);
					const FUSRotator Turn = P.Rotation.Get<FUSRotator>(O);
					const FUSObject* const Base = P.Base.Get<FUSObject*>(O);
					UE_LOG(LogOpenUT2k4, Log, TEXT("CAMO %.2f %s %s %.2f %.2f %.2f %d %d %d %s - %d"), double(TimeSeconds), *O->GetName(), P.bHidden.Get<uint32>(O) ? TEXT("True") : TEXT("False"), At.X, At.Y, At.Z,
						Turn.Pitch, Turn.Yaw, Turn.Roll, Base ? *Base->GetName() : TEXT("None"), P.Physics.Get<uint8>(O));
				}
			}
		}
#endif
		Show();
		for (const FUE2NetScriptVisuals::FAnimStep& Step : Visuals.TakeAnimSteps())
		{
			if (!Step.Actor->IsPendingKill())
			{
				Step.Tell();
			}
		}
		for (FUSObject* O : TArray<FUSObject*>(MoveTemp(Fresh)))
		{
			Visuals.Show(O, [this](FUSObject* Other) { return GetBuilt(Other); });
		}
		Fresh.Reset();
		for (FUSObject* O : Visuals.TakeFinished())
		{
			DestroyActor(O);
		}
		CleanupDestroyed();
	}

	/** SubActionGameSpeed: how fast the level's time goes. */
	double GetPace() const { return Pace; }
	/** The field of view on a 4:3 screen, if the film says one (else 0). */
	double GetFov() const { return Fov; }
	/** The camera has jumped since this was last asked. */
	bool TakeCut() { const bool bWas = bCut; bCut = false; return bWas; }
	/** The picture is shown as a film (SceneManager.bCinematicView). */
	bool IsWide() const { return Shown && Read<uint32>(Shown, TEXT("bCinematicView")) != 0; }

	/** The viewer's HUD: what is written beneath the picture. */
	void DrawHUD(UCanvas* Canvas, APlayerController* Native)
	{
		FUSObject* const HUD = Read<FUSObject*>(Player, TEXT("MyHud"));
		FUSFunction* const F = HUD ? USVM::FindFunction(HUD, TEXT("PostRender")) : nullptr;
		CanvasObj = CanvasObj || !F ? CanvasObj : ConstructObject(FUSRuntime::Get().FindClass(TEXT("Engine.Canvas")));
		if (!CanvasObj)
		{
			return;
		}
		Backend.Time = TimeSeconds;
		Backend.Begin(CanvasObj, Canvas, Native);
		FUSParms(F).Object(CanvasObj).Call(HUD);
		Backend.End();
	}

	/** Its script has ended it. */
	bool IsOver() const { return bOver; }
	/** Seconds since its start. */
	double GetTime() const { return TimeSeconds; }
	/** For tests: how far the figures' animations are (frames), and where the movers are. */
	FString Describe() const
	{
		FString Out;
		for (FUSObject* O : Drawn)
		{
			const AUE2NetScriptVisual* Body = Cast<AUE2NetScriptVisual>(Visuals.Find(O));
			UAnimSingleNodeInstance* Anim = Body && Body->Skeletal ? Body->Skeletal->GetSingleNodeInstance() : nullptr;
			if (const UAnimSequence* Sequence = Anim ? Cast<UAnimSequence>(Anim->GetCurrentAsset()) : nullptr)
			{
				Out += FString::Printf(TEXT(" %s %.2f"), *Sequence->GetName(), Anim->GetCurrentTime() * Sequence->GetSamplingFrameRate().AsDecimal());
			}
		}
		for (const TPair<FUSObject*, FBuilt>& Each : Built)
		{
			if (Read<uint32>(Each.Key, TEXT("bHidden")) == 0)
			{
				const FUSVector At = Each.Value.Location;
				Out += FString::Printf(TEXT(" %s %.2f,%.2f,%.2f roll %d"), *Read<FName>(Each.Key, TEXT("Tag")).ToString(), At.X, At.Y, At.Z, Each.Value.Rotation.Roll);
			}
		}
		return Out;
	}

	void GetView(FVector& OutLocation, FRotator& OutRotation) const
	{
		OutLocation = USUnits::FromUE2(USProps().Location.Get<FUSVector>(Player));
		OutRotation = USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Player));
	}

	/** The alpha: how much of the picture it covers. */
	FLinearColor GetFade() const
	{
		const float Scale = Read<FUSVector>(Player, TEXT("FlashScale"), FUSVector(1.f, 1.f, 1.f)).X;
		FLinearColor Fade = FadeColor;
		Fade.A = 1.f - FMath::FloorToFloat(255.f * FMath::Clamp(Scale, 0.f, 1.f)) / 255.f;
		return Fade;
	}

	// ---- FUSWorld ----
	virtual FUSObject* GetLocalPlayerController() override { return Player; }
	virtual UWorld* GetPresentationWorld() override { return World.Get(); }
	virtual FUSObject* GetHitActor(const AActor* Native) override { return Level; }
	virtual bool HasPresentationAnim(FUSObject* Actor, FName Sequence) override { return FindAnim(Actor, Sequence) != nullptr; }
	virtual bool GetPresentationBone(FUSObject* Actor, FName Bone, FTransform& OutTransform) override
	{
		const AUE2NetScriptVisual* Body = Cast<AUE2NetScriptVisual>(Visuals.Find(Actor));
		if (!Body || !Body->Skeletal)
		{
			return false;
		}
		OutTransform = ArenaRuntimeSkeletal::GetBoneFrame(*Body->Skeletal, Bone);
		return true;
	}
	virtual void LinkController(FUSObject* Controller, bool bAdd) override { USProps().LinkController(Level, Controller, bAdd); }
	virtual bool HearsUpClose(const FUSObject& Actor, bool bAttenuate) const override { return true; }
	virtual bool IsInterpolating(const FUSObject* Mover) const override { return Read<uint32>(Mover, TEXT("bInterpolating")) != 0; }
	virtual int32 PlayMusic(const FString& Song, float FadeSeconds) override
	{
		if (UArenaMusicSubsystem* const Music = GetMusic(); Music && !Song.IsEmpty())
		{
			Music->PlaySong(Song, FadeSeconds);
			return ++NumSongs;
		}
		return 0;
	}
	virtual void StopMusic(int32 Song, float FadeSeconds) override
	{
		// (one plays at a time: an older one has ended with the next)
		if (UArenaMusicSubsystem* const Music = GetMusic(); Music && (Song == 0 || Song == NumSongs))
		{
			Music->StopSong(FadeSeconds);
		}
	}
	virtual bool RunConsoleCommand(FUSObject* From, const FString& Command, FString& Out) override
	{
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Cinematic: %.3f command %s"), double(TimeSeconds), *Command);
		if (Command.TrimStartAndEnd().Equals(TEXT("disconnect"), ESearchCase::IgnoreCase))
		{
			bOver = true;
			return true;
		}
		return false;
	}

	/** Actor.TriggerEvent: whoever is not static, then the level's navigation points. */
	virtual void SendEvent(FUSObject* From, FName Event, FUSObject* Other, FUSObject* Instigator, bool bTrigger) override
	{
		const FUSEngineProps& P = USProps();
		static const FName Point(TEXT("NavigationPoint"));
		if (Event.IsNone())
		{
			return;
		}
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Cinematic: %.3f %s of %s"), double(TimeSeconds), *Event.ToString(), From ? *From->GetName() : TEXT("nobody"));
		for (FUSObject* O : TArray<FUSObject*>(Actors))
		{
			if (O->IsPendingKill() || P.Tag.Get<FName>(O) != Event || (P.bStatic.Get<uint32>(O) && !O->IsA(Point)))
			{
				continue;
			}
			const FBuilt* const Its = Built.Find(O);
			if (AArenaEmitter* const Emitter = Its ? Cast<AArenaEmitter>(Its->Actor.Get()) : nullptr)
			{
				if (bTrigger)
				{
					Emitter->Trigger(nullptr, nullptr);
				}
			}
			else if (FUSFunction* F = USVM::FindFunction(O, bTrigger ? TEXT("Trigger") : TEXT("UnTrigger")))
			{
				FUSParms(F).Object(Other).Object(Instigator).Call(O);
			}
		}
		// (the game hears this one, unless the map is the end of the game: CinematicGame.PostBeginPlay. It opens the main menu.)
		static const FName ToMenu(TEXT("BackToMenu"));
		if (bTrigger && Event == ToMenu && Read<FString>(Level, TEXT("Title")) != TEXT("End Game"))
		{
			bOver = true;
		}
	}

	virtual FUSObject* SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner) override
	{
		if (!Class || !Class->EnsureLoaded() || (Class->ClassFlags & USFlags::CLASS_Abstract) || !Class->IsChildOf(FUSRuntime::Get().ActorClass))
		{
			return nullptr;
		}
		FUSObject* O = ConstructObject(Class, Level->Outer);
		if (!O)
		{
			return nullptr;
		}
		const FUSEngineProps& P = USProps();
		Enter(*O);
		P.Tag.Set<FName>(O, Class->Name);
		P.Location.Set<FUSVector>(O, Location ? *Location : FUSVector());
		P.Rotation.Set<FUSRotator>(O, Rotation ? *Rotation : FUSRotator());
		P.SetActorOwner(O, Owner);
		P.Instigator.Set<FUSObject*>(O, Spawner ? P.Instigator.Get<FUSObject*>(Spawner) : nullptr);
		USActors::InstanceSubobjects(O, TEXT("Emitters"));
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Cinematic: %.3f %s appears"), double(TimeSeconds), *O->GetName());
		Actors.Add(O);
		Drawn.Add(O);
		Fresh.Add(O);
		USActors::BeginPlay(O);
		if (O->IsPendingKill())
		{
			return nullptr;
		}
		P.bScriptInitialized.Set<uint32>(O, 1u);
		if (!Tag.IsNone())
		{
			P.Tag.Set<FName>(O, Tag);
		}
		return O;
	}

	virtual bool DestroyActor(FUSObject* Actor) override
	{
		const FUSEngineProps& P = USProps();
		if (!Actor || Actor->IsPendingKill() || P.bPendingDelete.Get<uint32>(Actor))
		{
			return true;
		}
		if (!Actors.Contains(Actor) || P.bStatic.Get<uint32>(Actor) || P.bNoDelete.Get<uint32>(Actor))
		{
			return false;
		}
		P.bPendingDelete.Set<uint32>(Actor, 1u);
		USActors::CallEvent(Actor, TEXT("EndState"));
		USActors::CallEvent(Actor, TEXT("Destroyed"));
		P.NotifyOwner(Actor, TEXT("LostChild"));
		USActors::SetBase(Actor, nullptr);
		P.bDeleteMe.Set<uint32>(Actor, 1u);
		Visuals.Forget(Actor);
		Actors.Remove(Actor);
		Drawn.Remove(Actor);
		Fresh.Remove(Actor);
		Built.Remove(Actor);
		if (Actor->Linker)
		{
			Actor->Linker->DetachExportObject(Actor);
		}
		MarkPendingKill(Actor);
		return true;
	}

	virtual void KillEmitter(FUSObject* Emitter) override
	{
		Put<uint32>(Emitter, TEXT("AutoDestroy"), 1u);
		USPresentation::AddCall(Emitter, { USPresentation::FEmitterCall::EKind::Kill });
	}

private:
	TWeakObjectPtr<UWorld> World;
	FUE2NetScriptVisuals Visuals;
	FUSObject* XLevel = nullptr;
	FUSObject* Level = nullptr;
	FUSObject* Volume = nullptr;
	FUSObject* Game = nullptr;
	FUSObject* Player = nullptr;
	/** All that runs, what of it Visuals shows, and what of that came with the last code run. */
	TArray<FUSObject*> Actors, Drawn, Fresh;
	/** Those that the map builder has made, and where they were shown last. */
	struct FBuilt
	{
		TWeakObjectPtr<AActor> Actor;
		FUSVector Location;
		FUSRotator Rotation;
		bool bPlaced = false;
		bool bHidden = false;
	};
	/** Where the actors were when those whom they carry were last taken along. */
	TMap<FUSObject*, FTransform> Riding;
	TMap<FUSObject*, FBuilt> Built;
	TArray<TWeakObjectPtr<AArenaEmitter>> Samples;
	FLinearColor FadeColor = FLinearColor::Black;
	bool bOver = false;
	int32 NumSongs = 0;

	UArenaMusicSubsystem* GetMusic() const
	{
		const UGameInstance* const Instance = World.IsValid() ? World->GetGameInstance() : nullptr;
		return Instance ? Instance->GetSubsystem<UArenaMusicSubsystem>() : nullptr;
	}

	/** A MaterialSwitch that the map's MaterialTriggers turn on, and what shows it. */
	struct FSwitch
	{
		FUSObject* Material = nullptr;
		/** What it shows now: the path. */
		FString Shown;
		TSet<FString> Seen;
		TArray<TPair<TWeakObjectPtr<UStaticMeshComponent>, int32>> Slots;
	};
	TArray<FSwitch> Switches;

	void FindSwitches()
	{
		static const FName Kind(TEXT("MaterialSwitch"));
		for (const FUSObject* Trigger : Actors)
		{
			for (FUSObject* Material : Trigger->IsA(TEXT("MaterialTrigger")) ? ReadObjects(Trigger, TEXT("MaterialsToTrigger")) : TArray<FUSObject*>())
			{
				if (!Material || !Material->IsA(Kind) || !FUSRuntime::Get().MaterializePlaceholder(Material) || Switches.ContainsByPredicate([Material](const FSwitch& S) { return S.Material == Material; }))
				{
					continue;
				}
				USActors::CallEvent(Material, TEXT("Reset")); // (as its trigger has done: the material had no values then)
				FSwitch& New = Switches.AddDefaulted_GetRef();
				New.Material = Material;
				const FString Its = Material->GetPathName();
				for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
				{
					for (int32 Slot = 0; It->GetWorld() == World.Get() && Slot < It->GetNumMaterials(); ++Slot)
					{
						if (ArenaRuntimeContent::GetSourcePath(It->GetMaterial(Slot)).Equals(Its, ESearchCase::IgnoreCase))
						{
							New.Slots.Emplace(*It, Slot);
						}
					}
				}
				UE_LOG(LogOpenUT2k4, Log, TEXT("Cinematic: %s is to be seen in %d places"), *Material->GetPathName(), New.Slots.Num());
				for (const FUSObject* Each : ReadObjects(Material, TEXT("Materials")))
				{
					if (Each)
					{
						ArenaRuntimeContent::LoadMaterialByObjectPath(Each->GetPathName()); // (nothing has to wait for it then)
					}
				}
			}
		}
	}

	void ShowSwitches()
	{
		for (FSwitch& S : Switches)
		{
			const FUSObject* const Now = Read<FUSObject*>(S.Material, TEXT("Material"));
			if (const FString Path = Now ? Now->GetPathName() : FString(); !Path.IsEmpty() && Path != S.Shown)
			{
				S.Shown = Path;
				UMaterialInterface* const Material = ArenaRuntimeContent::LoadMaterialByObjectPath(Path);
				for (const TPair<TWeakObjectPtr<UStaticMeshComponent>, int32>& Each : S.Slots)
				{
					if (UStaticMeshComponent* const Comp = Each.Key.Get())
					{
						Comp->SetMaterial(Each.Value, Material);
						if (Cast<AArenaMover>(Comp->GetOwner()))
						{
							ArenaRuntimeContent::SetMovableMaterials(*Comp);
						}
						if (!S.Seen.Contains(Path))
						{
							ArenaMaterialAnim::Restart(Cast<UMaterialInstanceDynamic>(Comp->GetMaterial(Each.Value)));
						}
					}
				}
				S.Seen.Add(Path);
				UE_LOG(LogOpenUT2k4, Verbose, TEXT("Cinematic: %.3f %s shows %s"), TimeSeconds, *S.Material->GetPathName(), *Path);
			}
		}
	}

	/** ECamOrientation */
	enum EOrientation : uint8 { Orient_None, Orient_LookAt, Orient_FacePath, Orient_Interpolate, Orient_Dolly };

	/** A SceneManager at work. All seconds are its scene's; places in UT2004's units, angles as they are saved, 65536 a turn. */
	struct FFilm
	{
		/** An action: the camera goes from place to place, and turns. */
		struct FMove
		{
			FUSObject* Action = nullptr;
			double Start = 0.0, Duration = 0.0;
			FVector From = FVector::ZeroVector, To = FVector::ZeroVector, FromTurn = FVector::ZeroVector, ToTurn = FVector::ZeroVector;
			/** The two points between them that bend the way there. */
			FVector Leave = FVector::ZeroVector, Arrive = FVector::ZeroVector;
			bool bCurved = false;
			FVector At(double Share) const { return bCurved ? ArenaSceneWay::Curve(From, Leave, Arrive, To, Share) : FMath::Lerp(From, To, Share); }
		};
		/** A sub-action. */
		struct FCue
		{
			FUSObject* What = nullptr;
			double Start = 0.0, Duration = 0.0;
			bool bBegun = false, bOver = false;
		};
		FUSObject* Manager = nullptr;
		TArray<FMove> Moves;
		TArray<FCue> Cues;
		double Time = 0.0, Length = 0.0, Rate = 1.0;
		int32 Last = INDEX_NONE;
		FVector Place = FVector::ZeroVector, Turn = FVector::ZeroVector;
		/** The orientation that rules now, and how it began. */
		uint8 Orientation = Orient_FacePath;
		FUSObject* LookAt = nullptr;
		FUSObject* Ride = nullptr;
		double OrientedAt = 0.0, EaseIn = 0.0;
		FVector TurnThen = FVector::ZeroVector, RideOffset = FVector::ZeroVector;
	};
	TArray<TUniquePtr<FFilm>> Films;
	/** The manager whose film the viewer sees, if one is running. */
	FUSObject* Shown = nullptr;
	double Pace = 1.0, Fov = 0.0;
	bool bCut = false;
	FUSObject* CanvasObj = nullptr;
	FArenaScriptCanvas Backend;

	/** What each actor of a level has. */
	void Enter(FUSObject& Actor)
	{
		const FUSEngineProps& P = USProps();
		P.Level.Set<FUSObject*>(&Actor, Level);
		P.XLevel.Set<FUSObject*>(&Actor, XLevel);
		P.Role.Set<uint8>(&Actor, UE2_ROLE_Authority);
		P.SetInitialVolume(&Actor, Volume);
		Put<uint32>(&Actor, TEXT("bGameRelevant"), 1u); // (there is no mutator to ask: Actor.PreBeginPlay)
	}

	UAnimSequence* FindAnim(const FUSObject* Actor, FName Sequence) const
	{
		const FUSObject* Mesh = Read<FUSObject*>(Actor, TEXT("Mesh"));
		const FString Prefix = Mesh && !Sequence.IsNone() ? UE2NetModWeapons::AnimPrefixForMesh(Mesh->GetPathName()) : FString();
		return Prefix.IsEmpty() ? nullptr : ArenaArt::Load<UAnimSequence>(Prefix + Sequence.ToString());
	}

	USceneComponent* GetBuilt(FUSObject* O) const
	{
		const FBuilt* B = Built.Find(O);
		return B && B->Actor.IsValid() ? B->Actor->GetRootComponent() : nullptr;
	}

	static FTransform GetPose(FUSObject& O)
	{
		const FUSEngineProps& P = USProps();
		return FTransform(USUnits::FromUE2(P.Rotation.Get<FUSRotator>(&O)), P.Location.Get<FUSVector>(&O).ToFVector());
	}

	/** What carries it from the beginning: the actor whose tag or name is its AttachTag, else for a figure the mover that it stands on. */
	void FindCarrier(FUSObject& O)
	{
		const FUSEngineProps& P = USProps();
		const FName Tag = Read<FName>(&O, TEXT("AttachTag"));
		FUSObject* Carrier = nullptr;
		if (!Tag.IsNone())
		{
			FUSObject* const* const It = Actors.FindByPredicate([&O, Tag, &P](FUSObject* Other) { return Other != &O && (P.Tag.Get<FName>(Other) == Tag || Other->Name == Tag); });
			Carrier = It ? *It : nullptr;
		}
		else if (O.IsA(TEXT("Pawn")))
		{
			const FVector From = USUnits::FromUE2(P.Location.Get<FUSVector>(&O));
			FHitResult Hit;
			const FVector Down(0.0, 0.0, (P.CollisionHeight.Get<float>(&O) + 40.0) * ArenaUE2World::Scale);
			if (World->LineTraceSingleByChannel(Hit, From, From - Down, ECC_Pawn, FCollisionQueryParams(SCENE_QUERY_STAT(ArenaCinematic), true)))
			{
				for (const TPair<FUSObject*, FBuilt>& Each : Built)
				{
					Carrier = Each.Value.Actor == Hit.GetActor() && Each.Key->IsA(TEXT("Mover")) ? Each.Key : Carrier;
				}
			}
		}
		if (Carrier)
		{
			USActors::SetBase(&O, Carrier);
			const FTransform Own = GetPose(O).GetRelativeTransform(GetPose(*Carrier));
			Put(&O, TEXT("RelativeLocation"), FUSVector(Own.GetLocation()));
			Put(&O, TEXT("RelativeRotation"), USUnits::ToUE2(Own.Rotator()));
		}
	}

	/** It has moved: what is based on it goes along, as if both were one. */
	void Carry(FUSObject& O)
	{
		FTransform* const Then = Riding.Find(&O);
		const FTransform Now = GetPose(O);
		if (!Then || Then->Equals(Now, 1e-4))
		{
			return;
		}
		const FTransform Before = *Then;
		*Then = Now;
		const FUSEngineProps& P = USProps();
		for (FUSObject* const Rider : TArray<FUSObject*>(ReadObjects(&O, TEXT("Attached"))))
		{
			if (!Rider || Rider->IsPendingKill() || P.Base.Get<FUSObject*>(Rider) != &O || !Read<FName>(Rider, TEXT("AttachmentBone")).IsNone())
			{
				continue;
			}
			const FTransform Its = GetPose(*Rider);
			Riding.FindOrAdd(Rider) = Its;
			const FTransform There = Its.GetRelativeTransform(Before) * Now;
			P.Location.Set<FUSVector>(Rider, FUSVector(There.GetLocation()));
			if (!Before.GetRotation().Equals(Now.GetRotation(), 1e-7))
			{
				P.Rotation.Set<FUSRotator>(Rider, USUnits::ToUE2(There.Rotator()));
			}
			Carry(*Rider);
		}
	}

	void Show()
	{
		const FUSEngineProps& P = USProps();
		for (TPair<FUSObject*, FBuilt>& Each : Built)
		{
			FBuilt& B = Each.Value;
			AArenaMover* Mover = Cast<AArenaMover>(B.Actor.Get());
			const bool bHidden = P.bHidden.Get<uint32>(Each.Key) != 0;
			if (!Mover)
			{
				if (B.Actor.IsValid() && B.bHidden != bHidden)
				{
					B.bHidden = bHidden;
					B.Actor->SetActorHiddenInGame(bHidden);
				}
				if (B.Actor.IsValid() && B.Actor->IsA<AArenaEmitter>())
				{
					// (what is based on a mover goes along)
					const FUSVector There = P.Location.Get<FUSVector>(Each.Key);
					const FUSRotator Turn = P.Rotation.Get<FUSRotator>(Each.Key);
					if (B.bPlaced && ((There - B.Location).SizeSquared() > 0.f || !(Turn == B.Rotation)))
					{
						B.Actor->SetActorLocationAndRotation(USUnits::FromUE2(There), USUnits::FromUE2(Turn));
					}
					B.bPlaced = true;
					B.Location = There;
					B.Rotation = Turn;
				}
				continue;
			}
			Mover->SetShown(!bHidden);
			const FUSVector Location = P.Location.Get<FUSVector>(Each.Key);
			const FUSRotator Rotation = P.Rotation.Get<FUSRotator>(Each.Key);
			if (!B.bPlaced || (Location - B.Location).SizeSquared() > 0.f || !(Rotation == B.Rotation))
			{
				B.bPlaced = true;
				B.Location = Location;
				B.Rotation = Rotation;
				Mover->SetNetRest(USUnits::FromUE2(Location), USUnits::FromUE2(Rotation));
			}
		}
		ShowSwitches();
		Visuals.Sync(Drawn, [this](FUSObject* O) { return GetBuilt(O); });
	}

	// ---- SceneManager ----

	/** The first thing in the map's scenes whose rules are not known. */
	FString FindUnknown() const
	{
		static const TCHAR* const Known[] = { TEXT("SubActionOrientation"), TEXT("SubActionFade"), TEXT("SubActionTrigger"), TEXT("SubActionCameraShake"), TEXT("SubActionFOV"),
			TEXT("SubActionSceneSpeed"), TEXT("SubActionGameSpeed") };
		for (const FUSObject* Manager : Actors)
		{
			if (!Manager->IsA(TEXT("SceneManager")))
			{
				continue;
			}
			for (const FUSObject* Action : ReadObjects(Manager, TEXT("Actions")))
			{
				if (!(Action->IsA(TEXT("ActionMoveCamera")) || Action->IsA(TEXT("ActionPause"))))
				{
					return FString::Printf(TEXT("the way of its camera (%s)"), *Action->GetName());
				}
				for (const FUSObject* Sub : ReadObjects(Action, TEXT("SubActions")))
				{
					if (!Algo::AnyOf(Known, [Sub](const TCHAR* Kind) { return Sub->IsA(Kind); }))
					{
						return Sub->GetName();
					}
				}
			}
		}
		return FString();
	}

	static FVector GetTurn(FUSObject* Actor)
	{
		const FUSRotator Turn = USProps().Rotation.Get<FUSRotator>(Actor);
		return FVector(Turn.Pitch, Turn.Yaw, Turn.Roll);
	}
	static FVector GetPlace(FUSObject* Actor) { return USProps().Location.Get<FUSVector>(Actor).ToFVector(); }
	static FVector ToTurn(const FVector& Direction)
	{
		const FRotator R = Direction.Rotation();
		return FVector(R.Pitch, R.Yaw, R.Roll) * (65536.0 / 360.0);
	}
	/** The short way round. */
	static FVector Between(const FVector& A, const FVector& B, double Share)
	{
		const auto Short = [](double D) { return D - 65536.0 * FMath::RoundToDouble(D / 65536.0); };
		const FVector D = B - A;
		return A + FVector(Short(D.X), Short(D.Y), Short(D.Z)) * Share;
	}
	/** SceneManager.Affect */
	static bool Leads(const FUSObject* Manager) { return Read<uint8>(Manager, TEXT("Affect")) == 1; }

	void BeginFilm(FUSObject* Manager)
	{
		Put<uint32>(Manager, TEXT("bIsSceneStarted"), 1u);
		Put<float>(Manager, TEXT("SceneSpeed"), 1.f);
		FFilm& F = *Films.Add_GetRef(MakeUnique<FFilm>());
		F.Manager = Manager;
		if (!Leads(Manager))
		{
			Shown = Manager;
			Fov = 0.0;
		}
		bool bFirst = true;
		FVector LastLeave = FVector::ZeroVector;
		for (FUSObject* Action : ReadObjects(Manager, TEXT("Actions")))
		{
			FFilm::FMove Move;
			Move.Action = Action;
			Move.Start = F.Length;
			Move.Duration = FMath::Max(double(Read<float>(Action, TEXT("Duration"))), 0.0);
			Move.bCurved = Action->IsA(TEXT("ActionMoveCamera")) && Read<uint8>(Action, TEXT("PathStyle")) == 1;
			FUSObject* const Point = Action->IsA(TEXT("ActionMoveCamera")) ? Read<FUSObject*>(Action, TEXT("IntPoint")) : nullptr;
			const FFilm::FMove* const Last = bFirst ? nullptr : &F.Moves.Last();
			Move.To = Point ? GetPlace(Point) : Last ? Last->To : FVector::ZeroVector;
			Move.ToTurn = Point ? GetTurn(Point) : Last ? Last->ToTurn : FVector::ZeroVector;
			Move.From = Last ? Last->To : Move.To;
			Move.FromTurn = Last ? Last->ToTurn : Move.ToTurn;
			// (the way leaves a point as that point's own action says, and arrives as this one does)
			Move.Leave = Move.From + LastLeave;
			Move.Arrive = Move.To + Read<FUSVector>(Action, TEXT("EndControlPoint")).ToFVector();
			LastLeave = Read<FUSVector>(Action, TEXT("StartControlPoint")).ToFVector();
			bFirst = false;
			for (FUSObject* Sub : ReadObjects(Action, TEXT("SubActions")))
			{
				F.Cues.Add({ Sub, Move.Start + Read<float>(Sub, TEXT("Delay")), FMath::Max(double(Read<float>(Sub, TEXT("Duration"))), 0.0) });
			}
#if !UE_BUILD_SHIPPING
			if (FParse::Param(FCommandLine::Get(), TEXT("SceneLog")))
			{
				UE_LOG(LogOpenUT2k4, Log, TEXT("CAMM %s %s %.4f %.4f curved %d constant %d velocity %.3f from %s %s to %s %s leave %s arrive %s"), *Manager->GetName(), *Action->GetName(), Move.Start, Move.Duration, int32(Move.bCurved),
					Read<uint32>(Action, TEXT("bConstantPathVelocity")) != 0 ? 1 : 0, Read<float>(Action, TEXT("PathVelocity")), *Move.From.ToCompactString(), *Move.FromTurn.ToCompactString(), *Move.To.ToCompactString(), *Move.ToTurn.ToCompactString(), *Move.Leave.ToCompactString(), *Move.Arrive.ToCompactString());
			}
#endif
			F.Length += Move.Duration;
			F.Moves.Add(Move);
		}
		F.Cues.StableSort([](const FFilm::FCue& A, const FFilm::FCue& B) { return A.Start < B.Start; });
		if (F.Moves.Num())
		{
			F.Place = F.Moves[0].From;
			F.Turn = F.Moves[0].FromTurn;
		}
		UE_LOG(LogOpenUT2k4, Log, TEXT("Cinematic: %.2f %s begins, %.1f s with %d actions and %d sub-actions"), double(TimeSeconds), *Manager->GetName(), F.Length, F.Moves.Num(), F.Cues.Num());
		USActors::CallEvent(Manager, TEXT("SceneStarted")); // (which finds the viewer, and tells the map)
	}

	FFilm* FindFilm(const FUSObject* Manager) const
	{
		const TUniquePtr<FFilm>* const It = Films.FindByPredicate([Manager](const TUniquePtr<FFilm>& F) { return F->Manager == Manager; });
		return It ? It->Get() : nullptr;
	}

	void TickFilm(FUSObject& Manager, float DeltaSeconds)
	{
		if (FFilm* const Running = FindFilm(&Manager))
		{
			Running->Time += DeltaSeconds * Running->Rate;
		}
		else if (Read<uint32>(&Manager, TEXT("bIsRunning")) != 0)
		{
			BeginFilm(&Manager);
		}
		FFilm* const It = FindFilm(&Manager);
		if (!It)
		{
			return;
		}
		FFilm& F = *It;
		const bool bLeads = Leads(&Manager);
		const int32 At = F.Moves.FindLastByPredicate([&F](const FFilm::FMove& Move) { return Move.Start <= F.Time; });
		const FFilm::FMove* const Move = At != INDEX_NONE ? &F.Moves[At] : nullptr;
		const double Along = Move && Move->Duration > 0.0 ? FMath::Min((F.Time - Move->Start) / Move->Duration, 1.0) : 1.0;
		F.Place = Move ? Move->At(Along) : F.Place;
		if (!bLeads && At != F.Last)
		{
			// (it jumps to a point where an action without a duration leads)
			for (int32 i = FMath::Max(F.Last, 0); i <= At; ++i)
			{
				bCut |= F.Moves[i].Duration <= 0.0 || F.Last == INDEX_NONE;
			}
			F.Last = At;
		}
		FVector Shake = FVector::ZeroVector;
		struct FRange { float Min = 0.f, Max = 0.f; };
		for (FFilm::FCue& Cue : F.Cues)
		{
			if (Cue.bOver || F.Time < Cue.Start)
			{
				continue;
			}
			const double Share = Cue.Duration > 0.0 ? FMath::Min((F.Time - Cue.Start) / Cue.Duration, 1.0) : 1.0;
			const bool bBegins = !Cue.bBegun;
			Cue.bBegun = true;
			Cue.bOver = Share >= 1.0;
			const auto Ranged = [&Cue, Share](const TCHAR* Name)
			{
				const FRange R = Read<FRange>(Cue.What, Name, FRange());
				return FMath::Lerp(double(R.Min), double(R.Max), Share);
			};
			if (Cue.What->IsA(TEXT("SubActionFade")))
			{
				if (!bLeads)
				{
					const float Bright = float(Read<uint32>(Cue.What, TEXT("bFadeOut")) ? 1.0 - Share : Share);
					Put(Player, TEXT("FlashScale"), FUSVector(Bright, Bright, Bright));
					FadeColor = FLinearColor(Read<FColor>(Cue.What, TEXT("FadeColor"), FColor::Black));
				}
			}
			else if (Cue.What->IsA(TEXT("SubActionTrigger")))
			{
				Cue.bOver = true;
				SendEvent(F.Manager, Read<FName>(Cue.What, TEXT("EventName")), F.Manager, nullptr, true);
			}
			else if (Cue.What->IsA(TEXT("SubActionCameraShake")))
			{
				if (!Cue.bOver)
				{
					struct FRanges { FVector2f X, Y, Z; };
					const FRanges R = Read<FRanges>(Cue.What, TEXT("Shake"), FRanges());
					Shake += FVector(FMath::FRandRange(R.X.X, R.X.Y), FMath::FRandRange(R.Y.X, R.Y.Y), FMath::FRandRange(R.Z.X, R.Z.Y));
				}
			}
			else if (Cue.What->IsA(TEXT("SubActionFOV")))
			{
				Fov = bLeads ? Fov : Ranged(TEXT("FOV"));
			}
			else if (Cue.What->IsA(TEXT("SubActionSceneSpeed")))
			{
				F.Rate = FMath::Max(Ranged(TEXT("SceneSpeed")), 0.01);
				Put<float>(F.Manager, TEXT("SceneSpeed"), float(F.Rate));
			}
			else if (Cue.What->IsA(TEXT("SubActionGameSpeed")))
			{
				Pace = FMath::Max(Ranged(TEXT("GameSpeed")), 0.01);
				USProps().TimeDilation.Set<float>(Level, float(Pace));
			}
			else if (const FUSProperty* const P = bBegins ? Cue.What->FindProperty(TEXT("CamOrientation")) : nullptr)
			{
				/** SceneManager.Orientation, as far as a map says it. */
				struct FHow
				{
					uint8 Kind;
					FUSObject* LookAt;
					FUSObject* DollyWith;
					float EaseIn;
				};
				FHow How;
				FMemory::Memcpy(&How, Cue.What->Data + P->Offset, sizeof(How));
				F.Orientation = How.Kind;
				F.LookAt = How.LookAt;
				F.Ride = How.DollyWith;
				F.EaseIn = How.EaseIn;
				F.OrientedAt = Cue.Start;
				F.TurnThen = F.Turn;
				F.RideOffset = F.Ride ? F.Place - GetPlace(F.Ride) : FVector::ZeroVector;
			}
		}
		// how it looks: as the last orientation says, however long that was to last; before the first along its way
		if (F.Orientation == Orient_Dolly && F.Ride)
		{
			F.Place = GetPlace(F.Ride) + F.RideOffset;
		}
		FVector Wanted = F.Turn;
		if ((F.Orientation == Orient_LookAt || F.Orientation == Orient_Dolly) && F.LookAt)
		{
			Wanted = ToTurn(GetPlace(F.LookAt) - F.Place);
		}
		else if (F.Orientation == Orient_Interpolate && Move)
		{
			Wanted = FMath::Lerp(Move->FromTurn, Move->ToTurn, Along);
		}
		else if (F.Orientation == Orient_FacePath && Move && Move->Duration > 0.0)
		{
			const double To = FMath::Min(Along + 0.001, 1.0);
			const FVector Ahead = Move->At(To) - Move->At(To - 0.002);
			Wanted = Ahead.IsNearlyZero(1e-6) ? F.Turn : ToTurn(Ahead);
		}
		F.Turn = F.EaseIn > 0.0 && F.Time < F.OrientedAt + F.EaseIn ? Between(F.TurnThen, Wanted, ArenaSceneWay::Ease((F.Time - F.OrientedAt) / F.EaseIn)) : Wanted;

		FUSObject* const Led = bLeads ? Read<FUSObject*>(&Manager, TEXT("AffectedActor")) : Shown == &Manager ? Player : nullptr;
		if (Led && Move)
		{
			const FVector Turn = F.Turn + Shake;
			USProps().Location.Set<FUSVector>(Led, FUSVector(F.Place));
			USProps().Rotation.Set<FUSRotator>(Led, FUSRotator(FMath::RoundToInt32(Turn.X), FMath::RoundToInt32(Turn.Y), FMath::RoundToInt32(Turn.Z)));
			Put(F.Manager, TEXT("CurrentAction"), Move->Action);
		}
#if !UE_BUILD_SHIPPING
		static const bool bLog = FParse::Param(FCommandLine::Get(), TEXT("SceneLog"));
		if (bLog && !bLeads && Move)
		{
			// (as the test mutator writes it with the original)
			UE_LOG(LogOpenUT2k4, Log, TEXT("CAMC %.2f %.3f %s %.2f %s %.2f %.2f %.2f %.0f %.0f %.0f %.2f %.2f -"), double(TimeSeconds), DeltaSeconds, *Manager.GetName(), F.Time, *Move->Action->GetName(),
				F.Place.X, F.Place.Y, F.Place.Z, F.Turn.X, F.Turn.Y, F.Turn.Z, Read<FUSVector>(Player, TEXT("FlashScale"), FUSVector(1.f, 1.f, 1.f)).X, Fov > 0.0 ? Fov : 90.0);
		}
#endif
		Put<float>(F.Manager, TEXT("CurrentTime"), float(F.Time));
		Put<float>(F.Manager, TEXT("PctSceneComplete"), F.Length > 0.0 ? float(FMath::Min(F.Time / F.Length, 1.0)) : 1.f);
		if (F.Time >= F.Length)
		{
			const FName Next = Read<FName>(&Manager, TEXT("NextSceneTag"));
			// (one that repeats itself and has another after it goes on to that: measured in UT2003's opening)
			const bool bAgain = Next.IsNone() && Read<uint32>(&Manager, TEXT("bLooping")) != 0;
			Films.RemoveAll([&Manager](const TUniquePtr<FFilm>& Each) { return Each->Manager == &Manager; });
			Shown = Shown == &Manager ? nullptr : Shown;
			Put<uint32>(&Manager, TEXT("bIsRunning"), bAgain ? 1u : 0u);
			USActors::CallEvent(&Manager, TEXT("SceneEnded"));
			SendEvent(&Manager, Next, &Manager, nullptr, true);
		}
	}
};

// =============================================================================================
// The game's start
// =============================================================================================

FString ArenaCinematic::GetOpening()
{
	if (HasOtherPlans() || !ArenaContent::UseRuntimeContent() || !ArenaContent::IsCacheReady() || !ArenaUScript::EnsureRuntime())
	{
		return FString();
	}
	const FString Map = FPaths::GetBaseFilename(GetFirstMap().TrimStartAndEnd());
	return !Map.IsEmpty() && ArenaRuntimeMap::HasMap(Map) && FindScene(Map) ? Map : FString();
}

FString ArenaCinematic::GetUrl(const FString& Map)
{
	return FString::Printf(TEXT("%s?game=%s?Layout=%s"), *AArenaLevelBuilder::GetBaseLevel(), *AArenaCinematicGameMode::StaticClass()->GetPathName(), *Map);
}

void UArenaGameInstance::StartGameInstance()
{
	const double T0 = FPlatformTime::Seconds();
	FString Opening;
#if !UE_BUILD_SHIPPING // (such a game takes no map from the command line: UGameInstance::StartGameInstance)
	if (FString Asked; !GetMapOverrideName(FCommandLine::Get(), Asked))
#endif
	{
		Opening = ArenaCinematic::GetOpening();
	}
	if (!Opening.IsEmpty())
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("Cinematic: the game starts with %s (looked up in %.3f s)"), *Opening, FPlatformTime::Seconds() - T0);
		const FName Handle = WorldContext->ContextHandle;
		FURL DefaultURL;
		DefaultURL.LoadURLConfig(TEXT("DefaultPlayer"), GGameIni);
		FString Error;
		if (GetEngine()->Browse(*WorldContext, FURL(&DefaultURL, *ArenaCinematic::GetUrl(Opening), TRAVEL_Partial), Error) != EBrowseReturnVal::Failure)
		{
			BroadcastOnStart();
			return;
		}
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Cinematic: %s cannot be opened: %s"), *Opening, *Error);
		WorldContext = &GetEngine()->GetWorldContextFromHandleChecked(Handle);
	}
	Super::StartGameInstance();
}

// =============================================================================================
// AArenaCinematicGameMode
// =============================================================================================

AArenaCinematicGameMode::AArenaCinematicGameMode()
{
	DefaultPawnClass = nullptr;
	SpectatorClass = nullptr; // (the scene has a camera of its own)
	PlayerControllerClass = AArenaCinematicPlayerController::StaticClass();
	HUDClass = AArenaCinematicHUD::StaticClass();
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bHighPriority = true; // (what it moves is to be drawn there in the same frame)
}

void AArenaCinematicGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);
	const double T0 = FPlatformTime::Seconds();
	const FString Map = UGameplayStatics::ParseOption(Options, TEXT("Layout"));
	FString Error;
	if (Map.IsEmpty() || !ArenaContent::UseRuntimeContent())
	{
		Error = TEXT("there is no such map");
	}
	else
	{
		ArenaUserContent::UpdateMapNow(Map);
		if (!ArenaRuntimeMap::BuildWorld(GetWorld(), Map))
		{
			Error = TEXT("it cannot be built");
		}
		else
		{
			Scene = MakeShared<FArenaCinematicScene>(*GetWorld());
			if (!Scene->Load(Map, Error))
			{
				Scene.Reset();
			}
		}
	}
	if (Scene)
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("Cinematic: %s is ready after %.2f s"), *Map, FPlatformTime::Seconds() - T0);
	}
	else
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Cinematic: %s cannot be shown: %s"), *Map, *Error);
	}
}

void AArenaCinematicGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	// (nobody plays here)
}

void AArenaCinematicGameMode::BeginPlay()
{
	Super::BeginPlay();
	if (!Scene)
	{
		Leave();
	}
}

void AArenaCinematicGameMode::EndPlay(const EEndPlayReason::Type Reason)
{
	Scene.Reset();
	Super::EndPlay(Reason);
}

void AArenaCinematicGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Scene || bLeaves)
	{
		return;
	}
	if (!bRuns)
	{
		const double Now = FPlatformTime::Seconds();
		if (Frames++ == 0)
		{
			Scene->Prepare();
			Since = Now;
			return;
		}
		if (Frames <= MinFrames || (Now - Since < MaxWait && (PipelineStateCache::NumActivePrecacheRequests() > 0 || FApp::GetDeltaTime() > 0.05)))
		{
			return;
		}
		bRuns = true;
		UE_LOG(LogOpenUT2k4, Log, TEXT("Cinematic: starts after %.2f s in the dark (%d pictures)"), FPlatformTime::Seconds() - Since, Frames);
		Scene->Start();
	}
	Scene->Tick(DeltaSeconds);
	GetWorldSettings()->SetTimeDilation(float(Scene->GetPace()));
#if !UE_BUILD_SHIPPING
	// -CinematicShots=<seconds>,<folder>: a picture, with the fades, every so many seconds of the scene
	static const FString Shots = []()
	{
		FString Value;
		FParse::Value(FCommandLine::Get(), TEXT("CinematicShots="), Value, false);
		return Value;
	}();
	FString Every, Folder;
	if (Shots.Split(TEXT(","), &Every, &Folder) && Scene->GetTime() >= FMath::Max(NumShots * FCString::Atod(*Every), 0.04))
	{
		GetWorld()->GetFirstPlayerController()->ConsoleCommand(FString::Printf(TEXT("Shot showui filename=%s/v%d.png"), *Folder, NumShots));
		UE_LOG(LogOpenUT2k4, Log, TEXT("Cinematic: picture %d at %.4f s:%s"), NumShots++, Scene->GetTime(), *Scene->Describe());
	}
#endif
	if (Scene->IsOver())
	{
		Leave();
	}
}

bool AArenaCinematicGameMode::GetView(FVector& OutLocation, FRotator& OutRotation) const
{
	if (Scene)
	{
		Scene->GetView(OutLocation, OutRotation);
	}
	return Scene.IsValid();
}

float AArenaCinematicGameMode::GetFOV() const { return Scene ? float(Scene->GetFov()) : 0.f; }
bool AArenaCinematicGameMode::TakeCut() { return Scene && Scene->TakeCut(); }
bool AArenaCinematicGameMode::IsWide() const { return Scene && Scene->IsWide(); }

void AArenaCinematicGameMode::DrawSceneHUD(UCanvas* Canvas, APlayerController* Viewer)
{
	if (Scene && bRuns && !bLeaves)
	{
		Scene->DrawHUD(Canvas, Viewer);
	}
}

FLinearColor AArenaCinematicGameMode::GetFade() const
{
	return Scene && bRuns ? Scene->GetFade() : FLinearColor::Black;
}

void AArenaCinematicGameMode::Leave()
{
	if (!bLeaves)
	{
		bLeaves = true;
		UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/MainMenu")), true, TEXT("game=Menu"));
	}
}

// =============================================================================================
// AArenaCinematicPlayerController
// =============================================================================================

AArenaCinematicPlayerController::AArenaCinematicPlayerController()
{
	PlayerCameraManagerClass = AArenaPlayerCameraManager::StaticClass();
	bAutoManageActiveCameraTarget = false; // (it looks through itself: CalcCamera)
}

void AArenaCinematicPlayerController::BeginPlay()
{
	Super::BeginPlay();
	if (IsLocalController())
	{
		FInputModeGameOnly Mode;
		Mode.SetConsumeCaptureMouseDown(false); // (the first click counts, too)
		SetInputMode(Mode);
		UArenaUserSettings::Get()->ApplyAudio();
	}
	if (AArenaPlayerCameraManager* Camera = Cast<AArenaPlayerCameraManager>(PlayerCameraManager))
	{
		Camera->ViewFOV43 = UArenaUserSettings::Get()->FOV;
	}
}

void AArenaCinematicPlayerController::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	AArenaCinematicGameMode* Mode = GetWorld()->GetAuthGameMode<AArenaCinematicGameMode>();
	if (Mode && Mode->TakeCut() && PlayerCameraManager)
	{
		PlayerCameraManager->SetGameCameraCutThisFrame(); // (nothing of the picture before belongs into this one)
	}
	if (!Mode || !Mode->GetView(OutResult.Location, OutResult.Rotation))
	{
		Super::CalcCamera(DeltaTime, OutResult);
	}
	if (AArenaPlayerCameraManager* const Camera = Cast<AArenaPlayerCameraManager>(PlayerCameraManager))
	{
		const float Fov = Mode ? Mode->GetFOV() : 0.f;
		Camera->ViewFOV43 = Fov > 0.f ? Fov : UArenaUserSettings::Get()->FOV;
	}
}

bool AArenaCinematicPlayerController::InputKey(const FInputKeyEventArgs& Params)
{
	if (Params.Event == IE_Pressed)
	{
		// (CinematicPlayer's Fire, AltFire and ShowMenu; on a gamepad what they are in a match)
		TArray<FKey, TInlineAllocator<8>> Keys = { EKeys::Escape, EKeys::Gamepad_RightTrigger, EKeys::Gamepad_LeftTrigger, EKeys::Gamepad_Special_Right };
		for (const TCHAR* Id : { TEXT("Fire"), TEXT("AltFire") })
		{
			const FArenaKeyboardBinding Binding = UArenaUserSettings::Get()->GetKeyboardBinding(Id);
			Keys.Add(Binding.Primary);
			Keys.Add(Binding.Secondary);
		}
		AArenaCinematicGameMode* Mode = GetWorld()->GetAuthGameMode<AArenaCinematicGameMode>();
		if (Mode && Params.Key.IsValid() && Keys.Contains(Params.Key))
		{
			Mode->Leave();
			return true;
		}
	}
	return Super::InputKey(Params);
}

// =============================================================================================
// AArenaCinematicHUD
// =============================================================================================

void AArenaCinematicHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas)
	{
		return;
	}
	AArenaCinematicGameMode* Mode = GetWorld()->GetAuthGameMode<AArenaCinematicGameMode>();
	const FArenaDraw D(Canvas);
	D.Rect(0.f, 0.f, D.W(), D.H(), Mode ? Mode->GetFade() : FLinearColor::Black);
	if (Mode && Mode->IsWide())
	{
		// (as AArenaHUD::DrawScene)
		const float Bar = FMath::RoundToFloat(D.H() * 0.2f);
		D.Rect(0.f, 0.f, D.W(), Bar, FLinearColor::Black);
		D.Rect(0.f, D.H() - Bar, D.W(), Bar, FLinearColor::Black);
	}
	if (Mode)
	{
		Mode->DrawSceneHUD(Canvas, PlayerOwner);
	}
	ArenaPerformanceOverlay::Draw(D, GetWorld());
}
