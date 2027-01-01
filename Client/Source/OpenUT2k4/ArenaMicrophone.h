#pragma once

#include "CoreMinimal.h"

/**
 * The microphone of this computer: the system's default one, open only between Start and Stop (while the player holds a key to talk).
 * It is opened and read on a thread of its own, since a sound server may take its time. SDL on Linux, the engine's audio capture elsewhere.
 */
class OPENUT2K4_API FArenaMicrophone
{
public:
	FArenaMicrophone() = default;
	~FArenaMicrophone();
	FArenaMicrophone(const FArenaMicrophone&) = delete;
	FArenaMicrophone& operator=(const FArenaMicrophone&) = delete;

	void Start(int32 SampleRate);
	/** What was said until now can still be read. */
	void Stop();
	bool IsOn() const { return Task.IsValid(); }
	/** What it has heard since the last call, one channel at SampleRate, behind what is in Out. */
	void Read(TArray<int16>& Out);
	/** Why there is none (told once per Start). */
	FString TakeError();

private:
	class FTask;
	TSharedPtr<FTask, ESPMode::ThreadSafe> Task;
	TSharedPtr<FTask, ESPMode::ThreadSafe> Last;
};
