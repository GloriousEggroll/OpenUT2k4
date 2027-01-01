#include "UE2ServerVoice.h"

#include "UE2Server.h"
#include "UE2ServerConnection.h"
#include "UE2NetLog.h"
#include "UE2Voice.h"
#include "../ArenaChatBans.h"
#include "../ArenaGameMode.h"
#include "../ArenaMessages.h"
#include "../ArenaPlayerState.h"
#include "../ArenaSPData.h"
#include "../ArenaUserSettings.h"
#include "../ArenaVoice.h"
#include "../OpenUT2k4.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"

namespace UE2ServerVoiceLocal
{
	FUE2ServerVoice* Running = nullptr;

	/** ChatRoomMessage.ChatRoomString */
	enum EMessage { NoChannel = 0, Left = 8, Speaking = 9, NotSpeaking = 10, SomebodyJoined = 11, SomebodyLeft = 12, HasBanned = 13, NotEnabled = 15 };

	constexpr int32 FirstTeamChannel = 2;
	/** The scripts take a mask with its highest bit set for an empty one: that number is given to nobody. */
	constexpr int32 MaxNumbers = UE2Voice::MaxTalkers - 1;
	/** Speech comes in at up to 50 frames a second; an original client begins with the last five seconds of its microphone. */
	constexpr double FramesPerSecond = 60.0;
	constexpr double MostFrames = 500.0;

	bool Stock(const TCHAR* Class, const TCHAR* Property, bool bElse)
	{
		const FString Value = ArenaSP::GetStockValue(Class, Property);
		return Value.IsEmpty() ? bElse : Value.ToBool();
	}

	float StockNumber(const TCHAR* Property, float Else)
	{
		const FString Value = ArenaSP::GetStockValue(TEXT("UnrealGame.UnrealVoiceReplicationInfo"), Property);
		return Value.IsEmpty() ? Else : FCString::Atof(*Value);
	}

	/** Where somebody is, for the local channel. */
	bool PlaceOf(const AArenaPlayerState* Player, FVector& Out)
	{
		const AController* const Controller = Player ? Player->GetOwningController() : nullptr;
		const APawn* const Pawn = Controller ? Controller->GetPawn() : nullptr;
		if (Pawn)
		{
			Out = Pawn->GetActorLocation();
		}
		return Pawn != nullptr;
	}
}

using namespace UE2ServerVoiceLocal;

FUE2ServerVoice::FUE2ServerVoice(FUE2Server& InServer)
	: Server(InServer)
{
	const TCHAR* const Class = TEXT("UnrealGame.UnrealVoiceReplicationInfo");
	bEnabled = Stock(Class, TEXT("bEnableVoiceChat"), true);
	bLocal = Stock(Class, TEXT("bAllowLocalBroadcast"), true);
	LocalRange = StockNumber(TEXT("LocalBroadcastRange"), LocalRange);
	Radius = StockNumber(TEXT("DefaultBroadcastRadius"), Radius);
	bPrivate = Stock(TEXT("UnrealGame.UnrealMPGameInfo"), TEXT("bAllowPrivateChat"), true);
	Running = this;
	bTeamOnly = !Stock(TEXT("UnrealGame.TeamGame"), TEXT("bAllowNonTeamChat"), false);
}

FUE2ServerVoice* FUE2ServerVoice::Get()
{
	return Running;
}

FString FUE2ServerVoice::GetHostChannel() const
{
	const FTalker* const Host = Talkers.FindByPredicate([](const FTalker& Its) { return Its.ConnId == 0; });
	return Host && Host->Active >= 0 ? const_cast<FUE2ServerVoice*>(this)->TitleOf(Host->Active) : FString();
}

FUE2ServerVoice::~FUE2ServerVoice()
{
	Running = Running == this ? nullptr : Running;
	if (bHostBegun)
	{
		ArenaVoice::Reset();
	}
	if (FramesPassed > 0)
	{
		UE_LOG(LogUE2Net, Log, TEXT("UE2Server: voice chat, %lld frames passed on"), FramesPassed);
	}
}

