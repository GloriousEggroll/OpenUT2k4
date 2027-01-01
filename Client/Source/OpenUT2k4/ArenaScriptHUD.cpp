#include "ArenaScriptHUD.h"
#include "ArenaSquads.h"
#include "ArenaBR_Goal.h"
#include "Net/UE2NetWorld.h"
#include "ArenaCommands.h"

#include "UScript/UScriptCore.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaAS_Info.h"
#include "ArenaAS_Objective.h"
#include "ArenaAS_Turret.h"
#include "ArenaArtItems.h"
#include "ArenaAS_Core.h"
#include "ArenaBR_Ball.h"
#include "ArenaBR_BallLauncher.h"
#include "ArenaBotController.h"
#include "ArenaCharacter.h"
#include "ArenaDOM_ControlPoint.h"
#include "ArenaFlag.h"
#include "ArenaGameMode.h"
#include "ArenaGameState.h"
#include "ArenaINV_Monster.h"
#include "ArenaINV_WaveState.h"
#include "ArenaLevelBuilder.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPlaceView.h"
#include "ArenaPlayerController.h"
#include "ArenaRules_ONS.h"
#include "ArenaPlayerState.h"
#include "ArenaRules_MUT.h"
#include "ArenaSPData.h"
#include "ArenaScenes.h"
#include "ArenaScriptEffects.h"
#include "ArenaScriptPlayer.h"
#include "ArenaTranslocator.h"
#include "ArenaUE2World.h"
#include "ArenaUserSettings.h"
#include "ArenaWeapon.h"
#include "ArenaWeaponActors.h"
#include "ArenaWeaponHand.h"
#include "ArenaWeapons.h"
#include "ArenaWeaponsExtra.h"
#include "ArenaWorldZones.h"
#include "Net/UE2Server.h"
#include "Net/UE2ServerVoice.h"
#include "OpenUT2k4.h"
#include "UScript/ArenaUScript.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptCanvas.h"
#include "UScript/UScriptMap.h"
#include "UScript/UScriptRuntime.h"
#include "UScript/UScriptWorld.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"

namespace ArenaScriptHUDLocal
{
	// ENetRole
	constexpr uint8 Authority = 4;
	// ENetMode
	constexpr uint8 Standalone = 0, ListenServer = 2;
	// EPhysics
	constexpr uint8 PhysNone = 0, PhysWalking = 1, PhysFalling = 2, PhysSwimming = 3, PhysProjectile = 6;
	// EFlagState
	constexpr uint8 FlagHome = 0, FlagHeldFriendly = 1, FlagHeldEnemy = 2, FlagDown = 3;

	/** Left to our own HUD after so many frames with an error, or in which nothing was drawn. */
	constexpr int32 MaxErrors = 5, MaxEmptyFrames = 120;
	constexpr uint64 MaxTokens = 5000000;

	bool IsOff()
	{
		FString Wish;
		return FParse::Value(FCommandLine::Get(), TEXT("UE2ScriptHUD="), Wish) && (Wish == TEXT("0") || Wish.Equals(TEXT("off"), ESearchCase::IgnoreCase));
	}

	bool Is(const FUSClass* Class, std::initializer_list<const TCHAR*> Names)
	{
		for (; Class; Class = Class->GetSuperClass())
		{
			for (const TCHAR* Name : Names)
			{
				if (Class->Name == Name)
				{
					return true;
				}
			}
		}
		return false;
	}

	/** What the HUDs ask a map for. */
	bool IsWanted(FUSClass& Class)
	{
		// (only a loaded class knows what it is derived from)
		return Class.EnsureLoaded() && Is(&Class, { TEXT("NavigationPoint"), TEXT("ZoneInfo"), TEXT("Volume"), TEXT("TerrainInfo"), TEXT("SceneManager"), TEXT("SceneSubtitles"),
			TEXT("InfoPod"), TEXT("Trigger_ASMessageTrigger"), TEXT("PlayerSpawnManager") });
	}

	using USValues::Put;
	using USValues::Read;

	void PutBool(FUSObject* O, const TCHAR* Name, bool bValue)
	{
		Put<uint32>(O, Name, bValue ? 1u : 0u);
	}

	void PutString(FUSObject* O, const TCHAR* Name, const FString& Value)
	{
		const FUSProperty* P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
		if (P && P->Type == EUSType::Str && *reinterpret_cast<const FString*>(O->Data + P->Offset) != Value)
		{
			*reinterpret_cast<FString*>(O->Data + P->Offset) = Value;
		}
	}

	/** An element of a static array. */
	template <typename T>
	void PutAt(FUSObject* O, const TCHAR* Name, int32 Index, const T& Value)
	{
		const FUSProperty* P = O && O->Data ? O->FindProperty(FName(Name)) : nullptr;
		if (P && P->ElementSize == int32(sizeof(T)) && Index >= 0 && Index < P->ArrayDim)
		{
			*reinterpret_cast<T*>(O->Data + P->Offset + Index * P->ElementSize) = Value;
		}
	}
}

using namespace ArenaScriptHUDLocal;

/** The script world of the HUD. */
class UArenaScriptHUD::FScripts : public FUSWorld, public FArenaScriptPlayer
{
public:
	FScripts(AArenaGameMode& InMode, AArenaGameState& InState, APlayerController& InPlayer)
		: World(InMode.GetWorld()), Mode(&InMode), GS(&InState), Native(&InPlayer)
	{
		bMakeNames = false; // (names stay in the name table for good)
	}

	virtual ~FScripts() override
	{
		USCanvas::SetBackend(nullptr);
		Backend.StopServing();
		ClearDefaultsRefs(*this);
	}

	/** Makes the level, the game and the player, whose HUD starts then. False: UT2004's scripts can't draw this game. */
	bool Init()
	{
		FUSRuntime& RT = FUSRuntime::Get();
		const FUSEngineProps& P = USProps();
		FUSClass* const GameClass = RT.FindClass(USGameClassOf(GS->ModeId));
		FUSClass* const LevelClass = RT.FindClass(TEXT("Engine.LevelInfo"));
		if (!GameClass || !GameClass->EnsureLoaded() || !LevelClass || !RT.FindClass(TEXT("Engine.Canvas")) || !RT.ActorClass)
		{
			return false;
		}
		const FString Map = AArenaLevelBuilder::GetCurrentMapName(World.Get());
		FUSLinker* const Linker = Map.IsEmpty() ? nullptr : RT.LoadPackage(FName(*Map));
		bOnslaught = GS->ModeId == TEXT("ONS");
		bAssault = GS->ModeId == TEXT("AS");
		if (!Linker && (bOnslaught || bAssault))
		{
			return false; // (their HUDs show what UT2004's map has)
		}
		MakeLevel(*LevelClass, Linker, Map);
		if (!Level || !XLevel || !Volume)
		{
			return false;
		}
		Game = Make(GameClass);
		P.Game.Set<FUSObject*>(Level, Game);
		// (whom each new actor asks whether it may stay)
		P.BaseMutator.Set<FUSObject*>(Game, Make(RT.FindClass(TEXT("Engine.Mutator"))));
		P.GameDifficulty.Set<float>(Game, float(Mode->GetBotSkill()));
		PutBool(Game, TEXT("bDisableReinforcements"), true); // (in ours nobody waits for them)
		PutBool(Game, TEXT("bQuickStart"), Mode->GetMatchOptions().Contains(TEXT("QuickStart=true")));
		MakeMissingPoints();
		// (Assault's puts the objectives of the map in their order)
		GRI = SpawnActor(static_cast<FUSClass*>(GetObj(Game, TEXT("GameReplicationInfoClass"))), nullptr, NAME_None, nullptr, nullptr, nullptr);
		if (!GRI)
		{
			return false;
		}
		P.GRI.Set<FUSObject*>(Level, GRI);
		P.GameReplicationInfo.Set<FUSObject*>(Game, GRI);
		// (Invasion's players are a team there, the first one)
		const bool bTeams = P.bTeamGame.Get<uint32>(GameClass->GetDefaultObject()) != 0;
		P.bTeamGame.Set<uint32>(Game, bTeams ? 1u : 0u);
		for (int32 Team = 0; Team < 2 && bTeams; ++Team)
		{
			Teams[Team] = Make(RT.FindClass(TEXT("XGame.xTeamRoster")));
			Put<int32>(Teams[Team], TEXT("TeamIndex"), Team);
			PutAt<FUSObject*>(GRI, TEXT("Teams"), Team, Teams[Team]);
			TakeSymbol(Team);
		}
		PullGame(0.f);
		return MakePlayer();
	}

	// ---- FUSWorld ----
	virtual FUSObject* GetLocalPlayerController() override { return PC; }
	virtual const FClientLevel* GetClientLevel() const override { return &Travel; }
	virtual UWorld* GetPresentationWorld() override { return World.Get(); }
	virtual const AActor* GetPresentationActor(FUSObject* Actor) override
	{
		const TWeakObjectPtr<const AActor>* Known = Natives.Find(Actor);
		return Known ? Known->Get() : nullptr;
	}
	virtual bool GetPresentationLocation(FUSObject* Actor, FVector& OutLocation) override
	{
		const AActor* Its = GetPresentationActor(Actor);
		const AArenaCharacter* const Figure = Cast<AArenaCharacter>(Its);
		OutLocation = Figure ? Figure->GetPlace() : Its ? Its->GetActorLocation() : OutLocation;
		return Its != nullptr;
	}
	virtual FUSObject* GetHitActor(const AActor* Hit) override
	{
		FUSObject* const* Known = Stands.Find(Hit);
		return Known && !(*Known)->IsPendingKill() ? *Known : Level;
	}
	virtual void LinkController(FUSObject* Controller, bool bAdd) override { USProps().LinkController(Level, Controller, bAdd); }

	/** What the player's code asks of a server our own game does (CallRemote), as far as it is for it. */
	virtual bool IsRemoteCall(FUSObject* Actor, FUSFunction* Function) override
	{
		if (Actor != PC)
		{
			return false;
		}
		constexpr uint8 Owned = 3; // ROLE_AutonomousProxy
		TGuardValue<uint8> AsClient(*USProps().Role.Ptr<uint8>(PC), Owned);
		return USVM::EvalNetCondition(PC, Function);
	}

	virtual void CallRemote(FUSObject* Actor, FUSFunction* Function, uint8* Parms) override
	{
		AController* const Player = Native.Get();
		if (!Player || Actor != PC || !Parms)
		{
			return;
		}
		const auto At = [Function, Parms](int32 Index) { return Function->Parms.IsValidIndex(Index) ? Parms + Function->Parms[Index]->Offset : nullptr; };
		if (Function->Name == TEXT("ServerSpeech") && Function->Parms.Num() >= 3)
		{
			ArenaCommands::Speak(*Player, *reinterpret_cast<const FName*>(At(0)), *reinterpret_cast<const int32*>(At(1)), *reinterpret_cast<const FString*>(At(2)));
		}
		else if (Function->Name == TEXT("ServerTaunt") && Function->Parms.Num() >= 1)
		{
			ArenaCommands::Taunt(*Player, *reinterpret_cast<const FName*>(At(0)));
		}
		else if (Function->Name == TEXT("ServerPlayVehicleHorn") && Function->Parms.Num() >= 1)
		{
			ArenaCommands::PlayHorn(*Player, *reinterpret_cast<const int32*>(At(0)));
		}
		else if (Function->Name == TEXT("ServerThrowWeapon"))
		{
			ArenaCommands::ThrowWeapon(*Player);
		}
		else if (Function->Name == TEXT("ServerDropFlag"))
		{
			ArenaCommands::DropFlag(*Player);
		}
		else if (Function->Name == TEXT("ServerShowPathToBase") && Function->Parms.Num() >= 1)
		{
			ArenaCommands::ShowPath(*Player, *reinterpret_cast<const int32*>(At(0))); // (HUD_Assault asks for it, too)
		}
	}


	virtual FUSObject* SpawnActor(FUSClass* Class, FUSObject* Owner, FName Tag, const FUSVector* Location, const FUSRotator* Rotation, FUSObject* Spawner) override
	{
		FUSObject* const A = Make(Class);
		if (!A)
		{
			return nullptr;
		}
		const FUSEngineProps& P = USProps();
		if (Location)
		{
			P.Location.Set<FUSVector>(A, *Location);
		}
		if (Rotation)
		{
			P.Rotation.Set<FUSRotator>(A, *Rotation);
		}
		P.SetActorOwner(A, Owner);
		P.Instigator.Set<FUSObject*>(A, Spawner ? P.Instigator.Get<FUSObject*>(Spawner) : nullptr);
		if (Is(Class, { TEXT("Controller") }))
		{
			Prepare(A);
		}
		LocalActors.Add(A);
		USActors::BeginPlay(A);
		if (A->IsPendingKill())
		{
			return nullptr;
		}
		if (!Tag.IsNone())
		{
			P.Tag.Set<FName>(A, Tag);
		}
		return A;
	}

