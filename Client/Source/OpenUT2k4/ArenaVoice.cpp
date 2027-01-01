#include "ArenaVoice.h"

#include "ArenaMicrophone.h"
#include "ArenaUserSettings.h"
#include "OpenUT2k4.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundWaveProcedural.h"
#include "UObject/StrongObjectPtr.h"

namespace ArenaVoiceLocal
{
	/** Somebody whose voice comes in. */
	struct FSpeaker
	{
		TUniquePtr<FArenaVoiceDecoder> Decoder;
		TStrongObjectPtr<USoundWaveProcedural> Wave;
		TWeakObjectPtr<UAudioComponent> Component;
		double LastFrame = 0.0;
	};

	struct FState
	{
		int32 KeysHeld = 0;
		FArenaMicrophone Microphone;
		TUniquePtr<FArenaVoiceEncoder> Encoder;
		TArray<int16> Said;
		bool bEnding = false;
		float Level = 0.f;
		double LevelTime = -100.0;
		int32 LastHeard = 0;
		double LastHeardTime = -100.0;
		FString Note;
		bool bNoted = false;
		TMap<int32, FSpeaker> Speakers;
	};

	FState& Get()
	{
		static FState State;
		return State;
	}

	/** A pause this long and the next word is held back a little, so that what follows can come unevenly. */
	constexpr double Pause = 0.5;
	constexpr double HeldBack = 0.08;
	/** More than this of somebody's voice is never kept waiting: whoever sends faster than he speaks. */
	constexpr double MostWaiting = 12.0;

	/** A voice has no place: both ears hear it alike. (The mixer would make one channel quieter on its way to two.) */
	constexpr int32 Ears = 2;

	void Queue(USoundWaveProcedural& Wave, TConstArrayView<int16> Samples)
	{
		TArray<int16> Both;
		Both.Reserve(Samples.Num() * Ears);
		for (const int16 Sample : Samples)
		{
			Both.Add(Sample);
			Both.Add(Sample);
		}
		Wave.QueueAudio(reinterpret_cast<const uint8*>(Both.GetData()), Both.Num() * sizeof(int16));
	}

	bool StartPlaying(FSpeaker& Its, UWorld& World, int32 Rate)
	{
		USoundWaveProcedural* const Wave = NewObject<USoundWaveProcedural>();
		Wave->SetSampleRate(Rate);
		Wave->NumChannels = Ears;
		Wave->Duration = INDEFINITELY_LOOPING_DURATION;
		Wave->bLooping = false;
		UAudioComponent* const Component = UGameplayStatics::CreateSound2D(&World, Wave, 1.f, 1.f, 0.f, nullptr, true, false);
		if (!Component)
		{
			return false;
		}
		Component->bIsUISound = true; // (heard while the game is paused, too)
		Its.Wave.Reset(Wave);
		Its.Component = Component;
		Component->Play();
		return true;
	}
}

using namespace ArenaVoiceLocal;

bool ArenaVoice::IsEnabled()
{
	return !IsRunningDedicatedServer() && UArenaUserSettings::Get()->bVoiceChat;
}

EArenaVoiceCodec ArenaVoice::GetCodec(bool bLan)
{
	const UArenaUserSettings* const Settings = UArenaUserSettings::Get();
	return ArenaVoiceCodec::FromName(bLan ? Settings->VoiceLANCodec : Settings->VoiceCodec);
}

void ArenaVoice::SetTalking(bool bTalk)
{
	Get().KeysHeld = FMath::Max(Get().KeysHeld + (bTalk ? 1 : -1), 0);
}

bool ArenaVoice::IsTalking()
{
	return Get().KeysHeld > 0;
}

