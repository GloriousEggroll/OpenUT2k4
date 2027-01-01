#include "ArenaAdmin.h"
#include "ArenaGameMode.h"
#include "ArenaGUI2K4Pages.h"
#include "ArenaGameSession.h"
#include "ArenaGameState.h"
#include "ArenaLevelBuilder.h"
#include "ArenaMessages.h"
#include "ArenaPlayerState.h"
#include "ArenaSPData.h"
#include "GameFramework/GameSession.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Net/UE2NetJoin.h"
#include "Net/UE2Server.h"
#include "Net/UE2ServerPlayer.h"
#include "Net/UE2ServerWorld.h"
#include "OpenUT2k4.h"
#include "Server/ArenaDedicatedServer.h"
#include "Server/ArenaServerConfig.h"
#if PLATFORM_UNIX || PLATFORM_MAC
#include <sys/stat.h>
#endif

namespace ArenaAdmin
{
namespace
{
	const TCHAR* const Section = TEXT("XAdmin.xAdminConfigIni");
	TArray<FUser> Users;
	TArray<FGroup> AllGroups;
	bool bLoaded = false;
	FString HostName, HostPassword;
	TMap<TWeakObjectPtr<const APlayerState>, FUser> Logged;
	TMap<FString, FString> NextOptions;
	/** AdminIni.NextGameType */
	FString NextMode;
	TArray<FString> SessionBans;

	/** GameConfigSet: one administrator at a time changes the settings of the next map. */
	struct FEdit
	{
		TWeakObjectPtr<const APlayerState> By;
		FString Who;
		FString Mode;
		TMap<FString, FString> Values;
		TArray<FString> Mutators, Maps;
		bool bOn = false;
	} Edit;

	FString GetFile()
	{
		FString Dir;
		if (!FParse::Value(FCommandLine::Get(), TEXT("ServerStateDir="), Dir))
		{
			Dir = FPaths::ProjectSavedDir() / TEXT("Server");
		}
		return Dir / TEXT("Admins.ini");
	}

	FString Hash(const FString& Password, const FString& Salt)
	{
		FString Text = Salt + TEXT(":") + Password;
		FSHAHash Sum;
		for (int32 i = 0; i < 20000; ++i)
		{
			const FTCHARToUTF8 Bytes(*(i ? Sum.ToString() + Salt : Text));
			FSHA1::HashBuffer(Bytes.Get(), Bytes.Length(), Sum.Hash);
		}
		return Sum.ToString();
	}

	/** As long for the wrong one as for the right one. */
	bool IsSame(const FString& A, const FString& B)
	{
		int32 Differs = A.Len() ^ B.Len();
		for (int32 i = 0; i < A.Len() && B.Len(); ++i)
		{
			Differs |= int32(A[i]) ^ int32(B[i % B.Len()]);
		}
		return Differs == 0;
	}

	bool CheckPassword(const FString& Stored, const FString& Given)
	{
		TArray<FString> Parts;
		Stored.ParseIntoArray(Parts, TEXT("$"));
		return Parts.Num() == 3 && Parts[0] == TEXT("sha1") ? IsSame(Parts[2], Hash(Given, Parts[1])) : !Stored.IsEmpty() && IsSame(Stored, Given);
	}

	/** ("A","B") or (A,B) */
	TArray<FString> ReadList(FString Text)
	{
		TArray<FString> Out;
		Text.TrimStartAndEndInline();
		Text.RemoveFromStart(TEXT("("));
		Text.RemoveFromEnd(TEXT(")"));
		Text.ParseIntoArray(Out, TEXT(","));
		for (FString& Part : Out)
		{
			Part = Part.TrimStartAndEnd().TrimQuotes();
		}
		return Out;
	}

	FString WriteList(const TArray<FString>& List)
	{
		return FString::Printf(TEXT("(%s)"), *FString::JoinBy(List, TEXT(","), [](const FString& One) { return TEXT("\"") + One + TEXT("\""); }));
	}

	void Load()
	{
		if (bLoaded)
		{
			return;
		}
		bLoaded = true;
		FArenaIniFile Ini;
		if (Ini.Load(GetFile()))
		{
			const auto Field = [](const FString& Line, const TCHAR* Key) { return ArenaSP::StructField(Line, Key).TrimQuotes(); };
			for (const FString& Line : Ini.GetAll(Section, TEXT("AdminGroups")))
			{
				if (const FString Name = Field(Line, TEXT("GroupName")); !Name.IsEmpty() && !AllGroups.ContainsByPredicate([&Name](const FGroup& G) { return G.Name.Equals(Name, ESearchCase::IgnoreCase); }))
				{
					AllGroups.Add({ Name, Field(Line, TEXT("Privileges")), FCString::Atoi(*Field(Line, TEXT("GameSecLevel"))) });
				}
			}
			for (const FString& Line : Ini.GetAll(Section, TEXT("AdminUsers")))
			{
				if (const FString Name = Field(Line, TEXT("AdminName")); !Name.IsEmpty() && !Users.ContainsByPredicate([&Name](const FUser& U) { return U.Name.Equals(Name, ESearchCase::IgnoreCase); }))
				{
					Users.Add({ Name, Field(Line, TEXT("Password")), Field(Line, TEXT("Privileges")), ReadList(ArenaSP::StructField(Line, TEXT("Groups"))), ReadList(ArenaSP::StructField(Line, TEXT("ManagedGroups"))) });
				}
			}
		}
		// (xAdminConfigIni.Load)
		if (!AllGroups.ContainsByPredicate([](const FGroup& G) { return G.IsMaster(); }))
		{
			AllGroups.Add({ TEXT("Admin"), FString(), 255 });
			AllGroups.Add({ TEXT("MatchSetup"), TEXT("Xm"), 240 });
		}
		UE_LOG(LogOpenUT2k4, Log, TEXT("Admin: %d users and %d groups"), Users.Num(), AllGroups.Num());
	}

	void Say(APlayerState* To, const FString& Text)
	{
		if (AController* const C = To ? To->GetOwningController() : nullptr)
		{
			ArenaMessages::Write(C->GetWorld(), Text, NAME_None, ArenaMessages::FTo::One(C));
		}
	}

	/** GameInfo.Broadcast */
	void Broadcast(const APlayerState& From, const FString& Text)
	{
		ArenaMessages::Write(From.GetWorld(), Text);
	}

	/** AdminBase.SplitParams */
	TArray<FString> Split(const FString& Text)
	{
		TArray<FString> Out;
		const TCHAR* At = *Text;
		FString One;
		while (FParse::Token(At, One, false))
		{
			Out.Add(One);
		}
		return Out;
	}

	bool IsNumber(const FString& Text)
	{
		return !Text.IsEmpty() && Text.TrimStartAndEnd().IsNumeric() && !Text.Contains(TEXT("."));
	}

