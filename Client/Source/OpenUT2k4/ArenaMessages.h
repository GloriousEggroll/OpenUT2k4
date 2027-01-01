#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtrTemplates.h"

class AActor;
class AController;
class APlayerState;
class UWorld;

/**
 * What UT2004's games tell their players, in our own games: the words of its message classes ("Killing spree!", "has the red flag!"), its
 * announcer, its countdowns. A game does that by calling functions of UT2004's PlayerController. For the player at this computer UT2004's
 * own scripts carry the call out (UArenaScriptHUD::Call), who has joined a hosted game gets it over the network, and their client does
 * (UE2ServerHooks::Call). On a server of UT2004 the server calls them, and nothing here does anything.
 *
 * Without the scripts our own words remain (AArenaGameMode::BroadcastCenterMessage, AArenaPlayerController::AddLocalMessage ...). They
 * keep quiet while the scripts speak (IsUsed).
 */
namespace ArenaMessages
{
	/** A parameter of such a function. */
	struct FValue
	{
		enum class EKind : uint8
		{
			None, Bool, Byte, Int, Float, Name, Text,
			/** As "X,Y,Z" in String. */
			Vector,
			/** A class or a sound, by its path. */
			Asset,
			/** The TeamInfo of team 0 or 1. */
			Team,
			/** What stands for one of our actors: a player's info, a power node, an objective. */
			Actor,
		};

		EKind Kind = EKind::None;
		double Number = 0.0;
		FString String;
		TWeakObjectPtr<const AActor> Its;

		static FValue Bool(bool bValue) { return Of(EKind::Bool, bValue ? 1.0 : 0.0); }
		static FValue Byte(int32 Value) { return Of(EKind::Byte, Value); }
		static FValue Int(int32 Value) { return Of(EKind::Int, Value); }
		static FValue Float(float Value) { return Of(EKind::Float, Value); }
		static FValue Vector(const FVector& Value) { return Of(EKind::Vector, 0.0, FString::Printf(TEXT("%f,%f,%f"), Value.X, Value.Y, Value.Z)); }
		FVector AsVector() const
		{
			TArray<FString> Parts;
			String.ParseIntoArray(Parts, TEXT(","));
			return Parts.Num() == 3 ? FVector(FCString::Atod(*Parts[0]), FCString::Atod(*Parts[1]), FCString::Atod(*Parts[2])) : FVector::ZeroVector;
		}
		static FValue Name(FName Value) { return Of(EKind::Name, 0.0, Value.ToString()); }
		static FValue Text(const FString& Value) { return Of(EKind::Text, 0.0, Value); }
		static FValue Asset(const FString& Path) { return Of(EKind::Asset, 0.0, Path); }
		static FValue Team(int32 Index) { return Of(EKind::Team, Index); }
		OPENUT2K4_API static FValue Actor(const AActor* Actor);

	private:
		static FValue Of(EKind Kind, double Number, const FString& String = FString())
		{
			FValue Value;
			Value.Kind = Kind;
			Value.Number = Number;
			Value.String = String;
			return Value;
		}
	};

	/** Whom a game tells it: everybody, if nothing is said. */
	struct FTo
	{
		static FTo One(const AController* Player) { return { EWho::One, Player, -1 }; }
		static FTo Others(const AController* But) { return { EWho::Others, But, -1 }; }
		static FTo OfTeam(int32 Team) { return { EWho::Team, nullptr, Team }; }
		bool Includes(const AController& Player) const;

		enum class EWho : uint8 { All, One, Others, Team };
		EWho Who = EWho::All;
		const AController* Player = nullptr;
		int32 Team = -1;
	};

	/** UT2004's scripts tell the player at this computer what happens: our own words are not needed. */
	OPENUT2K4_API bool IsUsed(const UWorld* World);
	/** Those who can be told something: no bots. */
	OPENUT2K4_API void ForEachPlayer(const UWorld* World, TFunctionRef<void(const AController&)> Do);

	/** Calls a function of UT2004's PlayerController for each of them. */
	OPENUT2K4_API void Call(const UWorld* World, const FTo& To, const TCHAR* Function, const TArray<FValue>& Values);
	/** ReceiveLocalizedMessage: a message class with its switch, the two players and the object that it speaks of. */
	OPENUT2K4_API void Send(const UWorld* World, const TCHAR* Class, int32 Switch = 0, const APlayerState* First = nullptr, const APlayerState* Second = nullptr,
		const FValue& About = FValue(), const FTo& To = FTo());
	/** PlayStatusAnnouncement: the announcer's word of that name. */
	OPENUT2K4_API void Announce(const UWorld* World, FName Word, const FTo& To = FTo(), int32 Level = 1);
	/** QueueAnnouncement: the same after what he is saying (the order of Assault). Priority is AnnouncerQueueManager's EAPriority. */
	OPENUT2K4_API void Queue(const UWorld* World, FName Word, const FTo& To = FTo(), uint8 Priority = 0, uint8 Switch = 0);
	/** ClientPlaySound */
	OPENUT2K4_API void PlaySound(const UWorld* World, const FString& Sound, const FTo& To = FTo());
	/** ClientMessage: what a map or a mutator says. Shown without the scripts, too. */
	OPENUT2K4_API void Write(const UWorld* World, const FString& Text, FName Type = NAME_None, const FTo& To = FTo());
	/** UnrealGame.TimerMessage: "5..." with the number spoken. */
	OPENUT2K4_API void CountDown(const UWorld* World, int32 Seconds);

	/** A value of the defaults of the game's class in UT2004 (EndGameSoundName, TakeLeadName, DeathMessageClass ...). */
	OPENUT2K4_API FString GetGameValue(const UWorld* World, const TCHAR* Property, int32 Index = 0);
	/**
	 * TeamGame.AnnounceScore: "Red team scores", "takes the lead", "increases their lead". The scores are those after it; with Points it
	 * goes by the rule of Bombing Run, where a goal counts more than one.
	 */
	OPENUT2K4_API void AnnounceScore(const UWorld* World, int32 Team, int32 Points = 0);
}
