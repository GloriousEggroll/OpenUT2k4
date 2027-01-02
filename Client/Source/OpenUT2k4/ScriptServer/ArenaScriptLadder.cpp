#include "ArenaScriptLadder.h"

#include "../ArenaSPProfile.h"
#include "../OpenUT2k4.h"
#include "ArenaScriptServer.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

FString ArenaScriptLadder::GetResultFile()
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / FString::Printf(TEXT("TournamentMatch_%u.json"), FPlatformProcess::GetCurrentProcessId()));
}

FString ArenaScriptLadder::MakeArguments(const FString& ProfileName)
{
	return FString::Printf(TEXT(" \"-SPProfileDir=%s\" \"-ScriptGameProfile=%s\" \"-ScriptGameResult=%s\""), *ArenaSP::FProfile::GetDir(), *ProfileName, *GetResultFile());
}

bool ArenaScriptLadder::ReadResult(ArenaSP::FMatchResult& Out, FOutcome& OutOutcome)
{
	FString Text;
	TSharedPtr<FJsonObject> J;
	const FString File = GetResultFile();
	if (!IFileManager::Get().FileExists(*File) || !FFileHelper::LoadFileToString(Text, *File) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), J) || !J.IsValid())
	{
		return false;
	}
	OutOutcome.bLeave = J->GetBoolField(TEXT("Leave"));
	OutOutcome.bCheater = J->GetBoolField(TEXT("Cheater"));
	Out.bValid = true;
	Out.bWon = J->GetBoolField(TEXT("Won"));
	Out.bTeamGame = J->GetBoolField(TEXT("TeamGame"));
	Out.MyTeam = J->GetIntegerField(TEXT("MyTeam"));
	Out.GameTime = float(J->GetNumberField(TEXT("GameTime")));
	const auto Numbers = [&J](const TCHAR* Name, auto* To, int32 Num)
	{
		const TArray<TSharedPtr<FJsonValue>>& From = J->GetArrayField(Name);
		for (int32 i = 0; i < Num && i < From.Num(); ++i)
		{
			To[i] = std::remove_reference_t<decltype(*To)>(From[i]->AsNumber());
		}
	};
	Numbers(TEXT("TeamScore"), Out.TeamScore, UE_ARRAY_COUNT(Out.TeamScore));
	Numbers(TEXT("Spree"), Out.Spree, UE_ARRAY_COUNT(Out.Spree));
	Numbers(TEXT("MultiKills"), Out.MultiKills, UE_ARRAY_COUNT(Out.MultiKills));
	Out.Players.Reset();
	for (const TSharedPtr<FJsonValue>& One : J->GetArrayField(TEXT("Players")))
	{
		const TSharedPtr<FJsonObject>& Its = One->AsObject();
		ArenaSP::FMatchResult::FPlayer& P = Out.Players.AddDefaulted_GetRef();
		P.Id = Its->GetIntegerField(TEXT("Id"));
		P.Name = Its->GetStringField(TEXT("Name"));
		P.Kills = float(Its->GetNumberField(TEXT("Kills")));
		P.Deaths = float(Its->GetNumberField(TEXT("Deaths")));
		P.Score = float(Its->GetNumberField(TEXT("Score")));
		P.Goals = Its->GetIntegerField(TEXT("Goals"));
		P.Team = Its->GetIntegerField(TEXT("Team"));
		P.bMe = Its->GetBoolField(TEXT("Me"));
		P.FlakCount = Its->GetIntegerField(TEXT("Flak"));
		P.ComboCount = Its->GetIntegerField(TEXT("Combo"));
		P.HeadCount = Its->GetIntegerField(TEXT("Head"));
		P.RanOverCount = Its->GetIntegerField(TEXT("RanOver"));
	}
	return true;
}

#if OPENUT2K4_USCRIPT_ENABLED

namespace ArenaScriptLadderLocal
{
	TSharedPtr<FJsonObject> Result;

