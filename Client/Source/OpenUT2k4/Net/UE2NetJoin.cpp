#include "UE2NetJoin.h"

#include "../ArenaGameMode.h"
#include "../ArenaGUI2K4.h"
#include "../ArenaContent.h"
#include "../ArenaEffectPreload.h"
#include "../ArenaLevelBuilder.h"
#include "../ArenaRuntimeMap.h"
#include "../ArenaUserSettings.h"
#include "GameFramework/GameModeBase.h"
#include "UnrealClient.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CoreDelegates.h"
#include "Misc/DelayedAutoRegister.h"
#include "UObject/UObjectGlobals.h"
#include "UE2DemoRecorder.h"
#include "UE2NetConnection.h"
#include "UE2Server.h"
#include "UE2ServerConnection.h"
#include "GameFramework/PlayerState.h"
#include "UE2NetDownload.h"
#include "UE2NetWorld.h"
#include "UE2NetPlay.h"
#include "UE2NetScriptHUD.h"
#include "UE2NetMapVote.h"
#include "UE2ServerWorld.h"
#include "UE2NetPlayerAgreement.h"
#include "../ArenaGameState.h"
#include "../UScript/UScriptCore.h"
#include "../UScript/UScriptRuntime.h"
#include "UE2NetModWeapons.h"
#include "UE2NetLog.h"
#include "../ScriptServer/ArenaScriptHost.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"

#if PLATFORM_LINUX
THIRD_PARTY_INCLUDES_START
#include "SDL3/SDL.h"
THIRD_PARTY_INCLUDES_END
#endif

/**
 * Joining flow (Docs/UE2Net.md "Joining"):
 *   JoinServer -> FUE2NetConnection handshake -> WELCOME names the map -> we open our converted copy of that map
 *   (?UE2Net=1: no bots, the local player spectates) -> once it is loaded, JOIN -> the server replicates actors.
 * Until the replicated actors drive the world (step 3), the player watches the map with a status line on screen.
 * Leaving the map (menu, quit) or a failure closes the connection.
 */
namespace UE2NetJoinLocal
{
#if !UE_BUILD_SHIPPING
	void AutomationFallback();
#endif
	TUniquePtr<FUE2NetConnection> GConnection;
	FTSTicker::FDelegateHandle GTickHandle;
	/** The map we opened for the connection; JOIN goes out when it has loaded. */
	bool bWaitingForMap = false;
	/** Last message to show after a failure (cleared by the next join). */
	FString GLastError;
	/** The server's FAILCODE of the last rejected join (e.g. "NEEDSTATS"), for the UI prompt. */
	FString GLastFailCode;
	double GJoinedTime = 0.0;
	bool bAutoConnectDone = false;
	/** The server announced a map change (ClientTravel): when it drops the connection, join it again. */
	bool bServerTravel = false;
	/** When to reconnect after a map change (0: not scheduled), and to where. */
	double GReconnectTime = 0.0;
	FString GReconnectAddress;
	/** The address / URL of the current connection, as given to JoinServer (with its options). */
	FString GCurrentURL;
	/** Package downloads and their conversion between WELCOME and loading the map (Net/UE2NetDownload.h). */
	TUniquePtr<FUE2NetDownloader> GDownloader;
	/** Step 3: the server's actors and game state in our world (created when the map has loaded and JOIN went out). */
	TUniquePtr<FUE2NetWorld> GNetWorld;
	/** Step 4: our own pawn, movement and input on the server (Net/UE2NetPlay.h); lives with GNetWorld. */
	TUniquePtr<FUE2NetPlay> GNetPlay;
	/** A modded server's own HUD and scoreboard classes run by the script VM (Net/UE2NetScriptHUD.h); lives with GNetWorld. */
	TUniquePtr<FUE2NetScriptHUD> GNetScriptHUD;
	/** The server's map voting (Net/UE2NetMapVote.h); lives with GNetWorld. */
	TUniquePtr<FUE2NetMapVote> GMapVote;
	/** The server's player agreement (Net/UE2NetPlayerAgreement.h); lives with GNetWorld. */
	TUniquePtr<FUE2NetPlayerAgreement> GPlayerAgreement;
	/** The text of the server's last ClientNetworkMessage (a kick's reason): why the connection closes right after. */
	FString GServerMessage;
	/**
	 * A server map change in progress, from ClientTravel until the next map's world is up: the HUD covers the old map
	 * (its actors are gone once the server drops the connection) with the progress of the reconnect, downloads and
	 * conversion, or why the next map cannot be shown. GTravelMap is the map ClientTravel named.
	 */
	bool bChangingMap = false;
	FString GTravelMap;
	FString GMapChangeError;

	void ResetNetWorld()
	{
		GMapVote.Reset();
		GPlayerAgreement.Reset();
		GNetScriptHUD.Reset();
		GNetPlay.Reset();
		GNetWorld.Reset();
	}

	/**
	 * Parses "host[:port]", "ut2004://host[:port][/Map][?Option[=Value]...]" (also unreal://) into connection settings.
	 * ?Name= sets the player name (default: the settings' name), ?SpectatorOnly= the spectator flag, other options
	 * (?Password=, ?Team=, ?Character=, ...) go to the server's login URL unchanged.
	 */
	/**
	 * Fills the stats account in the connection settings. The defaults match UT2004: off and blank unless the player
	 * turned on Track Stats in the settings. Non-shipping -UE2TestStats generates a throw-away account for this run only
	 * (not persisted, never logged) so stats-required servers can be tested; it is compiled out of Shipping.
	 */
	void ApplyStatsSettings(FUE2NetConnection::FSettings& S)
	{
		const UArenaUserSettings* Settings = UArenaUserSettings::Get();
		// an account that breaks the UT2004 rules (too short) is not sent: the server would only reject it
		S.bTrackStats = Settings->bTrackStats && Settings->HasValidStatsLogin();
		S.StatsUsername = Settings->StatsUsername;
		S.StatsPassword = Settings->StatsPassword;
#if !UE_BUILD_SHIPPING
		if (FParse::Param(FCommandLine::Get(), TEXT("UE2TestStats")))
		{
			S.bTrackStats = true;
			S.StatsUsername = FString::Printf(TEXT("OpenUT2k4test%04u"), FMath::RandRange(0, 9999));
			S.StatsPassword = FString::Printf(TEXT("t%08x"), uint32(FMath::Rand()) ^ uint32(FPlatformTime::Cycles()));
			UE_LOG(LogUE2Net, Log, TEXT("UE2TestStats: using a generated throw-away stats username \"%s\" for this run"), *S.StatsUsername);
		}
#endif
	}

