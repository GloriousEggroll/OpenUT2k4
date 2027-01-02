#include "ArenaMidGameMenu.h"
#include "ArenaChat.h"
#include "OpenUT2k4.h"
#include "ArenaGameState.h"
#include "ArenaGameMode.h"
#include "ArenaAdmin.h"
#include "ArenaChatBans.h"
#include "Net/UE2ServerVoice.h"
#include "ArenaSinglePlayer.h"
#include "Net/ArenaServerBrowser.h"
#include "ArenaGUI2K4.h"
#include "ArenaGUI2K4Pages.h"
#include "ArenaPlayerController.h"
#include "ArenaPlayerState.h"
#include "ArenaCharacter.h"
#include "ArenaNodeMap.h"
#include "ArenaScriptHUD.h"
#include "ArenaUE2World.h"
#include "ArenaUserSettings.h"
#include "Net/UE2NetScriptHUD.h"
#include "Net/UE2NetPlay.h"
#include "Net/UE2Server.h"
#include "Net/UE2NetJoin.h"
#include "Net/UE2NetMapVote.h"
#include "ArenaLinkDesign.h"
#include "Net/UE2NetPlayerAgreement.h"

#include "Containers/Ticker.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/HUD.h"
#include "Misc/CommandLine.h"

using namespace ArenaGUI2K4;
using namespace ArenaGUI2K4Pages;

namespace ArenaMidGameMenuLocal
{
	struct FState
	{
		FGUI G;
		FSettingsPage Settings;
		FAutomation Automation;
		int32 Tab = 0;
		double TabChangedAt = 0.0;
		/** Admin tab (hosting for UT2004 clients): selected player / ban rows. */
		int32 AdminSel = -1;
		int32 BanSel = -1;
		/** Map voting tab (a UT2004 server's xVoting): the game type shown, the selected row, open it with the menu. */
		int32 VoteGame = -1;
		int32 VoteSel = -1;
		bool bShowVoteTab = false;
		/** Kick voting: PlayerID of the row chosen. */
		int32 KickSel = -1;
		/** The Map Voting tab's index when the menu was last drawn (INDEX_NONE: none). */
		int32 VoteTabIndex = INDEX_NONE;
		/** Onslaught's map: open the menu with it, it is there to go to another node by (UT2K4Tab_OnslaughtMap.bNodeTeleporting). */
		bool bShowMapTab = false;
		bool bTravels = false;
		/** The Link Designer: open, the node clicked first, the name in its box, and the setup of which that is. */
		bool bDesigner = false;
		const void* DesignNode = nullptr;
		FString DesignName, DesignShown;
		/** ONSPlayerReplicationInfo.bPendingMapDisplay: when its timer comes next (0: nothing to show), PlayerController.bMenuBeforeRespawn. */
		double MapDueAt = 0.0;
		bool bMapFirst = false;
		bool bWasOpen = false;
		bool bWasSettings = false;
	};
	FState& State()
	{
		static FState S;
		return S;
	}

