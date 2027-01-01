#pragma once

#include "CoreMinimal.h"
#include "../Net/UE2Server.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptCore.h"

#if OPENUT2K4_USCRIPT_ENABLED && OPENUT2K4_UE2SERVER_BUILD

class FUSServerGame;

/**
 * The script game server's other half (Docs/UnrealScript.md "Script game server"): its actors for those who have joined. FUE2Server has the connections,
 * channels and bandwidth; this says who is there, what of them somebody sees, and which of their values he gets, all by the script's own
 * "replication" blocks, so whatever classes a mod has are sent as UT2004's own are. The players' calls go to the script, and the script's to them.
 */
class FArenaScriptReplication
{
public:
	FArenaScriptReplication(FUE2Server& InServer, FUSServerGame& InGame);
	~FArenaScriptReplication();

	// ---- players ----
	/** GameInfo.PreLogin: whether he may come. */
	void PreLogin(const FUE2ServerConnection& Conn, const FString& Url, FString& OutFailCode, FString& OutFailText);
	/** GameInfo.Login and PostLogin: he is there. */
	void Joined(FUE2ServerConnection& Conn);
	void Left(const FUE2ServerConnection& Conn);
	/** He calls a function of an actor of his. */
	void Called(FUE2ServerConnection& Conn, int32 ActorId, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params);

	// ---- actors ----
	/** After the game's frame: who is there now, and whose values are due. */
	void Refresh(double Now);
	bool GetView(int32 ConnId, FVector3f& Out) const;
	bool IsRelevant(const FUE2SvActor& Actor, FUE2ServerConnection& Conn, const FVector3f& View, double Now);

	struct FItem
	{
		/** "Health", "TeamSymbols[1]" */
		const FString* Key = nullptr;
		FUSProperty* Prop = nullptr;
		int32 Element = 0;
		FUE2NetValue Value;
		/** What the client has of it without being told, when that is known. */
		bool bHasUsual = false;
		FUE2NetValue Usual;
		/** It goes on changing: a lost one isn't worth being waited for. */
		bool bMoves = false;
	};
	/** The values that somebody may have of an actor now. IsKnown: whether he has been sent that one before. */
	void Collect(const FUE2SvActor& Actor, FUE2ServerConnection& Conn, bool bOpening, TFunctionRef<bool(const FString&)> IsKnown, TArray<FItem>& Out);

	// ---- the script's side ----
	bool IsRemoteCall(FUSObject& Actor, FUSFunction& Function);
	void CallRemote(FUSObject& Actor, FUSFunction& Function, uint8* Parms);
	/** Actor.PlaySound: those hear it who are near. bOwned (PlayOwnedSound): but not he to whom it belongs, whose own game plays it. */
	void PlaySound(FUSObject& From, FUSObject& Sound, uint8 Slot, float Volume, bool bNoOverride, float Radius, float Pitch, bool bAttenuate, bool bOwned);
	/** The connection of a player's PlayerController, or null. */
	FUE2ServerConnection* ConnOf(const FUSObject* Player) const;
	/** The other way round: the PlayerController of a connection, or null. */
	FUSObject* GetFirstPlayer() const { return Players.Num() ? Players[0].Player : nullptr; }
	FUSObject* PlayerOf(int32 ConnId) const { const FRemote* const Its = FindPlayer(ConnId); return Its ? Its->Player : nullptr; }
	class FArenaScriptVoice& GetVoice() { return *Voice; }

private:
	struct FRemote
	{
		int32 ConnId = 0;
		FUSObject* Player = nullptr;
	};
	/** The values of a class, by the conditions under which they go out. */
	struct FGroup
	{
		FUSClass* Owner = nullptr;
		uint16 Condition = 0xFFFF;
		struct FValue
		{
			FString Key;
			FUSProperty* Prop = nullptr;
			int32 Element = 0;
		};
		TArray<FValue> Values;
	};
	const TArray<FGroup>& GetGroups(FUSClass* Class);

	FUE2SvActor* ActorFor(FUSObject& Its);
	FUSObject* ObjectOf(int32 ActorId) const { return Objects.FindRef(ActorId); }
	/** The player at the top of its owners, itself included: 0 if none of the joined ones. */
	int32 OwnerOf(const FUSObject* Its) const;
	const FRemote* FindPlayer(int32 ConnId) const { return Players.FindByPredicate([ConnId](const FRemote& Its) { return Its.ConnId == ConnId; }); }
	FUSObject* ViewerOf(const FRemote& Remote) const;
	/** What stands for an object on the way. */
	FUE2NetValue RefTo(const FUSObject* Its);
	FUE2NetValue ToNet(const FUSProperty& P, const uint8* Its);
	void FromNet(const FUSProperty& P, uint8* Its, const FUE2NetValue& Value, FUE2ServerConnection& Conn);
	FUSObject* Resolve(const FUE2ObjectRef& Ref, FUE2ServerConnection& Conn);
	void Gone(FUSObject& Its);

	TUniquePtr<class FArenaScriptVoice> Voice;
	FUE2Server& Server;
	FUSServerGame& Game;
	TArray<FRemote> Players;
	/** LevelInfo.Pauser, as the players know it. */
	const FUSObject* Pauser = nullptr;
	TMap<const FUSObject*, int32> Ids;
	TMap<int32, FUSObject*> Objects;
	/** Classes that nobody who joins has: their actors stay here. */
	TSet<const FUSClass*> Unknown;
	TMap<const FUSClass*, TArray<FGroup>> Groups;
	TMap<const FUSObject*, FUE2ObjectRef> Statics;
	struct FProps
	{
		FUSPropRef bNetInitial, bDemoRecording, bAlwaysRelevant, bOnlyRelevantToOwner, bOnlyOwnerSee, bTearOff, bBlockActors, NetUpdateTime, NetUpdateFrequency, NetPriority, AmbientSound,
			bUseCompressedPosition, Controller, Pawn, ViewTarget, bCollideActors;
	} P;
};

#endif