	bool ParseServerURL(const FString& InURL, FUE2NetConnection::FSettings& Out)
	{
		FString URL = InURL.TrimStartAndEnd();
		for (const TCHAR* Scheme : { TEXT("ut2004://"), TEXT("unreal://"), TEXT("ut2004:"), TEXT("unreal:") })
		{
			if (URL.StartsWith(Scheme, ESearchCase::IgnoreCase))
			{
				URL.RightChopInline(FCString::Strlen(Scheme));
				break;
			}
		}
		FString HostPart = URL, OptionPart;
		URL.Split(TEXT("?"), &HostPart, &OptionPart);
		// a map after the address ("host:port/DM-Rankin") is the client's travel URL: the server decides the map
		int32 Slash = INDEX_NONE;
		if (HostPart.FindChar(TEXT('/'), Slash))
		{
			HostPart.LeftInline(Slash);
		}
		int32 Port = 7777;
		int32 Colon = INDEX_NONE;
		if (HostPart.FindLastChar(TEXT(':'), Colon))
		{
			Port = FCString::Atoi(*HostPart.Mid(Colon + 1));
			HostPart.LeftInline(Colon);
		}
		if (HostPart.IsEmpty() || Port <= 0 || Port > 65535)
		{
			return false;
		}
		Out.Host = HostPart;
		Out.Port = Port;
		const FString DefaultName = UArenaUserSettings::Get()->PlayerName;
		Out.PlayerName = DefaultName.IsEmpty() ? FString(TEXT("Player")) : DefaultName;
		Out.ExtraOptions.Reset();
		Out.bSpectator = false;
		TArray<FString> Options;
		OptionPart.ParseIntoArray(Options, TEXT("?"));
		for (const FString& Option : Options)
		{
			FString Key = Option, Value;
			Option.Split(TEXT("="), &Key, &Value);
			if (Key.Equals(TEXT("Name"), ESearchCase::IgnoreCase))
			{
				if (!Value.IsEmpty())
				{
					Out.PlayerName = Value;
				}
			}
			else if (Key.Equals(TEXT("SpectatorOnly"), ESearchCase::IgnoreCase))
			{
				// ?SpectatorOnly=1 watches the match; without it we join as a player (step 4: Net/UE2NetPlay.h)
				Out.bSpectator = Value.IsEmpty() || Value == TEXT("1") || Value.Equals(TEXT("true"), ESearchCase::IgnoreCase);
			}
			else if (!Key.IsEmpty() && !Option.Contains(TEXT(" ")))
			{
				Out.ExtraOptions += TEXT("?") + Option;
			}
		}
		// the player's settings, as UT2004's PlayerController.UpdateURL puts them in the login URL (options given in the
		// address win)
		const UArenaUserSettings* US = UArenaUserSettings::Get();
		auto AddDefault = [&Out, &Options](const TCHAR* Key, const FString& Value)
		{
			for (const FString& O : Options)
			{
				if (O.StartsWith(FString(Key) + TEXT("="), ESearchCase::IgnoreCase))
				{
					return;
				}
			}
			if (!Value.IsEmpty() && !Value.Contains(TEXT("?")) && !Value.Contains(TEXT(" ")))
			{
				Out.ExtraOptions += FString::Printf(TEXT("?%s=%s"), Key, *Value);
			}
		};
		AddDefault(TEXT("Character"), US->PlayerCharacter);
		AddDefault(TEXT("Sex"), US->PlayerSex);
		AddDefault(TEXT("Team"), FString::FromInt(US->PreferredTeam == 0 || US->PreferredTeam == 1 ? US->PreferredTeam : 255));
		AddDefault(TEXT("Voice"), US->VoiceType);
		return true;
	}

	/** Our game mode for a UT2004 game class (the classes of the stock game types). */
	FString ModeForGameClass(const FString& GameClass, const FString& MapName)
	{
		const FString C = GameClass.ToLower();
		struct FMap { const TCHAR* Suffix; const TCHAR* Mode; };
		static const FMap Table[] = {
			{ TEXT("xteamgame"), TEXT("TDM") }, { TEXT("xctfgame"), TEXT("CTF") }, { TEXT("xvehiclectfgame"), TEXT("CTF") }, { TEXT("xbombingrun"), TEXT("BR") },
			{ TEXT("xdoubledom"), TEXT("DOM") }, { TEXT("onsonslaughtgame"), TEXT("ONS") }, { TEXT("asgameinfo"), TEXT("AS") },
			{ TEXT("xlastmanstandinggame"), TEXT("LMS") }, { TEXT("xmutantgame"), TEXT("MUT") }, { TEXT("invasion"), TEXT("INV") },
			{ TEXT("xdeathmatch"), TEXT("DM") },
		};
		for (const FMap& M : Table)
		{
			if (C.EndsWith(M.Suffix))
			{
				return M.Mode;
			}
		}
		// wrappers and modded game types (3SPN ArenaMaster / TeamArenaMaster / Freon, UTComp, Jailbreak ...): the
		// closest base mode by the class name
		struct FPart { const TCHAR* Part; const TCHAR* Mode; };
		static const FPart Parts[] = {
			{ TEXT("ctf"), TEXT("CTF") }, { TEXT("bombingrun"), TEXT("BR") }, { TEXT("doubledom"), TEXT("DOM") }, { TEXT("domination"), TEXT("DOM") },
			{ TEXT("onslaught"), TEXT("ONS") }, { TEXT("assault"), TEXT("AS") }, { TEXT("invasion"), TEXT("INV") }, { TEXT("mutant"), TEXT("MUT") },
			{ TEXT("lastmanstanding"), TEXT("LMS") }, { TEXT("teamarenamaster"), TEXT("TDM") }, { TEXT("freon"), TEXT("TDM") },
			{ TEXT("jailbreak"), TEXT("TDM") }, { TEXT("clanarena"), TEXT("TDM") }, { TEXT("teamgame"), TEXT("TDM") },
			{ TEXT("arenamaster"), TEXT("DM") }, { TEXT("deathmatch"), TEXT("DM") },
		};
		for (const FPart& P : Parts)
		{
			if (C.Contains(P.Part))
			{
				return P.Mode;
			}
		}
		// unknown (modded) game types: by the map's prefix, else deathmatch
		const FString Prefix = MapName.Left(MapName.Find(TEXT("-"))).ToUpper();
		if (Prefix == TEXT("VCTF"))
		{
			return TEXT("CTF");
		}
		for (const TCHAR* Known : { TEXT("CTF"), TEXT("BR"), TEXT("DOM"), TEXT("ONS"), TEXT("AS") })
		{
			if (Prefix == Known)
			{
				return Known;
			}
		}
		return TEXT("DM");
	}