	virtual bool DestroyActor(FUSObject* Actor) override
	{
		const FUSEngineProps& P = USProps();
		if (!Actor || Actor->IsPendingKill() || Actor == Level || P.bStatic.Get<uint32>(Actor) || P.bNoDelete.Get<uint32>(Actor))
		{
			return false;
		}
		if (P.bPendingDelete.Get<uint32>(Actor))
		{
			return true;
		}
		P.bPendingDelete.Set<uint32>(Actor, 1u);
		USActors::CallEvent(Actor, TEXT("EndState"));
		USActors::CallEvent(Actor, TEXT("Destroyed"));
		P.NotifyOwner(Actor, TEXT("LostChild"));
		USActors::SetBase(Actor, nullptr);
		P.bDeleteMe.Set<uint32>(Actor, 1u);
		LocalActors.Remove(Actor);
		MarkPendingKill(Actor);
		return true;
	}

	/** What scripts have destroyed goes for good: nothing of ours may still mean it. */
	void Cleanup()
	{
		for (auto It = Stands.CreateIterator(); It; ++It)
		{
			if (It.Value()->IsPendingKill())
			{
				UE_LOG(LogOpenUT2k4, Verbose, TEXT("ArenaScriptHUD: %s of %s is gone"), *It.Value()->GetPathName(), *GetNameSafe(It.Key().Get()));
				Natives.Remove(It.Value());
				It.RemoveCurrent();
			}
		}
		CleanupDestroyed();
	}

	// ---- each frame ----
	void Tick(float DeltaSeconds)
	{
		if (!GS.IsValid() || !Mode.IsValid() || !Native.IsValid() || !World.IsValid())
		{
			return;
		}
		const double Begin = FPlatformTime::Seconds();
		const float RealSeconds = DeltaSeconds / FMath::Max(World->GetWorldSettings()->GetEffectiveTimeDilation(), UE_KINDA_SMALL_NUMBER);
		const FUSEngineProps& P = USProps();
		TimeSeconds = float(World->GetTimeSeconds());
		P.TimeSeconds.Set<float>(Level, TimeSeconds);
		Put<uint8>(Level, TEXT("DetailMode"), uint8(FMath::Clamp(UArenaUserSettings::Get()->EffectsDetail, 0, 2)));
		SetClock(Level);
		Backend.Time = TimeSeconds;
		if (Native->PlayerCameraManager)
		{
			P.SetFogAt(Level, Native->PlayerCameraManager->GetCameraLocation());
		}
		Pull(RealSeconds);
		USActors::TickTimer(PC, DeltaSeconds);
		USActors::FRound Round;
		while (Round.Run(LocalActors, [DeltaSeconds](FUSObject* A) { USActors::Tick(A, DeltaSeconds); }))
		{
		}
		// (as UE2's InteractionMaster: the global ones first)
		ProcessInteractions(TEXT("Process_Tick"), nullptr, RealSeconds, true);
		ProcessInteractions(TEXT("Process_Tick"), nullptr, RealSeconds);
		Cleanup();
		TickCost += FPlatformTime::Seconds() - Begin;
		++Ticks;
	}

	FResult Draw(AHUD* Hud, UCanvas* Canvas, bool bShowScores)
	{
		FResult Result;
		FUSObject* const ScriptHud = GetObj(PC, TEXT("myHUD"));
		if (bFailed || !Canvas || !ScriptHud || ScriptHud->IsPendingKill() || !GS.IsValid() || !Native.IsValid() || IsSeated())
		{
			return Result;
		}
		PullView();
		const FHudFrame Frame = DrawHud(PC, ScriptHud, Canvas, Hud ? Hud->PlayerOwner.Get() : nullptr, bShowScores, [this]() { MarkPawns(PC, FindShownPawns()); });
		Result.bHud = Frame.IsShown() || GetScene(); // (a film may have nothing to say)
		Result.bScoreboard = Result.bHud && bShowScores;
		Errors += Frame.bError ? 1 : 0;
		EmptyFrames = Frame.Draws == 0 && !Frame.bHidden && !GetScene() ? EmptyFrames + 1 : 0;
		DrawCost += Frame.Seconds;
		if (Errors >= MaxErrors || EmptyFrames >= MaxEmptyFrames || Frame.Tokens > MaxTokens)
		{
			bFailed = true;
			UE_LOG(LogOpenUT2k4, Warning, TEXT("ArenaScriptHUD: %s is left to our own HUD (%d script errors, %d frames without drawing, %llu tokens)"),
				*ScriptHud->Class->GetPathName(), Errors, EmptyFrames, Frame.Tokens);
		}
		Cleanup();
		if (const double Now = FPlatformTime::Seconds(); ++Frames, Now >= NextReport)
		{
			UE_CLOG(NextReport > 0.0 && Ticks > 0, LogOpenUT2k4, Verbose, TEXT("ArenaScriptHUD: %s takes %.3f ms to draw and %.3f ms to follow the game (%d objects, %d textures missing)"),
				*ScriptHud->Class->GetPathName(), DrawCost / Frames * 1000.0, TickCost / Ticks * 1000.0, Objects.Num(), Backend.MissingTextures);
			NextReport = Now + 10.0;
			DrawCost = TickCost = 0.0;
			Frames = Ticks = 0;
		}
		return Result;
	}

	bool HasFailed() const { return bFailed; }

	bool DrawNodeMap(AHUD* Hud, UCanvas* Canvas, FArenaNodeMap& Map)
	{
		const UArenaRules_ONS* const Rules = Mode.IsValid() ? Cast<UArenaRules_ONS>(Mode->GetRules()) : nullptr;
		if (bFailed || !bOnslaught || !Rules || !Native.IsValid())
		{
			return false;
		}
		if (Map.bDesign)
		{
			PullNodes(); // (the game stands, and its links change)
		}
		const AArenaONS_PowerNode* const Always = Rules->GetStartNode(Native.Get());
		SetObj(GetObj(PC, TEXT("PlayerReplicationInfo")), TEXT("StartCore"), Always ? Find(Always) : nullptr);
		return FArenaScriptPlayer::DrawNodeMap(PC, GetObj(PC, TEXT("myHUD")), Canvas, Hud ? Hud->PlayerOwner.Get() : nullptr, Map);
	}

	AArenaONS_PowerNode* NodeOf(const void* Its) const
	{
		for (const TPair<TWeakObjectPtr<const AActor>, FUSObject*>& Item : Stands)
		{
			if (Its && Item.Value == Its)
			{
				return const_cast<AArenaONS_PowerNode*>(Cast<AArenaONS_PowerNode>(Item.Key.Get()));
			}
		}
		return nullptr;
	}

	bool ChooseNode(EArenaNodeChoice Choice)
	{
		UArenaRules_ONS* const Rules = Mode.IsValid() ? Cast<UArenaRules_ONS>(Mode->GetRules()) : nullptr;
		AArenaONS_PowerNode* Node = nullptr;
		for (const TPair<TWeakObjectPtr<const AActor>, FUSObject*>& Item : Stands)
		{
			if (NodeUnderMouse && Item.Value == NodeUnderMouse)
			{
				Node = const_cast<AArenaONS_PowerNode*>(Cast<AArenaONS_PowerNode>(Item.Key.Get()));
			}
		}
		if (!Rules || !Node || !Native.IsValid())
		{
			return false;
		}
		switch (Choice)
		{
		case EArenaNodeChoice::Prefer: Rules->SetStartNode(Native.Get(), Rules->GetStartNode(Native.Get()) == Node ? nullptr : Node, false); break;
		case EArenaNodeChoice::Begin: Rules->SetStartNode(Native.Get(), Node, true); Mode->RequestRespawn(Native.Get()); break;
		case EArenaNodeChoice::Travel: Rules->Teleport(Native.Get(), Node); break;
		}
		return true;
	}

	/** The game tells the player something: a function of the controller of UT2004's player. */
	void Call(const FString& Function, const TArray<ArenaMessages::FValue>& Values)
	{
		using EKind = ArenaMessages::FValue::EKind;
		FUSFunction* const F = USVM::FindFunction(PC, FName(*Function));
		if (!F || bFailed || !GS.IsValid() || !Native.IsValid())
		{
			UE_CLOG(!F, LogOpenUT2k4, Warning, TEXT("ArenaScriptHUD: UT2004's players have no function %s"), *Function);
			return;
		}
		FUSParms P(F);
		for (const ArenaMessages::FValue& Value : Values)
		{
			switch (Value.Kind)
			{
			case EKind::Bool: P.Bool(Value.Number != 0.0); break;
			case EKind::Byte: P.Byte(uint8(Value.Number)); break;
			case EKind::Int: P.Int(int32(Value.Number)); break;
			case EKind::Float: P.Float(float(Value.Number)); break;
			case EKind::Vector: { const FVector3f V(Value.AsVector()); P.Vector({ V.X, V.Y, V.Z }); break; }
			case EKind::Name: P.Name(FName(*Value.String)); break;
			case EKind::Text: P.Str(Value.String); break;
			case EKind::Asset: P.Object(FindAsset(Value.String)); break;
			case EKind::Team: P.Object(TeamOf(int32(Value.Number))); break;
			case EKind::Actor:
			{
				const APlayerState* const Player = Cast<APlayerState>(Value.Its.Get());
				P.Object(Player ? InfoOf(Player) : Find(Value.Its.Get()));
				break;
			}
			default: P.Skip(); break;
			}
		}
		// (xDeathMessage asks him how many he has killed in quick succession; the game has counted them)
		const AArenaPlayerState* const PS = Native->GetPlayerState<AArenaPlayerState>();
		Put<int32>(PC, TEXT("MultiKillLevel"), PS ? FMath::Max(0, PS->MultiKillCount - 1) : 0);
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("ArenaScriptHUD: %s(%s)"), *Function, *FString::JoinBy(Values, TEXT(", "), [](const ArenaMessages::FValue& Value)
			{ return Value.Kind == EKind::Actor ? GetNameSafe(Value.Its.Get()) : !Value.String.IsEmpty() ? Value.String : FString::SanitizeFloat(Value.Number, 0); }));
		P.Call(PC);
	}

	/** The HUD's part of UnrealPlayer.NewClientPlayTakeHit: the side that the damage came from. */
	void ShowHit(const FVector& From, float Damage, const FString& DamageType)
	{
		FUSObject* const Pawn = GetObj(PC, TEXT("Pawn"));
		const APawn* const Its = Native.IsValid() ? Native->GetPawn() : nullptr;
		if (!Pawn || !Its || bFailed || Damage < 1.f)
		{
			return;
		}
		const FUSVector A = USUnits::ToUE2(From), B = USUnits::ToUE2(Its->IsA<AArenaCharacter>() ? CastChecked<AArenaCharacter>(Its)->GetPlace() : Its->GetActorLocation());
		const FVector3f Way = FVector3f(A.X - B.X, A.Y - B.Y, A.Z - B.Z).GetSafeNormal();
		CallWith(GetObj(PC, TEXT("myHUD")), TEXT("DisplayHit"), [&](FUSParms& P)
			{ P.Vector({ Way.X, Way.Y, Way.Z }).Int(FMath::Min(250, FMath::FloorToInt(Damage))).Object(FindAsset(DamageType)); });
	}

	FString Describe() const
	{
		const FUSObject* const ScriptHud = GetObj(PC, TEXT("myHUD"));
		const FUSObject* const Scores = GetObj(ScriptHud, TEXT("ScoreBoard"));
		return FString::Printf(TEXT("%s with %s for %s (%d objects)"), ScriptHud ? *ScriptHud->Class->GetPathName() : TEXT("no HUD"),
			Scores ? *Scores->Class->GetPathName() : TEXT("no scoreboard"), *Game->Class->GetPathName(), Objects.Num());
	}