float FUE2ServerVoice::GetLocalRadius() const
{
	return bLocal ? FMath::Min(LocalRange, FMath::Clamp(Radius, 10.f, 1000.f)) : 0.f;
}

// =================================================================================================
// Players and channels
// =================================================================================================

FUE2ServerVoice::FTalker* FUE2ServerVoice::Find(const AArenaPlayerState* Player)
{
	return Player ? Talkers.FindByPredicate([Player](const FTalker& Its) { return Its.Player == Player; }) : nullptr;
}

FUE2ServerVoice::FTalker* FUE2ServerVoice::FindByConn(int32 ConnId)
{
	return Talkers.FindByPredicate([ConnId](const FTalker& Its) { return Its.ConnId == ConnId; });
}

FUE2ServerVoice::FShown FUE2ServerVoice::GetShown(const AArenaPlayerState* Player) const
{
	const FTalker* const Its = const_cast<FUE2ServerVoice*>(this)->Find(Player);
	return Its ? FShown { Its->Id, Its->Members, Its->Active } : FShown();
}

FUE2ServerVoice::FTalker* FUE2ServerVoice::OwnerOf(int32 Channel)
{
	const int32 PlayerId = Channel - CountPublic();
	return PlayerId < 0 ? nullptr : Talkers.FindByPredicate([PlayerId](const FTalker& Its)
	{
		return Its.bChats && Its.Player.IsValid() && Its.Player->GetPlayerId() == PlayerId;
	});
}

bool FUE2ServerVoice::Exists(int32 Channel)
{
	return bEnabled && Channel >= 0 && (Channel == 1 ? bLocal : Channel < CountPublic() || OwnerOf(Channel) != nullptr);
}

int32 FUE2ServerVoice::TeamOf(int32 Channel)
{
	if (Channel < CountPublic())
	{
		return Channel < FirstTeamChannel ? 255 : Channel - FirstTeamChannel;
	}
	const FTalker* const Owner = OwnerOf(Channel);
	return Owner && bTeamGame && !Owner->bSpectator && Owner->Team >= 0 ? Owner->Team : 255;
}

int32* FUE2ServerVoice::MaskOf(int32 Channel)
{
	if (!Exists(Channel))
	{
		return nullptr;
	}
	FTalker* const Owner = OwnerOf(Channel);
	return Channel < CountPublic() ? &Masks[Channel] : Owner ? &Owner->Members : nullptr;
}

bool FUE2ServerVoice::IsMember(const FTalker& Its, int32 Channel)
{
	const int32* const Mask = Its.Id < MaxNumbers ? MaskOf(Channel) : nullptr;
	return Mask && (*Mask & (1 << Its.Id)) != 0;
}

void FUE2ServerVoice::Tell(const FTalker& Its, int32 Message, int32 Channel, const FTalker* About)
{
	const AController* const Controller = Its.Player.IsValid() ? Its.Player->GetOwningController() : nullptr;
	if (Controller)
	{
		ArenaMessages::Call(World.Get(), ArenaMessages::FTo::One(Controller), TEXT("ChatRoomMessage"),
			{ ArenaMessages::FValue::Byte(Message), ArenaMessages::FValue::Int(Channel), ArenaMessages::FValue::Actor(About ? About->Player.Get() : nullptr) });
	}
}

void FUE2ServerVoice::AddMember(FTalker& Its, int32 Channel)
{
	int32* const Mask = MaskOf(Channel);
	if (!Mask || Its.Id >= MaxNumbers || IsMember(Its, Channel))
	{
		return;
	}
	for (const FTalker& Other : Talkers)
	{
		if (IsMember(Other, Channel))
		{
			Tell(Other, SomebodyJoined, Channel, &Its);
		}
	}
	*Mask |= 1 << Its.Id;
}