	void Write()
	{
		FString Path, Text;
		if (!Result || !FParse::Value(FCommandLine::Get(), TEXT("ScriptGameResult="), Path) || !FJsonSerializer::Serialize(Result.ToSharedRef(), TJsonWriterFactory<>::Create(&Text)))
		{
			return;
		}
		// (who reads it finds all of it or nothing)
		const FString New = Path + TEXT(".new");
		if (!FFileHelper::SaveStringToFile(Text, *New, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) || !IFileManager::Get().Move(*Path, *New, true, true))
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("Script game: the match's result can't be written to %s"), *Path);
		}
	}

	FString Quoted(const FString& Text)
	{
		return TEXT("\"") + Text.Replace(TEXT("\""), TEXT("")) + TEXT("\"");
	}

	FString List(const TArray<FString>& Names)
	{
		return TEXT("(") + FString::JoinBy(Names, TEXT(","), &Quoted) + TEXT(")");
	}

	void PutArray(FUSObject* Its, const TCHAR* Name, const FString& Text)
	{
		if (const FUSProperty* const P = Its->FindProperty(FName(Name)))
		{
			const TCHAR* In = *Text;
			P->ImportText(In, Its->Data + P->Offset);
		}
	}
}

FUSObject* ArenaScriptLadder::MakeProfile(FUSServerGame& Server)
{
	using namespace ArenaScriptLadderLocal;
	FString Name;
	if (!Server.IsPrivate() || !FParse::Value(FCommandLine::Get(), TEXT("ScriptGameProfile="), Name))
	{
		return nullptr;
	}
	const TSharedPtr<ArenaSP::FProfile> Ours = ArenaSP::FProfile::Load(Name);
	FUSClass* const Kind = Server.LoadClass(TEXT("XGame.UT2K4GameProfile"));
	FUSObject* const Its = Ours && Kind ? Server.ConstructObject(Kind, nullptr, FName(SaveGame)) : nullptr;
	if (!Its)
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Script game: the tournament's profile %s can't be used"), *Name);
		return nullptr;
	}
	const auto Text = [Its](const TCHAR* To, const FString& Value) { USValues::PutText(Its, FName(To), Quoted(Value)); };
	Text(TEXT("PlayerName"), Ours->PlayerName);
	Text(TEXT("PlayerCharacter"), Ours->PlayerCharacter);
	Text(TEXT("TeamName"), Ours->TeamName);
	Text(TEXT("TeamSymbolName"), Ours->TeamSymbolName);
	Text(TEXT("EnemyTeam"), Ours->EnemyTeam);
	USValues::Put<float>(Its, TEXT("BaseDifficulty"), Ours->BaseDifficulty);
	USValues::Put<float>(Its, TEXT("Difficulty"), Ours->Difficulty);
	USValues::Put<int32>(Its, TEXT("CurrentLadder"), Ours->CurrentLadder);
	USValues::Put<int32>(Its, TEXT("CurrentMenuRung"), Ours->CurrentMenuRung);
	USValues::Put<int32>(Its, TEXT("AltPath"), Ours->AltPath);
	USValues::Put<int32>(Its, TEXT("MaxTeamSize"), Ours->MaxTeamSize);
	USValues::Put<uint32>(Its, TEXT("bInLadderGame"), 1u);
	PutArray(Its, TEXT("PlayerTeam"), List(Ours->PlayerTeam));
	PutArray(Its, TEXT("LadderProgress"), TEXT("(") + FString::JoinBy(Ours->LadderProgress, TEXT(","), [](int32 V) { return FString::FromInt(V); }) + TEXT(")"));
	for (int32 i = 0; i < Ours->PlayerLineup.Num(); ++i)
	{
		USValues::PutAt<int32>(Its, TEXT("PlayerLineup"), i, Ours->PlayerLineup[i]);
	}
	const TArray<FString>& Positions = ArenaSP::Get().Defaults.PositionNames;
	for (int32 i = 0; i < Ours->PlayerPositions.Num(); ++i)
	{
		USValues::PutAt<uint8>(Its, TEXT("PlayerPositions"), i, uint8(FMath::Max(0, Positions.IndexOfByKey(Ours->PlayerPositions[i]))));
	}
	TArray<FString> Rosters;
	for (const TPair<FString, TArray<FString>>& One : Ours->AltTeamRoster)
	{
		Rosters.Add(FString::Printf(TEXT("(name=%s,roster=%s)"), *Quoted(One.Key), *List(One.Value)));
	}
	PutArray(Its, TEXT("AltTeamRoster"), TEXT("(") + FString::Join(Rosters, TEXT(",")) + TEXT(")"));
	const ArenaSP::FMatchInfo M = Ours->GetCurrentMatchInfo();
	if (FUSClass* const Info = Ours->bIsChallenge ? Server.LoadClass(TEXT("XGame.UT2K4MatchInfo")) : nullptr)
	{
		FUSObject* const Challenge = Server.ConstructObject(Info, Its, NAME_None);
		USValues::PutText(Challenge, TEXT("LevelName"), Quoted(M.LevelName));
		USValues::PutText(Challenge, TEXT("EnemyTeamName"), Quoted(M.EnemyTeamName));
		USValues::PutText(Challenge, TEXT("GameType"), Quoted(M.GameType));
		USValues::Put<int32>(Challenge, TEXT("NumBots"), M.NumBots);
		USValues::Put<float>(Challenge, TEXT("GoalScore"), M.GoalScore);
		USValues::Put<FUSObject*>(Its, TEXT("ChallengeInfo"), Challenge);
		USValues::Put<uint32>(Its, TEXT("bIsChallenge"), 1u);
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Script game: a match of the tournament: ladder %d, rung %d, %s against %s, difficulty %.2f"), Ours->CurrentLadder, Ours->CurrentMenuRung, *Ours->TeamName,
		*Ours->EnemyTeam, Ours->Difficulty);
	return Its;
}