	AArenaPlayerController* FindLocalArenaPC()
	{
		if (!GEngine)
		{
			return nullptr;
		}
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			UWorld* W = Ctx.World();
			if (W && (Ctx.WorldType == EWorldType::Game || Ctx.WorldType == EWorldType::PIE))
			{
				return Cast<AArenaPlayerController>(W->GetFirstPlayerController());
			}
		}
		return nullptr;
	}

	bool IsOnslaught(const AArenaPlayerController& PC)
	{
		const AArenaGameState* const GS = PC.GetWorld() ? PC.GetWorld()->GetGameState<AArenaGameState>() : nullptr;
		return GS && GS->ModeId == TEXT("ONS");
	}

	bool ChooseNode(const AArenaPlayerController& PC, EArenaNodeChoice Choice)
	{
		if (FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get())
		{
			return Theirs->ChooseNode(Choice);
		}
		UArenaScriptHUD* const Own = UArenaScriptHUD::Get(&PC);
		return Own && Own->ChooseNode(Choice);
	}

	/** GUI2K4.UT2K4Tab_OnslaughtMap. */
	void DrawMapTab(FGUI& G, const FRect& Panel, AHUD* HUD, UCanvas* Canvas, AArenaPlayerController& PC)
	{
		using EHint = FArenaNodeMap::EHint;
		FState& S = State();
		const TCHAR* const Page = TEXT("UT2K4Tab_OnslaughtMap");
		const auto Say = [Page](const TCHAR* Key, const TCHAR* Text) { return Loc(TEXT("GUI2K4"), Page, Key, Text); };
		// i_Background, PreDrawMap: the map is a square at its left (DrawMap draws it instead of the picture that i_Background has)
		const FRect Back = Panel.Sub(0.029188f, 0.070134f, 0.634989f, 0.747156f);
		FArenaNodeMap Map;
		Map.Radius = FMath::Min(Back.W, Back.H) * 0.5;
		Map.Centre = FVector2D(Back.X + Map.Radius, Back.Y + Back.H * 0.5);
		Map.Mouse = G.Mouse();
		const FRect Square(Back.X, Map.Centre.Y - Map.Radius, Map.Radius * 2.f, Map.Radius * 2.f);
		const uint32 MapId = FGUI::Id(TEXT("OnsMap"));
		G.CustomWidget(MapId, Square, true, FString());
		FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get();
		UArenaScriptHUD* const Own = UArenaScriptHUD::Get(&PC);
		const bool bDrawn = Theirs ? Theirs->DrawNodeMap(HUD, Canvas, Map) : Own && Own->DrawNodeMap(HUD, Canvas, Map);

		const float Left = Map.Centre.X + Map.Radius + Panel.W * 0.05f;
		const float Width = Panel.R() - Left;
		const FStyle& Style = GetStyle(TEXT("TextLabel"));
		const auto Write = [&](const FString& Text, const FRect& R, EAlign Align)
		{
			// ('|' is a line break in UT2004's menus)
			const FFontRef Font = G.StyleFont(Style, EMenuState::Blurry, EFontScale::Small);
			float Y = R.Y;
			TArray<FString> Parts;
			Text.ParseIntoArray(Parts, TEXT("|"), false);
			for (const FString& Part : Parts)
			{
				for (const FString& Line : Part.IsEmpty() ? TArray<FString>{ FString() } : G.Wrap(Font, Part, R.W))
				{
					G.StyleText(Style, EMenuState::Blurry, EFontScale::Small, Line, FRect(R.X, Y, R.W, Font.Height), Align);
					Y += Font.Height;
				}
			}
		};
		if (Map.Team == 0 || Map.Team == 1)
		{
			const FRect Sign(Map.Centre.X + Map.Radius, Map.Centre.Y - FMath::Min(Width, Back.H) * 0.5f, Width, FMath::Min(Width, Back.H));
			G.Image(Map.TeamSymbol, Sign, EImgStyle::Justified, FArenaDraw::UTColor(Map.Team == 0 ? FColor(255, 100, 100, 128) : FColor(0, 128, 255, 128)));
			if (Map.Hint == EHint::None)
			{
				Write(Say(TEXT("DefendMsg"), TEXT("Defend the %t core")).Replace(TEXT("%t"), Map.Team == 0 ? TEXT("Red") : TEXT("Blue")),
					FRect(Map.Centre.X + Map.Radius, Back.Y, Width, Panel.H * 0.044f), EAlign::Center);
			}
		}
		struct FAbout { const TCHAR* Key; const TCHAR* Text; int32 Title; FBox2f Picture; };
		const auto Cut = [](float X, float Y, float W, float H) { return FBox2f(FVector2f(X, Y), FVector2f(X + W, Y + H)); };
		const FAbout About[] = {
			{ TEXT("UnderAttackHint"), TEXT("Node is currently under attack"), 0, Cut(0, 64, 64, 64) },
			{ TEXT("SelectedHint"), TEXT("Preferred spawn location"), 1, Cut(64, 64, 64, 64) },
			{ TEXT("CoreHint"), TEXT("Main power core"), 2, Cut(65, 0, 62, 64) },
			{ TEXT("EnemyCoreHint"), TEXT("Enemy Core||Connect the nodes until you can reach this core"), INDEX_NONE, Cut(65, 0, 62, 64) },
			{ TEXT("UnclaimedHint"), TEXT("Node is currently neutral and may be taken by a team with a link to it"), 3, Cut(0, 0, 31, 32) },
			{ TEXT("LockedHint"), TEXT("Node is currently unlinked and may not be attacked by the enemy"), 4, Cut(0, 32, 31, 32) },
			{ TEXT("NodeHint"), TEXT("Node is currently vulnerable to enemy attack"), 5, Cut(32, 0, 32, 31) },
		};
		static const TCHAR* const Titles[] = { TEXT("Core (Under Attack)"), TEXT("Preferred Node"), TEXT("Core"), TEXT("Node (Unclaimed)"), TEXT("Node (Locked)"), TEXT("Node (Attackable)") };
		if (Map.Hint != EHint::None)
		{
			const FAbout& Its = About[int32(Map.Hint) - 1];
			const FRect Icon(Left, Back.Y, Panel.W * 0.043667f, Panel.H * 0.049502f);
			G.Image(TEXT("ONSInterface-TX.NewHUDicons"), Icon, EImgStyle::Justified, FLinearColor::White, &Its.Picture);
			if (Its.Title != INDEX_NONE)
			{
				G.StyleText(Style, EMenuState::Blurry, EFontScale::Medium, LocArray(TEXT("GUI2K4"), Page, TEXT("Titles"), Its.Title, Titles[Its.Title]),
					FRect(Icon.R() + G.L(8.f), Icon.Y, Width - Icon.W - G.L(8.f), Icon.H), EAlign::Left);
			}
			FString Text = Say(Its.Key, Its.Text);
			const bool bNode = Map.Hint >= EHint::Unclaimed;
			if (Map.Hint == EHint::Core || (bNode && Map.bOurs))
			{
				Text += S.bTravels ? Say(TEXT("NewTeleportHint"), TEXT("||Left-Click on this node to teleport to it")) : FString();
				Text += !bNode || !Map.bAttackable ? Say(TEXT("NewSelectedHint"), TEXT("||Right-Click on this node to select it as the preferred spawn location.")) : FString();
			}
			Write(Text, FRect(Left, Icon.B() + G.L(8.f), Width, Back.H), EAlign::Left);
		}

		// co_MenuOptions
		UArenaUserSettings* const Settings = UArenaUserSettings::Get();
		static const TCHAR* const Times[] = { TEXT("Never"), TEXT("When Body is Still"), TEXT("Immediately") };
		TArray<FString> Choices;
		for (int32 i = 0; i < 3; ++i)
		{
			Choices.Add(LocArray(TEXT("GUI2K4"), Page, TEXT("MapPreferenceStrings"), i, Times[i]));
		}
		int32 When = FMath::Clamp(Settings->ShowMapOnDeath, 0, 2);
		if (G.Combo(FGUI::Id(TEXT("OnsMapWhen")), Panel.Sub(0.032347f, 0.866668f, 0.628008f, 0.045f), Say(TEXT("MapComboBox.Caption"), TEXT("Show Map:")), When, Choices,
			TEXT("When this map opens after you have died"), 0.3f))
		{
			Settings->ShowMapOnDeath = When;
			Settings->SaveConfig();
		}

		if (ArenaLinkDesign::IsOffered(PC) && G.Button(FGUI::Id(TEXT("OnsDesigner")), Panel.Sub(0.760387f, 0.863674f, 0.187876f, 0.0474f), TEXT("SquareMenuButton"),
			Say(TEXT("LinkDesignButton.Caption"), TEXT("Link Designer")), TEXT("Change which power nodes are linked"), true, EFontScale::Small))
		{
			ArenaMidGameMenu::OpenLinkDesigner(&PC);
			return;
		}

		if (bDrawn && Map.bCanBegin && G.RightClicked(Square))
		{
			ChooseNode(PC, EArenaNodeChoice::Prefer);
		}
		else if (bDrawn && G.WasClicked(MapId, Square) && Map.bCanBegin)
		{
			const EArenaNodeChoice Choice = S.bTravels ? EArenaNodeChoice::Travel : EArenaNodeChoice::Begin;
			PC.SetPauseMenuOpen(false);
			ChooseNode(PC, Choice);
		}
	}

	/** GUI2K4.UT2K4OnslaughtPowerLinkDesigner */
	void DrawDesigner(FGUI& G, AHUD* HUD, UCanvas* Canvas, AArenaPlayerController& PC)
	{
		FState& S = State();
		const TCHAR* const Page = TEXT("UT2K4OnslaughtPowerLinkDesigner");
		const auto Say = [Page](const TCHAR* Key, const TCHAR* Text) { return Loc(TEXT("GUI2K4"), Page, Key, Text); };
		const FRect P = G.Page();
		const float H = G.ScreenH();
		const auto At = [&P, H](float X, float Y, float W, float Height) { return FRect(P.X + X * P.W, Y * H, W * P.W, Height * H); };
		const FRect Win = At(0.2f, 0.05f, 0.6f, 0.9f);
		if (!G.Image(TEXT("2K4Menus.NewControls.Display1"), Win, EImgStyle::Stretched, FLinearColor::White))
		{
			G.FallbackBox(Win, EMenuState::Blurry, false);
		}
		const ArenaLinkDesign::FPage& Its = ArenaLinkDesign::GetPage();
		if (S.DesignShown != Its.Current)
		{
			S.DesignShown = S.DesignName = Its.Current;
		}

		FArenaNodeMap Map;
		Map.bDesign = true;
		Map.Radius = Win.W * 0.3;
		Map.Centre = FVector2D(Win.X + Win.W * 0.5, Win.Y + Win.H * 0.475);
		Map.Mouse = G.Mouse();
		Map.Selected = S.DesignNode;
		const FRect Square(Map.Centre.X - Map.Radius, Map.Centre.Y - Map.Radius, Map.Radius * 2.f, Map.Radius * 2.f);
		const uint32 MapId = FGUI::Id(TEXT("LinkMap"));
		G.CustomWidget(MapId, Square, true, TEXT("Click on any PowerCore or PowerNode to select it, then click on another PowerCore or PowerNode to create a link between the two."));
		FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get();
		UArenaScriptHUD* const Own = UArenaScriptHUD::Get(&PC);
		const bool bDrawn = Theirs ? Theirs->DrawNodeMap(HUD, Canvas, Map) : Own && Own->DrawNodeMap(HUD, Canvas, Map);

		using ArenaLinkDesign::EAsk;
		G.EditBox(FGUI::Id(TEXT("LinkName")), At(0.3f, 0.094531f, 0.24f, 0.045f), Say(TEXT("SetupNameBox.Caption"), TEXT("Name")), S.DesignName,
			Say(TEXT("SetupNameBox.Hint"), TEXT("The name of this Link Setup. Type a name and click Save to create a new link setup.")), 0.35f, 32);
		int32 Which = Its.Names.IndexOfByKey(Its.Current);
		if (G.Combo(FGUI::Id(TEXT("LinkSetups")), At(0.55f, 0.094531f, 0.15f, 0.045f), FString(), Which, Its.Names, TEXT("The link setups of this map"), 0.f, Its.Names.Num() > 0)
			&& Its.Names.IsValidIndex(Which))
		{
			const FString Name = Its.Names[Which];
			ArenaLinkDesign::Ask(PC, EAsk::Use, Name);
		}
		const TCHAR* const Square4 = TEXT("SquareMenuButton");
		if (G.Button(FGUI::Id(TEXT("LinkDelete")), At(0.3f, 0.155f, 0.15f, 0.05f), Square4, Say(TEXT("DeleteSetupButton.Caption"), TEXT("Delete")),
			Say(TEXT("DeleteSetupButton.Hint"), TEXT("Delete the currently selected Link Setup.")), Its.Names.Contains(S.DesignName), EFontScale::Small))
		{
			ArenaLinkDesign::Ask(PC, EAsk::Delete, S.DesignName);
		}
		else if (G.Button(FGUI::Id(TEXT("LinkSave")), At(0.55f, 0.155f, 0.15f, 0.05f), Square4, Say(TEXT("SaveSetupButton.Caption"), TEXT("Save")),
			Say(TEXT("SaveSetupButton.Hint"), TEXT("Save the current Link Setup.")), Its.bReady && !S.DesignName.IsEmpty(), EFontScale::Small))
		{
			ArenaLinkDesign::Ask(PC, EAsk::Save, S.DesignName);
		}
		else if (G.Button(FGUI::Id(TEXT("LinkClear")), At(0.4f, 0.731979f, 0.2f, 0.05f), Square4, Say(TEXT("ClearButton.Caption"), TEXT("Clear Links")),
			Say(TEXT("ClearButton.Hint"), TEXT("Clear all links on the map.")), true, EFontScale::Small))
		{
			ArenaLinkDesign::Ask(PC, EAsk::Clear);
		}
		else if (G.Button(FGUI::Id(TEXT("LinkExport")), At(0.4f, 0.791979f, 0.2f, 0.05f), Square4, Say(TEXT("ExportButton.Caption"), TEXT("Export to UnrealEd")),
			Say(TEXT("ExportButton.Hint"), TEXT("LEVEL DESIGNERS ONLY: Export the current Link Setup to the clipboard.")), true, EFontScale::Small))
		{
			ArenaLinkDesign::CopySetup(PC);
		}
		else if (G.Button(FGUI::Id(TEXT("LinkClose")), At(0.425f, 0.861979f, 0.15f, 0.05f), Square4, Say(TEXT("CloseButton.Caption"), TEXT("Close")), FString(), true, EFontScale::Small) || G.BackPressed())
		{
			S.bDesigner = false;
		}
		else if (bDrawn && G.WasClicked(MapId, Square) && Map.Under)
		{
			if (Map.Selected && Map.Selected != Map.Under)
			{
				ArenaLinkDesign::Link(PC, Map);
			}
			S.DesignNode = Map.Selected ? nullptr : Map.Under;
			return;
		}
		S.DesignNode = Map.Selected;
	}

	/** -AutoMenuScript in a match: Pause (opens the menu), Settings (its Settings button), Tab=<n>, Resume; keys, clicks
	 *  and shots go through the GUI (ArenaGUI2K4Pages::FAutomation). Runs every frame, also while the menu is closed. */
	struct FTestTicker
	{
		FTestTicker()
		{
#if !UE_BUILD_SHIPPING
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
			{
				static const bool bScript = FString(FCommandLine::Get()).Contains(TEXT("AutoMenuScript="));
				AArenaPlayerController* PC = bScript ? FindLocalArenaPC() : nullptr;
				if (!PC || !PC->GetWorld())
				{
					return true;
				}
				FState& S = State();
				if (!S.Automation.Claim())
				{
					return true;
				}
				for (const TPair<FString, FString>& Cmd : S.Automation.Tick(S.G, PC->GetWorld()->GetRealTimeSeconds(), PC->GetWorld()))
				{
					if (Cmd.Key == TEXT("Pause"))
					{
						PC->SetPauseMenuOpen(true);
					}
					else if (Cmd.Key == TEXT("Exec")) // (a console command, + for spaces)
					{
						PC->ConsoleCommand(Cmd.Value.Replace(TEXT("+"), TEXT(" ")));
					}
					else if (Cmd.Key == TEXT("Resume"))
					{
						PC->SetPauseMenuOpen(false);
					}
					else if (Cmd.Key == TEXT("Settings"))
					{
						PC->SetPauseMenuOpen(true);
						PC->ClickPauseItem(ArenaSinglePlayer::IsCampaignMatch(PC->GetWorld()) ? 0 : 1);
					}
					else if (Cmd.Key == TEXT("PauseItem"))
					{
						PC->ClickPauseItem(FCString::Atoi(*Cmd.Value));
					}
					else if (Cmd.Key == TEXT("RestartMatch"))
					{
						if (AArenaGameMode* GM = PC->GetWorld()->GetAuthGameMode<AArenaGameMode>())
						{
							GM->RestartMatch();
						}
					}
					else if (Cmd.Key == TEXT("AdminKick") || Cmd.Key == TEXT("AdminBan"))
					{
						// hosting test hook: kick / ban a connected player by name (the admin tab's buttons)
						for (const ArenaHost::FUE2HostPlayer& HP : ArenaHost::GetUE2Players())
						{
							if (HP.Name.Equals(Cmd.Value.Replace(TEXT("_"), TEXT(" ")), ESearchCase::IgnoreCase))
							{
								ArenaHost::KickUE2Player(HP.ConnId, Cmd.Key == TEXT("AdminBan"));
							}
						}
					}
					else if (Cmd.Key == TEXT("Talk") || Cmd.Key == TEXT("TeamTalk"))
					{
						// chat test hooks (ArenaChat.h): open the typing line, type ("_" = space), press a key
						ArenaChat::OpenTyping(PC, Cmd.Key == TEXT("TeamTalk"));
					}
					else if (Cmd.Key == TEXT("ChatType"))
					{
						ArenaChat::HandleKey(EKeys::End);
						for (const TCHAR Ch : Cmd.Value.Replace(TEXT("_"), TEXT(" ")))
						{
							ArenaChat::HandleChar(Ch);
						}
					}
					else if (Cmd.Key == TEXT("ChatKey"))
					{
						ArenaChat::HandleKey(FKey(*Cmd.Value));
					}
					else if (Cmd.Key == TEXT("Tab"))
					{
						S.Tab = FCString::Atoi(*Cmd.Value);
						S.Settings.Tab = S.Tab;
						S.G.ResetInteraction();
					}
				}
				return true;
			}));
