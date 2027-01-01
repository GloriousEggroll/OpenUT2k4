#pragma once

#include "CoreMinimal.h"
#include "../ArenaVoiceCodec.h"

class AArenaPlayerState;
class FUE2Server;
class FUE2ServerConnection;
class UWorld;

/**
 * Voice chat on our server: who has which number, which channels there are, who is in them and speaks on which, and to whom speech is
 * passed on. The rules are those of UT2004's scripts (UnrealVoiceReplicationInfo, TeamVoiceReplicationInfo, UnrealChatRoom,
 * UnrealTeamChatRoom and the Server... functions of PlayerController), whose client shows and commands it. How speech is sent: UE2Voice.h.
 *
 * Channels: 0 Public, 1 Local; in team games 2 and 3, Team of the red and of the blue; behind these one of each player's own, by player id.
 */
class FUE2ServerVoice
{
public:
	explicit FUE2ServerVoice(FUE2Server& InServer);
	~FUE2ServerVoice();

	/** VoiceChatRoom.EJoinChatResult, which are also the first messages of ChatRoomMessage. */
	enum class EResult : uint8 { Invalid, Member, NeedPassword, WrongPassword, Banned, Full, NotAllowed, Success };

	void Tick(UWorld& World, bool bTeams);
	void PlayerLeft(int32 ConnId, const AArenaPlayerState* Player);

	/** OPENVOICE */
	void Open(FUE2ServerConnection& Conn, int32 Codec);
	/** What came in on a client's voice channel. */
	void Received(FUE2ServerConnection& Conn, TConstArrayView<uint8> Data, bool bControl);

	// ---- the functions of a player's controller ----
	void ChangeMode(AArenaPlayerState& Player, bool bEnable);
	EResult Join(AArenaPlayerState& Player, int32 Channel, const FString& Password);
	void Leave(AArenaPlayerState& Player, int32 Channel);
	void Speak(AArenaPlayerState& Player, int32 Channel, const FString& Password);
	void SetPassword(AArenaPlayerState& Player, const FString& Password);
	/** ServerChatRestriction: whoever is banned leaves the player's own channel. */
	void Restricted(AArenaPlayerState& Player, const AArenaPlayerState& Other, uint8 Type);
	/** The player at this computer: "Speak Team", "Join <name> <password>", "SpeakLast" ... False: it is none of voice chat's commands. */
	bool HostCommand(const FString& Command);
	FString GetHostChannel() const;
	/** That of the server which this computer runs, if it does. */
	static FUE2ServerVoice* Get();

	// ---- what is told to the clients, and shown to the host ----
	bool IsEnabled() const { return bEnabled; }
	bool HasTeamChannels() const { return bTeamGame; }
	/** PublicMask, LocalMask, RedTeamMask, BlueTeamMask */
	int32 GetMask(int32 Channel) const { return Masks[Channel]; }
	int32 GetDefaultChannel() const { return bTeamGame ? 2 : 1; }
	float GetLocalRadius() const;
	bool AllowsPrivate() const { return bPrivate; }
	bool IsTeamOnly() const { return bTeamOnly; }
	/** VoiceID, VoiceMemberMask and ActiveChannel of a player's info. */
	struct FShown
	{
		uint8 Id = 255;
		int32 Members = 0;
		int32 Active = -1;
	};
	FShown GetShown(const AArenaPlayerState* Player) const;

private:
	struct FTalker
	{
		TWeakObjectPtr<AArenaPlayerState> Player;
		int32 ConnId = 0;
		uint8 Id = 255;
		/** They have voice chat on (AddVoiceChatter), and with it a channel of their own. */
		bool bChats = false;
		int32 Members = 0;
		int32 Active = -1;
		FString Password;
		int32 Team = -1;
		bool bSpectator = false;
		EArenaVoiceCodec Codec = EArenaVoiceCodec::None;
		/** ServerChangeVoiceChatMode: not more than ten times in ten seconds. */
		int32 Changes = 0;
		double ChangesUntil = 0.0;
		/** How many frames they may send now: more than speech has isn't passed on. */
		double Allowance = 0.0;
		double AllowanceAt = 0.0;
		/** (for the log) */
		FString HeardBy;
		double HeardAt = 0.0;
		/** Whom they have been told about, by number (its player id), and whose frames they are ready for. */
		TMap<uint8, int32> Told;
		TSet<uint8> Ready;
	};

	FTalker* Find(const AArenaPlayerState* Player);
	FTalker* FindByConn(int32 ConnId);
	/** The player whose own channel this is. */
	FTalker* OwnerOf(int32 Channel);
	int32 CountPublic() const { return bTeamGame ? 4 : 2; }
	bool Exists(int32 Channel);
	int32 TeamOf(int32 Channel);
	/** The mask of a channel, null if there is none. */
	int32* MaskOf(int32 Channel);
	bool IsMember(const FTalker& Its, int32 Channel);
	void AddMember(FTalker& Its, int32 Channel);
	void RemoveMember(FTalker& Its, int32 Channel);
	void RemoveChatter(FTalker& Its);
	void Tell(const FTalker& Its, int32 Message, int32 Channel, const FTalker* About = nullptr);
	void SetActive(FTalker& Its, int32 Channel);
	FString TitleOf(int32 Channel);
	int32 FindChannel(const FTalker& Its, const FString& Title);
	void BeginHost(FTalker& Host);
	void HostSpeak(FTalker& Host, const FString& Title);
	/** Hands frames of speech on to whoever may hear them. */
	void Pass(FTalker& From, TConstArrayView<uint8> Frames);
	bool Hears(const FTalker& Listener, const FTalker& From);

	FUE2Server& Server;
	TWeakObjectPtr<UWorld> World;
	TArray<FTalker> Talkers;
	/** OPENVOICE of those whose player isn't there yet: it comes along with JOIN. */
	TMap<int32, int32> Asked;
	int32 Masks[4] = {};
	bool bTeamGame = false;
	bool bEnabled = true;
	bool bLocal = true;
	bool bPrivate = true;
	bool bTeamOnly = false;
	float LocalRange = 1000.f;
	float Radius = 20.f;
	bool bHostBegun = false;
	/** What the host spoke on before (LastActiveChannel). */
	FString HostLast;
	int64 FramesPassed = 0;
};
