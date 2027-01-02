#pragma once

#include "CoreMinimal.h"

namespace ArenaSP { class FProfile; struct FMatchResult; }
class FUSServerGame;
struct FUSObject;

/**
 * A match of the single player tournament that UT2004's own game code runs (maps whose players start in space fighters: ArenaScriptHost::HasCreatures).
 *
 * In UT2004 the game itself loads the player's profile (?SaveGame=) and takes from it who plays where, against whom and how well (GameInfo.
 * CurrentGameProfile). So does it here: the program that runs the match reads our profile and hands the game one of UT2004's (XGame.UT2K4GameProfile)
 * with the same in it. What came of the match goes back in a file: our profile registers it (ArenaSP::FProfile::RegisterGame).
 */
namespace ArenaScriptLadder
{
	/** The name of the profile in the game's address. */
	constexpr const TCHAR* SaveGame = TEXT("Tournament");

	// ---- the tournament's side ----
	/** Where the match says what came of it. */
	FString GetResultFile();
	/** What the server is to be told besides its address. */
	FString MakeArguments(const FString& ProfileName);
	struct FOutcome
	{
		/** It is over, and its players go back to the menu. */
		bool bLeave = false;
		bool bCheater = false;
	};
	/** False: nothing yet. */
	bool ReadResult(ArenaSP::FMatchResult& Out, FOutcome& OutOutcome);

	// ---- the match's side ----
	/** GameInfo.LoadDataObject: UT2004's profile with what ours says. Null: this is no match of the tournament. */
	FUSObject* MakeProfile(FUSServerGame& Server);
	/** Writes the result once the match is over. */
	void Tick(FUSServerGame& Server, FUSObject* Game);
	/** GameInfo.SavePackage: the match lets its player go (UT2K4GameProfile.ContinueSinglePlayerGame). False: no match of the tournament. */
	bool Leave();
}
