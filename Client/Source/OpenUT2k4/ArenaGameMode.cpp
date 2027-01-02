#include "ArenaGameMode.h"
#include "WebAdmin/ArenaWebAdmin.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "ArenaTranslocator.h"
#include "ArenaArtItems.h"
#include "ArenaAdmin.h"
#include "ArenaFallbackScan.h"
#include "ArenaArtFX.h"
#include "OpenUT2k4.h"
#include "ArenaAS_Turret.h"
#include "ArenaAssets.h"
#include "ArenaCharacter.h"
#include "ArenaPlayerState.h"
#include "ArenaGameState.h"
#include "ArenaPlayerController.h"
#include "ArenaBotController.h"
#include "ArenaHUD.h"
#include "ArenaUserSettings.h"
#include "ArenaLevelBuilder.h"
#include "ArenaMessages.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaWeaponActors.h"
#include "ArenaSPData.h"
#include "ArenaScenes.h"
#include "AudioDevice.h"
#include "ArenaContent.h"
#include "ArenaRuntimeMap.h"
#include "ArenaUserContent.h"
#include "ArenaUE2World.h"
#include "ArenaNavGraph.h"
#include "ArenaFlag.h"
#include "ArenaGameRules.h"
#include "ArenaGameSession.h"
#include "ArenaSinglePlayer.h"
#include "ArenaRules_CTF.h"
#include "ArenaWeapons.h"
#include "ScriptServer/ArenaScriptHost.h"
#include "UScript/ArenaUScript.h"
#include "Net/UE2BoxPawn.h"
#include "Net/UE2Server.h"
#include "Net/UE2ServerPlayer.h"
#include "Net/UE2ServerWorld.h"
#include "GameFramework/PlayerStart.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/GameSession.h"
#include "GameFramework/WorldSettings.h"
#include "Kismet/GameplayStatics.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "UnrealClient.h"

namespace
{
	// Bots of a game without UT2004's lists of players
	const TCHAR* BotNames[] = {
		TEXT("Vexa"), TEXT("Korrin"), TEXT("Dace"), TEXT("Mirel"), TEXT("Tavik"), TEXT("Sorn"), TEXT("Quill"), TEXT("Brannoc"),
		TEXT("Ilsa"), TEXT("Rook"), TEXT("Kestrel"), TEXT("Juno"), TEXT("Malak"), TEXT("Oryn"), TEXT("Petra"), TEXT("Zeph"),
	};

	template <typename Func>
	void ForEachArenaPC(UWorld* World, Func&& F)
	{
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(It->Get()))
			{
				F(PC);
			}
		}
	}
}

AArenaGameMode::AArenaGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	DefaultPawnClass = AArenaCharacter::StaticClass();
	PlayerControllerClass = AArenaPlayerController::StaticClass();
	// ?SpectatorOnly=1 logins (watching a UT2004 server) get this class from GameModeBase; ours keeps the HUD
	// messages and the spectator controls
	ReplaySpectatorPlayerControllerClass = AArenaPlayerController::StaticClass();
	PlayerStateClass = AArenaPlayerState::StaticClass();
	GameStateClass = AArenaGameState::StaticClass();
	HUDClass = AArenaHUD::StaticClass();
	// Host Game: server name / password / UT2004 query answers (ArenaGameSession.h)
	GameSessionClass = AArenaGameSession::StaticClass();
	bUseSeamlessTravel = false;
}

AArenaGameState* AArenaGameMode::GetArenaGameState() const
{
	return GetGameState<AArenaGameState>();
}

bool AArenaGameMode::IsPlaying() const
{
	const AArenaGameState* GS = GetArenaGameState();
	return GS && GS->IsPlaying();
}

void AArenaGameMode::CreateRules(const FString& ModeId, const FString& Options)
{
	Rules = ArenaGameRulesRegistry::CreateRules(this, ModeId);
	if (Rules)
	{
		Rules->InitRules(this, Options);
	}
	else
	{
		UE_LOG(LogOpenUT2k4, Error, TEXT("Arena: no game rules registered (mode '%s')"), *ModeId);
	}
}

FString AArenaGameMode::GetModeId() const
{
	return Rules ? Rules->GetModeId() : FString(TEXT("DM"));
}

EArenaGameType AArenaGameMode::GetGameType() const
{
	return Rules ? Rules->GetLegacyGameType() : EArenaGameType::Deathmatch;
}

bool AArenaGameMode::IsAlone(const UWorld* World)
{
	return World && World->GetNetMode() == NM_Standalone && !FUE2Server::IsRunning();
}

bool AArenaGameMode::IsTeamGame() const
{
	return Rules && Rules->IsTeamGame();
}

int32 AArenaGameMode::GetRound() const
{
	const AArenaGameState* GS = GetArenaGameState();
	return GS ? GS->Round : 1;
}

void AArenaGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);

	MatchOptions = Options;
	while (MatchOptions.StartsWith(TEXT("?")))
	{
		MatchOptions.RightChopInline(1);
	}

	// The rules come first: they provide the defaults and filter the layout.
	CreateRules(UGameplayStatics::ParseOption(Options, TEXT("Mode")), Options);
	const UArenaGameRules* InitialRules = Rules;

	LayoutId = UGameplayStatics::ParseOption(Options, TEXT("Layout"));
	const int32 DefaultBots = InitialRules ? InitialRules->GetDefaultNumBots() : 5;
	const int32 DefaultGoal = InitialRules ? InitialRules->GetDefaultGoalScore() : 25;
	const int32 DefaultTime = InitialRules ? InitialRules->GetDefaultTimeLimit() : 15;
	NumBots = FMath::Clamp(UGameplayStatics::GetIntOption(Options, TEXT("Bots"), DefaultBots), 0, 31);
	BotSkill = FMath::Clamp(UGameplayStatics::GetIntOption(Options, TEXT("Skill"), 3), 0, 7);
	GoalScore = FMath::Max(0, UGameplayStatics::GetIntOption(Options, TEXT("Goal"), DefaultGoal));
	TimeLimitMinutes = FMath::Max(0, UGameplayStatics::GetIntOption(Options, TEXT("Time"), DefaultTime));
	bInstagib = UGameplayStatics::GetIntOption(Options, TEXT("Instagib"), 0) != 0;
	PreferredHumanTeam = FMath::Clamp(UGameplayStatics::GetIntOption(Options, TEXT("Team"), 0), 0, 1);
	// DeathMatch.InitGame: ParseOption(Options, "Translocator") overrides the game type's default
	{
		const FString TransOpt = UGameplayStatics::ParseOption(Options, TEXT("Translocator"));
		bAllowTrans = TransOpt.IsEmpty() ? (InitialRules && InitialRules->GetDefaultTranslocator())
			: (TransOpt == TEXT("1") || TransOpt.Equals(TEXT("true"), ESearchCase::IgnoreCase));
		UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: translocator %s%s"), bAllowTrans ? TEXT("on") : TEXT("off"), TransOpt.IsEmpty() ? TEXT(" (game type default)") : TEXT(""));
	}

	UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: mode=%s layout=%s bots=%d skill=%d goal=%d time=%d instagib=%d"),
		*GetModeId(), *LayoutId, NumBots, BotSkill, GoalScore, TimeLimitMinutes, bInstagib ? 1 : 0);

	// UnrealScript mutators (?Mutator=Package.Class,...): the script world exists before pickups are placed.
	ArenaUScriptHooks::InitGame(this, Options);

	// The level is either a cooked map (/Game/Imported/Maps/<Map>, geometry and lighting already in it) or the
	// base level /Game/Maps/Arena, into which the map selected by ?Layout= is built from the content cache.
	const FString LevelPackage = UWorld::RemovePIEPrefix(GetWorld()->GetOutermost()->GetName());
	const FString LevelShortName = FPackageName::GetShortName(LevelPackage);
	const bool bBaseLevel = LevelPackage == AArenaLevelBuilder::GetBaseLevel();

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	LevelBuilder = GetWorld()->SpawnActor<AArenaLevelBuilder>(AArenaLevelBuilder::StaticClass(), FTransform::Identity, Params);
	if (LevelBuilder)
	{
		FString PlayMap;
		bool bGeometry = false;
		if (!bBaseLevel)
		{
			PlayMap = AArenaLevelBuilder::HasImportedData(LevelShortName) ? LevelShortName : FString();
			bGeometry = !PlayMap.IsEmpty();
		}
		else
		{
			// The requested map if this mode can be played on it, else the mode's default map, else any map that fits.
			const FString Requested = LayoutId;
			// a UT2004 server's map is always the server's map (its game state drives the world), whatever our mode
			// rules would pick for it
			const bool bServerMap = UGameplayStatics::HasOption(Options, TEXT("UE2Net"));
			LayoutId = AArenaLevelBuilder::ChooseLayout(Requested, Rules ? Rules->GetDefaultLayout() : FString(),
				[this, bServerMap](const FArenaLayoutInfo& Info) { return bServerMap || !Rules || Rules->SupportsLayout(Info); });
			if (!Requested.IsEmpty() && LayoutId != Requested)
			{
				// a bare map name ("DM-Rankin") naming the imported layout is the normal way to ask for a map
				if (AArenaLevelBuilder::GetMapNameFromLayoutId(LayoutId).Equals(Requested, ESearchCase::IgnoreCase))
				{
					UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: using imported map %s"), *Requested);
				}
				else
				{
					UE_LOG(LogOpenUT2k4, Warning, TEXT("Arena: layout '%s' not available for %s, using '%s'"), *Requested, *GetModeId(), *LayoutId);
				}
			}
			PlayMap = AArenaLevelBuilder::GetMapNameFromLayoutId(LayoutId);
			if (PlayMap.IsEmpty())
			{
				UE_LOG(LogOpenUT2k4, Error, TEXT("Arena: no UT2004 maps available (convert a UT2004 install first), returning to the menu"));
				PendingTravelLevel = TEXT("/Game/Maps/MainMenu");
				PendingTravelOptions = TEXT("game=Menu");
			}
			else if (ArenaContent::UseRuntimeContent())
			{
				ArenaUserContent::UpdateMapNow(PlayMap);
				bGeometry = ArenaRuntimeMap::BuildWorld(GetWorld(), PlayMap);
				if (!bGeometry)
				{
					UE_LOG(LogOpenUT2k4, Error, TEXT("Arena: map %s could not be built from the content cache, returning to the menu"), *PlayMap);
					PendingTravelLevel = TEXT("/Game/Maps/MainMenu");
					PendingTravelOptions = TEXT("game=Menu");
				}
			}
			else
			{
				// Cooked imports: the map is its own level.
				PendingTravelLevel = AArenaLevelBuilder::GetLevelForLayout(LayoutId);
				PendingTravelOptions = MatchOptions;
				if (PendingTravelLevel == AArenaLevelBuilder::GetBaseLevel())
				{
					PendingTravelLevel = TEXT("/Game/Maps/MainMenu");
					PendingTravelOptions = TEXT("game=Menu");
				}
				UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: %s is a cooked map level, travelling to %s"), *LayoutId, *PendingTravelLevel);
			}
		}
		if (bGeometry && !LevelBuilder->BuildImported(PlayMap, IsTeamGame()))
		{
			UE_LOG(LogOpenUT2k4, Error, TEXT("Arena: map %s could not be set up (marker json missing or no player starts)"), *PlayMap);
		}
		if (!LevelBuilder->GetBuiltLayoutId().IsEmpty())
		{
			LayoutId = LevelBuilder->GetBuiltLayoutId();
		}
		if (AWorldSettings* WS = GetWorld()->GetWorldSettings())
		{
			WS->KillZ = LevelBuilder->GetKillZ();
			WS->bEnableWorldBoundsChecks = true;
		}
	}

	// Let the rules place their actors; fall back (e.g. CTF without flag bases -> TDM) when the level can't host the mode.
	if (!PendingTravelLevel.IsEmpty())
	{
		return;
	}
	if (Rules && !Rules->OnLevelBuilt(LevelBuilder))
	{
		const FString Fallback = Rules->GetFallbackModeId();
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Arena: mode %s cannot be played on %s, using %s"), *GetModeId(), *LayoutId, *Fallback);
		CreateRules(Fallback, Options);
		if (Rules)
		{
			Rules->OnLevelBuilt(LevelBuilder);
		}
	}
	// the map's script actors (map UScript, UScript/UScriptBridge.h) run as the authority: not in a UT2004 server's
	// world, where the server runs them and our script mirror (Net/UE2NetScriptHUD.h) shows its simulated copies
	if (!ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		ArenaUScriptHooks::LevelBuilt(this);
	}
}