void FUE2ServerVoice::RemoveMember(FTalker& Its, int32 Channel)
{
	if (!IsMember(Its, Channel))
	{
		return;
	}
	*MaskOf(Channel) &= ~(1 << Its.Id);
	for (const FTalker& Other : Talkers)
	{
		if (IsMember(Other, Channel))
		{
			Tell(Other, SomebodyLeft, Channel, &Its);
		}
	}
}

void FUE2ServerVoice::SetActive(FTalker& Its, int32 Channel)
{
	if (Its.ConnId == 0)
	{
		HostLast = Its.Active >= 0 ? TitleOf(Its.Active) : FString();
	}
	Its.Active = Channel;
	const AController* const Controller = Its.Player.IsValid() ? Its.Player->GetOwningController() : nullptr;
	if (Controller)
	{
		ArenaMessages::Call(World.Get(), ArenaMessages::FTo::One(Controller), TEXT("ClientSetActiveRoom"), { ArenaMessages::FValue::Int(Channel) });
	}
}

void FUE2ServerVoice::RemoveChatter(FTalker& Its)
{
	// UnrealVoiceReplicationInfo.RemoveVoiceChannel
	Its.Active = -1;
	for (int32 Channel = 0; Channel < CountPublic(); ++Channel)
	{
		RemoveMember(Its, Channel);
	}
	const int32 Own = Its.bChats && Its.Player.IsValid() ? CountPublic() + Its.Player->GetPlayerId() : -1;
	for (FTalker& Other : Talkers)
	{
		if (&Other != &Its && Other.Player.IsValid())
		{
			RemoveMember(Its, CountPublic() + Other.Player->GetPlayerId());
			if (Own >= 0 && Other.Active == Own)
			{
				SetActive(Other, -1);
			}
		}
	}
	Its.bChats = false;
	Its.Members = 0;
}

// =================================================================================================
// What players ask for (PlayerController)
// =================================================================================================

void FUE2ServerVoice::ChangeMode(AArenaPlayerState& Player, bool bEnable)
{
	FTalker* const Its = Find(&Player);
	const double Now = FPlatformTime::Seconds();
	if (!Its)
	{
		return;
	}
	if (Now > Its->ChangesUntil)
	{
		Its->Changes = 0;
		Its->ChangesUntil = Now + 10.0;
	}
	if (Its->Changes++ > 10)
	{
		return;
	}
	if (!bEnable)
	{
		RemoveChatter(*Its);
	}
	else if (!bEnabled)
	{
		Tell(*Its, NotEnabled, -1);
	}
	else if (!Its->bChats && !Its->bSpectator && Its->Id < MaxNumbers)
	{
		// (a player is always in their own channel)
		Its->bChats = true;
		Its->Members = 1 << Its->Id;
	}
}

