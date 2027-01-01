#pragma once

#include "CoreMinimal.h"
#include "UE2NetMapVote.h"

class AController;
class FUE2Server;

/**
 * Map voting in the games that we host (UT2004's xVoting.xVotingHandler, with bMapVote): the next map is the one most
 * players want. ?MapVote=1, and [xVoting.xVotingHandler] of a dedicated server's ini for the rest of its settings.
 *
 * Everyone who has joined gets an xVoting.VotingReplicationInfo, as from UT2004's server; the host's own votes come from
 * the same page of the menu. Not there: kick voting, match setup, and the modes that count scores, gather unused votes
 * or take out the maps that were played (bScoreMode, bAccumulationMode, bEliminationMode).
 */
class FUE2ServerMapVote
{
public:
	explicit FUE2ServerMapVote(FUE2Server& InServer);

	/** Every frame of the server. */
	void Tick();
	/** The match is over and it is time for the next map (HandleRestartGame): false if they don't vote now. */
	bool Begin();
	/** What the client of that connection calls on its VotingReplicationInfo. False: it is none. */
	bool ClientFunction(int32 ConnId, int32 ActorId, FName Function, int32 MapIndex, int32 GameIndex);

	/** The listen host's own page. */
	FUE2MapVoteView& GetHostView() { return Host; }
	void HostVotes(int32 MapIndex, int32 GameIndex);

	/** What a match's options and the server's settings say. */
	static bool IsWanted(const FString& Options);

private:
	struct FGame
	{
		FString Class, Prefix, Acronym, Name, Mutators, Options;
	};
	struct FVoter
	{
		TWeakObjectPtr<AController> Who;
		/** 0: the host. */
		int32 ConnId = 0;
		int32 Actor = 0;
		int32 Map = -1, Game = -1;
		/** What they have been sent, of the games and then the maps, and what they have answered. */
		int32 Sent = 0, Answered = 0;
	};

	void LoadMaps();
	void Refresh();
	void Send(FVoter& V);
	void Submit(FVoter& V, int32 MapIndex, int32 GameIndex);
	void Count(int32 MapIndex, int32 GameIndex, int32 By);
	void Tally(bool bForce);
	void Second();
	/** ... for everybody: OpenWindow, CloseWindow. */
	void Windows(bool bOpen);
	bool FitsGame(int32 MapIndex, int32 GameIndex) const;
	bool GetDefaultMap(int32& OutMap, int32& OutGame) const;
	void GoTo(int32 MapIndex, int32 GameIndex);
	FString Title(int32 MapIndex, int32 GameIndex) const;
	void Say(const FString& Text) const;
	int32 CountPlayers() const;
	bool IsOver() const;
	static FUE2NetValue ToNet(const FUE2MapVoteView::FVote& Vote);

	FUE2Server& Server;
	TArray<FGame> Games;
	TArray<FVoter> Voters;
	/** The maps, the games' names and the votes: what everybody is told, and the host's own page. */
	FUE2MapVoteView Host;
	int32 Limit = 70, BoardDelay = 5, MidGamePercent = 50, RepeatLimit = 4;
	bool bAutoOpen = true;
	int32 TimeLeft = 0, BoardTime = -1;
	bool bCounting = false, bMidGame = false, bLeaving = false;
	double NextSecond = 0.0;
};