void AArenaGameMode::InitGameState()
{
	Super::InitGameState();
	if (AWorldSettings* const Settings = GetWorldSettings(); Settings && !GetWorld()->URL.HasOption(TEXT("UE2Net")))
	{
		// UT2004's games run a little faster than the clock on the wall (GameInfo.SetGameSpeed: Level.TimeDilation)
		Settings->SetTimeDilation(GameSpeed);
		Settings->MaxUndilatedFrameTime = 0.4f / GameSpeed; // (a frame, however long, counts as 0.4 of its seconds at most)
	}
	if (AArenaGameState* GS = GetArenaGameState())
	{
		GS->GameType = GetGameType();
		GS->ModeId = GetModeId();
		GS->ModeName = Rules ? Rules->GetModeName() : FString(TEXT("Deathmatch"));
		GS->bTeamGame = IsTeamGame();
		if (GS->bTeamGame)
		{
			ArenaArtItems::PickTeamSymbols(TEXT("?") + MatchOptions, GS->TeamSymbols);
			UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: team symbols red %s, blue %s"), *GS->TeamSymbols[0], *GS->TeamSymbols[1]);
		}
		GS->Round = 1;
		GS->bSidesSwapped = false;
		GS->bInstagib = bInstagib;
		GS->bAllowTrans = bAllowTrans && !bInstagib;
		GS->GoalScore = GoalScore;
		GS->TimeLimit = TimeLimitMinutes * 60;
		GS->RemainingTime = GS->TimeLimit;
		GS->Phase = EArenaMatchPhase::Countdown;
		// (?QuickStart=true: DeathMatch.InitGame)
		GS->CountdownRemaining = UGameplayStatics::ParseOption(TEXT("?") + MatchOptions, TEXT("QuickStart")).ToBool() ? 0 : 3;
		GS->LayoutName = LayoutId;
		for (const FArenaLayoutInfo& Info : AArenaLevelBuilder::GetLayouts())
		{
			if (Info.Id == LayoutId)
			{
				GS->LayoutName = Info.DisplayName;
			}
		}
		if (Rules)
		{
			Rules->InitGameState(GS);
			const FString Options = TEXT("?") + MatchOptions;
			bForceRespawn = UGameplayStatics::HasOption(Options, TEXT("ForceRespawn")) ? UGameplayStatics::GetIntOption(Options, TEXT("ForceRespawn"), 0) != 0 : Rules->ForcesRespawn();
		}
	}
}

void AArenaGameMode::AddBots()
{
	for (int32 i = 0; i < NumBots; ++i)
	{
		AddBot(i);
	}
}

void AArenaGameMode::StartIntro()
{
	// ASGameInfo.Login
	UArenaEventSubsystem* const Events = UArenaEventSubsystem::Get(this);
	if (!Events || GetModeId() != TEXT("AS") || GetWorld()->GetNetMode() != NM_Standalone || ArenaUE2World::IsUE2NetWorld(GetWorld())
		|| UGameplayStatics::ParseOption(TEXT("?") + MatchOptions, TEXT("QuickStart")).ToBool())
	{
		return;
	}
	static const FName Film(TEXT("IntroScene"));
	for (AActor* const It : Events->GetTaggedActors(Film))
	{
		const AArenaSceneManager* const Scene = Cast<AArenaSceneManager>(It);
		bIntro |= Scene && Scene->CanRun();
	}
	if (bIntro)
	{
		Events->TriggerEvent(Film, this, nullptr);
		Events->TriggerEvent(TEXT("StartRound"), this, nullptr); // (SPIntroCinematic.BeginState)
	}
}