FUE2ServerVoice::EResult FUE2ServerVoice::Join(AArenaPlayerState& Player, int32 Channel, const FString& Password)
{
	FTalker* const Its = Find(&Player);
	if (!Its || !Exists(Channel))
	{
		return EResult::Invalid;
	}
	const FTalker* const Owner = OwnerOf(Channel);
	const int32 Team = Its->bSpectator || !bTeamGame ? -1 : Its->Team;
	const EResult Result = [&]
	{
		if (bTeamGame)
		{
			// TeamVoiceReplicationInfo.JoinChannelAt
			if (Team < 0)
			{
				return EResult::Invalid;
			}
			const bool bOfTeam = Channel >= FirstTeamChannel && Channel < CountPublic();
			if (TeamOf(Channel) != Team && (bOfTeam || (bTeamOnly && Channel > CountPublic())))
			{
				return EResult::NotAllowed;
			}
		}
		// UnrealChatRoom.JoinChannel
		if (IsMember(*Its, Channel))
		{
			return EResult::Member;
		}
		if (Owner && !Owner->Password.IsEmpty() && !Password.Equals(Owner->Password, ESearchCase::CaseSensitive))
		{
			return Password.IsEmpty() ? EResult::NeedPassword : EResult::WrongPassword;
		}
		if (Owner && !ArenaChatBans::Hears(Owner->Player.Get(), &Player, ArenaChatBans::Banned))
		{
			return EResult::Banned;
		}
		if (Its->bSpectator || Its->Id >= MaxNumbers || (Owner && !bPrivate))
		{
			return EResult::NotAllowed;
		}
		return EResult::Success;
	}();
	if (Result == EResult::NeedPassword || Result == EResult::WrongPassword)
	{
		const AController* const Controller = Player.GetOwningController();
		if (Controller)
		{
			ArenaMessages::Call(World.Get(), ArenaMessages::FTo::One(Controller), TEXT("ClientOpenMenu"),
				{ ArenaMessages::FValue::Text(TEXT("GUI2K4.UT2K4ChatPassword")), ArenaMessages::FValue::Bool(false), ArenaMessages::FValue::Text(TitleOf(Channel)),
					ArenaMessages::FValue::Text(Result == EResult::NeedPassword ? TEXT("NEEDPW") : TEXT("WRONGPW")) });
		}
		return Result;
	}
	if (Result == EResult::Success)
	{
		AddMember(*Its, Channel);
	}
	if (Channel > CountPublic())
	{
		Tell(*Its, int32(Result), Channel);
	}
	return Result;
}

void FUE2ServerVoice::Leave(AArenaPlayerState& Player, int32 Channel)
{
	FTalker* const Its = Find(&Player);
	if (!Its)
	{
		return;
	}
	if (!bEnabled)
	{
		Tell(*Its, NotEnabled, -1);
		return;
	}
	if (OwnerOf(Channel) == Its || !IsMember(*Its, Channel))
	{
		return;
	}
	if (Its->Active == Channel)
	{
		if (Its->ConnId == 0)
		{
			HostLast = TitleOf(Channel);
		}
		Its->Active = -1; // (their client has done that itself)
	}
	RemoveMember(*Its, Channel);
	if (Channel > CountPublic())
	{
		Tell(*Its, Left, Channel);
	}
}

void FUE2ServerVoice::Speak(AArenaPlayerState& Player, int32 Channel, const FString& Password)
{
	FTalker* const Its = Find(&Player);
	if (!Its)
	{
		return;
	}
	if (!Exists(Channel))
	{
		Tell(*Its, bEnabled ? NoChannel : NotEnabled, bEnabled ? Channel : -1);
		return;
	}
	if (!IsMember(*Its, Channel) && Join(Player, Channel, Password) != EResult::Success)
	{
		return;
	}
	if (Its->Active == Channel)
	{
		Tell(*Its, NotSpeaking, Channel);
		SetActive(*Its, -1);
	}
	else
	{
		Tell(*Its, Speaking, Channel);
		SetActive(*Its, Channel);
	}
}

void FUE2ServerVoice::SetPassword(AArenaPlayerState& Player, const FString& Password)
{
	if (FTalker* const Its = Find(&Player))
	{
		Its->Password = Password.Left(64);
	}
}

void FUE2ServerVoice::Restricted(AArenaPlayerState& Player, const AArenaPlayerState& Other, uint8 Type)
{
	FTalker* const Its = Find(&Player);
	FTalker* const Who = Find(&Other);
	const int32 Own = CountPublic() + Player.GetPlayerId();
	if (Its && Who && Its != Who && (Type & ArenaChatBans::Banned) && IsMember(*Who, Own))
	{
		Tell(*Its, HasBanned, -1, Who);
		RemoveMember(*Who, Own);
		if (Who->Active == Own)
		{
			SetActive(*Who, -1);
		}
	}
}

// =================================================================================================
// The player at this computer
// =================================================================================================

FString FUE2ServerVoice::TitleOf(int32 Channel)
{
	if (const FTalker* const Owner = OwnerOf(Channel))
	{
		return Owner->Player->GetPlayerName();
	}
	return Channel == 0 ? TEXT("Public") : Channel == 1 ? TEXT("Local") : TEXT("Team");
}

