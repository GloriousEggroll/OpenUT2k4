// Map voting in the games that we host. See UE2ServerMapVote.h. The rules are those of UT2004's xVotingHandler.

#include "UE2ServerMapVote.h"

#include "UE2Server.h"
#include "UE2ServerConnection.h"
#include "UE2ServerWorld.h"
#include "UE2ServerCodec.h"
#include "UE2NetLog.h"
#include "../ArenaAdmin.h"
#include "../ArenaGameMode.h"
#include "../ArenaGameState.h"
#include "../ArenaLevelBuilder.h"
#include "../ArenaMessages.h"
#include "../ArenaPlayerState.h"
#include "../ArenaSPData.h"
#include "../Server/ArenaDedicatedServer.h"
#include "../Server/ArenaServerConfig.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
	/** VotingReplicationInfo.CountRPCPerTick */
	constexpr int32 PerTick = 10;

	/** xVoting.MapVoteHistory_INI: how often each map was played, and how many maps ago (0: never). */
	struct FPlayed
	{
		FString Map;
		int32 Count = 0, Ago = 0;
	};
	FString GetHistoryFile() { return FPaths::ProjectSavedDir() / TEXT("MapVoteHistory.txt"); }
	TArray<FPlayed> ReadHistory()
	{
		TArray<FPlayed> Out;
		TArray<FString> Lines;
		FFileHelper::LoadFileToStringArray(Lines, *GetHistoryFile());
		for (const FString& Line : Lines)
		{
			TArray<FString> Parts;
			if (Line.ParseIntoArray(Parts, TEXT("\t")) == 3)
			{
				Out.Add({ Parts[0], FCString::Atoi(*Parts[1]), FCString::Atoi(*Parts[2]) });
			}
		}
		return Out;
	}
	void NotePlayed(const FString& Map)
	{
		TArray<FPlayed> All = ReadHistory();
		for (FPlayed& One : All)
		{
			One.Ago += One.Ago > 0;
		}
		FPlayed* Its = All.FindByPredicate([&Map](const FPlayed& One) { return One.Map.Equals(Map, ESearchCase::IgnoreCase); });
		Its = Its ? Its : &All.Add_GetRef({ Map });
		++Its->Count;
		Its->Ago = 1;
		FString Text;
		for (const FPlayed& One : All)
		{
			Text += FString::Printf(TEXT("%s\t%d\t%d\n"), *One.Map, One.Count, One.Ago);
		}
		if (!FFileHelper::SaveStringToFile(Text, *GetHistoryFile(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			UE_LOG(LogUE2Net, Warning, TEXT("UE2Server: %s could not be written"), *GetHistoryFile());
		}
	}

	/** One member of "(GameClass=\"XGame.xDeathMatch\",Prefix=\"DM\",...)" */
	FString Member(const FString& Text, const TCHAR* Name)
	{
		for (const TCHAR* const Before : { TEXT("("), TEXT(",") })
		{
			if (const int32 At = Text.Find(FString(Before) + Name + TEXT("=\"")); At != INDEX_NONE)
			{
				const int32 From = At + FCString::Strlen(Name) + 3;
				const int32 End = Text.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, From);
				return End != INDEX_NONE ? Text.Mid(From, End - From) : FString();
			}
		}
		return FString();
	}

	FString Words(const TCHAR* Key, const TCHAR* Ours)
	{
		const FString Its = ArenaSP::GetStockValue(TEXT("xVoting.xVotingHandler"), Key);
		return Its.IsEmpty() ? FString(Ours) : Its;
	}
}

bool FUE2ServerMapVote::IsWanted(const FString& Options)
{
	return UGameplayStatics::GetIntOption(TEXT("?") + Options, TEXT("MapVote"), 0) != 0 || UGameplayStatics::GetIntOption(TEXT("?") + Options, TEXT("KickVote"), 0) != 0;
}

