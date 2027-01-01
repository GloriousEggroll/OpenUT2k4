#include "ArenaScriptVoice.h"

#include "ArenaScriptReplication.h"
#include "ArenaScriptServer.h"
#include "../Net/UE2NetLog.h"
#include "../Net/UE2Server.h"
#include "../Net/UE2ServerConnection.h"
#include "../Net/UE2Voice.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptRuntime.h"

namespace
{
	/** Speech comes in at up to 50 frames a second; an original client begins with the last five seconds of its microphone. */
	constexpr double ScriptFramesPerSecond = 60.0;
	constexpr double ScriptMostFrames = 500.0;
	/** UnrealVoiceReplicationInfo's second public channel. */
	constexpr int32 LocalChannel = 1;

	FUSObject* ObjectIn(const FUSObject* Its, const TCHAR* Name)
	{
		return Its ? USValues::Read<FUSObject*>(Its, Name) : nullptr;
	}
}

FArenaScriptVoice::~FArenaScriptVoice()
{
	if (FramesPassed > 0)
	{
		UE_LOG(LogUE2Net, Log, TEXT("UE2Server: voice chat, %lld frames passed on"), FramesPassed);
	}
}

FUSObject* FArenaScriptVoice::InfoOf(int32 ConnId) const
{
	FUSObject* const Info = ObjectIn(Net.PlayerOf(ConnId), TEXT("PlayerReplicationInfo"));
	return Info && !Info->IsPendingKill() ? Info : nullptr;
}

FUSObject* FArenaScriptVoice::RoomOf(const FUSObject& Info) const
{
	const int32 Channel = USValues::Read<int32>(&Info, TEXT("ActiveChannel"), -1);
	FUSObject* const Voice = ObjectIn(Game.GetGame(), TEXT("VoiceReplicationInfo"));
	FUSFunction* const At = Channel >= 0 && Voice ? USVM::FindFunction(Voice, TEXT("GetChannelAt")) : nullptr;
	if (!At)
	{
		return nullptr;
	}
	FUSParms Parms(At);
	Parms.Int(Channel).Call(Voice);
	return Parms.ReturnObject();
}

bool FArenaScriptVoice::IsMember(FUSObject& Room, FUSObject& Info) const
{
	FUSFunction* const F = USVM::FindFunction(&Room, TEXT("IsMember"));
	if (!F)
	{
		return false;
	}
	FUSParms Parms(F);
	Parms.Object(&Info).Call(&Room);
	return Parms.ReturnBool();
}

bool FArenaScriptVoice::Hears(int32 Listener, FUSObject& TheirInfo, FUSObject& Room, int32 Speaker, FUSObject& SpeakersInfo) const
{
	FUSObject* const Player = Net.PlayerOf(Listener);
	if (!Player || !IsMember(Room, TheirInfo))
	{
		return false;
	}
	FUSObject* const Handler = ObjectIn(Game.GetGame(), TEXT("BroadcastHandler"));
	if (FUSFunction* const F = Handler ? USVM::FindFunction(Handler, TEXT("AcceptBroadcastVoice")) : nullptr)
	{
		FUSParms Parms(F);
		Parms.Object(Player).Object(&SpeakersInfo).Call(Handler);
		if (!Parms.ReturnBool())
		{
			return false;
		}
	}
	if (USValues::Read<int32>(&SpeakersInfo, TEXT("ActiveChannel"), -1) != LocalChannel)
	{
		return true;
	}
	const FUSObject* const Mine = ObjectIn(Player, TEXT("Pawn"));
	const FUSObject* const Theirs = ObjectIn(Net.PlayerOf(Speaker), TEXT("Pawn"));
	if (!Mine || !Theirs)
	{
		return false;
	}
	const FUSVector A = USValues::Read<FUSVector>(Mine, TEXT("Location")), B = USValues::Read<FUSVector>(Theirs, TEXT("Location"));
	return FVector3f::Dist(FVector3f(A.X, A.Y, A.Z), FVector3f(B.X, B.Y, B.Z)) <= USValues::Read<float>(ObjectIn(Game.GetGame(), TEXT("VoiceReplicationInfo")), TEXT("LocalBroadcastRange"), 1000.f);
}

void FArenaScriptVoice::Open(FUE2ServerConnection& Conn, int32 Codec)
{
	if (ArenaVoiceCodec::IsValid(Codec) && !Talkers.Contains(Conn.GetId()))
	{
		Asked.Add(Conn.GetId(), Codec);
	}
}

void FArenaScriptVoice::Left(int32 ConnId)
{
	Asked.Remove(ConnId);
	Talkers.Remove(ConnId);
}

