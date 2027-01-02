#include "ArenaScriptHost.h"
#include "../ArenaGameSession.h"
#include "../ArenaLevelBuilder.h"
#include "../ArenaRuntimeMap.h"
#include "../ArenaSPData.h"
#include "../ArenaUserSettings.h"
#include "../Net/UE2NetJoin.h"
#include "../OpenUT2k4.h"
#include "../Server/ArenaServerConfig.h"
#include "../UScript/ArenaUScript.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptRuntime.h"
#include "ArenaScriptLadder.h"

#include "Algo/AnyOf.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/FileHelper.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Parse.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

namespace ArenaScriptHostLocal
{
	FProcHandle Server;
	int32 Port = 0;
	/** What we join it by. */
	FString Address;
	bool bPublic = false;
	FString GameClass;
	bool bStarting = false;
	double StartedAt = 0.0;
	/** Since when nothing connects us to it any more. */
	double LostAt = 0.0;
	FString Problem;
	/** We show the map's film meanwhile, and join when it is over. */
	bool bFilm = false;
	/** Since when nobody watches that film any more. */
	double FilmLeftAt = 0.0;

	bool IsFilmThere()
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (const UWorld* const World = Context.World(); (World && World->URL.HasOption(TEXT("FilmFirst"))) || Context.TravelURL.Contains(TEXT("FilmFirst")))
			{
				return true;
			}
		}
		return false;
	}

	/** Nobody has that port (and the next one, for the server's queries) on this computer. Wanted 0: any. Gives the port, or 0. */
	int32 FindFreePort(int32 Wanted, bool bLocal)
	{
		ISocketSubsystem* const SS = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
		const auto Bind = [SS, bLocal](int32 Its) -> int32
		{
			FSocket* const S = SS->CreateSocket(NAME_DGram, TEXT("OpenUT2k4 port test"), false);
			if (!S)
			{
				return 0;
			}
			const TSharedRef<FInternetAddr> Addr = SS->CreateInternetAddr();
			bool bValid = true;
			bLocal ? Addr->SetIp(TEXT("127.0.0.1"), bValid) : Addr->SetAnyAddress();
			Addr->SetPort(Its);
			const int32 Got = S->Bind(*Addr) ? S->GetPortNo() : 0;
			SS->DestroySocket(S);
			return Got;
		};
		for (int32 Try = 0; SS && Try < (Wanted ? 1 : 20); ++Try)
		{
			const int32 Got = Bind(Wanted);
			if (Got > 0 && (Wanted || (Got < 65535 && Bind(Got + 1) > 0)))
			{
				return Got;
			}
		}
		return 0;
	}

	void EndServer()
	{
		if (Server.IsValid())
		{
			if (FPlatformProcess::IsProcRunning(Server))
			{
				FPlatformProcess::TerminateProc(Server);
			}
			FPlatformProcess::CloseProc(Server);
			Server.Reset();
			UE_LOG(LogOpenUT2k4, Log, TEXT("Script game: its server has ended"));
		}
		bStarting = false;
		bFilm = false;
		LostAt = 0.0;
	}

	/** The film is there and its match won't come: back to the menu, which says why. */
	void LeaveFilm()
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			const UWorld* const World = Context.World();
			APlayerController* const Viewer = World && World->URL.HasOption(TEXT("FilmFirst")) && Context.TravelURL.IsEmpty() ? World->GetFirstPlayerController() : nullptr;
			if (Viewer)
			{
				Viewer->ClientTravel(TEXT("/Game/Maps/MainMenu"), TRAVEL_Absolute);
			}
		}
	}

	bool Tick(float)
	{
		// (the server's side: whose game this is has gone, by an accident too)
		static uint32 Owner = 0;
		static bool bAsked = false;
		static double NextLook = 0.0;
		const double Now = FPlatformTime::Seconds();
		if (!bAsked)
		{
			bAsked = true;
			FParse::Value(FCommandLine::Get(), TEXT("ScriptGameOwner="), Owner);
		}
		if (Owner && Now >= NextLook)
		{
			NextLook = Now + 2.0;
			if (!FPlatformProcess::IsApplicationRunning(Owner))
			{
				UE_LOG(LogOpenUT2k4, Log, TEXT("Script game: the player's game has ended, so does its server"));
				Owner = 0;
				FPlatformMisc::RequestExit(false, TEXT("ScriptGameOwner"));
			}
		}
		if (!Server.IsValid())
		{
			if (!Problem.IsEmpty())
			{
				LeaveFilm();
			}
			return true;
		}
		if (!FPlatformProcess::IsProcRunning(Server))
		{
			Problem = bStarting ? TEXT("The game's server could not start. Its log, OpenUT2k4ScriptGame.log, says why.") : TEXT("The game's server has stopped.");
			UE_LOG(LogOpenUT2k4, Warning, TEXT("Script game: %s"), *Problem);
			EndServer();
			return true;
		}
		if (bStarting && bFilm)
		{
			// (left for the menu, by Escape)
			FilmLeftAt = IsFilmThere() ? 0.0 : FilmLeftAt > 0.0 ? FilmLeftAt : Now;
			if (FilmLeftAt > 0.0 && Now - FilmLeftAt > 1.0)
			{
				EndServer();
			}
			return true;
		}
		if (bStarting)
		{
			static double NextTry = 0.0;
			if (Now < NextTry)
			{
				return true;
			}
			NextTry = Now + 0.25;
			// (it takes its port when its level is there, and answers from then on)
			if (FindFreePort(Port, !bPublic) == 0)
			{
				bStarting = false;
				LostAt = 0.0;
				UE_LOG(LogOpenUT2k4, Log, TEXT("Script game: its server is there after %.1f s"), Now - StartedAt);
				if (!ArenaNet::JoinServer(Address))
				{
					Problem = TEXT("The game's server could not be joined.");
					EndServer();
				}
			}
			else if (Now - StartedAt > 240.0)
			{
				Problem = TEXT("The game's server did not start in time.");
				EndServer();
			}
			return true;
		}
		// joined. Between two maps there is no connection for a moment
		if (ArenaNet::IsOnServer(Address))
		{
			LostAt = 0.0;
		}
		else if (LostAt <= 0.0)
		{
			LostAt = Now;
		}
		else if (Now - LostAt > 1.0)
		{
			EndServer();
		}
		return true;
	}

	FDelayedAutoRegisterHelper GRegister(EDelayedRegisterRunPhase::EndOfEngineInit, []()
	{
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&Tick), 0.f);
		FCoreDelegates::OnPreExit.AddStatic(&EndServer);
	});
}

