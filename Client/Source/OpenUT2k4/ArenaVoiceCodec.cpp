#include "ArenaVoiceCodec.h"

#include "ThirdParty/Speex/SpeexConfig.h"
THIRD_PARTY_INCLUDES_START
extern "C"
{
#include "ThirdParty/Speex/speex.h"
#include "ThirdParty/Speex/speex_bits.h"
}
THIRD_PARTY_INCLUDES_END

namespace ArenaVoiceCodecLocal
{
	/** The narrow band's bits of a wide frame, then the header that UT2004 leaves out ("wide band, mode 1"), then the wide band's. */
	constexpr int32 LowBytes = 20;
	constexpr int32 HighBytes = 4;
	constexpr uint8 HighHeader = 0x9;
	/** "narrow band, mode 3" */
	constexpr uint8 LowHeader = 0x3;

	SpeexMode* ModeOf(EArenaVoiceCodec Codec)
	{
		return Codec == EArenaVoiceCodec::Wide ? &speex_wb_mode : &speex_nb_48k_mode;
	}
}

EArenaVoiceCodec ArenaVoiceCodec::FromName(const FString& Name)
{
	return Name.Equals(TEXT("CODEC_96WB"), ESearchCase::IgnoreCase) ? EArenaVoiceCodec::Wide : EArenaVoiceCodec::Narrow;
}

const TCHAR* ArenaVoiceCodec::GetName(EArenaVoiceCodec Codec)
{
	return Codec == EArenaVoiceCodec::Wide ? TEXT("CODEC_96WB") : TEXT("CODEC_48NB");
}

struct FArenaVoiceEncoder::FState
{
	SpeexBits Bits;
	void* Coder = nullptr;
};

FArenaVoiceEncoder::FArenaVoiceEncoder(EArenaVoiceCodec InCodec)
	: Codec(InCodec), State(MakeUnique<FState>())
{
	speex_bits_init(&State->Bits);
	State->Coder = speex_encoder_init(ArenaVoiceCodecLocal::ModeOf(Codec));
	if (Codec == EArenaVoiceCodec::Wide)
	{
		int Low = ArenaVoiceCodecLocal::LowHeader, High = 1;
		speex_encoder_ctl(State->Coder, SPEEX_SET_LOW_MODE, &Low);
		speex_encoder_ctl(State->Coder, SPEEX_SET_HIGH_MODE, &High);
	}
}

FArenaVoiceEncoder::~FArenaVoiceEncoder()
{
	speex_encoder_destroy(State->Coder);
	speex_bits_destroy(&State->Bits);
}

void FArenaVoiceEncoder::Encode(const int16* Samples, TArray<uint8>& Out)
{
	using namespace ArenaVoiceCodecLocal;
	short In[ArenaVoiceCodec::MaxFrameSamples];
	FMemory::Memcpy(In, Samples, ArenaVoiceCodec::GetFrameSamples(Codec) * sizeof(int16));
	speex_bits_reset(&State->Bits);
	speex_encode(State->Coder, In, &State->Bits);
	uint8 Packed[64] = {};
	speex_bits_write(&State->Bits, reinterpret_cast<char*>(Packed), sizeof(Packed));
	if (Codec == EArenaVoiceCodec::Wide)
	{
		Out.Append(Packed, LowBytes);
		for (int32 i = 0; i < HighBytes; ++i)
		{
			Out.Add(uint8(Packed[LowBytes + i] << 4 | Packed[LowBytes + i + 1] >> 4));
		}
		return;
	}
	Out.Append(Packed, ArenaVoiceCodec::GetFrameBytes(Codec));
}

struct FArenaVoiceDecoder::FState
{
	SpeexBits Bits;
	void* Coder = nullptr;
};

FArenaVoiceDecoder::FArenaVoiceDecoder(EArenaVoiceCodec InCodec)
	: Codec(InCodec), State(MakeUnique<FState>())
{
	speex_bits_init(&State->Bits);
	State->Coder = speex_decoder_init(ArenaVoiceCodecLocal::ModeOf(Codec));
	int On = 1;
	speex_decoder_ctl(State->Coder, SPEEX_SET_ENH, &On);
}

FArenaVoiceDecoder::~FArenaVoiceDecoder()
{
	speex_decoder_destroy(State->Coder);
	speex_bits_destroy(&State->Bits);
}

bool FArenaVoiceDecoder::Decode(const uint8* Frame, TArray<int16>& Out)
{
	using namespace ArenaVoiceCodecLocal;
	uint8 Packed[LowBytes + HighBytes + 1] = {};
	int32 Num = ArenaVoiceCodec::GetFrameBytes(Codec);
	if (Codec == EArenaVoiceCodec::Wide)
	{
		if (Frame[0] >> 3 != LowHeader)
		{
			return false; // (of the other kinds of frames some ask the decoder to do something)
		}
		FMemory::Memcpy(Packed, Frame, LowBytes);
		uint8 Before = HighHeader;
		for (int32 i = 0; i < HighBytes; ++i)
		{
			Packed[LowBytes + i] = uint8(Before << 4 | Frame[LowBytes + i] >> 4);
			Before = Frame[LowBytes + i];
		}
		Packed[LowBytes + HighBytes] = uint8(Before << 4);
		++Num;
	}
	else
	{
		FMemory::Memcpy(Packed, Frame, Num);
	}
	short Samples[ArenaVoiceCodec::MaxFrameSamples] = {};
	speex_bits_read_from(&State->Bits, reinterpret_cast<char*>(Packed), Num);
	if (speex_decode(State->Coder, &State->Bits, Samples) != 0)
	{
		return false;
	}
	Out.Append(reinterpret_cast<const int16*>(Samples), ArenaVoiceCodec::GetFrameSamples(Codec));
	return true;
}