int32 FUE2ServerVoice::FindChannel(const FTalker& Its, const FString& Title)
{
	if (bTeamGame && Title.Equals(TEXT("Team"), ESearchCase::IgnoreCase))
	{
		return Its.Team >= 0 && !Its.bSpectator ? FirstTeamChannel + Its.Team : -1;
	}
	for (int32 Channel = 0; Channel < FirstTeamChannel; ++Channel)
	{
		if (TitleOf(Channel).Equals(Title, ESearchCase::IgnoreCase))
		{
			return Channel;
		}
	}
	for (const FTalker& Other : Talkers)
	{
		if (Other.bChats && Other.Player.IsValid() && Other.Player->GetPlayerName().Equals(Title, ESearchCase::IgnoreCase))
		{
			return CountPublic() + Other.Player->GetPlayerId();
		}
	}
	return -1;
}

void FUE2ServerVoice::BeginHost(FTalker& Host)
{
	// xPlayer.InitializeVoiceChat, UnrealPlayer.AutoJoinVoiceChat
	const UArenaUserSettings* const Settings = UArenaUserSettings::Get();
	AArenaPlayerState& Player = *Host.Player;
	ChangeMode(Player, true);
	SetPassword(Player, Settings->VoiceChatPassword);
	if (!Host.bChats)
	{
		return;
	}
	if (Settings->VoiceAutoJoin & 1)
	{
		Join(Player, 0, FString());
	}
	if (Settings->VoiceAutoJoin & 2)
	{
		Join(Player, 1, FString());
	}
	if ((Settings->VoiceAutoJoin & 4) && bTeamGame && Host.Team >= 0)
	{
		Join(Player, FirstTeamChannel + Host.Team, FString());
	}
	if (Settings->bVoiceAutoSpeak && Host.Active < 0)
	{
		HostSpeak(Host, Settings->VoiceDefaultChannel.IsEmpty() ? TitleOf(GetDefaultChannel()) : Settings->VoiceDefaultChannel);
	}
}

void FUE2ServerVoice::HostSpeak(FTalker& Host, const FString& Title)
{
	Speak(*Host.Player, FindChannel(Host, Title), FString());
}

bool FUE2ServerVoice::HostCommand(const FString& Command)
{
	TArray<FString> Words;
	Command.ParseIntoArrayWS(Words);
	const FString Verb = Words.Num() ? Words[0].ToLower() : FString();
	if (Verb != TEXT("speak") && Verb != TEXT("join") && Verb != TEXT("leave") && Verb != TEXT("speaklast") && Verb != TEXT("speakdefault")
		&& Verb != TEXT("setchatpassword") && Verb != TEXT("enablevoicechat") && Verb != TEXT("disablevoicechat"))
	{
		return false;
	}
	FTalker* const Host = Talkers.FindByPredicate([](const FTalker& Its) { return Its.ConnId == 0; });
	if (!Host || !Host->Player.IsValid())
	{
		return true;
	}
	AArenaPlayerState& Player = *Host->Player;
	const FString First = Words.IsValidIndex(1) ? Words[1] : FString(), Second = Words.IsValidIndex(2) ? Words[2] : FString();
	if (Verb == TEXT("speak"))
	{
		HostSpeak(*Host, First);
	}
	else if (Verb == TEXT("join"))
	{
		if (const int32 Channel = FindChannel(*Host, First); Channel < 0)
		{
			Tell(*Host, NoChannel, -1);
		}
		else if (!IsMember(*Host, Channel))
		{
			Join(Player, Channel, Second);
		}
	}
	else if (Verb == TEXT("leave"))
	{
		if (const int32 Channel = FindChannel(*Host, First); Channel < 0)
		{
			Tell(*Host, NoChannel, -1);
		}
		else
		{
			Leave(Player, Channel);
		}
	}
	else if (Verb == TEXT("speakdefault"))
	{
		const FString Default = UArenaUserSettings::Get()->VoiceDefaultChannel;
		const FString Title = Default.IsEmpty() ? TitleOf(GetDefaultChannel()) : Default;
		if (Host->Active < 0 || !TitleOf(Host->Active).Equals(Title, ESearchCase::IgnoreCase))
		{
			HostSpeak(*Host, Title);
		}
	}
	else if (Verb == TEXT("speaklast"))
	{
		// (the last channel again, or, if there was none, no channel)
		const FString Last = HostLast;
		if (!Last.IsEmpty() && (Host->Active < 0 || !TitleOf(Host->Active).Equals(Last, ESearchCase::IgnoreCase)))
		{
			HostSpeak(*Host, Last);
		}
		else if (Host->Active >= 0)
		{
			Speak(Player, Host->Active, FString());
		}
	}
	else if (Verb == TEXT("setchatpassword"))
	{
		UArenaUserSettings::Get()->VoiceChatPassword = First;
		UArenaUserSettings::Get()->SaveConfig();
		SetPassword(Player, First);
	}
	else if (Verb == TEXT("enablevoicechat"))
	{
		BeginHost(*Host);
	}
	else
	{
		ChangeMode(Player, false);
	}
	return true;
}

