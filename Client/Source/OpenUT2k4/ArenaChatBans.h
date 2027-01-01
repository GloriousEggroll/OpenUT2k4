#pragma once

#include "CoreMinimal.h"

class AArenaPlayerController;
class APlayerState;

/**
 * Whom a player doesn't want to hear (UnrealGame.UnrealPlayerChatManager): text, speech (the menu's calls) and voice, by player. The
 * player's own choices are kept by the others' player id (UArenaUserSettings::ChatRestrictions, UT2004's StoredChatRestrictions), so
 * they hold on every server. It is the server that keeps a message from somebody: a client tells it (ServerChatRestriction).
 */
namespace ArenaChatBans
{
	constexpr uint8 Text = 1;
	constexpr uint8 Speech = 2;
	constexpr uint8 Voice = 4;
	/** kept out of the player's own voice channel */
	constexpr uint8 Banned = 8;

	/** The player at this computer: may they choose about this one (not a bot, nor themselves), what have they chosen, and a change of it. */
	OPENUT2K4_API bool CanChoose(const APlayerState* Other);
	OPENUT2K4_API uint8 Get(const APlayerState* Other);
	OPENUT2K4_API void Set(const APlayerState* Other, uint8 Type, bool bOn);

	/** On another server: a new game; its ClientReceiveBan ("<player id> ESC <hash> ESC 0"). True: Out is to be told to the server. */
	OPENUT2K4_API void Reset();
	OPENUT2K4_API bool Receive(const FString& Info, int32& OutPlayerId, uint8& OutType);

	/** On our server: a player's ServerChatRestriction (Listener's player id on file is the key), and what becomes of a message. */
	OPENUT2K4_API void SetFor(const FString& ListenerId, const FString& SenderId, uint8 Type);
	OPENUT2K4_API void Forget(const FString& ListenerId);
	OPENUT2K4_API bool Hears(const APlayerState* Listener, const APlayerState* Sender, uint8 Type);
	/** The id of one of the players of our server (a person's; empty: a bot). */
	OPENUT2K4_API FString GetId(const APlayerState* Player);
}
