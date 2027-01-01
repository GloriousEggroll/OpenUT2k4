// UT2004's Link Designer: who is asked for what. See ArenaLinkDesign.h.

#include "ArenaLinkDesign.h"

#include "ArenaGameMode.h"
#include "ArenaGameSession.h"
#include "ArenaGameState.h"
#include "ArenaNodeMap.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaPlayerController.h"
#include "ArenaPlayerState.h"
#include "ArenaRules_ONS.h"
#include "ArenaScriptHUD.h"
#include "Net/UE2NetScriptHUD.h"
#include "Net/UE2ServerWorld.h"
#include "ScriptServer/ArenaScriptHost.h"
#include "EngineUtils.h"
#include "HAL/PlatformApplicationMisc.h"

namespace ArenaLinkDesign
{
	namespace
	{
		FPage Page;

		UArenaRules_ONS* RulesOf(const AArenaPlayerController& PC)
		{
			const AArenaGameMode* const Mode = PC.GetWorld()->GetAuthGameMode<AArenaGameMode>();
			return Mode ? Cast<UArenaRules_ONS>(Mode->GetRules()) : nullptr;
		}
	}

	bool IsOffered(const AArenaPlayerController& PC)
	{
		if (const FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get())
		{
			return ArenaScriptHost::IsPrivate() || Theirs->MayDesignLinks();
		}
		return RulesOf(PC) && !UE2ServerHooks::IsHosting(); // (who hosts a game has the command LinkDesigner)
	}

	const FPage& GetPage() { return Page; }

	void Open(const AArenaPlayerController& PC)
	{
		Page = FPage();
		if (FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get())
		{
			Theirs->AskInfo(TEXT("ServerSendSetupNames"));
		}
		else if (const UArenaRules_ONS* const Rules = RulesOf(PC))
		{
			for (const UArenaRules_ONS::FLinkSetup& Setup : Rules->GetLinkSetups())
			{
				Page.Names.Add(Setup.Name);
			}
			Page.Current = Rules->GetLinkSetup();
			Page.bReady = true;
		}
	}

	void Ask(const AArenaPlayerController& PC, EAsk What, const FString& Name)
	{
		if (FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get())
		{
			static const TCHAR* const Functions[] = { TEXT("ServerSetPowerLinkSetup"), TEXT("ServerSavePowerLinkSetup"), TEXT("ServerDeletePowerLinkSetup"), TEXT("ServerClearPowerLinks") };
			Theirs->AskInfo(Functions[int32(What)], What == EAsk::Clear ? nullptr : &Name);
			Page.Current = What == EAsk::Use ? Name : Page.Current;
			return;
		}
		UArenaRules_ONS* const Rules = RulesOf(PC);
		if (!Rules)
		{
			return;
		}
		switch (What)
		{
		case EAsk::Use: Rules->UseLinkSetup(Name, &PC); break;
		case EAsk::Save: Rules->SaveLinkSetup(Name, PC); break;
		case EAsk::Delete: Rules->DeleteLinkSetup(Name, PC); break;
		case EAsk::Clear: Rules->ClearLinks(); break;
		}
		if (What != EAsk::Clear)
		{
			Open(PC);
		}
	}

	void Link(const AArenaPlayerController& PC, const FArenaNodeMap& Map)
	{
		if (FUE2NetScriptHUD* const Theirs = FUE2NetScriptHUD::Get())
		{
			Theirs->AskInfo(Map.bLinked ? TEXT("ServerRemovePowerLink") : TEXT("ServerReceivePowerLink"), nullptr, Map.Selected, Map.Under);
			return;
		}
		UArenaRules_ONS* const Rules = RulesOf(PC);
		UArenaScriptHUD* const Own = UArenaScriptHUD::Get(&PC);
		AArenaONS_PowerNode* const A = Own ? Own->NodeOf(Map.Selected) : nullptr;
		AArenaONS_PowerNode* const B = Own ? Own->NodeOf(Map.Under) : nullptr;
		if (Rules && A && B)
		{
			Rules->ChangeLink(*A, *B, !A->IsLinkedTo(B));
		}
	}

	bool FromServer(FName Function, const FString& Name)
	{
		if (Function == TEXT("ClientReceiveSetupName"))
		{
			if (Name.IsEmpty())
			{
				Page.bReady = true;
				if (Page.Names.IsEmpty())
				{
					Page.Names.Add(TEXT("Custom"));
				}
			}
			else
			{
				Page.Names.AddUnique(Name);
			}
			return true;
		}
		if (Function == TEXT("ClientRemoveSetupName"))
		{
			Page.Names.Remove(Name);
			return true;
		}
		if (Function == TEXT("ClientReceiveCurrentSetup"))
		{
			Page.Current = Name;
			return true;
		}
		return false;
	}

	void CopySetup(AArenaPlayerController& PC)
	{
		// (the text that UnrealEd takes for an actor. UT2004's own program for Linux puts nothing on the clipboard, so there was nothing to compare with)
		FString Text = TEXT("Begin Map\r\nBegin Actor Class=ONSPowerLinkOfficialSetup Name=ONSPowerLinkOfficialSetup0\r\n    SetupName=\"Default\"\r\n");
		int32 Index = 0;
		for (TActorIterator<AArenaONS_PowerNode> It(PC.GetWorld()); It; ++It)
		{
			TArray<FString> Linked;
			for (const AArenaONS_PowerNode* const Other : It->GetLinks())
			{
				if (Other)
				{
					Linked.Add(FString::Printf(TEXT("\"%s\""), *Other->UE2SourceName));
				}
			}
			Text += FString::Printf(TEXT("    LinkSetups(%d)=(BaseNode=\"%s\""), Index++, *It->UE2SourceName);
			Text += Linked.Num() ? FString::Printf(TEXT(",LinkedNodes=(%s))\r\n"), *FString::Join(Linked, TEXT(","))) : FString(TEXT(")\r\n"));
		}
		Text += TEXT("End Actor\r\nEnd Map\r\n");
		FPlatformApplicationMisc::ClipboardCopy(*Text);
		PC.ClientMessage(TEXT("Link setup copied to clipboard"));
	}
}