	UWorld* FindGameWorld()
	{
		if (!GEngine)
		{
			return nullptr;
		}
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (Ctx.World() && (Ctx.WorldType == EWorldType::Game || Ctx.WorldType == EWorldType::PIE))
			{
				return Ctx.World();
			}
		}
		return nullptr;
	}

	void Fail(const FString& Message)
	{
		GLastError = Message;
		UE_LOG(LogUE2Net, Warning, TEXT("%s"), *Message);
		if (GConnection && GConnection->IsOpen())
		{
			GConnection->Close(Message);
		}
	}

	void ContinueWelcome();

	void OnWelcome()
	{
		// missing packages are downloaded (and maps / resources converted) first; JOIN waits for them
		GDownloader = MakeUnique<FUE2NetDownloader>(*GConnection);
		if (GDownloader->Start())
		{
			return; // Tick continues with ContinueWelcome when the downloader is done
		}
		ContinueWelcome();
	}

	/**
	 * Is our converted copy of the map the server's map? The server names it by GUID (its USES entry); the converter
	 * writes the GUID it converted into map.json ("package_guid"). Caches from before that field: the install's file
	 * of that name is what was converted (downloaded maps are converted from the server's own version anyway).
	 */
	bool ConvertedMapMatches(FUE2NetConnection& C, FString& OutWhy)
	{
		const FString MapName = C.GetMapName();
		const FUE2PackageInfo* Server = nullptr;
		for (const FUE2PackageInfo& P : C.GetPackageMap().GetList())
		{
			if (P.Name.Equals(MapName, ESearchCase::IgnoreCase))
			{
				Server = &P;
			}
		}
		if (!Server || !Server->Guid.IsValid())
		{
			return true;
		}
		const FString ServerGuid = UE2GuidToString(Server->Guid);
		// package_guid is near the top of map.json: the first 4 KB are enough
		FString Head;
		{
			TUniquePtr<FArchive> Ar(IFileManager::Get().CreateFileReader(*(ArenaRuntimeMap::GetMapDir(MapName) / TEXT("map.json"))));
			if (Ar)
			{
				TArray<uint8> Bytes;
				Bytes.SetNumZeroed(int32(FMath::Min<int64>(Ar->TotalSize(), 4096)));
				Ar->Serialize(Bytes.GetData(), Bytes.Num());
				FFileHelper::BufferToString(Head, Bytes.GetData(), Bytes.Num());
			}
		}
		FString Converted;
		const int32 At = Head.Find(TEXT("\"package_guid\""));
		if (At != INDEX_NONE)
		{
			FString Rest = Head.Mid(At + 14);
			int32 Q1 = INDEX_NONE, Q2 = INDEX_NONE;
			if (Rest.FindChar(TEXT('"'), Q1) && Rest.Mid(Q1 + 1).FindChar(TEXT('"'), Q2))
			{
				Converted = Rest.Mid(Q1 + 1, Q2);
			}
		}
		if (Converted.IsEmpty())
		{
			// an older cache: the install's map of that name (if any) is what it was converted from
			const FString Install = ArenaContent::FindUT2004Install();
			FUE2PackageHeader H;
			if (!Install.IsEmpty() && UE2ReadPackageHeader(Install / TEXT("Maps") / (MapName + TEXT(".ut2")), H))
			{
				Converted = UE2GuidToString(H.Guid);
			}
		}
		if (Converted.IsEmpty() || Converted.Equals(ServerGuid, ESearchCase::IgnoreCase))
		{
			return true;
		}
		OutWhy = FString::Printf(TEXT("The server's %s is another version than the converted one (GUID %s, ours %s)"), *MapName, *ServerGuid, *Converted);
		return false;
	}

	/**
	 * The server's map cannot be shown (Error says why). Joining: the join fails with that message (a connection that
	 * never shows anything looks like a hang). During a map change the loading screen says why and the player leaves from
	 * there; -UE2NetDecodeOnly (test hook) joins anyway without a world, so the game state still arrives.
	 */
	void JoinWithoutMap(FUE2NetConnection& C, const FString& Error)
	{
		bool bDecodeOnly = bChangingMap;
#if !UE_BUILD_SHIPPING
		bDecodeOnly |= FParse::Param(FCommandLine::Get(), TEXT("UE2NetDecodeOnly"));
#endif
		if (!bDecodeOnly)
		{
			Fail(Error);
			return;
		}
		GLastError = Error;
		GMapChangeError = bChangingMap ? GLastError : FString();
		UE_LOG(LogUE2Net, Warning, TEXT("%s: joining without a map (decode only)"), *Error);
		bWaitingForMap = false;
		GJoinedTime = FPlatformTime::Seconds();
		C.SendJoin();
	}

	void ContinueWelcome()
	{
		const TArray<FString> Failed = MoveTemp(GDownloader->Failed);
		const FString ConversionProblem = MoveTemp(GDownloader->MapConversionProblem);
		GDownloader.Reset();
		FUE2NetConnection& C = *GConnection;
		FArenaLayoutInfo Info;
		FString Mismatch;
		if (AArenaLevelBuilder::FindLayout(C.GetMapName(), Info) && !ConvertedMapMatches(C, Mismatch))
		{
			// same name, another map: showing ours would put the player in the wrong level
			JoinWithoutMap(C, Mismatch);
			return;
		}
		if (!AArenaLevelBuilder::FindLayout(C.GetMapName(), Info))
		{
			// no converted copy of the map: the converter could not make one (it says why), or the map could not be
			// downloaded
			const FString Problem = ConversionProblem.IsEmpty() ? UE2NetDownload::GetMapProblem(C.GetMapName()) : ConversionProblem;
			const FUE2PackageMap& Map = C.GetPackageMap();
			const int32 Index = Map.FindPackage(C.GetMapName());
			const bool bHaveMap = Map.GetList().IsValidIndex(Index) && Map.GetList()[Index].bGuidMatch;
			const FString Why = !Problem.IsEmpty() ? Problem
				: bHaveMap ? FString(TEXT("The matching map file is present, but its playable layout is unavailable."))
				: FString::Printf(TEXT("The map is not in your UT2004 install and could not be downloaded from the server%s."),
					Failed.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *FString::Join(Failed, TEXT(", "))));
			JoinWithoutMap(C, FString::Printf(TEXT("Cannot show the server's map %s: %s"), *C.GetMapName(), *Why));
			return;
		}
		UWorld* World = FindGameWorld();
		if (!World)
		{
			Fail(TEXT("No game world to load the map into"));
			return;
		}
		const FString Mode = ModeForGameClass(C.GetGameClass(), C.GetMapName());
		const FString Options = FString::Printf(TEXT("Mode=%s?Layout=%s?Bots=0?Time=0?Goal=0?SpectatorOnly=1?UE2Net=1"), *Mode, *Info.Id);
		const FString Level = AArenaLevelBuilder::GetLevelForLayout(Info.Id);
		UE_LOG(LogUE2Net, Log, TEXT("Loading %s for %s: %s?%s"), *C.GetMapName(), *C.GetAddressString(), *Level, *Options);
		bWaitingForMap = true;
		UGameplayStatics::OpenLevel(World, FName(*Level), true, Options);
	}

	void OnPreLoadMap(const FString& MapName)
	{
		// a map load while joined that is not the server's map we opened: the player leaves (the menu, a local match, the
		// disconnect command). Close now, as UE2's Browse closes the connection before it loads the next level: a load
		// takes seconds and the server keeps the player in the game until the close arrives.
		if (bWaitingForMap || !GConnection || !GConnection->IsOpen())
		{
			return;
		}
		ResetNetWorld();
		GConnection->Close(TEXT(""));
	}

	/** The classes that the packages of a server's mods bring along and that shoot, hit or are seen. */
	TArray<FString> GetModClasses(const FUE2PackageMap& Map)
	{
		TArray<FString> Classes;
		for (const FUE2PackageInfo& Info : Map.GetList())
		{
			if (!Info.bFound || UE2NetModWeapons::IsStockClass(Info.Name) || !FPaths::GetExtension(Info.LocalPath).Equals(TEXT("u"), ESearchCase::IgnoreCase))
			{
				continue;
			}
			FUSLinker* Package = Info.ScriptLinker ? Info.ScriptLinker : FUSRuntime::Get().LoadPackage(FName(*Info.Name));
			for (int32 i = 0; Package && i < Package->NumExports(); ++i)
			{
				FUSObject* Class = Package->IsTopLevelClass(i) ? Package->GetExport(i) : nullptr;
				if (Class)
				{
					Classes.Add(Class->GetPathName());
				}
			}
		}
		return Classes;
	}

	void OnPostLoadMap(UWorld* World)
	{
		if (!World || !GConnection || !GConnection->IsOpen())
		{
			return;
		}
		if (!World->URL.HasOption(TEXT("UE2Net")))
		{
			// the player left the server's map (menu, another match)
			bWaitingForMap = false;
			ResetNetWorld();
			GConnection->Close(TEXT(""));
			return;
		}
		if (bWaitingForMap)
		{
			bWaitingForMap = false;
			ArenaEffectPreload::Load(*World, GetModClasses(GConnection->GetPackageMap()));
			GJoinedTime = FPlatformTime::Seconds();
			GNetWorld = MakeUnique<FUE2NetWorld>(*GConnection, World);
			GNetPlay = MakeUnique<FUE2NetPlay>(*GConnection, World);
			GNetScriptHUD = MakeUnique<FUE2NetScriptHUD>(*GConnection, World);
			GMapVote = MakeUnique<FUE2NetMapVote>(*GConnection);
			GPlayerAgreement = MakeUnique<FUE2NetPlayerAgreement>(*GConnection);
			bChangingMap = false;
			GTravelMap.Reset();
			GMapChangeError.Reset();
			GConnection->SendJoin();
		}
	}

	bool Tick(float DeltaTime)
	{
		// -UE2Connect=host:port: join once the game is up (test hook)
		if (!bAutoConnectDone && FindGameWorld())
		{
			bAutoConnectDone = true;
			FString Address;
			if (FParse::Value(FCommandLine::Get(), TEXT("UE2Connect="), Address))
			{
				ArenaNet::JoinServer(Address);
			}
			if (FParse::Value(FCommandLine::Get(), TEXT("UE2Demo="), Address))
			{
				ArenaNet::PlayDemo(Address);
			}
		}
		if (GReconnectTime > 0.0 && FPlatformTime::Seconds() >= GReconnectTime)
		{
			GReconnectTime = 0.0;
			// JoinServer starts a fresh join; this one is still the map change
			const FString TravelMap = GTravelMap;
			ArenaNet::JoinServer(GReconnectAddress);
			bChangingMap = true;
			GTravelMap = TravelMap;
		}
		if (GConnection)
		{
			GConnection->Tick(FPlatformTime::Seconds());
			if (GConnection->GetDemo() && !GConnection->IsOpen())
			{
				// a demo that is over, or was stopped: back to the main menu
				UWorld* const Shown = GNetWorld ? GNetWorld->GetWorld() : nullptr;
				ResetNetWorld();
				GConnection.Reset();
				if (Shown)
				{
					UGameplayStatics::OpenLevel(Shown, FName(TEXT("/Game/Maps/MainMenu")), true, TEXT("game=Menu"));
				}
				return true;
			}
			if (GNetWorld)
			{
				if (!GNetWorld->GetWorld() || !GConnection->IsOpen())
				{
					ResetNetWorld();
				}
				else
				{
					GNetWorld->Tick(DeltaTime);
					if (GNetPlay)
					{
						GNetPlay->Tick(DeltaTime);
					}
					if (GConnection && GConnection->Recorder)
					{
						GConnection->Recorder->Tick(FPlatformTime::Seconds(), [](FUE2DemoRecorder::FOwn& Own) { if (GNetPlay) { GNetPlay->GetOwn(Own); } });
					}
					if (GNetScriptHUD)
					{
						GNetScriptHUD->Tick(DeltaTime);
					}
				}
			}
			if (GDownloader)
			{
				if (!GConnection->IsOpen())
				{
					GDownloader.Reset();
				}
				else
				{
					GDownloader->Tick(FPlatformTime::Seconds());
					if (GDownloader->IsDone())
					{
						ContinueWelcome();
					}
				}
			}
#if !UE_BUILD_SHIPPING
			// -UE2NetTestMapVote=<map>: once the server counts the map vote down and the map list is complete, vote for
			// that map in the current game type (test hook for Net/UE2NetMapVote.h)
			FString VoteFor;
			static const UObject* VotedIn = nullptr; // one try per map
			if (GMapVote && GMapVote->IsAvailable() && GNetWorld && VotedIn != GNetWorld->GetWorld() && GMapVote->GetSecondsLeft() >= 0
				&& GMapVote->GetMaps().Num() >= GMapVote->GetMapCount() && FParse::Value(FCommandLine::Get(), TEXT("UE2NetTestMapVote="), VoteFor))
			{
				VotedIn = GNetWorld->GetWorld();
				const int32 Map = GMapVote->GetMaps().IndexOfByPredicate([&](const FUE2NetMapVote::FMap& M) { return M.Name.Equals(VoteFor, ESearchCase::IgnoreCase); });
				if (!GMapVote->SendVote(Map, GMapVote->GetCurrentGameConfig()))
				{
					UE_LOG(LogUE2Net, Warning, TEXT("UE2NetTestMapVote: cannot vote for %s (%d maps)"), *VoteFor, GMapVote->GetMaps().Num());
				}
			}
#endif
			// -UE2NetViewPlayer: once joined, ask the server to let our spectator follow a player (test hook; the
			// followed pawn then stays relevant, and it exercises client -> server function calls)
			static double LastView = 0.0;
			const double Now = FPlatformTime::Seconds();
			if (GConnection->GetState() == FUE2NetConnection::EState::Joined && GJoinedTime > 0.0 && Now - GJoinedTime > 3.0
				&& Now - LastView > 20.0 && FParse::Param(FCommandLine::Get(), TEXT("UE2NetViewPlayer")))
			{
				if (const int32 Ch = GConnection->FindPlayerControllerChannel())
				{
					LastView = Now;
					GConnection->SendFunction(Ch, TEXT("ServerViewNextPlayer"), {});
				}
			}
		}
#if !UE_BUILD_SHIPPING
		AutomationFallback();
#endif
		return true;
	}