bool ArenaScriptHost::RunsWithoutIt(const FString& Mutator, FString* OutReason)
{
	if (!ArenaUScript::CanRun(Mutator, OutReason))
	{
		return false;
	}
	// (what UT2004's own packages have, our game has too)
	static const TCHAR* const Stock[] = { TEXT("Engine"), TEXT("Gameplay"), TEXT("UnrealGame"), TEXT("XEffects"), TEXT("XPickups"), TEXT("XWeapons"), TEXT("XGame"), TEXT("BonusPack"), TEXT("SkaarjPack"),
		TEXT("UTClassic"), TEXT("Onslaught"), TEXT("OnslaughtFull"), TEXT("OnslaughtBP"), TEXT("UT2k4Assault"), TEXT("UT2k4AssaultFull"), TEXT("UTV2004s"), TEXT("UTV2004c") };
	const FString Package = Mutator.Left(FMath::Max(0, Mutator.Find(TEXT("."))));
	if (Algo::AnyOf(Stock, [&Package](const TCHAR* Its) { return Package.Equals(Its, ESearchCase::IgnoreCase); }) || !ArenaUScript::HasOwnKinds(Package))
	{
		return true;
	}
	if (OutReason)
	{
		*OutReason = FString::Printf(TEXT("%s has weapons, vehicles or other actors of its own"), *Package);
	}
	return false;
}

bool ArenaScriptHost::CanRunMutator(const FString& Class, FString* OutReason)
{
	return !ArenaUScript::FindBase(Class, { TEXT("Engine.Mutator") }, OutReason).IsEmpty();
}

bool ArenaScriptHost::CanRunGame(const FString& Class, FString& OutBase)
{
	// (the more special ones first)
	static const TCHAR* const Bases[][2] = {
		{ TEXT("UT2k4Assault.ASGameInfo"), TEXT("AS") }, { TEXT("Onslaught.ONSOnslaughtGame"), TEXT("ONS") }, { TEXT("SkaarjPack.Invasion"), TEXT("INV") },
		{ TEXT("BonusPack.xLastManStandingGame"), TEXT("LMS") }, { TEXT("BonusPack.xMutantGame"), TEXT("MUT") }, { TEXT("XGame.xBombingRun"), TEXT("BR") },
		{ TEXT("XGame.xDoubleDom"), TEXT("DOM") }, { TEXT("UnrealGame.CTFGame"), TEXT("CTF") }, { TEXT("UnrealGame.TeamGame"), TEXT("TDM") }, { TEXT("UnrealGame.DeathMatch"), TEXT("DM") } };
	TArray<FString> Names;
	for (const auto& Its : Bases)
	{
		Names.Add(Its[0]);
	}
	const int32 At = Names.IndexOfByKey(ArenaUScript::FindBase(Class, Names));
	OutBase = At == INDEX_NONE ? FString() : FString(Bases[At][1]);
	return At != INDEX_NONE;
}

