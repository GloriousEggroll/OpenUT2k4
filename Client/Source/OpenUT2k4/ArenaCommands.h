#pragma once

#include "CoreMinimal.h"

class AArenaBotController;
class AArenaCharacter;
class AArenaONS_Vehicle;
class AController;
class APlayerState;

/**
 * What a player asks UT2004's game for by a key or its speech menu: the server functions of its PlayerController (ServerThrowWeapon,
 * ServerDropFlag, ServerPlayVehicleHorn, ServerTaunt, ServerSpeech). The same for the player at this computer and for those who have
 * joined (Net/UE2ServerWorld). On a server of UT2004 these are the server's.
 */
namespace ArenaCommands
{
	/** ServerThrowWeapon. False: this one can't be thrown now. The next best weapon is for the caller to choose. */
	OPENUT2K4_API bool ThrowWeapon(AController& Player);
	/** ServerDropFlag */
	OPENUT2K4_API void DropFlag(AController& Player);
	/** UnrealPlayer.PlayVehicleHorn */
	OPENUT2K4_API void PlayHorn(AController& Player, int32 Horn);
	/** ONSVehicle.ServerPlayHorn: the first horn of a player also calls a bot to a free seat. */
	OPENUT2K4_API void SoundHorn(AArenaONS_Vehicle& Vehicle, int32 Horn);
	/** UnrealPlayer.Taunt: a gesture. Pointing is the horn for who sits in a vehicle. */
	OPENUT2K4_API void Taunt(AController& Player, FName Gesture);
	/** TeamVoicePack.PlayerSpeech: a voice message of that player, and what bots of their team make of an order. */
	OPENUT2K4_API void Speak(AController& Player, FName Type, int32 Index, const FString& CallSign);
	/** UnrealPlayer.ServerShowPathToBase: a wisp flies ahead on the way to that team's base (255: to what Assault is about now). */
	OPENUT2K4_API void ShowPath(AController& Player, int32 Team);
	/** Controller.SendVoiceMessage: to one player, or (null) to all of the team or of the game. */
	OPENUT2K4_API void SendVoice(const APlayerState& Sender, const APlayerState* Recipient, FName Type, int32 Index, bool bToAll);
}
