#pragma once

#include "CoreMinimal.h"

class AArenaPlayerController;
struct FArenaNodeMap;

/**
 * UT2004's Link Designer (GUI2K4.UT2K4OnslaughtPowerLinkDesigner): who plays alone, and an administrator before the match begins, changes which
 * power nodes are linked, and keeps that under a name. In games of ours the rules do it (UArenaRules_ONS), on servers UT2004's own
 * ONSPlayerReplicationInfo is asked. The page is drawn by ArenaMidGameMenu.
 */
namespace ArenaLinkDesign
{
	struct FPage
	{
		/** The setups that there are, and the one that is used. bReady: all of them have come. */
		TArray<FString> Names;
		FString Current;
		bool bReady = false;
	};
	enum class EAsk : uint8 { Use, Save, Delete, Clear };

	/** UT2K4Tab_OnslaughtMap.ShowPanel: whether the button is there. */
	bool IsOffered(const AArenaPlayerController& PC);
	const FPage& GetPage();
	/** The page opens: asks for the names. */
	void Open(const AArenaPlayerController& PC);
	void Ask(const AArenaPlayerController& PC, EAsk What, const FString& Name = FString());
	/** Links the node that was clicked first (Map.Selected) with the one under the mouse, or unlinks them. */
	void Link(const AArenaPlayerController& PC, const FArenaNodeMap& Map);
	/** ClientReceiveSetupName, ClientRemoveSetupName, ClientReceiveCurrentSetup of a server. False: it is another function. */
	bool FromServer(FName Function, const FString& Name);
	/** ONSHUDOnslaught.CopyLinkSetup: the links as an actor that a level designer can paste into the map. */
	void CopySetup(AArenaPlayerController& PC);
}