private:
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<AArenaGameMode> Mode;
	TWeakObjectPtr<AArenaGameState> GS;
	TWeakObjectPtr<APlayerController> Native;
	FClientLevel Travel;
	FUSObject* XLevel = nullptr;
	FUSObject* Volume = nullptr;
	FUSObject* Game = nullptr;
	FUSObject* GRI = nullptr;
	FUSObject* PC = nullptr;
	FUSObject* Teams[2] = {};
	/** The teams' bases of Capture the Flag, their goals of Bombing Run. */
	FUSObject* Bases[2] = {};
	bool bOnslaught = false, bAssault = false;

	/** What stands for ours, and the other way round. */
	TMap<TWeakObjectPtr<const AActor>, FUSObject*> Stands;
	TMap<const FUSObject*, TWeakObjectPtr<const AActor>> Natives;
	/** The controllers of the others: their players' infos belong to them. */
	TMap<FUSObject*, FUSObject*> ControllerOf;
	/** What the map has, by name. */
	TMap<FString, FUSObject*> OfMap;
	/** What the scripts have made, which runs. */
	TArray<FUSObject*> LocalActors;

	/** How long the match has been played (real seconds). */
	float Played = 0.f;
	/** How old MutantLocation is, and where everybody is (which UT2004 looks up every 1.5 to 2.5 s). */
	float MutantAge = 1.f, PlaceAge = PlaceTime;
	static constexpr float PlaceTime = 1.5f;
	FName State;
	TArray<TPair<const AArenaONS_PowerNode*, const AArenaONS_PowerNode*>> Links;
	FUSObject* SceneStand = nullptr;
	TWeakObjectPtr<const AArenaSceneManager> ViewedScene;
	/** The map's SceneSubtitles, with the line of this moment, and that line. */
	FUSObject* SubTitleStand = nullptr;
	FString SubTitleSeen;

	bool bFailed = false;
	int32 Errors = 0, EmptyFrames = 0, Frames = 0, Ticks = 0;
	double DrawCost = 0.0, TickCost = 0.0, NextReport = 0.0;

	// ---------------------------------------------------------------------------------------------
	// Its start
	// ---------------------------------------------------------------------------------------------

	/** An actor of this level that has not begun to play: nothing of it runs. */
	FUSObject* Make(FUSClass* Class)
	{
		const FUSRuntime& RT = FUSRuntime::Get();
		if (!Class || !Class->EnsureLoaded() || (Class->ClassFlags & USFlags::CLASS_Abstract) || !Class->IsChildOf(RT.ActorClass))
		{
			return nullptr;
		}
		FUSObject* const O = ConstructObject(Class, Level->Outer);
		if (O)
		{
			const FUSEngineProps& P = USProps();
			P.Level.Set<FUSObject*>(O, Level);
			P.XLevel.Set<FUSObject*>(O, XLevel);
			P.SetInitialVolume(O, Volume);
			P.Tag.Set<FName>(O, Class->Name);
			P.Role.Set<uint8>(O, Authority);
		}
		return O;
	}

	void MakeLevel(FUSClass& LevelClass, FUSLinker* Linker, const FString& Map)
	{
		FUSRuntime& RT = FUSRuntime::Get();
		const FUSEngineProps& P = USProps();
		FUSObject* const Package = Linker ? Linker->PackageObject : RT.GetTransientPackage();
		XLevel = ConstructObject(RT.FindClass(TEXT("Engine.Level")), Package, TEXT("MyLevel"));
		Level = ConstructObject(&LevelClass, Package, TEXT("LevelInfo0"));
		Volume = ConstructObject(RT.FindClass(TEXT("Engine.DefaultPhysicsVolume")), Package, TEXT("DefaultPhysicsVolume0"));
		if (!XLevel || !Level || !Volume)
		{
			return;
		}
		Level->Flags |= USF_Actor;
		for (FUSObject* O : { Level, Volume })
		{
			P.Level.Set<FUSObject*>(O, Level);
			P.XLevel.Set<FUSObject*>(O, XLevel);
			P.PhysicsVolume.Set<FUSObject*>(O, Volume);
		}
		SetObj(Level, TEXT("ObjectPool"), ConstructObject(RT.FindClass(TEXT("Engine.ObjectPool")), XLevel));
		if (Linker)
		{
			for (const TPair<int32, FUSObject*>& Item : USMap::LoadActors(*this, *Level, *Linker, false, &IsWanted))
			{
				if (Item.Value && Item.Value != Level && Item.Value != XLevel && Item.Value != Volume)
				{
					OfMap.Add(Item.Value->GetName(), Item.Value);
				}
			}
			for (const TPair<FString, FUSObject*>& Item : OfMap)
			{
				if (Is(Item.Value->Class, { TEXT("ONSPowerCore") }))
				{
					USActors::CallEvent(Item.Value, TEXT("SetupPowerLinks"));
				}
			}
		}
		const bool bHosting = FUE2Server::IsRunning() || World->GetNetMode() == NM_ListenServer;
		P.NetMode.Set<uint8>(Level, bHosting ? ListenServer : Standalone);
		P.TimeDilation.Set<float>(Level, 1.1f);
		P.bBegunPlay.Set<uint32>(Level, 1u);
		if (FString Title = Read<FString>(Level, TEXT("Title")); Title.IsEmpty() || Title == TEXT("Untitled"))
		{
			PutString(Level, TEXT("Title"), GS->LayoutName);
		}
		Travel.Map = Map.IsEmpty() ? GS->LayoutName : Map;
		Travel.Player.Add(TEXT("Name"), Native->PlayerState ? Native->PlayerState->GetPlayerName() : FString());
	}

	/** Points of the game that one of our own arenas doesn't have as UT2004's actors. */
	void MakeMissingPoints()
	{
		FUSRuntime& RT = FUSRuntime::Get();
		const FUSEngineProps& P = USProps();
		const auto Add = [&](const TCHAR* ClassPath, const TCHAR* Kind, const FVector& Place) -> FUSObject*
		{
			for (const TPair<FString, FUSObject*>& Item : OfMap)
			{
				if (Is(Item.Value->Class, { Kind }))
				{
					return Item.Value;
				}
			}
			FUSObject* const O = Make(RT.FindClass(ClassPath));
			if (O)
			{
				P.Location.Set<FUSVector>(O, USUnits::ToUE2(Place));
				SetObj(O, TEXT("nextNavigationPoint"), P.NavigationPointList.Get<FUSObject*>(Level));
				P.NavigationPointList.Set<FUSObject*>(Level, O);
				OfMap.Add(Kind, O);
			}
			return O;
		};
		for (TActorIterator<AArenaDOM_ControlPoint> It(World.Get()); It; ++It)
		{
			const bool bFirst = It->Label.Equals(TEXT("A"), ESearchCase::IgnoreCase);
			FUSObject* const O = Add(bFirst ? TEXT("XGame.xDomPointA") : TEXT("XGame.xDomPointB"), bFirst ? TEXT("xDomPointA") : TEXT("xDomPointB"), It->GetActorLocation());
			Stand(*It, O);
		}
		for (TActorIterator<AArenaFlag> It(World.Get()); It; ++It)
		{
			const bool bRed = It->GetTeam() == 0;
			Add(bRed ? TEXT("XGame.xRedFlagBase") : TEXT("XGame.xBlueFlagBase"), bRed ? TEXT("xRedFlagBase") : TEXT("xBlueFlagBase"), It->GetHomeLocation());
		}
		for (const TPair<FString, FUSObject*>& Item : OfMap)
		{
			if (Is(Item.Value->Class, { TEXT("xBombDelivery") }))
			{
				Put<uint8>(Item.Value, TEXT("DefenderTeamIndex"), uint8(Read<int32>(Item.Value, TEXT("Team"), 255)));
			}
			if (const uint8 Team = Read<uint8>(Item.Value, TEXT("DefenderTeamIndex"), uint8(255)); Team < 2 && Is(Item.Value->Class, { TEXT("CTFBase"), TEXT("xBombDelivery") }))
			{
				Bases[Team] = Item.Value;
			}
		}
		NamePlaces();
		for (TActorIterator<AArenaONS_PowerNode> It(World.Get()); It; ++It)
		{
			Stand(*It, OfMap.FindRef(It->UE2SourceName));
		}
		for (TActorIterator<AArenaAS_Objective> It(World.Get()); It; ++It)
		{
			Stand(*It, OfMap.FindRef(It->UE2SourceName));
		}
	}

	/** GameObjective.PostBeginPlay: the place around an objective is called after it, unless the map has a name for it. */
	void NamePlaces()
	{
		for (const TPair<FString, FUSObject*>& Item : OfMap)
		{
			FUSObject* const O = Item.Value;
			if (!Is(O->Class, { TEXT("GameObjective") }))
			{
				continue;
			}
			const FName Critical = Read<FName>(O, TEXT("CriticalObjectiveVolumeTag"), NAME_None);
			FUSObject* Around = Critical.IsNone() ? nullptr : FindVolume(Critical);
			Around = Around ? Around : FindVolume(Read<FName>(O, TEXT("AreaVolumeTag"), NAME_None));
			if (Around && Read<FString>(Around, TEXT("LocationName")).Equals(TEXT("unspecified"), ESearchCase::IgnoreCase))
			{
				FUSParms Named(USVM::FindFunction(O, TEXT("GetHumanReadableName")));
				Named.Call(O);
				const FString After = Read<FString>(O, TEXT("LocationPostfix"));
				PutString(Around, TEXT("LocationName"), Read<FString>(O, TEXT("LocationPrefix")) + TEXT(" ") + Named.ReturnStr() + (After.IsEmpty() ? FString() : TEXT(" ") + After));
			}
			SetObj(O, TEXT("MyBaseVolume"), Around);
		}
	}

	/** ForEach AllActors(class'Volume', V, Tag): without a tag any will do. */
	FUSObject* FindVolume(FName Tag) const
	{
		for (const TPair<FString, FUSObject*>& Item : OfMap)
		{
			if (Is(Item.Value->Class, { TEXT("Volume") }) && (Tag.IsNone() || USProps().Tag.Get<FName>(Item.Value) == Tag))
			{
				return Item.Value;
			}
		}
		return nullptr;
	}

	void Stand(const AActor* Of, FUSObject* O)
	{
		if (Of && O)
		{
			Stands.Add(Of, O);
			Natives.Add(O, Of);
		}
	}

	/** A class or a sound. */
	static FUSObject* FindAsset(const FString& Path)
	{
		FUSRuntime& RT = FUSRuntime::Get();
		if (FUSClass* const Class = Path.IsEmpty() ? nullptr : RT.FindClass(Path); Class && Class->EnsureLoaded())
		{
			return Class;
		}
		return Path.IsEmpty() ? nullptr : RT.FindObject(Path);
	}

	/** The pawns that are to be seen, where they are now, and the seat of a gunner. */
	TArray<ArenaPawnMarks::FPawn> FindShownPawns() const
	{
		TArray<ArenaPawnMarks::FPawn> Pawns;
		const auto Add = [this, &Pawns](const AActor* Of, const FVector& Place, bool bAlive = true, bool bLinkGun = false)
		{
			if (FUSObject* const O = Find(Of))
			{
				Pawns.Add({ O, Place, bAlive, bLinkGun });
			}
		};
		const auto AddSeat = [&Add](const APawn& Seat)
		{
			FVector Place;
			FRotator Way;
			UArenaScriptEffects::GetPlaceOf(Seat, Place, Way);
			Add(&Seat, Place);
		};
		const AActor* const Watched = Native->GetViewTarget();
		for (const TPair<TWeakObjectPtr<const AActor>, FUSObject*>& Item : Stands)
		{
			const AActor* const Of = Item.Key.Get();
			if (!Of || Of->IsHidden())
			{
				continue;
			}
			if (const AArenaCharacter* const Figure = Cast<AArenaCharacter>(Of))
			{
				if (Figure != Watched || !Figure->IsViewedInFirstPerson())
				{
					const AArenaWeapon* const Held = Figure->GetWeaponInHands();
					Add(Figure, Figure->GetPlace(), !Figure->IsDead(), Cast<AWeap_ArcLinker>(Held ? Held : Figure->GetCurrentWeapon()) != nullptr);
				}
			}
			else if (const AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(Of); Vehicle && !Vehicle->IsDestroyedVehicle())
			{
				AddSeat(*Vehicle);
				for (int32 Seat = 0; Seat < Vehicle->GetNumSeats(); ++Seat)
				{
					if (const TOptional<FVector> Place = Vehicle->GetRiderPlace(Seat))
					{
						Add(Vehicle->GetSeatCharacter(Seat), *Place);
					}
				}
				for (int32 Seat = 1; Seat < Vehicle->GetNumSeats(); ++Seat)
				{
					if (Vehicle->GetSeatPawn(Seat))
					{
						AddSeat(*Vehicle->GetSeatPawn(Seat));
					}
				}
			}
			else if (const AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(Of); Turret && !Turret->IsDestroyedTurret())
			{
				AddSeat(*Turret);
				if (const TOptional<FVector> Place = Turret->GetRiderPlace())
				{
					Add(Turret->GetGunner(), *Place);
				}
			}
		}
		return Pawns;
	}

	FUSObject* Find(const AActor* Of) const
	{
		FUSObject* const* Known = Of ? Stands.Find(Of) : nullptr;
		return Known && !(*Known)->IsPendingKill() ? *Known : nullptr;
	}

	/** What UT2004's mutators of a mode do with a new controller (ONSDefaultMut, ASMutator). */
	void Prepare(FUSObject* Controller) const
	{
		if (bOnslaught || bAssault)
		{
			USProps().PlayerReplicationInfoClass.Set<FUSObject*>(Controller, FUSRuntime::Get().FindClass(bOnslaught ? TEXT("Onslaught.ONSPlayerReplicationInfo") : TEXT("UT2k4Assault.ASPlayerReplicationInfo")));
			USProps().bAdrenalineEnabled.Set<uint32>(Controller, 0u);
		}
	}

	/** Our player with viewport, console and HUD: what GameInfo.Login and PostLogin do. */
	bool MakePlayer()
	{
		FUSRuntime& RT = FUSRuntime::Get();
		if (!MakeViewport(*this, nullptr) || !PlayerObj || !CanvasObj)
		{
			return false;
		}
		// (whether a page of UT2004's own menu is open: never)
		SetObj(PlayerObj, TEXT("GUIController"), ConstructObject(RT.FindClass(TEXT("XInterface.GUIController")), PlayerObj));
		Backend.Serve();
		FUSClass* const Class = RT.FindClass(Read<FString>(Game, TEXT("PlayerControllerClassName"), TEXT("XGame.xPlayer")));
		PC = SpawnActor(Class ? Class : RT.FindClass(TEXT("XGame.xPlayer")), nullptr, NAME_None, nullptr, nullptr, nullptr);
		if (!PC)
		{
			return false;
		}
		LocalActors.Remove(PC); // (what moves it is ours)
		Stand(Native.Get(), PC);
		SetObj(PC, TEXT("Player"), PlayerObj);
		SetObj(PC, TEXT("GameReplicationInfo"), GRI);
		if (FUSObject* const Talk = Make(RT.FindClass(TEXT("Engine.VoiceChatReplicationInfo"))))
		{
			PutBool(Talk, TEXT("bEnableVoiceChat"), false); // (nobody's microphone is on here)
			SetObj(PC, TEXT("VoiceReplicationInfo"), Talk);
		}
		SetObj(PC, TEXT("ViewTarget"), PC);
		SetObj(PlayerObj, TEXT("Actor"), PC);
		SetObj(PlayerObj, TEXT("OldActor"), PC);
		SetObj(CanvasObj, TEXT("Viewport"), PlayerObj);
		EnsureConsole();
		USActors::CallEvent(PC, TEXT("InitInputSystem"));
		if (FUSObject* const Own = GetObj(PC, TEXT("PlayerReplicationInfo")); Own && Native->PlayerState)
		{
			LocalActors.Remove(Own);
			Stand(Native->PlayerState, Own);
		}
		Pull(0.f);
		// a mutator of the host may have chosen another one
		const FUSGameWorld* const Mutators = FUSGameWorld::Find(World.Get());
		const FUSObject* const Chosen = Mutators && Mutators->Game ? Mutators->Game : Game;
		FUSClass* const HudClass = RT.FindClass(Read<FString>(Chosen, TEXT("HUDType")));
		FUSClass* const ScoresClass = RT.FindClass(Read<FString>(Chosen, TEXT("ScoreBoardType")));
		CallWith(PC, TEXT("ClientSetHUD"), [HudClass, ScoresClass](FUSParms& P) { P.Object(HudClass).Object(ScoresClass); });
		return GetObj(PC, TEXT("myHUD")) != nullptr;
	}

	void TakeSymbol(int32 Team)
	{
		if (const FString Symbol = ArenaArtItems::GetTeamSymbolObject(GS->GetTeamSymbol(Team)); !Symbol.IsEmpty())
		{
			PutAt<FUSObject*>(GRI, TEXT("TeamSymbols"), Team, FUSRuntime::Get().FindObject(Symbol));
		}
	}

	// ---------------------------------------------------------------------------------------------
	// What the game says
	// ---------------------------------------------------------------------------------------------

	void Pull(float RealSeconds)
	{
		for (auto It = Stands.CreateIterator(); It; ++It)
		{
			if (!It.Key().IsValid())
			{
				Forget(It.Value());
				It.RemoveCurrent();
			}
		}
		PullPlayers(RealSeconds);
		PullVoice();
		PullPawns();
		PullSeats();
		PullGame(RealSeconds);
		PullObjects();
		PullView();
	}

	/** Its own is gone. */
	void Forget(FUSObject* O)
	{
		Natives.Remove(O);
		if (O->IsPendingKill() || OfMap.FindKey(O) || O == PC)
		{
			return;
		}
		if (FUSObject* Controller = nullptr; ControllerOf.RemoveAndCopyValue(O, Controller))
		{
			ForgetVoice(O);
			DestroyActor(O); // (a player's info leaves the list)
			LinkController(Controller, false);
			MarkPendingKill(Controller);
			return;
		}
		if (Is(O->Class, { TEXT("Vehicle") }))
		{
			for (FUSObject* const Gun : USValues::ReadObjects(O, TEXT("Weapons")))
			{
				Drop(Gun);
			}
			Drop(GetObj(O, TEXT("Gun")));
			Drop(GetObj(O, TEXT("Weapon")));
		}
		Drop(O);
	}

	void Drop(FUSObject* O)
	{
		if (!O)
		{
			return;
		}
		if (Is(O->Class, { TEXT("Weapon") }))
		{
			for (int32 i = 0; i < 2; ++i)
			{
				if (FUSObject* const Fire = FireModeOf(O, i))
				{
					MarkPendingKill(Fire);
				}
			}
		}
		MarkPendingKill(O);
	}

	FUSObject* TeamOf(int32 Team) const { return Team == 0 || Team == 1 ? Teams[Team] : nullptr; }

	/** What stands for a player's info; it is made with the controller that it belongs to. */
	FUSObject* InfoOf(const APlayerState* PS)
	{
		FUSObject* Info = Find(PS);
		if (Info || !PS)
		{
			return Info;
		}
		const FUSEngineProps& P = USProps();
		FUSObject* const Controller = Make(FUSRuntime::Get().FindClass(PS->IsABot() ? TEXT("XGame.xBot") : TEXT("XGame.xPlayer")));
		if (!Controller)
		{
			return nullptr;
		}
		Prepare(Controller);
		P.bIsPlayer.Set<uint32>(Controller, 1u);
		Info = SpawnActor(static_cast<FUSClass*>(P.PlayerReplicationInfoClass.Get<FUSObject*>(Controller)), Controller, NAME_None, nullptr, nullptr, nullptr);
		if (!Info)
		{
			MarkPendingKill(Controller);
			return nullptr;
		}
		LocalActors.Remove(Info); // (its timer looks for places that we know)
		P.ControllerPRI.Set<FUSObject*>(Controller, Info);
		LinkController(Controller, true);
		ControllerOf.Add(Info, Controller);
		Stand(PS, Info);
		return Info;
	}

	/** Voice chat of a game that we host: its channels, who is in them, and who speaks. */
	void PullVoice()
	{
		const FUE2ServerVoice* const Voice = FUE2ServerVoice::Get();
		if (!Voice || !Voice->IsEnabled())
		{
			return;
		}
		FUSObject* Info = VoiceInfo;
		if (!Info)
		{
			Info = Make(FUSRuntime::Get().FindClass(Voice->HasTeamChannels() ? TEXT("UnrealGame.TeamVoiceReplicationInfo") : TEXT("UnrealGame.UnrealVoiceReplicationInfo")));
			SetObj(PC, TEXT("VoiceReplicationInfo"), Info);
			PutBool(Info, TEXT("bEnableVoiceChat"), true);
		}
		if (!Info)
		{
			return;
		}
		const TCHAR* const MaskNames[] = { TEXT("PublicMask"), TEXT("LocalMask"), TEXT("RedTeamMask"), TEXT("BlueTeamMask") };
		for (int32 i = 0; i < 4; ++i)
		{
			Put<int32>(Info, MaskNames[i], Voice->GetMask(i));
		}
		Put<int32>(Info, TEXT("DefaultChannel"), Voice->GetDefaultChannel());
		TArray<FUSObject*> Infos;
		for (const APlayerState* const Base : GS->PlayerArray)
		{
			const AArenaPlayerState* const PS = Cast<AArenaPlayerState>(Base);
			FUSObject* const O = PS && !PS->IsABot() ? InfoOf(PS) : nullptr;
			if (O)
			{
				const FUE2ServerVoice::FShown Shown = Voice->GetShown(PS);
				Put<uint8>(O, TEXT("VoiceID"), Shown.Id);
				Put<int32>(O, TEXT("VoiceMemberMask"), Shown.Members);
				Put<int32>(O, TEXT("ActiveChannel"), Shown.Active);
				Infos.Add(O);
			}
		}
		TickVoice(PC, GetObj(PC, TEXT("myHUD")), Info, GRI, Infos, false);
	}

	void PullPlayers(float RealSeconds)
	{
		const FUSEngineProps& P = USProps();
		const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(World.Get());
		PlaceAge += RealSeconds;
		const bool bPlaces = PlaceAge >= PlaceTime;
		PlaceAge = bPlaces ? 0.f : PlaceAge;
		for (const APlayerState* Base : GS->PlayerArray)
		{
			const AArenaPlayerState* const PS = Cast<AArenaPlayerState>(Base);
			FUSObject* const O = PS ? InfoOf(PS) : nullptr;
			if (!O)
			{
				continue;
			}
			PutString(O, TEXT("PlayerName"), PS->GetPlayerName());
			P.Score.Set<float>(O, PS->GetScore());
			P.Deaths.Set<float>(O, float(PS->Deaths));
			P.Kills.Set<int32>(O, PS->Kills);
			P.PlayerID.Set<int32>(O, PS->GetPlayerId());
			P.bBot.Set<uint32>(O, PS->IsABot() ? 1u : 0u);
			P.PRITeam.Set<FUSObject*>(O, GS->IsTeamGame() || PS->IsOnlyASpectator() ? TeamOf(PS->Team) : Teams[0]);
			Put<int32>(O, TEXT("TeamID"), PS->TeamSlot);
			PutBool(O, TEXT("bNoTeam"), !Teams[0]);
			PutBool(O, TEXT("bOnlySpectator"), PS->IsOnlyASpectator());
			PutBool(O, TEXT("bIsSpectator"), PS->IsSpectator() || PS->IsOnlyASpectator());
			PutBool(O, TEXT("bOutOfLives"), PS->bEliminated);
			Put<uint8>(O, TEXT("Ping"), uint8(PS->IsABot() ? 0 : FMath::Clamp(int32(PS->GetPingInMilliseconds()) / 4, 0, 255)));
			Put<uint8>(O, TEXT("DisabledObjectivesCount"), uint8(FMath::Clamp(bAssault ? PS->ObjectiveScore : 0, 0, 255)));
			Put<uint8>(O, TEXT("DisabledFinalObjective"), uint8(FMath::Clamp(PS->LastObjectives, 0, 255)));
			Put<uint8>(O, TEXT("DestroyedVehicles"), uint8(FMath::Clamp(PS->VehiclesDestroyed, 0, 255)));
			if (bAssault)
			{
				PutBool(O, TEXT("bTeleportToSpawnArea"), PS->TeleportClock >= 0);
				Put<int32>(O, TEXT("TeleportTime"), PS->TeleportClock);
			}
			if (const FString Name = PS->CharacterName.IsEmpty() ? FString(TEXT("Jakob")) : PS->CharacterName; Name != Read<FString>(O, TEXT("CharacterName")))
			{
				const ArenaSP::FPlayerRecord* const Record = ArenaSP::FindPlayer(Name);
				PutBool(O, TEXT("bIsFemale"), Record && Record->Sex.Equals(TEXT("Female"), ESearchCase::IgnoreCase));
				CallWith(O, TEXT("SetCharacterName"), [&Name](FUSParms& Parms) { Parms.Str(Name); });
			}
			if (!PS->VoiceName.IsEmpty() && PS->VoiceName != Read<FString>(O, TEXT("VoiceTypeName")))
			{
				PutString(O, TEXT("VoiceTypeName"), PS->VoiceName);
				SetObj(O, TEXT("VoiceType"), nullptr);
			}
			GiveVoice(O);
			const APawn* const Pawn = PS->GetPawn();
			const AArenaCharacter* const Figure = Cast<AArenaCharacter>(Pawn);
			const bool bAlive = Pawn && !(Figure && Figure->IsDead());
			if (bPlaces)
			{
				// (PlayerReplicationInfo.UpdatePlayerLocation)
				const AArenaZoneInfo* const Zone = bAlive && Zones ? Zones->GetZoneAt(Pawn->GetActorLocation()) : nullptr;
				const UArenaWorldZoneSubsystem::FPlace* const Place = bAlive && Zones ? Zones->GetPlaceAt(Pawn->GetActorLocation()) : nullptr;
				SetObj(O, TEXT("PlayerZone"), !bAlive ? nullptr : Zone && OfMap.Contains(Zone->UE2Name) ? OfMap[Zone->UE2Name] : Level);
				SetObj(O, TEXT("PlayerVolume"), Place ? OfMap.FindRef(Place->UE2Name) : nullptr);
			}
			PullOrders(*PS, O);
			SetObj(O, TEXT("HasFlag"), !Figure ? nullptr : Figure->CarriedFlag ? Find(Figure->CarriedFlag) : Figure->GetCarriedObject() ? Find(Figure->GetCarriedObject()) : nullptr);
			if (FUSObject* const Controller = ControllerOf.FindRef(O))
			{
				P.ControllerPawn.Set<FUSObject*>(Controller, bAlive ? Find(Pawn) : nullptr);
				USVM::PutState(Controller, bAlive ? NAME_None : FName(TEXT("Dead")));
			}
		}
	}

	/** What a bot of a team is after, which the scoreboard tells its team: its squad knows it (ArenaSquads.h). */
	void PullOrders(const AArenaPlayerState& PS, FUSObject* Info)
	{
		const AArenaBotController* const Bot = Cast<AArenaBotController>(PS.GetOwningController());
		const UArenaSquads* const All = Bot ? UArenaSquads::Get(Bot) : nullptr;
		const FArenaSquad* const Its = All ? All->Find(Bot) : nullptr;
		FUSObject* const Team = TeamOf(PS.Team);
		FUE2NetWorld* const Net = Bot || !PS.IsABot() ? nullptr : FUE2NetWorld::Get();
		FUE2NetWorld::FSquadView View;
		if (Team && Net && Net->GetSquad(PS, View))
		{
			FUSObject*& Known = Squads.FindOrAdd(View.Id);
			if (!Known)
			{
				Known = Make(FUSRuntime::Get().FindClass(TEXT("UnrealGame.SquadAI")));
			}
			SetObj(Info, TEXT("Squad"), Known);
			PutBool(Info, TEXT("bHolding"), View.bHolding);
			SetObj(Known, TEXT("LeaderPRI"), View.Leader ? Find(View.Leader) : nullptr);
			SetObj(Known, TEXT("Team"), Team);
			FUSObject* const Objective = View.Objective.IsEmpty() ? nullptr : OfMap.FindRef(View.Objective);
			SetObj(Known, TEXT("SquadObjective"), Objective);
			// (GetOrders works it out anew, and there by whose the objective is)
			PutBool(Known, TEXT("bFreelance"), View.bFreelance);
			PutBool(Known, TEXT("bFreelanceAttack"), View.Orders == TEXT("Attack"));
			PutBool(Known, TEXT("bFreelanceDefend"), View.Orders == TEXT("Defend"));
			return;
		}
		if (!Its || !Team)
		{
			return;
		}
		FUSObject*& Squad = Squads.FindOrAdd(Its->Id);
		if (!Squad)
		{
			Squad = Make(FUSRuntime::Get().FindClass(TEXT("UnrealGame.SquadAI")));
		}
		SetObj(Info, TEXT("Squad"), Squad);
		PutBool(Info, TEXT("bHolding"), Bot->IsHolding());
		FUSObject* const Leader = Its->Leader.IsValid() ? Find(Its->Leader->PlayerState) : nullptr;
		SetObj(Squad, TEXT("LeaderPRI"), Leader);
		SetObj(Squad, TEXT("SquadLeader"), ControllerOf.FindRef(Leader));
		SetObj(Squad, TEXT("Team"), Team);
		const AActor* const Goal = Its->Goal.Get();
		const AArenaFlag* const Flag = Cast<AArenaFlag>(Goal);
		const AArenaBR_Goal* const Hoop = Cast<AArenaBR_Goal>(Goal);
		FUSObject* const Objective = Flag ? Bases[Flag->GetTeam() == 1 ? 1 : 0] : Hoop ? Bases[Hoop->GetTeam() == 1 ? 1 : 0] : Find(Goal);
		SetObj(Squad, TEXT("SquadObjective"), Objective && Is(Objective->Class, { TEXT("GameObjective") }) ? Objective : nullptr);
		PutBool(Squad, TEXT("bFreelance"), Its->bFreelance);
		PutBool(Squad, TEXT("bFreelanceAttack"), Its->bFreelanceAttack);
		PutBool(Squad, TEXT("bFreelanceDefend"), Its->bFreelanceDefend);
	}
	TMap<int32, FUSObject*> Squads;

	FUSObject* ControllerOfPawn(const APawn& Pawn) const
	{
		const AController* const Its = Pawn.GetController();
		if (Its && Its == Native.Get())
		{
			return PC;
		}
		return ControllerOf.FindRef(Find(Pawn.GetPlayerState()));
	}

	/** Every pawn of the game: the dead lie in UT2004, too. */
	void PullPawns()
	{
		const FUSEngineProps& P = USProps();
		for (TActorIterator<AArenaCharacter> It(World.Get()); It; ++It)
		{
			const AArenaCharacter& Figure = **It;
			FUSObject* O = Find(&Figure);
			if (!O)
			{
				FUSClass* Class = FUSRuntime::Get().FindClass(UArenaScriptEffects::GetClassOf(Figure));
				O = Make(Class && Is(Class, { TEXT("Pawn") }) ? Class : FUSRuntime::Get().FindClass(TEXT("XGame.xPawn")));
				if (!O)
				{
					continue;
				}
				P.Instigator.Set<FUSObject*>(O, O);
				Stand(&Figure, O);
			}
			P.Location.Set<FUSVector>(O, USUnits::ToUE2(Figure.GetPlace()));
			P.Rotation.Set<FUSRotator>(O, USUnits::ToUE2(Figure.GetBodyRotation()));
			P.Velocity.Set<FUSVector>(O, USUnits::ToUE2(Figure.GetVelocity()));
			P.Health.Set<int32>(O, Figure.IsDead() ? FMath::Min(0, FMath::RoundToInt(Figure.Health)) : FMath::Max(1, FMath::RoundToInt(Figure.Health)));
			P.ShieldStrength.Set<float>(O, Figure.Shield);
			P.PawnPRI.Set<FUSObject*>(O, Find(Figure.GetPlayerState()));
			P.PawnController.Set<FUSObject*>(O, Figure.IsDead() ? nullptr : ControllerOfPawn(Figure));
			P.DrivenVehicle.Set<FUSObject*>(O, nullptr); // (PullSeat)
			PutBool(O, TEXT("bIsCrouched"), Figure.bIsCrouched);
			PutBool(O, TEXT("bInvis"), Figure.IsInvisible());
		}
	}

	/** A vehicle, a gunner's seat, a turret or a warhead that is steered: UT2004's HUD asks it about itself and lets it draw. */
	FUSObject* PullSeat(const APawn& Seat, int32 Team, float Health, float HealthMax, const AArenaCharacter* Rider)
	{
		const FUSEngineProps& P = USProps();
		FUSObject* O = Find(&Seat);
		if (!O)
		{
			O = Make(FUSRuntime::Get().FindClass(UArenaScriptEffects::GetClassOf(Seat)));
			if (!O)
			{
				return nullptr;
			}
			P.Instigator.Set<FUSObject*>(O, O);
			Stand(&Seat, O);
			GiveGuns(O);
		}
		FVector Place;
		FRotator Way;
		UArenaScriptEffects::GetPlaceOf(Seat, Place, Way);
		P.Location.Set<FUSVector>(O, USUnits::ToUE2(Place));
		P.Rotation.Set<FUSRotator>(O, USUnits::ToUE2(Way));
		P.Velocity.Set<FUSVector>(O, USUnits::ToUE2(Seat.GetVelocity()));
		P.Health.Set<int32>(O, FMath::Max(0, FMath::CeilToInt(Health)));
		P.HealthMax.Set<float>(O, HealthMax);
		P.PawnPRI.Set<FUSObject*>(O, Find(Seat.GetPlayerState()));
		FUSObject* const By = ControllerOfPawn(Seat);
		P.PawnController.Set<FUSObject*>(O, By);
		P.SetActorOwner(O, By); // (Pawn.PossessedBy, UnPossessed: a Cicada asks it who looks)
		Put<uint8>(O, TEXT("Team"), uint8(FMath::Clamp(Team, 0, 255)));
		SetObj(O, TEXT("Driver"), Find(Rider));
		PutBool(O, TEXT("bDriving"), Rider != nullptr);
		if (FUSObject* const Inside = Find(Rider))
		{
			SetObj(Inside, TEXT("DrivenVehicle"), O);
		}
		return O;
	}

	/** The guns that it has in UT2004: those of its driver, its own one, or a weapon like a player's. */
	void GiveGuns(FUSObject* O)
	{
		const FUSEngineProps& P = USProps();
		FUSRuntime& RT = FUSRuntime::Get();
		const auto Add = [&](FUSObject* Class) -> FUSObject*
		{
			FUSObject* const Gun = Class ? Make(static_cast<FUSClass*>(Class)) : nullptr;
			if (Gun)
			{
				P.SetActorOwner(Gun, O);
				P.Instigator.Set<FUSObject*>(Gun, O);
				if (Read<uint32>(Gun, TEXT("bShowChargingBar")) != 0)
				{
					PutBool(O, TEXT("bShowChargingBar"), true); // (ONSWeapon.PostNetBeginPlay)
				}
			}
			return Gun;
		};
		if (Is(O->Class, { TEXT("ONSVehicle") }))
		{
			TArray<FUSObject*> Guns;
			const FUSProperty* const List = O->FindProperty(TEXT("DriverWeapons"));
			const FUSProperty* const Kind = List && List->Inner && List->Inner->Struct ? List->Inner->Struct->FindPropertyByName(TEXT("WeaponClass")) : nullptr;
			const FUSScriptArray* const Items = Kind ? reinterpret_cast<const FUSScriptArray*>(O->Data + List->Offset) : nullptr;
			for (int32 i = 0; Items && i < Items->Num; ++i)
			{
				Guns.Add(Add(*reinterpret_cast<FUSObject* const*>(Items->Data + i * List->Inner->ElementSize + Kind->Offset)));
			}
			USValues::PutObjects(O, TEXT("Weapons"), Guns);
		}
		else if (Is(O->Class, { TEXT("ONSWeaponPawn") }))
		{
			SetObj(O, TEXT("Gun"), Add(GetObj(O, TEXT("GunClass"))));
		}
		else if (FUSObject* const Weapon = Add(RT.FindClass(Read<FString>(O, TEXT("DefaultWeaponClassName")))))
		{
			InitWeaponFires(Weapon);
			Put<float>(Weapon, TEXT("LastFOV"), Read<float>(PC, TEXT("DesiredFOV"), 85.f));
			SetObj(O, TEXT("Weapon"), Weapon);
			SetObj(O, TEXT("Inventory"), Weapon);
		}
	}

	void PullSeats()
	{
		for (TActorIterator<AArenaONS_Vehicle> It(World.Get()); It; ++It)
		{
			const AArenaONS_Vehicle& Vehicle = **It;
			FUSObject* const O = Vehicle.IsDestroyedVehicle() ? nullptr : PullSeat(Vehicle, Vehicle.GetTeam(), Vehicle.GetHealth(), Vehicle.GetMaxHealth(), Vehicle.GetDriverCharacter());
			if (!O)
			{
				continue;
			}
			PutBool(O, TEXT("bTeamLocked"), Vehicle.IsLocked());
			Put<float>(O, TEXT("LastJumpTime"), Vehicle.GetLastJumpTime() + TimeSeconds - World->GetTimeSeconds());
			const auto PullGun = [&](FUSObject* Gun, int32 Index)
			{
				const FArenaVehicleGunState* const Its = Gun ? Vehicle.GetGunState(Index) : nullptr;
				if (!Its)
				{
					return;
				}
				PutBool(Gun, TEXT("bCorrectAim"), Its->bOnTarget);
				// (ChargeBar: what charges, what loads and what is worn down)
				PutBool(Gun, TEXT("bHoldingFire"), Its->bHeld);
				if (Its->bHeld)
				{
					Put<float>(Gun, TEXT("StartHoldTime"), float(Its->Since) + TimeSeconds - World->GetTimeSeconds());
				}
				Put<float>(Gun, TEXT("FireCountdown"), float(FMath::Max(Its->Ready - World->GetTimeSeconds(), 0.0)));
				if (Vehicle.GetArms().Guns[Index].Kind == FArenaVehicleGun::EKind::Shield)
				{
					Put<float>(Gun, TEXT("CurrentShieldHealth"), Its->Shield);
					PutBool(Gun, TEXT("bShieldActive"), Its->bShieldUp);
				}
				else if (Vehicle.GetArms().Guns[Index].Kind == FArenaVehicleGun::EKind::Volley)
				{
					// (what a Cicada draws about its volley)
					PutBool(Gun, TEXT("bLocked"), Its->bLocked);
					Put<FUSVector>(Gun, TEXT("LockedTarget"), USUnits::ToUE2(Its->Locked));
					Put<int32>(Gun, TEXT("LoadedShotCount"), Its->Loaded);
				}
			};
			const FArenaVehicleSeat* const Front = Vehicle.GetNumSeats() > 0 ? &Vehicle.GetArms().Seats[0] : nullptr;
			const TArray<FUSObject*> Weapons = USValues::ReadObjects(O, TEXT("Weapons"));
			for (int32 i = 0; Front && i < Weapons.Num(); ++i)
			{
				PullGun(Weapons[i], i == 0 ? Front->Gun : i == 1 ? Front->SecondGun : INDEX_NONE);
			}
			Put<uint8>(O, TEXT("ActiveWeapon"), Front && Front->SecondGun != INDEX_NONE && Vehicle.GetGunOf(0) == Front->SecondGun ? 1 : 0);
			TArray<FUSObject*> Pawns;
			for (int32 i = 1; i < Vehicle.GetNumSeats(); ++i)
			{
				const AArenaONS_VehicleSeat* const Seat = Vehicle.GetSeatPawn(i);
				if (FUSObject* const Its = Seat ? PullSeat(*Seat, Vehicle.GetTeam(), Vehicle.GetHealth(), Vehicle.GetMaxHealth(), Seat->GetRider()) : nullptr)
				{
					Pawns.Add(Its);
					SetObj(Its, TEXT("VehicleBase"), O);
					PullGun(GetObj(Its, TEXT("Gun")), Vehicle.GetGunOf(i));
				}
			}
			USValues::PutObjects(O, TEXT("WeaponPawns"), Pawns);
		}
		for (TActorIterator<AArenaAS_Turret> It(World.Get()); It; ++It)
		{
			const AArenaAS_Turret& Turret = **It;
			// (one that is destroyed goes on being looked at by who sat in it)
			FUSObject* const O = Turret.IsDestroyedTurret() && !Find(&Turret) ? nullptr
				: PullSeat(Turret, Turret.GetTeam(), Turret.GetHealth(), Turret.GetTurretDesc().Health, Turret.GetGunner());
			PutBool(O, TEXT("bTeamLocked"), Turret.IsLocked());
			FUSObject* const Weapon = O && Turret.IsManned() ? GetObj(O, TEXT("Weapon")) : nullptr;
			if (!Weapon)
			{
				continue;
			}
			const AArenaAS_Turret::FStatus Now = Turret.GetStatus();
			Put<float>(O, TEXT("Energy"), Now.Energy);
			PutAt<int32>(Weapon, TEXT("AmmoCharge"), 1, Now.Power);
			if (FUSObject* const Fire = FireModeOf(Weapon, 0))
			{
				PutBool(Fire, TEXT("bIsFiring"), Now.Held > 0.f);
				Put<float>(Fire, TEXT("HoldTime"), Now.Held);
				Put<float>(Fire, TEXT("NextFireTime"), TimeSeconds + Now.Wait);
			}
		}
		if (const AArenaGuidedWarhead* const Warhead = Cast<AArenaGuidedWarhead>(Native->GetPawn()))
		{
			if (FUSObject* const O = PullSeat(*Warhead, Native->GetPlayerState<AArenaPlayerState>() ? Native->GetPlayerState<AArenaPlayerState>()->Team : 255, 1.f, 1.f, nullptr))
			{
				UArenaScriptEffects::PlaceWarhead(*O, *Warhead);
			}
		}
	}

	/** Who sits in it, or steers it. */
	const AArenaCharacter* GetRider(const APawn* Pawn) const
	{
		if (const AArenaCharacter* const Figure = Cast<AArenaCharacter>(Pawn))
		{
			return Figure;
		}
		const AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(Pawn);
		const AArenaONS_VehicleSeat* const Seat = Cast<AArenaONS_VehicleSeat>(Pawn);
		const AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(Pawn);
		if (Vehicle || Seat || Turret)
		{
			return Vehicle ? Vehicle->GetDriverCharacter() : Seat ? Seat->GetRider() : Turret->GetGunner();
		}
		for (TActorIterator<AArenaCharacter> It(World.Get()); It && Pawn; ++It)
		{
			if (It->GetRemoteController() && It->GetRemoteController() == Pawn->GetController())
			{
				return *It;
			}
		}
		return nullptr;
	}

	/** Pawn.Inventory with what the HUD shows of each weapon. */
	void PullWeapons(const AArenaCharacter& Figure, FUSObject* Pawn)
	{
		const FUSEngineProps& P = USProps();
		FUSObject* Last = Pawn;
		for (const AArenaWeapon* Weapon : Figure.GetWeapons())
		{
			if (!IsValid(Weapon))
			{
				continue;
			}
			FUSObject* O = Find(Weapon);
			if (!O)
			{
				O = Make(FUSRuntime::Get().FindClass(ArenaWeaponHand::UE2WeaponClass(Weapon->GetClass())));
				if (!O)
				{
					continue;
				}
				P.SetActorOwner(O, Pawn);
				P.Instigator.Set<FUSObject*>(O, Pawn);
				InitWeaponFires(O);
				Put<float>(O, TEXT("LastFOV"), Read<float>(PC, TEXT("DesiredFOV"), 85.f)); // (or it says that it zooms out)
				Stand(Weapon, O);
			}
			PullWeapon(*Weapon, O);
			SetObj(Last, TEXT("Inventory"), O);
			Last = O;
		}
		SetObj(Last, TEXT("Inventory"), nullptr);
		const AArenaWeapon* const Held = Figure.GetWeaponInHands();
		const AArenaWeapon* const Coming = Figure.GetCurrentWeapon();
		SetObj(Pawn, TEXT("Weapon"), Find(Held ? Held : Coming));
		SetObj(Pawn, TEXT("PendingWeapon"), Held && Coming != Held ? Find(Coming) : nullptr);
	}

	void PullWeapon(const AArenaWeapon& Weapon, FUSObject* O)
	{
		PutAt<int32>(O, TEXT("AmmoCharge"), 0, Weapon.bInfiniteAmmo ? 999 : Weapon.Ammo);
		PutAt<int32>(O, TEXT("AmmoCharge"), 1, Weapon.AltMaxAmmo > 0 ? Weapon.AltAmmo : Weapon.bInfiniteAmmo ? 999 : Weapon.Ammo);
		for (uint8 i = 0; i < 2; ++i)
		{
			if (FUSObject* const Fire = FireModeOf(O, i))
			{
				const float Since = Weapon.GetHoldStart(i);
				PutBool(Fire, TEXT("bIsFiring"), Weapon.IsFiring(i));
				Put<float>(Fire, TEXT("HoldTime"), Since > 0.f ? FMath::Max(0.f, TimeSeconds - Since) : 0.f);
			}
		}
		if (Is(O->Class, { TEXT("LinkGun") }))
		{
			Put<int32>(O, TEXT("Links"), Weapon.GetLinkCount());
		}
		if (const AWeap_Translocator* const Translocator = Cast<AWeap_Translocator>(&Weapon))
		{
			Put<float>(O, TEXT("AmmoChargeF"), Translocator->GetCharge());
		}
		else if (const AWeap_StickyLauncher* const Grenades = Cast<AWeap_StickyLauncher>(&Weapon))
		{
			Put<int32>(O, TEXT("CurrentGrenades"), Grenades->GetNumGrenades());
		}
		else if (const AWeap_CrawlerLayer* const Mines = Cast<AWeap_CrawlerLayer>(&Weapon))
		{
			Put<int32>(O, TEXT("CurrentMines"), Mines->GetNumMines());
		}
	}

	void PullGame(float RealSeconds)
	{
		const FUSEngineProps& P = USProps();
		const bool bPlaying = GS->Phase == EArenaMatchPhase::Playing;
		Played += bPlaying ? RealSeconds : 0.f;
		PutBool(GRI, TEXT("bStopCountDown"), !bPlaying || GS->TimeLimit <= 0 || GS->bOvertime);
		PutBool(GRI, TEXT("bMatchHasBegun"), GS->Phase != EArenaMatchPhase::Countdown);
		PutBool(GRI, TEXT("bTeamGame"), Teams[0] != nullptr);
		PutString(GRI, TEXT("GameName"), GS->bInstagib ? FString::Printf(TEXT("Instagib %s"), *Read<FString>(Game, TEXT("GameName"))) : Read<FString>(Game, TEXT("GameName")));
		PutString(GRI, TEXT("GameClass"), Game->Class->GetPathName());
		Put<float>(GRI, TEXT("BotDifficulty"), float(Mode->GetBotSkill()));
		Put<int32>(GRI, TEXT("RemainingTime"), GS->RemainingTime);
		Put<int32>(GRI, TEXT("ElapsedTime"), FMath::FloorToInt(Played));
		Put<int32>(GRI, TEXT("GoalScore"), GS->GoalScore);
		Put<int32>(GRI, TEXT("TimeLimit"), GS->TimeLimit / 60);
		P.GoalScore.Set<int32>(Game, GS->GoalScore);
		P.TimeLimit.Set<int32>(Game, GS->TimeLimit / 60);
		int32 MaxLives = 0;
		for (const APlayerState* Base : GS->PlayerArray)
		{
			const AArenaPlayerState* const PS = Cast<AArenaPlayerState>(Base);
			MaxLives = PS && PS->Lives >= 0 ? FMath::Max(MaxLives, PS->Lives + PS->Deaths) : MaxLives;
		}
		Put<int32>(GRI, TEXT("MaxLives"), MaxLives);
		P.MaxLives.Set<int32>(Game, MaxLives);
		for (int32 Team = 0; Team < 2; ++Team)
		{
			Put<float>(Teams[Team], TEXT("Score"), float(GS->TeamScores[Team]));
		}
		const bool bEnded = GS->Phase == EArenaMatchPhase::Ended;
		SetObj(GRI, TEXT("Winner"), !bEnded ? nullptr : Teams[0] ? TeamOf(GS->WinningTeam) : Find(GS->WinningPlayer));
		if (GS->ModeId == TEXT("MUT"))
		{
			PullMutant(RealSeconds);
		}
		else if (const AArenaINV_WaveState* const Waves = GS->ModeId == TEXT("INV") ? AArenaINV_WaveState::Get(World.Get()) : nullptr)
		{
			Put<uint8>(GRI, TEXT("WaveNumber"), uint8(Waves->GetUE2Number()));
			Put<uint8>(GRI, TEXT("BaseDifficulty"), uint8(FMath::Clamp(Mode->GetBotSkill(), 0, 7)));
		}
		else if (bAssault)
		{
			PullAssault();
		}
	}

	void PullMutant(float RealSeconds)
	{
		FUSObject *Mutant = nullptr, *Lowest = nullptr;
		const APawn* Body = nullptr;
		for (const APlayerState* Base : GS->PlayerArray)
		{
			if (const AArenaPlayerState* const PS = Cast<AArenaPlayerState>(Base))
			{
				if (PS->ModeFlags & UArenaRules_MUT::FlagMutant)
				{
					Mutant = Find(PS);
					Body = PS->GetPawn();
				}
				Lowest = PS->ModeFlags & UArenaRules_MUT::FlagBottomFeeder ? Find(PS) : Lowest;
			}
		}
		SetObj(GRI, TEXT("MutantPRI"), Mutant);
		SetObj(GRI, TEXT("BottomFeederPRI"), Lowest);
		// (xMutantPawn.TickFX)
		for (const APlayerState* Base : GS->PlayerArray)
		{
			PutBool(Base ? Find(Base->GetPawn()) : nullptr, TEXT("bScriptPostRender"), Lowest && Lowest == Find(Base));
		}
		// (its timer)
		MutantAge += RealSeconds;
		if (Body && MutantAge >= 0.2f)
		{
			MutantAge = 0.f;
			Put<FUSVector>(GRI, TEXT("MutantLocation"), USUnits::ToUE2(Body->GetActorLocation()));
		}
	}

	void PullAssault()
	{
		const TActorIterator<AArenaAS_Info> Info(World.Get());
		if (!Info)
		{
			return;
		}
		PutBool(GRI, TEXT("bTeamZeroIsAttacking"), Info->AttackingTeam == 0);
		Put<int32>(GRI, TEXT("CurrentRound"), (Info->PairNumber - 1) * 2 + Info->PairRound + 1);
		Put<int32>(GRI, TEXT("MaxRounds"), Info->PairNumber * 2);
		Put<uint8>(GRI, TEXT("ObjectiveProgress"), uint8(FMath::Clamp(Info->CurrentStage, 0, 255)));
		Put<uint8>(GRI, TEXT("RoundWinner"), uint8(Info->RoundWinner));
		Put<int32>(GRI, TEXT("RoundOverTime"), Info->RoundOverTime);
		// (the clock says how much of the round is left)
		Put<int32>(GRI, TEXT("RoundTimeLimit"), GS->TimeLimit);
		Put<int32>(GRI, TEXT("RoundStartTime"), GS->TimeLimit);
	}

	/** Flags, the ball, points, nodes and objectives. */
	void PullObjects()
	{
		const FUSEngineProps& P = USProps();
		FUSRuntime& RT = FUSRuntime::Get();
		for (TActorIterator<AArenaFlag> It(World.Get()); It; ++It)
		{
			const AArenaFlag& Flag = **It;
			const int32 Team = FMath::Clamp(Flag.GetTeam(), 0, 1);
			FUSObject* O = Find(&Flag);
			if (!O)
			{
				O = Make(RT.FindClass(Team == 0 ? TEXT("XGame.xRedFlag") : TEXT("XGame.xBlueFlag")));
				Stand(&Flag, O);
			}
			const AArenaCharacter* const Holder = Flag.GetState() == EArenaFlagState::Carried ? Flag.GetHolder() : nullptr;
			P.Location.Set<FUSVector>(O, USUnits::ToUE2(Flag.GetFlagLocation()));
			SetObj(O, TEXT("Team"), Teams[Team]);
			PutBool(O, TEXT("bHome"), Flag.IsHome());
			PutBool(O, TEXT("bHeld"), Holder != nullptr);
			SetObj(O, TEXT("HolderPRI"), Holder ? Find(Holder->GetPlayerState()) : nullptr);
			P.Base.Set<FUSObject*>(O, Find(Holder));
			PutAt<uint8>(GRI, TEXT("FlagState"), Team, Flag.IsHome() ? FlagHome : Holder ? FlagHeldEnemy : FlagDown);
		}
		for (TActorIterator<AArenaBR_Ball> It(World.Get()); It; ++It)
		{
			PullBall(**It);
		}
		for (TActorIterator<AArenaDOM_ControlPoint> It(World.Get()); It; ++It)
		{
			FUSObject* const O = Find(*It);
			SetObj(O, TEXT("ControllingTeam"), TeamOf(It->OwnerTeam));
			Put<uint8>(O, TEXT("DefenderTeamIndex"), uint8(TeamOf(It->OwnerTeam) ? It->OwnerTeam : 255));
			PutBool(O, TEXT("bControllable"), It->bEnabled);
		}
		if (bOnslaught)
		{
			PullNodes();
		}
		if (bAssault)
		{
			for (TActorIterator<AArenaAS_Objective> It(World.Get()); It; ++It)
			{
				PullObjective(**It);
			}
			for (TActorIterator<AArenaAS_Core> It(World.Get()); It; ++It)
			{
				PullCore(**It);
			}
		}
	}

	/** UT2k4Assault.GameObject_EnergyCore, which HUD_Assault follows. */
	void PullCore(const AArenaAS_Core& Core)
	{
		const FUSEngineProps& P = USProps();
		FUSObject* O = Find(&Core);
		if (!Core.Exists())
		{
			if (O && Read<FUSObject*>(GRI, TEXT("GameObject"), nullptr) == O)
			{
				SetObj(GRI, TEXT("GameObject"), nullptr);
			}
			return;
		}
		if (!O)
		{
			O = Make(FUSRuntime::Get().FindClass(TEXT("UT2k4Assault.GameObject_EnergyCore")));
			Stand(&Core, O);
		}
		const AArenaCharacter* const Carrier = Core.IsCarried() ? Core.GetCarrier() : nullptr;
		P.Location.Set<FUSVector>(O, USUnits::ToUE2(Core.GetObjectLocation()));
		PutBool(O, TEXT("bHome"), Core.IsHome());
		PutBool(O, TEXT("bHeld"), Carrier != nullptr);
		SetObj(O, TEXT("HolderPRI"), Carrier ? Find(Carrier->GetPlayerState()) : nullptr);
		P.Base.Set<FUSObject*>(O, Find(Carrier));
		SetObj(GRI, TEXT("GameObject"), O);
	}

	void PullBall(const AArenaBR_Ball& Ball)
	{
		const FUSEngineProps& P = USProps();
		FUSObject* O = Find(&Ball);
		if (!O)
		{
			O = Make(FUSRuntime::Get().FindClass(TEXT("XGame.xBombFlag")));
			Stand(&Ball, O);
		}
		const AArenaCharacter* const Carrier = Ball.IsCarried() ? Ball.GetCarrier() : nullptr;
		const AArenaPlayerState* const Its = Carrier ? Cast<AArenaPlayerState>(Carrier->GetPlayerState()) : nullptr;
		const FUSVector Place = USUnits::ToUE2(Ball.GetObjectLocation());
		const bool bFlies = !Carrier && !Ball.IsHome() && !Ball.GetVelocity().IsNearlyZero(1.f);
		P.Location.Set<FUSVector>(O, Place);
		P.Velocity.Set<FUSVector>(O, USUnits::ToUE2(Ball.GetVelocity()));
		PutBool(O, TEXT("bHome"), Ball.IsHome());
		PutBool(O, TEXT("bHeld"), Carrier != nullptr);
		SetObj(O, TEXT("HolderPRI"), Find(Its));
		P.Base.Set<FUSObject*>(O, Find(Carrier));
		// (xBombFlag flies towards who shall get it as a projectile, otherwise it falls)
		const AArenaCharacter* const Flown = bFlies ? Ball.GetHomingTarget() : nullptr;
		P.Physics.Set<uint8>(O, Flown ? PhysProjectile : bFlies ? PhysFalling : PhysNone);
		Put<FUSVector>(GRI, TEXT("FlagPos"), Place);
		for (int32 Team = 0; Team < 2; ++Team)
		{
			PutAt<uint8>(GRI, TEXT("FlagState"), Team, Ball.IsHome() ? FlagHome : !Carrier ? FlagDown : Its && Its->Team == Team ? FlagHeldFriendly : FlagHeldEnemy);
		}
		const AArenaBR_BallLauncher* const Launcher = Carrier ? Cast<AArenaBR_BallLauncher>(Carrier->GetCurrentWeapon()) : nullptr;
		const AArenaCharacter* const Target = Launcher ? Launcher->GetLockedTarget() : Flown;
		SetObj(GRI, TEXT("FlagTarget"), Target ? Find(Target->GetPlayerState()) : nullptr);
	}

	void PullObjective(const AArenaAS_Objective& Objective)
	{
		FUSObject* const O = Find(&Objective);
		if (!O)
		{
			return;
		}
		const bool bWasDone = Read<uint32>(O, TEXT("bDisabled"), 0u) != 0;
		PutBool(O, TEXT("bActive"), Objective.IsActive());
		PutBool(O, TEXT("bDisabled"), Objective.IsCompleted());
		Put<uint8>(O, TEXT("DefenderTeamIndex"), uint8(FMath::Clamp(Objective.GetDefendingTeam(), 0, 2)));
		PutBool(O, TEXT("bIsCritical"), Objective.IsContested());
		if (Objective.IsCompleted() != bWasDone)
		{
			Put<int32>(O, TEXT("ObjectiveDisabledTime"), bWasDone ? 0 : GS->TimeLimit - GS->RemainingTime);
		}
		if (Objective.GetMaxHealth() > 0.f)
		{
			Put<int32>(O, TEXT("Health"), FMath::Max(0, FMath::RoundToInt(Objective.GetHealthFraction() * Read<int32>(O, TEXT("DamageCapacity"), FMath::RoundToInt(Objective.GetMaxHealth())))));
		}
	}

	void PullNodes()
	{
		TArray<TPair<const AArenaONS_PowerNode*, const AArenaONS_PowerNode*>> Now;
		for (TActorIterator<AArenaONS_PowerNode> It(World.Get()); It; ++It)
		{
			const AArenaONS_PowerNode& Node = **It;
			FUSObject* const O = Find(&Node);
			if (!O)
			{
				continue;
			}
			// ONSPowerCore.CoreStage: 0 works, 1 destroyed, 2 is built, 4 nobody's; DefenderTeamIndex 2: nobody's
			const int32 Team = Node.GetTeam();
			const uint8 Stage = Node.IsUnused() ? 255 : Node.GetStage() == EArenaONS_Stage::None ? 4 : uint8(Node.GetStage());
			const uint8 Defender = (Team == 0 || Team == 1) && !Node.IsNeutral() ? uint8(Team) : 2;
			const uint32 Powered[2] = { Node.IsAttackableBy(0) || Node.IsBuildableBy(0), Node.IsAttackableBy(1) || Node.IsBuildableBy(1) };
			const bool bChanged = Read<uint8>(O, TEXT("CoreStage"), uint8(255)) != Stage || Read<uint8>(O, TEXT("DefenderTeamIndex"), uint8(255)) != Defender;
			Put<uint8>(O, TEXT("CoreStage"), Stage);
			Put<uint8>(O, TEXT("DefenderTeamIndex"), Defender);
			Put<uint32>(O, TEXT("bPoweredByRed"), Powered[0]);
			Put<uint32>(O, TEXT("bPoweredByBlue"), Powered[1]);
			PutBool(O, TEXT("bUnderAttack"), Node.IsUnderAttack());
			PutBool(O, TEXT("bSevered"), Node.IsSevered());
			Put<int32>(O, TEXT("Health"), FMath::RoundToInt(Node.GetHealthFraction() * Read<int32>(O, TEXT("DamageCapacity"), 0)));
			if (bChanged)
			{
				USActors::CallBound(O, TEXT("UpdateLinkState"), [O](FUSParms& Parms) { Parms.Object(O); });
			}
			for (const AArenaONS_PowerNode* Other : Node.GetLinks())
			{
				if (Other && Find(Other) && !Now.Contains(MakeTuple(Other, &Node)))
				{
					Now.AddUnique(MakeTuple(&Node, Other));
				}
			}
		}
		if (Now != Links)
		{
			Links = MoveTemp(Now);
			SetLinks();
		}
	}

	/** The links between the nodes are those of the game's setup, not of the map: ONSOnslaughtGame.PowerLinks, which each player asks for. */
	void SetLinks()
	{
		for (FUSObject* Old : USValues::ReadObjects(Game, TEXT("PowerLinks")))
		{
			DestroyActor(Old);
		}
		for (const TPair<TWeakObjectPtr<const AActor>, FUSObject*>& Item : Stands)
		{
			if (Is(Item.Value->Class, { TEXT("ONSPowerCore") }))
			{
				USValues::PutObjects(Item.Value, TEXT("PowerLinks"), {});
			}
		}
		TArray<FUSObject*> Made;
		for (const TPair<const AArenaONS_PowerNode*, const AArenaONS_PowerNode*>& Link : Links)
		{
			if (FUSObject* const O = SpawnActor(FUSRuntime::Get().FindClass(TEXT("Onslaught.PowerLink")), nullptr, NAME_None, nullptr, nullptr, nullptr))
			{
				FUSObject* const A = Find(Link.Key);
				FUSObject* const B = Find(Link.Value);
				CallWith(O, TEXT("SetNodes"), [A, B](FUSParms& P) { P.Object(A).Object(B); });
				CallWith(B, TEXT("AddPowerLink"), [A](FUSParms& P) { P.Object(A); });
				Made.Add(O);
			}
		}
		USValues::PutObjects(Game, TEXT("PowerLinks"), Made);
		if (FUSObject* const ScriptHud = GetObj(PC, TEXT("myHUD")))
		{
			USActors::CallEvent(ScriptHud, TEXT("ResetLinks"));
		}
	}

	// ---------------------------------------------------------------------------------------------
	// What the player sees
	// ---------------------------------------------------------------------------------------------

	/** In something that UT2004's classes don't know: our own HUD shows that. */
	bool IsSeated() const
	{
		const APawn* const Pawn = Native->GetPawn();
		return Pawn && !Pawn->IsA<AArenaCharacter>() && !Find(Pawn);
	}

	/** The player's state in UT2004, by which the HUD chooses what it shows. */
	FName GetState(const APawn* Own, FUSObject* Pawn) const
	{
		const AArenaPlayerState* const PS = Native->GetPlayerState<AArenaPlayerState>();
		if (GS->Phase == EArenaMatchPhase::Ended)
		{
			return bAssault ? TEXT("RoundEnded") : TEXT("GameEnded"); // (ASGameInfo.CheckEndGame: it goes on as after the last round)
		}
		if (GS->Phase == EArenaMatchPhase::RoundOver)
		{
			return TEXT("RoundEnded");
		}
		if (Pawn)
		{
			return Read<FName>(Pawn, TEXT("LandMovementState"), TEXT("PlayerWalking"));
		}
		if (GetScene())
		{
			return NAME_None; // (StartInterpolation)
		}
		if (PS && (PS->IsOnlyASpectator() || PS->bEliminated) && Native->GetViewTarget() != Own)
		{
			return TEXT("Spectating");
		}
		return Own || !PS || PS->Deaths > 0 ? TEXT("Dead") : TEXT("PlayerWaiting");
	}

