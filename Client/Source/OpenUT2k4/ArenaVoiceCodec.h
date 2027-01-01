#pragma once

#include "CoreMinimal.h"

/**
 * How UT2004 packs speech (measured: what its clients send, and what comes out of theirs when we send it): Speex 1.1, either
 *   CODEC_48NB  8000 Hz, frames of 30 ms in 18 bytes (its "EPIC_48K" mode), or
 *   CODEC_96WB  16000 Hz, frames of 20 ms in 24 bytes: narrow band mode 3 and wide band mode 1, without the wide band's header
 *               (four bits that are always the same).
 * The code of Speex is in ThirdParty/Speex.
 */
enum class EArenaVoiceCodec : uint8
{
	None = 0,
	Narrow = 1,
	Wide = 2,
};

namespace ArenaVoiceCodec
{
	constexpr int32 MaxFrameBytes = 24;
	constexpr int32 MaxFrameSamples = 320;

	inline bool IsValid(int32 Codec) { return Codec == int32(EArenaVoiceCodec::Narrow) || Codec == int32(EArenaVoiceCodec::Wide); }
	inline int32 GetRate(EArenaVoiceCodec Codec) { return Codec == EArenaVoiceCodec::Wide ? 16000 : 8000; }
	inline int32 GetFrameSamples(EArenaVoiceCodec Codec) { return Codec == EArenaVoiceCodec::Wide ? 320 : 240; }
	inline int32 GetFrameBytes(EArenaVoiceCodec Codec) { return Codec == EArenaVoiceCodec::Wide ? 24 : 18; }
	/** "CODEC_48NB", "CODEC_96WB" */
	OPENUT2K4_API EArenaVoiceCodec FromName(const FString& Name);
	OPENUT2K4_API const TCHAR* GetName(EArenaVoiceCodec Codec);
}

class OPENUT2K4_API FArenaVoiceEncoder
{
public:
	explicit FArenaVoiceEncoder(EArenaVoiceCodec InCodec);
	~FArenaVoiceEncoder();
	FArenaVoiceEncoder(const FArenaVoiceEncoder&) = delete;
	FArenaVoiceEncoder& operator=(const FArenaVoiceEncoder&) = delete;

	EArenaVoiceCodec GetCodec() const { return Codec; }
	/** One frame (GetFrameSamples) becomes GetFrameBytes bytes behind what is in Out. */
	void Encode(const int16* Samples, TArray<uint8>& Out);

private:
	struct FState;
	EArenaVoiceCodec Codec;
	TUniquePtr<FState> State;
};

class OPENUT2K4_API FArenaVoiceDecoder
{
public:
	explicit FArenaVoiceDecoder(EArenaVoiceCodec InCodec);
	~FArenaVoiceDecoder();
	FArenaVoiceDecoder(const FArenaVoiceDecoder&) = delete;
	FArenaVoiceDecoder& operator=(const FArenaVoiceDecoder&) = delete;

	EArenaVoiceCodec GetCodec() const { return Codec; }
	/** One frame (GetFrameBytes, from whoever: anything may be in it) becomes GetFrameSamples samples behind what is in Out. False: it is none. */
	bool Decode(const uint8* Frame, TArray<int16>& Out);

private:
	struct FState;
	EArenaVoiceCodec Codec;
	TUniquePtr<FState> State;
};