void AArenaGameMode::TickIntro()
{
	if (bFilmOver)
	{
		return; // (the match's server takes its time)
	}
	const UArenaScenes* const Scenes = UArenaScenes::Get(this);
	if (Scenes && Scenes->GetShown())
	{
		return;
	}
	UArenaEventSubsystem* const Events = UArenaEventSubsystem::Get(this);
	for (AActor* const It : Events->GetTaggedActors(TEXT("IntroScene")))
	{
		if (const AArenaSceneManager* const Scene = Cast<AArenaSceneManager>(It); Scene && Scene->IsRunning())
		{
			return; // (it is about to begin)
		}
	}
	if (UGameplayStatics::HasOption(TEXT("?") + MatchOptions, TEXT("FilmFirst")))
	{
		// (the match itself is another program's: ArenaScriptHost::ShowFilm)
		bFilmOver = true;
		UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: the opening film is over, now for the match"));
		ArenaScriptHost::FilmOver();
		return;
	}
	bIntro = false;
	if (UArenaScenes* const All = UArenaScenes::Get(this))
	{
		All->ResetSubTitles();
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: the opening film is over"));
	if (Rules)
	{
		Rules->OnRoundReset(1);
	}
	AddBots();
}

void AArenaGameMode::SkipIntro()
{
	const UArenaScenes* const Scenes = UArenaScenes::Get(this);
	if (AArenaSceneManager* const Scene = bIntro && Scenes ? Scenes->GetShown() : nullptr)
	{
		if (FAudioDevice* const Device = GetWorld()->GetAudioDeviceRaw())
		{
			Device->StopAllSounds(true);
		}
		Scene->Abort();
	}
}

void AArenaGameMode::StartPlay()
{
	Super::StartPlay();

	if (!PendingTravelLevel.IsEmpty())
	{
		// InitGame found no map to play here: leave on the next tick, without a match.
		GetWorldTimerManager().SetTimerForNextTick([this]()
		{
			UGameplayStatics::OpenLevel(this, FName(*PendingTravelLevel), true, PendingTravelOptions);
		});
		return;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	// the nav graph is for bots and the rules' bot helpers. A UT2004 server's world has neither (seconds on large
	// maps): only test runs whose play script walks routes (Net/UE2NetPlay.h route= / goto=) or -UE2NetNavGraph build it
	const bool bFilmFirst = UGameplayStatics::HasOption(TEXT("?") + MatchOptions, TEXT("FilmFirst"));
	bool bWantNavGraph = !bFilmFirst;
	if (ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		FString PlayScript;
		FParse::Value(FCommandLine::Get(), TEXT("UE2NetPlayScript="), PlayScript, false);
		bWantNavGraph = FParse::Param(FCommandLine::Get(), TEXT("UE2NetNavGraph")) || PlayScript.Contains(TEXT("route=")) || PlayScript.Contains(TEXT("goto="));
		UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: UT2004 server world, nav graph %s"), bWantNavGraph ? TEXT("built for the play script") : TEXT("not built"));
	}
	NavGraph = bWantNavGraph ? GetWorld()->SpawnActor<AArenaNavGraph>(AArenaNavGraph::StaticClass(), FTransform::Identity, Params) : nullptr;
	if (NavGraph && LevelBuilder)
	{
		TArray<FVector> NavHints;
		if (Rules)
		{
			Rules->GetNavHints(NavHints);
		}
		const double StartTime = FPlatformTime::Seconds();
		NavGraph->Build(LevelBuilder->GetArenaBounds(), LevelBuilder, NavHints);
		UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: nav graph built in %.2f s (%d nodes)"), FPlatformTime::Seconds() - StartTime, NavGraph->NumNodes());
#if !UE_BUILD_SHIPPING
		if (FParse::Param(FCommandLine::Get(), TEXT("NavPadTest")))
		{
			NavGraph->RunPadPathTest();
		}
#endif
	}
#if !UE_BUILD_SHIPPING
	if (LevelBuilder && FParse::Param(FCommandLine::Get(), TEXT("ValidateAnchors")))
	{
		LevelBuilder->ValidateAnchors();
	}
#endif

	StartIntro();
	if (bFilmFirst && !bIntro)
	{
		bIntro = bFilmOver = true; // (this map has none)
		ArenaScriptHost::FilmOver();
	}
	if (!bIntro)
	{
		AddBots();
	}

	PhaseTimer = 0.f;
	SecondAccum = 0.f;
	// the 3-2-1 start messages and their beeps are shown by every player controller from the replicated countdown
	// (AArenaPlayerController::UpdateStartupMessages, UT2004 StartupMessage)

	if (Rules)
	{
		Rules->OnStartPlay();
	}
}

void AArenaGameMode::PostLogin(APlayerController* NewPlayer)
{
	if (AArenaPlayerState* PS = NewPlayer ? NewPlayer->GetPlayerState<AArenaPlayerState>() : nullptr)
	{
		const FString Name = UArenaUserSettings::Get()->PlayerName;
		PS->VoiceName = NewPlayer->IsLocalController() ? UArenaUserSettings::Get()->VoiceType : FString();
		ChangeName(NewPlayer, Name.IsEmpty() ? TEXT("Player") : Name, false);
		// (UnrealPawn.PostNetBeginPlay: the players that a map has placed are counted in a team before anybody logs in. Measured in the
		// tutorials: beside one of them the player is red, beside two or four of them blue)
		const UArenaScenes* const Scenes = UArenaScenes::Get(this);
		const bool bBeside = Scenes && Scenes->GetNumPlaced() > 1 && !UGameplayStatics::HasOption(MatchOptions, TEXT("Team"));
		if (!PS->IsOnlyASpectator())
		{
			BalanceTeam(PS, bBeside ? 1 : PreferredHumanTeam);
		}
	}
	Super::PostLogin(NewPlayer);
	if (Rules && NewPlayer && !(NewPlayer->PlayerState && NewPlayer->PlayerState->IsOnlyASpectator()))
	{
		Rules->OnPlayerJoined(NewPlayer);
	}
}

bool AArenaGameMode::SetWatching(AArenaPlayerController& Player, bool bWatches)
{
	AArenaPlayerState* const PS = Player.GetPlayerState<AArenaPlayerState>();
	const AArenaGameState* const GS = GetArenaGameState();
	const FString Messages = TEXT("Engine.GameMessage");
	const bool bLives = GetModeId() == TEXT("LMS") || FCString::Atoi(*ArenaMessages::GetGameValue(GetWorld(), TEXT("MaxLives"))) > 0;
	if (!PS || !GS || GS->Phase != EArenaMatchPhase::Playing || PS->IsOnlyASpectator() == bWatches || (!bWatches && bLives))
	{
		ArenaMessages::Send(GetWorld(), *Messages, bWatches ? 12 : 13, nullptr, nullptr, ArenaMessages::FValue(), ArenaMessages::FTo::One(&Player));
		return false;
	}
	if (bWatches)
	{
		// PlayerController.BecomeSpectator: the pawn dies, and be it the vehicle that he drives
		if (AArenaONS_Vehicle* const Driven = Cast<AArenaONS_Vehicle>(Player.GetPawn()))
		{
			Driven->Explode(&Player, FString());
		}
		else if (AArenaONS_Vehicle* const Ridden = ArenaONS::GetControlledVehicle(&Player))
		{
			Ridden->LeaveSeat(ArenaONS::GetControlledSeat(&Player), true);
		}
		if (AArenaCharacter* const Body = Cast<AArenaCharacter>(Player.GetPawn()); Body && !Body->IsDead())
		{
			Body->Suicide(TEXT("Engine.DamageType"));
		}
		if (Rules)
		{
			Rules->OnPlayerLeft(&Player);
		}
		CancelRespawn(&Player);
	}
	PS->SetIsSpectator(bWatches);
	PS->SetIsOnlyASpectator(bWatches);
	PS->Reset();
	PS->KeptAdrenaline = 0.f;
	if (bWatches)
	{
		SetPlayerTeam(&Player, -1);
		if (Player.GetPawn())
		{
			Player.UnPossess();
		}
		Player.LookFreely();
		ArenaMessages::Send(GetWorld(), *Messages, 14, PS);
		return true;
	}
	Player.ChangeState(NAME_Playing);
	ArenaMessages::Send(GetWorld(), *Messages, 1, PS);
	if (GS->IsTeamGame())
	{
		BalanceTeam(PS, PreferredHumanTeam);
		ArenaMessages::Send(GetWorld(), *Messages, 3, PS, nullptr, ArenaMessages::FValue::Team(PS->Team));
	}
	if (Rules)
	{
		Rules->OnPlayerJoined(&Player);
	}
	RestartPlayer(&Player);
	return true;
}

FString AArenaGameMode::InitNewPlayer(APlayerController* NewPlayerController, const FUniqueNetIdRepl& UniqueId, const FString& Options, const FString& Portal)
{
	const FString Result = Super::InitNewPlayer(NewPlayerController, UniqueId, Options, Portal);
	if (AArenaPlayerState* PS = NewPlayerController ? NewPlayerController->GetPlayerState<AArenaPlayerState>() : nullptr)
	{
		// ?Character= (UT2004 login option; remote players send theirs), else the local player's Settings > Player choice
		FString Character = UGameplayStatics::ParseOption(Options, TEXT("Character"));
		if (Character.IsEmpty() && NewPlayerController->IsLocalController())
		{
			Character = UArenaUserSettings::Get()->PlayerCharacter;
		}
		PS->CharacterName = Character.Left(64);
	}
	return Result;
}

void AArenaGameMode::Logout(AController* Exiting)
{
	if (Rules)
	{
		Rules->OnPlayerLeft(Exiting);
	}
	RespawnTimes.Remove(Exiting);
	Bots.Remove(Exiting);
	Super::Logout(Exiting);
}

void AArenaGameMode::BalanceTeam(AArenaPlayerState* PS, int32 PreferredTeam)
{
	if (!PS)
	{
		return;
	}
	PS->SetTeam(Rules ? Rules->ChooseTeam(PS, PreferredTeam) : ArenaTeam::None);
}

void AArenaGameMode::SetPlayerTeam(AController* Controller, int32 Team)
{
	AArenaPlayerState* PS = Controller ? Controller->GetPlayerState<AArenaPlayerState>() : nullptr;
	if (!PS)
	{
		return;
	}
	PS->SetTeam((Team == 0 || Team == 1) ? Team : ArenaTeam::None);
	if (AArenaCharacter* C = Cast<AArenaCharacter>(Controller->GetPawn()))
	{
		C->UpdateTeamColors();
	}
}

int32 AArenaGameMode::GetTeamSide(int32 Team) const
{
	const AArenaGameState* GS = GetArenaGameState();
	if ((Team == 0 || Team == 1) && GS && GS->bSidesSwapped)
	{
		return 1 - Team;
	}
	return Team;
}

void AArenaGameMode::SetMatchOption(const TCHAR* Key, const FString& Value)
{
	TArray<FString> Parts;
	MatchOptions.ParseIntoArray(Parts, TEXT("?"));
	const FString Start = FString(Key) + TEXT("=");
	Parts.RemoveAll([&Start](const FString& Part) { return Part.StartsWith(Start, ESearchCase::IgnoreCase); });
	if (!Value.IsEmpty())
	{
		Parts.Add(Start + Value);
	}
	MatchOptions = FString::Join(Parts, TEXT("?"));
}

FString AArenaGameMode::ChooseBotName()
{
	const TArray<ArenaSP::FPlayerRecord>& Records = ArenaSP::Get().Players;
	if (Records.Num() == 0)
	{
		const int32 Index = BotRoster.Num(), Num = UE_ARRAY_COUNT(BotNames);
		return Index < Num ? FString(BotNames[Index]) : FString::Printf(TEXT("%s%d"), BotNames[Index % Num], Index / Num + 1);
	}
	int32 Max = 0, Total = 0, First = 0;
	for (const ArenaSP::FPlayerRecord& One : Records)
	{
		Max += One.BotUse;
	}
	const int32 Rand = FMath::RandHelper(Max);
	for (; First < Records.Num() - 1; ++First)
	{
		Total += Records[First].BotUse;
		if (Total >= Rand)
		{
			break;
		}
	}
	for (int32 i = 0; i < Records.Num(); ++i)
	{
		const ArenaSP::FPlayerRecord& One = Records[(First + i) % Records.Num()];
		const bool bAvailable = One.Menu.IsEmpty() || One.Menu.Equals(TEXT("DUP"), ESearchCase::IgnoreCase) || One.Menu.Equals(TEXT("SP"), ESearchCase::IgnoreCase) || One.Menu.Equals(TEXT("UNLOCK"), ESearchCase::IgnoreCase);
		if (bAvailable && (i == 0 || One.BotUse > 0) && !BotRoster.Contains(One.DefaultName))
		{
			return One.DefaultName;
		}
	}
	return TEXT("Jakob");
}

bool AArenaGameMode::RemoveBot(AController& Bot)
{
	if (!Bots.Contains(&Bot))
	{
		return false;
	}
	RemovePawn(&Bot);
	Logout(&Bot);
	Bot.Destroy();
	return true;
}

AArenaBotController* AArenaGameMode::AddBot(int32 Index, int32 PreferredTeam, const FString& Character)
{
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AArenaBotController* Bot = GetWorld()->SpawnActor<AArenaBotController>(AArenaBotController::StaticClass(), FTransform::Identity, Params);
	if (!Bot)
	{
		return nullptr;
	}
	if (!Bot->PlayerState)
	{
		Bot->InitPlayerState();
	}

	const float Skill = FMath::Clamp(BotSkill + FMath::FRandRange(-0.5f, 0.5f), 0.f, 7.f);
	Bot->SetSkill(Skill);

	if (AArenaPlayerState* PS = Bot->GetPlayerState<AArenaPlayerState>())
	{
		// Bots are not registered with the session, so give them a unique player id like humans get
		// (the bot uses it for its random seed and its defender role).
		if (GameSession)
		{
			PS->SetPlayerId(GameSession->GetNextPlayerID());
		}
		PS->SetIsABot(true);
		PS->BotSkill = Skill;
		FString Name = Character;
		// named rosters (single player ladders, ArenaSinglePlayer.cpp): ?BotNames=A,B,C?BotTeams=1,0,0 (-1 = no team)
		{
			TArray<FString> Names, Teams;
			UGameplayStatics::ParseOption(TEXT("?") + MatchOptions, TEXT("BotNames")).ParseIntoArray(Names, TEXT(","));
			UGameplayStatics::ParseOption(TEXT("?") + MatchOptions, TEXT("BotTeams")).ParseIntoArray(Teams, TEXT(","));
			if (Name.IsEmpty() && Names.IsValidIndex(Index))
			{
				Name = Names[Index];
			}
			if (Teams.IsValidIndex(Index) && PreferredTeam < 0 && FCString::Atoi(*Teams[Index]) >= 0)
			{
				PreferredTeam = FCString::Atoi(*Teams[Index]);
			}
		}
		// (RosterEntry.InitBot)
		Name = Name.IsEmpty() ? ChooseBotName() : Name;
		BotRoster.Add(Name);
		PS->SetPlayerName(Name);
		if (const ArenaSP::FPlayerRecord* const Record = ArenaSP::FindPlayer(Name))
		{
			PS->CharacterName = Record->DefaultName;
			Bot->TakeAfter(*Record);
		}
		// Human team is filled first so bots balance around the player
		BalanceTeam(PS, PreferredTeam);
	}

	Bots.Add(Bot);
	RestartPlayer(Bot);
	if (Rules)
	{
		Rules->OnPlayerJoined(Bot);
	}
	if (bMatchStarted)
	{
		TellJoined(Bot);
	}
	return Bot;
}

void AArenaGameMode::GetDefaultInventory(AController* Controller, TArray<TSubclassOf<AArenaWeapon>>& OutWeapons) const
{
	if (bInstagib)
	{
		OutWeapons.Add(AWeap_InstaRifle::StaticClass());
	}
	else
	{
		OutWeapons.Add(AWeap_Gauntlet::StaticClass());
		OutWeapons.Add(AWeap_Carbine::StaticClass());
	}
	// DeathMatch.AddGameSpecificInventory: CreateInventory("XWeapons.TransLauncher") when AllowTransloc(); MutInstaGib
	// (bAllowTranslocator off by default) removes it in instagib
	if (bAllowTrans && !bInstagib)
	{
		OutWeapons.Add(AWeap_Translocator::StaticClass());
	}
	if (Rules)
	{
		Rules->ModifyDefaultInventory(Controller, OutWeapons);
	}
	ArenaUScriptHooks::ModifyDefaultInventory(Controller, OutWeapons);
}

UClass* AArenaGameMode::GetDefaultPawnClassForController_Implementation(AController* InController)
{
	if (Rules)
	{
		if (UClass* Class = Rules->GetPawnClass(InController))
		{
			return Class;
		}
	}
	return InController && InController->IsA<AUE2RemoteController>() ? AUE2ServerPawn::StaticClass() : Super::GetDefaultPawnClassForController_Implementation(InController);
}

AActor* AArenaGameMode::ChoosePlayerStart_Implementation(AController* Player)
{
	TArray<APlayerStart*> Candidates;
	if (LevelBuilder)
	{
		for (APlayerStart* Start : LevelBuilder->GetPlayerStarts())
		{
			if (Start)
			{
				Candidates.Add(Start);
			}
		}
	}
	if (Candidates.Num() == 0)
	{
		for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
		{
			Candidates.Add(*It);
		}
	}

	AActor* Best = Rules ? Rules->ChoosePlayerStart(Player, Candidates) : nullptr;
	return Best ? Best : Super::ChoosePlayerStart_Implementation(Player);
}

void AArenaGameMode::RestartPlayer(AController* NewPlayer)
{
	if (!NewPlayer)
	{
		return;
	}
	// a script game (?UE2Script=, ScriptServer/) has pawns of its own; this level only holds its walls
	if (UGameplayStatics::HasOption(OptionsString, TEXT("UE2Script")))
	{
		return;
	}
	// spectator-only players (?SpectatorOnly=1, e.g. watching a UT2004 server's map) never get a pawn
	if (NewPlayer->PlayerState && NewPlayer->PlayerState->IsOnlyASpectator())
	{
		return;
	}
	const AArenaGameState* GS = GetArenaGameState();
	if (GS && GS->Phase == EArenaMatchPhase::Ended)
	{
		return;
	}
	if (Rules && !Rules->CanRespawn(NewPlayer))
	{
		RespawnTimes.Remove(NewPlayer);
		return;
	}
	RespawnTimes.Remove(NewPlayer);
	Super::RestartPlayer(NewPlayer);
	if (AArenaCharacter* C = Cast<AArenaCharacter>(NewPlayer->GetPawn()))
	{
		C->UpdateTeamColors();
		if (AArenaPlayerState* const Info = NewPlayer->GetPlayerState<AArenaPlayerState>())
		{
			C->Adrenaline = Info->KeptAdrenaline;
			Info->KeptAdrenaline = 0.f;
		}
		if (Rules)
		{
			Rules->OnPawnSpawned(C);
		}
		ArenaUScriptHooks::PawnSpawned(C);
		if (const UArenaScenes* const Scenes = UArenaScenes::Get(this))
		{
			Scenes->PlayerStarted(*C, NewPlayer->StartSpot.Get());
		}
	}
}

void AArenaGameMode::RequestRespawn(AController* Controller)
{
	// a living pawn, or one that is not a character (a vehicle, a guided warhead), is not waiting to respawn
	const AArenaCharacter* CurrentChar = Controller ? Cast<AArenaCharacter>(Controller->GetPawn()) : nullptr;
	if (!Controller || (Controller->GetPawn() && (!CurrentChar || !CurrentChar->IsDead())))
	{
		return;
	}
	const AArenaGameState* GS = GetArenaGameState();
	if (GS && (GS->Phase == EArenaMatchPhase::Ended || GS->Phase == EArenaMatchPhase::RoundOver))
	{
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();
	const float* When = RespawnTimes.Find(Controller);
	if (AArenaPlayerController* const Player = Cast<AArenaPlayerController>(Controller); Player && Rules && !Rules->CanRespawn(Player))
	{
		Rules->WatchNext(*Player);
	}
	else if (!When || Now >= *When)
	{
		RestartPlayer(Controller);
	}
}

void AArenaGameMode::ScheduleRespawn(AController* Controller, float DelaySeconds)
{
	if (!Controller)
	{
		return;
	}
	RespawnTimes.Add(Controller, GetWorld()->GetTimeSeconds() + DelaySeconds);
}

void AArenaGameMode::CancelRespawn(AController* Controller)
{
	RespawnTimes.Remove(Controller);
}

void AArenaGameMode::RemovePawn(AController* Controller)
{
	APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	// what he sits in, or guides, is not himself
	if (AArenaONS_Vehicle* const Vehicle = ArenaONS::GetControlledVehicle(Controller))
	{
		Pawn = Vehicle->LeaveSeat(ArenaONS::GetControlledSeat(Controller), true);
	}
	else if (AArenaAS_Turret* const Turret = Cast<AArenaAS_Turret>(Pawn))
	{
		Pawn = Turret->LeaveTurret(true);
	}
	else if (AArenaGuidedWarhead* const Warhead = Cast<AArenaGuidedWarhead>(Pawn))
	{
		Pawn = Warhead->GetOldPawn();
		Warhead->Destroy();
	}
	if (!Pawn)
	{
		return;
	}
	if (AArenaCharacter* C = Cast<AArenaCharacter>(Pawn))
	{
		C->StopFire(0);
		C->StopFire(1);
	}
	Controller->UnPossess();
	Pawn->Destroy();
}

bool AArenaGameMode::AreOnSameTeam(const AController* A, const AController* B) const
{
	return Rules ? Rules->AreOnSameTeam(A, B) : false;
}

float AArenaGameMode::ModifyDamage(float Damage, AController* InstigatorController, AArenaCharacter* Victim) const
{
	const float Final = Rules ? Rules->ModifyDamage(Damage, InstigatorController, Victim) : Damage;
	return Final > 0.f ? ArenaUScriptHooks::ModifyDamage(Final, InstigatorController, Victim) : Final;
}

bool AArenaGameMode::PlayerUse(AController* Controller)
{
	return Rules && Controller && Rules->OnPlayerUse(Controller);
}

// ---------------------------------------------------------------------------
// Kills and scoring
// ---------------------------------------------------------------------------

void AArenaGameMode::Killed(AController* Killer, AController* Victim, AArenaCharacter* VictimPawn, const FString& WeaponName, bool bHeadshot)
{
	if (ArenaUE2World::IsUE2NetWorld(GetWorld()))
	{
		// a UT2004 server's world: kills, scores, kill lines and respawns are the server's (Net/UE2NetWorld.h)
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Kill: local kill of %s ignored (UT2004 server world)"), VictimPawn ? *VictimPawn->GetName() : TEXT("?"));
		return;
	}
	AArenaPlayerState* VictimPS = Victim ? Victim->GetPlayerState<AArenaPlayerState>() : (VictimPawn ? VictimPawn->GetPlayerState<AArenaPlayerState>() : nullptr);
	AArenaPlayerState* KillerPS = Killer ? Killer->GetPlayerState<AArenaPlayerState>() : nullptr;
	const bool bSuicide = !Killer || Killer == Victim;

	if (IsPlaying())
	{
		CountKill(Killer, Victim, VictimPawn);
	}
	if (VictimPS && !VictimPS->IsInactive())
	{
		// GameInfo.BroadcastDeathMessage. The class' own code tells the killer and the victim, and speaks of multi kills
		FString Class = ArenaMessages::GetGameValue(GetWorld(), TEXT("DeathMessageClass"));
		ArenaMessages::Send(GetWorld(), Class.IsEmpty() ? TEXT("XGame.xDeathMessage") : *Class, bSuicide ? 1 : 0, bSuicide ? nullptr : AArenaPlayerState::OfPlayer(Killer), VictimPS,
			ArenaMessages::FValue::Asset(VictimPawn ? VictimPawn->LastDamageType : FString()));
	}
	if (IsPlaying())
	{
		if (!Rules || !Rules->ScoreKill(Killer, Victim, bHeadshot))
		{
			ScoreKillDefault(Killer, Victim, bHeadshot);
		}
	}
	// Automatic turrets have no player state: UT2004 names the turret as the killer in its damage type's DeathString
	FString TurretName;
	const FString TurretText = (!bSuicide && !KillerPS)
		? AArenaAS_TurretController::KillText(Killer, VictimPS ? VictimPS->GetPlayerName() : FString(TEXT("Someone")), TurretName) : FString();
	UE_LOG(LogOpenUT2k4, Log, TEXT("Kill: %s -> %s [%s]%s"), bSuicide ? TEXT("(self)") : (KillerPS ? *KillerPS->GetPlayerName() : (TurretName.IsEmpty() ? TEXT("?") : *TurretName)),
		VictimPS ? *VictimPS->GetPlayerName() : TEXT("?"), *WeaponName, bHeadshot ? TEXT(" headshot") : TEXT(""));
	if (!TurretText.IsEmpty())
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("Kill message: %s"), *TurretText);
	}

	ForEachArenaPC(GetWorld(), [&](AArenaPlayerController* PC)
	{
		if (!TurretText.IsEmpty())
		{
			PC->AddNamedKillMessage(TurretName, VictimPS, WeaponName, TurretText);
		}
		else
		{
			PC->AddKillMessage(bSuicide ? nullptr : KillerPS, VictimPS, WeaponName, bHeadshot);
		}
	});

	if (AArenaPlayerController* VictimPC = Cast<AArenaPlayerController>(Victim))
	{
		VictimPC->NotifyDied(bSuicide ? nullptr : KillerPS, WeaponName);
	}
	if (AArenaBotController* VictimBot = Cast<AArenaBotController>(Victim))
	{
		VictimBot->NotifyPawnDied();
	}

	if (Rules)
	{
		Rules->OnKilled(Killer, Victim, VictimPawn, WeaponName, bHeadshot);
	}
	ArenaUScriptHooks::Killed(Killer, Victim, VictimPawn);
	UE2ServerHooks::Died(VictimPawn);

	if (Victim && (!Rules || Rules->CanRespawn(Victim)))
	{
		ScheduleRespawn(Victim, Rules ? Rules->GetRespawnDelay(Victim) : 1.f);
	}

	CheckEndConditions();
}

void AArenaGameMode::CountKill(AController* Killer, AController* Victim, const AArenaCharacter* VictimPawn)
{
	AArenaPlayerState* const VictimPS = AArenaPlayerState::OfPlayer(Victim);
	AArenaPlayerState* const KillerPS = AArenaPlayerState::OfPlayer(Killer);
	const UWorld* const World = GetWorld();
	const bool bSuicide = Killer && Killer == Victim;
	const bool bTeams = IsTeamGame() || (!bSuicide && Killer && Victim && AreOnSameTeam(Killer, Victim));
	const bool bEnemyKill = !bTeams || (KillerPS && VictimPS && !bSuicide && KillerPS->Team != VictimPS->Team);
	const auto Award = [](const AController* To, float Amount) { AArenaCharacter::AwardAdrenaline(To, Amount); };
	const auto TellSpree = [this, World](int32 Switch, const APlayerState* First, const APlayerState* Second)
	{
		ArenaMessages::Send(World, TEXT("UnrealGame.KillingSpreeMessage"), Switch, First, Second);
		PlayOwnSound(TEXT("S_Spree"));
	};

	if (VictimPS)
	{
		if (VictimPS->Spree > 4)
		{
			if (bEnemyKill)
			{
				Award(Killer, 10.f);
			}
			// (EndSpree: 1 is one's own end of it)
			const bool bAlone = !KillerPS || bSuicide;
			TellSpree(bAlone ? 1 : 0, bAlone ? nullptr : VictimPS, bAlone ? VictimPS : KillerPS);
		}
		VictimPS->Spree = 0;
	}
	if (!KillerPS || !VictimPS)
	{
		return;
	}
	if (!KillerPS->IsABot())
	{
		// UnrealPlayer.LogMultiKills
		const float Now = World->GetTimeSeconds();
		const bool bAnother = bEnemyKill && Now - KillerPS->LastKillTime < 4.f;
		KillerPS->MultiKillCount = bAnother ? KillerPS->MultiKillCount + 1 : 1;
		if (bAnother)
		{
			++KillerPS->NumMultiKills;
			Award(Killer, 10.f);
		}
		if (bEnemyKill)
		{
			KillerPS->LastKillTime = Now;
		}
	}
	if (bEnemyKill && VictimPawn)
	{
		PraiseKill(*Killer, *KillerPS, *VictimPawn, bSuicide);
		if (!bSuicide && VictimPawn->bDiedCarrying)
		{
			Award(Killer, 10.f); // (TeamGame.ScoreKill)
		}
	}
	if (bEnemyKill && !bSuicide && !bFirstBlood)
	{
		bFirstBlood = true;
		Award(Killer, 10.f);
		ArenaMessages::Send(World, TEXT("UnrealGame.FirstBloodMessage"), 0, KillerPS);
		PlayOwnSound(TEXT("S_Spree"));
	}
	if (bSuicide || !bEnemyKill)
	{
		Award(Killer, bSuicide ? -2.f : -5.f);
		return;
	}
	Award(Killer, Rules ? Rules->GetKillAdrenaline() : 5.f);
	const APawn* const Pawn = Killer->GetPawn();
	const AArenaCharacter* const Figure = Cast<AArenaCharacter>(Pawn);
	if (Pawn && (!Figure || !Figure->IsDead()) && ++KillerPS->Spree % 5 == 0 && KillerPS->Spree <= 30)
	{
		Award(Killer, 10.f);
		++KillerPS->NumSprees;
		TellSpree(KillerPS->Spree / 5 - 1, KillerPS, nullptr);
	}
}

void AArenaGameMode::PraiseKill(const AController& Killer, AArenaPlayerState& Info, const AArenaCharacter& VictimPawn, bool bSuicide) const
{
	using namespace ArenaMessages;
	const FString& Type = VictimPawn.LastDamageType;
	const UWorld* const World = GetWorld();
	const FTo Him = FTo::One(&Killer);
	const auto Count = [&](int32& Counter, int32 Goal, FName Word)
	{
		if (++Counter == Goal)
		{
			Call(World, Him, TEXT("ClientDelayedAnnouncementNamed"), { FValue::Name(Word), FValue::Byte(15) });
		}
		return Counter == Goal;
	};
	// (DamTypeSniperHeadShot, DamTypeClassicHeadshot and those of mods)
	if (const FString Message = ArenaSP::GetStockValue(Type, TEXT("KillerMessage")); !Message.IsEmpty())
	{
		Send(World, *Message, 0, &Info, nullptr, FValue(), Him);
		Count(Info.HeadShots, 15, TEXT("HeadHunter"));
	}
	else if (ArenaSP::IsKindOf(Type, TEXT("XWeapons.DamTypeFlakChunk")))
	{
		Count(Info.FlakKills, 15, TEXT("FlackMonkey"));
	}
	else if (ArenaSP::IsKindOf(Type, TEXT("XWeapons.DamTypeShockCombo")))
	{
		Count(Info.ComboKills, 15, TEXT("ComboWhore"));
	}
	else if (!bSuicide && ArenaSP::IsKindOf(Type, TEXT("Onslaught.DamTypeRoadkill")))
	{
		if (!Count(Info.RunOver, 10, TEXT("RoadRampage")))
		{
			const auto Number = [&Type](const TCHAR* Name) { return FCString::Atoi(*ArenaSP::GetStockValue(Type, Name)); };
			Send(World, *ArenaSP::GetStockValue(Type, TEXT("MessageClass")), FMath::RandHelper(FMath::Max(1, Number(TEXT("NumMessages")))) + Number(TEXT("MessageSwitchBase")),
				nullptr, nullptr, FValue(), Him);
		}
	}
	else if (!bSuicide && ArenaSP::GetStockValue(VictimPawn.KilledInside, TEXT("bCanFly")).ToBool())
	{
		const bool bTank = ArenaSP::IsKindOf(Type, TEXT("Onslaught.DamTypeTankShell"));
		if (bTank || ArenaSP::IsKindOf(Type, TEXT("Onslaught.DamTypeAttackCraftMissle")) || ArenaSP::IsKindOf(Type, TEXT("Onslaught.DamTypeAttackCraftPlasma")))
		{
			Send(World, TEXT("Onslaught.ONSVehicleKillMessage"), bTank ? 5 : 6, nullptr, nullptr, FValue(), Him);
		}
	}
}

void AArenaGameMode::ScoreKillDefault(AController* Killer, AController* Victim, bool bHeadshot)
{
	AArenaPlayerState* VictimPS = Victim ? Victim->GetPlayerState<AArenaPlayerState>() : nullptr;
	AArenaPlayerState* KillerPS = Killer ? Killer->GetPlayerState<AArenaPlayerState>() : nullptr;
	const bool bSuicide = !Killer || Killer == Victim;
	const bool bTeamKill = !bSuicide && AreOnSameTeam(Killer, Victim);
	const bool bTeamScore = Rules && Rules->KillsAddTeamScore();

	if (VictimPS)
	{
		VictimPS->Deaths++;
	}

	if (bSuicide || bTeamKill)
	{
		AArenaPlayerState* Penalized = bSuicide ? VictimPS : KillerPS;
		if (Penalized)
		{
			Penalized->AddScore(-1.f);
			if (bSuicide)
			{
				Penalized->Suicides++;
			}
		}
		if (bTeamScore && Penalized && Penalized->Team >= 0)
		{
			AddTeamScore(Penalized->Team, -1, Penalized->GetOwningController());
		}
		return;
	}

	if (!KillerPS)
	{
		return;
	}

	KillerPS->Kills++;
	KillerPS->AddScore(1.f);
	if (bTeamScore && KillerPS->Team >= 0)
	{
		AddTeamScore(KillerPS->Team, 1, Killer);
	}
}

void AArenaGameMode::AddTeamScore(int32 Team, int32 Delta, const AController* By)
{
	AArenaGameState* GS = GetArenaGameState();
	if (GS && (Team == 0 || Team == 1))
	{
		GS->TeamScores[Team] = FMath::Max(0, GS->TeamScores[Team] + Delta);
		LastScorer = By ? By->PlayerState : nullptr;
		LastScoreTime = GetWorld()->GetTimeSeconds();
	}
}

const APlayerState* AArenaGameMode::GetScorer() const
{
	return LastScoreTime == GetWorld()->GetTimeSeconds() ? LastScorer.Get() : nullptr;
}

void AArenaGameMode::SetTeamScore(int32 Team, int32 Score)
{
	AArenaGameState* GS = GetArenaGameState();
	if (GS && (Team == 0 || Team == 1))
	{
		GS->TeamScores[Team] = FMath::Max(0, Score);
	}
}

void AArenaGameMode::CheckEndConditions()
{
	if (Rules)
	{
		Rules->CheckEndConditions();
	}
}

void AArenaGameMode::CheckTimeLimit()
{
	AArenaGameState* GS = GetArenaGameState();
	if (!GS || GS->TimeLimit <= 0 || GS->bOvertime)
	{
		return;
	}
	if (GS->RemainingTime > 0)
	{
		return;
	}
	if (Rules)
	{
		Rules->OnTimeLimitReached();
	}
}

void AArenaGameMode::TellStart(int32 Stage) const
{
	ArenaMessages::Call(GetWorld(), ArenaMessages::FTo(), TEXT("PlayStartupMessage"), { ArenaMessages::FValue::Byte(Stage) });
}

void AArenaGameMode::TellOvertime() const
{
	TellStart(7);
}

void AArenaGameMode::StartMatch()
{
	AArenaGameState* GS = GetArenaGameState();
	if (!GS)
	{
		return;
	}
	GS->Phase = EArenaMatchPhase::Playing;
	GS->CountdownRemaining = 0;
	GS->RemainingTime = GS->TimeLimit;
	if (!bMatchStarted)
	{
		bMatchStarted = true;
		TellStart(5);
		// (UT2004 makes its bots now)
		for (const AController* Bot : Bots)
		{
			TellJoined(Bot);
		}
		if (Rules)
		{
			Rules->OnMatchStart();
		}
	}
	if (Rules)
	{
		Rules->OnRoundStart(GS->Round);
	}
}

void AArenaGameMode::TellJoined(const AController* Player) const
{
	if (Player && Player->PlayerState)
	{
		ArenaMessages::Send(GetWorld(), TEXT("Engine.GameMessage"), 1, Player->PlayerState);
	}
}

void AArenaGameMode::FreezeAll()
{
	// GameEnded.BeginState, RoundEnded.BeginState
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		It->TurnOff();
	}
}