	/** AdminBase.SendComplexMsg */
	void Table(TArray<FString>& Out, const TArray<FString>& Lines, const FString& Title)
	{
		int32 Longest = 0;
		for (const FString& Line : Lines)
		{
			Longest = FMath::Max(Longest, Line.Len());
		}
		Longest += 8;
		const FString Border = FString::ChrN(Longest, TEXT('-'));
		Out.Add(Title);
		Out.Add(Border);
		for (int32 i = 0; i < Lines.Num(); ++i)
		{
			const FString Line = (TEXT("[] ") + FString::FromInt(i)).Right(4) + TEXT(")") + Lines[i];
			Out.Add(Line + FString::ChrN(FMath::Max(1, Longest - Line.Len() - 2), TEXT(' ')) + TEXT("[]"));
		}
		Out.Add(Border);
	}

	FString GetOption(const AArenaGameMode& Game, const TCHAR* Key)
	{
		return FArenaServerConfig::UrlOption(TEXT("?") + Game.GetMatchOptions(), Key);
	}

	FString Msg(const TCHAR* Key)
	{
		const FString Name = FString(TEXT("Msg_")) + Key;
		const FString Text = ArenaSP::GetStockValue(TEXT("XAdmin.AdminIni"), *Name).TrimQuotes();
		return !Text.IsEmpty() ? Text : ArenaSP::GetStockValue(TEXT("Engine.AdminBase"), *Name).TrimQuotes();
	}

	FString Msg(const TCHAR* Key, const TCHAR* What, const FString& Value)
	{
		return Msg(Key).Replace(What, *Value);
	}

	/** AdminBase.FindGameType */
	FString FindMode(const FString& Name)
	{
		const FString Mode = FArenaServerConfig::ModeIdFromGameClass(Name);
		return !Mode.IsEmpty() ? Mode : !FArenaServerConfig::GameClassFromModeId(Name.ToUpper()).IsEmpty() ? Name.ToUpper() : FString();
	}

	// (groups and levels: PlayInfo of the original's games)
	const FSetting Settings[] = {
		{ TEXT("GoalScore"), TEXT("Goal Score"), TEXT("Game"), TEXT("Goal"), false, 0, 999 },
		{ TEXT("TimeLimit"), TEXT("Time Limit"), TEXT("Game"), TEXT("Time"), false, 0, 999 },
		{ TEXT("RoundTimeLimit"), TEXT("Round Time Limit"), TEXT("Game"), TEXT("RoundTime"), false, 0, 60, 0, TEXT("AS") },
		{ TEXT("bAllowTrans"), TEXT("Allow Translocator"), TEXT("Rules"), TEXT("Translocator"), true, 0, 1 },
		{ TEXT("bForceRespawn"), TEXT("Force Respawn"), TEXT("Rules"), TEXT("ForceRespawn"), true, 0, 1 },
		{ TEXT("bEnableBottomFeeder"), TEXT("Bottom Feeder"), TEXT("Rules"), TEXT("BottomFeeder"), true, 0, 1, 0, TEXT("MUT") },
		{ TEXT("InitialWave"), TEXT("Starting Wave"), TEXT("Rules"), TEXT("StartWave"), false, 1, 16, 0, TEXT("INV") },
		{ TEXT("MinPlayers"), TEXT("Min Players"), TEXT("Bots"), TEXT("Bots"), false, 0, 32 },
		{ TEXT("GameDifficulty"), TEXT("Bot Skill"), TEXT("Bots"), TEXT("Skill"), false, 0, 7 },
		{ TEXT("MaxPlayers"), TEXT("Max Players"), TEXT("Server"), TEXT("MaxPlayers"), false, 1, 32 },
		{ TEXT("MaxSpectators"), TEXT("Max Spectators"), TEXT("Server"), TEXT("MaxSpectators"), false, 0, 32, 1 },
		{ TEXT("ServerName"), TEXT("Server Name"), TEXT("Server"), TEXT("ServerName"), false, 0, 0, 255 },
		{ TEXT("GamePassword"), TEXT("Game Password"), TEXT("Server"), TEXT("GamePassword"), false, 0, 0, 240 },
	};

	/** Settings for kinds of games that are not played now. */
	TMap<FString, TMap<FString, FString>> ModeOptions;
	TMap<FString, FMapLists> MapLists;
	TArray<FString> Policies;
	bool bListsLoaded = false;

	FString GetListsFile()
	{
		return FPaths::GetPath(GetFile()) / TEXT("AccessLists.ini");
	}

	void LoadLists()
	{
		if (bListsLoaded)
		{
			return;
		}
		bListsLoaded = true;
		const auto Field = [](const FString& Line, const TCHAR* Key) { return ArenaSP::StructField(Line, Key).TrimQuotes(); };
		if (FArenaIniFile Ini; Ini.Load(GetListsFile()))
		{
			Policies = Ini.GetAll(TEXT("Engine.AccessControl"), TEXT("IPPolicies"));
			for (const FString& Line : Ini.GetAll(TEXT("XInterface.MaplistManager"), TEXT("Maplists")))
			{
				const FString Mode = Field(Line, TEXT("Mode")), Title = Field(Line, TEXT("Title"));
				if (Mode.IsEmpty() || Title.IsEmpty())
				{
					continue;
				}
				FMapLists& Its = MapLists.FindOrAdd(Mode);
				Its.Active = FArenaIniFile::ParseBool(Field(Line, TEXT("bActive")), false) ? Its.Lists.Num() : Its.Active;
				Its.Lists.Add({ Title, ReadList(ArenaSP::StructField(Line, TEXT("Maps"))) });
			}
		}
		else if (ArenaDedicatedServer::IsServerMode())
		{
			Policies = ArenaDedicatedServer::GetConfig().IPPolicies;
		}
		if (Policies.Num() == 0)
		{
			Policies.Add(TEXT("ACCEPT;*"));
		}
	}

	/** What a value may be; empty optional: not that. */
	TOptional<FString> CheckValue(const FSetting& S, const FString& Value)
	{
		if (S.bCheck)
		{
			return FString(FArenaIniFile::ParseBool(Value, false) ? TEXT("1") : TEXT("0"));
		}
		if (S.Max > 0)
		{
			return IsNumber(Value) ? FString::FromInt(FMath::Clamp(FCString::Atoi(*Value), S.Min, S.Max)) : TOptional<FString>();
		}
		return Value.Left(64);
	}