bool ArenaScriptHost::HasCreatures(const FString& Map)
{
	static TMap<FString, bool> Known;
	if (const bool* const Its = Known.Find(Map))
	{
		return *Its;
	}
	bool bHas = false;
	FString Text;
	if (!Map.IsEmpty() && FFileHelper::LoadFileToString(Text, *(ArenaRuntimeMap::GetMapDir(Map) / TEXT("map.json"))))
	{
		// "class_chain": ["Roo", "Pawn", "Actor", "Object"]: what stands there of a class that comes straight from Pawn, or a monster. (xPawns are the
		// actors of films and lessons, which our own game has; vehicles and turrets, too)
		const FString Chain = TEXT("\"class_chain\"");
		for (int32 At = Text.Find(Chain, ESearchCase::CaseSensitive); At != INDEX_NONE && !bHas; At = Text.Find(Chain, ESearchCase::CaseSensitive, ESearchDir::FromStart, At + 1))
		{
			const int32 End = Text.Find(TEXT("]"), ESearchCase::CaseSensitive, ESearchDir::FromStart, At);
			if (End == INDEX_NONE)
			{
				break;
			}
			TArray<FString> Classes;
			Text.Mid(At + Chain.Len(), End - At - Chain.Len()).ParseIntoArray(Classes, TEXT("\""));
			Classes.RemoveAll([](const FString& Its) { return !FChar::IsAlnum(Its[0]) && Its[0] != TEXT('_'); });
			bHas = Classes.Contains(TEXT("Monster")) || (Classes.IndexOfByKey(TEXT("Pawn")) == 1 && Classes[0] != TEXT("xPawn") && Classes[0] != TEXT("Vehicle")
				&& Classes[0] != TEXT("RedeemerWarhead") && Classes[0] != TEXT("UnrealPawn"));
		}
	}
	// what its players start in, if that is more than their own body (PlayerSpawnManager): the space fighters of AS-MotherShip
	bHas = bHas || Text.Contains(TEXT("\"ForcedPawnClass\": \"UT2k4AssaultFull.ASVehicle_SpaceFighter"), ESearchCase::IgnoreCase);
	// what its scripts spawn (ACTION_SpawnActor), if that is more than an effect or a shot: a pickup, a pawn, a class of the map's own
	const FString Key = TEXT("\"ActorClass\": \"");
	for (int32 At = Text.Find(Key, ESearchCase::CaseSensitive); At != INDEX_NONE && !bHas; At = Text.Find(Key, ESearchCase::CaseSensitive, ESearchDir::FromStart, At + 1))
	{
		const int32 From = At + Key.Len(), End = Text.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, From);
		const FString Class = End == INDEX_NONE ? FString() : Text.Mid(From, End - From);
		bHas = !Class.IsEmpty() && !ArenaSP::IsKindOf(Class, TEXT("Engine.Projectile")) && !ArenaSP::IsKindOf(Class, TEXT("Engine.Emitter")) && !ArenaSP::IsKindOf(Class, TEXT("Engine.Effects"))
			&& !ArenaSP::IsKindOf(Class, TEXT("XEffects.xEmitter"));
	}
	return Known.Add(Map, bHas);
}