#endif
		}
	};
	static FTestTicker GTestTicker;

	/** UT2K4Tab_PlayerLoginControls player list rows: name and score, best first. */
	TArray<FListItem> PlayerRows(const AArenaGameState* GS, int32 Team)
	{
		TArray<FListItem> Rows;
		if (!GS)
		{
			return Rows;
		}
		for (AArenaPlayerState* P : GS->GetSortedPlayers())
		{
			if (!P || (Team >= 0 && P->Team != Team))
			{
				continue;
			}
			Rows.Add({ P->GetPlayerName(), FString::FromInt(FMath::RoundToInt(P->GetScore())) });
		}
		return Rows;
	}

	/** UT2K4Tab_PlayerLoginControls.PlayerListContextMenu: whom not to hear, a new buddy, and what an administrator can do */
	void PlayerMenu(FGUI& G, const TCHAR* Name, const FRect& R, const AArenaGameState* GS, int32 Team, int32 Selected, AArenaPlayerController* PC)
	{
		const AArenaPlayerState* Whom = nullptr;
		for (const AArenaPlayerState* const P : GS ? GS->GetSortedPlayers() : TArray<AArenaPlayerState*>())
		{
			if (P && (Team < 0 || P->Team == Team) && Selected-- == 0)
			{
				Whom = P;
				break;
			}
		}
		const bool bPerson = PC && Whom && Whom != PC->PlayerState && !Whom->IsABot();
		TArray<FString> Items;
		uint8 Bans = 0;
		if (bPerson)
		{
			const TCHAR* const Sec = TEXT("UT2K4Tab_PlayerLoginControls");
			static const TCHAR* const Off[] = { TEXT("Ignore text"), TEXT("Ignore speech"), TEXT("Ignore voice chat"), TEXT("Ban from voice chat") };
			static const TCHAR* const On[] = { TEXT("Unignore text"), TEXT("Unignore speech"), TEXT("Unignore voice chat"), TEXT("Unban from voice chat") };
			Bans = ArenaChatBans::Get(Whom);
			for (int32 i = 0; i < 4; ++i)
			{
				const bool bOn = (Bans >> i) & 1;
				Items.Add(LocArray(TEXT("GUI2K4"), Sec, bOn ? TEXT("ContextItems") : TEXT("DefaultItems"), i, bOn ? On[i] : Off[i]));
			}
			Items.Add(TEXT("-"));
			Items.Add(Loc(TEXT("GUI2K4"), Sec, TEXT("BuddyText"), TEXT("Add To Buddy List")));
			const AArenaPlayerState* const Own = PC->GetPlayerState<AArenaPlayerState>();
			if (Own && (Own->bNetAdmin || ArenaAdmin::IsAdmin(Own)))
			{
				Items.Add(TEXT("-"));
				Items.Add(Loc(TEXT("GUI2K4"), Sec, TEXT("KickPlayer"), TEXT("Kick ")) + TEXT("[") + Whom->GetPlayerName() + TEXT("]"));
				Items.Add(Loc(TEXT("GUI2K4"), Sec, TEXT("BanPlayer"), TEXT("Ban ")) + TEXT("[") + Whom->GetPlayerName() + TEXT("]"));
			}
		}
		const int32 Chosen = G.ContextMenu(FGUI::Id(Name), R, Items);
		if (!Items.IsValidIndex(Chosen))
		{
			return;
		}
		if (Chosen < 4)
		{
			ArenaChatBans::Set(Whom, uint8(1 << Chosen), !((Bans >> Chosen) & 1));
			FUE2ServerVoice* const Voice = FUE2ServerVoice::Get();
			AArenaPlayerState* const Host = PC->GetPlayerState<AArenaPlayerState>();
			if (const AArenaPlayerState* const Other = Cast<AArenaPlayerState>(Whom); Voice && Host && Other)
			{
				Voice->Restricted(*Host, *Other, ArenaChatBans::Get(Whom)); // (on our own server)
			}
		}
		else if (Chosen == 5)
		{
			UArenaUserSettings* const U = UArenaUserSettings::Get();
			const FString Buddy = ArenaServerBrowser::StripColours(Whom->GetPlayerName()).TrimStartAndEnd();
			if (U && !U->Buddies.Contains(Buddy))
			{
				U->Buddies.Add(Buddy);
				U->Save();
			}
		}
		else
		{
			PC->RunAdmin(TEXT("Admin"), FString::Printf(TEXT("%s %d"), Chosen == 7 ? TEXT("kick") : TEXT("kickban"), Whom->GetPlayerId()));
		}
	}
}

