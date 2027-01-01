#include "ArenaMessages.h"
#include "WebAdmin/ArenaWebAdmin.h"

#include "ArenaGameState.h"
#include "ArenaLocalMessages.h"
#include "ArenaPlayerController.h"
#include "ArenaPlayerState.h"
#include "ArenaSPData.h"
#include "ArenaScriptHUD.h"
#include "ArenaUE2World.h"
#include "Net/UE2ServerWorld.h"
#include "UScript/UScriptBridge.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"

namespace ArenaMessagesLocal
{
	const AArenaGameState* GetState(const UWorld* World)
	{
		return World ? World->GetGameState<AArenaGameState>() : nullptr;
	}

	/** Our own words, where UT2004's scripts have none: for each player at this computer. */
	void ForEachOwn(const UWorld* World, const ArenaMessages::FTo& To, TFunctionRef<void(AArenaPlayerController&)> Do)
	{
		if (!World || ArenaMessages::IsUsed(World))
		{
			return;
		}
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			AArenaPlayerController* const Player = Cast<AArenaPlayerController>(It->Get());
			if (Player && Player->IsLocalController() && To.Includes(*Player))
			{
				Do(*Player);
			}
		}
	}
}

using namespace ArenaMessagesLocal;

ArenaMessages::FValue ArenaMessages::FValue::Actor(const AActor* Actor)
{
	FValue Value;
	Value.Kind = Actor ? EKind::Actor : EKind::None;
	Value.Its = Actor;
	return Value;
}

bool ArenaMessages::FTo::Includes(const AController& Whom) const
{
	switch (Who)
	{
	case EWho::One:
		return &Whom == Player;
	case EWho::Others:
		return &Whom != Player;
	case EWho::Team:
	{
		const AArenaPlayerState* const Info = Whom.GetPlayerState<AArenaPlayerState>();
		return Info && Info->Team == Team;
	}
	default:
		return true;
	}
}

bool ArenaMessages::IsUsed(const UWorld* World)
{
	const UArenaScriptHUD* const Scripts = UArenaScriptHUD::Get(World);
	return Scripts && Scripts->Tells();
}

void ArenaMessages::ForEachPlayer(const UWorld* World, TFunctionRef<void(const AController&)> Do)
{
	if (!World || ArenaUE2World::IsUE2NetWorld(World))
	{
		return;
	}
	for (FConstControllerIterator It = World->GetControllerIterator(); It; ++It)
	{
		const AController* const Player = It->Get();
		if (Player && Player->PlayerState && !Player->PlayerState->IsABot())
		{
			Do(*Player);
		}
	}
}

void ArenaMessages::Call(const UWorld* World, const FTo& To, const TCHAR* Function, const TArray<FValue>& Values)
{
	// what everyone is told, the spectator of a demo is told once; the rest goes to the player it is for, there too
	const bool bAll = To.Who == FTo::EWho::All;
	if (bAll)
	{
		UE2ServerHooks::Record(World, nullptr, Function, Values);
	}
	ForEachPlayer(World, [&](const AController& Player)
	{
		if (!To.Includes(Player))
		{
			return;
		}
		if (!bAll)
		{
			UE2ServerHooks::Record(World, &Player, Function, Values);
		}
		const APlayerController* const Own = Cast<APlayerController>(&Player);
		if (const AArenaPlayerController* const Here = Cast<AArenaPlayerController>(Own); Here && Here->IsLocalController() && FCString::Strcmp(Function, TEXT("ClientFlash")) == 0 && Values.Num() == 2)
		{
			const_cast<AArenaPlayerController*>(Here)->ClientFlash(float(Values[0].Number), Values[1].AsVector()); // (with or without the scripts)
			return;
		}
		if (!Own || !Own->IsLocalController())
		{
			UE2ServerHooks::Call(Player, Function, Values);
		}
		else if (UArenaScriptHUD* const Scripts = UArenaScriptHUD::Get(World))
		{
			Scripts->Call(Function, Values);
		}
	});
}

void ArenaMessages::Send(const UWorld* World, const TCHAR* Class, int32 Switch, const APlayerState* First, const APlayerState* Second, const FValue& About, const FTo& To)
{
	Call(World, To, TEXT("ReceiveLocalizedMessage"), { FValue::Asset(Class), FValue::Int(Switch), FValue::Actor(First), FValue::Actor(Second), About });
	if (const EArenaLocalMessage Kind = ArenaLocalMessages::FindKind(Class); Kind != EArenaLocalMessage::None)
	{
		ForEachOwn(World, To, [&](AArenaPlayerController& Player) { Player.AddLocalMessage(Kind, Switch, First, Second); });
	}
}

void ArenaMessages::Announce(const UWorld* World, FName Word, const FTo& To, int32 Level)
{
	if (!Word.IsNone())
	{
		Call(World, To, TEXT("PlayStatusAnnouncement"), { FValue::Name(Word), FValue::Byte(Level), FValue::Bool(true) });
	}
}

void ArenaMessages::Queue(const UWorld* World, FName Word, const FTo& To, uint8 Priority, uint8 Switch)
{
	if (!Word.IsNone())
	{
		Call(World, To, TEXT("QueueAnnouncement"), { FValue::Name(Word), FValue::Byte(1), FValue::Byte(Priority), FValue::Byte(Switch) });
	}
}

void ArenaMessages::PlaySound(const UWorld* World, const FString& Sound, const FTo& To)
{
	Call(World, To, TEXT("ClientPlaySound"), { FValue::Asset(Sound) });
}

void ArenaMessages::Write(const UWorld* World, const FString& Text, FName Type, const FTo& To)
{
	if (To.Who == FTo::EWho::All)
	{
		ArenaWebAdmin::Note(Text);
	}
	if (!Text.IsEmpty())
	{
		Call(World, To, TEXT("ClientMessage"), { FValue::Text(Text), FValue::Name(Type) });
		ForEachOwn(World, To, [&Text](AArenaPlayerController& Player) { Player.AddCenterMessage(Text, FLinearColor::White, 3.f); });
	}
}

void ArenaMessages::CountDown(const UWorld* World, int32 Seconds)
{
	Send(World, TEXT("UnrealGame.TimerMessage"), Seconds);
}

FString ArenaMessages::GetGameValue(const UWorld* World, const TCHAR* Property, int32 Index)
{
	const AArenaGameState* const Game = GetState(World);
	return Game ? ArenaSP::GetStockValue(USGameClassOf(Game->ModeId), Property, Index) : FString();
}

void ArenaMessages::AnnounceScore(const UWorld* World, int32 Team, int32 Points)
{
	const AArenaGameState* const Game = GetState(World);
	if (Game && (Team == 0 || Team == 1))
	{
		const int32 Lead = Game->TeamScores[Team] - Game->TeamScores[1 - Team], Before = Lead - Points;
		const bool bTakes = Points > 0 ? Before <= 0 && Lead > 0 : Lead == 1;
		const bool bIncreases = Points > 0 ? Before > 0 && Before <= 3 : Lead == 2;
		Announce(World, *GetGameValue(World, bTakes ? TEXT("TakeLeadName") : bIncreases ? TEXT("IncreaseLeadName") : TEXT("CaptureSoundName"), Team));
	}
}
