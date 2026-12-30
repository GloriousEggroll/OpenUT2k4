// Runtime sounds and music: cache wav (PCM 8/16 bit) and ogg vorbis -> UArenaRuntimeSoundWave.

#include "ArenaRuntimeAudio.h"
#include "ArenaRuntimeContentPrivate.h"
#include "ArenaContent.h"
#include "ArenaRuntimeContent.h"
#include "ArenaSounds.h"
#include "OpenUT2k4.h"
#include "ActiveSound.h"
#include "AudioDecompress.h"
#include "Interfaces/IAudioFormat.h"
#include "Decoders/VorbisAudioInfo.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Sound/SoundGenerator.h"

namespace ArenaRuntimeAudio
{
	static TAutoConsoleVariable<int32> CVarAudioDebug(
		TEXT("arena.RuntimeAudioDebug"), 0,
		TEXT("1 = log the peak level of the first second of every runtime sound / music play (checks that decoding works)."),
		ECVF_Default);

	/** Peak meter for arena.RuntimeAudioDebug (audio render thread). */
	struct FPeakProbe
	{
		FString Name;
		int64 Samples = 0;
		int64 Limit = 0;
		float Peak = 0.f;
		bool bDone = false;
		void Init(const FString& InName, int32 SampleRate, int32 Channels)
		{
			Name = InName;
			Limit = int64(SampleRate) * Channels;
			bDone = CVarAudioDebug.GetValueOnAnyThread() == 0;
		}
		void Add(const float* Out, int32 Num)
		{
			if (bDone)
			{
				return;
			}
			for (int32 i = 0; i < Num; ++i)
			{
				Peak = FMath::Max(Peak, FMath::Abs(Out[i]));
			}
			Samples += Num;
			if (Samples >= Limit)
			{
				bDone = true;
				UE_LOG(LogOpenUT2k4, Log, TEXT("RuntimeAudio: %s first second peak %.3f"), *Name, Peak);
			}
		}
	};

	using FDataPtr = TSharedPtr<const FArenaRuntimeAudioData, ESPMode::ThreadSafe>;

	/** Plays shared PCM; loops over [LoopStart, LoopEnd) when looping. From: so many seconds into it. */
	class FPcmGenerator : public ISoundGenerator
	{
	public:
		FPcmGenerator(FDataPtr InData, bool bInLooping, const FString& Name, float InRate = 1.f, float InGain = 1.f, double From = 0.0)
			: Data(MoveTemp(InData)), bLooping(bInLooping), Rate(FMath::Clamp(InRate, 0.25f, 4.f)), Gain(FMath::Max(0.f, InGain))
		{
			Probe.Init(Name, Data->SampleRate, Data->NumChannels);
			const int64 At = int64(From * Data->SampleRate);
			const int32 End = GetEnd();
			if (At > 0 && End > Data->LoopStart)
			{
				Frame = int32(At < End ? At : Data->LoopStart + (At - Data->LoopStart) % (End - Data->LoopStart));
				Pos = Frame;
			}
		}

		virtual int32 OnGenerateAudio(float* Out, int32 NumSamples) override
		{
			if (!FMath::IsNearlyEqual(Rate, 1.f) || !FMath::IsNearlyEqual(Gain, 1.f))
			{
				return GenerateResampled(Out, NumSamples);
			}
			const int32 Ch = Data->NumChannels;
			const int32 End = GetEnd();
			int32 Written = 0;
			while (Written < NumSamples)
			{
				if (Frame >= End)
				{
					if (!bLooping || End <= Data->LoopStart)
					{
						bFinished = true;
						break;
					}
					Frame = Data->LoopStart;
				}
				const int32 Count = FMath::Min((NumSamples - Written) / Ch, End - Frame);
				if (Count <= 0)
				{
					break;
				}
				const int16* Src = Data->Pcm.GetData() + int64(Frame) * Ch;
				for (int32 i = 0; i < Count * Ch; ++i)
				{
					Out[Written + i] = Src[i] / 32768.f;
				}
				Written += Count * Ch;
				Frame += Count;
			}
			// zero the rest of the buffer (end of a one-shot)
			for (int32 i = Written; i < NumSamples; ++i)
			{
				Out[i] = 0.f;
			}
			Probe.Add(Out, NumSamples);
			return NumSamples;
		}

		virtual bool IsFinished() const override { return bFinished; }

	private:
		/** Where it is over, or a loop goes back. */
		int32 GetEnd() const
		{
			const int32 Frames = Data->Pcm.Num() / Data->NumChannels;
			return bLooping && Data->LoopEnd > Data->LoopStart ? FMath::Min(Data->LoopEnd, Frames) : Frames;
		}