FString ArenaScriptHost::MakeOptions(const FMatch& Match)
{
	FString Out = FString::Printf(TEXT("?NumBots=%d?MinPlayers=%d?Difficulty=%d"), Match.Bots, Match.MinPlayers >= 0 ? Match.MinPlayers : Match.Bots + (Match.bWatch || !Match.Bots ? 0 : 1), Match.Skill);
	if (Match.TimeLimit >= 0)
	{
		Out += FString::Printf(TEXT("?%s=%d"), Match.Mode == TEXT("AS") ? TEXT("RoundTimeLimit") : TEXT("TimeLimit"), Match.TimeLimit); // (ASGameInfo has none for the whole match)
	}
	if (Match.Translocator.IsSet())
	{
		Out += Match.Translocator.GetValue() ? TEXT("?Translocator=True") : TEXT("?Translocator=False");
	}
	if (Match.GoalScore >= 0)
	{
		// (UT2004 has its own word for it in some games. Invasion.FinalWave has none at all: FUSServerGame::Start puts it there)
		const bool bNeeds = Match.Mode == TEXT("AS") || Match.Mode == TEXT("INV");
		Out += FString::Printf(TEXT("?%s=%d"), Match.Mode == TEXT("LMS") ? TEXT("MaxLives") : Match.Mode == TEXT("AS") ? TEXT("RoundLimit") : Match.Mode == TEXT("INV") ? TEXT("UE2FinalWave") : TEXT("GoalScore"),
			bNeeds ? FMath::Max(1, Match.GoalScore) : Match.GoalScore);
	}
	TArray<FString> Mutators = Match.Mutators;
	if (Match.bInstagib)
	{
		Mutators.AddUnique(TEXT("XGame.MutInstagib"));
	}
	if (Mutators.Num() > 0)
	{
		Out += TEXT("?Mutator=") + FString::Join(Mutators, TEXT(","));
	}
	return Out;
}

bool ArenaScriptHost::Start(const FMatch& Match, FString& OutError)
{
	using namespace ArenaScriptHostLocal;
	const UArenaUserSettings* const S = UArenaUserSettings::Get();
	EndServer();
	Problem.Reset();
	bPublic = Match.bPublic;
	GameClass = Match.GameClass;
	Port = FindFreePort(Match.bPublic ? FMath::Clamp(S->HostPort, 1, 65534) : 0, !Match.bPublic);
	if (!Port)
	{
		OutError = Match.bPublic ? FString::Printf(TEXT("Another program has port %d already."), S->HostPort) : FString(TEXT("There is no free port for the game's server."));
		return false;
	}
	const FString Layout = AArenaLevelBuilder::MakeLayoutId(Match.Map);
	// (the level is only its walls here: Mode names no rules)
	FString Url = FString::Printf(TEXT("%s?Mode=DM?Layout=%s?Bots=0?UE2Net?UE2Script=%s?UE2Host=1?UE2Dedicated=1?UE2Port=%d"), *AArenaLevelBuilder::GetLevelForLayout(Layout), *Layout,
		*Match.GameClass, Port);
	FString Args;
	Address = FString::Printf(TEXT("127.0.0.1:%d?Team=%d%s"), Port, Match.Team, Match.bWatch ? TEXT("?SpectatorOnly=1") : TEXT(""));
	if (Match.bPublic)
	{
		Url += FString::Printf(TEXT("?MaxPlayers=%d?MaxSpectators=%d?ServerName=%s?LANServer=%d?Advertise=%d"), FMath::Clamp(S->HostMaxPlayers, 1, 32), FMath::Clamp(S->HostMaxSpectators, 0, 32),
			*FArenaServerConfig::EncodeOption(S->HostServerName.Left(64)), S->bHostLANServer ? 1 : 0, S->bHostAdvertise ? 1 : 0);
		Url += FString::Printf(TEXT("?AdminCanPause=%d?MapVote=%d?KickVote=%d"), S->bHostAdminCanPause ? 1 : 0, S->bHostMapVote ? 1 : 0, S->bHostKickVote ? 1 : 0);
	}
	else
	{
		Url += TEXT("?UE2Private=1?MaxPlayers=1?MaxSpectators=1");
		Args += TEXT(" -UE2ServerBind=127.0.0.1 -UE2NoUplink");
	}
	Url += Match.Profile.IsEmpty() ? MakeOptions(Match) : Match.Options;
	Address += Match.Player;
	IFileManager::Get().Delete(*ArenaScriptLadder::GetResultFile(), false, true, true);
	if (!Match.Profile.IsEmpty())
	{
		Args += ArenaScriptLadder::MakeArguments(Match.Profile);
	}
	// (everybody on this computer can read a command line: passwords go by the environment)
	FPlatformMisc::SetEnvironmentVar(TEXT("OPENUT2K4_ADMIN_PASSWORD"), Match.bPublic ? *S->HostAdminPassword : TEXT(""));
	FPlatformMisc::SetEnvironmentVar(TEXT("OPENUT2K4_GAME_PASSWORD"), Match.bPublic ? *S->HostPassword : TEXT(""));
	if (Match.bPublic && !S->HostPassword.IsEmpty())
	{
		Address += TEXT("?Password=") + S->HostPassword;
	}
	Args += FString::Printf(TEXT(" -ScriptGameOwner=%u -nullrhi -nosound -unattended -NoSplash -NoSaveConfig -log=OpenUT2k4ScriptGame.log \"-ExecCmds=t.MaxFPS 60\""), FPlatformProcess::GetCurrentProcessId());
	const bool bLaunched = ArenaHost::Launch(Url, Args, Server);
	FPlatformMisc::SetEnvironmentVar(TEXT("OPENUT2K4_ADMIN_PASSWORD"), TEXT(""));
	FPlatformMisc::SetEnvironmentVar(TEXT("OPENUT2K4_GAME_PASSWORD"), TEXT(""));
	if (!bLaunched)
	{
		OutError = TEXT("The game's server could not be started.");
		return false;
	}
	bStarting = true;
	StartedAt = FPlatformTime::Seconds();
	UE_LOG(LogOpenUT2k4, Log, TEXT("Script game: %s in %s, on port %d"), *Match.GameClass, *Match.Map, Port);
	return true;
}

