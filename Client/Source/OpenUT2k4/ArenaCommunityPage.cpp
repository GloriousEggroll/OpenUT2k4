#include "ArenaCommunityPage.h"
#include "ArenaCinematic.h"
#include "ArenaContent.h"
#include "ArenaLevelBuilder.h"
#include "ArenaRuntimeMap.h"
#include "Net/UE2NetJoin.h"
#include "GameFramework/HUD.h"
#include "HAL/FileManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Paths.h"
#include "OpenUT2k4.h"

using namespace ArenaGUI2K4;
using namespace ArenaGUI2K4Pages;

namespace ArenaCommunityLocal
{
	const FColor Marked(247, 255, 0);

	FString Text(const TCHAR* Class, const TCHAR* Key, const TCHAR* Fallback)
	{
		return Loc(TEXT("GUI2K4"), Class, Key, Fallback).Replace(TEXT("|"), TEXT("\n"));
	}

	/** Our modes by the class of the game, as a demo names it. */
	FString GameName(const FString& GameClass)
	{
		static const TPair<const TCHAR*, const TCHAR*> Modes[] = { { TEXT("ASGameInfo"), TEXT("AS") }, { TEXT("ONSOnslaughtGame"), TEXT("ONS") }, { TEXT("xDeathMatch"), TEXT("DM") },
			{ TEXT("xCTFGame"), TEXT("CTF") }, { TEXT("xTeamGame"), TEXT("TDM") }, { TEXT("xDoubleDom"), TEXT("DOM") }, { TEXT("xBombingRun"), TEXT("BR") },
			{ TEXT("xMutantGame"), TEXT("MUT") }, { TEXT("Invasion"), TEXT("INV") }, { TEXT("xLastManStandingGame"), TEXT("LMS") } };
		FString Package, Class;
		if (!GameClass.Replace(TEXT("class "), TEXT("")).Split(TEXT("."), &Package, &Class))
		{
			return FString();
		}
		for (const TPair<const TCHAR*, const TCHAR*>& It : Modes)
		{
			if (Class.Equals(It.Key, ESearchCase::IgnoreCase))
			{
				const FGameTypeInfo* const Type = FindGameType(It.Value);
				return Type ? Type->Name : FString();
			}
		}
		const FString Its = Loc(*Package, *Class, TEXT("GameName"), TEXT(""));
		return Its;
	}
}

void FArenaCommunityPage::OnOpened()
{
	Message.Reset();
	const FString Selected = Demos.IsValidIndex(Demo) ? Demos[Demo].File : FString();
	Demos.Reset();
	Demo = 0;
	for (const FString& File : UE2Demo::FindAll())
	{
		Demo = File == Selected ? Demos.Num() : Demo;
		FDemo& It = Demos.AddDefaulted_GetRef();
		It.File = File;
		It.Name = FPaths::GetBaseFilename(File);
	}

	// UT2K4Movies.DefaultItems, and the other maps that are called MOV-
	struct FKnown { const TCHAR* Map; const TCHAR* Title; const TCHAR* Shot; const TCHAR* Mode; };
	static const FKnown Known[] = {
		{ TEXT("MOV-UT2004-Intro"), TEXT("UT2004 introduction"), TEXT(""), TEXT("") },
		{ TEXT("MOV-UT2-Intro"), TEXT("UT2003 introduction"), TEXT(""), TEXT("") },
		{ TEXT("TUT-BR"), TEXT("Lesson: Bombing Run"), TEXT("BR-Anubis.Screenshot"), TEXT("BR") },
		{ TEXT("TUT-CTF"), TEXT("Lesson: Capture the Flag"), TEXT("CTF-Face3.Screenshot"), TEXT("CTF") },
		{ TEXT("TUT-DM"), TEXT("Lesson: Deathmatch"), TEXT("DM-Asbestos.Screenshot"), TEXT("DM") },
		{ TEXT("TUT-DOM2"), TEXT("Lesson: Double Domination"), TEXT("DOM-ScorchedEarth.Screenshot"), TEXT("DOM") },
		{ TEXT("TUT-ONS"), TEXT("Lesson: Onslaught"), TEXT("ONS-Dawn.ShotMaterial1"), TEXT("ONS") },
	};
	Movies.Reset();
	TSet<FString> Taken;
	TArray<FString> Folders;
	IFileManager::Get().FindFiles(Folders, *(FPaths::GetPath(ArenaRuntimeMap::GetMapDir(TEXT("X"))) / TEXT("*")), false, true);
	for (int32 i = 0; i < int32(UE_ARRAY_COUNT(Known)); ++i)
	{
		const FKnown& It = Known[i];
		Taken.Add(FString(It.Map).ToLower());
		const FString* const Folder = Folders.FindByPredicate([&It](const FString& Name) { return Name.Equals(It.Map, ESearchCase::IgnoreCase); });
		if (Folder && ArenaRuntimeMap::HasMap(*Folder)) // (Mov-UT2-intro)
		{
			// (DefaultItems=((MapName="...",Title="...",Author="..."),...))
			FString Title;
			FParse::Value(*LocArray(TEXT("GUI2K4"), TEXT("UT2K4Movies"), TEXT("DefaultItems"), i, FString()), TEXT("Title="), Title);
			Title = Title.IsEmpty() ? FString(It.Title) : Title;
			Movies.Add({ *Folder, Title, TEXT("Epic Games"), Title + TEXT("."), It.Shot, It.Mode });
		}
	}
	TArray<FString> Files;
	for (const FString& Folder : { ArenaContent::FindUT2004Install() / TEXT("Maps"), ArenaContent::GetUserContentDir() })
	{
		if (Folder.Len() > 5)
		{
			IFileManager::Get().FindFilesRecursive(Files, *Folder, TEXT("MOV*.ut2"), true, false, false);
		}
	}
	for (const FString& File : Files)
	{
		const FString Map = FPaths::GetBaseFilename(File);
		bool bKnown = false;
		Taken.Add(Map.ToLower(), &bKnown);
		if (!bKnown)
		{
			Movies.Add({ Map, Map, FString(), FString(), GetMapScreenshot(Map), FString() });
		}
	}
	Movie = FMath::Clamp(Movie, 0, FMath::Max(0, Movies.Num() - 1));
}

