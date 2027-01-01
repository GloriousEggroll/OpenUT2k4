#pragma once

#include "CoreMinimal.h"

/**
 * The map of an Onslaught game in the menu (GUI2K4.UT2K4Tab_OnslaughtMap): UT2004's HUD draws it, on servers (Net/UE2NetScriptHUD) and
 * in own games (ArenaScriptHUD), and says which node is under the mouse.
 */
struct FArenaNodeMap
{
	/** The square that it is drawn in and the mouse (pixels of the screen). */
	FVector2D Centre = FVector2D::ZeroVector;
	double Radius = 0.0;
	FVector2D Mouse = FVector2D::ZeroVector;

	/** What the page says of the node under the mouse (InternalOnPreDraw). */
	enum class EHint : uint8 { None, UnderAttack, Preferred, Core, EnemyCore, Unclaimed, Locked, Attackable };
	EHint Hint = EHint::None;
	/** It is the player's team's; it can be attacked now (PowerCoreAttackable); the player can begin there (ValidSpawnPoint). */
	bool bOurs = false;
	bool bAttackable = false;
	bool bCanBegin = false;
	/** The player's team (-1: none) and its sign (GRI.TeamSymbols). */
	int32 Team = -1;
	FString TeamSymbol;

	/** For the Link Designer: the nodes that no link leads to are drawn, too, and a click means any node. */
	bool bDesign = false;
	/** ... the one under the mouse, the one that was clicked first, and whether the two are linked. Only for whoever draws the map. */
	const void* Under = nullptr;
	const void* Selected = nullptr;
	bool bLinked = false;
};

/** What a click on a node of the map asks for (ONSPlayerReplicationInfo): to begin there from now on or not any more, to begin there now, to go there. */
enum class EArenaNodeChoice : uint8 { Prefer, Begin, Travel };