void ArenaScriptHost::ShowFilm(UWorld* World, const FMatch& Match)
{
	using namespace ArenaScriptHostLocal;
	if (!bStarting || !World || Match.Mode != TEXT("AS") || Match.bPublic || Match.bWatch)
	{
		return;
	}
	bFilm = true;
	FilmLeftAt = 0.0;
	const FString Layout = AArenaLevelBuilder::MakeLayoutId(Match.Map);
	const int32 Minutes = UGameplayStatics::GetIntOption(Match.Profile.IsEmpty() ? MakeOptions(Match) : Match.Options, TEXT("RoundTimeLimit"), 0); // (its clock is seen)
	const FString Player = Match.Player.IsEmpty() ? TEXT("?Name=") + UArenaUserSettings::Get()->PlayerName.Replace(TEXT("?"), TEXT("")).Replace(TEXT("="), TEXT("")) : Match.Player;
	UGameplayStatics::OpenLevel(World, FName(*AArenaLevelBuilder::GetLevelForLayout(Layout)), true,
		FString::Printf(TEXT("Mode=AS?Layout=%s?Bots=0?FilmFirst=1?Team=%d%s%s%s"), *Layout, Match.Team, *Player, Minutes > 0 ? *FString::Printf(TEXT("?Time=%d"), Minutes) : TEXT(""),
			Match.Profile.IsEmpty() ? TEXT("") : TEXT("?SinglePlayer=1")));
}

void ArenaScriptHost::FilmOver()
{
	using namespace ArenaScriptHostLocal;
	bFilm = false;
	StartedAt = FPlatformTime::Seconds();
}

bool ArenaScriptHost::IsFilmOver()
{
	return !ArenaScriptHostLocal::bFilm;
}

bool ArenaScriptHost::IsPrivate()
{
	using namespace ArenaScriptHostLocal;
	return !bPublic && !bStarting && Server.IsValid();
}

bool ArenaScriptHost::TakesCommand(const FString& Word)
{
	using namespace ArenaScriptHostLocal;
	if (!IsPrivate() || Word.IsEmpty() || !ArenaUScript::EnsureRuntime())
	{
		return false;
	}
	for (const FString& Class : { FString(TEXT("Engine.CheatManager")), GameClass })
	{
		FUSClass* const Kind = FUSRuntime::Get().FindClass(Class);
		FUSObject* const Its = Kind && Kind->EnsureLoaded() ? Kind->GetDefaultObject() : nullptr;
		const FUSFunction* const F = Its ? USVM::FindFunction(Its, FName(*Word)) : nullptr;
		if (F && (F->FunctionFlags & USFlags::FUNC_Exec))
		{
			return true;
		}
	}
	return Word.Equals(TEXT("set"), ESearchCase::IgnoreCase);
}

bool ArenaScriptHost::IsStarting()
{
	return ArenaScriptHostLocal::bStarting;
}

FString ArenaScriptHost::GetStatus()
{
	using namespace ArenaScriptHostLocal;
	return bStarting ? FString(TEXT("Starting the game's server ...")) : Server.IsValid() ? ArenaNet::GetConnectionStatus() : Problem;
}

void ArenaScriptHost::Stop()
{
	ArenaScriptHostLocal::EndServer();
}