// =================================================================================================
// Speech
// =================================================================================================

void FUE2ServerVoice::Open(FUE2ServerConnection& Conn, int32 Codec)
{
	FTalker* const Its = FindByConn(Conn.GetId());
	if (!Its)
	{
		Asked.Add(Conn.GetId(), Codec);
		return;
	}
	if (!bEnabled || !Its->Player.IsValid() || Its->Id >= MaxNumbers || Its->Codec != EArenaVoiceCodec::None || !ArenaVoiceCodec::IsValid(Codec))
	{
		return;
	}
	Its->Codec = EArenaVoiceCodec(Codec);
	UE2Voice::FControl You;
	You.Codec = Its->Codec;
	You.PlayerId = Its->Player->GetPlayerId();
	You.Talker = Its->Id;
	Conn.OpenVoiceChannel(You.Write());
}

void FUE2ServerVoice::Received(FUE2ServerConnection& Conn, TConstArrayView<uint8> Data, bool bControl)
{
	FTalker* const Its = FindByConn(Conn.GetId());
	if (!Its || Its->Codec == EArenaVoiceCodec::None)
	{
		return;
	}
	if (bControl)
	{
		UE2Voice::FControl Control;
		const int32* const Told = Control.Read(Data) && Control.Command == UE2Voice::ECommand::Ready ? Its->Told.Find(Control.Talker) : nullptr;
		if (Told && *Told == Control.PlayerId)
		{
			Its->Ready.Add(Control.Talker);
		}
		return;
	}
	TArray<uint8> Frames;
	UE2Voice::ForEachFrame(Data,
		[Its](uint8 Talker) { return Talker == Its->Id ? Its->Codec : EArenaVoiceCodec::None; },
		[Its, &Frames](uint8, const uint8* Frame) { Frames.Append(Frame, ArenaVoiceCodec::GetFrameBytes(Its->Codec)); });
	Pass(*Its, Frames);
}

bool FUE2ServerVoice::Hears(const FTalker& Listener, const FTalker& From)
{
	if (&Listener == &From || !IsMember(Listener, From.Active) || !ArenaChatBans::Hears(Listener.Player.Get(), From.Player.Get(), ArenaChatBans::Voice))
	{
		return false;
	}
	FVector A, B;
	return From.Active != 1
		|| (PlaceOf(Listener.Player.Get(), A) && PlaceOf(From.Player.Get(), B) && FVector::Dist(A, B) <= LocalRange * 2.0); // (UE2 units to ours)
}

