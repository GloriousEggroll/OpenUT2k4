#include "UE2Voice.h"

#include "UE2NetConnection.h"
#include "UE2NetLog.h"
#include "../ArenaVoice.h"
#include "../OpenUT2k4.h"
#include "Engine/World.h"

namespace UE2VoiceLocal
{
	void PutInt(TArray<uint8>& Out, int32 Value)
	{
		for (int32 i = 0; i < 4; ++i)
		{
			Out.Add(uint8(uint32(Value) >> (8 * i)));
		}
	}

	int32 GetInt(const uint8* Data)
	{
		return int32(uint32(Data[0]) | uint32(Data[1]) << 8 | uint32(Data[2]) << 16 | uint32(Data[3]) << 24);
	}
}

using namespace UE2VoiceLocal;

TArray<uint8> UE2Voice::FControl::Write() const
{
	TArray<uint8> Out;
	Out.Add(uint8(Command));
	PutInt(Out, int32(Codec));
	PutInt(Out, PlayerId);
	Out.Add(uint8(ArenaVoiceCodec::GetFrameBytes(Codec)));
	Out.AddZeroed(7); // (never seen to be anything else)
	Out.Add(Talker);
	check(Out.Num() == ControlBytes);
	return Out;
}

bool UE2Voice::FControl::Read(TConstArrayView<uint8> Data)
{
	if (Data.Num() != ControlBytes || !ArenaVoiceCodec::IsValid(GetInt(&Data[1])))
	{
		return false;
	}
	Command = ECommand(Data[0]);
	Codec = EArenaVoiceCodec(GetInt(&Data[1]));
	PlayerId = GetInt(&Data[5]);
	Talker = Data[17];
	return Data[9] == ArenaVoiceCodec::GetFrameBytes(Codec);
}

void UE2Voice::ForEachFrame(TConstArrayView<uint8> Data, TFunctionRef<EArenaVoiceCodec(uint8)> CodecOf, TFunctionRef<void(uint8, const uint8*)> Do)
{
	for (int32 At = 0; At < Data.Num();)
	{
		const uint8 Talker = Data[At++];
		const EArenaVoiceCodec Codec = CodecOf(Talker);
		const int32 Bytes = ArenaVoiceCodec::GetFrameBytes(Codec);
		if (Codec == EArenaVoiceCodec::None || At + Bytes > Data.Num())
		{
			return;
		}
		Do(Talker, &Data[At]);
		At += Bytes;
	}
}

TArray<TArray<uint8>> UE2Voice::MakeBunches(uint8 Talker, EArenaVoiceCodec Codec, TConstArrayView<uint8> Frames)
{
	TArray<TArray<uint8>> Out;
	const int32 Bytes = ArenaVoiceCodec::GetFrameBytes(Codec);
	for (int32 At = 0; At + Bytes <= Frames.Num(); At += Bytes)
	{
		if (Out.Num() == 0 || Out.Last().Num() + 1 + Bytes > MaxBunchBytes)
		{
			Out.AddDefaulted();
		}
		Out.Last().Add(Talker);
		Out.Last().Append(&Frames[At], Bytes);
	}
	return Out;
}

FUE2VoiceClient::FUE2VoiceClient(FUE2NetConnection& InConnection, UWorld* InWorld)
	: Connection(InConnection), World(InWorld)
{
	Connection.OnVoice = [this](TConstArrayView<uint8> Data, bool bControl) { Received(Data, bControl); };
}

FUE2VoiceClient::~FUE2VoiceClient()
{
	Connection.OnVoice = nullptr;
	ArenaVoice::Reset();
	if (FramesIn || FramesOut)
	{
		UE_LOG(LogUE2Net, Log, TEXT("Voice chat: %d frames said, %d heard"), FramesOut, FramesIn);
	}
}

void FUE2VoiceClient::Received(TConstArrayView<uint8> Data, bool bControl)
{
	if (bControl)
	{
		UE2Voice::FControl Control;
		if (!Control.Read(Data))
		{
			UE_LOG(LogUE2Net, Log, TEXT("Voice chat: a message of %d bytes that means nothing to us"), Data.Num());
			return;
		}
		if (Control.Command == UE2Voice::ECommand::You)
		{
			Own = Control.Talker;
			Codec = Control.Codec;
			UE_LOG(LogUE2Net, Log, TEXT("Voice chat: number %d, %s"), Control.Talker, ArenaVoiceCodec::GetName(Codec));
		}
		else if (Control.Command == UE2Voice::ECommand::Speaks)
		{
			Talkers.Add(Control.Talker, { Control.PlayerId, Control.Codec });
			Control.Command = UE2Voice::ECommand::Ready;
			Connection.SendVoice(Control.Write(), true);
			UE_LOG(LogUE2Net, Log, TEXT("Voice chat: number %d is player %d, %s"), Control.Talker, Control.PlayerId, ArenaVoiceCodec::GetName(Control.Codec));
		}
		return;
	}
	UE2Voice::ForEachFrame(Data,
		[this](uint8 Talker) { const FTalker* const Its = Talkers.Find(Talker); return Its ? Its->Codec : EArenaVoiceCodec::None; },
		[this](uint8 Talker, const uint8* Frame)
		{
			const FTalker& Its = Talkers.FindChecked(Talker);
			ArenaVoice::Hear(World.Get(), Its.PlayerId, Its.Codec, Frame);
			++FramesIn;
		});
}

void FUE2VoiceClient::Tick()
{
	if (!Own.IsSet() || Connection.GetDemo())
	{
		return;
	}
	TArray<uint8> Frames;
	ArenaVoice::TakeFrames(Codec, Frames);
	for (const TArray<uint8>& Bunch : UE2Voice::MakeBunches(*Own, Codec, Frames))
	{
		Connection.SendVoice(Bunch, false);
	}
	FramesOut += Frames.Num() / ArenaVoiceCodec::GetFrameBytes(Codec);
}