namespace ArenaMidGameMenuLocal
{
	/**
	 * The Map Voting tab (xVoting's MapVotingPage): the game types the server offers, the maps of the chosen one with
	 * their votes and play counts, and the vote button (double click / Enter votes too). The server tallies the votes
	 * and counts down (VoteTimeLimit); without votes it picks a map itself when the time is up.
	 */
	void DrawMapVoteTab(FGUI& G, const FRect& Panel, const FUE2MapVoteView& MV)
	{
		FState& S = State();
		const TArray<FUE2MapVoteView::FGameConfig>& Games = MV.GetGameConfigs();
		const TArray<FUE2MapVoteView::FMap>& Maps = MV.GetMaps();
		if (!Games.IsValidIndex(S.VoteGame))
		{
			S.VoteGame = Games.IsValidIndex(MV.GetCurrentGameConfig()) ? MV.GetCurrentGameConfig() : 0;
		}

		// status line: the count down, our vote, or the lists still arriving (one item per server tick)
		FString Status;
		if (Maps.Num() < MV.GetMapCount() || Games.Num() == 0)
		{
			Status = FString::Printf(TEXT("Receiving the map list (%d of %d maps)..."), Maps.Num(), MV.GetMapCount());
		}
		else if (Maps.IsValidIndex(MV.GetMyMap()) && Games.IsValidIndex(MV.GetMyGame()))
		{
			Status = FString::Printf(TEXT("You voted for %s (%s)"), *Maps[MV.GetMyMap()].Name, *Games[MV.GetMyGame()].GameName);
		}
		else
		{
			Status = TEXT("Choose the next map: double click a map or select it and press Vote");
		}
		if (MV.GetSecondsLeft() >= 0)
		{
			G.Label(Panel.Sub(0.037154f, 0.9f, 0.919753f, 0.05f), FString::Printf(TEXT("Voting ends in %d s"), MV.GetSecondsLeft()), TEXT("TextLabel"), EAlign::Center, EFontScale::Small);
		}
		G.Label(Panel.Sub(0.037154f, 0.01f, 0.919753f, 0.05f), Status, TEXT("TextLabel"), EAlign::Center, EFontScale::Small);

		if (MV.Mode > 0 && MV.Mode < 8)
		{
			static const TCHAR* const Modes[] = { TEXT("Majority Mode"), TEXT("Majority & Elimination Mode"), TEXT("Score Mode"), TEXT("Score & Elimination Mode"), TEXT("Majority & Accumulation Mode"),
				TEXT("Majority & Accumulation & Elimination Mode"), TEXT("Score & Accumulation Mode"), TEXT("Score & Accumulation & Elimination Mode") };
			G.Label(Panel.Sub(0.037154f, 0.845f, 0.919753f, 0.05f), LocArray(TEXT("xVoting"), TEXT("MapVotingPage"), TEXT("lmsgMode"), MV.Mode, Modes[MV.Mode]), TEXT("TextLabel"), EAlign::Center, EFontScale::Small);
		}

		FRect MapsArea = Panel.Sub(0.037154f, 0.07f, 0.919753f, 0.66f);
		if (Games.Num() > 1)
		{
			// MapVotingPage co_GameType: one row per game type
			const FRect GamesR = G.Section(Panel.Sub(0.037154f, 0.07f, 0.28f, 0.66f), TEXT("Game Type"), true);
			TArray<FListItem> Rows;
			for (const FUE2MapVoteView::FGameConfig& Game : Games)
			{
				Rows.Add({ Game.GameName.IsEmpty() ? Game.GameClass : Game.GameName, FString() });
			}
			bool bAct = false;
			if (G.List(FGUI::Id(TEXT("VoteGames")), GamesR, Rows, S.VoteGame, bAct, TEXT("The game type of the next match"), TEXT("UT2SmallHeaderFont")))
			{
				S.VoteSel = -1;
			}
			MapsArea = Panel.Sub(0.33f, 0.07f, 0.626907f, 0.66f);
		}

		// the maps of the game type (its map name prefix), with the votes for them in that game type
		const FString Prefix = Games.IsValidIndex(S.VoteGame) ? Games[S.VoteGame].Prefix : FString();
		// by name, like MapVotingPage's list
		TArray<int32> Order;
		for (int32 i = 0; i < Maps.Num(); ++i)
		{
			Order.Add(i);
		}
		Order.Sort([&Maps](int32 A, int32 B) { return Maps[A].Name < Maps[B].Name; });
		TArray<int32> RowMap;
		TArray<FListItem> Rows;
		for (const int32 i : Order)
		{
			const FUE2MapVoteView::FMap& M = Maps[i];
			if (!M.bEnabled || (!Prefix.IsEmpty() && !M.Name.StartsWith(Prefix, ESearchCase::IgnoreCase)))
			{
				continue;
			}
			int32 Votes = 0;
			for (const FUE2MapVoteView::FVote& V : MV.GetVotes())
			{
				if (V.MapIndex == i && V.GameConfigIndex == S.VoteGame)
				{
					Votes += V.VoteCount;
				}
			}
			FListItem Row;
			Row.Cells = { M.Name, Votes > 0 ? FString::FromInt(Votes) : FString(), FString::FromInt(M.PlayCount) };
			Rows.Add(Row);
			RowMap.Add(i);
		}
		const FRect MapsR = G.Section(MapsArea, TEXT("Maps  (votes, times played)"), true);
		static const TArray<FListColumn> Columns = { { 0.70f, EAlign::Left }, { 0.15f, EAlign::Center }, { 0.15f, EAlign::Center } };
		bool bVote = false;
		G.List(FGUI::Id(TEXT("VoteMaps")), MapsR, Rows, S.VoteSel, bVote, TEXT("Double click a map to vote for it"), TEXT("UT2SmallHeaderFont"), false, &Columns);
		const bool bHasSel = RowMap.IsValidIndex(S.VoteSel);
		if (G.Button(FGUI::Id(TEXT("VoteSubmit")), Panel.Sub(0.375f, 0.765f, 0.25f, 0.06f), TEXT("SquareMenuButton"), TEXT("Vote"),
			TEXT("Vote for the selected map"), bHasSel))
		{
			bVote = true;
		}
		if (bVote && bHasSel)
		{
			ArenaNet::SendMapVote(RowMap[S.VoteSel], S.VoteGame);
		}
	}