FArenaCommunityPage::EResult FArenaCommunityPage::Draw(FGUI& G, AHUD* Owner)
{
	const TCHAR* const Page = TEXT("UT2K4ModsAndDemos");
	const TCHAR* const Foot = TEXT("UT2K4ModFooter");
	const TArray<FString> Tabs = { LocArray(TEXT("GUI2K4"), Page, TEXT("PanelCaption"), 3, TEXT("Demos")), LocArray(TEXT("GUI2K4"), Page, TEXT("PanelCaption"), 4, TEXT("Movies")) };
	const TArray<FString> Hints = { LocArray(TEXT("GUI2K4"), Page, TEXT("PanelHint"), 3, TEXT("Watch recorded games")), LocArray(TEXT("GUI2K4"), Page, TEXT("PanelHint"), 4, TEXT("Watch the filmed maps")) };
	Tab = FMath::Clamp(Tab, 0, 1);
	bStart = false;
	const FTabbedFrame Frame = TabbedPage(G, FGUI::Id(TEXT("CommunityTabs")), Loc(TEXT("GUI2K4"), Page, TEXT("ModHeader.Caption"), TEXT("Community")), Tabs, Hints, Tab, TabChangedAt);
	if (Tab == 0)
	{
		DrawDemos(G, Frame.Panel);
	}
	else
	{
		DrawMovies(G, Frame.Panel);
	}
	if (!Message.IsEmpty())
	{
		G.TextIn(G.Font(TEXT("UT2SmallFont")), Message, FRect(G.Page().X + G.L(8.f), Frame.Footer.Y - G.L(22.f), G.Page().W * 0.96f, G.L(20.f)),
			FArenaDraw::UTColor(ArenaCommunityLocal::Marked), EAlign::Left, true);
	}
	const bool bAny = Tab == 0 ? Demos.IsValidIndex(Demo) && Demos[Demo].bGood : Movies.IsValidIndex(Movie);
	const TArray<FString> Captions = { TEXT("CONTENT"), Tab == 0 ? Loc(TEXT("GUI2K4"), Foot, TEXT("BB4.Caption"), TEXT("Watch Demo")) : Loc(TEXT("GUI2K4"), Foot, TEXT("BB66.Caption"), TEXT("Play Movie")),
		Loc(TEXT("GUI2K4"), Foot, TEXT("BackB.Caption"), TEXT("BACK")) };
	const TArray<FString> ButtonHints = { TEXT("Your UT2004 install and custom maps, models and mods"),
		Tab == 0 ? Loc(TEXT("GUI2K4"), Foot, TEXT("BB4.Hint"), TEXT("Watch the selected demo")) : Loc(TEXT("GUI2K4"), Foot, TEXT("BB66.Hint"), TEXT("Watch the selected movie")),
		Loc(TEXT("GUI2K4"), Foot, TEXT("BackB.Hint"), TEXT("Return to the main menu")) };
	const int32 Clicked = FooterButtons(G, Frame.Footer, Captions, ButtonHints, { true, bAny, true });
	if ((Clicked == 1 || bStart) && bAny)
	{
		if (Tab == 0)
		{
			Watch();
		}
		else
		{
			Play(Owner);
		}
		return EResult::Stay;
	}
	return Clicked == 0 ? EResult::Content : Clicked == 2 || G.BackPressed() ? EResult::Back : EResult::Stay;
}

