#pragma once

#include "CoreMinimal.h"

/**
 * Matches that UT2004's own game code runs (Docs/UnrealScript.md "Script game server"), as the menus start them: a program of its own, without
 * a window, is the server, and this one joins it as it joins any other. Needed for what our own game doesn't know: game types of mods, their
 * weapons, monsters and vehicles, and maps with creatures of their own.
 *
 * The program ends when its player leaves, unless it is a dedicated server (that one is ArenaHost::LaunchDedicated's).
 */
namespace ArenaScriptHost
{
	struct FMatch
	{
		/** "XGame.xDeathMatch" */
		FString GameClass;
		/** Our game type that is most like it: what GoalScore means there. */
		FString Mode;
		FString Map;
		TArray<FString> Mutators;
		int32 Bots = 0;
		/** Bots make up for players up to this many. -1: as many as there are bots, and the player. */
		int32 MinPlayers = -1;
		int32 Skill = 3;
		/** -1: what the game has by itself. */
		int32 GoalScore = -1;
		int32 TimeLimit = -1;
		bool bInstagib = false;
		TOptional<bool> Translocator;
		int32 Team = 0;
		bool bWatch = false;
		/** Others may join (Host Game: LISTEN), by the Host Game settings. Else only this computer can. */
		bool bPublic = false;
	};

	/** Our own game does all that a mutator wants, without such a match. OutReason: what it can't do. */
	OPENUT2K4_API bool RunsWithoutIt(const FString& Mutator, FString* OutReason = nullptr);
	/** Whether that class ("Package.Class") can be a mutator or a game of such a match. OutBase: which of our game types it descends from. */
	OPENUT2K4_API bool CanRunMutator(const FString& Class, FString* OutReason = nullptr);
	OPENUT2K4_API bool CanRunGame(const FString& Class, FString& OutBase);
	/** Pawns that a map brings along, which only its own code can move (AS-BP2-Outback's kangaroos) or that its players start in (AS-MotherShip's space fighters), or things that its scripts spawn and our own game doesn't know. */
	OPENUT2K4_API bool HasCreatures(const FString& Map);
	/** The options of UT2004 that say the same as ours: "?NumBots=7?MinPlayers=8?Difficulty=3?GoalScore=25...". */
	OPENUT2K4_API FString MakeOptions(const FMatch& Match);

	/** Starts the server; this program joins as soon as it is there. False: it couldn't be started. */
	OPENUT2K4_API bool Start(const FMatch& Match, FString& OutError);
	/** From Start until we have joined, or have not. */
	OPENUT2K4_API bool IsStarting();
	/** What goes on, or what went wrong. */
	OPENUT2K4_API FString GetStatus();
	/** Ends the server of the last Start, if there is one. */
	OPENUT2K4_API void Stop();
	/**
	 * Whether that word of the console is for the game that runs for this computer's player alone: an exec function of its class or of
	 * UT2004's CheatManager, or "set". It goes there as "Admin <line>" (FArenaScriptReplication::Called).
	 */
	/** One plays in such a game. */
	OPENUT2K4_API bool IsPrivate();
	OPENUT2K4_API bool TakesCommand(const FString& Word);
}
