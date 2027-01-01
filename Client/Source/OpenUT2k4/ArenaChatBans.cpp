#include "ArenaChatBans.h"
#include "ArenaPlayerController.h"
#include "ArenaPlayerState.h"
#include "ArenaUserSettings.h"
#include "Net/UE2NetPlay.h"
#include "Net/UE2Server.h"
#include "Net/UE2ServerPlayer.h"
#include "Net/UE2ServerWorld.h"
#include "OpenUT2k4.h"

namespace ArenaChatBansLocal
{
	/** On another server: the ids of its players */
	static TMap<int32, FString> Known;
	/** On ours: "<listener>|<sender>" */
	static TMap<FString, uint8> Kept;

	uint8 GetStored(const FString& Id)
	{
		const UArenaUserSettings* const U = UArenaUserSettings::Get();
		if (!U || Id.IsEmpty())
		{
			return 0;
		}
		for (const FString& Entry : U->ChatRestrictions)
		{
			FString Whose, Type;
			if (Entry.Split(TEXT("|"), &Whose, &Type) && Whose == Id)
			{
				return uint8(FCString::Atoi(*Type));
			}
		}
		return 0;
	}

	bool IsLocal(const APlayerState* Player)
	{
		const APlayerController* const C = Player ? Cast<APlayerController>(Player->GetOwningController()) : nullptr;
		return C && C->IsLocalController();
	}

	FString GetAnyId(const APlayerState* Other)
	{
		if (!Other || Other->IsABot() || IsLocal(Other))
		{
			return FString();
		}
		if (FUE2NetPlay::Get())
		{
			const FString* const Id = Known.Find(Other->GetPlayerId());
			return Id ? *Id : FString();
		}
		return ArenaChatBans::GetId(Other);
	}
}

using namespace ArenaChatBansLocal;

bool ArenaChatBans::CanChoose(const APlayerState* Other)
{
	return !GetAnyId(Other).IsEmpty();
}

uint8 ArenaChatBans::Get(const APlayerState* Other)
{
	return GetStored(GetAnyId(Other));
}

void ArenaChatBans::Set(const APlayerState* Other, uint8 Type, bool bOn)
{
	UArenaUserSettings* const U = UArenaUserSettings::Get();
	const FString Id = GetAnyId(Other);
	UE_LOG(LogOpenUT2k4, Log, TEXT("Chat: restriction %d of player %d %s%s"), Type, Other ? Other->GetPlayerId() : -1, bOn ? TEXT("on") : TEXT("off"), Id.IsEmpty() ? TEXT(" (their id isn't known)") : TEXT(""));
	if (!U || Id.IsEmpty())
	{
		return;
	}
	const uint8 Now = bOn ? GetStored(Id) | Type : GetStored(Id) & ~Type;
	U->ChatRestrictions.RemoveAll([&Id](const FString& Entry) { return Entry.StartsWith(Id + TEXT("|")); });
	if (Now)
	{
		U->ChatRestrictions.Add(FString::Printf(TEXT("%s|%d"), *Id, Now));
	}
	U->Save();
	if (FUE2NetPlay* const Net = FUE2NetPlay::Get())
	{
		Net->RestrictChat(Other->GetPlayerId(), Now);
	}
}

void ArenaChatBans::Reset()
{
	Known.Reset();
}

bool ArenaChatBans::Receive(const FString& Info, int32& OutPlayerId, uint8& OutType)
{
	TArray<FString> Parts;
	Info.ParseIntoArray(Parts, TEXT("\x1b"), false);
	if (Parts.Num() < 2 || // (the last ESC, short of a colour, doesn't outlive the reading of the string)
		 Parts[1].IsEmpty() || Parts[1].Contains(TEXT("|")) || Parts[1].Len() > 64)
	{
		return false;
	}
	OutPlayerId = FCString::Atoi(*Parts[0]);
	Known.Add(OutPlayerId, Parts[1]);
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Chat: the id of player %d has arrived"), OutPlayerId);
	OutType = GetStored(Parts[1]);
	return OutType != 0;
}

void ArenaChatBans::SetFor(const FString& ListenerId, const FString& SenderId, uint8 Type)
{
	if (ListenerId.IsEmpty() || SenderId.IsEmpty())
	{
		return;
	}
	const FString Key = ListenerId + TEXT("|") + SenderId;
	if (Type == 0)
	{
		Kept.Remove(Key);
	}
	else
	{
		Kept.Add(Key, Type);
	}
}

void ArenaChatBans::Forget(const FString& ListenerId)
{
	for (auto It = Kept.CreateIterator(); It; ++It)
	{
		if (It.Key().StartsWith(ListenerId + TEXT("|")))
		{
			It.RemoveCurrent();
		}
	}
}

FString ArenaChatBans::GetId(const APlayerState* Player)
{
	if (!Player || Player->IsABot() || !UE2ServerHooks::IsHosting())
	{
		return FString();
	}
	const AController* const C = Player->GetOwningController();
	if (const AUE2RemoteController* const Remote = Cast<AUE2RemoteController>(C))
	{
		return ArenaHost::GetUE2PlayerId(Remote->ConnId);
	}
	return Cast<AArenaPlayerController>(C) ? ArenaHost::GetOwnPlayerId() : FString();
}

bool ArenaChatBans::Hears(const APlayerState* Listener, const APlayerState* Sender, uint8 Type)
{
	if (!Listener || !Sender || Listener == Sender || Sender->IsABot())
	{
		return true;
	}
	const FString From = GetId(Sender);
	if (From.IsEmpty())
	{
		return true;
	}
	if (IsLocal(Listener))
	{
		return (GetStored(From) & Type) == 0;
	}
	const uint8* const Its = Kept.Find(GetId(Listener) + TEXT("|") + From);
	return !Its || (*Its & Type) == 0;
}