void FUE2ServerVoice::Pass(FTalker& From, TConstArrayView<uint8> Frames)
{
	const int32 Bytes = ArenaVoiceCodec::GetFrameBytes(From.Codec);
	const double Now = FPlatformTime::Seconds();
	From.Allowance = From.AllowanceAt > 0.0 ? FMath::Min(From.Allowance + (Now - From.AllowanceAt) * FramesPerSecond, MostFrames) : MostFrames;
	From.AllowanceAt = Now;
	const int32 Num = Bytes > 0 ? FMath::Min(Frames.Num() / Bytes, int32(From.Allowance)) : 0;
	if (Num == 0 || From.Active < 0 || !IsMember(From, From.Active))
	{
		return;
	}
	From.Allowance -= Num;
	const int32 PlayerId = From.Player->GetPlayerId();
	const TArray<TArray<uint8>> Bunches = UE2Voice::MakeBunches(From.Id, From.Codec, Frames.Left(Num * Bytes));
	if (UE_LOG_ACTIVE(LogUE2Net, Verbose))
	{
		FString Whom;
		for (const FTalker& Listener : Talkers)
		{
			if (Listener.Player.IsValid() && Hears(Listener, From))
			{
				Whom += TEXT(" ") + Listener.Player->GetPlayerName();
			}
		}
		if (Now - From.HeardAt > 1.0 || Whom != From.HeardBy)
		{
			UE_LOG(LogUE2Net, Verbose, TEXT("UE2Server: %s's voice on %s goes to:%s"), *From.Player->GetPlayerName(), *TitleOf(From.Active), *Whom);
		}
		From.HeardBy = Whom;
		From.HeardAt = Now;
	}
	for (FTalker& Listener : Talkers)
	{
		if (!Listener.Player.IsValid() || !Hears(Listener, From))
		{
			continue;
		}
		if (Listener.ConnId == 0)
		{
			for (int32 i = 0; i < Num; ++i)
			{
				ArenaVoice::Hear(World.Get(), PlayerId, From.Codec, &Frames[i * Bytes]);
			}
			FramesPassed += Num;
			continue;
		}
		FUE2ServerConnection* const Conn = Listener.Codec != EArenaVoiceCodec::None ? Server.FindConnection(Listener.ConnId) : nullptr;
		if (!Conn)
		{
			continue;
		}
		const int32* const Told = Listener.Told.Find(From.Id);
		if (!Told || *Told != PlayerId)
		{
			// their client has to know who this is first
			UE2Voice::FControl Speaks;
			Speaks.Command = UE2Voice::ECommand::Speaks;
			Speaks.Codec = From.Codec;
			Speaks.PlayerId = PlayerId;
			Speaks.Talker = From.Id;
			Conn->SendVoice(Speaks.Write(), true);
			Listener.Told.Add(From.Id, PlayerId);
			Listener.Ready.Remove(From.Id);
		}
		else if (Listener.Ready.Contains(From.Id))
		{
			for (const TArray<uint8>& Bunch : Bunches)
			{
				Conn->SendVoice(Bunch, false);
			}
			FramesPassed += Num;
		}
	}
}

// =================================================================================================
// Every frame
// =================================================================================================

void FUE2ServerVoice::PlayerLeft(int32 ConnId, const AArenaPlayerState* Player)
{
	Asked.Remove(ConnId);
	const int32 At = Talkers.IndexOfByPredicate([ConnId](const FTalker& Its) { return Its.ConnId == ConnId; });
	if (At != INDEX_NONE)
	{
		RemoveChatter(Talkers[At]);
		Talkers.RemoveAt(At);
	}
}