		/** Procedural sounds: linear-interpolated playback at Rate (pitch), scaled by Gain (volume). */
		int32 GenerateResampled(float* Out, int32 NumSamples)
		{
			const int32 Ch = Data->NumChannels;
			const int32 End = GetEnd();
			const float Scale = Gain / 32768.f;
			int32 Written = 0;
			const bool bLoop = bLooping && End - Data->LoopStart >= 2;
			while (Written + Ch <= NumSamples)
			{
				// a loop wraps at its end and interpolates its last frame towards its first; a one-shot ends on its
				// last frame
				if (bLoop ? Pos >= End : Pos >= End - 1)
				{
					if (!bLoop)
					{
						bFinished = true;
						break;
					}
					Pos = Data->LoopStart + FMath::Fmod(Pos - Data->LoopStart, double(End - Data->LoopStart));
				}
				const int32 I = int32(Pos);
				const float T = float(Pos - I);
				const int16* A = Data->Pcm.GetData() + int64(I) * Ch;
				const int16* B = I + 1 < End ? A + Ch : Data->Pcm.GetData() + int64(Data->LoopStart) * Ch;
				for (int32 c = 0; c < Ch; ++c)
				{
					Out[Written + c] = FMath::Clamp((A[c] + (B[c] - A[c]) * T) * Scale, -1.f, 1.f);
				}
				Written += Ch;
				Pos += Rate;
			}
			for (int32 i = Written; i < NumSamples; ++i)
			{
				Out[i] = 0.f;
			}
			Probe.Add(Out, NumSamples);
			return NumSamples;
		}

		FDataPtr Data;
		bool bLooping;
		float Rate = 1.f;
		float Gain = 1.f;
		int32 Frame = 0;
		double Pos = 0.0;
		bool bFinished = false;
		FPeakProbe Probe;
	};

	/** Decodes the shared ogg file progressively (each playing instance has its own decoder). */
	class FVorbisGenerator : public ISoundGenerator
	{
	public:
		FVorbisGenerator(FDataPtr InData, bool bInLooping, const FString& Name) : Data(MoveTemp(InData)), bLooping(bInLooping)
		{
			Probe.Init(Name, Data->SampleRate, Data->NumChannels);
			FSoundQualityInfo Info;
			bReady = Decoder.ReadCompressedInfo(Data->Ogg.GetData(), Data->Ogg.Num(), &Info);
			bFinished = !bReady;
		}

		virtual int32 OnGenerateAudio(float* Out, int32 NumSamples) override
		{
			if (!bReady || bFinished)
			{
				FMemory::Memzero(Out, NumSamples * sizeof(float));
				bFinished = true;
				return NumSamples;
			}
			Scratch.SetNumUninitialized(NumSamples);
			const bool bEnded = Decoder.ReadCompressedData(reinterpret_cast<uint8*>(Scratch.GetData()), bLooping, NumSamples * sizeof(int16));
			for (int32 i = 0; i < NumSamples; ++i)
			{
				Out[i] = Scratch[i] / 32768.f;
			}
			if (bEnded && !bLooping)
			{
				bFinished = true;
			}
			Probe.Add(Out, NumSamples);
			return NumSamples;
		}

		virtual bool IsFinished() const override { return bFinished; }

	private:
		FDataPtr Data;
		bool bLooping;
		FVorbisAudioInfo Decoder;
		TArray<int16> Scratch;
		bool bReady = false;
		bool bFinished = false;
		FPeakProbe Probe;
	};

	uint32 ReadU32(const uint8* P) { return uint32(P[0]) | (uint32(P[1]) << 8) | (uint32(P[2]) << 16) | (uint32(P[3]) << 24); }
	uint16 ReadU16(const uint8* P) { return uint16(P[0] | (P[1] << 8)); }

