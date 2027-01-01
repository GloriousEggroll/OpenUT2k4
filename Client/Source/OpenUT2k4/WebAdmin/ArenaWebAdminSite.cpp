#include "ArenaWebAdminSite.h"

#include "../ArenaGUI2K4.h"
#include "../ArenaGUI2K4Pages.h"
#include "../ArenaGameMode.h"
#include "../ArenaGameState.h"
#include "../ArenaLocalMessages.h"
#include "../ArenaPlayerState.h"
#include "../ArenaSPData.h"
#include "../Net/UE2Server.h"
#include "../ArenaLevelBuilder.h"
#include "../ArenaMessages.h"
#include "../Net/UE2ServerPlayer.h"
#include "../OpenUT2k4.h"
#include "../Server/ArenaDedicatedServer.h"
#include "../Server/ArenaServerConfig.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/GameSession.h"
#include "Kismet/GameplayStatics.h"

namespace ArenaWebAdmin
{
namespace
{
	const TCHAR* const ServerAdmin = TEXT("UTServerAdmin");
	const TCHAR* const QueryCurrent = TEXT("xWebQueryCurrent");
	const TCHAR* const QueryDefaults = TEXT("xWebQueryDefaults");
	const TCHAR* const QueryAdmins = TEXT("xWebQueryAdmins");
	const TCHAR* const Dark = TEXT("#aaaaaa");
	const TCHAR* const Bright = TEXT("#3a7c8c");

	const TCHAR* const Modes[] = { TEXT("DM"), TEXT("TDM"), TEXT("CTF"), TEXT("BR"), TEXT("DOM"), TEXT("LMS"), TEXT("MUT"), TEXT("ONS"), TEXT("AS"), TEXT("INV") };

	/** xWebAdmin.WebSkin */
	struct FSkin
	{
		const TCHAR* Name;
		const TCHAR* Title;
		const TCHAR* Folder;
		const TCHAR* Style;
		const TCHAR* Colour;
	};
	const FSkin Skins[] = {
		{ TEXT("UT2K3Skin"), TEXT("Standard UT2K4"), TEXT(""), TEXT("ut2003.css"), TEXT("#243954") },
		{ TEXT("ClassicUT"), TEXT("Classic UT"), TEXT("ClassicUT/"), TEXT("classicut.css"), TEXT("#000000") },
		{ TEXT("UnrealAdminPage"), TEXT("the Unreal Admin Page"), TEXT("UnrealAdminPage/"), TEXT("UnrealAdminPage.css"), TEXT("#FFFFFF") },
		{ TEXT("UT2K3Stats"), TEXT("UT2K3 Stats"), TEXT("UT2K3Stats/"), TEXT("ut2003stats.css"), TEXT("#243954") },
	};
	int32 Skin = 0;
	bool bShowClass = false, bShowSequence = true;
	/** The map is being changed there. */
	TWeakObjectPtr<UWorld> Leaving;
	double LeavingSince = 0.0;

	/** xPrivilegeBase of the four classes of XAdmin: a class of rights and what is in it. */
	struct FRights
	{
		const TCHAR* Class;
		const TCHAR* Tag;
		const TCHAR* Text;
	};
	const FRights AllRights[] = {
		{ TEXT("xKickPrivs"), TEXT("K"), TEXT("Kick/Ban") }, { nullptr, TEXT("Kp"), TEXT("Kick Players") }, { nullptr, TEXT("Kb"), TEXT("Ban Players") }, { nullptr, TEXT("Ko"), TEXT("Kick Bots") },
		{ TEXT("xGamePrivs"), TEXT("M"), TEXT("Maps/Game Settings") }, { nullptr, TEXT("Mr"), TEXT("Restart Map") }, { nullptr, TEXT("Mt"), TEXT("Change Game Type") }, { nullptr, TEXT("Mm"), TEXT("Change Map") },
		{ nullptr, TEXT("Ml"), TEXT("Manages Map Rotation") }, { nullptr, TEXT("Ms"), TEXT("Game Settings") }, { nullptr, TEXT("Mu"), TEXT("Select Mutators") }, { nullptr, TEXT("Mb"), TEXT("Add/Remove Bots") }, { nullptr, TEXT("Ma"), TEXT("Game Status") },
		{ TEXT("xUserGroupPrivs"), TEXT("A"), TEXT("Users") }, { nullptr, TEXT("Al"), TEXT("List Admins") }, { nullptr, TEXT("Aa"), TEXT("Add/Remove Admins") }, { nullptr, TEXT("Ae"), TEXT("Edit Admins") },
		{ nullptr, TEXT("Ag"), TEXT("Assign Groups") }, { nullptr, TEXT("Am"), TEXT("Make Managers") },
		{ TEXT("xUserGroupPrivs"), TEXT("G"), TEXT("Groups") }, { nullptr, TEXT("Gl"), TEXT("List Groups") }, { nullptr, TEXT("Ga"), TEXT("Add/Remove Groups") }, { nullptr, TEXT("Ge"), TEXT("Edit Groups") },
		{ TEXT("xExtraPrivs"), TEXT("X"), TEXT("Miscellaneous") }, { nullptr, TEXT("Xb"), TEXT("Set Bot Skill") }, { nullptr, TEXT("Xc"), TEXT("Use Console") }, { nullptr, TEXT("Xp"), TEXT("Player List") },
		{ nullptr, TEXT("Xs"), TEXT("Change Webadmin Skin") }, { nullptr, TEXT("Xi"), TEXT("Manage Access Policies") }, { nullptr, TEXT("Xv"), TEXT("Voice Chat Management") }, { nullptr, TEXT("Xm"), TEXT("Match Setup") },
	};

	bool HasRight(const FString& List, const FString& Tag)
	{
		return (TEXT("|") + List + TEXT("|")).Contains(TEXT("|") + Tag + TEXT("|"), ESearchCase::CaseSensitive);
	}

	/** xAdminUser.ValidName, less what our file uses to tell its parts apart. */
	bool IsName(const FString& Name, int32 Least)
	{
		bool bGood = Name.Len() >= Least && Name.Len() <= 16;
		for (const TCHAR C : Name)
		{
			bGood &= (C < 128 && FChar::IsAlnum(C)) || FCString::Strchr(TEXT("!^*[]<>._-"), C) != nullptr;
		}
		return bGood;
	}

	FString Clean(const FString& Title)
	{
		FString Out;
		for (const TCHAR C : Title.Left(40))
		{
			Out.AppendChar(C < 32 || FCString::Strchr(TEXT("\"(),=;"), C) ? TEXT(' ') : C);
		}
		return Out.TrimStartAndEnd();
	}