	/** The Kick Voting tab (xVoting's KickVotingPage): everybody but bots and administrators, and how many want them gone. */
	void DrawKickVoteTab(FGUI& G, const FRect& Panel, const FUE2MapVoteView& MV, const AArenaGameState* GS)
	{
		FState& S = State();
		TArray<FListItem> Rows;
		TArray<int32> Ids;
		int32 Sel = -1;
		for (const APlayerState* const PS : GS ? ObjectPtrDecay(GS->PlayerArray) : TArray<APlayerState*>())
		{
			const AArenaPlayerState* const Its = Cast<AArenaPlayerState>(PS);
			if (!Its || Its->IsABot() || Its->bNetAdmin || ArenaAdmin::IsAdmin(Its) || Its->GetPlayerName() == TEXT("WebAdmin") || Its->GetPlayerName() == TEXT("DemoRecSpectator"))
			{
				continue;
			}
			static const TCHAR* const Colours[] = { TEXT("Red"), TEXT("Blue"), TEXT("Green"), TEXT("Gold") };
			FListItem Row;
			Row.Cells = { Its->GetPlayerName(), GS->IsTeamGame() && Its->Team >= 0 && Its->Team < 4 ? LocArray(TEXT("Engine"), TEXT("TeamInfo"), TEXT("ColorNames"), Its->Team, Colours[Its->Team]) : FString(),
				FString::FromInt(Its->GetPlayerId()), FString::FromInt(MV.GetKickVotes(Its->GetPlayerId())) };
			Sel = Its->GetPlayerId() == S.KickSel ? Rows.Num() : Sel;
			Rows.Add(Row);
			Ids.Add(Its->GetPlayerId());
		}
		const FRect R = G.Section(Panel.Sub(0.037154f, 0.07f, 0.919753f, 0.66f), TEXT("Players  (team, number, votes against them)"), true);
		static const TArray<FListColumn> Columns = { { 0.55f, EAlign::Left }, { 0.15f, EAlign::Center }, { 0.15f, EAlign::Center }, { 0.15f, EAlign::Center } };
		bool bVote = false;
		G.List(FGUI::Id(TEXT("KickPlayers")), R, Rows, Sel, bVote, TEXT("Double click a player to vote for their removal"), TEXT("UT2SmallHeaderFont"), false, &Columns);
		S.KickSel = Ids.IsValidIndex(Sel) ? Ids[Sel] : -1;
		bVote |= G.Button(FGUI::Id(TEXT("KickSubmit")), Panel.Sub(0.375f, 0.765f, 0.25f, 0.06f), TEXT("SquareMenuButton"), Loc(TEXT("xVoting"), TEXT("KickVotingPage"), TEXT("KickButton.Caption"), TEXT("Kick")),
			TEXT("Vote to have the selected player removed"), S.KickSel >= 0);
		if (bVote && S.KickSel >= 0)
		{
			ArenaNet::SendKickVote(S.KickSel);
		}
	}
}

using namespace ArenaMidGameMenuLocal;

namespace ArenaMidGameMenuLocal
{
	/**
	 * A UT2004 server's player agreement (Net/UE2NetPlayerAgreement.h), as DruidsPlayerAgreement's PlayerAgreementPage
	 * lays it out over the whole page: the text in "Player Agreement", "I agree!" (usable once its count down ran out)
	 * and "I do not agree." under it. It cannot be closed without an answer (InternalOnCanClose).
	 */
	void DrawPlayerAgreement(FGUI& G, const FUE2NetPlayerAgreement& Agreement)
	{
		G.PageBackground();
		const FRect Page = G.Page().Inset(0.f, G.L(16.f), 0.f, G.L(16.f));
		const FRect TextR = G.Section(Page.Sub(0.035693f, 0.030325f, 0.922427f, 0.694637f), TEXT("Player Agreement"), true);
		const FRect ButtonsR = G.Section(Page.Sub(0.035693f, 0.728274f, 0.922427f, 0.208224f), TEXT("Choose your destiny"), true);
		G.ScrollText(FGUI::Id(TEXT("AgreementText")), TextR.Inset(G.L(12.f), G.L(8.f), G.L(12.f), G.L(8.f)), FString::Join(Agreement.GetLines(), TEXT("\n")));
		const int32 Wait = Agreement.GetSecondsUntilYes();
		const FString Yes = Wait == 0 ? FString(TEXT("I agree!")) : Wait > 0 ? FString::Printf(TEXT("I agree! (Enabled in %d)"), Wait) : FString(TEXT("I agree!"));
		const float BtnH = FMath::Max(ButtonsR.H * 0.3f, G.L(28.f));
		const float BtnY = ButtonsR.Y + (ButtonsR.H - BtnH) * 0.5f;
		if (G.Button(FGUI::Id(TEXT("AgreementYes")), FRect(ButtonsR.X + ButtonsR.W * 0.45f, BtnY, ButtonsR.W * 0.25f, BtnH), TEXT("SquareMenuButton"), Yes,
			TEXT("Accept the agreement and play"), Wait == 0, EFontScale::Small))
		{
			ArenaNet::AnswerPlayerAgreement(true);
		}
		if (G.Button(FGUI::Id(TEXT("AgreementNo")), FRect(ButtonsR.X + ButtonsR.W * 0.72f, BtnY, ButtonsR.W * 0.25f, BtnH), TEXT("SquareMenuButton"),
			TEXT("I do not agree."), TEXT("Decline: the server will remove you"), true, EFontScale::Small))
		{
			ArenaNet::AnswerPlayerAgreement(false);
		}
	}
}