FUE2ServerMapVote::FUE2ServerMapVote(FUE2Server& InServer)
	: Server(InServer)
{
	const AArenaGameMode* const GM = Server.GetWorld()->GetAuthGameMode<AArenaGameMode>();
	const FString Options = GM ? TEXT("?") + GM->GetMatchOptions() : FString();
	Host.bMapVote = UGameplayStatics::GetIntOption(Options, TEXT("MapVote"), 0) != 0;
	Host.bKickVote = UGameplayStatics::GetIntOption(Options, TEXT("KickVote"), 0) != 0;
	if (ArenaDedicatedServer::IsServerMode())
	{
		const TMap<FString, FString>& Its = ArenaDedicatedServer::GetConfig().MapVoteSettings;
		const auto Number = [&Its](const TCHAR* Key, int32 Usual) { const FString* const V = Its.Find(Key); return V ? FMath::Max(0, FCString::Atoi(**V)) : Usual; };
		Limit = FMath::Max(1, Number(TEXT("VoteTimeLimit"), Limit));
		BoardDelay = Number(TEXT("ScoreBoardDelay"), BoardDelay);
		MidGamePercent = Number(TEXT("MidGameVotePercent"), MidGamePercent);
		RepeatLimit = Number(TEXT("RepeatLimit"), RepeatLimit);
		const auto Flag = [&Its](const TCHAR* Key, bool bUsual) { const FString* const V = Its.Find(Key); return V ? FArenaIniFile::ParseBool(*V, bUsual) : bUsual; };
		MinMaps = Number(TEXT("MinMapCount"), MinMaps);
		KickPercent = Number(TEXT("KickPercent"), KickPercent);
		DefaultGame = Number(TEXT("DefaultGameConfig"), DefaultGame);
		bAutoOpen = Flag(TEXT("bAutoOpen"), bAutoOpen);
		bScore = Flag(TEXT("bScoreMode"), bScore);
		bGather = Flag(TEXT("bAccumulationMode"), bGather);
		bEliminate = Flag(TEXT("bEliminationMode"), bEliminate);
		bAnonymous = Flag(TEXT("bAnonymousKicking"), bAnonymous);
		bKeepGame = Flag(TEXT("bDefaultToCurrentGameType"), bKeepGame);
		for (const FString& Line : ArenaDedicatedServer::GetConfig().MapVoteGames)
		{
			FGame One{ Member(Line, TEXT("GameClass")), Member(Line, TEXT("Prefix")), Member(Line, TEXT("Acronym")), Member(Line, TEXT("GameName")), Member(Line, TEXT("Mutators")), Member(Line, TEXT("Options")) };
			if (!One.Prefix.IsEmpty() && !FArenaServerConfig::ModeIdFromGameClass(One.Class).IsEmpty())
			{
				Games.Add(MoveTemp(One));
				continue;
			}
			UE_LOG(LogUE2Net, Warning, TEXT("UE2Server: map voting does not know this kind of game: %s"), *Line);
		}
	}
	const FString Now = Server.GetGameClass();
	if (Games.IsEmpty())
	{
		// (without a list it is about the maps for the game that is being played)
		FString Prefix;
		Server.GetMapName().Split(TEXT("-"), &Prefix, nullptr);
		const FString Its = ArenaSP::GetStockValue(Now, TEXT("MapPrefix"));
		Games.Add({ Now, Its.IsEmpty() ? Prefix : Its, ArenaSP::GetStockValue(Now, TEXT("Acronym")), ArenaSP::GetStockValue(Now, TEXT("GameName")) });
	}
	Host.CurrentGameConfig = FMath::Max(0, Games.IndexOfByPredicate([&Now](const FGame& G) { return G.Class.Equals(Now, ESearchCase::IgnoreCase); }));
	for (const FGame& G : Games)
	{
		Host.GameConfigs.Add({ G.Class, G.Prefix, G.Name });
	}
	Host.Mode = (bEliminate ? 1 : 0) + (bScore ? 2 : 0) + (bGather ? 4 : 0);
	if (Host.bMapVote)
	{
		LoadState();
		LoadMaps();
		if (bEliminate)
		{
			// (too few are left: all of them come back)
			const int32 Left = Host.Maps.FilterByPredicate([](const FUE2MapVoteView::FMap& M) { return M.bEnabled; }).Num();
			if (Left < MinMaps || Left == 0)
			{
				RepeatLimit = 0;
				SaveState();
				Host.Maps.Reset();
				LoadMaps();
			}
		}
	}
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: map voting: %d maps, %d of them can be chosen, %d kinds of games, mode %d; kick voting %d"), Host.Maps.Num(),
		Host.Maps.FilterByPredicate([](const FUE2MapVoteView::FMap& M) { return M.bEnabled; }).Num(), Games.Num(), Host.Mode, Host.bKickVote);
}

// What xVotingHandler writes into its own settings between two matches: RepeatLimit, which grows with each match of the elimination mode, and
// AccInfo. (It writes neither on a server whose GameConfig is empty, so that there both modes forget everything; ours remembers in any case.)
namespace
{
	FString GetStateFile() { return FPaths::ProjectSavedDir() / TEXT("MapVoteState.txt"); }
}

void FUE2ServerMapVote::LoadState()
{
	TArray<FString> Lines;
	if (bEliminate || bGather)
	{
		FFileHelper::LoadFileToStringArray(Lines, *GetStateFile());
	}
	for (const FString& Line : Lines)
	{
		FString Count, Name;
		if (!Line.Split(TEXT("\t"), &Count, &Name))
		{
			continue;
		}
		if (Name.IsEmpty())
		{
			RepeatLimit = bEliminate ? FMath::Max(0, FCString::Atoi(*Count)) : RepeatLimit;
		}
		else if (bGather)
		{
			Saved.Add(Name, FMath::Max(0, FCString::Atoi(*Count)));
		}
	}
}