public:
	bool FindView(const AActor& Of, FVector& OutPivot, FRotator& OutLook, double& OutDistance) const
	{
		// (CTFGame.CheckEndGame: not the flag, but its HomeBase)
		const AArenaFlag* const Flag = Cast<AArenaFlag>(&Of);
		FUSObject* const O = !Flag ? Find(&Of) : Flag->GetTeam() == 0 || Flag->GetTeam() == 1 ? Bases[Flag->GetTeam()] : nullptr;
		return O && GetViewOf(*O, OutPivot, OutLook, OutDistance);
	}

private:
	const AArenaSceneManager* GetScene() const
	{
		const AArenaPlayerController* const Player = Cast<AArenaPlayerController>(Native.Get());
		return Player ? Player->GetScene() : nullptr;
	}

	/** The filmed scene: the HUD asks the map's SceneManagers whether one runs, and has overlays of its own for the pictures. */
	void PullScene(bool bNew)
	{
		const AArenaSceneManager* const Scene = GetScene();
		FUSObject* const Hud = GetObj(PC, TEXT("myHUD"));
		if (bNew)
		{
			ViewedScene = Scene;
			PutBool(PC, TEXT("bViewingMatineeCinematic"), Scene != nullptr);
			PutBool(Hud, TEXT("bHideHUD"), Scene && Scene->HidesHud());
			if (!SceneStand)
			{
				SceneStand = Make(FUSRuntime::Get().FindClass(TEXT("Engine.SceneManager")));
			}
			if (SceneStand)
			{
				PutBool(SceneStand, TEXT("bIsRunning"), Scene != nullptr);
				FUSObject* const One[] = { SceneStand };
				USValues::PutObjects(Hud, TEXT("MySceneManagers"), One);
			}
		}
		// (HUD.PostBeginPlay looks for the map's SceneSubtitles)
		const UArenaScenes* const Scenes = Scene ? UArenaScenes::Get(Native.Get()) : nullptr;
		if (!Scenes || !Scenes->HasSubTitles())
		{
			return;
		}
		if (!SubTitleStand)
		{
			SubTitleStand = Make(FUSRuntime::Get().FindClass(TEXT("Engine.SceneSubtitles")));
			SetObj(Hud, TEXT("SubTitles"), SubTitleStand);
		}
		if (const FString& Line = Scenes->GetSubTitle(); SubTitleStand && Line != SubTitleSeen)
		{
			SubTitleSeen = Line;
			USValues::PutLine(SubTitleStand, TEXT("SubTitles"), Line);
			USValues::Put<int32>(SubTitleStand, TEXT("CurrentIndex"), Line.IsEmpty() ? INDEX_NONE : 0);
		}
	}

	/** The player's pawn, whom he looks at, and what that one carries. */
	void PullView()
	{
		const FUSEngineProps& P = USProps();
		const APawn* const Own = Native->GetPawn();
		const APawn* const Seen = Cast<APawn>(Native->GetViewTarget());
		const AArenaCharacter *const Figure = GetRider(Own), *const Other = Seen == Own ? Figure : GetRider(Seen);
		const AArenaPlayerState* const Info = Native->GetPlayerState<AArenaPlayerState>();
		const bool bAlive = Own && !(Figure == Own && Figure->IsDead());
		FUSObject* const Pawn = bAlive ? Find(Own) : nullptr;
		const AArenaPlaceView* const Place = Cast<AArenaPlaceView>(Native->GetViewTarget());
		FUSObject* const Watched = Find(Place ? Place->Of.Get() : Seen);
		SetObj(PC, TEXT("Pawn"), Pawn);
		SetObj(PC, TEXT("AcknowledgedPawn"), Pawn);
		PullScene(ViewedScene != GetScene());
		SetObj(PC, TEXT("ViewTarget"), Watched ? Watched : Pawn && !Place ? Pawn : PC);
		if (const FName Now = GetState(Own, Pawn); Now != State)
		{
			State = Now;
			USVM::PutState(PC, State);
			UE_LOG(LogOpenUT2k4, Verbose, TEXT("ArenaScriptHUD: the player is in state %s"), *State.ToString());
		}
		if (FUSObject* const Its = Find(Info))
		{
			PutBool(Its, TEXT("bWaitingPlayer"), State == TEXT("PlayerWaiting"));
		}
		const AArenaPlayerController* const Player = Cast<AArenaPlayerController>(Native.Get());
		PutBool(PC, TEXT("bBehindView"), (Player && Player->IsBehindView()) || State == TEXT("Spectating") || (Pawn && Figure != Own));
		const FVector Eye = Native->PlayerCameraManager ? Native->PlayerCameraManager->GetCameraLocation() : Native->GetFocalLocation();
		P.Location.Set<FUSVector>(PC, Watched ? P.Location.Get<FUSVector>(Watched) : USUnits::ToUE2(Eye));
		P.Rotation.Set<FUSRotator>(PC, USUnits::ToUE2(Native->GetControlRotation()));
		P.Adrenaline.Set<float>(PC, Figure && !Figure->IsDead() ? Figure->Adrenaline : Info ? Info->KeptAdrenaline : 0.f);
		if (bAlive && Figure)
		{
			PullWeapons(*Figure, Find(Figure));
		}
		if (Other && Other != Figure)
		{
			PullWeapons(*Other, Find(Other));
			P.Adrenaline.Set<float>(ControllerOfPawn(*Seen), Other->Adrenaline);
		}
		for (const AArenaCharacter* const Shown : { Figure, Other })
		{
			if (FUSObject* const O = Find(Shown))
			{
				Put<float>(O, TEXT("UDamageTime"), Shown->HasDoubleDamage() ? TimeSeconds + Shown->GetDoubleDamageRemaining() : 0.f);
			}
		}
	}
};