void ArenaVoice::TakeFrames(EArenaVoiceCodec Codec, TArray<uint8>& OutFrames)
{
	FState& S = Get();
	const bool bTalk = IsTalking() && IsEnabled() && Codec != EArenaVoiceCodec::None;
	if (bTalk && !S.Microphone.IsOn())
	{
		S.Encoder = MakeUnique<FArenaVoiceEncoder>(Codec);
		S.Said.Reset();
		S.Microphone.Start(ArenaVoiceCodec::GetRate(Codec));
	}
	else if (!bTalk && S.Microphone.IsOn())
	{
		S.Microphone.Stop();
		S.bEnding = true;
	}
	if (!S.Encoder || (!bTalk && !S.bEnding))
	{
		return;
	}
	if (const FString Error = S.Microphone.TakeError(); !Error.IsEmpty())
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Voice chat: no microphone (%s)"), *Error);
		if (!S.bNoted)
		{
			S.Note = TEXT("Voice chat: no microphone was found.");
			S.bNoted = true;
		}
	}
	S.Microphone.Read(S.Said);
	const int32 Samples = ArenaVoiceCodec::GetFrameSamples(S.Encoder->GetCodec());
	int32 At = 0;
	for (; At + Samples <= S.Said.Num(); At += Samples)
	{
		int32 Peak = 0;
		for (int32 i = 0; i < Samples; ++i)
		{
			Peak = FMath::Max(Peak, FMath::Abs(int32(S.Said[At + i])));
		}
		S.Level = FMath::Min(Peak / 32767.f, 1.f);
		S.LevelTime = FPlatformTime::Seconds();
		S.Encoder->Encode(S.Said.GetData() + At, OutFrames);
	}
	S.Said.RemoveAt(0, At, EAllowShrinking::No);
	if (S.bEnding)
	{
		S.bEnding = false;
		S.Encoder.Reset();
		S.Said.Reset();
	}
}

void ArenaVoice::Hear(UWorld* World, int32 PlayerId, EArenaVoiceCodec Codec, const uint8* Frame, float Gain)
{
	if (!World || !IsEnabled() || Codec == EArenaVoiceCodec::None)
	{
		return;
	}
	FState& S = Get();
	const double Now = FPlatformTime::Seconds();
	FSpeaker& Its = S.Speakers.FindOrAdd(PlayerId);
	const bool bNew = Now - Its.LastFrame > Pause;
	if (!Its.Decoder || Its.Decoder->GetCodec() != Codec)
	{
		Its.Decoder = MakeUnique<FArenaVoiceDecoder>(Codec);
		if (UAudioComponent* const Old = Its.Component.Get())
		{
			Old->Stop();
		}
		Its.Component.Reset();
	}
	TArray<int16> Samples;
	if (!Its.Decoder->Decode(Frame, Samples))
	{
		return;
	}
	Its.LastFrame = Now;
	S.LastHeard = PlayerId;
	S.LastHeardTime = Now;
	if (bNew)
	{
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Voice: hears player %d"), PlayerId);
	}
	const int32 Rate = ArenaVoiceCodec::GetRate(Codec);
	if ((!Its.Component.IsValid() || !Its.Component->IsPlaying()) && !StartPlaying(Its, *World, Rate))
	{
		return; // (there is no sound)
	}
	// (UT2004's volume of effects, which ours are all mixed at, isn't for voices)
	static const TConsoleVariableData<float>* const Mix = IConsoleManager::Get().FindTConsoleVariableDataFloat(TEXT("arena.AudioMixLevel"));
	const float Volume = UArenaUserSettings::Get()->GetVoiceGain() * Gain / FMath::Max(Mix ? Mix->GetValueOnGameThread() : 1.f, 0.01f);
	Its.Component->SetVolumeMultiplier(Volume);
	const int32 Waiting = Its.Wave->GetAvailableAudioByteCount() / int32(sizeof(int16) * Ears);
	if (Waiting > Rate * MostWaiting)
	{
		return;
	}
	if (bNew && Waiting == 0)
	{
		TArray<int16> Silence;
		Silence.SetNumZeroed(int32(Rate * HeldBack));
		Queue(*Its.Wave, Silence);
	}
	Queue(*Its.Wave, Samples);
}

void ArenaVoice::Reset()
{
	FState& S = Get();
	S.Microphone.Stop();
	S.Encoder.Reset();
	S.Said.Reset();
	S.bEnding = false;
	S.KeysHeld = 0;
	S.LevelTime = S.LastHeardTime = -100.0;
	for (TPair<int32, FSpeaker>& Its : S.Speakers)
	{
		if (UAudioComponent* const Component = Its.Value.Component.Get())
		{
			Component->Stop();
		}
	}
	S.Speakers.Reset();
}

bool ArenaVoice::GetLastHeard(int32& OutPlayerId, float& OutAgo)
{
	OutPlayerId = Get().LastHeard;
	OutAgo = float(FPlatformTime::Seconds() - Get().LastHeardTime);
	return OutAgo < 10.f;
}

bool ArenaVoice::GetOwnLevel(float& OutLevel, float& OutAgo)
{
	OutLevel = Get().Level;
	OutAgo = float(FPlatformTime::Seconds() - Get().LevelTime);
	return OutAgo < 1.f;
}

FString ArenaVoice::TakeNote()
{
	return MoveTemp(Get().Note);
}
