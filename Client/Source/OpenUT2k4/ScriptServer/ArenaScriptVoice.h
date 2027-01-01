#pragma once

#include "CoreMinimal.h"
#include "../ArenaVoiceCodec.h"

class FArenaScriptReplication;
class FUE2Server;
class FUE2ServerConnection;
struct FUSObject;
class FUSServerGame;

/**
 * The channels, who is in them, who speaks on which and who ignores whom are kept by UT2004's scripts (UnrealVoiceReplicationInfo,
 * UnrealChatRoom, UnrealChatHandler). Here speech is only handed on, as Net/UE2ServerVoice.h does it for our own games; how it is sent: Net/UE2Voice.h.
 */
class FArenaScriptVoice
{
public:
	FArenaScriptVoice(FUE2Server& InServer, FUSServerGame& InGame, FArenaScriptReplication& InNet) : Server(InServer), Game(InGame), Net(InNet) {}
	~FArenaScriptVoice();

	/** OPENVOICE <codec>. It comes along with JOIN: answered as soon as the player is there. */
	void Open(FUE2ServerConnection& Conn, int32 Codec);
	void Received(FUE2ServerConnection& Conn, TConstArrayView<uint8> Data, bool bControl);
	void Left(int32 ConnId);
	void Tick();

private:
	struct FTalker
	{
		EArenaVoiceCodec Codec = EArenaVoiceCodec::None;
		/** How many frames they may send now: more than speech has isn't passed on. */
		double Allowance = 0.0;
		double AllowanceAt = 0.0;
		/** Whom they have been told about, by number (its player id), and whose frames they are ready for. */
		TMap<uint8, int32> Told;
		TSet<uint8> Ready;
	};
	FUSObject* InfoOf(int32 ConnId) const;
	FUSObject* RoomOf(const FUSObject& Info) const;
	bool IsMember(FUSObject& Room, FUSObject& Info) const;
	bool Hears(int32 Listener, FUSObject& TheirInfo, FUSObject& Room, int32 Speaker, FUSObject& SpeakersInfo) const;
	void Pass(int32 Speaker, FTalker& From, TConstArrayView<uint8> Frames);

	FUE2Server& Server;
	FUSServerGame& Game;
	FArenaScriptReplication& Net;
	TMap<int32, FTalker> Talkers;
	TMap<int32, int32> Asked;
	int64 FramesPassed = 0;
};
