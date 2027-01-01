#pragma once

#include "CoreMinimal.h"
#include "ArenaVoiceCodec.h"

class UWorld;

/**
 * Voice chat at this computer: the microphone while a key to talk is held, and the voices of the others. Who hears whom is decided by
 * the server (Net/UE2ServerVoice, or one of UT2004's); how it is sent is in Net/UE2Voice.h.
 */
namespace ArenaVoice
{
	/** The player wants voice chat (UArenaUserSettings::bVoiceChat, UT2004's UseVoIP), and there is somebody at this computer. */
	OPENUT2K4_API bool IsEnabled();
	/** What he sends in: the choice for the Internet, or that for a local network. */
	OPENUT2K4_API EArenaVoiceCodec GetCodec(bool bLan);

	/** The keys to talk (PlayerController.bVoiceTalk). Several may be held. */
	OPENUT2K4_API void SetTalking(bool bTalk);
	OPENUT2K4_API bool IsTalking();
	/** What he has said since the last call, in whole frames. Call it every frame of the game: it is also what turns the microphone on and off. */
	OPENUT2K4_API void TakeFrames(EArenaVoiceCodec Codec, TArray<uint8>& OutFrames);

	/** A frame of somebody's voice, by his player id. Gain: 1, or less for one who is far away. */
	OPENUT2K4_API void Hear(UWorld* World, int32 PlayerId, EArenaVoiceCodec Codec, const uint8* Frame, float Gain = 1.f);
	/** The game is over, or left. */
	OPENUT2K4_API void Reset();

	/** For the HUD (LastPlayerIDTalking, LastVoiceGain): who was heard last, how loud the player himself is (0..1), and how many seconds ago. */
	OPENUT2K4_API bool GetLastHeard(int32& OutPlayerId, float& OutAgo);
	OPENUT2K4_API bool GetOwnLevel(float& OutLevel, float& OutAgo);
	/** Something about the microphone that the player should know; empty: nothing. */
	OPENUT2K4_API FString TakeNote();
}