#if !UE_BUILD_SHIPPING
	/**
	 * -AutoScreenshot / -AutoQuit from the net ticker, for test runs where no match world ever loads (a rejected join
	 * or a long download leaves us on the menu, where AArenaGameMode's automation never runs). Fires only while no
	 * match game mode is active, so it never doubles up with the match's own handling.
	 */
	void AutomationFallback()
	{
		static bool bInit = false;
		static double StartTime = 0.0;
		static TArray<float> ShotTimes;
		static float QuitTime = -1.f;
		if (!bInit)
		{
			bInit = true;
			StartTime = FPlatformTime::Seconds();
			FString Shots;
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
		if (ShotTimes.Num() == 0 && QuitTime < 0.f)
		{
			return;
		}
		// let AArenaGameMode handle it whenever a match world is up
		UWorld* World = FindGameWorld();
		const float Now = float(FPlatformTime::Seconds() - StartTime);
		if (World && World->GetAuthGameMode() && World->GetAuthGameMode()->IsA(AArenaGameMode::StaticClass()))
		{
			if (!World->IsPaused() || ShotTimes.Num() == 0) // (its clock stands then)
			{
				while (ShotTimes.Num() > 0 && Now >= ShotTimes[0])
				{
					ShotTimes.RemoveAt(0);
				}
				return;
			}
		}
		if (ShotTimes.Num() > 0 && Now >= ShotTimes[0])
		{
			ShotTimes.RemoveAt(0);
			const FString File = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Screenshots") / FString::Printf(TEXT("auto_%03d.png"), FMath::RoundToInt(Now)));
			UE_LOG(LogUE2Net, Log, TEXT("AutoScreenshot (no match world): %s"), *File);
			FScreenshotRequest::RequestScreenshot(File, false, false);
		}
		if (QuitTime > 0.f && Now >= QuitTime)
		{
			QuitTime = -1.f;
			UE_LOG(LogUE2Net, Log, TEXT("AutoQuit (no match world): fail code \"%s\", status \"%s\""), *GLastFailCode, *GLastError);
			if (GEngine)
			{
				GEngine->Exec(World, TEXT("quit"));
			}
			FPlatformMisc::RequestExit(false);
		}
	}
#endif

	void Register()
	{
		GTickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateStatic(&Tick), 0.f);
		FCoreUObjectDelegates::PreLoadMap.AddStatic(&OnPreLoadMap);
		FCoreUObjectDelegates::PostLoadMapWithWorld.AddStatic(&OnPostLoadMap);
		// every way out ends with the close a stock client sends: quit, SIGTERM/SIGINT and the window's close button
		// (a requested exit, OnPreExit), and a crash (the error handler: the close packet alone)
		FCoreDelegates::OnPreExit.AddStatic([]() { ArenaNet::LeaveServer(); });
		FCoreDelegates::OnHandleSystemError.AddStatic([]()
		{
			if (GConnection)
			{
				GConnection->SendEmergencyClose();
			}
		});
#if PLATFORM_LINUX
		// SDL ends the process at once (a forced exit, no OnPreExit) when the last window is closed; without the quit the
		// engine closes the window and exits normally (UGameEngine: "All Windows Closed")
		SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
#endif
	}

	FDelayedAutoRegisterHelper GRegister(EDelayedRegisterRunPhase::EndOfEngineInit, &Register);
}