void AArenaGameMode::ShowEnd(int32 WinTeam, const APlayerState* WinPlayer) const
{
	if (const TOptional<FArenaEndView> View = Rules ? Rules->GetEndView(WinTeam, WinPlayer) : TOptional<FArenaEndView>())
	{
		ShowEnd(*View);
	}
}

void AArenaGameMode::ShowEnd(const FArenaEndView& View) const
{
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		AArenaPlayerController* const Player = Cast<AArenaPlayerController>(It->Get());
		if (!Player || !Player->IsLocalController() || (!View.bForSpectators && Player->PlayerState && Player->PlayerState->IsOnlyASpectator()))
		{
			continue;
		}
		if (View.Camera.IsEmpty())
		{
			Player->SeeEnd(View.Focus);
		}
		else
		{
			Player->SeeEnd(View.Camera);
		}
	}
	UE2ServerHooks::ShowEnd(View);
}

float AArenaGameMode::GetEndWait(bool bByItself) const
{
	// GameEnded.BeginState's bFrozen; DeathMatch.EndTimeDelay and RestartWait
	constexpr float Frozen = 5.f, Delay = 4.f;
	const FString Wait = ArenaMessages::GetGameValue(GetWorld(), TEXT("RestartWait"));
	return !bByItself ? Frozen : Delay + (Wait.IsEmpty() ? 30.f : FMath::Clamp(FCString::Atof(*Wait), 0.f, 60.f));
}