	/** RIFF/WAVE with PCM 8/16/24/32 bit or float32 -> int16 interleaved. */
	bool ParseWav(TConstArrayView<uint8> Bytes, float& Duration, FArenaRuntimeAudioData* Out)
	{
		if (Bytes.Num() < 12 || FMemory::Memcmp(Bytes.GetData(), "RIFF", 4) != 0 || FMemory::Memcmp(Bytes.GetData() + 8, "WAVE", 4) != 0)
		{
			return false;
		}
		int32 Format = 0, Channels = 0, Rate = 0, Bits = 0;
		const uint8* PcmData = nullptr;
		int64 PcmBytes = 0;
		int64 Pos = 12;
		while (Pos + 8 <= Bytes.Num())
		{
			const uint8* Chunk = Bytes.GetData() + Pos;
			const int64 Size = ReadU32(Chunk + 4);
			const int64 Avail = FMath::Min<int64>(Size, Bytes.Num() - Pos - 8);
			if (FMemory::Memcmp(Chunk, "fmt ", 4) == 0 && Avail >= 16)
			{
				Format = ReadU16(Chunk + 8);
				Channels = ReadU16(Chunk + 10);
				Rate = int32(ReadU32(Chunk + 12));
				Bits = ReadU16(Chunk + 22);
				if (Format == 0xFFFE && Avail >= 26)
				{
					Format = ReadU16(Chunk + 32); // WAVE_FORMAT_EXTENSIBLE: sub format
				}
			}
			else if (FMemory::Memcmp(Chunk, "data", 4) == 0)
			{
				PcmData = Chunk + 8;
				PcmBytes = Avail;
			}
			Pos += 8 + Size + (Size & 1);
		}
		if (!PcmData || Channels <= 0 || Rate <= 0 || !(Format == 1 || Format == 3))
		{
			return false;
		}
		const int32 BytesPerSample = Bits / 8;
		if ((Bits != 8 && Bits != 16 && Bits != 24 && Bits != 32) || (Format == 3 && Bits != 32))
		{
			return false;
		}
		const int64 NumSamples = PcmBytes / BytesPerSample / Channels * Channels;
		Duration = float(NumSamples / Channels) / Rate;
		if (!Out) return true;
		Out->Pcm.SetNumUninitialized(NumSamples);
		for (int64 i = 0; i < NumSamples; ++i)
		{
			const uint8* S = PcmData + i * BytesPerSample;
			int32 V = 0;
			if (Format == 3)
			{
				float F;
				FMemory::Memcpy(&F, S, 4);
				V = int32(FMath::Clamp(F, -1.f, 1.f) * 32767.f);
			}
			else switch (Bits)
			{
			case 8: V = (int32(S[0]) - 128) << 8; break;
			case 16: V = int16(ReadU16(S)); break;
			case 24: V = int32((uint32(S[0]) << 8) | (uint32(S[1]) << 16) | (uint32(S[2]) << 24)) >> 16; break;
			case 32: V = int32(ReadU32(S)) >> 16; break;
			default: return false;
			}
			Out->Pcm[i] = int16(FMath::Clamp(V, -32768, 32767));
		}
		Out->NumChannels = Channels;
		Out->SampleRate = Rate;
		return true;
	}

	float WaveDuration(TConstArrayView<uint8> Bytes)
	{
		float Seconds = 0.f;
		return ParseWav(Bytes, Seconds, nullptr) ? Seconds : 0.f;
	}

	UArenaRuntimeSoundWave* MakeWave(const FString& Name, FDataPtr Data, float Duration, bool bLooping)
	{
		UObject* Outer = ArenaRuntimePrivate::AssetOuter();
		UArenaRuntimeSoundWave* Wave = NewObject<UArenaRuntimeSoundWave>(Outer,
			MakeUniqueObjectName(Outer, UArenaRuntimeSoundWave::StaticClass(), FName(*ArenaRuntimePrivate::AssetName(Name))), RF_Transient);
		Wave->SetData(MoveTemp(Data), Duration, bLooping);
		++ArenaRuntimePrivate::Stats().Sounds;
		return Wave;
	}
}

UArenaRuntimeSoundWave::UArenaRuntimeSoundWave(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	bProcedural = true;
	// a procedural one-shot that is virtualized and realized again would start over: just stop it
	VirtualizationMode = EVirtualizationMode::Disabled;
	if (!HasAnyFlags(RF_ClassDefaultObject))
	{
		// (without it a sound that is played somewhere in the world is as loud everywhere, and has no direction)
		AttenuationSettings = ArenaSounds::GetFalloff(ArenaSounds::DefaultRadius);
	}
}

void UArenaRuntimeSoundWave::SetData(TSharedPtr<const FArenaRuntimeAudioData, ESPMode::ThreadSafe> InData, float InDuration, bool bInLooping)
{
	Data = MoveTemp(InData);
	NumChannels = Data->NumChannels;
	SetSampleRate(Data->SampleRate);
	Duration = InDuration;
	TotalSamples = InDuration * Data->SampleRate;
	bLooping = bInLooping;
	if (bInLooping)
	{
		VirtualizationMode = EVirtualizationMode::Restart;
	}
}