void FUE2ServerMapVote::SaveState() const
{
	if (!bEliminate && !bGather)
	{
		return;
	}
	FString Text = bEliminate ? FString::Printf(TEXT("%d\t\n"), RepeatLimit) : FString();
	for (const TPair<FString, int32>& One : Saved)
	{
		Text += FString::Printf(TEXT("%d\t%s\n"), One.Value, *One.Key);
	}
	if (!FFileHelper::SaveStringToFile(Text, *GetStateFile(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogUE2Net, Warning, TEXT("UE2Server: %s could not be written"), *GetStateFile());
	}
}

int32 FUE2ServerMapVote::GetWeight(const FVoter& V) const
{
	const APlayerState* const PS = V.Who.IsValid() ? V.Who->PlayerState.Get() : nullptr;
	const int32* const Its = PS && bGather ? Saved.Find(PS->GetPlayerName()) : nullptr;
	// (GetPlayerScore: 1 as long as they play)
	return (Its ? *Its : 0) + (PS && bScore && IsOver() ? FMath::Max(1, int32(PS->GetScore())) : 1);
}

void FUE2ServerMapVote::SaveUnused(int32 MapIndex, int32 GameIndex)
{
	// SaveAccVotes: who voted for another map in another kind of game, or not at all, has theirs saved up; the votes of the others are spent
	TMap<FString, int32> Now;
	for (const FVoter& V : Voters)
	{
		const APlayerState* const PS = V.Who.IsValid() ? V.Who->PlayerState.Get() : nullptr;
		if (PS && !PS->GetPlayerName().IsEmpty() && V.Map != MapIndex && V.Game != GameIndex)
		{
			Now.Add(PS->GetPlayerName(), GetWeight(V));
		}
	}
	Saved = MoveTemp(Now);
}

void FUE2ServerMapVote::LoadMaps()
{
	// DefaultMapListLoader: all maps whose names begin as the games want it
	const TArray<FPlayed> Played = ReadHistory();
	TArray<FString> Names;
	for (const FGame& G : Games)
	{
		TArray<FString> Prefixes;
		G.Prefix.ParseIntoArray(Prefixes, TEXT(","));
		TArray<FString> Its;
		for (const FArenaLayoutInfo& L : AArenaLevelBuilder::GetLayouts())
		{
			if (!L.MapName.IsEmpty() && !L.bCustom && Prefixes.ContainsByPredicate([&L](const FString& P) { return L.MapName.StartsWith(P, ESearchCase::IgnoreCase); }) && Server.HasPackageFile(L.MapName))
			{
				Its.Add(L.MapName);
			}
		}
		Its.Sort();
		for (const FString& One : Its)
		{
			Names.AddUnique(One);
		}
	}
	for (const FString& Name : Names)
	{
		const FPlayed* const P = Played.FindByPredicate([&Name](const FPlayed& One) { return One.Map.Equals(Name, ESearchCase::IgnoreCase); });
		Host.Maps.Add({ Name, P ? P->Count : 0, P ? P->Ago : 0, !P || P->Ago == 0 || P->Ago > RepeatLimit });
	}
	Host.MapCount = Host.Maps.Num();
}

bool FUE2ServerMapVote::IsOver() const
{
	const AArenaGameState* const GS = Server.GetWorld()->GetGameState<AArenaGameState>();
	return GS && GS->Phase == EArenaMatchPhase::Ended;
}

int32 FUE2ServerMapVote::CountPlayers() const
{
	// GameInfo.NumPlayers
	int32 Out = 0;
	for (const FVoter& V : Voters)
	{
		Out += V.Who.IsValid() && V.Who->PlayerState && !V.Who->PlayerState->IsOnlyASpectator();
	}
	return Out;
}

void FUE2ServerMapVote::Say(const FString& Text) const
{
	ArenaMessages::Write(Server.GetWorld(), Text);
}

FString FUE2ServerMapVote::Title(int32 MapIndex, int32 GameIndex) const
{
	return FString::Printf(TEXT("%s(%s)"), *Host.Maps[MapIndex].Name, *Games[GameIndex].Acronym);
}

bool FUE2ServerMapVote::FitsGame(int32 MapIndex, int32 GameIndex) const
{
	TArray<FString> Prefixes;
	Games[GameIndex].Prefix.ParseIntoArray(Prefixes, TEXT(","));
	return Prefixes.ContainsByPredicate([&](const FString& P) { return Host.Maps[MapIndex].Name.StartsWith(P, ESearchCase::IgnoreCase); });
}

void FUE2ServerMapVote::Refresh()
{
	// who has left takes their vote along, who is new gets the lists
	for (int32 i = Voters.Num() - 1; i >= 0; --i)
	{
		const FVoter V = Voters[i];
		if (V.Who.IsValid() && (!V.ConnId || Server.GetConnOf(V.Who.Get()) == V.ConnId))
		{
			continue;
		}
		Voters.RemoveAt(i);
		if (V.Actor)
		{
			Server.DestroyActor(V.Actor);
		}
		if (V.Map >= 0)
		{
			Count(V.Map, V.Game, -V.Votes);
		}
		if (Host.bKickVote)
		{
			CountKick(V.PlayerId, 0);
			if (V.Kick >= 0)
			{
				CountKick(V.Kick, -1);
			}
			for (FVoter& Other : Voters)
			{
				Other.Kick = Other.Kick == V.PlayerId ? -1 : Other.Kick;
			}
			TallyKicks();
		}
		if (Host.bMapVote)
		{
			Tally(false);
		}
		if (bLeaving)
		{
			return;
		}
	}
	for (FConstControllerIterator It = Server.GetWorld()->GetControllerIterator(); It; ++It)
	{
		AController* const C = It->Get();
		if (!C || !C->PlayerState || Voters.ContainsByPredicate([C](const FVoter& V) { return V.Who == C; }))
		{
			continue;
		}
		FVoter V;
		V.Who = C;
		V.PlayerId = C->PlayerState->GetPlayerId();
		V.ConnId = Server.GetConnOf(C);
		if (!V.ConnId)
		{
			if (const APlayerController* const Own = Cast<APlayerController>(C); !Own || !Own->IsLocalController())
			{
				continue;
			}
			Voters.Add(V);
			continue;
		}
		const int32 PC = Server.GetServerWorld()->GetControllerActor(V.ConnId);
		FUE2SvActor* const A = PC ? Server.CreateActor(TEXT("xVoting.VotingReplicationInfo"), TEXT("MapVote")) : nullptr;
		if (!A)
		{
			continue;
		}
		V.Actor = A->Id;
		A->OwnerConn = V.ConnId;
		A->bOnlyRelevantToOwner = true;
		A->UpdateInterval = 1.f;
		// (no Owner: VotingReplicationInfo.PostNetReceive gives itself to PlayerOwner if it has none, and only then the player knows of it: GainedChild)
		A->Set(TEXT("PlayerOwner"), UE2Codec::Actor(PC));
		A->Set(TEXT("MapCount"), UE2Codec::Int(Host.MapCount));
		A->Set(TEXT("GameConfigCount"), UE2Codec::Int(Games.Num()));
		A->Set(TEXT("bMapVote"), UE2Codec::Bool(Host.bMapVote));
		A->Set(TEXT("bKickVote"), UE2Codec::Bool(Host.bKickVote));
		A->Set(TEXT("Mode"), UE2Codec::Byte(Host.Mode));
		A->Set(TEXT("CurrentGameConfig"), UE2Codec::Int(Host.CurrentGameConfig));
		Voters.Add(V);
	}
}

void FUE2ServerMapVote::Send(FVoter& V)
{
	const FUE2ServerConnection* const Conn = V.Actor ? Server.FindConnection(V.ConnId) : nullptr;
	if (!Conn || !Conn->IsJoined())
	{
		return;
	}
	const auto Item = [](TArray<TPair<FName, FUE2NetValue>>&& Members)
	{
		FUE2NetValue Out;
		Out.Kind = FUE2NetValue::EKind::Struct;
		Out.Members = MoveTemp(Members);
		return Out;
	};
	const int32 NumGames = Host.bMapVote ? Games.Num() : 0, All = NumGames + Host.Maps.Num() + Host.Votes.Num() + Host.Kicks.Num();
	for (int32 i = 0; i < PerTick && V.Sent < All && V.Sent - V.Answered < 3 * PerTick; ++i)
	{
		const int32 At = V.Sent, Map = At - NumGames, Vote = Map - Host.Maps.Num(), Kick = Vote - Host.Votes.Num();
		bool bDone;
		if (Map < 0)
		{
			bDone = Server.CallClient(V.ConnId, V.Actor, TEXT("ReceiveGameConfig"), { Item({ { TEXT("GameClass"), UE2Codec::Str(Games[At].Class) }, { TEXT("Prefix"), UE2Codec::Str(Games[At].Prefix) },
				{ TEXT("GameName"), UE2Codec::Str(Games[At].Name) } }) });
		}
		else if (Vote < 0)
		{
			const FUE2MapVoteView::FMap& M = Host.Maps[Map];
			bDone = Server.CallClient(V.ConnId, V.Actor, TEXT("ReceiveMapInfo"), { Item({ { TEXT("MapName"), UE2Codec::Str(M.Name) }, { TEXT("PlayCount"), UE2Codec::Int(M.PlayCount) },
				{ TEXT("Sequence"), UE2Codec::Int(M.Sequence) }, { TEXT("bEnabled"), UE2Codec::Bool(M.bEnabled) } }) });
		}
		else if (Kick < 0)
		{
			bDone = Server.CallClient(V.ConnId, V.Actor, TEXT("ReceiveMapVoteCount"), { ToNet(Host.Votes[Vote]), UE2Codec::Bool(true) });
		}
		else
		{
			bDone = Server.CallClient(V.ConnId, V.Actor, TEXT("ReceiveKickVoteCount"), { ToNet(Host.Kicks[Kick]), UE2Codec::Bool(true) });
		}
		if (!bDone)
		{
			return;
		}
		++V.Sent;
	}
	// (what is voted from here on, everybody is told as it comes)
	V.Sent = V.Sent >= All ? MAX_int32 : V.Sent;
}

FUE2NetValue FUE2ServerMapVote::ToNet(const FUE2MapVoteView::FKick& Kick)
{
	FUE2NetValue Out;
	Out.Kind = FUE2NetValue::EKind::Struct;
	Out.Members.Emplace(TEXT("PlayerID"), UE2Codec::Int(Kick.PlayerId));
	Out.Members.Emplace(TEXT("Team"), UE2Codec::Int(0)); // (its handler never sets it)
	Out.Members.Emplace(TEXT("KickVoteCount"), UE2Codec::Int(Kick.Count));
	return Out;
}

FUE2NetValue FUE2ServerMapVote::ToNet(const FUE2MapVoteView::FVote& Vote)
{
	FUE2NetValue Out;
	Out.Kind = FUE2NetValue::EKind::Struct;
	Out.Members.Emplace(TEXT("MapIndex"), UE2Codec::Int(Vote.MapIndex));
	Out.Members.Emplace(TEXT("GameConfigIndex"), UE2Codec::Int(Vote.GameConfigIndex));
	Out.Members.Emplace(TEXT("VoteCount"), UE2Codec::Int(Vote.VoteCount));
	return Out;
}

void FUE2ServerMapVote::Tick()
{
	if (bLeaving || (Host.Maps.IsEmpty() && !Host.bKickVote))
	{
		return;
	}
	Refresh();
	for (FVoter& V : Voters)
	{
		if (V.Sent != MAX_int32)
		{
			Send(V);
		}
	}
	if (bCounting && !bLeaving && Server.GetWorld()->GetTimeSeconds() >= NextSecond)
	{
		NextSecond += 1.0;
		Second();
	}
}

bool FUE2ServerMapVote::Begin()
{
	if (Host.Maps.IsEmpty() || !bAutoOpen)
	{
		return false;
	}
	if (!bLeaving && !(bCounting && IsOver() && !bMidGame))
	{
		bCounting = true;
		bMidGame = false;
		TimeLeft = Limit;
		BoardTime = BoardDelay;
		NextSecond = Server.GetWorld()->GetTimeSeconds() + 1.0;
	}
	return true;
}

void FUE2ServerMapVote::Second()
{
	if (BoardTime > -1)
	{
		if (BoardTime == 0)
		{
			Windows(true);
		}
		--BoardTime;
		return;
	}
	--TimeLeft;
	if (TimeLeft == 60 || TimeLeft == 30 || TimeLeft == 20 || TimeLeft == 10)
	{
		Host.CountDown = TimeLeft;
		Host.CountDownAt = FPlatformTime::Seconds();
		for (const FVoter& V : Voters)
		{
			if (V.Actor)
			{
				Server.CallClient(V.ConnId, V.Actor, TEXT("PlayCountDown"), { UE2Codec::Int(TimeLeft) });
			}
		}
	}
	if (TimeLeft <= 0)
	{
		Tally(true);
	}
}

void FUE2ServerMapVote::Windows(bool bOpen)
{
	(bOpen ? Host.bOpenRequest : Host.bCloseRequest) = true;
	(bOpen ? Host.bCloseRequest : Host.bOpenRequest) = false;
	for (const FVoter& V : Voters)
	{
		if (V.Actor)
		{
			Server.CallClient(V.ConnId, V.Actor, bOpen ? TEXT("OpenWindow") : TEXT("CloseWindow"), {});
		}
	}
}

bool FUE2ServerMapVote::ClientFunction(int32 ConnId, int32 ActorId, FName Function, int32 MapIndex, int32 GameIndex)
{
	FVoter* const V = ActorId ? Voters.FindByPredicate([&](const FVoter& Its) { return Its.Actor == ActorId; }) : nullptr;
	if (!V)
	{
		return false;
	}
	if (V->ConnId == ConnId && Function == TEXT("ReplicationReply"))
	{
		++V->Answered;
	}
	else if (V->ConnId == ConnId && Function == TEXT("SendMapVote"))
	{
		Submit(*V, MapIndex, GameIndex);
	}
	else if (V->ConnId == ConnId && Function == TEXT("SendKickVote"))
	{
		SubmitKick(*V, MapIndex);
	}
	return true;
}

void FUE2ServerMapVote::HostKicks(int32 PlayerId)
{
	if (FVoter* const V = Voters.FindByPredicate([](const FVoter& Its) { return !Its.ConnId; }))
	{
		SubmitKick(*V, PlayerId);
	}
}

void FUE2ServerMapVote::SubmitKick(FVoter& V, int32 PlayerId)
{
	const APlayerState* const PS = V.Who.IsValid() ? V.Who->PlayerState.Get() : nullptr;
	const FVoter* const Victim = PlayerId >= 0 ? Voters.FindByPredicate([PlayerId](const FVoter& Its) { return Its.PlayerId == PlayerId; }) : nullptr;
	const APlayerState* const Its = Victim && Victim->Who.IsValid() ? Victim->Who->PlayerState.Get() : nullptr;
	if (bLeaving || !Host.bKickVote || !PS || !Its || V.Kick == PlayerId)
	{
		return;
	}
	if (ArenaAdmin::IsAdmin(PS))
	{
		Kick(PlayerId);
		return;
	}
	if (PS->IsOnlyASpectator())
	{
		ArenaMessages::Write(Server.GetWorld(), Words(TEXT("lmsgSpectatorsCantVote"), TEXT("Sorry, Spectators can not vote.")), NAME_None, ArenaMessages::FTo::One(V.Who.Get()));
		return;
	}
	if (ArenaAdmin::IsAdmin(Its) || !Victim->ConnId)
	{
		Say(Words(TEXT("lmsgKickVoteAdmin"), TEXT("%playername% attempted to submit a kick vote against the server administrator !")).Replace(TEXT("%playername%"), *PS->GetPlayerName()));
		return;
	}
	Say(bAnonymous ? Words(TEXT("lmsgAnonymousKickVote"), TEXT("A kick vote has been placed against %playername%")).Replace(TEXT("%playername%"), *Its->GetPlayerName())
		: Words(TEXT("lmsgKickVote"), TEXT("%playername1% placed a kick vote against %playername2%")).Replace(TEXT("%playername1%"), *PS->GetPlayerName()).Replace(TEXT("%playername2%"), *Its->GetPlayerName()));
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: %s voted to kick %s"), *PS->GetPlayerName(), *Its->GetPlayerName());
	const int32 Before = V.Kick;
	V.Kick = PlayerId;
	Host.MyKick = V.ConnId ? Host.MyKick : PlayerId;
	CountKick(PlayerId, 1);
	if (Before >= 0)
	{
		CountKick(Before, -1);
	}
	TallyKicks();
}

void FUE2ServerMapVote::CountKick(int32 PlayerId, int32 By)
{
	const int32 Was = Host.GetKickVotes(PlayerId);
	if (PlayerId < 0 || (By <= 0 && Was == 0))
	{
		return;
	}
	const FUE2MapVoteView::FKick Now{ PlayerId, By ? FMath::Max(0, Was + By) : 0 };
	Host.NoteKick(Now);
	for (const FVoter& V : Voters)
	{
		if (V.Actor)
		{
			Server.CallClient(V.ConnId, V.Actor, TEXT("ReceiveKickVoteCount"), { ToNet(Now), UE2Codec::Bool(false) });
		}
	}
}

void FUE2ServerMapVote::TallyKicks()
{
	TMap<int32, int32> Counts;
	int32 Whom = -1, Most = 0;
	for (const FVoter& V : Voters)
	{
		if (V.Kick >= 0)
		{
			const int32 Now = ++Counts.FindOrAdd(V.Kick);
			if (Now > Most)
			{
				Most = Now;
				Whom = V.Kick;
			}
		}
	}
	// (the original looks at the wrong player while only one has voted, which matters to nobody with its usual 51 percent)
	if (const int32 Players = CountPlayers(); Players > 0 && Most > 0 && Most * 100 >= KickPercent * Players)
	{
		Kick(Whom);
	}
}

void FUE2ServerMapVote::Kick(int32 PlayerId)
{
	const FVoter* const Victim = Voters.FindByPredicate([PlayerId](const FVoter& V) { return V.PlayerId == PlayerId; });
	const APlayerState* const PS = Victim && Victim->Who.IsValid() ? Victim->Who->PlayerState.Get() : nullptr;
	if (!PS)
	{
		return;
	}
	const FString Name = PS->GetPlayerName();
	Say(Name + TEXT(" has been kicked."));
	for (FVoter& V : Voters)
	{
		V.Kick = -1;
	}
	// (the original leaves the old counts standing on everybody's page)
	for (const FUE2MapVoteView::FKick& One : TArray<FUE2MapVoteView::FKick>(Host.Kicks))
	{
		CountKick(One.PlayerId, 0);
	}
	if (Victim->Actor)
	{
		Server.CallClient(Victim->ConnId, Victim->Actor, TEXT("CloseWindow"), {});
	}
	// (for the rest of this match, they can't come back: a ban of the kind "session")
	const bool bDone = ArenaAdmin::Kick(*PS, ArenaAdmin::EKick::Session);
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: %s has been voted out: %s"), *Name, bDone ? TEXT("gone") : TEXT("can't be kicked"));
}

void FUE2ServerMapVote::HostVotes(int32 MapIndex, int32 GameIndex)
{
	if (FVoter* const V = Voters.FindByPredicate([](const FVoter& Its) { return !Its.ConnId; }))
	{
		Submit(*V, MapIndex, GameIndex);
	}
}

void FUE2ServerMapVote::Submit(FVoter& V, int32 MapIndex, int32 GameIndex)
{
	const APlayerState* const PS = V.Who.IsValid() ? V.Who->PlayerState.Get() : nullptr;
	if (bLeaving || !PS || !Host.Maps.IsValidIndex(MapIndex) || !Games.IsValidIndex(GameIndex) || !FitsGame(MapIndex, GameIndex))
	{
		return;
	}
	if (ArenaAdmin::IsAdmin(PS))
	{
		Say(Words(TEXT("lmsgAdminMapChange"), TEXT("Admin has forced map switch to %mapname%")).Replace(TEXT("%mapname%"), *Title(MapIndex, GameIndex)));
		GoTo(MapIndex, GameIndex);
		return;
	}
	if (PS->IsOnlyASpectator())
	{
		ArenaMessages::Write(Server.GetWorld(), Words(TEXT("lmsgSpectatorsCantVote"), TEXT("Sorry, Spectators can not vote.")), NAME_None, ArenaMessages::FTo::One(V.Who.Get()));
		return;
	}
	if ((V.Map == MapIndex && V.Game == GameIndex) || !Host.Maps[MapIndex].bEnabled)
	{
		return;
	}
	const int32 OldMap = V.Map, OldGame = V.Game, OldVotes = V.Votes;
	V.Votes = GetWeight(V);
	V.Map = MapIndex;
	V.Game = GameIndex;
	if (!V.ConnId)
	{
		Host.MyMap = MapIndex;
		Host.MyGame = GameIndex;
	}
	Say((bScore || bGather ? Words(TEXT("lmsgMapVotedForWithCount"), TEXT("%playername% has placed %votecount% votes for %mapname%")).Replace(TEXT("%votecount%"), *FString::FromInt(V.Votes))
		: Words(TEXT("lmsgMapVotedFor"), TEXT("%playername% has voted for %mapname%"))).Replace(TEXT("%playername%"), *PS->GetPlayerName()).Replace(TEXT("%mapname%"), *Title(MapIndex, GameIndex)));
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: %s voted for %s (%d)"), *PS->GetPlayerName(), *Title(MapIndex, GameIndex), V.Votes);
	Count(MapIndex, GameIndex, V.Votes);
	if (OldMap >= 0)
	{
		Count(OldMap, OldGame, -OldVotes);
	}
	Tally(false);
}

void FUE2ServerMapVote::Count(int32 MapIndex, int32 GameIndex, int32 By)
{
	int32 At = Host.Votes.IndexOfByPredicate([&](const FUE2MapVoteView::FVote& V) { return V.MapIndex == MapIndex && V.GameConfigIndex == GameIndex; });
	At = At == INDEX_NONE ? Host.Votes.Add({ MapIndex, GameIndex, 0 }) : At;
	Host.Votes[At].VoteCount += By;
	const FUE2MapVoteView::FVote Now = Host.Votes[At];
	if (Now.VoteCount <= 0)
	{
		Host.Votes.RemoveAt(At);
	}
	for (const FVoter& V : Voters)
	{
		if (V.Actor)
		{
			Server.CallClient(V.ConnId, V.Actor, TEXT("ReceiveMapVoteCount"), { ToNet(Now), UE2Codec::Bool(false) });
		}
	}
}

void FUE2ServerMapVote::Tally(bool bForce)
{
	if (bLeaving)
	{
		return;
	}
	const int32 Players = CountPlayers();
	int32 Voted = 0;
	// (by what their votes are worth now: a score may have grown since)
	TArray<FUE2MapVoteView::FVote> All;
	for (const FVoter& V : Voters)
	{
		if (V.Map >= 0)
		{
			++Voted;
			FUE2MapVoteView::FVote* const Same = All.FindByPredicate([&V](const FUE2MapVoteView::FVote& O) { return O.MapIndex == V.Map && O.GameConfigIndex == V.Game; });
			(Same ? *Same : All.Add_GetRef({ V.Map, V.Game, 0 })).VoteCount += GetWeight(V);
		}
	}
	TArray<FUE2MapVoteView::FVote> Best;
	for (const FUE2MapVoteView::FVote& V : All)
	{
		if (Best.Num() && V.VoteCount > Best[0].VoteCount)
		{
			Best.Reset();
		}
		if (Best.IsEmpty() || V.VoteCount == Best[0].VoteCount)
		{
			Best.Add(V);
		}
	}
	// more than half of them want the same
	bForce |= !bScore && Players > 2 && IsOver() && Best.Num() && Best[0].VoteCount * 2 > Players;
	if (Players > 2 && !IsOver() && !bMidGame && Voted * 100 >= MidGamePercent * Players)
	{
		Say(Words(TEXT("lmsgMidGameVote"), TEXT("Mid-Game Map Voting has been initiated !!!!")));
		bMidGame = bCounting = true;
		TimeLeft = Limit;
		BoardTime = 1;
		NextSecond = Server.GetWorld()->GetTimeSeconds() + 1.0;
	}
	if (!bForce && !(Players > 0 && Players == Voted))
	{
		return;
	}
	int32 Map = INDEX_NONE, Game = 0;
	if (Best.IsEmpty())
	{
		if (!GetDefaultMap(Map, Game))
		{
			return;
		}
	}
	else
	{
		// of several with as many votes any, but not the same map again
		if (Best.Num() > 1)
		{
			TArray<FUE2MapVoteView::FVote> Others = Best;
			Others.RemoveAll([this](const FUE2MapVoteView::FVote& V) { return Host.Maps[V.MapIndex].Name.Equals(Server.GetMapName(), ESearchCase::IgnoreCase); });
			Best = Others.Num() ? Others : Best;
		}
		const FUE2MapVoteView::FVote& Its = Best[FMath::RandHelper(Best.Num())];
		Map = Its.MapIndex;
		Game = Its.GameConfigIndex;
	}
	RepeatLimit += bEliminate;
	if (bGather)
	{
		SaveUnused(Map, Game);
	}
	SaveState();
	Say(Words(TEXT("lmsgMapWon"), TEXT("%mapname% has won !")).Replace(TEXT("%mapname%"), *Title(Map, Game)));
	GoTo(Map, Game);
}

bool FUE2ServerMapVote::GetDefaultMap(int32& OutMap, int32& OutGame) const
{
	// any map of the game that is being played, or of the one that is meant for this
	OutGame = bKeepGame || !Games.IsValidIndex(DefaultGame) ? Host.CurrentGameConfig : DefaultGame;
	TArray<int32> Good;
	for (const bool bEnabled : { true, false })
	{
		for (int32 i = 0; i < Host.Maps.Num(); ++i)
		{
			if (FitsGame(i, OutGame) && Host.Maps[i].bEnabled == bEnabled)
			{
				Good.Add(i);
			}
		}
		if (Good.Num())
		{
			OutMap = Good[FMath::RandHelper(Good.Num())];
			return true;
		}
	}
	return false;
}

void FUE2ServerMapVote::GoTo(int32 MapIndex, int32 GameIndex)
{
	const FGame& G = Games[GameIndex];
	FString Url = Host.Maps[MapIndex].Name + TEXT("?game=") + G.Class;
	if (!G.Mutators.IsEmpty())
	{
		Url += TEXT("?mutator=") + G.Mutators;
	}
	if (!G.Options.IsEmpty())
	{
		Url += TEXT("?") + G.Options.Replace(TEXT(","), TEXT("?")).Replace(TEXT(" "), TEXT(""));
	}
	Windows(false);
	bLeaving = true;
	NotePlayed(Host.Maps[MapIndex].Name);
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: map voting: next is %s"), *Url);
	// (after this frame: who asked for it may be in the middle of something)
	TWeakObjectPtr<UWorld> World = Server.GetWorld();
	World->GetTimerManager().SetTimerForNextTick([World, Url]()
	{
		AArenaGameMode* const GM = World.IsValid() ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
		if (GM && !ArenaAdmin::Travel(*GM, Url))
		{
			UE_LOG(LogUE2Net, Warning, TEXT("UE2Server: %s can't be played"), *Url);
			UE2ServerHooks::TravelToNextMap(GM);
		}
	});
}