void AArenaGameMode::Continue()
{
	const AArenaGameState* const GS = GetArenaGameState();
	if (GS && GS->Phase == EArenaMatchPhase::Ended && GetWorld()->GetTimeSeconds() - EndTime >= GetEndWait(false))
	{
		GoOn();
	}
}

void AArenaGameMode::GoOn()
{
	if (UE2ServerHooks::BeginMapVote())
	{
		return;
	}
	// hosting for UT2004 clients: the next map of the rotation, the clients follow (UE2 ServerTravel)
	if (!UE2ServerHooks::TravelToNextMap(this))
	{
		ReturnToMenu();
	}
}

void AArenaGameMode::EndMatch(const FString& Winner, int32 WinTeam, APlayerState* WinPlayer)
{
	AArenaGameState* GS = GetArenaGameState();
	if (!GS || GS->Phase == EArenaMatchPhase::Ended)
	{
		return;
	}
	GS->Phase = EArenaMatchPhase::Ended;
	GS->WinnerText = Winner;
	GS->WinningTeam = WinTeam;
	GS->WinningPlayer = WinPlayer;
	EndTime = GetWorld()->GetTimeSeconds();
	BroadcastCenterMessage(Winner, WinTeam >= 0 ? ArenaTeam::Color(WinTeam) : FLinearColor(1.f, 0.85f, 0.2f), 8.f, TEXT("S_Flag_Captured"));

	FreezeAll();
	ArenaWebAdmin::Note(TEXT("GAME HAS ENDED"));
	ShowEnd(WinTeam, WinPlayer);
	UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: match ended - %s"), *Winner);
	if (Rules)
	{
		// DeathMatch.CheckEndGame: the bar at the bottom says whether he has won
		ArenaMessages::ForEachPlayer(GetWorld(), [&](const AController& Player)
		{
			const AArenaPlayerState* const Its = Player.GetPlayerState<AArenaPlayerState>();
			if (Its && !Its->IsOnlyASpectator() && Rules->TellsWinners())
			{
				ArenaMessages::Call(GetWorld(), ArenaMessages::FTo::One(&Player), TEXT("PlayWinMessage"), { ArenaMessages::FValue::Bool(Rules->HasWon(*Its)) });
			}
		});
		Rules->OnMatchEnd(Winner, WinTeam, WinPlayer);
	}
}