void ArenaMidGameMenu::DrawPauseMenu(AHUD* HUD, UCanvas* Canvas, AArenaPlayerController* PC, bool bForceSettings)
{
	if (!HUD || !Canvas)
	{
		return;
	}
	FState& S = State();
	FGUI& G = S.G;
	const bool bSettings = bForceSettings || (PC && PC->IsPauseSettingsOpen());
	const bool bOpen = PC && PC->IsPauseMenuOpen();
	G.Begin(Canvas, PC, bOpen);
	if (bOpen && !S.bWasOpen)
	{
		// a new menu: focus the first control again
		G.ResetInteraction();
		G.SetFocus(FGUI::Id(TEXT("MidBtn"), 0)); // Resume
		S.Tab = 0;
		S.MapDueAt = 0.0;
		S.bMapFirst = false;
		// UT2K4OnslaughtLoginMenu.HandleParameters: who waits or is dead sees the map
		S.bShowMapTab |= IsOnslaught(*PC) && PC->IsPawnDead();
	}
	S.bTravels &= bOpen;
	if (bSettings != S.bWasSettings)
	{
		G.ResetInteraction();
		G.SetFocus(0);
	}
	S.bWasOpen = bOpen;
	S.bWasSettings = bSettings;

	if (bSettings)
	{
		if (S.Settings.Draw(G) && PC && PC->IsPauseSettingsOpen())
		{
			// the controller's settings sub page: its last row is Back
			PC->ClickPauseSetting(AArenaPlayerController::GetPauseSettingsRows().Num() - 1, +1);
		}
		G.End();
		return;
	}

	if (const FUE2NetPlayerAgreement* Agreement = ArenaNet::GetPlayerAgreement())
	{
		DrawPlayerAgreement(G, *Agreement);
		G.End();
		return;
	}

	if (S.bDesigner && PC)
	{
		DrawDesigner(G, HUD, Canvas, *PC);
		G.End();
		return;
	}

	const AArenaGameState* GS = HUD->GetWorld() ? HUD->GetWorld()->GetGameState<AArenaGameState>() : nullptr;
	const FRect P = G.Page();
	const float H = G.ScreenH();
	// UT2K4PlayerLoginMenu (FloatingWindow): WinLeft 0.110313, WinTop 0.057916, 0.779688 x 0.847083;
	// FloatingFrameBackground NewControls.Display1 (stretched) at WinTop 0.02, WinHeight 0.98 of the window
	const FRect Win(P.X + 0.110313f * P.W, 0.057916f * H, 0.779688f * P.W, 0.847083f * H);
	const FRect Frame = Win.Sub(0.f, 0.02f, 1.f, 0.98f);
	if (!G.Image(TEXT("2K4Menus.NewControls.Display1"), Frame, EImgStyle::Stretched, FLinearColor::White))
	{
		G.FallbackBox(Frame, EMenuState::Blurry, false);
	}
	// TitleBar (GUIHeader, WinHeight 0.04375 of the window) with the close box (STY2CloseButton) at its right end
	const FRect Title = Win.Sub(0.f, 0.f, 1.f, 0.04375f);
	const FStyle& HS = GetStyle(TEXT("Header"));
	if (!G.StyleImage(HS, EMenuState::Blurry, Title))
	{
		G.FallbackBox(Title, EMenuState::Focused, true);
	}
	FString Caption = GS ? GS->GetGameTypeName() : FString();
	if (GS && !GS->LayoutName.IsEmpty())
	{
		Caption = GS->LayoutName + TEXT("  -  ") + Caption;
	}
	G.StyleText(HS, EMenuState::Blurry, EFontScale::Small, Caption, Title, EAlign::Center);
	const float CloseSize = Title.H * 0.9f;
	if (G.Button(FGUI::Id(TEXT("MidClose")), FRect(Title.R() - CloseSize - G.L(4.f), Title.Y + (Title.H - CloseSize) * 0.5f, CloseSize, CloseSize),
		TEXT("CloseButton"), FString(), TEXT("Back to the match"), true, EFontScale::Small, ESound::Click, false))
	{
		if (PC) PC->SetPauseMenuOpen(false);
		G.End();
		return;
	}

	// LoginMenuTC: GUITabControl at (0.0125, 0.060215), 0.974999 x 0.044644 of the window, bFillSpace
	const FString GameTab = Loc(TEXT("GUI2K4"), TEXT("UT2K4PlayerLoginMenu"), TEXT("Panels"), FString());
	TArray<FString> Tabs = { LocArray(TEXT("GUI2K4"), TEXT("UT2K4PlayerLoginMenu"), TEXT("Panels"), 0, TEXT("Game")),
		Loc(TEXT("GUI2K4"), TEXT("UT2K4PlayerLoginMenu"), TEXT("SPRulesPanel.Caption"), TEXT("Rules")) };
	// the Panels value is an array of structs: take the Caption of the first one
	{
		FString Raw = Tabs[0];
		int32 At = Raw.Find(TEXT("Caption=\""));
		if (At != INDEX_NONE)
		{
			Raw = Raw.Mid(At + 9);
			int32 End = INDEX_NONE;
			Raw.FindChar(TEXT('"'), End);
			Tabs[0] = End > 0 ? Raw.Left(End) : FString(TEXT("Game"));
		}
	}
	(void)GameTab;
	TArray<FString> Hints = { TEXT("Match controls"), TEXT("The rules of this match") };
	// hosting (Net/UE2Server.h): UT2004's in-game admin, a player list with kick / ban
	int32 AdminTab = INDEX_NONE;
	if (ArenaHost::IsUE2Hosting())
	{
		AdminTab = Tabs.Add(TEXT("Admin"));
		Hints.Add(TEXT("Players on your server: kick or ban"));
	}
	// a UT2004 server's map voting (Net/UE2NetMapVote.h): UT2K4Tab_PlayerLoginControls' Map Voting button opens MapVotingPage
	const FUE2MapVoteView* MapVote = ArenaNet::GetMapVote();
	const FString MapVotingCaption = Loc(TEXT("GUI2K4"), TEXT("UT2K4Tab_PlayerLoginControls"), TEXT("MapVotingButton.Caption"), TEXT("Map Voting"));
	int32 VoteTab = INDEX_NONE;
	if (MapVote)
	{
		VoteTab = Tabs.Add(MapVotingCaption);
		Hints.Add(TEXT("Vote for the next map"));
	}
	const FUE2MapVoteView* const KickVote = ArenaNet::GetKickVote();
	const int32 KickTab = KickVote ? Tabs.Add(Loc(TEXT("GUI2K4"), TEXT("UT2K4Tab_PlayerLoginControls"), TEXT("KickVotingButton.Caption"), TEXT("Kick Voting"))) : INDEX_NONE;
	if (KickVote)
	{
		Hints.Add(TEXT("Vote to have a player removed"));
	}
	// (UT2K4OnslaughtLoginMenu puts it before the others; here it follows them, so that the first tab stays the match's)
	const bool bOnslaught = PC && IsOnslaught(*PC);
	const int32 MapTab = bOnslaught ? Tabs.Add(Loc(TEXT("GUI2K4"), TEXT("UT2K4OnslaughtLoginMenu"), TEXT("OnslaughtMapPanel.Caption"), TEXT("Map"))) : INDEX_NONE;
	if (bOnslaught)
	{
		Hints.Add(TEXT("Map of the area"));
	}
	if (S.bShowMapTab)
	{
		S.Tab = MapTab != INDEX_NONE ? MapTab : S.Tab;
		S.bShowMapTab = false;
	}
	S.VoteTabIndex = VoteTab;
	if (S.bShowVoteTab)
	{
		S.bShowVoteTab = false;
		if (VoteTab != INDEX_NONE)
		{
			S.Tab = VoteTab;
			S.VoteSel = -1;
		}
	}
	if (S.Tab >= Tabs.Num())
	{
		S.Tab = 0;
	}
	const FRect TabsR = Win.Sub(0.0125f, 0.060215f, 0.974999f, 0.044644f);
	if (G.Tabs(FGUI::Id(TEXT("MidTabs")), TabsR, Tabs, Hints, S.Tab))
	{
		S.TabChangedAt = G.Time();
	}
	const FRect Panel(Win.X + Win.W * 0.0125f, TabsR.B() + G.L(4.f), Win.W * 0.975f, Win.B() - TabsR.B() - G.L(16.f));

	if (S.Tab == 0)
	{
		const TCHAR* Sec = TEXT("UT2K4Tab_PlayerLoginControls");
		if (GS && GS->IsTeamGame())
		{
			// SBRed (0.0166, 0.083066, 0.470135 x 0.644078), SBBlue (0.512464, 0.083066, 0.46885 x 0.644078), AltSectionBackground
			const FRect Red = G.Section(Panel.Sub(0.0166f, 0.083066f, 0.470135f, 0.644078f), Loc(TEXT("GUI2K4"), Sec, TEXT("SBRed.Caption"), TEXT("Red")), true);
			const FRect Blue = G.Section(Panel.Sub(0.512464f, 0.083066f, 0.46885f, 0.644078f), Loc(TEXT("GUI2K4"), Sec, TEXT("SBBlue.Caption"), TEXT("Blue")), true);
			// team colour tint over the sections (JoinRedButton / JoinBlueButton images: (255,100,100,90) / (0,128,255,90))
			G.Draw().Rect(Red.X, Red.Y, Red.W, Red.H, FArenaDraw::UTColor(FColor(255, 100, 100, 40)));
			G.Draw().Rect(Blue.X, Blue.Y, Blue.W, Blue.H, FArenaDraw::UTColor(FColor(0, 128, 255, 40)));
			static int32 SelR = -1, SelB = -1;
			bool bAct = false;
			G.List(FGUI::Id(TEXT("MidRed")), Red, PlayerRows(GS, 0), SelR, bAct, FString(), TEXT("UT2SmallHeaderFont"));
			G.List(FGUI::Id(TEXT("MidBlue")), Blue, PlayerRows(GS, 1), SelB, bAct, FString(), TEXT("UT2SmallHeaderFont"));
			PlayerMenu(G, TEXT("MidRedMenu"), Red, GS, 0, SelR, PC);
			PlayerMenu(G, TEXT("MidBlueMenu"), Blue, GS, 1, SelB, PC);
		}
		else
		{
			// SBFFA "Players" (0.037154, 0.024639, 0.919753 x 0.701886)
			const FRect All = G.Section(Panel.Sub(0.037154f, 0.024639f, 0.919753f, 0.701886f), Loc(TEXT("GUI2K4"), Sec, TEXT("SBFFA.Caption"), TEXT("Players")), true);
			static int32 Sel = -1;
			bool bAct = false;
			const FRect ListR = All.Inset(All.W * 0.2f, 0.f, All.W * 0.2f, 0.f);
			G.List(FGUI::Id(TEXT("MidAll")), ListR, PlayerRows(GS, -1), Sel, bAct, FString(), TEXT("UT2SmallHeaderFont"));
			PlayerMenu(G, TEXT("MidAllMenu"), ListR, GS, -1, Sel, PC);
		}
		// buttons on the UT2K4Tab_PlayerLoginControls grid (X 0.025 / 0.375 / 0.725, Y 0.675 / 0.75, 0.2 x 0.05)
		struct FBtn { int32 Item; const TCHAR* LocKey; const TCHAR* Fallback; const TCHAR* Hint; float X, Y; };
		const bool bCampaign = ArenaSinglePlayer::IsCampaignMatch(HUD->GetWorld());
		// on a UT2004 server there is no match of ours to restart: the middle button is Map Voting when the server runs it
		const bool bOnServer = HUD->GetWorld() && HUD->GetWorld()->URL.HasOption(TEXT("UE2Net"));
		if (bOnServer && VoteTab != INDEX_NONE
			&& G.Button(FGUI::Id(TEXT("MidVoteBtn")), Panel.Sub(0.375f, 0.765f, 0.25f, 0.06f), TEXT("SquareMenuButton"), MapVotingCaption, TEXT("Vote for the next map")))
		{
			S.Tab = VoteTab;
			S.VoteSel = -1;
		}
		// (UT2K4Tab_PlayerLoginControls' Spectate / Join: from playing to watching and back)
		AArenaPlayerController* const Own = bOnServer || bCampaign ? nullptr : PC;
		AArenaGameMode* const Mode = Own && Own->GetWorld() ? Own->GetWorld()->GetAuthGameMode<AArenaGameMode>() : nullptr;
		if (Mode)
		{
			const bool bWatches = Own->OnlyWatches();
			const FString Text = bWatches ? Loc(TEXT("GUI2K4"), Sec, TEXT("JoinGameButtonText"), TEXT("Join")) : Loc(TEXT("GUI2K4"), Sec, TEXT("SpectateButtonText"), TEXT("Spectate"));
			if (G.Button(FGUI::Id(TEXT("MidSpectateBtn")), Panel.Sub(0.375f, 0.855f, 0.25f, 0.06f), TEXT("SquareMenuButton"), Text,
				bWatches ? TEXT("Play in this match") : TEXT("Watch the others play")))
			{
				Own->SetPauseMenuOpen(false);
				Mode->SetWatching(*Own, !bWatches);
			}
		}
		if (FUE2NetPlay* const Play = bOnServer && !bCampaign ? FUE2NetPlay::Get() : nullptr; Play)
		{
			const bool bWatches = Play->IsWatching();
			const FString Text = bWatches ? Loc(TEXT("GUI2K4"), Sec, TEXT("JoinGameButtonText"), TEXT("Join")) : Loc(TEXT("GUI2K4"), Sec, TEXT("SpectateButtonText"), TEXT("Spectate"));
			if (G.Button(FGUI::Id(TEXT("MidSpectateBtn")), Panel.Sub(0.375f, 0.855f, 0.25f, 0.06f), TEXT("SquareMenuButton"), Text,
				bWatches ? TEXT("Play in this match") : TEXT("Watch the others play")) && PC)
			{
				Play->SwitchSpectating();
				PC->SetPauseMenuOpen(false);
			}
		}
		const FBtn Btns[] = {
			{ 0, nullptr, TEXT("Resume"), TEXT("Back to the match"), 0.025f, 0.765f },
			{ 2, nullptr, TEXT("Restart Match"), TEXT("Start this match again from the beginning"), 0.375f, 0.765f },
			{ 3, TEXT("LeaveMPButtonText"), TEXT("Leave Match"), TEXT("Leave the match and return to the main menu"), 0.725f, 0.765f },
			{ 1, TEXT("SettingsButton.Caption"), TEXT("Settings"), TEXT("Change your settings"), 0.025f, 0.855f },
			{ 4, TEXT("QuitGameButton.Caption"), TEXT("Exit Game"), TEXT("Close the game"), 0.725f, 0.855f },
		};
		const FBtn CampaignBtns[] = {
			{ 0, TEXT("SettingsButton.Caption"), TEXT("Settings"), TEXT("Change your settings"), 0.075f, 0.765f },
			{ 1, TEXT("LeaveSPButtonText"), TEXT("Forfeit"), TEXT("Leave this match and return to the tournament"), 0.375f, 0.765f },
			{ 2, TEXT("QuitGameButton.Caption"), TEXT("Exit Game"), TEXT("Close the game"), 0.675f, 0.765f },
		};
		const TConstArrayView<FBtn> MatchButtons = bCampaign ? MakeArrayView(CampaignBtns) : MakeArrayView(Btns);
		for (const FBtn& B : MatchButtons)
		{
			if (bOnServer && !bCampaign && B.Item == 2)
			{
				continue;
			}
			const FString Cap = B.LocKey ? Loc(TEXT("GUI2K4"), Sec, B.LocKey, B.Fallback) : FString(B.Fallback);
			if (G.Button(FGUI::Id(TEXT("MidBtn"), B.Item), Panel.Sub(B.X, B.Y, 0.25f, 0.06f), TEXT("SquareMenuButton"), Cap, B.Hint) && PC)
			{
				PC->ClickPauseItem(B.Item);
			}
		}
	}
	else if (S.Tab == MapTab && PC)
	{
		DrawMapTab(G, Panel, HUD, Canvas, *PC);
	}
	else if (S.Tab == VoteTab && MapVote)
	{
		DrawMapVoteTab(G, Panel, *MapVote);
	}
	else if (S.Tab == KickTab && KickVote)
	{
		DrawKickVoteTab(G, Panel, *KickVote, GS);
	}
	else if (S.Tab == AdminTab)
	{
		// the host's admin page (UT2K4Tab_AdminPlayerList): remote players with kick / ban, and the ban list
		const TArray<ArenaHost::FUE2HostPlayer> Players = ArenaHost::GetUE2Players();
		const FRect PlayersR = G.Section(Panel.Sub(0.037154f, 0.024639f, 0.919753f, 0.46f), TEXT("Players on your server"), true);
		TArray<FListItem> Rows;
		for (const ArenaHost::FUE2HostPlayer& HP : Players)
		{
			Rows.Add({ HP.Name + (HP.bSpectator ? TEXT(" (spectator)") : TEXT("")), FString::Printf(TEXT("%d ms   id %s"), HP.PingMs, *HP.IdShort) });
		}
		bool bAct = false;
		G.List(FGUI::Id(TEXT("AdminPlayers")), PlayersR.Inset(PlayersR.W * 0.05f, G.L(8.f), PlayersR.W * 0.05f, 0.f), Rows, S.AdminSel, bAct, FString(), TEXT("UT2SmallHeaderFont"));
		const bool bPlayer = Players.IsValidIndex(S.AdminSel);
		if (G.Button(FGUI::Id(TEXT("AdminKick")), Panel.Sub(0.2f, 0.5f, 0.25f, 0.06f), TEXT("SquareMenuButton"), TEXT("Kick"), TEXT("Remove the selected player from the match")) && bPlayer)
		{
			ArenaHost::KickUE2Player(Players[S.AdminSel].ConnId, false);
			S.AdminSel = -1;
		}
		if (G.Button(FGUI::Id(TEXT("AdminBan")), Panel.Sub(0.55f, 0.5f, 0.25f, 0.06f), TEXT("SquareMenuButton"), TEXT("Ban"), TEXT("Remove the selected player and keep them out (by player id)")) && bPlayer)
		{
			ArenaHost::KickUE2Player(Players[S.AdminSel].ConnId, true);
			S.AdminSel = -1;
		}
		const TArray<FString> Bans = ArenaHost::GetUE2BanList();
		const FRect BansR = G.Section(Panel.Sub(0.037154f, 0.58f, 0.919753f, 0.28f), TEXT("Banned players"), true);
		TArray<FListItem> BanRows;
		for (const FString& B : Bans)
		{
			BanRows.Add({ B, FString() });
		}
		bool bBanAct = false;
		G.List(FGUI::Id(TEXT("AdminBans")), BansR.Inset(BansR.W * 0.05f, G.L(8.f), BansR.W * 0.05f, 0.f), BanRows, S.BanSel, bBanAct, FString(), TEXT("UT2SmallHeaderFont"));
		if (G.Button(FGUI::Id(TEXT("AdminUnban")), Panel.Sub(0.375f, 0.88f, 0.25f, 0.06f), TEXT("SquareMenuButton"), TEXT("Unban"), TEXT("Lift the selected ban")) && Bans.IsValidIndex(S.BanSel))
		{
			ArenaHost::UnbanUE2(S.BanSel);
			S.BanSel = -1;
		}
	}
	else
	{
		// rules of the match (UT2K4Tab_ServerInfo "Rules")
		const FRect C = G.Section(Panel.Sub(0.037154f, 0.024639f, 0.919753f, 0.9f), Loc(TEXT("GUI2K4"), TEXT("UT2K4Tab_ServerInfo"), TEXT("ServerInfoLabel.Caption"), TEXT("Rules")), true);
		TArray<FListItem> Rows;
		if (GS)
		{
			Rows.Add({ TEXT("Game Type"), GS->GetGameTypeName() });
			Rows.Add({ TEXT("Map"), GS->LayoutName });
			Rows.Add({ TEXT("Goal"), GS->GoalScore > 0 ? FString::FromInt(GS->GoalScore) : FString(TEXT("None")) });
			Rows.Add({ TEXT("Time Limit"), GS->TimeLimit > 0 ? FString::Printf(TEXT("%d min"), FMath::Max(1, GS->TimeLimit / 60)) : FString(TEXT("None")) });
			Rows.Add({ TEXT("Instagib"), GS->bInstagib ? TEXT("On") : TEXT("Off") });
			Rows.Add({ TEXT("Translocator"), GS->bAllowTrans ? TEXT("On") : TEXT("Off") });
			Rows.Add({ TEXT("Players"), FString::FromInt(GS->PlayerArray.Num()) });
		}
		int32 Sel = -1;
		bool bAct = false;
		G.List(FGUI::Id(TEXT("MidRules")), C.Inset(C.W * 0.1f, G.L(8.f), C.W * 0.1f, 0.f), Rows, Sel, bAct, FString(), TEXT("UT2SmallHeaderFont"));
	}
	if (G.BackPressed() && PC)
	{
		PC->SetPauseMenuOpen(false);
	}
	G.End();
}