	/** Each kind of game has its own value of it. */
	bool IsPerMode(const FSetting& S)
	{
		const FString Group(S.Group);
		return Group == TEXT("Game") || Group == TEXT("Rules");
	}
}

void ApplyNextOptions(AArenaGameMode& Game)
{
	for (const TPair<FString, FString>& One : NextOptions)
	{
		// (a list keeps its commas)
		Game.SetMatchOption(*One.Key, One.Key == TEXT("Mutator") ? One.Value : FArenaServerConfig::EncodeOption(One.Value));
	}
	NextOptions.Reset();
}

// ---------------------------------------------------------------------------------------------
// Users and groups
// ---------------------------------------------------------------------------------------------

bool FUser::IsMaster() const
{
	return Groups.ContainsByPredicate([](const FString& Name) { const FGroup* const G = FindGroup(Name); return G && G->IsMaster(); });
}

FString FUser::GetMerged() const
{
	FString All = Privileges;
	for (const FString& One : Groups)
	{
		if (const FGroup* const G = FindGroup(One); G && !G->Privileges.IsEmpty())
		{
			All += (All.IsEmpty() ? TEXT("") : TEXT("|")) + G->Privileges;
		}
	}
	return All;
}

bool FUser::Can(const TCHAR* Privilege) const
{
	const FString All = TEXT("|") + GetMerged() + TEXT("|"), One(Privilege);
	return IsMaster() || All.Contains(TEXT("|") + One + TEXT("|"), ESearchCase::CaseSensitive) || All.Contains(TEXT("|") + One.Left(1) + TEXT("|"), ESearchCase::CaseSensitive);
}

int32 FUser::GetSecurityLevel() const
{
	int32 Most = IsMaster() ? 255 : 0;
	for (const FString& One : Groups)
	{
		const FGroup* const G = FindGroup(One);
		Most = G ? FMath::Max(Most, G->SecurityLevel) : Most;
	}
	return Most;
}

TArray<FUser>& GetUsers()
{
	Load();
	return Users;
}

TArray<FGroup>& GetGroups()
{
	Load();
	return AllGroups;
}

FUser* FindUser(const FString& Name)
{
	return GetUsers().FindByPredicate([&Name](const FUser& U) { return U.Name.Equals(Name, ESearchCase::IgnoreCase); });
}

FGroup* FindGroup(const FString& Name)
{
	return GetGroups().FindByPredicate([&Name](const FGroup& G) { return G.Name.Equals(Name, ESearchCase::IgnoreCase); });
}

bool CanManage(const FUser& Who, const FUser& Whom)
{
	return Who.IsMaster() || Who.ManagedGroups.ContainsByPredicate([&Whom](const FString& Name) { return Whom.Groups.Contains(Name); });
}

void SetPassword(FUser& User, const FString& Password)
{
	const FString Salt = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	User.Password = TEXT("sha1$") + Salt + TEXT("$") + Hash(Password, Salt);
}

bool Save()
{
	Load();
	FString Text = FString::Printf(TEXT("; Who may administrate this server (as UT2004's xAdmin.ini). A password may be written here as it is; it is hashed when the file is saved.\n[%s]\n"), Section);
	for (FUser& U : Users)
	{
		if (!U.Password.IsEmpty() && !U.Password.StartsWith(TEXT("sha1$")))
		{
			SetPassword(U, FString(U.Password));
		}
		Text += FString::Printf(TEXT("AdminUsers=(AdminName=\"%s\",Password=\"%s\",Privileges=\"%s\",Groups=%s,ManagedGroups=%s)\n"), *U.Name, *U.Password, *U.Privileges, *WriteList(U.Groups), *WriteList(U.ManagedGroups));
	}
	for (const FGroup& G : AllGroups)
	{
		Text += FString::Printf(TEXT("AdminGroups=(GroupName=\"%s\",Privileges=\"%s\",GameSecLevel=%d)\n"), *G.Name, *G.Privileges, G.SecurityLevel);
	}
	const FString File = GetFile();
	const bool bDone = FFileHelper::SaveStringToFile(Text, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
#if PLATFORM_UNIX || PLATFORM_MAC
	chmod(TCHAR_TO_UTF8(*IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*File)), 0600);
#endif
	UE_CLOG(!bDone, LogOpenUT2k4, Warning, TEXT("Admin: %s could not be written"), *File);
	return bDone;
}

// ---------------------------------------------------------------------------------------------
// Login
// ---------------------------------------------------------------------------------------------

void SetHostLogin(const FString& Name, const FString& Password)
{
	HostName = Name;
	HostPassword = Password;
	SessionBans.Reset(); // (they are for one match: AccessControl.SessionBannedIDs)
	Edit = FEdit();
}

TOptional<FUser> CheckLogin(const FString& Name, const FString& Password)
{
	if (Password.IsEmpty())
	{
		return {};
	}
	if (!HostPassword.IsEmpty() && (Name.IsEmpty() || Name.Equals(TEXT("Admin"), ESearchCase::IgnoreCase) || Name.Equals(HostName, ESearchCase::IgnoreCase)) && IsSame(HostPassword, Password))
	{
		return FUser{ TEXT("Admin"), FString(), FString(), { TEXT("Admin") }, {} };
	}
	const FUser* const User = FindUser(Name);
	return User && CheckPassword(User->Password, Password) ? TOptional<FUser>(*User) : TOptional<FUser>();
}

bool IsAdmin(const APlayerState* Player)
{
	return Player && Logged.Contains(Player);
}

void Login(APlayerState& Player, const FString& CommandLine)
{
	static TMap<TWeakObjectPtr<const APlayerState>, double> Next;
	const double Now = FPlatformTime::Seconds();
	for (auto It = Next.CreateIterator(); It; ++It)
	{
		if (!It->Key.IsValid() || It->Value < Now)
		{
			It.RemoveCurrent();
		}
	}
	if (Next.Contains(&Player) || Logged.Contains(&Player))
	{
		return;
	}
	Next.Add(&Player, Now + 5.0);
	FString Name, Password;
	if (!CommandLine.Split(TEXT(" "), &Name, &Password))
	{
		Password = CommandLine;
	}
	const TOptional<FUser> User = CheckLogin(Name, Password);
	UE_LOG(LogOpenUT2k4, Log, TEXT("Admin: %s %s"), *Player.GetPlayerName(), User ? *(TEXT("logged in as ") + User->Name) : TEXT("tried to log in"));
	if (User)
	{
		Logged.Add(&Player, *User);
		Broadcast(Player, Player.GetPlayerName() + TEXT(" logged in as a server administrator."));
	}
}

void Logout(APlayerState& Player)
{
	if (Logged.Remove(&Player))
	{
		if (Edit.By == &Player)
		{
			Edit = FEdit();
		}
		Broadcast(Player, Player.GetPlayerName() + TEXT(" gave up administrator abilities."));
	}
}

void Command(APlayerState& Player, const FString& Line)
{
	const AController* const C = Player.GetOwningController();
	const bool bHost = C && C->IsLocalPlayerController();
	const FUser Host{ TEXT("Admin"), FString(), FString(), { TEXT("Admin") }, {} };
	const FUser* const Found = Logged.Find(&Player);
	if (!Found && !bHost)
	{
		return;
	}
	const FUser User = Found ? *Found : Host;
	if (!User.Can(TEXT("Xc")))
	{
		return;
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Admin: %s (%s): %s"), *Player.GetPlayerName(), *User.Name, *Line);
	for (const FString& Answer : Run(Player.GetWorld(), User, Line, &Player))
	{
		Say(&Player, Answer);
	}
}

// ---------------------------------------------------------------------------------------------
// What can be done
// ---------------------------------------------------------------------------------------------

bool Matches(const FString& Text, const FString& Mask)
{
	return Text.MatchesWildcard(Mask, ESearchCase::IgnoreCase);
}

TConstArrayView<FSetting> GetSettings()
{
	return Settings;
}

TMap<FString, FString>& GetNextOptions()
{
	return NextOptions;
}

FString GetSetting(const AArenaGameMode& Game, const FSetting& Setting, const FString& ModeId)
{
	const bool bOther = !ModeId.IsEmpty() && ModeId != Game.GetModeId();
	if (bOther && IsPerMode(Setting))
	{
		const TMap<FString, FString>* const Its = ModeOptions.Find(ModeId);
		if (const FString* const Value = Its ? Its->Find(Setting.Option) : nullptr)
		{
			return *Value;
		}
		const FString Stock = ArenaSP::GetStockValue(FArenaServerConfig::GameClassFromModeId(ModeId), Setting.Name);
		return Setting.bCheck ? FString(FArenaIniFile::ParseBool(Stock, false) ? TEXT("1") : TEXT("0")) : Stock;
	}
	if (const FString* const Next = NextOptions.Find(Setting.Option))
	{
		return *Next;
	}
	const FString Option(Setting.Option);
	if (ArenaDedicatedServer::IsServerMode() && Option == TEXT("Bots"))
	{
		return FString::FromInt(ArenaDedicatedServer::GetConfig().MinPlayers);
	}
	if (const AGameSession* const Session = Game.GameSession; Session && Option.StartsWith(TEXT("Max")))
	{
		return FString::FromInt(Option == TEXT("MaxPlayers") ? Session->MaxPlayers : Session->MaxSpectators);
	}
	return Option == TEXT("Goal") ? FString::FromInt(Game.GetGoalScore()) : Option == TEXT("Time") ? FString::FromInt(Game.GetTimeLimitMinutes())
		: Option == TEXT("Translocator") ? FString(Game.AllowsTranslocator() ? TEXT("1") : TEXT("0"))
		: IsPerMode(Setting) && !UGameplayStatics::HasOption(Game.GetMatchOptions(), Setting.Option)
			? (Setting.bCheck ? FString(FArenaIniFile::ParseBool(ArenaSP::GetStockValue(FArenaServerConfig::GameClassFromModeId(Game.GetModeId()), Setting.Name), false) ? TEXT("1") : TEXT("0"))
				: ArenaSP::GetStockValue(FArenaServerConfig::GameClassFromModeId(Game.GetModeId()), Setting.Name))
		: GetOption(Game, Setting.Option);
}

bool ChangeSetting(const AArenaGameMode& Game, const FSetting& Setting, const FString& Value, const FString& ModeId)
{
	const TOptional<FString> Good = CheckValue(Setting, Value);
	if (!Good)
	{
		return false;
	}
	if (IsPerMode(Setting) && !ModeId.IsEmpty() && ModeId != Game.GetModeId())
	{
		if (*Good != GetSetting(Game, Setting, ModeId))
		{
			ModeOptions.FindOrAdd(ModeId).Add(Setting.Option, *Good);
		}
	}
	else if (FCString::Stricmp(Setting.Option, TEXT("Bots")) == 0 && ArenaDedicatedServer::IsServerMode())
	{
		ArenaDedicatedServer::ExecCommand(TEXT("minplayers ") + *Good);
	}
	else if (*Good != GetSetting(Game, Setting))
	{
		NextOptions.Add(Setting.Option, *Good);
	}
	return true;
}

FString GetMap(const AArenaGameMode& Game)
{
	return AArenaLevelBuilder::GetMapNameFromLayoutId(Game.GetLayoutId());
}

TArray<FString> GetMaps(const AArenaGameMode& Game, const FString& ModeId)
{
	FString Prefix;
	if (ModeId.IsEmpty() || ModeId == Game.GetModeId())
	{
		GetMap(Game).Split(TEXT("-"), &Prefix, nullptr);
	}
	else
	{
		Prefix = ModeId == TEXT("TDM") || ModeId == TEXT("LMS") || ModeId == TEXT("MUT") || ModeId == TEXT("INV") ? FString(TEXT("DM")) : ModeId;
	}
	TArray<FString> Out;
	for (const FArenaLayoutInfo& L : AArenaLevelBuilder::GetLayouts())
	{
		if (!L.MapName.IsEmpty() && !L.bCustom && L.GameTypePrefix.Equals(Prefix, ESearchCase::IgnoreCase) && UE2ServerHooks::CanServe(L.MapName))
		{
			Out.AddUnique(L.MapName);
		}
	}
	Out.Sort();
	return Out;
}

TArray<FString> GetRotation(const AArenaGameMode& Game)
{
	TArray<FString> Out;
	GetOption(Game, TEXT("MapList")).ParseIntoArray(Out, TEXT(","));
	return Out.Num() ? Out : GetMaps(Game);
}

void SetRotation(AArenaGameMode& Game, const TArray<FString>& Maps)
{
	Game.SetMatchOption(TEXT("MapList"), FString::Join(Maps, TEXT(",")));
	FMapLists& Its = GetMapLists(Game, Game.GetModeId());
	if (FMapList& Now = Its.Lists[Its.Active]; Now.Maps != Maps)
	{
		Now.Maps = Maps;
		SaveLists();
	}
}

FMapLists& GetMapLists(const AArenaGameMode& Game, const FString& ModeId)
{
	LoadLists();
	const FString Mode = ModeId.IsEmpty() ? Game.GetModeId() : ModeId;
	FMapLists& Its = MapLists.FindOrAdd(Mode);
	if (Its.Lists.Num() == 0)
	{
		FMapList& First = Its.Lists.AddDefaulted_GetRef();
		First.Title = TEXT("Default ") + Mode;
		if (Mode == Game.GetModeId())
		{
			First.Maps = GetRotation(Game);
		}
		else
		{
			FArenaServerConfig Stock; // (the list of UT2004's own ini)
			Stock.ModeId = Mode;
			Stock.GameClass = FArenaServerConfig::GameClassFromModeId(Mode);
			Stock.ResolveMaps();
			First.Maps = MoveTemp(Stock.Maps);
		}
	}
	Its.Active = FMath::Clamp(Its.Active, 0, Its.Lists.Num() - 1);
	return Its;
}

void UseMapList(AArenaGameMode& Game, const FString& ModeId, int32 Index)
{
	FMapLists& Its = GetMapLists(Game, ModeId);
	if (Its.Lists.IsValidIndex(Index))
	{
		Its.Active = Index;
		if (ModeId.IsEmpty() || ModeId == Game.GetModeId())
		{
			Game.SetMatchOption(TEXT("MapList"), FString::Join(Its.Lists[Index].Maps, TEXT(",")));
		}
		SaveLists();
	}
}

bool GetSavedRotation(const FString& ModeId, TArray<FString>& OutMaps, FString& OutTitle)
{
	LoadLists();
	const FMapLists* const Its = MapLists.Find(ModeId);
	if (!Its || !Its->Lists.IsValidIndex(Its->Active) || Its->Lists[Its->Active].Maps.Num() == 0)
	{
		return false;
	}
	OutMaps = Its->Lists[Its->Active].Maps;
	OutTitle = Its->Lists[Its->Active].Title;
	return true;
}

TArray<FString>& GetIPPolicies()
{
	LoadLists();
	return Policies;
}

bool IsAddressAllowed(const FString& Address)
{
	// (AccessControl.CheckIPPolicy)
	FString Host = Address;
	if (int32 Colon = INDEX_NONE; Host.FindLastChar(TEXT(':'), Colon) && !Host.Left(Colon).Contains(TEXT(":")))
	{
		Host.LeftInline(Colon);
	}
	Host.RemoveFromStart(TEXT("::ffff:"));
	bool bAllowed = true;
	for (const FString& One : GetIPPolicies())
	{
		FString What, Mask;
		if (!One.Split(TEXT(";"), &What, &Mask) || !(What.Equals(TEXT("ACCEPT"), ESearchCase::IgnoreCase) || What.Equals(TEXT("DENY"), ESearchCase::IgnoreCase)))
		{
			continue;
		}
		const int32 Star = Mask.Find(TEXT("*"));
		if (Star >= 0 ? Mask.Left(Star) == Host.Left(Star) : Mask == Host)
		{
			bAllowed = What.Equals(TEXT("ACCEPT"), ESearchCase::IgnoreCase);
		}
	}
	return bAllowed;
}

bool SaveLists()
{
	LoadLists();
	FString Text = TEXT("; Written by the server: who may join from where, and the lists of maps (the server's own ini has the ones it starts with at first).\n[Engine.AccessControl]\n");
	for (const FString& One : Policies)
	{
		Text += TEXT("IPPolicies=") + One + TEXT("\n");
	}
	Text += TEXT("\n[XInterface.MaplistManager]\n");
	for (const TPair<FString, FMapLists>& Mode : MapLists)
	{
		for (int32 i = 0; i < Mode.Value.Lists.Num(); ++i)
		{
			const FMapList& One = Mode.Value.Lists[i];
			Text += FString::Printf(TEXT("Maplists=(Mode=\"%s\",Title=\"%s\",bActive=%s,Maps=%s)\n"), *Mode.Key, *One.Title, i == Mode.Value.Active ? TEXT("True") : TEXT("False"), *WriteList(One.Maps));
		}
	}
	const bool bDone = FFileHelper::SaveStringToFile(Text, *GetListsFile(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	UE_CLOG(!bDone, LogOpenUT2k4, Warning, TEXT("Admin: %s could not be written"), *GetListsFile());
	return bDone;
}

bool Travel(AArenaGameMode& Game, const FString& URL)
{
	FString Map = URL, Options;
	if (URL.Split(TEXT("?"), &Map, &Options))
	{
		Options = TEXT("?") + Options;
	}
	Map.TrimStartAndEndInline();
	const bool bAgain = Map.IsEmpty() && UGameplayStatics::HasOption(Options, TEXT("restart"));
	Map = bAgain ? GetMap(Game) : Map;
	FArenaLayoutInfo Info;
	if (Map.IsEmpty() || !AArenaLevelBuilder::FindLayout(Map, Info) || Info.MapName.IsEmpty())
	{
		return false;
	}
	FString Mode = FindMode(FArenaServerConfig::UrlOption(Options, TEXT("game")));
	Mode = Mode.IsEmpty() && !bAgain ? NextMode : Mode;
	if (Mode.IsEmpty() && !Info.GameTypePrefix.IsEmpty() && !GetMaps(Game).Contains(Info.MapName))
	{
		// (GameInfo.SetGameType: what is played on a map of another kind is what its name says)
		Mode = FindMode(Info.GameTypePrefix);
	}
	ApplyNextOptions(Game);
	if (!Mode.IsEmpty() && Mode != Game.GetModeId())
	{
		Game.SetMatchOption(TEXT("Mode"), Mode);
		Game.SetMatchOption(TEXT("MapList"), FString());
		for (const FSetting& S : Settings)
		{
			if (IsPerMode(S))
			{
				Game.SetMatchOption(S.Option, FString()); // (each kind of game has its own)
			}
		}
		for (const TPair<FString, FString>& One : ModeOptions.FindRef(Mode))
		{
			Game.SetMatchOption(*One.Key, One.Value);
		}
		ModeOptions.Remove(Mode);
		TArray<FString> Rotation;
		if (FString Title; GetSavedRotation(Mode, Rotation, Title))
		{
			Game.SetMatchOption(TEXT("MapList"), FString::Join(Rotation, TEXT(",")));
		}
	}
	NextMode.Reset();
	if (UGameplayStatics::HasOption(Options, TEXT("mutator")))
	{
		Game.SetMatchOption(TEXT("Mutator"), FArenaServerConfig::UrlOption(Options, TEXT("mutator")));
	}
	for (const FSetting& S : Settings)
	{
		if (UGameplayStatics::HasOption(Options, S.Name))
		{
			if (const TOptional<FString> Good = CheckValue(S, FArenaServerConfig::UrlOption(Options, S.Name)))
			{
				Game.SetMatchOption(S.Option, FArenaServerConfig::EncodeOption(*Good));
			}
		}
	}
	if (!UE2ServerHooks::TravelToMap(&Game, Info.MapName))
	{
		const FString Layout = AArenaLevelBuilder::MakeLayoutId(Info.MapName);
		Game.SetMatchOption(TEXT("Layout"), Layout);
		UGameplayStatics::OpenLevel(&Game, FName(*AArenaLevelBuilder::GetLevelForLayout(Layout)), true, Game.GetMatchOptions());
	}
	return true;
}

bool TravelNext(AArenaGameMode& Game)
{
	const TArray<FString> Maps = GetRotation(Game);
	const FString Now = GetMap(Game);
	const int32 At = Maps.IndexOfByPredicate([&Now](const FString& M) { return M.Equals(Now, ESearchCase::IgnoreCase); });
	return Maps.Num() && Travel(Game, Maps[(At + 1) % Maps.Num()]);
}

int32 AddBots(AArenaGameMode& Game, int32 Num, const FString& Name)
{
	if (ArenaDedicatedServer::IsServerMode() && Name.IsEmpty())
	{
		const int32 Before = Game.GetBots().Num();
		ArenaDedicatedServer::ExecCommand(FString::Printf(TEXT("addbot %d"), Num));
		return Game.GetBots().Num() - Before;
	}
	int32 Done = 0;
	for (int32 i = 0; Done < Num && i < 1000 && Game.GetBots().Num() < 31; ++i)
	{
		if (Name.IsEmpty())
		{
			Done += Game.AddBot(INDEX_NONE) != nullptr;
			continue;
		}
		// (nobody is here twice)
		const TArray<ArenaSP::FPlayerRecord>& Known = ArenaSP::Get().Players;
		if (!Known.IsValidIndex(i))
		{
			break;
		}
		const FString Next = Known[i].DefaultName;
		const bool bHere = Game.GetBots().ContainsByPredicate([&Next](const TObjectPtr<AController>& Bot) { return Bot && Bot->PlayerState && Bot->PlayerState->GetPlayerName() == Next; });
		if (!bHere && Matches(Next, Name))
		{
			Done += Game.AddBot(INDEX_NONE, -1, Next) != nullptr;
		}
	}
	return Done;
}

int32 RemoveBots(AArenaGameMode& Game, int32 Num, const FString& Mask)
{
	int32 Done = 0;
	for (int32 i = Game.GetBots().Num() - 1; i >= 0 && Done < Num; --i)
	{
		AController* const Bot = Game.GetBots().IsValidIndex(i) ? Game.GetBots()[i].Get() : nullptr;
		if (Bot && Bot->PlayerState && (Mask.IsEmpty() || Matches(Bot->PlayerState->GetPlayerName(), Mask)))
		{
			Done += Game.RemoveBot(*Bot);
		}
	}
	if (Done && ArenaDedicatedServer::IsServerMode())
	{
		ArenaDedicatedServer::ExecCommand(TEXT("removebot 0")); // (it does not fill them up again)
	}
	return Done;
}

bool Kick(const APlayerState& Player, EKick How)
{
	const AUE2RemoteController* const C = Cast<AUE2RemoteController>(Player.GetOwningController());
	if (!C || IsAdmin(&Player))
	{
		return false;
	}
	if (How == EKick::Session)
	{
		if (const FString Id = ArenaHost::GetUE2PlayerId(C->ConnId); !Id.IsEmpty())
		{
			SessionBans.AddUnique(Id + TEXT("|") + Player.GetPlayerName().Replace(TEXT("|"), TEXT("")));
		}
	}
	return ArenaHost::KickUE2Player(C->ConnId, How == EKick::Ban);
}

bool IsSessionBanned(const FString& PlayerId)
{
	return !PlayerId.IsEmpty() && SessionBans.ContainsByPredicate([&PlayerId](const FString& One) { return One.StartsWith(PlayerId + TEXT("|"), ESearchCase::IgnoreCase); });
}

TArray<FString>& GetSessionBans()
{
	return SessionBans;
}

// ---------------------------------------------------------------------------------------------
// The commands (AdminBase, AdminIni)
// ---------------------------------------------------------------------------------------------

TArray<FString> Run(UWorld* World, const FUser& Who, const FString& InLine, APlayerState* Player)
{
	TArray<FString> Out;
	AArenaGameMode* const Game = World ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
	AArenaGameState* const GS = Game ? Game->GetArenaGameState() : nullptr;
	const FString Line = InLine.TrimStartAndEnd();
	FString Verb = Line, Rest;
	Line.Split(TEXT(" "), &Verb, &Rest);
	Rest.TrimStartAndEndInline();
	Verb.ToLowerInline();
	FString Cmd = Rest, Extra;
	Rest.Split(TEXT(" "), &Cmd, &Extra);
	Extra.TrimStartAndEndInline();
	const auto Is = [&Cmd](const TCHAR* Word) { return Cmd.Equals(Word, ESearchCase::IgnoreCase); };
	const auto Can = [&Who](const TCHAR* Privilege) { return Who.Can(Privilege); };
	if (!Game || !GS)
	{
		return Out;
	}
	const bool bMine = Edit.bOn && Edit.Who == Who.Name && Edit.By == Player;
	const FString GameClass = FArenaServerConfig::GameClassFromModeId(Game->GetModeId());

	if (Verb == TEXT("help"))
	{
		Out = { TEXT("kick list | [ban|session] <id|name|*mask*> ..."), TEXT("map <name>|restart|next|list,  restartmap,  nextmap,  switch <map>[?game=..][?mutator=..]"),
			TEXT("maplist used|list|add <maps>|del <maps>"), TEXT("bots add|kill [number|names],  bots set <number>"),
			TEXT("game changeto <type>,  game edit [type],  game get <name>,  game set <name> <value>,  game endedit|canceledit"), TEXT("mutators used|unused|add <class>|del <class>  (within game edit)"),
			TEXT("playerlist,  user list|logged,  say <text>") };
	}
	else if (Verb == TEXT("say") && !Rest.IsEmpty())
	{
		ArenaHost::UE2ServerSay(Rest);
	}
	else if (Verb == TEXT("playerlist"))
	{
		if (Can(TEXT("Xp")))
		{
			Out.Add(Msg(TEXT("PlayerList")));
			for (const APlayerState* const PS : GS->PlayerArray)
			{
				Out.Add(FString::Printf(TEXT("%s ( ping %d)"), *PS->GetPlayerName(), int32(PS->GetPingInMilliseconds())));
			}
		}
	}
	else if (Verb == TEXT("kick") || Verb == TEXT("kickban"))
	{
		const bool bBan = Verb == TEXT("kickban") || Is(TEXT("ban")), bSession = !bBan && Is(TEXT("session"));
		// (UT2004 lets who may only kick ban as well: AdminBase.Kick asks for either. Here a ban needs the right to ban)
		if (bBan || bSession ? Can(TEXT("Kb")) : Can(TEXT("Kp")) || Can(TEXT("Kb")))
		{
			const TArray<APlayerState*> All = ObjectPtrDecay(GS->PlayerArray);
			if (Verb == TEXT("kick") && Is(TEXT("list")))
			{
				for (const APlayerState* const PS : All)
				{
					if (!PS->IsABot())
					{
						Out.Add((TEXT("   ") + FString::FromInt(PS->GetPlayerId())).Right(3) + TEXT(") ") + PS->GetPlayerName());
					}
				}
				return Out;
			}
			const TArray<FString> Whom = Split(Verb == TEXT("kick") && (bBan || bSession) ? Extra : Rest);
			for (APlayerState* const PS : All)
			{
				if (PS == Player || PS->IsABot() || !Whom.ContainsByPredicate([PS](const FString& One) { return (IsNumber(One) && FCString::Atoi(*One) == PS->GetPlayerId()) || Matches(PS->GetPlayerName(), One); }))
				{
					continue;
				}
				const FString Name = PS->GetPlayerName();
				if (Kick(*PS, bBan ? EKick::Ban : bSession ? EKick::Session : EKick::Kick))
				{
					Out.Add(Msg(bBan ? TEXT("PlayerBanned") : bSession ? TEXT("SessionBanned") : TEXT("PlayerKicked"), TEXT("%Player%"), Name));
				}
			}
		}
	}
	else if (Verb == TEXT("restartmap") || (Verb == TEXT("map") && Is(TEXT("restart"))))
	{
		if (Can(TEXT("Mr")) || Can(TEXT("Mc")))
		{
			if (Edit.bOn)
			{
				Out.Add(Msg(TEXT("FinishGameEditFirst")));
			}
			else
			{
				Travel(*Game, TEXT("?restart"));
			}
		}
	}
	else if (Verb == TEXT("nextmap") || (Verb == TEXT("map") && Is(TEXT("next"))))
	{
		if (Can(TEXT("Mc")))
		{
			const TArray<FString> Maps = GetRotation(*Game);
			const FString Now = GetMap(*Game);
			const int32 At = Maps.IndexOfByPredicate([&Now](const FString& M) { return M.Equals(Now, ESearchCase::IgnoreCase); });
			if (Edit.bOn)
			{
				Out.Add(Msg(TEXT("FinishGameEditFirst")));
			}
			else if (Maps.Num())
			{
				Say(Player, Msg(TEXT("ChangingMapTo"), TEXT("%NextMap%"), Maps[(At + 1) % Maps.Num()]));
				Travel(*Game, Maps[(At + 1) % Maps.Num()]);
			}
			else
			{
				Say(Player, Msg(TEXT("NextMapNotFound")));
				Travel(*Game, TEXT("?restart"));
			}
		}
	}
	else if (Verb == TEXT("map") && Is(TEXT("list")))
	{
		Table(Out, GetMaps(*Game), Msg(TEXT("AllGameMaps")) + TEXT(" ") + GameClass);
	}
	else if (Verb == TEXT("map") || Verb == TEXT("switch") || Verb == TEXT("servertravel"))
	{
		if (Can(TEXT("Mc")))
		{
			if (Edit.bOn)
			{
				Out.Add(Msg(TEXT("FinishGameRestart")));
			}
			else if (!Travel(*Game, Rest))
			{
				Out.Add(FString::Printf(TEXT("There is no map %s."), *Rest));
			}
		}
	}
	else if (Verb == TEXT("demorec") || Verb == TEXT("stopdemo"))
	{
		// (a server's own recording: of the whole game, not of one player's. It ends with the map, as theirs do)
		FString Told;
		Verb == TEXT("demorec") ? ArenaNet::RecordDemo(World, Rest, Told) : ArenaNet::StopDemo(Told);
		Out.Add(Told);
	}
	else if (Verb == TEXT("maplist"))
	{
		if (Can(TEXT("Ml")))
		{
			TArray<FString> Maps = bMine ? Edit.Maps : GetRotation(*Game), Changed;
			TArray<FString> Given;
			Extra.ParseIntoArray(Given, TEXT(","));
			const TArray<FString> Known = GetMaps(*Game, bMine ? Edit.Mode : FString());
			const FString Title = TEXT("'Default'");
			if (Is(TEXT("list")))
			{
				Table(Out, { TEXT("Default") }, Msg(TEXT("AllMapLists"), TEXT("%gametype%"), GameClass));
			}
			else if (Is(TEXT("used")))
			{
				Table(Out, Maps, Msg(TEXT("MapRotationList"), TEXT("%maplist%"), Title));
			}
			else if (Is(TEXT("add")) || Is(TEXT("del")))
			{
				for (FString& One : Given)
				{
					One.TrimStartAndEndInline();
					for (const FString& Map : Is(TEXT("add")) ? Known : TArray<FString>(Maps))
					{
						if (Matches(Map, One) && Maps.Contains(Map) != Is(TEXT("add")))
						{
							Changed.Add(Map);
							Is(TEXT("add")) ? void(Maps.Add(Map)) : void(Maps.Remove(Map));
						}
					}
				}
				if (Changed.Num() == 0 || Maps.Num() == 0)
				{
					Out.Add(Msg(Is(TEXT("add")) ? TEXT("NoMapsAdded") : TEXT("NoMapsRemoved"), TEXT("%maplist%"), Title));
				}
				else
				{
					Table(Out, Changed, Msg(Is(TEXT("add")) ? TEXT("AddedMapToList") : TEXT("RemovedFromList")) + TEXT(" ") + Title);
					bMine ? void(Edit.Maps = Maps) : SetRotation(*Game, Maps);
				}
			}
			else if (Is(TEXT("find")))
			{
				const TArray<FString> Found = Known.FilterByPredicate([&Extra](const FString& M) { return Matches(M, Extra); });
				Found.Num() ? Table(Out, Found, Msg(TEXT("MapIsInRotation"), TEXT("%maplist%"), Title)) : void(Out.Add(Msg(TEXT("NoMapsFound"), TEXT("%maplist%"), Title)));
			}
		}
	}
	else if (Verb == TEXT("user"))
	{
		int32 i = 0;
		for (const FUser& U : GetUsers())
		{
			bool bIn = false;
			for (const auto& One : Logged)
			{
				bIn |= One.Key.IsValid() && One.Value.Name == U.Name;
			}
			if (CanManage(Who, U) && (Is(TEXT("list")) || (Is(TEXT("logged")) && bIn)))
			{
				Out.Add(FString::Printf(TEXT("%d) %s"), i, *U.Name));
			}
			++i;
		}
	}
	else if (Verb == TEXT("game") && Is(TEXT("changeto")))
	{
		if (Can(TEXT("Mt")))
		{
			Edit.bOn ? void(Out.Add(Msg(TEXT("MustEndGameEdit")))) : void(NextMode = FindMode(Extra));
		}
	}
	else if (Verb == TEXT("game"))
	{
		if (!Can(TEXT("Ms")))
		{
			return Out;
		}
		if (Is(TEXT("edit")))
		{
			const FString Mode = Extra.IsEmpty() ? Game->GetModeId() : FindMode(Extra);
			if (Edit.bOn && !Edit.By.IsStale())
			{
				Out.Add(Msg(TEXT("AlreadyEdited")));
			}
			else if (Mode.IsEmpty())
			{
				Out.Add(Msg(TEXT("EditFailed")));
			}
			else
			{
				Edit = FEdit();
				Edit.bOn = true;
				Edit.By = Player;
				Edit.Who = Who.Name;
				Edit.Mode = Mode;
				Edit.Maps = Mode == Game->GetModeId() ? GetRotation(*Game) : GetMaps(*Game, Mode);
				GetOption(*Game, TEXT("Mutator")).ParseIntoArray(Edit.Mutators, TEXT(","));
				Out.Add(Msg(TEXT("EditingClass"), TEXT("%Class%"), FArenaServerConfig::GameClassFromModeId(Mode)));
			}
		}
		else if (!bMine)
		{
			Out.Add(Msg(TEXT("NotEditing")));
		}
		else if (Is(TEXT("endedit")))
		{
			for (const FSetting& S : Settings)
			{
				if (const FString* const Value = Edit.Values.Find(S.Name))
				{
					ChangeSetting(*Game, S, *Value);
				}
			}
			NextOptions.Add(TEXT("Mutator"), FString::Join(Edit.Mutators, TEXT(",")));
			if (Edit.Mode == Game->GetModeId())
			{
				SetRotation(*Game, Edit.Maps);
			}
			Edit = FEdit();
			Out.Add(Msg(TEXT("EditingCompleted")));
		}
		else if (Is(TEXT("canceledit")))
		{
			Edit = FEdit();
			Out.Add(Msg(TEXT("EditingCancelled")));
		}
		else if (Is(TEXT("get")))
		{
			const TArray<FString> Masks = Split(Extra);
			for (const FSetting& S : Settings)
			{
				if (Masks.ContainsByPredicate([&S](const FString& Mask) { return Matches(S.Name, Mask); }))
				{
					const FString* const Value = Edit.Values.Find(S.Name);
					Out.Add(FString::Printf(TEXT("%s = %s"), S.Name, Value ? **Value : *GetSetting(*Game, S)));
				}
			}
			if (Out.Num() == 0)
			{
				Out.Add(Extra.Contains(TEXT("*")) || Extra.Contains(TEXT(" ")) ? Msg(TEXT("NoParamsFound")) : Msg(TEXT("UnknownParam"), TEXT("%Value%"), Extra));
			}
		}
		else if (Is(TEXT("set")))
		{
			FString Name = Extra, Value;
			Extra.Split(TEXT(" "), &Name, &Value);
			const FSetting* const S = Algo::FindByPredicate(Settings, [&Name](const FSetting& One) { return Name.Equals(One.Name, ESearchCase::IgnoreCase); });
			const TOptional<FString> Good = S ? CheckValue(*S, Value) : TOptional<FString>();
			if (Good)
			{
				Edit.Values.Add(S->Name, *Good);
			}
			Out.Add(Msg(Good ? TEXT("ParamModified") : TEXT("ParamNotModified")));
		}
	}
	else if (Verb == TEXT("mutators"))
	{
		if (Can(TEXT("Mu")))
		{
			const TArray<ArenaGUI2K4Pages::FMutatorInfo>& All = ArenaGUI2K4Pages::GetMutators();
			if (!bMine)
			{
				Out.Add(Msg(TEXT("MutNeedGameEdit")));
			}
			else if (Is(TEXT("used")) || Is(TEXT("unused")))
			{
				TArray<FString> List = Edit.Mutators;
				if (Is(TEXT("unused")))
				{
					List.Reset();
					for (const ArenaGUI2K4Pages::FMutatorInfo& M : All)
					{
						if (!Edit.Mutators.Contains(M.ClassName))
						{
							List.Add(M.ClassName);
						}
					}
				}
				for (int32 i = 0; i < List.Num(); ++i)
				{
					Out.Add(FString::Printf(TEXT("%d) %s"), i, *List[i]));
				}
				if (List.Num() == 0)
				{
					Out.Add(Msg(Is(TEXT("used")) ? TEXT("NoMutatorInUse") : TEXT("NoUnusedMuts")));
				}
			}
			else if (Is(TEXT("add")) || Is(TEXT("del")))
			{
				const bool bAdd = Is(TEXT("add"));
				for (const FString& Name : Split(Extra))
				{
					const ArenaGUI2K4Pages::FMutatorInfo* const M = All.FindByPredicate([&Name](const ArenaGUI2K4Pages::FMutatorInfo& One) { return One.ClassName.Equals(Name, ESearchCase::IgnoreCase) || One.ClassName.EndsWith(TEXT(".") + Name); });
					const bool bDone = M && Edit.Mutators.Contains(M->ClassName) != bAdd;
					if (bDone)
					{
						bAdd ? void(Edit.Mutators.Add(M->ClassName)) : void(Edit.Mutators.Remove(M->ClassName));
					}
					Out.Add(Msg(bAdd ? (bDone ? TEXT("AddedMutator") : TEXT("ErrAddingMutator")) : bDone ? TEXT("RemovedMutator") : TEXT("ErrRemovingMutator"), TEXT("%Mutator%"), Name));
				}
			}
		}
	}
	else if (Verb == TEXT("bots"))
	{
		if (Can(TEXT("Mb")))
		{
			const TArray<FString> Params = Split(Extra);
			const bool bNumber = Params.Num() == 1 && IsNumber(Params[0]);
			if (Is(TEXT("add")))
			{
				if (Game->GetBots().Num() >= 31)
				{
					Out.Add(Msg(TEXT("NoBotGameFull")));
				}
				else if (Params.Num() == 0 || bNumber)
				{
					AddBots(*Game, bNumber ? FCString::Atoi(*Params[0]) : 1);
				}
				else if (GS->Phase != EArenaMatchPhase::Playing)
				{
					Out.Add(Msg(TEXT("NoAddNamedBot")));
				}
				else
				{
					for (const FString& Mask : Params)
					{
						AddBots(*Game, 32, Mask);
					}
				}
			}
			else if (Is(TEXT("kill")))
			{
				if (Game->GetBots().Num() == 0)
				{
					Out.Add(Msg(TEXT("NoBotsPlaying")));
				}
				else if (Params.Num() == 0 || bNumber)
				{
					RemoveBots(*Game, bNumber ? FCString::Atoi(*Params[0]) : 1);
				}
				else
				{
					for (const FString& Mask : Params)
					{
						RemoveBots(*Game, 32, Mask);
					}
				}
			}
			else if (Is(TEXT("set")))
			{
				if (!bNumber)
				{
					Out.Add(Msg(TEXT("SetBotNeedVal")));
				}
				else if (ArenaDedicatedServer::IsServerMode())
				{
					ArenaDedicatedServer::ExecCommand(TEXT("minplayers ") + Params[0]);
				}
				else
				{
					const int32 Players = GS->PlayerArray.FilterByPredicate([](const APlayerState* PS) { return PS && !PS->IsABot() && !PS->IsOnlyASpectator(); }).Num();
					const int32 Wanted = FMath::Clamp(FCString::Atoi(*Params[0]) - Players, 0, 31) - Game->GetBots().Num();
					Wanted > 0 ? AddBots(*Game, Wanted) : RemoveBots(*Game, -Wanted);
				}
			}
		}
	}
	return Out;
}
}