void FArenaScriptVoice::Tick()
{
	for (auto It = Asked.CreateIterator(); It; ++It)
	{
		FUE2ServerConnection* const Conn = Server.FindConnection(It.Key());
		const FUSObject* const Info = Conn ? InfoOf(It.Key()) : nullptr;
		const FUSObject* const Voice = ObjectIn(Game.GetGame(), TEXT("VoiceReplicationInfo"));
		const uint8 Number = Info ? USValues::Read<uint8>(Info, TEXT("VoiceID"), 255) : 255;
		if (Conn && (!Info || Number == 255))
		{
			continue; // (not yet)
		}
		if (Conn && Voice && USValues::Read<uint32>(Voice, TEXT("bEnableVoiceChat")) != 0 && Number < UE2Voice::MaxTalkers)
		{
			UE2Voice::FControl You;
			You.Codec = EArenaVoiceCodec(It.Value());
			You.PlayerId = USValues::Read<int32>(Info, TEXT("PlayerID"));
			You.Talker = Number;
			Talkers.Add(It.Key()).Codec = You.Codec;
			Conn->OpenVoiceChannel(You.Write());
		}
		It.RemoveCurrent();
	}
}

void FArenaScriptVoice::Received(FUE2ServerConnection& Conn, TConstArrayView<uint8> Data, bool bControl)
{
	FTalker* const Its = Talkers.Find(Conn.GetId());
	const FUSObject* const Info = Its ? InfoOf(Conn.GetId()) : nullptr;
	if (!Info)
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
	const uint8 Number = USValues::Read<uint8>(Info, TEXT("VoiceID"), 255);
	TArray<uint8> Frames;
	UE2Voice::ForEachFrame(Data,
		[Its, Number](uint8 Talker) { return Talker == Number ? Its->Codec : EArenaVoiceCodec::None; },
		[Its, &Frames](uint8, const uint8* Frame) { Frames.Append(Frame, ArenaVoiceCodec::GetFrameBytes(Its->Codec)); });
	Pass(Conn.GetId(), *Its, Frames);
}

void FArenaScriptVoice::Pass(int32 Speaker, FTalker& From, TConstArrayView<uint8> Frames)
{
	const int32 Bytes = ArenaVoiceCodec::GetFrameBytes(From.Codec);
	const double Now = FPlatformTime::Seconds();
	From.Allowance = From.AllowanceAt > 0.0 ? FMath::Min(From.Allowance + (Now - From.AllowanceAt) * ScriptFramesPerSecond, ScriptMostFrames) : ScriptMostFrames;
	From.AllowanceAt = Now;
	const int32 Num = Bytes > 0 ? FMath::Min(Frames.Num() / Bytes, int32(From.Allowance)) : 0;
	FUSObject* const Info = InfoOf(Speaker);
	FUSObject* const Room = Num > 0 && Info ? RoomOf(*Info) : nullptr;
	if (!Room || !IsMember(*Room, *Info))
	{
		return;
	}
	From.Allowance -= Num;
	const uint8 Number = USValues::Read<uint8>(Info, TEXT("VoiceID"), 255);
	const int32 PlayerId = USValues::Read<int32>(Info, TEXT("PlayerID"));
	const TArray<TArray<uint8>> Bunches = UE2Voice::MakeBunches(Number, From.Codec, Frames.Left(Num * Bytes));
	for (TPair<int32, FTalker>& Other : Talkers)
	{
		FUE2ServerConnection* const Conn = Other.Key != Speaker ? Server.FindConnection(Other.Key) : nullptr;
		FUSObject* const Theirs = Conn ? InfoOf(Other.Key) : nullptr;
		if (!Theirs || !Hears(Other.Key, *Theirs, *Room, Speaker, *Info))
		{
			continue;
		}
		FTalker& Listener = Other.Value;
		const int32* const Told = Listener.Told.Find(Number);
		if (!Told || *Told != PlayerId)
		{
			// their client has to know who this is first
			UE2Voice::FControl Speaks;
			Speaks.Command = UE2Voice::ECommand::Speaks;
			Speaks.Codec = From.Codec;
			Speaks.PlayerId = PlayerId;
			Speaks.Talker = Number;
			Conn->SendVoice(Speaks.Write(), true);
			Listener.Told.Add(Number, PlayerId);
			Listener.Ready.Remove(Number);
		}
		else if (Listener.Ready.Contains(Number))
		{
			for (const TArray<uint8>& Bunch : Bunches)
			{
				Conn->SendVoice(Bunch, false);
			}
			FramesPassed += Num;
		}
	}
}