void FArenaCommunityPage::DrawShot(FGUI& G, const FRect& R, const FString& Material) const
{
	bool bShot = false;
	if (!Material.IsEmpty())
	{
		FString A, B;
		float Blend = 0.f;
		FAnimatedImage::Get(Material).SamplePlaying(G.Time(), A, B, Blend);
		bShot = G.ImageNormal(A.IsEmpty() ? Material : A, B, Blend, R);
	}
	if (!bShot)
	{
		G.TextIn(G.Font(TEXT("UT2HeaderFont")), Loc(TEXT("GUI2K4"), TEXT("UT2K4Demos"), TEXT("NoPreview.Caption"), TEXT("No preview")), R, FArenaDraw::UTColor(ArenaCommunityLocal::Marked), EAlign::Center);
	}
}

void FArenaCommunityPage::DrawDemos(FGUI& G, const FRect& Panel)
{
	using ArenaCommunityLocal::Text;
	const TCHAR* const Sec = TEXT("UT2K4Demos");
	const FRect ListC = G.Section(Panel.Sub(0.012527f, 0.012761f, 0.328364f, 0.962274f), Text(Sec, TEXT("sb1.Caption"), TEXT("Demos")));
	G.Section(Panel.Sub(0.354323f, 0.011296f, 0.637278f, 0.629445f), Text(Sec, TEXT("iInfoBk.Caption"), TEXT("Information")), true);
	const FRect PackC = G.Section(Panel.Sub(0.354323f, 0.656193f, 0.637278f, 0.318539f), Text(Sec, TEXT("sb3.Caption"), TEXT("Required packages")));
	const FRect Packs = PackC.Inset(G.L(8.f), G.L(4.f), G.L(8.f), G.L(4.f));

	TArray<FListItem> Items;
	for (const FDemo& It : Demos)
	{
		Items.AddDefaulted_GetRef().Text = It.Name;
	}
	bool bActivated = false;
	G.List(FGUI::Id(TEXT("Demos")), ListC, Items, Demo, bActivated, FString());
	if (!Demos.IsValidIndex(Demo))
	{
		G.ScrollText(FGUI::Id(TEXT("DemoPacks")), Packs, FString::Printf(TEXT("There are no demos yet. The console command \"demorec\" records the game you play, \"stopdemo\" ends it. They are kept in %s"), *UE2Demo::GetFolder()));
		return;
	}
	FDemo& Its = Demos[Demo];
	if (!Its.bRead)
	{
		Its.bRead = true;
		Its.bGood = UE2Demo::ReadHeader(Its.File, Its.Header);
		Its.Missing = Its.bGood ? ArenaNet::GetMissingPackages(Its.Header) : TArray<FString>();
	}
	bStart = bActivated;
	const FFontRef Large = G.Font(TEXT("UT2LargeFont"));
	const FRect Title = Panel.Sub(0.35537f, 0.0735f, 0.634467f, 0.061558f);
	G.TextIn(Large, Its.bGood ? Its.Header.Map.ToUpper() : Text(Sec, TEXT("UnknownText"), TEXT("Unknown")), Title, FArenaDraw::UTColor(FColor(230, 200, 0)), EAlign::Center);
	if (!Its.bGood)
	{
		G.ScrollText(FGUI::Id(TEXT("DemoPacks")), Packs, Text(Sec, TEXT("CorruptDemText"), TEXT("This demo is damaged or missing")));
		return;
	}
	const UE2Demo::FHeader& H = Its.Header;
	// lb_DemoInfo
	const FString Lines[] = { FString::Printf(TEXT("%s %d   %s %d"), *Text(Sec, TEXT("ltScoreLimit"), TEXT("Score Limit:")), H.GoalScore, *Text(Sec, TEXT("ltTimeLimit"), TEXT("Time Limit:")), H.TimeLimit),
		H.Client ? Text(Sec, TEXT("ltClientSide"), TEXT("Recorded by a player")) : Text(Sec, TEXT("ltServerSide"), TEXT("Recorded by the server, or an own game")),
		Text(Sec, TEXT("ltRecordedBy"), TEXT("Recorded By:")) + TEXT(" ") + H.Recorder };
	const FFontRef Small = G.Font(TEXT("UT2MenuFont"));
	FRect Line = Panel.Sub(0.4f, 0.1405f, 0.545f, 0.03f);
	Line.H = Small.Height;
	for (const FString& It : Lines)
	{
		G.TextIn(Small, It, Line, FLinearColor::White, EAlign::Center);
		Line.Y += Line.H;
	}
	const FString Game = ArenaCommunityLocal::GameName(H.GameClass);
	const FRect Shot = G.Section(Panel.Sub(0.492837f, 0.248215f, 0.368224f, 0.366441f), Game.IsEmpty() ? Text(Sec, TEXT("UnknownText"), TEXT("Unknown")) : Game, true);
	DrawShot(G, Shot.Inset(G.L(6.f), G.L(4.f), G.L(6.f), G.L(6.f)), GetMapScreenshot(H.Map));
	G.ScrollText(FGUI::Id(TEXT("DemoPacks")), Packs, Its.Missing.IsEmpty() ? Text(Sec, TEXT("ltGoodMsg"), TEXT("You have everything that this demo needs"))
		: TEXT("This demo can't be played, because these packages of it are missing. Put them into your UserContent folder:\n\n") + FString::Join(Its.Missing, TEXT("\n")));
}