ISoundGeneratorPtr UArenaRuntimeSoundWave::CreateSoundGenerator(const FSoundGeneratorInitParams& InParams)
{
	using namespace ArenaRuntimeAudio;
	if (!Data.IsValid())
	{
		return nullptr;
	}
	++ArenaRuntimePrivate::Stats().SoundPlays;
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("RuntimeContent: playing %s"), *GetName());
	if (Data->Ogg.Num() > 0)
	{
		return MakeShared<FVorbisGenerator, ESPMode::ThreadSafe>(Data, bLooping != 0, GetName());
	}
	if (bProceduralSound)
	{
		return MakeShared<FPcmGenerator, ESPMode::ThreadSafe>(Data, bLooping != 0, GetName(), (100.f + PitchModification + FMath::FRand() * PitchVariance) / 100.f);
	}
	return MakeShared<FPcmGenerator, ESPMode::ThreadSafe>(Data, bLooping != 0, GetName(), 1.f, 1.f, bLooping ? ArenaSounds::TakeLoop(InParams.AudioComponentId) : 0.0);
}

void UArenaRuntimeSoundWave::SetProcedural(float InPitchModification, float InPitchVariance)
{
	PitchModification = InPitchModification;
	PitchVariance = InPitchVariance;
	bProceduralSound = Data.IsValid() && Data->Ogg.Num() == 0;
	// the lowest pitch plays the longest
	const float MinRate = FMath::Max(0.25f, (100.f + PitchModification + FMath::Min(0.f, PitchVariance)) / 100.f);
	Duration = Duration / MinRate;
	TotalSamples = Duration * SampleRate;
}

void UArenaRuntimeSoundGroup::SetSounds(const TArray<USoundBase*>& InSounds)
{
	Sounds = InSounds;
	Salt = FMath::Rand32();
	Duration = 0.f;
	for (const USoundBase* Sound : InSounds)
	{
		Duration = FMath::Max(Duration, Sound->Duration);
	}
	AttenuationSettings = ArenaSounds::GetFalloff(ArenaSounds::DefaultRadius);
}

void UArenaRuntimeSoundGroup::Parse(FAudioDevice* AudioDevice, const UPTRINT NodeWaveInstanceHash, FActiveSound& ActiveSound, const FSoundParseParameters& ParseParams, TArray<FWaveInstance*>& WaveInstances)
{
	if (Sounds.Num())
	{
		// (called again and again while it plays: the number of the play decides, so that it stays with its choice)
		Sounds[MurmurFinalize32(ActiveSound.GetPlayOrder() + Salt) % uint32(Sounds.Num())]->Parse(AudioDevice, NodeWaveInstanceHash, ActiveSound, ParseParams, WaveInstances);
	}
}