// ---------------------------------------------------------------------------------------------
// UArenaScriptHUD
// ---------------------------------------------------------------------------------------------

UArenaScriptHUD* UArenaScriptHUD::Get(const UObject* WorldContext)
{
	const UWorld* const World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World && !ArenaUE2World::IsUE2NetWorld(World) ? World->GetSubsystem<UArenaScriptHUD>() : nullptr;
}

bool UArenaScriptHUD::FindView(const AActor& Of, FVector& OutPivot, FRotator& OutLook, double& OutDistance) const
{
	return Scripts && Scripts->FindView(Of, OutPivot, OutLook, OutDistance);
}

UArenaScriptHUD::FResult UArenaScriptHUD::Draw(AHUD* Hud, UCanvas* Canvas, bool bShowScores)
{
	return Scripts ? Scripts->Draw(Hud, Canvas, bShowScores) : FResult();
}

void UArenaScriptHUD::ToggleSpeechMenu()
{
	if (Scripts)
	{
		Scripts->ToggleSpeechMenu();
	}
}

bool UArenaScriptHUD::IsSpeechMenuOpen() const { return Scripts && Scripts->IsSpeechMenuOpen(); }
bool UArenaScriptHUD::SpeechMenuKey(uint8 Key, bool bPressed) { return Scripts && Scripts->SpeechMenuKey(Key, bPressed); }