	/** xWebQueryDefaults.ValidMask */
	bool IsMask(const FString& Mask)
	{
		TArray<FString> Parts;
		Mask.ParseIntoArray(Parts, TEXT("."), false);
		bool bGood = Parts.Num() >= 1 && Parts.Num() <= 4;
		for (int32 i = 0; i < Parts.Num(); ++i)
		{
			FString Digits = Parts[i];
			const bool bStar = Digits.RemoveFromEnd(TEXT("*"));
			bGood &= (!bStar || i == Parts.Num() - 1) && Digits.Len() <= 3 && (Digits.IsEmpty() ? bStar : Digits.IsNumeric() && !Digits.Contains(TEXT("-")) && !Digits.Contains(TEXT(".")) && FCString::Atoi(*Digits) <= 255);
			bGood &= bStar || Parts.Num() == 4;
		}
		return bGood;
	}
}

FSite::FSite(UWorld* InWorld, const ArenaAdmin::FUser& InUser, const FRequest& InRequest)
	: World(InWorld), User(InUser), Request(InRequest)
{
	Mode = InWorld ? InWorld->GetAuthGameMode<AArenaGameMode>() : nullptr;
	State = Mode ? Mode->GetArenaGameState() : nullptr;
}

// ---------------------------------------------------------------------------------------------
// Templates
// ---------------------------------------------------------------------------------------------

FString FSite::Load(const FString& File) const
{
	TArray<uint8> Bytes;
	const FString Folder = FString(TEXT("ServerAdmin/"));
	if (ReadFile(Folder + Skins[Skin].Folder + File, Bytes) || ReadFile(Folder + File, Bytes))
	{
		// (they are Latin-1: "charset=<%charset%>" there, ours is UTF-8)
		FString Text;
		Text.Reserve(Bytes.Num());
		for (const uint8 One : Bytes)
		{
			Text.AppendChar(TCHAR(One));
		}
		return Text;
	}
	const TCHAR* const Own = GetOwnTemplate(File);
	UE_CLOG(!Own, LogOpenUT2k4, Warning, TEXT("WebAdmin: there is no template %s"), *File);
	return Own ? FString(Own) : FString();
}

FString FSite::Fill(const FString& Template, int32 Depth) const
{
	FString Done;
	Done.Reserve(Template.Len() * 2);
	int32 At = 0;
	while (At < Template.Len())
	{
		const int32 Var = Template.Find(TEXT("<%"), ESearchCase::CaseSensitive, ESearchDir::FromStart, At);
		const int32 Inc = Template.Find(TEXT("<!-- #include file=\""), ESearchCase::IgnoreCase, ESearchDir::FromStart, At);
		const int32 Next = Var < 0 ? Inc : Inc < 0 ? Var : FMath::Min(Var, Inc);
		if (Next < 0)
		{
			break;
		}
		Done += Template.Mid(At, Next - At);
		const bool bVar = Next == Var;
		const int32 End = Template.Find(bVar ? TEXT("%>") : TEXT("-->"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Next);
		if (End < 0)
		{
			At = Next;
			break;
		}
		if (bVar)
		{
			Done += Values.FindRef(Template.Mid(Next + 2, End - Next - 2).ToLower());
			At = End + 2;
		}
		else
		{
			FString File = Template.Mid(Next + 20, End - Next - 20);
			File.Split(TEXT("\""), &File, nullptr);
			Done += Depth < 4 ? Fill(Load(File), Depth + 1) : FString();
			At = End + 3;
		}
	}
	return Done + Template.Mid(At);
}

FString FSite::Encode(const FString& Text)
{
	return Text.Replace(TEXT("&"), TEXT("&amp;")).Replace(TEXT("\""), TEXT("&quot;")).Replace(TEXT("'"), TEXT("&#39;")).Replace(TEXT("<"), TEXT("&lt;")).Replace(TEXT(">"), TEXT("&gt;"));
}

FString FSite::Escape(const FString& Text)
{
	const FTCHARToUTF8 Bytes(*Text);
	FString Done;
	for (int32 i = 0; i < Bytes.Length(); ++i)
	{
		const uint8 C = uint8(Bytes.Get()[i]);
		Done += C < 128 && (FChar::IsAlnum(TCHAR(C)) || C == '.' || C == '_' || C == '-') ? FString::Chr(TCHAR(C)) : FString::Printf(TEXT("%%%02X"), C);
	}
	return Done;
}

FString FSite::Link(const FString& URL, const FString& Html)
{
	return FString::Printf(TEXT("<a href='%s'>%s</a>"), *URL, *Html);
}

FString FSite::Cell(const TCHAR* Kind, const FString& Html)
{
	Put(TEXT("Content"), Html);
	return Include(Kind);
}

FString FSite::Row(const TCHAR* Kind, const FString& Cells)
{
	Put(TEXT("RowContent"), Cells);
	return Include(Kind);
}

FString FSite::CheckBox(const FString& Name, bool bOn, bool bDisabled)
{
	PutText(TEXT("CheckName"), Name);
	Put(TEXT("Checked"), bOn ? TEXT(" checked") : TEXT(""));
	Put(TEXT("Disabled"), bDisabled ? TEXT(" disabled") : TEXT(""));
	return Include(TEXT("checkbox"));
}

FString FSite::TextBox(const FString& Name, int32 Size, int32 Length, const FString& Value)
{
	PutText(TEXT("TextName"), Name);
	Put(TEXT("TextSize"), FString::Printf(TEXT("size=\"%d\""), Size));
	Put(TEXT("TextLength"), FString::Printf(TEXT("maxlength=\"%d\""), Length));
	PutText(TEXT("TextValue"), Value);
	return Include(TEXT("textbox"));
}

FString FSite::Button(const TCHAR* Name, const FString& Caption)
{
	Put(TEXT("SubmitName"), Name);
	PutText(TEXT("SubmitValue"), Caption);
	return Include(TEXT("submit_button"));
}

FString FSite::Radio(const TCHAR* Name, const TCHAR* Value, bool bOn)
{
	Put(TEXT("RadioGroup"), Name);
	Put(TEXT("RadioValue"), Value);
	Put(TEXT("Selected"), bOn ? TEXT(" checked") : TEXT(""));
	return Include(TEXT("radio_button"));
}

FString FSite::Select(const FString& Name, const FString& Options)
{
	PutText(TEXT("SelectName"), Name);
	Put(TEXT("ListOptions"), Options);
	return Include(TEXT("select"));
}

FString FSite::Option(const FString& Value, const FString& Text, bool bSelected)
{
	return FString::Printf(TEXT("<option value=\"%s\"%s>%s</option>"), *Encode(Value), bSelected ? TEXT(" selected") : TEXT(""), *Encode(Text));
}

FString FSite::Words(const TCHAR* Class, const TCHAR* Key, const TCHAR* Ours) const
{
	return ArenaGUI2K4::Loc(TEXT("XWebAdmin"), Class, Key, Ours);
}

FString FSite::GameName(const FString& ModeId) const
{
	const FString Class = FArenaServerConfig::GameClassFromModeId(ModeId);
	FString Package, Short = Class;
	Class.Split(TEXT("."), &Package, &Short);
	const FString Stock = ArenaSP::GetStockValue(Class, TEXT("GameName"));
	return ArenaGUI2K4::Loc(*Package, *Short, TEXT("GameName"), Stock.IsEmpty() ? ModeId : Stock);
}

FString FSite::GameTypes(const FString& Now, bool bClass) const
{
	TArray<TPair<FString, FString>> List;
	for (const TCHAR* const One : Modes)
	{
		List.Emplace(GameName(One), FArenaServerConfig::GameClassFromModeId(One));
	}
	List.Sort([](const TPair<FString, FString>& A, const TPair<FString, FString>& B) { return A.Key < B.Key; });
	FString Done;
	for (const TPair<FString, FString>& One : List)
	{
		Done += Option(One.Value, bClass ? One.Key + TEXT(" : ") + One.Value : One.Key, One.Value == FArenaServerConfig::GameClassFromModeId(Now));
	}
	return Done;
}

bool FSite::Can(const TCHAR* Privileges) const
{
	TArray<FString> List;
	FString(Privileges).ParseIntoArray(List, TEXT("|"));
	return List.ContainsByPredicate([this](const FString& One) { return User.Can(*One); });
}

void FSite::MapTitle()
{
	FArenaLayoutInfo Info;
	const FString Map = ArenaAdmin::GetMap(*Mode);
	PutText(TEXT("SubTitle"), GameName(Mode->GetModeId()) + TEXT(" in ") + (AArenaLevelBuilder::FindLayout(Map, Info) && !Info.DisplayName.IsEmpty() ? Info.DisplayName : Map));
}

void FSite::ShowMessage(const FString& Title, const FString& Message)
{
	PutText(TEXT("Section"), Title);
	PutText(TEXT("Message"), Message);
	Show(TEXT("message"));
}

void FSite::Denied()
{
	ShowMessage(Words(ServerAdmin, TEXT("AccessDeniedText"), TEXT("Access Denied")), Words(ServerAdmin, TEXT("NoPrivs"), TEXT("You don't have the rights that this page needs.")));
}

void FSite::Status(const FString& Message, bool bGood)
{
	Put(TEXT("Status"), FString::Printf(TEXT("<font color='%s'>%s</font><br>"), bGood ? TEXT("#33cc66") : TEXT("Yellow"), *Encode(Message)));
}

void FSite::Travel(const FString& URL)
{
	if (!ArenaAdmin::Travel(*Mode, URL))
	{
		ShowMessage(Words(ServerAdmin, TEXT("Error"), TEXT("Error")), TEXT("There is no such map here."));
		return;
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("WebAdmin: %s changes the map: %s"), *User.Name, *URL);
	Leaving = World;
	LeavingSince = FPlatformTime::Seconds();
	ShowMessage(Words(ServerAdmin, TEXT("WaitTitle"), TEXT("Please Wait")), Words(ServerAdmin, TEXT("MapChanging"), TEXT("The server is changing maps. That takes some seconds.")));
}

// ---------------------------------------------------------------------------------------------
// UTServerAdmin
// ---------------------------------------------------------------------------------------------

void FSite::Answer(FReply& Reply)
{
	Put(TEXT("CSS"), Skins[Skin].Style);
	Put(TEXT("BODYBG"), Skins[Skin].Colour);
	Put(TEXT("charset"), TEXT("utf-8"));
	const FString& Page = Request.Page;
	if (Page.EndsWith(TEXT(".css")))
	{
		Reply.Type = TEXT("text/css; charset=utf-8");
		if (!ReadFile(TEXT("ServerAdmin/") + FString(Skins[Skin].Folder) + Page, Reply.Body) && !ReadFile(TEXT("ServerAdmin/") + Page, Reply.Body))
		{
			Reply.Set(GetOwnTemplate(TEXT("ut2003.css")));
		}
		return;
	}
	// what the original's skin "UT2K3 Stats" asks for: rows in turns
	Put(TEXT("CellClass"), TEXT("n"));
	if (Page.IsEmpty() || Page == TEXT("rootframe"))
	{
		RootFrame();
	}
	else if (Page == TEXT("mainmenu"))
	{
		Header();
	}
	else if (!Mode || !State || (Leaving == World && World.IsValid() && FPlatformTime::Seconds() - LeavingSince < 20.0))
	{
		ShowMessage(Words(ServerAdmin, TEXT("WaitTitle"), TEXT("Please Wait")), Words(ServerAdmin, TEXT("MapChanging"), TEXT("The server is changing maps. That takes some seconds.")));
	}
	else if (!Current(Page) && !Defaults(Page) && !Admins(Page))
	{
		ShowMessage(Words(ServerAdmin, TEXT("Error"), TEXT("Error")), TEXT("Page not found!"));
	}
	Reply.Set(Out);
}

void FSite::RootFrame()
{
	if (Request.Has(TEXT("ChangeSkin")) && Can(TEXT("Xs")))
	{
		for (int32 i = 0; i < UE_ARRAY_COUNT(Skins); ++i)
		{
			Skin = Request.Sent(TEXT("WebSkin")) == Skins[i].Name ? i : Skin;
		}
	}
	const FString Asked = Request.Get(TEXT("Group"));
	const FString Group = Asked == TEXT("defaultsframe") || Asked == TEXT("adminsframe") ? Asked : FString(TEXT("currentframe"));
	Put(TEXT("HeaderURI"), TEXT("mainmenu?Group=") + Group);
	Put(TEXT("BottomURI"), Group);
	PutText(TEXT("ServerName"), Mode ? ArenaAdmin::GetSetting(*Mode, *ArenaAdmin::GetSettings().FindByPredicate([](const ArenaAdmin::FSetting& S) { return FCString::Strcmp(S.Name, TEXT("ServerName")) == 0; })) : FString());
	Show(TEXT("rootframe"));
}

void FSite::Header()
{
	const struct { const TCHAR* Page; const TCHAR* Class; const TCHAR* Title; const TCHAR* Needs; } Groups[] = {
		{ TEXT("currentframe"), QueryCurrent, TEXT("Current"), TEXT("X|K|M|Xs|Xc|Xp|Xi|Kp|Kb|Ko|Mb|Mt|Mm|Mu|Ma") },
		{ TEXT("defaultsframe"), QueryDefaults, TEXT("Defaults"), TEXT("G|M|X|Gt|Ml|Ms|Xi|Xb") },
		{ TEXT("adminsframe"), QueryAdmins, TEXT("Admins & Groups"), TEXT("A|G|Al|Aa|Ae|Ag|Am|Gl|Ga|Ge") } };
	const FString Asked = Request.Get(TEXT("Group"), TEXT("currentframe"));
	FString Menu, Here;
	for (const auto& G : Groups)
	{
		const FString Title = Words(G.Class, TEXT("Title"), G.Title);
		Here = Asked == G.Page ? Title : Here;
		Put(TEXT("MenuLink"), FString(TEXT("rootframe?Group=")) + G.Page);
		PutText(TEXT("MenuTitle"), Title.Replace(TEXT("&amp;"), TEXT("&")));
		Menu += Include(Can(G.Needs) ? TEXT("mainmenu_item") : TEXT("mainmenu_itemd"));
	}
	PutText(TEXT("AdminName"), User.Name);
	PutText(TEXT("Location"), Here.Replace(TEXT("&amp;"), TEXT("&")));
	Put(TEXT("HeaderMenu"), Menu);
	Put(TEXT("HeaderColSpan"), TEXT("2"));
	if (Can(TEXT("Xs")) && !GetFolder().IsEmpty())
	{
		FString List;
		for (const FSkin& S : Skins)
		{
			List += Option(S.Name, S.Title, &S == &Skins[Skin]);
		}
		Put(TEXT("HeaderColSpan"), TEXT("3"));
		Put(TEXT("SkinSelect"), Select(TEXT("WebSkin"), List));
		Put(TEXT("WebSkinSelect"), Include(TEXT("mainmenu_items")));
	}
	Show(TEXT("mainmenu"));
}

// ---------------------------------------------------------------------------------------------
// xWebQueryCurrent
// ---------------------------------------------------------------------------------------------

bool FSite::Current(const FString& Page)
{
	const TCHAR* const Titles[] = { TEXT("Current Game"), TEXT("Player List"), TEXT("Server Console"), TEXT("Mutators"), TEXT("Bots"), TEXT("Restart Map") };
	const TCHAR* const Pages[] = { TEXT("current_game"), TEXT("current_players"), TEXT("current_console"), TEXT("current_mutators"), TEXT("current_bots"), TEXT("current_restart") };
	const auto Title = [&](int32 i) { return ArenaGUI2K4Pages::LocArray(TEXT("XWebAdmin"), QueryCurrent, TEXT("CurrentLinks"), i, Titles[i]); };
	int32 Asked = 0;
	for (int32 i = 0; i < UE_ARRAY_COUNT(Pages); ++i)
	{
		Asked = Request.Get(TEXT("Page")) == Pages[i] ? i : Asked;
		if (Page == Pages[i])
		{
			PutText(TEXT("Section"), Title(i));
		}
	}
	Put(TEXT("PostAction"), Page);
	if (Page == TEXT("currentframe"))
	{
		Put(TEXT("IndexURI"), FString(TEXT("current_menu?Page=")) + Pages[Asked]);
		Put(TEXT("MainURI"), Pages[Asked]);
		Show(TEXT("currentframe"));
	}
	else if (Page == TEXT("current_menu"))
	{
		const TCHAR* const URIs[] = { TEXT("Game"), TEXT("Players"), TEXT("Console"), TEXT("Mutators"), TEXT("Bots"), TEXT("Restart") };
		const TCHAR* const Links[] = { TEXT("GameLink"), TEXT("PlayerLink"), TEXT("ConsoleLink"), TEXT("MutatorLink"), TEXT("BotsLink"), TEXT("RestartLink") };
		Put(TEXT("DefaultBG"), Dark);
		for (int32 i = 0; i < UE_ARRAY_COUNT(Pages); ++i)
		{
			Put(*(FString(URIs[i]) + TEXT("BG")), i == Asked ? Bright : Dark);
			Put(*(FString(URIs[i]) + TEXT("URI")), FString(TEXT("currentframe?Page=")) + Pages[i]);
			PutText(Links[i], Title(i));
		}
		Show(TEXT("current_menu"));
	}
	else if (Page == Pages[1]) Players();
	else if (Page == Pages[0]) Game();
	else if (Page == Pages[3]) Mutators();
	else if (Page == Pages[4]) Bots();
	else if (Page == Pages[5] || Page == TEXT("defaults_restart"))
	{
		// the original does it as soon as the page is opened, by a link of the menu; that link asks first here
		if (!Can(TEXT("Mr|Mt|Mm|Ms|Mu|Ml")))
		{
			Denied();
		}
		else if (Request.Has(TEXT("Restart")))
		{
			Travel(TEXT("?restart"));
		}
		else
		{
			MapTitle();
			PutText(TEXT("Section"), Title(5));
			Put(TEXT("Message"), FString::Printf(TEXT("<form method=\"post\" action=\"%s\">%s</form>"), *Page, *Button(TEXT("Restart"), Title(5))));
			Show(TEXT("message"));
		}
	}
	else if (Page.StartsWith(TEXT("current_console")))
	{
		PutText(TEXT("Section"), Title(2));
		Console();
	}
	else
	{
		return false;
	}
	return true;
}

void FSite::Players()
{
	if (!Can(TEXT("Xp|Kp|Kb|Ko")))
	{
		Denied();
		return;
	}
	const bool bKick = Can(TEXT("Kp")), bBan = Can(TEXT("Kb")), bBots = Can(TEXT("Ko|Mb"));
	const bool bTeams = State->IsTeamGame();
	TArray<AArenaPlayerState*> List;
	for (APlayerState* const PS : State->PlayerArray)
	{
		if (AArenaPlayerState* const One = Cast<AArenaPlayerState>(PS); One && !One->IsActorBeingDestroyed())
		{
			List.Add(One);
		}
	}
	for (AArenaPlayerState* const PS : TArray<AArenaPlayerState*>(List))
	{
		const FString Id = FString::FromInt(PS->GetPlayerId());
		AController* const Bot = PS->IsABot() ? Cast<AController>(PS->GetOwner()) : nullptr;
		bool bGone = false;
		if (!PS->IsABot())
		{
			bGone = bBan && Request.Has(*(TEXT("Ban") + Id)) ? ArenaAdmin::Kick(*PS, ArenaAdmin::EKick::Ban) : bKick && Request.Has(*(TEXT("Kick") + Id)) && ArenaAdmin::Kick(*PS, ArenaAdmin::EKick::Kick);
		}
		else if (Bot && bBots && Request.Has(*(TEXT("Kick") + Id)))
		{
			bGone = ArenaAdmin::RemoveBots(*Mode, 1, PS->GetPlayerName()) > 0;
		}
		if (bGone)
		{
			UE_LOG(LogOpenUT2k4, Log, TEXT("WebAdmin: %s removes player %s"), *User.Name, *Id);
			List.Remove(PS);
		}
	}
	const ArenaAdmin::FSetting* const Least = ArenaAdmin::GetSettings().FindByPredicate([](const ArenaAdmin::FSetting& S) { return FCString::Strcmp(S.Name, TEXT("MinPlayers")) == 0; });
	if (Least && Can(TEXT("Ms")) && Least->SecurityLevel <= User.GetSecurityLevel())
	{
		if (Request.Has(TEXT("SetMinPlayers")))
		{
			ArenaAdmin::ChangeSetting(*Mode, *Least, Request.Sent(TEXT("MinPlayers")));
		}
		PutText(TEXT("MinPlayers"), ArenaAdmin::GetSetting(*Mode, *Least));
		Put(TEXT("MinPlayerPart"), Include(TEXT("current_players_minp")));
	}

	const FString Asked = Request.Get(TEXT("Sort"), TEXT("Name")), Last = Request.Get(TEXT("Last"));
	const TCHAR* Sort = TEXT("Name");
	for (const TCHAR* const One : { TEXT("Team"), TEXT("Ping"), TEXT("Score") })
	{
		Sort = Asked == One ? One : Sort;
	}
	const bool bReverse = Last == Sort && Request.Get(TEXT("ReverseSort")).IsEmpty();
	Put(TEXT("Sort"), Sort);
	FString Heads;
	const auto Head = [&](const TCHAR* Title, bool bLink)
	{
		Put(TEXT("HeadTitle"), Title);
		Put(TEXT("ReverseSort"), bReverse && FCString::Strcmp(Title, Sort) == 0 ? TEXT("?ReverseSort=True") : TEXT(""));
		Heads += Include(bLink ? TEXT("current_players_list_head_link") : TEXT("current_players_list_head"));
	};
	if (bKick || bBots) Head(TEXT("Kick"), false);
	if (bBan) Head(TEXT("Ban"), false);
	Head(TEXT("Name"), true);
	if (bTeams) Head(TEXT("Team"), true);
	Head(TEXT("Ping"), true);
	Head(TEXT("Score"), true);
	Head(TEXT("IP"), false);
	Head(TEXT("Global ID"), false);
	Put(TEXT("TableHeaders"), Heads);
	const FString What(Sort);
	const auto IsLess = [&What](const AArenaPlayerState& A, const AArenaPlayerState& B)
	{
		const int32 By = What == TEXT("Team") ? A.Team - B.Team : What == TEXT("Ping") ? int32(A.GetPingInMilliseconds()) - int32(B.GetPingInMilliseconds())
			: What == TEXT("Score") ? int32(B.GetScore()) - int32(A.GetScore()) : 0;
		return By != 0 ? By < 0 : A.GetPlayerName().Compare(B.GetPlayerName(), ESearchCase::IgnoreCase) < 0;
	};
	List.StableSort([&](const AArenaPlayerState& A, const AArenaPlayerState& B) { return bReverse ? IsLess(B, A) : IsLess(A, B); });
	FString Rows;
	const FString Blank = TEXT("&nbsp;");
	for (const AArenaPlayerState* const PS : List)
	{
		const FString Id = FString::FromInt(PS->GetPlayerId());
		const AUE2RemoteController* const Remote = Cast<AUE2RemoteController>(PS->GetOwner());
		FString Cells;
		if (bKick || bBots)
		{
			Cells += Cell(TEXT("cell_center"), (PS->IsABot() ? bBots : bKick && Remote) ? CheckBox(TEXT("Kick") + Id, false) : FString());
		}
		if (bBan)
		{
			Cells += Cell(TEXT("cell_center"), Remote ? CheckBox(TEXT("Ban") + Id, false) : FString());
		}
		Cells += Cell(TEXT("cell_left_nowrap"), Nowrap(PS->GetPlayerName() + (PS->IsOnlyASpectator() ? TEXT(" (Spectator) ") : PS->IsABot() ? TEXT(" (Bot) ") : TEXT(""))));
		if (bTeams)
		{
			const TCHAR* const Colour = PS->Team == 0 ? TEXT("Red") : TEXT("Blue");
			Cells += Cell(TEXT("cell_center_nowrap"), PS->Team == 0 || PS->Team == 1 ? FString::Printf(TEXT("<span style='background-color: %s'>&nbsp;&nbsp;</span>&nbsp;%s"), Colour, Colour) : Blank);
		}
		Cells += Cell(TEXT("cell_center"), FString::FromInt(int32(PS->GetPingInMilliseconds())));
		Cells += Cell(TEXT("cell_center"), FString::FromInt(int32(PS->GetScore())));
		FString Address = Remote ? ArenaHost::GetUE2PlayerAddress(Remote->ConnId) : FString();
		Address.Split(TEXT(":"), &Address, nullptr, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		Cells += Cell(TEXT("cell_center"), Blank + Encode(Address));
		Cells += Cell(TEXT("cell_center"), Blank + (Remote ? Encode(ArenaHost::GetUE2PlayerId(Remote->ConnId)) : FString()));
		Rows += Row(TEXT("row_left"), Cells);
	}
	if (List.Num() == 0)
	{
		PutText(TEXT("SpanContent"), Words(QueryCurrent, TEXT("NoPlayersConnected"), TEXT("** No Players Connected **")));
		Put(TEXT("SpanLength"), TEXT("6"));
		Rows = Row(TEXT("row_center"), Include(TEXT("cell_colspan")));
	}
	Put(TEXT("PlayerList"), Rows);
	if (const int32 Which = (bKick || bBots ? 1 : 0) + (bBan ? 2 : 0))
	{
		const TCHAR* const Captions[] = { TEXT("Kick"), TEXT("Ban"), TEXT("Kick/Ban") };
		Put(TEXT("KickButton"), Button(TEXT("Kick"), ArenaGUI2K4Pages::LocArray(TEXT("XWebAdmin"), QueryCurrent, TEXT("KickButtonText"), Which - 1, Captions[Which - 1])));
	}
	PutText(TEXT("PageHelp"), TEXT("Bots cannot be banned."));
	MapTitle();
	Show(TEXT("current_players"));
}

void FSite::Game()
{
	if (!Can(TEXT("Mt|Mm")))
	{
		Denied();
		return;
	}
	const FString Switch = Words(ServerAdmin, TEXT("SwitchText"), TEXT("Switch"));
	const FString Wanted = Can(TEXT("Mt")) ? FArenaServerConfig::ModeIdFromGameClass(Request.Get(TEXT("GameTypeSelect"))) : FString();
	const FString Shown = Wanted.IsEmpty() ? Mode->GetModeId() : Wanted;
	const bool bBoth = Request.Has(TEXT("SwitchGameTypeAndMap"));
	if (bBoth || Request.Has(TEXT("SwitchMap")))
	{
		const FString Map = Request.Sent(TEXT("MapSelect"));
		const FString Into = bBoth ? Shown : Mode->GetModeId();
		bBoth && !Can(TEXT("Mt")) ? Denied() : Travel(ArenaAdmin::GetMaps(*Mode, Into).Contains(Map) ? Map + TEXT("?game=") + FArenaServerConfig::GameClassFromModeId(Into) : FString(TEXT("-")));
		return;
	}
	if (Can(TEXT("Ma")))
	{
		FString Rows;
		for (const APlayerState* const PS : State->PlayerArray)
		{
			const AArenaPlayerState* const One = Cast<AArenaPlayerState>(PS);
			if (One && !One->IsABot() && !One->IsOnlyASpectator())
			{
				PutText(TEXT("PlayerName"), One->GetPlayerName());
				Put(TEXT("Kills"), FString::FromInt(One->Kills));
				Put(TEXT("Deaths"), FString::FromInt(One->Deaths));
				Put(TEXT("Suicides"), FString::FromInt(One->Suicides));
				Put(TEXT("MultiKills"), FString::FromInt(One->NumMultiKills));
				Put(TEXT("Sprees"), FString::FromInt(One->NumSprees));
				Rows += Include(TEXT("current_game_stat_table_row"));
			}
		}
		Put(TEXT("StatRows"), Rows.IsEmpty() ? FString::Printf(TEXT("<tr><td colspan=\"6\" align=\"center\"> %s </td></tr>"), *Encode(Words(QueryCurrent, TEXT("NoPlayersConnected"), TEXT("** No Players Connected **")))) : Rows);
		Put(TEXT("GameState"), Include(TEXT("current_game_stat_table")));
	}
	FString Maps;
	const ArenaAdmin::FMapLists& Lists = ArenaAdmin::GetMapLists(*Mode, Shown);
	const FString Now = ArenaAdmin::GetMap(*Mode);
	for (const FString& Map : Lists.Lists[Lists.Active].Maps)
	{
		Maps += Option(Map, Map, Map == Now);
	}
	if (Can(TEXT("Mt")))
	{
		Put(TEXT("GameTypeSelect"), Cell(TEXT("cell_left"), Select(TEXT("GameTypeSelect"), GameTypes(Shown, false))));
		Put(TEXT("GameTypeButton"), Button(TEXT("SwitchGameType"), Switch));
	}
	else
	{
		Put(TEXT("GameTypeSelect"), Cell(TEXT("cell_left"), Encode(GameName(Shown))));
	}
	Put(TEXT("MapSelect"), Cell(TEXT("cell_left"), Select(TEXT("MapSelect"), Maps)));
	Put(TEXT("MapButton"), Button(Shown == Mode->GetModeId() ? TEXT("SwitchMap") : TEXT("SwitchGameTypeAndMap"), Switch));
	PutText(TEXT("PageHelp"), Words(QueryCurrent, TEXT("NoteGamePage"), TEXT("Choose a kind of game to see its maps, then a map to play.")));
	MapTitle();
	Show(TEXT("current_game"));
}

void FSite::Console()
{
	if (!Can(TEXT("Xc")))
	{
		Denied();
		return;
	}
	if (Request.Page == TEXT("current_console_log"))
	{
		FString Lines;
		for (const FString& One : GetNotes())
		{
			Lines += TEXT("&gt; ") + Encode(One) + TEXT("<br>\n");
		}
		Put(TEXT("RefreshMeta"), TEXT("<meta http-equiv=\"refresh\" CONTENT=\"5; URL=current_console_log#END\">"));
		Put(TEXT("LogText"), Lines);
		PutText(TEXT("PageHelp"), Words(QueryCurrent, TEXT("NoteConsolePage"), TEXT("Say something to the players, or enter a command of an administrator.")));
		MapTitle();
		Show(TEXT("current_console_log"));
		return;
	}
	if (Request.Page == TEXT("current_console_send"))
	{
		Put(TEXT("DefaultSendText"), TEXT("say "));
		Put(TEXT("PostAction"), TEXT("current_console"));
		Show(TEXT("current_console_send"));
		return;
	}
	FString Text = Request.Sent(TEXT("SendText")).Left(200).TrimStartAndEnd();
	if (!Text.IsEmpty())
	{
		Text.RemoveFromStart(TEXT("admin "), ESearchCase::IgnoreCase);
		if (Text.StartsWith(TEXT("say "), ESearchCase::IgnoreCase))
		{
			ArenaHost::UE2ServerSay(Text.Mid(4)); // (it comes back as a note)
			for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
			{
				if (It->Get() && !Cast<AUE2RemoteController>(It->Get())) // (who sits at the host's computer)
				{
					ArenaMessages::Write(World.Get(), TEXT("WebAdmin: ") + Text.Mid(4), NAME_None, ArenaMessages::FTo::One(It->Get()));
				}
			}
		}
		else
		{
			// the commands that an administrator has in the game; the master of a dedicated server has its console's too. The original runs
			// whatever the engine's own console knows.
			Note(TEXT("WebAdmin: > ") + Text);
			TArray<FString> Answers = ArenaAdmin::Run(World.Get(), User, Text);
			if (Answers.Num() == 0 && User.IsMaster() && ArenaDedicatedServer::IsServerMode())
			{
				ArenaDedicatedServer::ExecCommand(Text).ParseIntoArrayLines(Answers);
			}
			for (const FString& One : Answers)
			{
				Note(TEXT("WebAdmin: ") + One);
			}
		}
	}
	Put(TEXT("LogURI"), TEXT("current_console_log"));
	Put(TEXT("SayURI"), TEXT("current_console_send"));
	Show(TEXT("current_console"));
}

void FSite::Mutators()
{
	if (!Can(TEXT("Mu")))
	{
		Denied();
		return;
	}
	TArray<ArenaGUI2K4Pages::FMutatorInfo> All = ArenaGUI2K4Pages::GetMutators().FilterByPredicate([](const ArenaGUI2K4Pages::FMutatorInfo& M) { return M.bCanRun; });
	All.Sort([](const ArenaGUI2K4Pages::FMutatorInfo& A, const ArenaGUI2K4Pages::FMutatorInfo& B) { return A.FriendlyName < B.FriendlyName; });
	TMap<FString, int32> InGroup;
	for (const ArenaGUI2K4Pages::FMutatorInfo& M : All)
	{
		++InGroup.FindOrAdd(M.GroupName);
	}
	const auto IsGroup = [&InGroup](const ArenaGUI2K4Pages::FMutatorInfo& M) { return !M.GroupName.IsEmpty() && InGroup.FindRef(M.GroupName) > 1; };
	const FString* const Next = ArenaAdmin::GetNextOptions().Find(TEXT("Mutator"));
	TArray<FString> Used;
	(Next ? *Next : UGameplayStatics::ParseOption(TEXT("?") + Mode->GetMatchOptions(), TEXT("Mutator"))).ParseIntoArray(Used, TEXT(","));
	if (Request.Has(TEXT("SetMutes")))
	{
		TArray<FString> Chosen;
		for (const ArenaGUI2K4Pages::FMutatorInfo& M : All)
		{
			if (IsGroup(M) ? Request.Sent(*M.GroupName) == M.ClassName : Request.Has(*M.ClassName))
			{
				Chosen.Add(M.ClassName);
			}
		}
		if (Chosen != Used)
		{
			Used = Chosen;
			ArenaAdmin::GetNextOptions().Add(TEXT("Mutator"), FString::Join(Used, TEXT(",")));
		}
	}
	const auto IsUsed = [&Used](const ArenaGUI2K4Pages::FMutatorInfo& M) { return Used.Contains(M.ClassName); };
	FString Rows;
	for (const ArenaGUI2K4Pages::FMutatorInfo& M : All)
	{
		if (IsUsed(M))
		{
			const FString Name = Cell(TEXT("cell_left"), Encode(M.FriendlyName));
			Rows += Row(TEXT("row_left"), Name + Cell(TEXT("cell_left"), Encode(M.Description)));
		}
	}
	if (!Rows.IsEmpty())
	{
		PutText(TEXT("TableTitle"), Words(QueryCurrent, TEXT("SelectedMutators"), TEXT("Selected Mutators")));
		Put(TEXT("TableRows"), Rows);
		Put(TEXT("SelectedTable"), Include(TEXT("current_mutators_table")));
	}
	Rows.Reset();
	InGroup.KeySort([](const FString& A, const FString& B) { return A < B; });
	for (const TPair<FString, int32>& Group : InGroup)
	{
		if (Group.Key.IsEmpty() || Group.Value < 2)
		{
			continue;
		}
		PutText(TEXT("GroupName"), Group.Key);
		Put(TEXT("Checked"), All.ContainsByPredicate([&](const ArenaGUI2K4Pages::FMutatorInfo& M) { return M.GroupName == Group.Key && IsUsed(M); }) ? TEXT("") : TEXT(" checked"));
		Rows += Include(TEXT("current_mutators_group"));
		for (const ArenaGUI2K4Pages::FMutatorInfo& M : All)
		{
			if (M.GroupName == Group.Key)
			{
				PutText(TEXT("MutatorClass"), M.ClassName);
				PutText(TEXT("MutatorName"), M.FriendlyName);
				PutText(TEXT("MutatorDesc"), M.Description);
				Put(TEXT("Checked"), IsUsed(M) ? TEXT(" checked") : TEXT(""));
				Rows += Include(TEXT("current_mutators_group_row"));
			}
		}
	}
	for (const ArenaGUI2K4Pages::FMutatorInfo& M : All)
	{
		if (!IsGroup(M))
		{
			const FString Name = Cell(TEXT("cell_left_nowrap"), CheckBox(M.ClassName, IsUsed(M)) + TEXT("&nbsp;") + Encode(M.FriendlyName));
			Rows += Row(TEXT("row_left"), Name + Cell(TEXT("cell_left"), Encode(M.Description)));
		}
	}
	PutText(TEXT("TableTitle"), Words(QueryCurrent, TEXT("PickMutators"), TEXT("Select desired mutators")));
	Put(TEXT("TableRows"), Rows);
	Put(TEXT("ChooseTable"), Include(TEXT("current_mutators_table")));
	PutText(TEXT("PageHelp"), Words(QueryCurrent, TEXT("NoteMutatorsPage"), TEXT("They are used from the next map, or a restart of this one, on.")));
	MapTitle();
	Show(TEXT("current_mutators"));
}

void FSite::Bots()
{
	if (!Can(TEXT("Mb")))
	{
		Denied();
		return;
	}
	const bool bInMatch = State->Phase == EArenaMatchPhase::Playing;
	const auto Find = [this](const FString& Name) -> const AArenaPlayerState*
	{
		for (const TObjectPtr<AController>& Bot : Mode->GetBots())
		{
			if (Bot && Bot->PlayerState && Bot->PlayerState->GetPlayerName() == Name)
			{
				return Bot->GetPlayerState<AArenaPlayerState>();
			}
		}
		return nullptr;
	};
	// xUtil.GetPlayerList, by species
	TMap<FString, TArray<FString>> Species;
	for (const ArenaSP::FPlayerRecord& One : ArenaSP::Get().Players)
	{
		const FString Name = ArenaSP::GetStockValue(One.Species, TEXT("SpeciesName"));
		Species.FindOrAdd(Name.IsEmpty() ? FString(TEXT("Human")) : Name).AddUnique(One.DefaultName);
	}
	Species.KeySort([](const FString& A, const FString& B) { return A < B; });
	int32 All = 0;
	for (TPair<FString, TArray<FString>>& One : Species)
	{
		One.Value.Sort();
		All += One.Value.Num();
	}
	const auto Tell = [this](int32 Num, bool bAdded)
	{
		const FString What = bAdded ? Words(QueryCurrent, TEXT("Added"), TEXT("added.")) : Words(QueryCurrent, TEXT("Removed"), TEXT("removed."));
		Status(FString::FromInt(Num) + TEXT(" ") + (Num == 1 ? Words(QueryCurrent, TEXT("SingleBotStatus"), TEXT("bot was %Action%")) : Words(QueryCurrent, TEXT("BotStatus"), TEXT("bots were %Action%"))).Replace(TEXT("%Action%"), *What), Num > 0);
	};
	if (Request.Has(TEXT("addbotnum")))
	{
		const int32 Num = FMath::Clamp(FCString::Atoi(*Request.Sent(TEXT("addnum"))), 0, 31);
		const bool bAdd = Request.Sent(TEXT("BotAction")).Equals(TEXT("Add"), ESearchCase::IgnoreCase);
		Tell(Num == 0 ? 0 : bAdd ? ArenaAdmin::AddBots(*Mode, Num) : ArenaAdmin::RemoveBots(*Mode, Num), bAdd);
	}
	else if (Request.Has(TEXT("selectbots")) && bInMatch)
	{
		int32 i = 0;
		for (const TPair<FString, TArray<FString>>& One : Species)
		{
			for (int32 j = 0; j < One.Value.Num(); ++j)
			{
				const bool bOld = Request.Has(*FString::Printf(TEXT("BotX%d.%d"), i, j)), bNew = Request.Has(*FString::Printf(TEXT("Bot%d.%d"), i, j));
				if (bOld != bNew)
				{
					bNew ? ArenaAdmin::AddBots(*Mode, 1, One.Value[j]) : ArenaAdmin::RemoveBots(*Mode, 1, One.Value[j]);
				}
			}
			++i;
		}
	}
	Put(TEXT("DisabledBots"), bInMatch ? TEXT("") : TEXT(" DISABLED"));
	FString Left, Right;
	int32 i = 0, Before = 0;
	for (const TPair<FString, TArray<FString>>& One : Species)
	{
		PutText(TEXT("SpeciesName"), One.Key);
		FString List = Include(TEXT("current_bots_species"));
		for (int32 j = 0; j < One.Value.Num(); ++j)
		{
			Put(TEXT("BotIndex"), FString::Printf(TEXT("%d.%d"), i, j));
			PutText(TEXT("BotName"), One.Value[j]);
			const AArenaPlayerState* const PS = Find(One.Value[j]);
			if (PS)
			{
				Put(TEXT("BotColor"), PS->Team == 0 ? TEXT("Red") : PS->Team == 1 ? TEXT("Blue") : TEXT(""));
				Put(TEXT("BotTeamName"), PS->Team == 0 ? TEXT("Red") : PS->Team == 1 ? TEXT("Blue") : TEXT(""));
			}
			List += Include(PS ? TEXT("current_bots_row_sel") : TEXT("current_bots_row"));
		}
		Put(TEXT("BotList"), List);
		(Before + One.Value.Num() / 2 < All / 2 ? Left : Right) += Include(TEXT("current_bots_species_group"));
		Before += One.Value.Num();
		++i;
	}
	Put(TEXT("LeftBotTable"), Left);
	Put(TEXT("RightBotTable"), Right);
	PutText(TEXT("PageHelp"), Words(QueryCurrent, TEXT("NoteBotsPage"), TEXT("Bots can be chosen by name once the match has started.")));
	MapTitle();
	Show(TEXT("current_bots"));
}

// ---------------------------------------------------------------------------------------------
// xWebQueryDefaults
// ---------------------------------------------------------------------------------------------

bool FSite::Defaults(const FString& Page)
{
	if (!Page.StartsWith(TEXT("defaults")))
	{
		return false;
	}
	if (!Can(TEXT("G|M|X|Gt|Ml|Ms|Xi|Xb")))
	{
		Denied();
		return true;
	}
	MapTitle();
	Put(TEXT("PostAction"), Page);
	if (Page == TEXT("defaultsframe"))
	{
		bShowClass ^= Request.Has(TEXT("ShowGameType"));
		const FString Asked = FArenaServerConfig::ModeIdFromGameClass(Request.Get(TEXT("GameType")));
		const FString Class = FArenaServerConfig::GameClassFromModeId(Asked.IsEmpty() ? Mode->GetModeId() : Asked);
		FString Which = TEXT("defaults_maps");
		for (const TCHAR* const One : { TEXT("defaults_rules"), TEXT("defaults_ippolicy"), TEXT("defaults_restart") })
		{
			Which = Request.Get(TEXT("Page")) == One ? FString(One) : Which;
		}
		const FString Filter = Request.Get(TEXT("Filter")).IsEmpty() ? FString() : TEXT("&Filter=") + Escape(Request.Get(TEXT("Filter")));
		Put(TEXT("IndexURI"), TEXT("defaults_menu?GameType=") + Class + TEXT("&Page=") + Which + Filter);
		Put(TEXT("MainURI"), Which + TEXT("?GameType=") + Class + Filter);
		Show(TEXT("defaultsframe"));
	}
	else if (Page == TEXT("defaults_menu")) DefaultsMenu();
	else if (Page == TEXT("defaults_maps")) Maps();
	else if (Page == TEXT("defaults_rules")) Rules();
	else if (Page == TEXT("defaults_ippolicy")) Policies();
	else return Page == TEXT("defaults_restart") && Current(Page);
	return true;
}

void FSite::DefaultsMenu()
{
	const FString Asked = FArenaServerConfig::ModeIdFromGameClass(Request.Get(TEXT("GameType")));
	const FString Its = Asked.IsEmpty() ? Mode->GetModeId() : Asked;
	const FString Class = FArenaServerConfig::GameClassFromModeId(Its);
	if (Can(TEXT("Mt")))
	{
		Put(TEXT("GameTypeButton"), Button(TEXT("GameTypeSet"), Words(ServerAdmin, TEXT("Update"), TEXT("Update"))));
		Put(TEXT("GameTypeSelect"), Select(TEXT("GameType"), GameTypes(Its, bShowClass)));
		Put(TEXT("ShowGametypeText"), bShowClass ? TEXT("X") : TEXT("?"));
	}
	else
	{
		PutText(TEXT("GameTypeSelect"), GameName(Its));
	}
	FString Menu;
	const auto Add = [&](const TCHAR* Page, const FString& Title, const FString& Filter = FString())
	{
		Put(TEXT("URI"), TEXT("defaultsframe?GameType=") + Class + TEXT("&Page=") + Page + (Filter.IsEmpty() ? TEXT("") : TEXT("&Filter=") + Escape(Filter)));
		PutText(TEXT("URIText"), Title);
		Menu += Include(TEXT("defaults_menu_row"));
	};
	Add(TEXT("defaults_maps"), Words(QueryDefaults, TEXT("DefaultsMapsLink"), TEXT("Maps")));
	TArray<FString> Groups;
	for (const ArenaAdmin::FSetting& S : ArenaAdmin::GetSettings())
	{
		Groups.AddUnique(S.Group);
	}
	Groups.Sort();
	for (const FString& One : Groups)
	{
		Add(TEXT("defaults_rules"), One, One);
	}
	Add(TEXT("defaults_ippolicy"), Words(QueryDefaults, TEXT("DefaultsIPPolicyLink"), TEXT("Access Policies")));
	Menu += TEXT("<br>");
	Add(TEXT("defaults_restart"), Words(QueryDefaults, TEXT("DefaultsRestartLink"), TEXT("Restart Level")));
	Put(TEXT("Content"), Menu);
	Put(TEXT("DefaultBG"), Dark);
	PutText(TEXT("GameType"), Class);
	PutText(TEXT("Filter"), Request.Get(TEXT("Filter")));
	PutText(TEXT("Page"), Request.Get(TEXT("Page")));
	Put(TEXT("PostAction"), TEXT("defaultsframe"));
	Show(TEXT("defaults_menu"));
}

void FSite::Maps()
{
	if (!Can(TEXT("Ml")))
	{
		Denied();
		return;
	}
	const FString Asked = FArenaServerConfig::ModeIdFromGameClass(Request.Get(TEXT("GameType")));
	const FString Its = Asked.IsEmpty() ? Mode->GetModeId() : Asked;
	ArenaAdmin::FMapLists& All = ArenaAdmin::GetMapLists(*Mode, Its);
	const TArray<FString> Known = ArenaAdmin::GetMaps(*Mode, Its);
	const FString Number = Request.Sent(TEXT("MapListNum"));
	int32 Now = Number.IsNumeric() && All.Lists.IsValidIndex(FCString::Atoi(*Number)) ? FCString::Atoi(*Number) : All.Active;
	const FString Title = Clean(Request.Sent(TEXT("ListName")));
	const FString Move = Request.Sent(TEXT("MoveMap")).TrimStartAndEnd();
	const auto NotIn = [&Known](const TArray<FString>& List) { return Known.FilterByPredicate([&List](const FString& M) { return !List.Contains(M); }); };
	bShowSequence ^= Request.Has(TEXT("ShowSequence"));
	bool bChanged = false;
	TArray<FString> Marked;
	if (!Move.IsEmpty())
	{
		TArray<FString>& List = All.Lists[Now].Maps;
		const TArray<FString> Before = List;
		const int32 By = FMath::Clamp(FMath::Abs(FCString::Atoi(*Request.Sent(TEXT("MoveMapCount")))), 1, 999);
		const TArray<FString> Outside = Request.GetAll(TEXT("ExcludeMapsSelect")), Inside = Request.GetAll(TEXT("IncludeMapsSelect"));
		if (Move == TEXT(">") || Move == TEXT(">>"))
		{
			Marked = NotIn(List).FilterByPredicate([&](const FString& M) { return Move == TEXT(">>") || Outside.Contains(M); });
			List.Append(Marked);
		}
		else if (Move == TEXT("<") || Move == TEXT("<<"))
		{
			Marked = List.FilterByPredicate([&](const FString& M) { return Move == TEXT("<<") || Inside.Contains(M); });
			List.RemoveAll([&Marked](const FString& M) { return Marked.Contains(M); });
		}
		else if (Move == TEXT("Up") || Move == TEXT("Down"))
		{
			const bool bUp = Move == TEXT("Up");
			for (int32 n = 0; n < List.Num(); ++n)
			{
				const int32 i = bUp ? n : List.Num() - 1 - n;
				if (const FString Map = List[i]; Inside.Contains(Map) && !Marked.Contains(Map))
				{
					// (those in front of it that are moved as well stay in front)
					const int32 To = bUp ? FMath::Max(Marked.Num(), i - By) : FMath::Min(List.Num() - 1 - Marked.Num(), i + By);
					List.RemoveAt(i);
					List.Insert(Map, To);
					Marked.Add(Map);
					n = -1; // (from the start: the others have moved)
				}
			}
		}
		bChanged = List != Before;
	}
	if (Request.Has(TEXT("New")))
	{
		All.Lists.Add({ Title.IsEmpty() ? FString(TEXT("New")) : Title, All.Lists[Now].Maps });
		Now = All.Lists.Num() - 1;
		bChanged = true;
	}
	else if (Request.Has(TEXT("Delete")) && All.Lists.Num() > 1)
	{
		All.Lists.RemoveAt(Now);
		const bool bWasActive = All.Active == Now;
		All.Active -= All.Active > Now ? 1 : 0;
		All.Active = bWasActive ? 0 : All.Active;
		Now = All.Active;
		bChanged = true;
	}
	else if (Request.Has(TEXT("Save")) || Request.Has(TEXT("Use")))
	{
		bChanged |= !Title.IsEmpty() && All.Lists[Now].Title != Title;
		All.Lists[Now].Title = Title.IsEmpty() ? All.Lists[Now].Title : Title;
		if (Request.Has(TEXT("Use")))
		{
			ArenaAdmin::UseMapList(*Mode, Its, Now);
			bChanged = false;
		}
	}
	if (bChanged && Now == All.Active)
	{
		ArenaAdmin::UseMapList(*Mode, Its, Now);
	}
	else if (bChanged)
	{
		ArenaAdmin::SaveLists();
	}
	const auto List = [&Marked](const TArray<FString>& Maps, bool bNumbers)
	{
		FString Html;
		for (int32 i = 0; i < Maps.Num(); ++i)
		{
			Html += Option(Maps[i], (bNumbers ? FString::FromInt(i + 1) + TEXT(" ") : FString()) + Maps[i], Marked.Contains(Maps[i]));
		}
		return Html.IsEmpty() ? FString(TEXT("<option value=\"\">*** None ***</option>")) : Html;
	};
	FString Titles;
	for (int32 i = 0; i < All.Lists.Num(); ++i)
	{
		Titles += Option(FString::FromInt(i), All.Lists[i].Title, i == Now);
	}
	PutText(TEXT("GameType"), FArenaServerConfig::GameClassFromModeId(Its));
	Put(TEXT("Session"), TEXT("Session"));
	PutText(TEXT("MapListName"), All.Lists[Now].Title);
	Put(TEXT("MapListOptions"), Titles);
	Put(TEXT("ExcludeMapsOptions"), List(NotIn(All.Lists[Now].Maps), false));
	Put(TEXT("IncludeMapsOptions"), List(All.Lists[Now].Maps, bShowSequence));
	Put(TEXT("ShowSequence"), bShowSequence ? TEXT("Hide Sequence Numbers") : TEXT("Show Sequence Numbers"));
	PutText(TEXT("Section"), Words(QueryDefaults, TEXT("DefaultsMapsLink"), TEXT("Maps")));
	PutText(TEXT("PageHelp"), Words(QueryDefaults, TEXT("NoteMapsPage"), TEXT("'Save' keeps the name of a list, 'Use' makes it the one that is played.")));
	Show(TEXT("defaults_maps"));
}

void FSite::Rules()
{
	if (!Can(TEXT("Ms")))
	{
		Denied();
		return;
	}
	const FString Asked = FArenaServerConfig::ModeIdFromGameClass(Request.Get(TEXT("GameType")));
	const FString Its = Asked.IsEmpty() ? Mode->GetModeId() : Asked;
	const FString Class = FArenaServerConfig::GameClassFromModeId(Its);
	const FString Filter = Request.Get(TEXT("Filter"));
	const FString Mark = Include(TEXT("defaults_mark"));
	const FString Short = Class.Mid(Class.Find(TEXT(".")) + 1) + TEXT(".");
	FString Rows, Wrong;
	for (const ArenaAdmin::FSetting& S : ArenaAdmin::GetSettings())
	{
		if (Filter != S.Group || S.SecurityLevel > User.GetSecurityLevel() || (S.Mode && Its != S.Mode))
		{
			continue;
		}
		const FString Name = Short + S.Name;
		if (Request.Has(TEXT("Save")))
		{
			const FString Given = Request.Sent(*Name);
			if (!ArenaAdmin::ChangeSetting(*Mode, S, S.bCheck ? FString(Given.IsEmpty() ? TEXT("0") : TEXT("1")) : Given, Its))
			{
				Wrong = S.Text;
			}
		}
		const FString Value = ArenaAdmin::GetSetting(*Mode, S, Its);
		const bool bShared = Filter == TEXT("Bots") || Filter == TEXT("Server");
		Put(TEXT("Mark"), bShared ? Mark : FString());
		Put(TEXT("DisplayText"), Nowrap(S.Text));
		Put(TEXT("HintText"), Nowrap(S.Text));
		Put(TEXT("SecLevel"), TEXT("&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;") + (User.IsMaster() ? FString::FromInt(S.SecurityLevel) : FString()));
		FString Field;
		if (S.bCheck)
		{
			Field = CheckBox(Name, Value == TEXT("1"));
		}
		else if (FCString::Strcmp(S.Name, TEXT("GameDifficulty")) == 0)
		{
			const TArray<FString>& Levels = ArenaSP::Get().Defaults.DifficultyLevels;
			for (int32 i = S.Min; i <= S.Max; ++i)
			{
				Field += Option(FString::FromInt(i), Levels.IsValidIndex(i) ? Levels[i] : FString::FromInt(i), FCString::Atoi(*Value) == i);
			}
			Field = Select(Name, Field);
		}
		else
		{
			Field = S.Max > 0 ? TextBox(Name, 3, 3, Value) + FString::Printf(TEXT(" (%d - %d)"), S.Min, S.Max) : TextBox(Name, 40, 64, Value);
		}
		Put(TEXT("FormObject"), Cell(TEXT("cell_left_nowrap"), Field));
		Rows += Include(TEXT("defaults_row"));
	}
	if (!Wrong.IsEmpty())
	{
		Status(TEXT("Not a value for this: ") + Wrong, false);
	}
	Put(TEXT("TableContent"), Rows.IsEmpty() ? Encode(Words(QueryDefaults, TEXT("CannotModify"), TEXT("** You cannot modify any settings in this section **"))) : Rows);
	PutText(TEXT("Section"), Filter);
	PutText(TEXT("Filter"), Filter);
	PutText(TEXT("GameType"), Class);
	PutText(TEXT("SubmitValue"), Words(ServerAdmin, TEXT("Accept"), TEXT("Accept")));
	PutText(TEXT("PageHelp"), Words(QueryDefaults, TEXT("NoteRulesPage"), TEXT("Settings of the game. They are used from the next map on.")));
	Show(TEXT("defaults_rules"));
}

void FSite::Policies()
{
	if (!Can(TEXT("Xi")))
	{
		Denied();
		return;
	}
	TArray<FString>& All = ArenaAdmin::GetIPPolicies();
	const auto Index = [this](const TCHAR* Name) { const FString Value = Request.Get(Name); return Value.IsNumeric() ? FCString::Atoi(*Value) : -1; };
	if (Request.Has(TEXT("Update")))
	{
		const FString Mask = Request.Sent(TEXT("IPMask")).TrimStartAndEnd();
		const int32 At = Index(TEXT("IpNo"));
		if (!IsMask(Mask))
		{
			Status(TEXT("Not an address (10.0.0.1, 10.0.0.*): ") + Mask, false);
		}
		else if (At >= 0)
		{
			const FString Line = (Request.Sent(TEXT("AcceptDeny")) == TEXT("DENY") ? TEXT("DENY;") : TEXT("ACCEPT;")) + Mask;
			All.IsValidIndex(At) ? void(All[At] = Line) : void(All.Add(Line));
			ArenaAdmin::SaveLists();
		}
	}
	else if (Request.Has(TEXT("Delete")))
	{
		if (const int32 Id = Index(TEXT("IDNo")); Id >= 0)
		{
			ArenaHost::UnbanUE2(Id);
		}
		else if (const int32 At = Index(TEXT("IpNo")); All.IsValidIndex(At))
		{
			All.RemoveAt(At);
			ArenaAdmin::SaveLists();
		}
	}
	FString Rows;
	const TArray<FString> Bans = ArenaHost::GetUE2BanList();
	for (int32 i = 0; i < Bans.Num(); ++i)
	{
		PutText(TEXT("PolicyType"), Words(QueryDefaults, TEXT("IDBan"), TEXT("(Global Ban)")));
		Put(TEXT("PolicyCell"), Encode(Bans[i]) + TEXT("&nbsp;&nbsp;"));
		Put(TEXT("PostAction"), FString::Printf(TEXT("defaults_ippolicy?IDNo=%d"), i));
		Put(TEXT("UpdateButton"), FString());
		Rows += Include(TEXT("defaults_ippolicy_row"));
	}
	const FString Accept = Encode(Words(ServerAdmin, TEXT("Accept"), TEXT("Accept"))), Deny = Encode(Words(ServerAdmin, TEXT("Deny"), TEXT("Deny")));
	for (int32 i = 0; i < All.Num(); ++i)
	{
		FString What, Mask;
		All[i].Split(TEXT(";"), &What, &Mask);
		const FString Yes = Radio(TEXT("AcceptDeny"), TEXT("ACCEPT"), What.Equals(TEXT("ACCEPT"), ESearchCase::IgnoreCase));
		const FString No = Radio(TEXT("AcceptDeny"), TEXT("DENY"), What.Equals(TEXT("DENY"), ESearchCase::IgnoreCase));
		const FString Box = TextBox(TEXT("IPMask"), 15, 25, Mask);
		Put(TEXT("UpdateButton"), Button(TEXT("Update"), Words(ServerAdmin, TEXT("Update"), TEXT("Update"))));
		Put(TEXT("PolicyType"), Yes + TEXT(" ") + Accept + TEXT("<br>") + No + TEXT(" ") + Deny);
		Put(TEXT("PolicyCell"), Box + TEXT("&nbsp;&nbsp;"));
		Put(TEXT("PostAction"), FString::Printf(TEXT("defaults_ippolicy?IpNo=%d"), i));
		Rows += Include(TEXT("defaults_ippolicy_row"));
	}
	Put(TEXT("Policies"), Rows);
	Put(TEXT("PostAction"), FString::Printf(TEXT("defaults_ippolicy?IpNo=%d"), All.Num()));
	PutText(TEXT("Section"), Words(QueryDefaults, TEXT("DefaultsIPPolicyLink"), TEXT("Access Policies")));
	PutText(TEXT("PageHelp"), Words(QueryDefaults, TEXT("NotePolicyPage"), TEXT("Banned players are added by themselves; addresses can be added here.")));
	Show(TEXT("defaults_ippolicy"));
}

// ---------------------------------------------------------------------------------------------
// xWebQueryAdmins
// ---------------------------------------------------------------------------------------------

bool FSite::Admins(const FString& Page)
{
	const bool bFrame = Page == TEXT("adminsframe"), bMenu = Page == TEXT("admins_menu"), bHome = Page == TEXT("admins_home"), bAccount = Page == TEXT("admins_account");
	if (!bFrame && !bMenu && !bHome && !bAccount && !Page.StartsWith(TEXT("users_")) && !Page.StartsWith(TEXT("groups_")))
	{
		return false;
	}
	Put(TEXT("PostAction"), Page);
	if (bFrame)
	{
		Put(TEXT("IndexURI"), TEXT("admins_menu"));
		Put(TEXT("MainURI"), TEXT("admins_home"));
		Show(TEXT("adminsframe"));
	}
	else if (bMenu)
	{
		Put(TEXT("Title"), Words(QueryAdmins, TEXT("AdminPageTitle"), TEXT("Users &amp; Groups Management")));
		Put(TEXT("UsersHomeURI"), TEXT("admins_home"));
		Put(TEXT("UserAccountURI"), TEXT("admins_account"));
		Put(TEXT("UsersAddURI"), TEXT("users_add"));
		Put(TEXT("GroupsAddURI"), TEXT("groups_add"));
		Put(TEXT("UsersBrowseURI"), TEXT("users_browse"));
		Put(TEXT("GroupsBrowseURI"), TEXT("groups_browse"));
		Show(TEXT("admins_menu"));
	}
	else if (bHome)
	{
		PutText(TEXT("AdminName"), User.Name);
		PutText(TEXT("Section"), Words(QueryAdmins, TEXT("AdminHomeTitle"), TEXT("Admin Home Page")));
		Put(TEXT("PageHelp"), Words(QueryAdmins, TEXT("NoteUserHomePage"), TEXT("Welcome to Admins &amp; Groups Management")));
		Show(TEXT("admins_home"));
	}
	else if (bAccount) Account();
	else if (Page == TEXT("users_browse")) BrowseUsers();
	else if (Page == TEXT("users_add")) EditUser(true);
	else if (Page == TEXT("users_edit")) EditUser(false);
	else if (Page == TEXT("users_groups")) UserGroups(false);
	else if (Page == TEXT("users_mgroups")) UserGroups(true);
	else if (Page == TEXT("groups_browse")) BrowseGroups();
	else if (Page == TEXT("groups_add")) EditGroup(true);
	else if (Page == TEXT("groups_edit")) EditGroup(false);
	else return false;
	return true;
}

TArray<FString> FSite::GetOwnGroups() const
{
	TArray<FString> Names;
	for (const ArenaAdmin::FGroup& G : ArenaAdmin::GetGroups())
	{
		if (User.IsMaster() || (!G.IsMaster() && User.ManagedGroups.Contains(G.Name)))
		{
			Names.Add(G.Name);
		}
	}
	Names.Sort();
	return Names;
}

bool FSite::MayEdit(const ArenaAdmin::FUser& Whom) const
{
	return ArenaAdmin::CanManage(User, Whom) && (User.IsMaster() || !Whom.IsMaster());
}

FString FSite::Rights(const FString& Has, bool bReadOnly)
{
	FString Html, Head, Items;
	bool bAny = false;
	int32 Column = 0, Tag = 0;
	const TCHAR* Class = nullptr;
	const auto Finish = [&]()
	{
		if (bAny)
		{
			Put(TEXT("PrivilegeRows"), Items);
			Html += Head + Include(TEXT("admins_priv_table"));
		}
		Items.Reset();
		bAny = false;
		Column = 0;
	};
	for (const FRights& R : AllRights)
	{
		const bool bMine = User.Can(R.Tag);
		if (R.Class)
		{
			Finish();
			Tag = Class && FCString::Strcmp(Class, R.Class) == 0 ? Tag : 0; // (one list of names for a class of the original, which may hold two groups)
			Class = R.Class;
		}
		PutText(TEXT("Text"), ArenaGUI2K4Pages::LocArray(TEXT("XAdmin"), Class, TEXT("Tags"), Tag++, R.Text));
		if (R.Class)
		{
			Put(TEXT("Checkbox"), CheckBox(R.Tag, HasRight(Has, R.Tag), bReadOnly || !bMine));
			Head = Include(TEXT("privs_header"));
			bAny = bMine;
		}
		else if (bMine)
		{
			Items += Column > 0 && Column % 3 == 0 ? TEXT("</tr><tr>") : TEXT("");
			++Column;
			bAny = true;
			Put(TEXT("Checkbox"), CheckBox(R.Tag, HasRight(Has, R.Tag) && !HasRight(Has, FString(R.Tag).Left(1)), bReadOnly));
			Items += Include(TEXT("privs_element"));
		}
	}
	Finish();
	return Html.IsEmpty() ? Encode(Words(QueryAdmins, TEXT("CannotAssignPrivs"), TEXT("You cannot assign privileges"))) : Html;
}

FString FSite::TakeRights(const FString& Old) const
{
	// FixPrivs: what one doesn't have oneself stays as it is, the rest is as chosen
	TArray<FString> Now;
	for (const FRights& R : AllRights)
	{
		const bool bMine = User.Can(R.Tag);
		if (bMine ? Request.Has(R.Tag) && !Now.Contains(FString(R.Tag).Left(1)) : HasRight(Old, R.Tag))
		{
			Now.Add(R.Tag);
		}
	}
	return FString::Join(Now, TEXT("|"));
}

void FSite::Account()
{
	ArenaAdmin::FUser* const Own = ArenaAdmin::FindUser(User.Name);
	if (Request.Has(TEXT("edit")))
	{
		const FString Password = Request.Sent(TEXT("Password"));
		if (!Own)
		{
			Status(TEXT("This password is that of the server's own settings."), false);
		}
		else if (Password.Len() < 6)
		{
			Status(Words(QueryAdmins, TEXT("PasswordError"), TEXT("A password needs at least six characters.")), false);
		}
		else
		{
			ArenaAdmin::SetPassword(*Own, Password);
			ArenaAdmin::Save();
			Status(TEXT("The password has been changed."), true);
		}
	}
	// (the original writes the password into the page; ours isn't kept in a form that could be read)
	PutText(TEXT("NameValue"), User.Name);
	Put(TEXT("PrivTable"), Rights(User.Privileges, true));
	PutText(TEXT("SubmitValue"), Words(ServerAdmin, TEXT("Accept"), TEXT("Accept")));
	PutText(TEXT("Section"), Words(QueryAdmins, TEXT("AdminAccountTitle"), TEXT("Account")));
	PutText(TEXT("PageHelp"), Words(QueryAdmins, TEXT("NoteAccountPage"), TEXT("Your password and your rights.")));
	Show(TEXT("admins_account"));
}

void FSite::BrowseUsers()
{
	if (!Can(TEXT("Al|Aa|Ae|Ag|Am")))
	{
		Denied();
		return;
	}
	const FString What = Words(QueryAdmins, TEXT("User"), TEXT("user"));
	if (const FString Name = Request.Get(TEXT("delete")); !Name.IsEmpty() && Can(TEXT("Aa")))
	{
		const ArenaAdmin::FUser* const Whom = ArenaAdmin::FindUser(Name);
		if (!Whom)
		{
			Status(Words(QueryAdmins, TEXT("InvalidItem"), TEXT("There is no such %Item%.")).Replace(TEXT("%Item%"), *What), false);
		}
		else if (!MayEdit(*Whom))
		{
			Status(Words(QueryAdmins, TEXT("InsufficientPrivs"), TEXT("Your rights are not enough for %Action% this %Item%.")).Replace(TEXT("%Action%"), TEXT("deleting")).Replace(TEXT("%Item%"), *What), false);
		}
		else
		{
			const FString Gone = Whom->Name;
			ArenaAdmin::GetUsers().RemoveAll([&Gone](const ArenaAdmin::FUser& U) { return U.Name == Gone; });
			ArenaAdmin::Save();
			Status(Words(QueryAdmins, TEXT("UserRemoved"), TEXT("%UserName% has been removed.")).Replace(TEXT("%UserName%"), *Gone), true);
		}
	}
	const FString Delete = Encode(Words(ServerAdmin, TEXT("DeleteText"), TEXT("Delete")));
	TArray<ArenaAdmin::FUser> List = ArenaAdmin::GetUsers().FilterByPredicate([this](const ArenaAdmin::FUser& U) { return MayEdit(U); });
	List.Sort([](const ArenaAdmin::FUser& A, const ArenaAdmin::FUser& B) { return A.Name < B.Name; });
	FString Rows;
	if (List.Num() == 0)
	{
		Rows = Row(TEXT("row_left"), Cell(TEXT("cell_left"), Encode(Words(QueryAdmins, TEXT("NoneItemText"), TEXT("There is no %Item%.")).Replace(TEXT("%Item%"), *What))));
	}
	else
	{
		const FString Name = Cell(TEXT("cell_left"), Encode(Words(QueryAdmins, TEXT("NameText"), TEXT("Name"))));
		Rows = Row(TEXT("row_left"), Name + Cell(TEXT("cell_left"), Encode(Words(QueryAdmins, TEXT("Privileges"), TEXT("Privileges")))));
	}
	for (const ArenaAdmin::FUser& U : List)
	{
		const FString Id = Escape(U.Name);
		Put(TEXT("Username"), Can(TEXT("Ae|Aa")) ? Link(TEXT("users_edit?edit=") + Id, Encode(U.Name)) : Encode(U.Name));
		PutText(TEXT("Privileges"), U.Privileges);
		Put(TEXT("Groups"), Can(TEXT("Ag")) ? Link(TEXT("users_groups?edit=") + Id, TEXT("Groups")) : FString());
		Put(TEXT("Managed"), Can(TEXT("Am")) ? Link(TEXT("users_mgroups?edit=") + Id, TEXT("Managed Groups")) : FString());
		Put(TEXT("Delete"), Can(TEXT("Aa")) ? Link(TEXT("users_browse?delete=") + Id, Delete) : FString());
		Rows += Include(TEXT("users_row"));
	}
	Put(TEXT("BrowseList"), Rows);
	PutText(TEXT("Section"), Words(QueryAdmins, TEXT("BrowseUsersTitle"), TEXT("Browse Available Users")));
	PutText(TEXT("PageHelp"), Words(QueryAdmins, TEXT("NoteUsersBrowsePage"), TEXT("The administrators that you may change.")));
	Show(TEXT("users_browse"));
}

void FSite::EditUser(bool bNew)
{
	if (!Can(bNew ? TEXT("Aa") : TEXT("Aa|Ae")))
	{
		Denied();
		return;
	}
	const FString What = Words(QueryAdmins, TEXT("User"), TEXT("user"));
	ArenaAdmin::FUser* Whom = bNew ? nullptr : ArenaAdmin::FindUser(Request.Get(TEXT("edit")));
	if (!bNew && (!Whom || !MayEdit(*Whom)))
	{
		Whom ? Denied() : ShowMessage(Words(QueryAdmins, TEXT("AdminNotFound"), TEXT("Admin Not Found")), Words(QueryAdmins, TEXT("DoesNotExist"), TEXT("The %Item% does not exist.")).Replace(TEXT("%Item%"), *What));
		return;
	}
	const TArray<FString> Groups = GetOwnGroups();
	const FString Name = Request.Sent(TEXT("Username")), Password = Request.Sent(TEXT("Password")), Group = Request.Sent(TEXT("Usergroup"));
	FString Wrong, Has = Whom ? Whom->Privileges : FString();
	const bool bSent = Request.Has(bNew ? TEXT("addnew") : TEXT("mod"));
	if (bSent)
	{
		const bool bOther = !Whom || Name != Whom->Name;
		const ArenaAdmin::FUser* const Same = ArenaAdmin::FindUser(Name);
		Has = TakeRights(Has);
		Wrong = bOther && !IsName(Name, 1) ? Words(QueryAdmins, TEXT("InvalidCharacters"), TEXT("There are characters in the name of the %Item% that can't be used.")).Replace(TEXT("%Item%"), *What)
			: bOther && Same && Same != Whom ? Words(QueryAdmins, TEXT("NameExists"), TEXT("There is already such a")) + TEXT(" ") + What
			: (bNew || !Password.IsEmpty()) && Password.Len() < 6 ? Words(QueryAdmins, TEXT("PasswordError"), TEXT("A password needs at least six characters."))
			: bNew && !Groups.Contains(Group) ? Words(QueryAdmins, TEXT("YouMustSelect"), TEXT("You must select a")) + TEXT(" ") + Words(QueryAdmins, TEXT("Group"), TEXT("group")) : FString();
		if (Wrong.IsEmpty())
		{
			if (bNew)
			{
				Whom = &ArenaAdmin::GetUsers().AddDefaulted_GetRef();
				Whom->Groups.Add(Group);
			}
			Whom->Name = Name;
			Whom->Privileges = Has;
			if (!Password.IsEmpty())
			{
				ArenaAdmin::SetPassword(*Whom, Password);
			}
			ArenaAdmin::Save();
			Status(TEXT("Saved."), true);
		}
		else
		{
			Status(Wrong, false);
		}
	}
	const bool bAdding = !Whom;
	PutText(TEXT("NameValue"), Whom ? Whom->Name : Name);
	Put(TEXT("PrivTable"), Rights(Has, false));
	FString List;
	for (const FString& One : Groups)
	{
		List += Option(One, One, One == Group);
	}
	Put(TEXT("Groups"), List.IsEmpty() ? FString(TEXT("<option value=\"\">None</option>")) : List);
	Put(TEXT("PostAction"), bAdding ? TEXT("users_add") : TEXT("users_edit"));
	Put(TEXT("SubmitName"), bAdding ? TEXT("addnew") : TEXT("mod"));
	PutText(TEXT("SubmitValue"), bAdding ? Words(QueryAdmins, TEXT("AddUserButton"), TEXT("Add Admin")) : Words(QueryAdmins, TEXT("EditUserButton"), TEXT("Modify Admin")));
	PutText(TEXT("Section"), bAdding ? Words(QueryAdmins, TEXT("AddUserTitle"), TEXT("Add a New Administrator")) : Words(QueryAdmins, TEXT("EditUserTitle"), TEXT("Modify an Administrator")));
	PutText(TEXT("PageHelp"), (bAdding ? Words(QueryAdmins, TEXT("NoteUserAddPage"), TEXT("A new administrator, with a password that nobody guesses.")) : Words(QueryAdmins, TEXT("NoteUserEditPage"), TEXT("The rights of an administrator.")))
		+ (bAdding ? TEXT("") : TEXT(" An empty password leaves the present one as it is.")));
	Show(bAdding ? TEXT("users_add") : TEXT("users_edit"));
}

void FSite::UserGroups(bool bManaged)
{
	if (!Can(bManaged ? TEXT("Am") : TEXT("Ag")))
	{
		Denied();
		return;
	}
	ArenaAdmin::FUser* const Whom = ArenaAdmin::FindUser(Request.Get(TEXT("edit")));
	if (!Whom || !MayEdit(*Whom))
	{
		Whom ? Denied() : ShowMessage(Words(QueryAdmins, TEXT("AdminNotFound"), TEXT("Admin Not Found")), Words(QueryAdmins, TEXT("DoesNotExist"), TEXT("The %Item% does not exist.")).Replace(TEXT("%Item%"), TEXT("user")));
		return;
	}
	TArray<FString>& Its = bManaged ? Whom->ManagedGroups : Whom->Groups;
	const bool bSent = Request.Has(TEXT("submit"));
	FString Rows;
	for (const FString& One : GetOwnGroups())
	{
		if (bSent)
		{
			Request.Has(*One) ? void(Its.AddUnique(One)) : void(Its.Remove(One));
		}
		PutText(TEXT("GroupName"), One);
		Put(TEXT("Checked"), Its.Contains(One) ? TEXT(" checked") : TEXT(""));
		Rows += Include(TEXT("users_groups_row"));
	}
	if (bSent)
	{
		ArenaAdmin::Save();
	}
	PutText(TEXT("NameValue"), Whom->Name);
	Put(TEXT("GroupRows"), Rows);
	Put(TEXT("Managed"), bManaged ? TEXT("Managed ") : TEXT(""));
	PutText(TEXT("Section"), (bManaged ? Words(QueryAdmins, TEXT("ModifyMUserGroup"), TEXT("Groups managed by")) : Words(QueryAdmins, TEXT("ModifyUserGroup"), TEXT("Groups of"))) + TEXT(" ") + Whom->Name);
	PutText(TEXT("PageHelp"), bManaged ? Words(QueryAdmins, TEXT("NoteMGroupAccessPage"), TEXT("The groups whose members this administrator may change.")) : Words(QueryAdmins, TEXT("NoteGroupAccessPage"), TEXT("The groups whose rights this administrator has.")));
	Show(TEXT("users_groups"));
}

void FSite::BrowseGroups()
{
	if (!Can(TEXT("Gl|Ga|Ge")))
	{
		Denied();
		return;
	}
	const FString What = Words(QueryAdmins, TEXT("Group"), TEXT("group"));
	if (const FString Name = Request.Get(TEXT("delete")); !Name.IsEmpty() && Can(TEXT("Ga")))
	{
		const ArenaAdmin::FGroup* const Its = ArenaAdmin::FindGroup(Name);
		if (!Its || !GetOwnGroups().Contains(Its->Name) || Its->IsMaster())
		{
			Status(Words(QueryAdmins, TEXT("InvalidItem"), TEXT("There is no such %Item%.")).Replace(TEXT("%Item%"), *What), false);
		}
		else
		{
			const FString Gone = Its->Name;
			ArenaAdmin::GetGroups().RemoveAll([&Gone](const ArenaAdmin::FGroup& G) { return G.Name == Gone; });
			for (ArenaAdmin::FUser& U : ArenaAdmin::GetUsers())
			{
				U.Groups.Remove(Gone);
				U.ManagedGroups.Remove(Gone);
			}
			ArenaAdmin::Save();
			Status(Words(QueryAdmins, TEXT("GroupRemoved"), TEXT("%GroupName% has been removed.")).Replace(TEXT("%GroupName%"), *Gone), true);
		}
	}
	FString Rows;
	const TArray<FString> List = GetOwnGroups();
	if (List.Num() == 0)
	{
		Rows = Row(TEXT("row_left"), Cell(TEXT("cell_left"), Encode(Words(QueryAdmins, TEXT("NoneItemText"), TEXT("There is no %Item%.")).Replace(TEXT("%Item%"), *What))));
	}
	else
	{
		FString Heads = Cell(TEXT("cell_left"), Encode(Words(QueryAdmins, TEXT("NameText"), TEXT("Name"))));
		Heads += Cell(TEXT("cell_left"), Encode(Words(QueryAdmins, TEXT("Privileges"), TEXT("Privileges"))));
		Heads += Cell(TEXT("cell_left"), Encode(Words(QueryAdmins, TEXT("SecurityLevel"), TEXT("Security Level"))));
		Rows = Row(TEXT("row_left"), Heads);
	}
	for (const FString& One : List)
	{
		const ArenaAdmin::FGroup& G = *ArenaAdmin::FindGroup(One);
		Put(TEXT("Groupname"), Can(TEXT("Ge")) ? Link(TEXT("groups_edit?edit=") + Escape(G.Name), Encode(G.Name)) : Encode(G.Name));
		PutText(TEXT("Privileges"), G.Privileges);
		Put(TEXT("Gamesec"), FString::FromInt(G.SecurityLevel));
		Put(TEXT("Delete"), Can(TEXT("Ga")) && !G.IsMaster() ? Link(TEXT("groups_browse?delete=") + Escape(G.Name), Encode(Words(ServerAdmin, TEXT("DeleteText"), TEXT("Delete")))) : FString());
		Rows += Include(TEXT("groups_row"));
	}
	Put(TEXT("BrowseList"), Rows);
	PutText(TEXT("Section"), Words(QueryAdmins, TEXT("BrowseGroupsTitle"), TEXT("Browse Available Groups")));
	PutText(TEXT("PageHelp"), Words(QueryAdmins, TEXT("NoteGroupsBrowsePage"), TEXT("The groups that you may change.")));
	Show(TEXT("groups_browse"));
}

void FSite::EditGroup(bool bNew)
{
	if (!Can(bNew ? TEXT("Ga") : TEXT("Ge")))
	{
		Denied();
		return;
	}
	const FString What = Words(QueryAdmins, TEXT("Group"), TEXT("group"));
	ArenaAdmin::FGroup* Its = bNew ? nullptr : ArenaAdmin::FindGroup(Request.Get(TEXT("edit")));
	if (!bNew && (!Its || !GetOwnGroups().Contains(Its->Name) || (Its->IsMaster() && !User.IsMaster())))
	{
		Its ? Denied() : ShowMessage(Words(QueryAdmins, TEXT("GroupNotFound"), TEXT("Group Not Found")), Words(QueryAdmins, TEXT("DoesNotExist"), TEXT("The %Item% does not exist.")).Replace(TEXT("%Item%"), *What));
		return;
	}
	const FString Name = Request.Sent(TEXT("GroupName"));
	const int32 Level = FCString::Atoi(*Request.Sent(TEXT("GameSec")));
	FString Wrong, Has = Its ? Its->Privileges : FString();
	if (Request.Has(bNew ? TEXT("addnew") : TEXT("mod")))
	{
		const bool bOther = !Its || Name != Its->Name;
		const ArenaAdmin::FGroup* const Same = ArenaAdmin::FindGroup(Name);
		Has = TakeRights(Has);
		Wrong = bOther && (!IsName(Name, 5) || (Its && Its->IsMaster())) ? Words(QueryAdmins, TEXT("InvalidCharacters"), TEXT("There are characters in the name of the %Item% that can't be used.")).Replace(TEXT("%Item%"), *What)
			: bOther && Same && Same != Its ? Words(QueryAdmins, TEXT("NameExists"), TEXT("There is already such a")) + TEXT(" ") + What
			: Level < 0 ? Words(QueryAdmins, TEXT("NegSecLevel"), TEXT("A level can't be below 0."))
			: Level > User.GetSecurityLevel() ? Words(QueryAdmins, TEXT("CannotAssignHigher"), TEXT("You can't give a higher level than your own.")) : FString();
		if (Wrong.IsEmpty())
		{
			if (bNew)
			{
				Its = &ArenaAdmin::GetGroups().AddDefaulted_GetRef();
				if (ArenaAdmin::FUser* const Own = ArenaAdmin::FindUser(User.Name))
				{
					Own->ManagedGroups.AddUnique(Name);
				}
			}
			else if (bOther)
			{
				for (ArenaAdmin::FUser& U : ArenaAdmin::GetUsers())
				{
					for (TArray<FString>* const List : { &U.Groups, &U.ManagedGroups })
					{
						if (const int32 At = List->Find(Its->Name); At >= 0)
						{
							(*List)[At] = Name;
						}
					}
				}
			}
			Its->Name = Name;
			Its->Privileges = Has;
			Its->SecurityLevel = Level;
			ArenaAdmin::Save();
			Status(TEXT("Saved."), true);
		}
		else
		{
			Status(Wrong, false);
		}
	}
	const bool bAdding = !Its;
	PutText(TEXT("NameValue"), Its ? Its->Name : Name);
	Put(TEXT("PrivTable"), Rights(Has, false));
	Put(TEXT("GameSecValue"), FString::FromInt(Its ? Its->SecurityLevel : Level));
	Put(TEXT("PostAction"), bAdding ? TEXT("groups_add") : TEXT("groups_edit"));
	Put(TEXT("SubmitName"), bAdding ? TEXT("addnew") : TEXT("mod"));
	PutText(TEXT("SubmitValue"), bAdding ? Words(QueryAdmins, TEXT("AddGroupButton"), TEXT("Add Group")) : Words(QueryAdmins, TEXT("EditGroupButton"), TEXT("Modify Group")));
	PutText(TEXT("Section"), bAdding ? Words(QueryAdmins, TEXT("AddGroupTitle"), TEXT("Add New Administration Group")) : Words(QueryAdmins, TEXT("EditGroupTitle"), TEXT("Modify an Administration Group")));
	PutText(TEXT("PageHelp"), bAdding ? Words(QueryAdmins, TEXT("NoteGroupAddPage"), TEXT("A group has rights that all of its members share.")) : Words(QueryAdmins, TEXT("NoteGroupEditPage"), TEXT("The rights of a group. Only those that you have can be changed.")));
	Show(TEXT("groups_edit"));
}
}
