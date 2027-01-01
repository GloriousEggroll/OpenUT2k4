#pragma once

#include "CoreMinimal.h"

class AArenaGameMode;
class APlayerState;
class UWorld;

/**
 * Who may run a game that we host, and what they can do there: UT2004's AccessControlIni, xAdminUser, xAdminGroup, AdminBase and AdminIni.
 * A player logs in with "adminlogin [name] <password>" and then says "admin <command>"; the web page (ArenaWebAdmin) knows the same people.
 * The player at the host's own computer needs no login. Unlike UT2004 there is no "Admin" with the password "Admin" that nobody has asked for:
 * without a password (Host Game, or AdminPassword of the server's ini) and without users nobody gets in.
 */
namespace ArenaAdmin
{
	/** xAdminGroup */
	struct FGroup
	{
		FString Name;
		/** "Kp|Kb|M": a whole class of rights (K, M, A, G, X), or single ones. */
		FString Privileges;
		int32 SecurityLevel = 0;
		/** (Whoever is in the group "Admin" may do everything.) */
		bool IsMaster() const { return Name.Equals(TEXT("Admin"), ESearchCase::IgnoreCase); }
	};

	/** xAdminUser */
	struct FUser
	{
		FString Name;
		/** Salted and hashed; as it was typed only if somebody has written it into the file themselves. */
		FString Password;
		FString Privileges;
		TArray<FString> Groups;
		TArray<FString> ManagedGroups;
		bool Can(const TCHAR* Privilege) const;
		bool IsMaster() const;
		/** Theirs and those of their groups. */
		FString GetMerged() const;
		int32 GetSecurityLevel() const;
	};

	OPENUT2K4_API TArray<FUser>& GetUsers();
	OPENUT2K4_API TArray<FGroup>& GetGroups();
	OPENUT2K4_API FUser* FindUser(const FString& Name);
	OPENUT2K4_API FGroup* FindGroup(const FString& Name);
	OPENUT2K4_API void SetPassword(FUser& User, const FString& Password);
	/** Writes them to Admins.ini (in the format of UT2004's xAdmin.ini). */
	OPENUT2K4_API bool Save();
	/** xAdminUserList: whom this one may change. */
	OPENUT2K4_API bool CanManage(const FUser& Who, const FUser& Whom);

	/** The password of the host for the one administrator that is in no file. Not part of any URL, since those are logged. */
	OPENUT2K4_API void SetHostLogin(const FString& Name, const FString& Password);
	/** ValidLogin: that user; the one of SetHostLogin may do everything. */
	OPENUT2K4_API TOptional<FUser> CheckLogin(const FString& Name, const FString& Password);

	/** PlayerController.ServerAdminLogin: "[name] <password>". */
	OPENUT2K4_API void Login(APlayerState& Player, const FString& CommandLine);
	OPENUT2K4_API void Logout(APlayerState& Player);
	OPENUT2K4_API bool IsAdmin(const APlayerState* Player);
	/** PlayerController.Admin: a command of theirs. The answers go to their console. */
	OPENUT2K4_API void Command(APlayerState& Player, const FString& Line);
	/** The same for somebody who is not in the game: the answers are returned. */
	OPENUT2K4_API TArray<FString> Run(UWorld* World, const FUser& Who, const FString& Line, APlayerState* Player = nullptr);

	/** GameConfigSet: a setting of the game, by its name in UT2004 ("GoalScore"). */
	struct FSetting
	{
		const TCHAR* Name;
		const TCHAR* Text;
		const TCHAR* Group;
		/** Option of our match URL. */
		const TCHAR* Option;
		bool bCheck;
		int32 Min, Max;
		/** PlayInfo: whose groups have less (FUser::GetSecurityLevel) can't change it. */
		int32 SecurityLevel = 0;
		/** Kinds of game that have it ("AS"); null: all. */
		const TCHAR* Mode = nullptr;
	};
	OPENUT2K4_API TConstArrayView<FSetting> GetSettings();
	/** What it is now, or will be from the next map on; for another kind of game ("CTF"): when that is played next. */
	OPENUT2K4_API FString GetSetting(const AArenaGameMode& Game, const FSetting& Setting, const FString& ModeId = FString());
	OPENUT2K4_API bool ChangeSetting(const AArenaGameMode& Game, const FSetting& Setting, const FString& Value, const FString& ModeId = FString());

	/** Options of the match that the next map gets in place of the present ones. */
	OPENUT2K4_API TMap<FString, FString>& GetNextOptions();
	OPENUT2K4_API void ApplyNextOptions(AArenaGameMode& Game);
	/** A map ("DM-Rankin?game=...?mutator=..."; "?restart": this one again). False: there is none of that name. */
	OPENUT2K4_API bool Travel(AArenaGameMode& Game, const FString& URL);
	OPENUT2K4_API bool TravelNext(AArenaGameMode& Game);
	OPENUT2K4_API FString GetMap(const AArenaGameMode& Game);
	/** The maps that are played one after another. */
	OPENUT2K4_API TArray<FString> GetRotation(const AArenaGameMode& Game);
	OPENUT2K4_API void SetRotation(AArenaGameMode& Game, const TArray<FString>& Maps);

	/** MaplistManager, MaplistRecord: the lists of maps of one kind of game. They are kept in AccessLists.ini, once somebody has changed them. */
	struct FMapList
	{
		FString Title;
		TArray<FString> Maps;
	};
	struct FMapLists
	{
		TArray<FMapList> Lists;
		int32 Active = 0;
	};
	OPENUT2K4_API FMapLists& GetMapLists(const AArenaGameMode& Game, const FString& ModeId);
	/** ApplyMapList: from now on that one is played. */
	OPENUT2K4_API void UseMapList(AArenaGameMode& Game, const FString& ModeId, int32 Index);
	/** What a server starts with: the list that somebody has chosen in an earlier run (none: false). */
	OPENUT2K4_API bool GetSavedRotation(const FString& ModeId, TArray<FString>& OutMaps, FString& OutTitle);

	/** AccessControl.IPPolicies: "ACCEPT;*", "DENY;10.0.0.*"; the last one that fits an address counts. */
	OPENUT2K4_API TArray<FString>& GetIPPolicies();
	OPENUT2K4_API bool IsAddressAllowed(const FString& Address);
	/** Writes the map lists and the policies. */
	OPENUT2K4_API bool SaveLists();
	/** All that can be played in that kind of game ("CTF"; empty: the present one). */
	OPENUT2K4_API TArray<FString> GetMaps(const AArenaGameMode& Game, const FString& ModeId = FString());

	/** DeathMatch.ForceAddBot, KillBots, MinPlayers. How many came or went. */
	OPENUT2K4_API int32 AddBots(AArenaGameMode& Game, int32 Num, const FString& Name = FString());
	OPENUT2K4_API int32 RemoveBots(AArenaGameMode& Game, int32 Num, const FString& Mask = FString());

	/** AccessControl.KickPlayer, BanPlayer. False for an administrator, a bot, and who sits at the host's computer. */
	enum class EKick : uint8 { Kick, Session, Ban };
	OPENUT2K4_API bool Kick(const APlayerState& Player, EKick How);
	OPENUT2K4_API bool IsSessionBanned(const FString& PlayerId);
	OPENUT2K4_API TArray<FString>& GetSessionBans();

	/** AdminBase.MaskedCompare: "*", "*end", "start*", "*within*" or all of it. */
	OPENUT2K4_API bool Matches(const FString& Text, const FString& Mask);
}