void FUE2ServerVoice::Tick(UWorld& InWorld, bool bTeams)
{
	World = &InWorld;
	bTeamGame = bTeams;
	const AGameStateBase* const GS = InWorld.GetGameState();
	if (!GS)
	{
		return;
	}
	for (int32 i = Talkers.Num() - 1; i >= 0; --i)
	{
		if (!Talkers[i].Player.IsValid())
		{
			for (int32& Mask : Masks)
			{
				Mask &= ~(1 << Talkers[i].Id);
			}
			Talkers.RemoveAt(i);
		}
	}
	for (APlayerState* const Base : GS->PlayerArray)
	{
		AArenaPlayerState* const Player = Cast<AArenaPlayerState>(Base);
		const AController* const Controller = Player && !Player->IsABot() ? Player->GetOwningController() : nullptr;
		if (!Controller)
		{
			continue;
		}
		const int32 ConnId = Server.GetConnOf(Controller);
		const bool bHost = ConnId == 0;
		if (bHost && !Controller->IsLocalPlayerController())
		{
			continue;
		}
		FTalker* Its = Find(Player);
		if (!Its)
		{
			int32 Taken = 0;
			for (const FTalker& Other : Talkers)
			{
				Taken |= Other.Id < MaxNumbers ? 1 << Other.Id : 0;
			}
			Its = &Talkers.AddDefaulted_GetRef();
			Its->Player = Player;
			Its->ConnId = ConnId;
			for (int32 Id = 0; Id < MaxNumbers && Its->Id == 255; ++Id)
			{
				Its->Id = (Taken & (1 << Id)) ? 255 : uint8(Id);
			}
			Its->Team = Player->Team;
			Its->bSpectator = Player->IsOnlyASpectator();
			int32 Codec = 0;
			if (FUE2ServerConnection* const Conn = Asked.RemoveAndCopyValue(ConnId, Codec) ? Server.FindConnection(ConnId) : nullptr)
			{
				Open(*Conn, Codec);
			}
		}
		if (const bool bSpectator = Player->IsOnlyASpectator(); bSpectator != Its->bSpectator)
		{
			// a spectator has no channel; a player's client asks for its channels itself
			const bool bAgain = Its->bChats || bHost;
			if (bSpectator)
			{
				RemoveChatter(*Its);
			}
			Its->bSpectator = bSpectator;
			Its->Team = Player->Team;
			if (!bSpectator && bAgain && bHostBegun && bHost)
			{
				BeginHost(*Its);
			}
		}
		else if (Player->Team != Its->Team)
		{
			// TeamVoiceReplicationInfo.NotifyTeamChange: from the one team's channel to the other's, and out of the private ones of the old team
			const int32 Old = Its->Team, New = Player->Team;
			Its->Team = New;
			if (bTeamGame && (Old == 0 || Old == 1) && (New == 0 || New == 1))
			{
				const int32 From = FirstTeamChannel + Old, To = FirstTeamChannel + New;
				if (IsMember(*Its, From))
				{
					const bool bSpoke = Its->Active == From;
					AddMember(*Its, To);
					RemoveMember(*Its, From);
					if (bSpoke)
					{
						SetActive(*Its, To);
					}
				}
				for (const FTalker& Other : Talkers)
				{
					const int32 Theirs = CountPublic() + (Other.Player.IsValid() ? Other.Player->GetPlayerId() : 0);
					if (bTeamOnly && &Other != Its && IsMember(*Its, Theirs) && TeamOf(Theirs) != New)
					{
						RemoveMember(*Its, Theirs);
						if (Its->Active == Theirs)
						{
							SetActive(*Its, -1);
						}
					}
				}
			}
		}
		if (bHost && ArenaVoice::IsEnabled() && bEnabled)
		{
			if (!bHostBegun && Player->GetPlayerId() >= 0 && (!bTeamGame || Its->bSpectator || Player->Team >= 0))
			{
				bHostBegun = true;
				BeginHost(*Its);
				Its = Find(Player);
			}
			const EArenaVoiceCodec Codec = ArenaVoice::GetCodec(Server.GetSettings().bLAN);
			if (!ArenaVoice::IsTalking())
			{
				Its->Codec = Codec;
			}
			TArray<uint8> Frames;
			ArenaVoice::TakeFrames(Its->Codec, Frames);
			if (Frames.Num() > 0)
			{
				Pass(*Its, Frames);
			}
		}
	}
}