void ArenaScriptLadder::Tick(FUSServerGame& Server, FUSObject* Game)
{
	using namespace ArenaScriptLadderLocal;
	if (Result || !Game)
	{
		return;
	}
	static const FName MatchOver(TEXT("MatchOver"));
	FUSObject* const Profile = USValues::Read<FUSObject*>(Game, TEXT("CurrentGameProfile"));
	if (!Profile || !Game->StateFrame || !Game->StateFrame->StateNode || Game->StateFrame->StateNode->Name != MatchOver)
	{
		return;
	}
	const FUSObject* const Player = Server.GetLocalPlayerController();
	const FUSObject* const Me = Player ? USValues::Read<FUSObject*>(Player, TEXT("PlayerReplicationInfo")) : nullptr;
	if (!Me)
	{
		return;
	}
	const auto TeamOf = [](const FUSObject* Info)
	{
		const FUSObject* const Team = USValues::Read<FUSObject*>(Info, TEXT("Team"));
		return Team ? USValues::Read<int32>(Team, TEXT("TeamIndex")) : -1;
	};
	const auto Numbers = [](const TArray<double>& From)
	{
		TArray<TSharedPtr<FJsonValue>> To;
		for (const double Its : From)
		{
			To.Add(MakeShared<FJsonValueNumber>(Its));
		}
		return To;
	};
	// (what UT2K4GameProfile.RegisterGame reads. UT2004 calls that only for a player who sits at the computer that runs the game)
	Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("Leave"), false);
	Result->SetBoolField(TEXT("Cheater"), USValues::Read<uint32>(Profile, TEXT("bCheater")) != 0);
	Result->SetBoolField(TEXT("Won"), USValues::Read<uint32>(Profile, TEXT("bWonMatch")) != 0);
	Result->SetBoolField(TEXT("TeamGame"), USValues::Read<uint32>(Game, TEXT("bTeamGame")) != 0);
	Result->SetNumberField(TEXT("MyTeam"), TeamOf(Me));
	Result->SetNumberField(TEXT("GameTime"), USProps().TimeSeconds.Get<float>(Server.Level) - USValues::Read<float>(Game, TEXT("StartTime")));
	TArray<double> Scores, Sprees, Multi;
	for (int32 i = 0; i < 2; ++i)
	{
		const FUSObject* const Team = USValues::ReadAt<FUSObject*>(Game, TEXT("Teams"), i);
		Scores.Add(Team ? USValues::Read<float>(Team, TEXT("Score")) : 0.f);
	}
	for (int32 i = 0; i < 6; ++i)
	{
		Sprees.Add(USValues::ReadAt<uint8>(Me, TEXT("Spree"), i));
	}
	for (int32 i = 0; i < 7; ++i)
	{
		Multi.Add(USValues::ReadAt<uint8>(Me, TEXT("MultiKills"), i));
	}
	Result->SetArrayField(TEXT("TeamScore"), Numbers(Scores));
	Result->SetArrayField(TEXT("Spree"), Numbers(Sprees));
	Result->SetArrayField(TEXT("MultiKills"), Numbers(Multi));
	TArray<TSharedPtr<FJsonValue>> Players;
	static const FName Info(TEXT("PlayerReplicationInfo"));
	for (const FUSObject* const Its : Server.GetActors())
	{
		if (!Its || Its->IsPendingKill() || !Its->IsA(Info) || (Its != Me && USValues::Read<uint32>(Its, TEXT("bBot")) == 0))
		{
			continue;
		}
		const TSharedRef<FJsonObject> P = MakeShared<FJsonObject>();
		P->SetNumberField(TEXT("Id"), USValues::Read<int32>(Its, TEXT("PlayerID")));
		P->SetStringField(TEXT("Name"), USValues::ReadText(Its, TEXT("PlayerName")));
		P->SetNumberField(TEXT("Kills"), USValues::Read<int32>(Its, TEXT("Kills")));
		P->SetNumberField(TEXT("Deaths"), USValues::Read<float>(Its, TEXT("Deaths")));
		P->SetNumberField(TEXT("Score"), USValues::Read<float>(Its, TEXT("Score")));
		P->SetNumberField(TEXT("Goals"), USValues::Read<int32>(Its, TEXT("GoalsScored")));
		P->SetNumberField(TEXT("Team"), TeamOf(Its));
		P->SetBoolField(TEXT("Me"), Its == Me);
		P->SetNumberField(TEXT("Flak"), USValues::Read<int32>(Its, TEXT("FlakCount")));
		P->SetNumberField(TEXT("Combo"), USValues::Read<int32>(Its, TEXT("ComboCount")));
		P->SetNumberField(TEXT("Head"), USValues::Read<int32>(Its, TEXT("HeadCount")));
		P->SetNumberField(TEXT("RanOver"), USValues::Read<int32>(Its, TEXT("RanOverCount")));
		Players.Add(MakeShared<FJsonValueObject>(P));
	}
	Result->SetArrayField(TEXT("Players"), Players);
	UE_LOG(LogOpenUT2k4, Log, TEXT("Script game: the tournament's match is over: %s, %.0f - %.0f, %d players"), Result->GetBoolField(TEXT("Won")) ? TEXT("won") : TEXT("lost"), Scores[0], Scores[1], Players.Num());
	Write();
}

bool ArenaScriptLadder::Leave()
{
	using namespace ArenaScriptLadderLocal;
	if (!Result)
	{
		return false;
	}
	if (!Result->GetBoolField(TEXT("Leave")))
	{
		Result->SetBoolField(TEXT("Leave"), true);
		Write();
	}
	return true;
}

#endif