void UArenaScriptHUD::DrawSpeechMenu(AHUD* Hud, UCanvas* Canvas)
{
	if (Scripts)
	{
		Scripts->DrawSpeechMenu(Canvas, Hud ? Hud->PlayerOwner.Get() : nullptr);
	}
}

bool UArenaScriptHUD::DrawNodeMap(AHUD* Hud, UCanvas* Canvas, FArenaNodeMap& Map) { return Scripts && Scripts->DrawNodeMap(Hud, Canvas, Map); }
AArenaONS_PowerNode* UArenaScriptHUD::NodeOf(const void* Its) const { return Scripts ? Scripts->NodeOf(Its) : nullptr; }
bool UArenaScriptHUD::ChooseNode(EArenaNodeChoice Choice) { return Scripts && Scripts->ChooseNode(Choice); }

bool UArenaScriptHUD::Tells() const
{
	return bTried ? Scripts && !Scripts->HasFailed() : !IsOff() && !IsRunningDedicatedServer() && GetWorld()->GetAuthGameMode<AArenaGameMode>() != nullptr;
}

void UArenaScriptHUD::Call(const FString& Function, const TArray<ArenaMessages::FValue>& Values)
{
	if (Scripts)
	{
		Scripts->Call(Function, Values);
	}
	else if (Tells())
	{
		Waiting.Add({ Function, Values });
	}
}

