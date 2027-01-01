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
 * the same page of the menu. With bKickVote (?KickVote=1) they may also vote to have somebody kicked. (Match setup, the
 * third thing that the original's page speaks of, is switched off in its code: MATCHSETUPALLOWED.)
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
	void HostKicks(int32 PlayerId);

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
		/** What their vote counted when they gave it. */
		int32 Votes = 0;
		/** PlayerID of their own, and of who they want to be kicked. */
		int32 PlayerId = -1, Kick = -1;
		/** What they have been sent, of the games, the maps and both kinds of votes, and what they have answered. */
		int32 Sent = 0, Answered = 0;
	};

	void LoadMaps();
	void Refresh();
	void Send(FVoter& V);
	void Submit(FVoter& V, int32 MapIndex, int32 GameIndex);
	void Count(int32 MapIndex, int32 GameIndex, int32 By);
	/** So many votes has that one now. */
	int32 GetWeight(const FVoter& V) const;
	void SaveUnused(int32 MapIndex, int32 GameIndex);
	void SubmitKick(FVoter& V, int32 PlayerId);
	/** ... 0: none any more. */
	void CountKick(int32 PlayerId, int32 By);
	void TallyKicks();
	void Kick(int32 PlayerId);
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
	static FUE2NetValue ToNet(const FUE2MapVoteView::FKick& Kick);
	void LoadState();
	void SaveState() const;

	FUE2Server& Server;
	TArray<FGame> Games;
	TArray<FVoter> Voters;
	/** The maps, the games' names and the votes: what everybody is told, and the host's own page. */
	FUE2MapVoteView Host;
	int32 Limit = 70, BoardDelay = 5, MidGamePercent = 50, RepeatLimit = 4;
	int32 MinMaps = 2, KickPercent = 51, DefaultGame = 0;
	bool bAutoOpen = true, bScore = false, bGather = false, bEliminate = false, bAnonymous = true, bKeepGame = true;
	/** AccInfo: votes that players have saved up, by name. */
	TMap<FString, int32> Saved;
	int32 TimeLeft = 0, BoardTime = -1;
	bool bCounting = false, bMidGame = false, bLeaving = false;
	double NextSecond = 0.0;
};
