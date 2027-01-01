#pragma once

#include "CoreMinimal.h"
#include "../ArenaVoiceCodec.h"

class FUE2NetConnection;
class UWorld;

/**
 * Voice chat between a UT2004 client and its server (measured between the original's; Docs/UE2Net.md "Voice chat").
 *
 * A client that wants it says "OPENVOICE <codec>" after JOIN. The server then opens a channel of type 4 for it. On that channel go
 *   reliably:   18 bytes of FControl: "this is you", "this one speaks from now on", "I am ready to hear them"
 *   unreliably: frames of speech, one after the other, each led by a byte with the number of who speaks. How long a frame is follows
 *               from the codec that the server has named for that number.
 */
namespace UE2Voice
{
	constexpr uint8 ChannelType = 4;
	constexpr int32 ControlBytes = 18;
	/** As much speech as fits in a packet. */
	constexpr int32 MaxBunchBytes = 480;
	/** VoiceID is a bit of the channels' masks. */
	constexpr int32 MaxTalkers = 32;

	enum class ECommand : uint8
	{
		/** To a client: its own number. */
		You = 0x80,
		/** To a client: somebody whose first frames are about to come. */
		Speaks = 0x81,
		/** Its answer, with the same values: the frames may come. */
		Ready = 0x83,
	};

	struct FControl
	{
		ECommand Command = ECommand::You;
		EArenaVoiceCodec Codec = EArenaVoiceCodec::None;
		int32 PlayerId = 0;
		uint8 Talker = 0;

		TArray<uint8> Write() const;
		/** False: it is none, or one of a codec that nobody knows. */
		bool Read(TConstArrayView<uint8> Data);
	};

	/** Goes through a bunch of frames. CodecOf: None for a number that isn't known, which ends it (nobody can tell how long its frame is). */
	void ForEachFrame(TConstArrayView<uint8> Data, TFunctionRef<EArenaVoiceCodec(uint8 Talker)> CodecOf, TFunctionRef<void(uint8 Talker, const uint8* Frame)> Do);
	/** Puts a number in front of each of these frames and cuts them into bunches. */
	TArray<TArray<uint8>> MakeBunches(uint8 Talker, EArenaVoiceCodec Codec, TConstArrayView<uint8> Frames);
}

/** The player's end on a server that we have joined. */
class FUE2VoiceClient
{
public:
	FUE2VoiceClient(FUE2NetConnection& InConnection, UWorld* InWorld);
	~FUE2VoiceClient();

	void Tick();

private:
	void Received(TConstArrayView<uint8> Data, bool bControl);

	FUE2NetConnection& Connection;
	TWeakObjectPtr<UWorld> World;
	struct FTalker
	{
		int32 PlayerId = 0;
		EArenaVoiceCodec Codec = EArenaVoiceCodec::None;
	};
	TMap<uint8, FTalker> Talkers;
	/** Our own number, once we have it. */
	TOptional<uint8> Own;
	EArenaVoiceCodec Codec = EArenaVoiceCodec::None;
	int32 FramesIn = 0;
	int32 FramesOut = 0;
};