void UArenaScriptHUD::ShowHit(const FVector& From, float Damage, const FString& DamageType)
{
	if (Scripts)
	{
		Scripts->ShowHit(From, Damage, DamageType);
	}
}

void UArenaScriptHUD::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	UWorld* const World = GetWorld();
	if (!bTried && !IsRunningDedicatedServer())
	{
		// as soon as the match and our player are there
		AArenaGameMode* const Mode = World->GetAuthGameMode<AArenaGameMode>();
		AArenaGameState* const GS = World->GetGameState<AArenaGameState>();
		APlayerController* const Player = World->GetFirstPlayerController();
		if (!Mode || !GS || !Player || !Player->IsLocalController() || !Player->PlayerState || !World->HasBegunPlay() || ArenaUE2World::IsUE2NetWorld(World))
		{
			return;
		}
		bTried = true;
		const TArray<FCall> Kept = MoveTemp(Waiting);
		if (IsOff() || !ArenaUScript::EnsureRuntime())
		{
			return;
		}
		const double Begin = FPlatformTime::Seconds();
		USProps().Resolve();
		Scripts = MakeShared<FScripts>(*Mode, *GS, *Player);
		if (Scripts->Init())
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("ArenaScriptHUD: %s, ready after %.0f ms"), *Scripts->Describe(), (FPlatformTime::Seconds() - Begin) * 1000.0);
			for (const FCall& Item : Kept)
			{
				Scripts->Call(Item.Function, Item.Values);
			}
		}
		else
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("ArenaScriptHUD: UT2004's scripts do not draw %s here, our own HUD does"), *GS->ModeId);
			Scripts.Reset();
		}
	}
	if (Scripts)
	{
		Scripts->Tick(DeltaTime);
	}
}