// ---------------------------------------------------------------------------
// Rounds
// ---------------------------------------------------------------------------

void AArenaGameMode::EndRound(int32 WinTeam, const FString& Message, float IntermissionSeconds)
{
	AArenaGameState* GS = GetArenaGameState();
	if (!GS || GS->Phase != EArenaMatchPhase::Playing)
	{
		return;
	}
	GS->Phase = EArenaMatchPhase::RoundOver;
	SetIntermission(IntermissionSeconds);
	if (!Message.IsEmpty())
	{
		BroadcastCenterMessage(Message, (WinTeam == 0 || WinTeam == 1) ? ArenaTeam::Color(WinTeam) : FLinearColor(1.f, 0.85f, 0.2f),
			FMath::Clamp(IntermissionSeconds - 1.f, 2.f, 6.f), TEXT("S_Flag_Captured"));
	}
	FreezeAll();
	ShowEnd(WinTeam, nullptr);
	UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: round %d ended (winner team %d) - %s"), GS->Round, WinTeam, *Message);
	if (Rules)
	{
		Rules->OnRoundEnd(GS->Round, WinTeam);
	}
}

void AArenaGameMode::SetIntermission(float Seconds)
{
	RoundOverEndTime = GetWorld()->GetTimeSeconds() + FMath::Max(0.f, Seconds) * GetWorldSettings()->GetEffectiveTimeDilation();
}

void AArenaGameMode::StartNextRound()
{
	AArenaGameState* GS = GetArenaGameState();
	if (!GS || GS->Phase == EArenaMatchPhase::Ended)
	{
		return;
	}
	GS->Round++;
	if (Rules && Rules->ShouldSwapSides(GS->Round))
	{
		GS->bSidesSwapped = !GS->bSidesSwapped;
	}

	// Everyone starts the round fresh
	TArray<AController*> Controllers;
	for (TActorIterator<AController> It(GetWorld()); It; ++It)
	{
		Controllers.Add(*It);
	}
	for (AController* C : Controllers)
	{
		RemovePawn(C);
	}
	RespawnTimes.Reset();

	if (Rules)
	{
		Rules->OnRoundReset(GS->Round);
	}

	GS->bOvertime = false;
	GS->RemainingTime = GS->TimeLimit;
	GS->Phase = EArenaMatchPhase::Countdown;
	GS->CountdownRemaining = 3;
	SecondAccum = 0.f;

	for (APlayerState* PS : GS->PlayerArray)
	{
		AController* C = PS ? Cast<AController>(PS->GetOwner()) : nullptr;
		if (C && !PS->IsOnlyASpectator())
		{
			if (AArenaPlayerState* const Info = Cast<AArenaPlayerState>(PS))
			{
				Info->KeptAdrenaline = 0.f; // (Controller.Reset)
			}
			RestartPlayer(C);
		}
	}
	BroadcastCenterMessage(FString::Printf(TEXT("Round %d"), GS->Round), FLinearColor::White, 1.5f, TEXT("S_Countdown"));
	UE_LOG(LogOpenUT2k4, Log, TEXT("Arena: round %d starting%s"), GS->Round, GS->bSidesSwapped ? TEXT(" (sides swapped)") : TEXT(""));
}