void ArenaMidGameMenu::DrawEndOfMatch(AHUD* HUD, UCanvas* Canvas, const AArenaGameState* GS)
{
	if (!HUD || !Canvas || !GS)
	{
		return;
	}
	// UT2004 ends a match with the winner announced in the HUD's large message font (gold, or the winning team's
	// colour) over the scoreboard; no window. Drawn with a separate draw-only GUI pass.
	static FGUI G;
	G.Begin(Canvas, HUD->GetOwningPlayerController(), false);
	const float W = G.ScreenW(), H = G.ScreenH();
	FColor Color(255, 255, 0);
	if (GS->IsTeamGame() && GS->WinningTeam == 0) Color = FColor(255, 64, 64);
	if (GS->IsTeamGame() && GS->WinningTeam == 1) Color = FColor(64, 160, 255);
	const FString Winner = GS->WinnerText.IsEmpty() ? FString(TEXT("Match over")) : GS->WinnerText;
	const FFontRef Big = G.Font(TEXT("HudLargeFont"));
	// under the scoreboard rows, just above the HUD's own "you won / lost" line at the bottom
	G.Text(Big, Winner, W * 0.5f, H * 0.87f - Big.Height, FArenaDraw::UTColor(Color), EAlign::Center, true);
	G.End();
}