#else

class UArenaScriptHUD::FScripts
{
};

UArenaScriptHUD* UArenaScriptHUD::Get(const UObject*) { return nullptr; }
UArenaScriptHUD::FResult UArenaScriptHUD::Draw(AHUD*, UCanvas*, bool) { return FResult(); }
void UArenaScriptHUD::ToggleSpeechMenu() {}
bool UArenaScriptHUD::IsSpeechMenuOpen() const { return false; }
bool UArenaScriptHUD::SpeechMenuKey(uint8, bool) { return false; }
void UArenaScriptHUD::DrawSpeechMenu(AHUD*, UCanvas*) {}
bool UArenaScriptHUD::Tells() const { return false; }
bool UArenaScriptHUD::DrawNodeMap(AHUD*, UCanvas*, FArenaNodeMap&) { return false; }
AArenaONS_PowerNode* UArenaScriptHUD::NodeOf(const void*) const { return nullptr; }
bool UArenaScriptHUD::ChooseNode(EArenaNodeChoice) { return false; }
void UArenaScriptHUD::Call(const FString&, const TArray<ArenaMessages::FValue>&) {}
void UArenaScriptHUD::ShowHit(const FVector&, float, const FString&) {}
void UArenaScriptHUD::Tick(float DeltaTime) { Super::Tick(DeltaTime); }

#endif // OPENUT2K4_USCRIPT_ENABLED

bool UArenaScriptHUD::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UArenaScriptHUD::Deinitialize()
{
	Scripts.Reset();
	Super::Deinitialize();
}

TStatId UArenaScriptHUD::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UArenaScriptHUD, STATGROUP_Tickables);
}