void AArenaGameMode::SetModeStatusLines(const TArray<FString>& Lines)
{
	if (AArenaGameState* GS = GetArenaGameState())
	{
		GS->ModeStatusLines = Lines;
	}
}

// ---------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------

void AArenaGameMode::TickAutomation(float Now)
{
	// Automated testing: -AutoScreenshot=<sec>[,<sec>...] takes screenshots, -AutoQuit=<sec> exits,
	// -AutoSpectate views through a bot for each screenshot
	{
		static TArray<float> ShotTimes;
		static bool bParsed = false;
		static float QuitTime = -1.f;
		if (!bParsed)
		{
			bParsed = true;
			FString Shots;
			// bShouldStopOnSeparator = false: the list is comma separated
			if (FParse::Value(FCommandLine::Get(), TEXT("AutoScreenshot="), Shots, false))
			{
				TArray<FString> Parts;
				Shots.ParseIntoArray(Parts, TEXT(","));
				for (const FString& P : Parts)
				{
					ShotTimes.Add(FCString::Atof(*P));
				}
			}
			FParse::Value(FCommandLine::Get(), TEXT("AutoQuit="), QuitTime);
		}
		// -AutoSpectate: view through a different bot shortly before each screenshot (checks bot movement)
		static int32 SpectateIndex = 0;
		static float NextSpectate = -1.f;
		if (NextSpectate < 0.f && ShotTimes.Num() > 0 && FParse::Param(FCommandLine::Get(), TEXT("AutoSpectate")))
		{
			NextSpectate = FMath::Max(0.f, ShotTimes[0] - 4.f);
		}
		if (NextSpectate >= 0.f && Now >= NextSpectate && Bots.Num() > 0)
		{
			APlayerController* PC = GetWorld()->GetFirstPlayerController();
			for (int32 Tries = 0; PC && Tries < Bots.Num(); ++Tries)
			{
				AController* Bot = Bots[SpectateIndex++ % Bots.Num()];
				if (Bot && Bot->GetPawn())
				{
					PC->SetViewTarget(Bot->GetPawn());
					break;
				}
			}
			NextSpectate = ShotTimes.Num() > 1 ? ShotTimes[1] - 4.f : 1.0e9f;
		}
		// -AutoViewStarts: view from fixed camera spots at the player starts (eye height, start yaw) instead,
		// spread over the starts, 2.5 s before each screenshot. Repeatable views for lighting comparisons.
		static int32 ViewShotIndex = 0;
		static float NextView = -1.f;
		static int32 ViewShotCount = 0;
		if (NextView < 0.f && ShotTimes.Num() > 0 && ViewShotCount == 0 && FParse::Param(FCommandLine::Get(), TEXT("AutoViewStarts")))
		{
			ViewShotCount = ShotTimes.Num();
			NextView = FMath::Max(0.f, ShotTimes[0] - 2.5f);
		}
		if (NextView >= 0.f && Now >= NextView)
		{
			TArray<APlayerStart*> Starts;
			for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
			{
				Starts.Add(*It);
			}
			Starts.Sort([](const APlayerStart& A, const APlayerStart& B) { return A.GetActorLocation().X != B.GetActorLocation().X ? A.GetActorLocation().X < B.GetActorLocation().X : A.GetActorLocation().Y < B.GetActorLocation().Y; });
			APlayerController* PC = GetWorld()->GetFirstPlayerController();
			if (PC && Starts.Num() > 0)
			{
				const APlayerStart* Start = Starts[((ViewShotIndex * Starts.Num()) / FMath::Max(1, ViewShotCount)) % Starts.Num()];
				FActorSpawnParameters CamParams;
				CamParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				if (ACameraActor* Cam = GetWorld()->SpawnActor<ACameraActor>(Start->GetActorLocation() + FVector(0.f, 0.f, 64.f), FRotator(0.f, Start->GetActorRotation().Yaw, 0.f), CamParams))
				{
					Cam->GetCameraComponent()->SetFieldOfView(100.f);
					Cam->GetCameraComponent()->bConstrainAspectRatio = false;
					if (APawn* Own = PC->GetPawn())
					{
						Own->SetActorHiddenInGame(true);
					}
					PC->SetViewTarget(Cam);
				}
			}
			++ViewShotIndex;
			NextView = ShotTimes.Num() > 1 ? ShotTimes[1] - 2.5f : 1.0e9f;
		}
#if !UE_BUILD_SHIPPING
		// -AutoViewActor=<class name part> [-AutoViewDist=<cm>] [-AutoViewHeight=<cm>]: close-up of the matching actors
		// (e.g. ArenaFlag), one per screenshot in turn, from 2 s before the shot; the camera follows the target (a flag
		// at its current spot, also when carried or dropped). For art checks of game objects.
		static FString ViewActorClass;
		static float NextActorView = -1.f;
		static int32 ActorViewIndex = 0;
		static TWeakObjectPtr<ACameraActor> ActorViewCam;
		static TWeakObjectPtr<AActor> ActorViewTarget;
		static FVector ActorViewDir = FVector::ForwardVector;
		auto ActorViewFocus = [](const AActor* Target)
		{
			float Height = 90.f;
			FParse::Value(FCommandLine::Get(), TEXT("AutoViewHeight="), Height);
			const AArenaFlag* Flag = Cast<AArenaFlag>(Target);
			return (Flag ? Flag->GetFlagLocation() : Target->GetActorLocation()) + FVector(0.f, 0.f, Height);
		};
		if (NextActorView < 0.f && ShotTimes.Num() > 0 && ViewActorClass.IsEmpty()
			&& FParse::Value(FCommandLine::Get(), TEXT("AutoViewActor="), ViewActorClass))
		{
			NextActorView = FMath::Max(0.f, ShotTimes[0] - 2.f);
		}
		if (NextActorView >= 0.f && Now >= NextActorView)
		{
			TArray<AActor*> Found;
			for (TActorIterator<AActor> It(GetWorld()); It; ++It)
			{
				if (It->GetClass()->GetName().Contains(ViewActorClass))
				{
					Found.Add(*It);
				}
			}
			Found.Sort([](const AActor& A, const AActor& B) { return A.GetName() < B.GetName(); });
			APlayerController* PC = GetWorld()->GetFirstPlayerController();
			if (PC && Found.Num() > 0)
			{
				AActor* Target = Found[ActorViewIndex % Found.Num()];
				ActorViewDir = FRotator(-12.f, Target->GetActorRotation().Yaw + 135.f + 90.f * (ActorViewIndex / Found.Num()), 0.f).Vector();
				if (!ActorViewCam.IsValid())
				{
					FActorSpawnParameters CamParams;
					CamParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
					ActorViewCam = GetWorld()->SpawnActor<ACameraActor>(ActorViewFocus(Target), ActorViewDir.Rotation(), CamParams);
				}
				if (ACameraActor* Cam = ActorViewCam.Get())
				{
					Cam->GetCameraComponent()->SetFieldOfView(80.f);
					Cam->GetCameraComponent()->bConstrainAspectRatio = false;
					if (APawn* Own = PC->GetPawn())
					{
						Own->SetActorHiddenInGame(true);
					}
					PC->SetViewTarget(Cam);
					ActorViewTarget = Target;
					UE_LOG(LogOpenUT2k4, Log, TEXT("AutoViewActor: %s at %s"), *Target->GetName(), *ActorViewFocus(Target).ToString());
				}
			}
			++ActorViewIndex;
			NextActorView = ShotTimes.Num() > 1 ? ShotTimes[1] - 2.f : 1.0e9f;
		}
		if (ActorViewCam.IsValid() && ActorViewTarget.IsValid())
		{
			float Dist = 320.f;
			FParse::Value(FCommandLine::Get(), TEXT("AutoViewDist="), Dist);
			ActorViewCam->SetActorLocationAndRotation(ActorViewFocus(ActorViewTarget.Get()) - ActorViewDir * Dist, ActorViewDir.Rotation());
		}
#endif
		if (ShotTimes.Num() > 0 && Now >= ShotTimes[0])
		{
			ShotTimes.RemoveAt(0);
			const FString File = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Screenshots") / FString::Printf(TEXT("auto_%03d.png"), FMath::RoundToInt(Now)));
			UE_LOG(LogOpenUT2k4, Log, TEXT("AutoScreenshot: %s"), *File);
			FScreenshotRequest::RequestScreenshot(File, false, false);
		}
		if (QuitTime > 0.f && Now >= QuitTime)
		{
			QuitTime = -1.f;
			// Score summary for automated runs
			if (const AArenaGameState* SumGS = GetArenaGameState())
			{
				FString Line = FString::Printf(TEXT("AutoQuit: mode=%s team scores %d - %d; players"), *GetModeId(), SumGS->TeamScores[0], SumGS->TeamScores[1]);
				for (const AArenaPlayerState* PS : SumGS->GetSortedPlayers())
				{
					if (PS)
					{
						Line += FString::Printf(TEXT(" %s=%.0f(k%d d%d o%d)"), *PS->GetPlayerName(), PS->GetScore(), PS->Kills, PS->Deaths, PS->ObjectiveScore);
					}
				}
				UE_LOG(LogOpenUT2k4, Log, TEXT("%s"), *Line);
			}
			ArenaFallbackScan::Report();
			GEngine->Exec(GetWorld(), TEXT("quit"));
		}
	}
}

void AArenaGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	AArenaGameState* GS = GetArenaGameState();
	if (!GS)
	{
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();
	TickAutomation(Now);
	ArenaArtFX::TickDebugGallery(GetWorld());
	ArenaFallbackScan::Tick(GetWorld());
	if (GetWorld()->URL.HasOption(TEXT("UE2Net")))
	{
		return; // watching a UT2004 server: its game state drives the match (Net/UE2NetWorld.h), no local rules or timers
	}

	// (the match is timed by the clock on the wall)
	const float Second = GetWorldSettings()->GetEffectiveTimeDilation();
	SecondAccum += DeltaSeconds / FMath::Max(Second, UE_KINDA_SMALL_NUMBER);
	const bool bSecondTick = SecondAccum >= 1.f;
	if (bSecondTick)
	{
		SecondAccum -= 1.f;
	}

	if (bIntro)
	{
		TickIntro();
		return;
	}

	if (Rules)
	{
		Rules->Tick(DeltaSeconds);
	}

	if (GS->Phase == EArenaMatchPhase::Countdown || GS->Phase == EArenaMatchPhase::RoundOver)
	{
		// the next round starts after the intermission and a countdown of three seconds
		const int32 Seconds = GS->Phase == EArenaMatchPhase::Countdown ? GS->CountdownRemaining : FMath::CeilToInt((RoundOverEndTime - Now) / Second) + 3;
		if (Seconds != CountTold && Seconds > 0)
		{
			CountTold = Seconds;
			if (!bMatchStarted)
			{
				TellStart(5 - Seconds);
			}
			else if (Rules)
			{
				Rules->AnnounceNextRound(Seconds);
			}
		}
	}

	switch (GS->Phase)
	{
	case EArenaMatchPhase::Countdown:
		if (bSecondTick)
		{
			GS->CountdownRemaining--;
			if (GS->CountdownRemaining <= 0)
			{
				StartMatch();
			}
		}
		break;

	case EArenaMatchPhase::Playing:
		if (bSecondTick && ++SecondsPlayed == 1)
		{
			TellStart(6);
		}
		if (bSecondTick && GS->TimeLimit > 0 && !GS->bOvertime)
		{
			GS->RemainingTime = FMath::Max(0, GS->RemainingTime - 1);
			if (GS->RemainingTime == 60)
			{
				BroadcastCenterMessage(TEXT("One minute remaining"), FLinearColor(1.f, 0.85f, 0.3f), 2.f, TEXT("S_Countdown"));
			}
			CheckTimeLimit();
		}
		break;

	case EArenaMatchPhase::RoundOver:
		if (Now >= RoundOverEndTime)
		{
			StartNextRound();
		}
		return; // no respawns between rounds: StartNextRound respawns everyone

	case EArenaMatchPhase::Ended:
		if (bSecondTick && Rules && ++SecondsEnded == FMath::Max(1, FCString::Atoi(*ArenaMessages::GetGameValue(GetWorld(), TEXT("EndMessageWait")))))
		{
			Rules->AnnounceEnd();
		}
		if (Now - EndTime > GetEndWait(true))
		{
			GoOn();
		}
		return;
	}

	// Respawns: bots when their time has come, players when they ask for it (RequestRespawn), or in games where they must
	TArray<TWeakObjectPtr<AController>> ToRespawn;
	for (auto It = RespawnTimes.CreateIterator(); It; ++It)
	{
		AController* C = It.Key().Get();
		if (!C)
		{
			It.RemoveCurrent();
			continue;
		}
		if (C->IsA<AArenaBotController>() ? Now >= It.Value() : bForceRespawn && bSecondTick)
		{
			ToRespawn.Add(It.Key());
		}
	}
	for (const TWeakObjectPtr<AController>& C : ToRespawn)
	{
		if (C.IsValid())
		{
			RestartPlayer(C.Get());
		}
	}
}

// ---------------------------------------------------------------------------
// CTF (forwarded to the CTF rules)
// ---------------------------------------------------------------------------

void AArenaGameMode::TellFlag(const AArenaFlag& Flag, const AController* By, int32 Switch) const
{
	ArenaMessages::Send(GetWorld(), TEXT("UnrealGame.CTFMessage"), Switch, By ? By->PlayerState : nullptr, nullptr, ArenaMessages::FValue::Team(Flag.GetTeam()));
}

bool AArenaGameMode::IsLastSecondSave(const AController* Carrier, const AController* Killer, const FVector& Goal) const
{
	const APawn* const Pawn = Carrier ? Carrier->GetPawn() : nullptr;
	return Pawn && Killer && Killer != Carrier && !AreOnSameTeam(Killer, Carrier) && FVector::Dist(Pawn->GetActorLocation(), Goal) < 1000.0 * ArenaUE2World::Scale;
}

void AArenaGameMode::FlagTaken(AArenaFlag* Flag, AController* By, bool bFromBase)
{
	TellFlag(*Flag, By, bFromBase ? 6 : 4);
	if (UArenaRules_CTF* CTF = Cast<UArenaRules_CTF>(Rules))
	{
		CTF->OnFlagTaken(Flag, By, bFromBase);
	}
}

void AArenaGameMode::FlagDropped(AArenaFlag* Flag, AController* By, const AController* Killer)
{
	const AArenaGameState* const GS = GetArenaGameState();
	const AArenaFlag* const Own = GS ? GS->Flags[1 - FMath::Clamp(Flag->GetTeam(), 0, 1)] : nullptr;
	if (Own && Own->GetState() == EArenaFlagState::Home && IsLastSecondSave(By, Killer, Own->GetHomeLocation()))
	{
		ArenaMessages::Send(GetWorld(), TEXT("UnrealGame.LastSecondMessage"), 1, By->PlayerState, nullptr, ArenaMessages::FValue::Team(Flag->GetTeam()));
	}
	else
	{
		TellFlag(*Flag, By, 2);
	}
	if (UArenaRules_CTF* CTF = Cast<UArenaRules_CTF>(Rules))
	{
		CTF->OnFlagDropped(Flag, By);
	}
}

void AArenaGameMode::FlagReturned(AArenaFlag* Flag, AController* By)
{
	TellFlag(*Flag, By, By ? 1 : 3);
	if (UArenaRules_CTF* CTF = Cast<UArenaRules_CTF>(Rules))
	{
		CTF->OnFlagReturned(Flag, By);
	}
}

void AArenaGameMode::FlagCaptured(AArenaFlag* Flag, AController* By)
{
	TellFlag(*Flag, By, 0);
	if (UArenaRules_CTF* CTF = Cast<UArenaRules_CTF>(Rules))
	{
		CTF->OnFlagCaptured(Flag, By);
	}
}

// ---------------------------------------------------------------------------
// Messaging / flow
// ---------------------------------------------------------------------------

void AArenaGameMode::PlayOwnSound(FName Sound) const
{
	if (!Sound.IsNone() && !ArenaMessages::IsUsed(GetWorld()))
	{
		ArenaAssets::PlaySound2D(this, Sound);
	}
}

void AArenaGameMode::BroadcastCenterMessage(const FString& Text, const FLinearColor& Color, float Duration, FName Sound)
{
	ForEachArenaPC(GetWorld(), [&](AArenaPlayerController* PC)
	{
		PC->AddCenterMessage(Text, Color, Duration);
	});
	PlayOwnSound(Sound);
}

void AArenaGameMode::BroadcastTeamMessage(int32 Team, const FString& Text, const FLinearColor& Color, float Duration, FName Sound)
{
	bool bAny = false;
	ForEachArenaPC(GetWorld(), [&](AArenaPlayerController* PC)
	{
		const AArenaPlayerState* PS = PC->GetPlayerState<AArenaPlayerState>();
		if (PS && PS->Team == Team)
		{
			PC->AddCenterMessage(Text, Color, Duration);
			bAny = true;
		}
	});
	if (bAny)
	{
		PlayOwnSound(Sound);
	}
}

void AArenaGameMode::SendCenterMessage(AController* To, const FString& Text, const FLinearColor& Color, float Duration)
{
	if (AArenaPlayerController* PC = Cast<AArenaPlayerController>(To))
	{
		PC->AddCenterMessage(Text, Color, Duration);
	}
}

bool AArenaGameMode::PauseGame(AController& Who, bool bPause)
{
	APlayerState* const Its = Who.PlayerState;
	const APlayerController* const Own = Cast<APlayerController>(&Who);
	const bool bAlone = GetNetMode() == NM_Standalone && !ArenaHost::IsUE2Hosting();
	if (!Its || (!bAlone && !(UGameplayStatics::GetIntOption(TEXT("?") + MatchOptions, TEXT("AdminCanPause"), 0) != 0 && (ArenaAdmin::IsAdmin(Its) || (Own && Own->IsLocalController())))))
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("No pause for %s: AdminCanPause %d, admin %d"), *GetNameSafe(Its), UGameplayStatics::GetIntOption(TEXT("?") + MatchOptions, TEXT("AdminCanPause"), 0), ArenaAdmin::IsAdmin(Its));
		return false;
	}
	GetWorldSettings()->SetPauserPlayerState(bPause ? Its : nullptr);
	UE_LOG(LogOpenUT2k4, Log, TEXT("%s by %s"), bPause ? TEXT("Paused") : TEXT("Goes on"), *Its->GetPlayerName());
	return true;
}

void AArenaGameMode::ReturnToMenu()
{
	UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/MainMenu")), true, TEXT("game=Menu"));
}

void AArenaGameMode::RestartMatch()
{
	if (ArenaSinglePlayer::IsCampaignMatch(GetWorld()))
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("SinglePlayer: restart blocked for tournament match"));
		return;
	}

	// Reopen the current level (a cooked map, or the base level the runtime map is built into) with the same options.
	const FString LevelPackage = UWorld::RemovePIEPrefix(GetWorld()->GetOutermost()->GetName());
	UGameplayStatics::OpenLevel(this, FName(*LevelPackage), true, MatchOptions);
}