AArenaPlayerController* ArenaMidGameMenu::GetPlayer()
{
	return FindLocalArenaPC();
}

void ArenaMidGameMenu::OpenMap(AArenaPlayerController* PC, bool bTravels)
{
	if (PC)
	{
		State().bShowMapTab = true;
		PC->SetPauseMenuOpen(true);
		State().bTravels = bTravels;
	}
}

void ArenaMidGameMenu::ShowMapSoon()
{
	if (UArenaUserSettings::Get()->ShowMapOnDeath > 0)
	{
		State().MapDueAt = FPlatformTime::Seconds() + 0.75;
	}
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Onslaught: the map is to come (%d)"), UArenaUserSettings::Get()->ShowMapOnDeath);
}

void ArenaMidGameMenu::TickMap(AArenaPlayerController& PC)
{
	FState& S = State();
	const double Now = FPlatformTime::Seconds();
	if (S.MapDueAt <= 0.0 || Now < S.MapDueAt)
	{
		return;
	}
	const AActor* const Seen = PC.GetViewTarget();
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Onslaught: the map after a death: menu %d, dead %d, sees %s at %.0f UU/s"), PC.IsPauseMenuOpen(), PC.IsPawnDead(), *GetNameSafe(Seen), Seen ? Seen->GetVelocity().Size() / ArenaUE2World::Scale : 0.0);
	if (PC.IsPauseMenuOpen() || !IsOnslaught(PC) || !PC.IsPawnDead())
	{
		S.MapDueAt = 0.0; // (never while they play)
	}
	else if (UArenaUserSettings::Get()->ShowMapOnDeath == 2 || !Seen || Seen == &PC || Seen->GetVelocity().Size() < 100.0 * ArenaUE2World::Scale)
	{
		OpenMap(&PC, false);
	}
	else
	{
		S.bMapFirst = true;
		S.MapDueAt = Now + 0.75;
	}
}

bool ArenaMidGameMenu::ShowMapFirst(AArenaPlayerController& PC)
{
	FState& S = State();
	if (!S.bMapFirst || !IsOnslaught(PC))
	{
		return false;
	}
	S.bMapFirst = false;
	OpenMap(&PC, false);
	return true;
}

void ArenaMidGameMenu::OpenLinkDesigner(AArenaPlayerController* PC)
{
	if (PC && IsOnslaught(*PC))
	{
		FState& S = State();
		PC->SetPauseMenuOpen(true);
		S.bDesigner = true;
		S.DesignNode = nullptr;
		S.DesignShown.Reset();
		ArenaLinkDesign::Open(*PC);
	}
}

void ArenaMidGameMenu::OpenMapVote(AArenaPlayerController* PC)
{
	if (PC)
	{
		State().bShowVoteTab = true;
		PC->SetPauseMenuOpen(true);
	}
}

void ArenaMidGameMenu::CloseMapVote(AArenaPlayerController* PC)
{
	// the server chose the map (CloseWindow): close the menu if it shows the vote
	FState& S = State();
	S.bShowVoteTab = false;
	if (PC && PC->IsPauseMenuOpen() && !PC->IsPauseSettingsOpen() && S.VoteTabIndex != INDEX_NONE && S.Tab == S.VoteTabIndex)
	{
		PC->SetPauseMenuOpen(false);
	}
}