void FArenaCommunityPage::DrawMovies(FGUI& G, const FRect& Panel)
{
	using ArenaCommunityLocal::Text;
	const TCHAR* const Sec = TEXT("UT2K4Movies");
	const FRect ListC = G.Section(Panel.Sub(0.016993f, 0.018125f, 0.482149f, 0.523611f), Text(Sec, TEXT("sbMaps.Caption"), TEXT("Movies")));
	G.Section(Panel.Sub(0.515743f, 0.018125f, 0.470899f, 0.527876f), Text(Sec, TEXT("sbPreview.Caption"), TEXT("Preview")));
	const FRect DescC = G.Section(Panel.Sub(0.01997f, 0.561207f, 0.967924f, 0.42187f), Text(Sec, TEXT("sbScroll.Caption"), TEXT("Description")), true);
	TArray<FListItem> Items;
	for (const FMovie& It : Movies)
	{
		Items.AddDefaulted_GetRef().Text = It.Title;
	}
	G.List(FGUI::Id(TEXT("Movies")), ListC, Items, Movie, bStart, Text(Sec, TEXT("lbMaps.Hint"), TEXT("Choose a movie; double click to watch it")));
	if (Movies.IsValidIndex(Movie))
	{
		const FMovie& Its = Movies[Movie];
		DrawShot(G, Panel.Sub(0.562668f, 0.107691f, 0.372002f, 0.35748f), Its.Shot);
		G.Label(Panel.Sub(0.538209f, 0.467658f, 0.42618f, 0.032552f), Its.Author, TEXT("TextLabel"), EAlign::Center);
		G.ScrollText(FGUI::Id(TEXT("MovieDesc")), DescC.Inset(G.L(8.f), G.L(4.f), G.L(8.f), G.L(4.f)), Its.Description);
	}
}

void FArenaCommunityPage::Watch()
{
	const FDemo& Its = Demos[Demo];
	if (Its.Missing.Num())
	{
		Message = FString::Printf(TEXT("%s can't be played: packages are missing"), *Its.Name);
	}
	else if (!ArenaNet::PlayDemo(Its.File))
	{
		Message = FString::Printf(TEXT("%s can't be played"), *Its.Name);
	}
}

void FArenaCommunityPage::Play(AHUD* Owner) const
{
	const FMovie& Its = Movies[Movie];
	if (!Owner)
	{
		return;
	}
	if (Its.Mode.IsEmpty())
	{
		if (APlayerController* const PC = Owner->GetOwningPlayerController())
		{
			PC->ClientTravel(ArenaCinematic::GetUrl(Its.Map), TRAVEL_Absolute);
		}
		return;
	}
	UGameplayStatics::OpenLevel(Owner, FName(*AArenaLevelBuilder::GetLevelForLayout(Its.Map)), true, FString::Printf(TEXT("Mode=%s?Layout=%s?Bots=0?QuickStart=true"), *Its.Mode, *Its.Map));
}
