#include "ArenaMicrophone.h"

#include "Async/Async.h"
#include "HAL/PlatformProcess.h"
#include "Misc/ScopeLock.h"

#if PLATFORM_LINUX
THIRD_PARTY_INCLUDES_START
#include "SDL3/SDL.h"
THIRD_PARTY_INCLUDES_END
#else
#include "AudioCaptureCore.h"
#endif

/** Runs until it is told to stop; shared by the thread and its owner. */
class FArenaMicrophone::FTask
{
public:
	explicit FTask(int32 InRate) : Rate(InRate) {}

	const int32 Rate;
	std::atomic<bool> bStop { false };

	void Put(const int16* Samples, int32 Num)
	{
		FScopeLock Lock(&Guard);
		// (whoever doesn't read them: no more than two seconds are kept)
		if (Heard.Num() < Rate * 2)
		{
			Heard.Append(Samples, Num);
		}
	}
	void Fail(const FString& Why)
	{
		FScopeLock Lock(&Guard);
		Error = Why;
	}
	void Take(TArray<int16>& Out)
	{
		FScopeLock Lock(&Guard);
		Out.Append(Heard);
		Heard.Reset();
	}
	FString TakeError()
	{
		FScopeLock Lock(&Guard);
		return MoveTemp(Error);
	}

	void Run()
	{
#if PLATFORM_LINUX
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
		{
			Fail(UTF8_TO_TCHAR(SDL_GetError()));
			return;
		}
		SDL_AudioSpec Spec;
		Spec.format = SDL_AUDIO_S16;
		Spec.channels = 1;
		Spec.freq = Rate;
		if (SDL_AudioStream* const Stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &Spec, nullptr, nullptr))
		{
			SDL_ResumeAudioStreamDevice(Stream);
			int16 Block[1024];
			while (!bStop)
			{
				const int Bytes = SDL_GetAudioStreamData(Stream, Block, sizeof(Block));
				if (Bytes < 0)
				{
					Fail(UTF8_TO_TCHAR(SDL_GetError()));
					break;
				}
				if (Bytes == 0)
				{
					FPlatformProcess::Sleep(0.005f);
					continue;
				}
				Put(Block, Bytes / int32(sizeof(int16)));
			}
			SDL_DestroyAudioStream(Stream);
		}
		else
		{
			Fail(UTF8_TO_TCHAR(SDL_GetError()));
		}
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
#else
		Audio::FAudioCapture Capture;
		Audio::FCaptureDeviceInfo Device;
		if (!Capture.GetCaptureDeviceInfo(Device))
		{
			Fail(TEXT("There is no microphone."));
			return;
		}
		// its own rate to ours: the mean of what falls on each of our samples (which also keeps out what lies above our range)
		double Sum = 0.0, Fill = 0.0;
		Audio::FAudioCaptureDeviceParams Params;
		const auto OnHeard = [&](const void* Data, int32 NumFrames, int32 NumChannels, int32 SampleRate, double, bool)
		{
			const float* const In = static_cast<const float*>(Data);
			const double Step = double(Rate) / FMath::Max(SampleRate, 1);
			TArray<int16, TInlineAllocator<2048>> Out;
			const auto Give = [&Out](double Value) { Out.Add(int16(FMath::RoundToInt32(FMath::Clamp(Value, -1.0, 1.0) * 32767.0))); };
			for (int32 i = 0; i < NumFrames && NumChannels > 0; ++i)
			{
				double Value = 0.0;
				for (int32 c = 0; c < NumChannels; ++c)
				{
					Value += In[i * NumChannels + c];
				}
				Value /= NumChannels;
				double Left = Step;
				while (Fill + Left >= 1.0)
				{
					const double Part = 1.0 - Fill;
					Give(Sum + Value * Part);
					Left -= Part;
					Fill = Sum = 0.0;
				}
				Sum += Value * Left;
				Fill += Left;
			}
			Put(Out.GetData(), Out.Num());
		};
		if (!Capture.OpenAudioCaptureStream(Params, OnHeard, 1024) || !Capture.StartStream())
		{
			Fail(TEXT("The microphone can't be opened."));
			return;
		}
		while (!bStop)
		{
			FPlatformProcess::Sleep(0.005f);
		}
		Capture.StopStream();
		Capture.CloseStream();
#endif
	}

private:
	FCriticalSection Guard;
	TArray<int16> Heard;
	FString Error;
};

FArenaMicrophone::~FArenaMicrophone()
{
	Stop();
}

void FArenaMicrophone::Start(int32 SampleRate)
{
	Stop();
	Last.Reset();
	Task = MakeShared<FTask, ESPMode::ThreadSafe>(SampleRate);
	Async(EAsyncExecution::Thread, [Its = Task]() { Its->Run(); });
}

void FArenaMicrophone::Stop()
{
	if (Task)
	{
		Task->bStop = true;
		Last = MoveTemp(Task);
		Task.Reset();
	}
}

void FArenaMicrophone::Read(TArray<int16>& Out)
{
	if (const TSharedPtr<FTask, ESPMode::ThreadSafe>& Its = Task ? Task : Last)
	{
		Its->Take(Out);
	}
}

FString FArenaMicrophone::TakeError()
{
	return Task ? Task->TakeError() : FString();
}