USoundBase* ArenaRuntimePrivate::BuildSound(const FString& ObjectPath)
{
	using namespace ArenaRuntimeAudio;
	FScopeUs Timer(Stats().SoundUs);
	const FString Base = FindByObjectPath(TEXT("sounds"), ObjectPath);
	const TSharedPtr<FJsonObject> Meta = Base.IsEmpty() ? nullptr : LoadJson(Base + TEXT(".json"));
	FString File;
	if (!Meta.IsValid())
	{
		return nullptr;
	}
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (Meta->TryGetArrayField(TEXT("sounds"), List))
	{
		TArray<USoundBase*> Sounds;
		for (const TSharedPtr<FJsonValue>& Value : *List)
		{
			const FString Path = Value->AsString();
			// (a group in a group is no wave)
			if (USoundBase* Sound = Path.Equals(ObjectPath, ESearchCase::IgnoreCase) ? nullptr : ArenaRuntimeContent::LoadSoundByObjectPath(Path); Cast<UArenaRuntimeSoundWave>(Sound))
			{
				Sounds.Add(Sound);
			}
		}
		if (Sounds.Num() < 2)
		{
			return Sounds.Num() ? Sounds[0] : nullptr;
		}
		UObject* Outer = ArenaRuntimePrivate::AssetOuter();
		UArenaRuntimeSoundGroup* Group = NewObject<UArenaRuntimeSoundGroup>(Outer, MakeUniqueObjectName(Outer, UArenaRuntimeSoundGroup::StaticClass(), FName(*AssetName(ObjectPath))), RF_Transient);
		Group->SetSounds(Sounds);
		return Group;
	}
	if (!Meta->TryGetStringField(TEXT("file"), File) || File.IsEmpty())
	{
		// ProceduralSound: the base sound at another pitch
		FString BaseSound;
		if (!Meta->TryGetStringField(TEXT("base_sound"), BaseSound) || BaseSound.IsEmpty() || BaseSound.Equals(ObjectPath, ESearchCase::IgnoreCase))
		{
			return nullptr;
		}
		const UArenaRuntimeSoundWave* BaseWave = Cast<UArenaRuntimeSoundWave>(ArenaRuntimeContent::LoadSoundByObjectPath(BaseSound));
		if (!BaseWave || !BaseWave->GetData().IsValid())
		{
			return nullptr;
		}
		double PitchMod = 0.0, PitchVar = 0.0;
		const TSharedPtr<FJsonObject>* Props = nullptr;
		if (Meta->TryGetObjectField(TEXT("properties"), Props) && Props->IsValid())
		{
			(*Props)->TryGetNumberField(TEXT("PitchModification"), PitchMod);
			(*Props)->TryGetNumberField(TEXT("PitchVariance"), PitchVar);
		}
		UArenaRuntimeSoundWave* Wave = MakeWave(ObjectPath, BaseWave->GetData(), BaseWave->Duration, BaseWave->bLooping != 0);
		Wave->SetProcedural(float(PitchMod), float(PitchVar));
		return Wave;
	}
	const FString Path = FPaths::GetPath(Base) / File;
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *Path))
	{
		return nullptr;
	}
	TSharedPtr<FArenaRuntimeAudioData, ESPMode::ThreadSafe> Data = MakeShared<FArenaRuntimeAudioData, ESPMode::ThreadSafe>();
	float Duration = 0.f;
	if (File.EndsWith(TEXT(".ogg"), ESearchCase::IgnoreCase))
	{
		FVorbisAudioInfo Probe;
		FSoundQualityInfo Info;
		if (!Probe.ReadCompressedInfo(Bytes.GetData(), Bytes.Num(), &Info))
		{
			return nullptr;
		}
		Data->NumChannels = Info.NumChannels;
		Data->SampleRate = Info.SampleRate;
		Duration = Info.Duration;
		Data->Ogg = MoveTemp(Bytes);
	}
	else if (!ParseWav(Bytes, Duration, Data.Get()))
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("RuntimeContent: unsupported wav %s"), *Path);
		return nullptr;
	}
	bool bLoop = false;
	const TSharedPtr<FJsonObject>* Loop = nullptr;
	if (Meta->TryGetObjectField(TEXT("loop"), Loop) && Loop->IsValid())
	{
		bLoop = true;
		int32 Start = 0, End = 0;
		(*Loop)->TryGetNumberField(TEXT("start_sample"), Start);
		(*Loop)->TryGetNumberField(TEXT("end_sample"), End);
		Data->LoopStart = FMath::Max(0, Start);
		Data->LoopEnd = End > Start ? End + 1 : 0;
	}
	return MakeWave(ObjectPath, Data, Duration, bLoop);
}

USoundBase* ArenaRuntimePrivate::BuildLoop(USoundBase* Sound)
{
	const UArenaRuntimeSoundWave* Wave = Cast<UArenaRuntimeSoundWave>(Sound);
	return Wave && !Wave->bLooping && Wave->GetData().IsValid() ? ArenaRuntimeAudio::MakeWave(Wave->GetName(), Wave->GetData(), Wave->Duration, true) : nullptr;
}

USoundBase* ArenaRuntimePrivate::BuildMusic(const FString& Name)
{
	using namespace ArenaRuntimeAudio;
	FScopeUs Timer(Stats().SoundUs);
	// asset names ("Music/<AssetName>") and UT2004 song names both resolve through the cache index
	const FString Base = FindByAssetName(TEXT("music"), FString(), AssetName(Name));
	const FString Path = Base.IsEmpty() ? ArenaContent::GetCacheDir() / TEXT("music") / (Name + TEXT(".ogg")) : Base + TEXT(".ogg");
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *Path))
	{
		return nullptr;
	}
	TSharedPtr<FArenaRuntimeAudioData, ESPMode::ThreadSafe> Data = MakeShared<FArenaRuntimeAudioData, ESPMode::ThreadSafe>();
	FVorbisAudioInfo Probe;
	FSoundQualityInfo Info;
	if (!Probe.ReadCompressedInfo(Bytes.GetData(), Bytes.Num(), &Info))
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("RuntimeContent: cannot read music %s"), *Path);
		return nullptr;
	}
	Data->NumChannels = Info.NumChannels;
	Data->SampleRate = Info.SampleRate;
	Data->Ogg = MoveTemp(Bytes);
	return MakeWave(TEXT("Music_") + Name, Data, Info.Duration, true);
}