namespace ArenaNet
{
	bool JoinServer(const FString& Address)
	{
		using namespace UE2NetJoinLocal;
		FUE2NetConnection::FSettings S;
		if (Address.StartsWith(TEXT("demo:")))
		{
			S.DemoFile = Address.Mid(5);
			S.Host = FPaths::GetBaseFilename(S.DemoFile);
			S.bSpectator = true;
		}
		else if (!ParseServerURL(Address, S))
		{
			UE_LOG(LogUE2Net, Warning, TEXT("JoinServer: bad address \"%s\""), *Address);
			return false;
		}
		LeaveServer();
		GLastError.Reset();
		GServerMessage.Reset();
		UE2NetDownload::ClearJoinNotice();
		bServerTravel = false;
		bChangingMap = false;
		GTravelMap.Reset();
		GMapChangeError.Reset();
		GCurrentURL = Address;
		S.bTrace = FParse::Param(FCommandLine::Get(), TEXT("UE2NetTrace"));
		S.bTraceBits = FParse::Param(FCommandLine::Get(), TEXT("UE2NetTraceBits"));
		ApplyStatsSettings(S);
		GConnection = MakeUnique<FUE2NetConnection>();
		GConnection->OnWelcome = &OnWelcome;
		GConnection->OnClosed = [](const FString& Reason)
		{
			if (bServerTravel && GConnection)
			{
				// UE2 servers change maps by sending every client ClientTravel and closing the connections; clients then
				// connect again (the server needs a few seconds to load the next map: HELLO is resent until it answers)
				bServerTravel = false;
				GReconnectAddress = GCurrentURL;
				GReconnectTime = FPlatformTime::Seconds() + 2.0;
				UE_LOG(LogUE2Net, Log, TEXT("Map change: reconnecting to %s"), *GReconnectAddress);
				return;
			}
			if (!GServerMessage.IsEmpty())
			{
				// the server said why before it closed (PlayerController.ClientNetworkMessage, e.g. a player agreement declined)
				GLastError = GServerMessage;
			}
			else if (!Reason.IsEmpty())
			{
				GLastError = Reason;
			}
			GLastFailCode = GConnection ? GConnection->GetCloseFailCode() : FString();
		};
		GConnection->OnFunctionCall = [](const FUE2NetActor& Actor, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
		{
			if (Function && Function->Name == TEXT("ClientNetworkMessage") && Params.Num() > 1 && !Params[1].Value.S.IsEmpty())
			{
				// PlayerController.ClientNetworkMessage(ParamA, ParamB): the stock client shows ParamB in a message box
				// ("AC_Kicked": "You must accept the agreement to play on this server")
				GServerMessage = Params[1].Value.S;
				UE_LOG(LogUE2Net, Log, TEXT("Server message (%s): %s"), *Params[0].Value.S, *GServerMessage);
			}
			if (Function && Function->Name == TEXT("ClientTravel") && !GConnection->GetDemo())
			{
				bServerTravel = true;
				bChangingMap = true;
				// "DM-RANKIN" or a map vote's "DM-Rankin?Game=XGame.xDeathMatch?Mutator=...": the map name
				GTravelMap = Params.Num() > 0 ? Params[0].Value.S : FString();
				GTravelMap.Split(TEXT("?"), &GTravelMap, nullptr);
				GMapChangeError.Reset();
			}
			if (GNetScriptHUD && GMapVote && FUE2NetScriptHUD::IsScriptVotingTest())
			{
				GNetScriptHUD->FunctionCall(Actor, Function, Params); // test hook: xVoting's info runs in the mirror too
			}
			if (GMapVote && GMapVote->FunctionCall(Actor, Function, Params))
			{
				return; // map voting (Net/UE2NetMapVote.h)
			}
			if (GPlayerAgreement && GPlayerAgreement->FunctionCall(Actor, Function, Params))
			{
				return; // the server's player agreement (Net/UE2NetPlayerAgreement.h)
			}
			if (GNetScriptHUD)
			{
				GNetScriptHUD->FunctionCall(Actor, Function, Params); // ClientSetHUD only; the call goes on to ours too
			}
			if (GNetPlay && GNetPlay->FunctionCall(Actor, Function, Params))
			{
				return; // our own pawn's movement, possession and weapons (Net/UE2NetPlay.h)
			}
			if (GNetWorld)
			{
				GNetWorld->FunctionCall(Actor, Function, Params);
			}
		};
		// step 3: the world layer turns the replicated actors into ours (Net/UE2NetWorld.h)
		GConnection->OnActorOpened = [](const FUE2NetActor& Actor)
		{
			if (GNetPlay)
			{
				GNetPlay->ActorOpened(Actor);
			}
			if (GNetWorld)
			{
				GNetWorld->ActorOpened(Actor);
			}
			if (GNetScriptHUD)
			{
				GNetScriptHUD->ActorOpened(Actor);
			}
			if (GMapVote)
			{
				GMapVote->ActorOpened(Actor);
			}
		};
		GConnection->OnInitialBunchComplete = [](const FUE2NetActor& Actor)
		{
			if (GNetScriptHUD) GNetScriptHUD->InitialBunchComplete(Actor);
		};
		GConnection->OnActorUpdated = [](const FUE2NetActor& Actor, const TArray<FString>& Changed)
		{
			if (Changed.IsEmpty())
			{
				// A function also gets a PostNetReceive callback in UE2.
				if (GNetScriptHUD) GNetScriptHUD->ActorUpdated(Actor, Changed);
				return;
			}
			if (GNetPlay)
			{
				GNetPlay->ActorUpdated(Actor, Changed);
			}
			if (GNetWorld)
			{
				GNetWorld->ActorUpdated(Actor, Changed);
			}
			if (GNetScriptHUD)
			{
				GNetScriptHUD->ActorUpdated(Actor, Changed);
			}
			if (GMapVote)
			{
				GMapVote->ActorUpdated(Actor, Changed);
			}
		};
		GConnection->OnActorClosed = [](const FUE2NetActor& Actor)
		{
			if (GNetPlay)
			{
				GNetPlay->ActorClosed(Actor);
			}
			if (GNetWorld)
			{
				GNetWorld->ActorClosed(Actor);
			}
			if (GNetScriptHUD)
			{
				GNetScriptHUD->ActorClosed(Actor);
			}
			if (GMapVote)
			{
				GMapVote->ActorClosed(Actor);
			}
			if (GPlayerAgreement)
			{
				GPlayerAgreement->ActorClosed(Actor);
			}
		};
		FString Err;
		if (!GConnection->Connect(S, Err))
		{
			Fail(FString::Printf(TEXT("Cannot connect to %s: %s"), *Address, *Err));
			GConnection.Reset();
			return false;
		}
		return true;
	}

	bool PlayDemo(const FString& Name)
	{
		const FString File = UE2Demo::Find(Name);
		if (File.IsEmpty())
		{
			UE_LOG(LogUE2Net, Warning, TEXT("There is no demo %s"), *Name);
			return false;
		}
		return JoinServer(TEXT("demo:") + File);
	}

	TArray<FString> GetMissingPackages(const UE2Demo::FHeader& Header)
	{
		FUE2PackageMap Packages;
		for (const UE2Demo::FPackage& It : Header.Packages)
		{
			Packages.AddUses(FString::Printf(TEXT("GUID=%s PKG=%s FLAGS=0 SIZE=0 GEN=%d"), *UE2GuidToString(It.Guid), *It.Name, It.Generation));
		}
		Packages.MatchLocalPackages();
		return Packages.GetMissing();
	}

	bool IsRecordingDemo()
	{
		using namespace UE2NetJoinLocal;
		return (GConnection && GConnection->Recorder) || FUE2Server::IsRecording();
	}

	bool RecordDemo(UWorld* World, const FString& Name, FString& OutText)
	{
		using namespace UE2NetJoinLocal;
		if (IsRecordingDemo())
		{
			OutText = TEXT("A demo is being recorded already");
			return false;
		}
		if (!World || IsPlayingDemo())
		{
			OutText = TEXT("There is nothing to record here");
			return false;
		}
		const FString File = UE2Demo::MakeFile(Name);
		const APlayerController* const Own = World->GetFirstPlayerController();
		const FString Recorder = Own && Own->PlayerState ? Own->PlayerState->GetPlayerName() : FString(TEXT("Player"));
		FString Error;
		bool bDone = false;
		if (GConnection && GConnection->GetState() == FUE2NetConnection::EState::Joined && ArenaUE2World::IsUE2NetWorld(World))
		{
			const TSharedPtr<FUE2DemoRecorder> Its = MakeShared<FUE2DemoRecorder>(*GConnection);
			bDone = Its->Start(File, GConnection->GetSettings().PlayerName, Error);
			if (bDone)
			{
				GConnection->Recorder = Its;
			}
		}
		else if (World->GetAuthGameMode<AArenaGameMode>() && World->GetGameState<AArenaGameState>())
		{
			bDone = FUE2Server::RecordDemo(World, File, Recorder, Error);
		}
		else
		{
			Error = TEXT("no game is running");
		}
		OutText = bDone ? FString::Printf(TEXT("Demo recording started to %s"), *FPaths::GetCleanFilename(File)) : FString::Printf(TEXT("The demo can't be recorded: %s"), *Error);
		UE_LOG(LogUE2Net, Log, TEXT("%s (%s)"), *OutText, *File);
		return bDone;
	}

	bool StopDemo(FString& OutText)
	{
		using namespace UE2NetJoinLocal;
		const bool bWas = IsRecordingDemo();
		if (GConnection)
		{
			GConnection->Recorder.Reset();
		}
		FUE2Server::StopDemo();
		OutText = bWas ? TEXT("Demo recording stopped") : TEXT("No demo is being recorded");
		return bWas;
	}

	bool IsPlayingDemo()
	{
		return IsConnectedToServer() && UE2NetJoinLocal::GConnection->GetDemo();
	}

	bool OpenDemoMenu()
	{
		return IsPlayingDemo() && UE2NetJoinLocal::GNetScriptHUD && UE2NetJoinLocal::GNetScriptHUD->OpenDemoMenu();
	}

	void LeaveServer()
	{
		using namespace UE2NetJoinLocal;
		bWaitingForMap = false;
		GReconnectTime = 0.0;
		bChangingMap = false;
		GTravelMap.Reset();
		GMapChangeError.Reset();
		UE2NetDownload::ClearJoinNotice();
		GDownloader.Reset();
		ResetNetWorld();
		if (GConnection)
		{
			if (GConnection->IsOpen())
			{
				GConnection->Close(TEXT(""));
			}
			GConnection.Reset();
		}
	}

	bool IsConnectedToServer()
	{
		return UE2NetJoinLocal::GConnection && UE2NetJoinLocal::GConnection->IsOpen();
	}

	bool IsOnServer(const FString& Address)
	{
		using namespace UE2NetJoinLocal;
		return GCurrentURL == Address && (IsConnectedToServer() || GReconnectTime > 0.0);
	}

	FString FindSpawnBlockingAntiCheat(const FString& Text)
	{
		// AntiTCC names itself in the server details (Mutator MutAntiTCCFinal, "Anti TCC version") and holds new
		// players until its client-side checks complete.
		if (Text.Contains(TEXT("AntiTCC"), ESearchCase::IgnoreCase) || Text.Contains(TEXT("Anti TCC"), ESearchCase::IgnoreCase))
		{
			return TEXT("AntiTCC");
		}
		return FString();
	}

	FString GetSpectatorBarText(const UWorld* World, bool bOnlyNews)
	{
		using namespace UE2NetJoinLocal;
		if (!World || !World->URL.HasOption(TEXT("UE2Net")))
		{
			return FString();
		}
		if (GReconnectTime > 0.0)
		{
			return FString::Printf(TEXT("The server is changing maps, reconnecting to %s..."), *GReconnectAddress);
		}
		// packages left out of this join (missing or another version), on its own line so the bar stays readable
		const FString Notice = UE2NetDownload::GetJoinNotice();
		const FString NoticeLine = Notice.IsEmpty() ? FString() : TEXT("\n") + Notice;
		if (GConnection && GConnection->GetState() == FUE2NetConnection::EState::Joined && GNetPlay && GNetPlay->IsPlaying() && !GNetPlay->HasChosenToWatch())
		{
			// playing: the HUD's own lines ("You died. Press Fire to respawn!"); before the first spawn, how to join. Round
			// games (3SPN, Freon) spawn players who join mid-round only when the next round starts.
			if (GNetPlay->HasSpawned())
			{
				return FString();
			}
			if (!GConnection->GetAdmissionNotice().IsEmpty())
			{
				return GConnection->GetAdmissionNotice() + NoticeLine;
			}
			if (GNetScriptHUD && GNetScriptHUD->HasStoppedAntiTCCSecurity())
			{
				return FString(TEXT("AntiTCC's client script stopped. See the client log for details.")) + NoticeLine;
			}
			if (GPlayerAgreement && GPlayerAgreement->IsOpen())
			{
				// PlayerAgreementManager.setup holds us as a spectator until we answer
				return FString(TEXT("Accept the server's player agreement to play - it keeps you spectating until then")) + NoticeLine;
			}
			if (GNetPlay->IsHeldAsSpectator())
			{
				// the server made us a spectator (bOnlySpectator) and has not let us in yet
				return FString(TEXT("The server keeps you spectating for now - Fire joins once it lets you play")) + NoticeLine;
			}
			if (bOnlyNews)
			{
				return Notice;
			}
			const AArenaGameState* GS = World->GetGameState<AArenaGameState>();
			if (GS && GS->Phase == EArenaMatchPhase::Countdown && GNetPlay->HasRequestedRestart())
			{
				// before the match: Fire was our ready signal; the server starts the match (StartupMessage: waiting for
				// other players / ready signals, the count down)
				return FString(TEXT("You are READY - waiting for the match to begin")) + NoticeLine;
			}
			return (GNetPlay->IsWaitingForRound() ? FString(TEXT("You join when the next round starts - Fire: view a player, Alt-Fire: free camera"))
				: FString(TEXT("Press Fire to join the match"))) + NoticeLine;
		}
		if (GConnection && GConnection->GetState() == FUE2NetConnection::EState::Joined)
		{
			if (bOnlyNews)
			{
				return Notice;
			}
			// a plain dash: the UT2004 HUD fonts have no em dash. Following a player, the HUD shows "Now viewing" instead.
			const FString Server = GNetWorld && !GNetWorld->GetServerName().IsEmpty() ? GNetWorld->GetServerName() : GConnection->GetAddressString();
			return FString::Printf(TEXT("Spectating %s - Fire: view a player, Alt-Fire: free camera"), *Server) + NoticeLine;
		}
		if (GDownloader && GConnection && GConnection->IsOpen())
		{
			return GDownloader->DescribeStatus();
		}
		return (GConnection ? GConnection->DescribeStatus() : GLastError) + NoticeLine;
	}

	bool IsRoundOver(const UWorld* World, FString& OutText)
	{
		using namespace UE2NetJoinLocal;
		OutText.Reset();
		const FUE2NetWorld* Shown = FUE2NetWorld::Get();
		if (!World || !World->URL.HasOption(TEXT("UE2Net")) || !GNetPlay || !GNetPlay->IsMatchOver())
		{
			return false;
		}
		OutText = Shown ? Shown->GetRoundWinner() : nullptr;
		return true;
	}

	FString GetModStatusText(const UWorld* World)
	{
		using namespace UE2NetJoinLocal;
		if (!World || !World->URL.HasOption(TEXT("UE2Net")) || !GNetPlay)
		{
			return FString();
		}
		return GNetPlay->GetModStatusText();
	}

	bool GetJoinProgress(FString& OutText, float& OutFraction)
	{
		using namespace UE2NetJoinLocal;
		if (!GDownloader || !GConnection || !GConnection->IsOpen())
		{
			return false;
		}
		OutText = GDownloader->DescribeStatus();
		OutFraction = GDownloader->GetProgress();
		return !OutText.IsEmpty();
	}

	FString GetConnectionStatus()
	{
		using namespace UE2NetJoinLocal;
		const FString Notice = UE2NetDownload::GetJoinNotice();
		const FString NoticeSuffix = Notice.IsEmpty() ? FString() : TEXT(" | ") + Notice;
		if (GConnection && GConnection->IsOpen())
		{
			return (GDownloader ? GDownloader->DescribeStatus() : GConnection->DescribeStatus()) + NoticeSuffix;
		}
		return GLastError + NoticeSuffix;
	}

	FString GetLastFailCode()
	{
		return UE2NetJoinLocal::GLastFailCode;
	}

	bool NeedsStatsPrompt()
	{
		return UE2NetJoinLocal::GLastFailCode == TEXT("NEEDSTATS");
	}

	bool GetStatsPrompt(FString& OutHeader, FString& OutDescription, FString& OutYes, FString& OutNo)
	{
		// UT2004's own UT2K4StatsPrompt texts, from GUI2K4.int at runtime (not hard-coded)
		OutHeader = ArenaGUI2K4::Loc(TEXT("GUI2K4"), TEXT("UT2K4StatsPrompt"), TEXT("PromptHeader.Caption"),
			TEXT("This server has UT2004 stats ENABLED!"));
		OutDescription = ArenaGUI2K4::Loc(TEXT("GUI2K4"), TEXT("UT2K4StatsPrompt"), TEXT("PromptDesc.Caption"),
			TEXT("You will only be able to join this server by turning on \"Track Stats\" and setting a unique Stats Username and Password."));
		// UT2004 writes paragraph breaks as "||"
		OutDescription.ReplaceInline(TEXT("||"), TEXT("\n\n"));
		OutYes = ArenaGUI2K4::Loc(TEXT("GUI2K4"), TEXT("UT2K4StatsPrompt"), TEXT("YesButton.Caption"), TEXT("YES"));
		OutNo = ArenaGUI2K4::Loc(TEXT("GUI2K4"), TEXT("UT2K4StatsPrompt"), TEXT("NoButton.Caption"), TEXT("NO"));
		return true;
	}

	bool GetMapChangeStatus(const UWorld* World, FString& OutTitle, FString& OutDetail, float& OutFraction)
	{
		using namespace UE2NetJoinLocal;
		if (World && World->URL.HasOption(TEXT("FilmFirst")) && ArenaScriptHost::IsFilmOver())
		{
			// (the map's film is over, and the match that follows it isn't there yet)
			OutTitle = FString::Printf(TEXT("Loading %s"), *AArenaLevelBuilder::GetMapNameFromLayoutId(World->URL.GetOption(TEXT("Layout="), TEXT(""))));
			OutDetail = ArenaScriptHost::GetStatus();
			OutFraction = -1.f;
			return true;
		}
		if (!bChangingMap || !World || !World->URL.HasOption(TEXT("UE2Net")))
		{
			return false;
		}
		// the server names the map upper case (ClientTravel); its WELCOME has the file's own spelling
		FString Map = GTravelMap;
		if (GConnection && GConnection->GetMapName().Equals(Map, ESearchCase::IgnoreCase))
		{
			Map = GConnection->GetMapName();
		}
		OutTitle = Map.IsEmpty() ? FString(TEXT("Changing maps")) : FString::Printf(TEXT("Loading %s"), *Map);
		OutFraction = -1.f;
		const TCHAR* Leave = TEXT("Press Esc and choose Disconnect to leave the server.");
		if (!GMapChangeError.IsEmpty())
		{
			OutTitle = Map.IsEmpty() ? FString(TEXT("The next map cannot be shown")) : FString::Printf(TEXT("%s cannot be shown"), *Map);
			OutDetail = GMapChangeError + TEXT("\n") + Leave;
		}
		else if (GReconnectTime > 0.0)
		{
			OutDetail = FString::Printf(TEXT("The server is changing maps, reconnecting to %s..."), *GReconnectAddress);
		}
		else if (GConnection && GConnection->IsOpen() && GDownloader)
		{
			OutDetail = GDownloader->DescribeStatus();
			OutFraction = FMath::Clamp(GDownloader->GetProgress(), 0.f, 1.f);
		}
		else if (GConnection && GConnection->IsOpen())
		{
			OutDetail = bServerTravel ? FString(TEXT("The server is changing maps...")) : GConnection->DescribeStatus();
		}
		else
		{
			OutTitle = TEXT("Could not rejoin the server");
			FString Why = GLastError.IsEmpty() ? FString(TEXT("The connection was closed.")) : GLastError;
			Why[0] = FChar::ToUpper(Why[0]);
			OutDetail = Why + TEXT("\n") + Leave;
		}
		return true;
	}

	/** The vote of the game that we host, if it is of that kind. */
	static const FUE2MapVoteView* Hosts(TFunctionRef<bool(const FUE2MapVoteView&)> Has)
	{
		const FUE2MapVoteView* const Own = UE2ServerHooks::GetMapVote();
		return Own && Has(*Own) ? Own : nullptr;
	}

	const FUE2MapVoteView* GetMapVote()
	{
		using namespace UE2NetJoinLocal;
		return GMapVote.IsValid() && GMapVote->IsAvailable() ? static_cast<const FUE2MapVoteView*>(GMapVote.Get()) : Hosts([](const FUE2MapVoteView& V) { return V.bMapVote; });
	}

	const FUE2MapVoteView* GetKickVote()
	{
		using namespace UE2NetJoinLocal;
		return GMapVote.IsValid() && GMapVote->CanKick() ? static_cast<const FUE2MapVoteView*>(GMapVote.Get()) : Hosts([](const FUE2MapVoteView& V) { return V.bKickVote; });
	}

	bool SendKickVote(int32 PlayerId)
	{
		using namespace UE2NetJoinLocal;
		return GMapVote.IsValid() ? GMapVote->SendKick(PlayerId) : UE2ServerHooks::VoteKick(PlayerId);
	}

	bool SendMapVote(int32 MapIndex, int32 GameIndex)
	{
		using namespace UE2NetJoinLocal;
		return GMapVote.IsValid() ? GMapVote->SendVote(MapIndex, GameIndex) : UE2ServerHooks::VoteMap(MapIndex, GameIndex);
	}

	bool ConsumeMapVoteOpenRequest()
	{
		using namespace UE2NetJoinLocal;
		FUE2MapVoteView* const Own = GMapVote.IsValid() ? nullptr : UE2ServerHooks::GetMapVote();
		return GMapVote.IsValid() ? GMapVote->ConsumeOpenRequest() : Own && Own->ConsumeOpenRequest();
	}

	bool ConsumeMapVoteCloseRequest()
	{
		using namespace UE2NetJoinLocal;
		FUE2MapVoteView* const Own = GMapVote.IsValid() ? nullptr : UE2ServerHooks::GetMapVote();
		return GMapVote.IsValid() ? GMapVote->ConsumeCloseRequest() : Own && Own->ConsumeCloseRequest();
	}

	const FUE2NetPlayerAgreement* GetPlayerAgreement()
	{
		using namespace UE2NetJoinLocal;
		return GPlayerAgreement.IsValid() && GPlayerAgreement->IsOpen() ? GPlayerAgreement.Get() : nullptr;
	}

	bool AnswerPlayerAgreement(bool bYes)
	{
		using namespace UE2NetJoinLocal;
		return GPlayerAgreement.IsValid() && GPlayerAgreement->Answer(bYes);
	}

	bool RetryLastJoin()
	{
		using namespace UE2NetJoinLocal;
		if (GCurrentURL.IsEmpty())
		{
			return false;
		}
		return JoinServer(GCurrentURL);
	}
}
