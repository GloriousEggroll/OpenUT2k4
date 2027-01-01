// Runtime textures: cache PNG + .mips -> UTexture2D with the mip chain of the original, prepared on worker threads.
//
// Same settings the editor importer gives its textures (Tools/ImportUT2004.py Importer.import_textures):
// sRGB, world LOD group, the texture's own wrap / clamp addressing, mipmapped, no normal-map detection.
// UT2004 ships most textures block compressed (DXT1/3/5). They stay in that format: the smaller mips are used as they are
// stored, and the largest one, a PNG in the cache, gets back the very blocks it was decoded from (RecoverColorBlock). Textures
// stored without compression keep all their bits like in the original. Textures without smaller mips get none.
// arena.RuntimeTextureCompression 0 keeps everything uncompressed (4-8x the memory).

#include "ArenaRuntimeContentPrivate.h"
#include "Convert/ArenaConvImage.h"
#include "OpenUT2k4.h"
#include "Async/ParallelFor.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureCube.h"
#include "HAL/IConsoleManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeLock.h"
#include "Modules/ModuleManager.h"
#include "TextureResource.h"

namespace ArenaRuntimeTextures
{
	using namespace ArenaRuntimePrivate;

	static TAutoConsoleVariable<int32> CVarCompression(
		TEXT("arena.RuntimeTextureCompression"), 1,
		TEXT("Runtime content textures: 1 = block compressed like the originals (default), 0 = uncompressed BGRA8."),
		ECVF_Default);

	struct FMip
	{
		int32 W = 0, H = 0;
		TArray64<uint8> Data;
	};

	struct FDecoded
	{
		EPixelFormat Format = PF_B8G8R8A8;
		TArray<FMip> Mips;
		bool bValid = false;
		/** UE2 UClampMode / VClampMode TC_Clamp: the texture ends at its edge instead of repeating. */
		bool bClampU = false, bClampV = false;
	};
	using FDecodedPtr = TSharedPtr<FDecoded, ESPMode::ThreadSafe>;

	// ---- block compression (BC1 colour, BC3 = BC4-style alpha + BC1 colour) -----------------------

	uint16 To565(const float C[3])
	{
		const int32 R = FMath::Clamp(int32(C[0] * 31.f / 255.f + 0.5f), 0, 31);
		const int32 G = FMath::Clamp(int32(C[1] * 63.f / 255.f + 0.5f), 0, 63);
		const int32 B = FMath::Clamp(int32(C[2] * 31.f / 255.f + 0.5f), 0, 31);
		return uint16((R << 11) | (G << 5) | B);
	}
	void From565(uint16 V, int32 Out[3])
	{
		const int32 R = (V >> 11) & 31, G = (V >> 5) & 63, B = V & 31;
		Out[0] = (R << 3) | (R >> 2);
		Out[1] = (G << 2) | (G >> 4);
		Out[2] = (B << 3) | (B >> 2);
	}

	/** One channel (5 or 6 bits) of the end point X that gives (WeightA * A + WeightX * X) / (WeightA + WeightX) = Value, or -1. */
	int32 SolveEndPoint(int32 Bits, int32 A, int32 WeightA, int32 WeightX, int32 Value)
	{
		const int32 Sum = WeightA + WeightX, Max = (1 << Bits) - 1;
		const int32 Guess = FMath::Clamp((Sum * Value - WeightA * A) / WeightX, 0, 255) * Max / 255;
		for (int32 X = FMath::Max(Guess - 1, 0); X <= FMath::Min(Guess + 2, Max); ++X)
		{
			const int32 Full = Bits == 5 ? (X << 3) | (X >> 2) : (X << 2) | (X >> 4);
			if ((WeightA * A + WeightX * Full) / Sum == Value)
			{
				return X;
			}
		}
		return -1;
	}

	/**
	 * UT2004's textures are block compressed: finds the end points a decoded block of at most four colours was stored with, so that
	 * it comes out unchanged. bThree: BC1's mode of three colours is available too.
	 */
	bool RecoverColorBlock(const uint8 Px[16][4], bool bThree, uint8* Out)
	{
		int32 Colors[4][3], Num = 0;
		uint8 Which[16];
		for (int32 i = 0; i < 16; ++i)
		{
			int32 c = 0;
			while (c < Num && (Colors[c][0] != Px[i][2] || Colors[c][1] != Px[i][1] || Colors[c][2] != Px[i][0]))
			{
				++c;
			}
			if (c == Num)
			{
				if (Num == 4)
				{
					return false;
				}
				Colors[c][0] = Px[i][2]; Colors[c][1] = Px[i][1]; Colors[c][2] = Px[i][0];
				++Num;
			}
			Which[i] = uint8(c);
		}
		const auto Exact = [](const int32 C[3], uint16& E)
		{
			const float F[3] = { float(C[0]), float(C[1]), float(C[2]) };
			int32 Back[3];
			E = To565(F);
			From565(E, Back);
			return Back[0] == C[0] && Back[1] == C[1] && Back[2] == C[2];
		};
		// writes the block if the end points give all colours of it
		const auto Try = [&](uint16 E0, uint16 E1, bool bThreeMode)
		{
			if (bThreeMode ? E0 > E1 : E0 < E1)
			{
				Swap(E0, E1);
			}
			if (!bThreeMode && E0 == E1)
			{
				return false;
			}
			int32 P[4][3], Index[4] = { 0, 0, 0, 0 };
			From565(E0, P[0]);
			From565(E1, P[1]);
			for (int32 k = 0; k < 3; ++k)
			{
				P[2][k] = bThreeMode ? (P[0][k] + P[1][k]) / 2 : (2 * P[0][k] + P[1][k]) / 3;
				P[3][k] = (P[0][k] + 2 * P[1][k]) / 3;
			}
			for (int32 c = 0; c < Num; ++c)
			{
				int32 e = 0;
				const int32 NumEntries = bThreeMode ? 3 : 4;
				while (e < NumEntries && (P[e][0] != Colors[c][0] || P[e][1] != Colors[c][1] || P[e][2] != Colors[c][2]))
				{
					++e;
				}
				if (e == NumEntries)
				{
					return false;
				}
				Index[c] = e;
			}
			uint32 Indices = 0;
			for (int32 i = 0; i < 16; ++i)
			{
				Indices |= uint32(Index[Which[i]]) << (i * 2);
			}
			Out[0] = uint8(E0 & 0xFF); Out[1] = uint8(E0 >> 8);
			Out[2] = uint8(E1 & 0xFF); Out[3] = uint8(E1 >> 8);
			Out[4] = uint8(Indices); Out[5] = uint8(Indices >> 8); Out[6] = uint8(Indices >> 16); Out[7] = uint8(Indices >> 24);
			return true;
		};
		const auto Pack = [](int32 R, int32 G, int32 B) { return uint16((R << 11) | (G << 5) | B); };
		if (Num == 1)
		{
			// any other end point will do for a stored colour, the block uses only the first
			uint16 E;
			if (Exact(Colors[0], E))
			{
				return Try(E, E ? 0 : 0xFFFF, false);
			}
			// a mixed colour: every channel has its own pair of end points
			for (int32 Mode = 0; Mode < (bThree ? 2 : 1); ++Mode)
			{
				int32 A[3], B[3];
				bool bFound = true;
				for (int32 k = 0; k < 3 && bFound; ++k)
				{
					const int32 Bits = k == 1 ? 6 : 5, Max = (1 << Bits) - 1;
					bFound = false;
					for (int32 a = Colors[0][k] * Max / 255, Step = 0; Step < 8 && !bFound; ++Step)
					{
						const int32 T = a + ((Step & 1) ? (Step + 1) / 2 : -(Step / 2));
						if (T >= 0 && T <= Max)
						{
							const int32 Full = Bits == 5 ? (T << 3) | (T >> 2) : (T << 2) | (T >> 4);
							const int32 X = SolveEndPoint(Bits, Full, Mode ? 1 : 2, 1, Colors[0][k]);
							if (X >= 0)
							{
								A[k] = T;
								B[k] = X;
								bFound = true;
							}
						}
					}
				}
				if (bFound && Try(Pack(A[0], A[1], A[2]), Pack(B[0], B[1], B[2]), Mode != 0))
				{
					return true;
				}
			}
			return false;
		}
		// the two colours furthest apart, as every possible pair of palette entries
		int32 Far[2] = { 0, 1 }, Best = -1;
		for (int32 a = 0; a < Num; ++a)
		{
			for (int32 b = a + 1; b < Num; ++b)
			{
				int32 D = 0;
				for (int32 k = 0; k < 3; ++k) { D += FMath::Abs(Colors[a][k] - Colors[b][k]); }
				if (D > Best) { Best = D; Far[0] = a; Far[1] = b; }
			}
		}
		uint16 E[2];
		const bool bExact[2] = { Exact(Colors[Far[0]], E[0]), Exact(Colors[Far[1]], E[1]) };
		if (bExact[0] && bExact[1] && (Try(E[0], E[1], false) || (bThree && Try(E[0], E[1], true))))
		{
			return true;
		}
		static const int32 Mixes[3][2] = { { 2, 1 }, { 1, 2 }, { 1, 1 } }; // shares of the known and the unknown end point
		for (int32 s = 0; s < 2; ++s)
		{
			const int32* A = Colors[Far[s]];
			const int32* B = Colors[Far[1 - s]];
			for (int32 m = 0; m < (bThree ? 3 : 2) && bExact[s]; ++m)
			{
				const int32 R = SolveEndPoint(5, A[0], Mixes[m][0], Mixes[m][1], B[0]);
				const int32 G = SolveEndPoint(6, A[1], Mixes[m][0], Mixes[m][1], B[1]);
				const int32 Bl = SolveEndPoint(5, A[2], Mixes[m][0], Mixes[m][1], B[2]);
				if (R >= 0 && G >= 0 && Bl >= 0 && Try(E[s], Pack(R, G, Bl), m == 2))
				{
					return true;
				}
			}
		}
		// both are mixed: (2 X + Y) / 3 and (X + 2 Y) / 3
		int32 X[3], Y[3];
		for (int32 k = 0; k < 3; ++k)
		{
			const int32 A = Colors[Far[0]][k], B = Colors[Far[1]][k], Bits = k == 1 ? 6 : 5, Max = (1 << Bits) - 1;
			const int32 Guess = FMath::Clamp(2 * A - B, 0, 255) * Max / 255;
			bool bFound = false;
			for (int32 x = FMath::Max(Guess - 1, 0); x <= FMath::Min(Guess + 2, Max) && !bFound; ++x)
			{
				const int32 Full = Bits == 5 ? (x << 3) | (x >> 2) : (x << 2) | (x >> 4);
				for (int32 y = 0; y <= Max && !bFound; ++y)
				{
					const int32 FullY = Bits == 5 ? (y << 3) | (y >> 2) : (y << 2) | (y >> 4);
					if ((2 * Full + FullY) / 3 == A && (Full + 2 * FullY) / 3 == B)
					{
						X[k] = x;
						Y[k] = y;
						bFound = true;
					}
				}
			}
			if (!bFound)
			{
				return false;
			}
		}
		return Try(Pack(X[0], X[1], X[2]), Pack(Y[0], Y[1], Y[2]), false);
	}

	/** 16 BGRA pixels -> 8 bytes of BC1 colour ; bThree: may use BC1's three colour mode. */
	void EncodeColorBlock(const uint8 Px[16][4], uint8* Out, bool bThree = false)
	{
		if (RecoverColorBlock(Px, bThree, Out))
		{
			return;
		}
		// principal axis of the block colours (a few power iterations on the covariance)
		float Mean[3] = { 0, 0, 0 };
		for (int32 i = 0; i < 16; ++i) { Mean[0] += Px[i][2]; Mean[1] += Px[i][1]; Mean[2] += Px[i][0]; }
		for (float& M : Mean) { M /= 16.f; }
		float Cov[6] = { 0, 0, 0, 0, 0, 0 };
		for (int32 i = 0; i < 16; ++i)
		{
			const float R = Px[i][2] - Mean[0], G = Px[i][1] - Mean[1], B = Px[i][0] - Mean[2];
			Cov[0] += R * R; Cov[1] += R * G; Cov[2] += R * B; Cov[3] += G * G; Cov[4] += G * B; Cov[5] += B * B;
		}
		float Axis[3] = { 0.577f, 0.577f, 0.577f };
		for (int32 It = 0; It < 4; ++It)
		{
			const float X = Cov[0] * Axis[0] + Cov[1] * Axis[1] + Cov[2] * Axis[2];
			const float Y = Cov[1] * Axis[0] + Cov[3] * Axis[1] + Cov[4] * Axis[2];
			const float Z = Cov[2] * Axis[0] + Cov[4] * Axis[1] + Cov[5] * Axis[2];
			const float L = FMath::Sqrt(X * X + Y * Y + Z * Z);
			if (L < 1e-6f)
			{
				break;
			}
			Axis[0] = X / L; Axis[1] = Y / L; Axis[2] = Z / L;
		}
		float MinT = FLT_MAX, MaxT = -FLT_MAX;
		for (int32 i = 0; i < 16; ++i)
		{
			const float T = (Px[i][2] - Mean[0]) * Axis[0] + (Px[i][1] - Mean[1]) * Axis[1] + (Px[i][0] - Mean[2]) * Axis[2];
			MinT = FMath::Min(MinT, T);
			MaxT = FMath::Max(MaxT, T);
		}
		// inset the end points a little (reduces the error of the interpolated colours)
		const float Inset = (MaxT - MinT) / 32.f;
		MinT += Inset;
		MaxT -= Inset;
		float C0[3], C1[3];
		for (int32 k = 0; k < 3; ++k)
		{
			C0[k] = FMath::Clamp(Mean[k] + Axis[k] * MaxT, 0.f, 255.f);
			C1[k] = FMath::Clamp(Mean[k] + Axis[k] * MinT, 0.f, 255.f);
		}
		uint16 E0 = To565(C0), E1 = To565(C1);
		if (E0 < E1)
		{
			Swap(E0, E1);
		}
		uint32 Indices = 0;
		if (E0 != E1)
		{
			int32 P[4][3];
			From565(E0, P[0]);
			From565(E1, P[1]);
			for (int32 k = 0; k < 3; ++k)
			{
				P[2][k] = (2 * P[0][k] + P[1][k]) / 3;
				P[3][k] = (P[0][k] + 2 * P[1][k]) / 3;
			}
			for (int32 i = 0; i < 16; ++i)
			{
				int32 Best = 0, BestD = INT_MAX;
				for (int32 c = 0; c < 4; ++c)
				{
					const int32 dr = Px[i][2] - P[c][0], dg = Px[i][1] - P[c][1], db = Px[i][0] - P[c][2];
					const int32 D = dr * dr * 3 + dg * dg * 4 + db * db * 2;
					if (D < BestD) { BestD = D; Best = c; }
				}
				Indices |= uint32(Best) << (i * 2);
			}
		}
		Out[0] = uint8(E0 & 0xFF); Out[1] = uint8(E0 >> 8);
		Out[2] = uint8(E1 & 0xFF); Out[3] = uint8(E1 >> 8);
		Out[4] = uint8(Indices); Out[5] = uint8(Indices >> 8); Out[6] = uint8(Indices >> 16); Out[7] = uint8(Indices >> 24);
	}

	/** The 8 values of a BC3 alpha block. */
	void AlphaPalette(int32 A0, int32 A1, int32 P[8])
	{
		P[0] = A0;
		P[1] = A1;
		if (A0 > A1)
		{
			for (int32 k = 1; k < 7; ++k) { P[k + 1] = ((7 - k) * A0 + k * A1) / 7; }
		}
		else
		{
			for (int32 k = 1; k < 5; ++k) { P[k + 1] = ((5 - k) * A0 + k * A1) / 5; }
			P[6] = 0;
			P[7] = 255;
		}
	}

	/** 16 alpha values -> 8 bytes of BC3 alpha: unchanged when they come from such a block, like RecoverColorBlock. */
	void EncodeAlphaBlock(const uint8 Px[16][4], uint8* Out)
	{
		int32 Values[16], Num = 0, Max = 0, Min = 255, InnerMax = 0, InnerMin = 255;
		for (int32 i = 0; i < 16; ++i)
		{
			const int32 A = Px[i][3];
			int32 v = 0;
			while (v < Num && Values[v] != A) { ++v; }
			if (v == Num) { Values[Num++] = A; }
			Max = FMath::Max(Max, A);
			Min = FMath::Min(Min, A);
			if (A != 0 && A != 255)
			{
				InnerMax = FMath::Max(InnerMax, A);
				InnerMin = FMath::Min(InnerMin, A);
			}
		}
		int32 Pal[8];
		const auto Fits = [&](int32 A0, int32 A1)
		{
			AlphaPalette(A0, A1, Pal);
			for (int32 v = 0; v < Num; ++v)
			{
				int32 c = 0;
				while (c < 8 && Pal[c] != Values[v]) { ++c; }
				if (c == 8) { return false; }
			}
			return true;
		};
		int32 A0 = Max, A1 = Min;
		if (Num > 1 && Num <= 8 && !Fits(Max, Min) && !(InnerMin <= InnerMax && Fits(InnerMin, InnerMax) && (A0 = InnerMin, A1 = InnerMax, true)))
		{
			// the end points themselves do not occur
			const int32 Reach = FMath::Min(2 * (Max - Min) + 8, 48);
			bool bFound = false;
			for (int32 Hi = Max; Hi <= FMath::Min(Max + Reach, 255) && !bFound; ++Hi)
			{
				for (int32 Lo = Min; Lo >= FMath::Max(Min - Reach, 0) && !bFound; --Lo)
				{
					bFound = Hi > Lo && Fits(Hi, Lo);
					if (bFound) { A0 = Hi; A1 = Lo; }
				}
			}
		}
		AlphaPalette(A0, A1, Pal);
		Out[0] = uint8(A0);
		Out[1] = uint8(A1);
		uint64 Bits = 0;
		for (int32 i = 0; i < 16; ++i)
		{
			int32 Best = 0, BestD = INT_MAX;
			for (int32 c = 0; c < 8; ++c)
			{
				const int32 D = FMath::Abs(Px[i][3] - Pal[c]);
				if (D < BestD) { BestD = D; Best = c; }
			}
			Bits |= uint64(Best) << (i * 3);
		}
		for (int32 k = 0; k < 6; ++k) { Out[2 + k] = uint8(Bits >> (k * 8)); }
	}

	/** 16 alpha values -> 8 bytes of BC2 alpha (4 bits each). */
	void EncodeAlphaBlock4(const uint8 Px[16][4], uint8* Out)
	{
		for (int32 i = 0; i < 8; ++i)
		{
			Out[i] = uint8(((Px[i * 2][3] * 15 + 127) / 255) | (((Px[i * 2 + 1][3] * 15 + 127) / 255) << 4));
		}
	}

	/** BGRA8 mip -> BC1 / BC2 / BC3 (blocks padded by edge clamping for mips smaller than 4x4). */
	TArray64<uint8> Compress(const FMip& Mip, EPixelFormat Format)
	{
		const int32 BW = FMath::Max(1, (Mip.W + 3) / 4), BH = FMath::Max(1, (Mip.H + 3) / 4);
		const int32 BlockBytes = Format == PF_DXT1 ? 8 : 16;
		TArray64<uint8> Out;
		Out.SetNumUninitialized(int64(BW) * BH * BlockBytes);
		uint8 Px[16][4];
		for (int32 by = 0; by < BH; ++by)
		{
			for (int32 bx = 0; bx < BW; ++bx)
			{
				for (int32 y = 0; y < 4; ++y)
				{
					for (int32 x = 0; x < 4; ++x)
					{
						const int32 sx = FMath::Min(bx * 4 + x, Mip.W - 1), sy = FMath::Min(by * 4 + y, Mip.H - 1);
						FMemory::Memcpy(Px[y * 4 + x], &Mip.Data[(int64(sy) * Mip.W + sx) * 4], 4);
					}
				}
				uint8* Dst = &Out[(int64(by) * BW + bx) * BlockBytes];
				if (Format == PF_DXT1)
				{
					EncodeColorBlock(Px, Dst, true);
					continue;
				}
				if (Format == PF_DXT3)
				{
					EncodeAlphaBlock4(Px, Dst);
				}
				else
				{
					EncodeAlphaBlock(Px, Dst);
				}
				EncodeColorBlock(Px, Dst + 8);
			}
		}
		return Out;
	}

	/** 2x2 box filter (odd edges clamp). */
	FMip Downsample(const FMip& Src)
	{
		FMip Dst;
		Dst.W = FMath::Max(1, Src.W / 2);
		Dst.H = FMath::Max(1, Src.H / 2);
		Dst.Data.SetNumUninitialized(int64(Dst.W) * Dst.H * 4);
		for (int32 y = 0; y < Dst.H; ++y)
		{
			const int32 y0 = FMath::Min(y * 2, Src.H - 1), y1 = FMath::Min(y * 2 + 1, Src.H - 1);
			for (int32 x = 0; x < Dst.W; ++x)
			{
				const int32 x0 = FMath::Min(x * 2, Src.W - 1), x1 = FMath::Min(x * 2 + 1, Src.W - 1);
				const uint8* P00 = &Src.Data[(int64(y0) * Src.W + x0) * 4];
				const uint8* P01 = &Src.Data[(int64(y0) * Src.W + x1) * 4];
				const uint8* P10 = &Src.Data[(int64(y1) * Src.W + x0) * 4];
				const uint8* P11 = &Src.Data[(int64(y1) * Src.W + x1) * 4];
				uint8* D = &Dst.Data[(int64(y) * Dst.W + x) * 4];
				for (int32 c = 0; c < 4; ++c)
				{
					D[c] = uint8((P00[c] + P01[c] + P10[c] + P11[c] + 2) / 4);
				}
			}
		}
		return Dst;
	}

	enum class EUse
	{
		Texture,
		/** Uncompressed, all mips. */
		Pixels,
		/** Uncompressed, the largest mip only. */
		Largest,
	};
	FDecodedPtr Decode(const FString& ObjectPath, EUse Use = EUse::Texture)
	{
		FDecodedPtr Out = MakeShared<FDecoded, ESPMode::ThreadSafe>();
		const FString Base = FindByObjectPath(TEXT("textures"), ObjectPath);
		if (Base.IsEmpty())
		{
			return Out;
		}
		const TSharedPtr<FJsonObject> Meta = LoadJson(Base + TEXT(".json"));
		FString PngName;
		if (!Meta.IsValid() || !Meta->TryGetStringField(TEXT("png"), PngName))
		{
			return Out;
		}
		TArray64<uint8> Bytes;
		if (!FFileHelper::LoadFileToArray(Bytes, *(FPaths::GetPath(Base) / PngName)))
		{
			return Out;
		}
		static IImageWrapperModule& Module = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		const TSharedPtr<IImageWrapper> Wrapper = Module.CreateImageWrapper(EImageFormat::PNG);
		FMip Top;
		if (!Wrapper.IsValid() || !Wrapper->SetCompressed(Bytes.GetData(), Bytes.Num()) || !Wrapper->GetRaw(ERGBFormat::BGRA, 8, Top.Data))
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("RuntimeContent: cannot decode %s"), *PngName);
			return Out;
		}
		Top.W = int32(Wrapper->GetWidth());
		Top.H = int32(Wrapper->GetHeight());
		if (Top.W <= 0 || Top.H <= 0 || Top.Data.Num() != int64(Top.W) * Top.H * 4)
		{
			return Out;
		}
		Out->Mips.Add(MoveTemp(Top));
		if (Use == EUse::Largest)
		{
			Out->bValid = true;
			return Out;
		}
		// the smaller versions stored with the texture, else averages of the largest
		using ArenaConvImage::ETexFormat;
		int32 StoredFormat = 0;
		TArray<ArenaConvImage::FMip> Stored;
		FString MipsName;
		if (Meta->TryGetStringField(TEXT("mips"), MipsName) && ArenaConvImage::LoadMips(FPaths::GetPath(Base) / MipsName, StoredFormat, Stored))
		{
			for (const ArenaConvImage::FMip& M : Stored)
			{
				const FMip& Above = Out->Mips.Last();
				if (M.W != FMath::Max(1, Above.W / 2) || M.H != FMath::Max(1, Above.H / 2))
				{
					break;
				}
				FMip Next;
				Next.W = M.W;
				Next.H = M.H;
				if (StoredFormat == int32(ETexFormat::RGBA8))
				{
					Next.Data = M.Data;
				}
				else
				{
					FConvImage Image;
					FString Error;
					if (!ArenaConvImage::Decode(StoredFormat, M.Data.GetData(), M.Data.Num(), M.W, M.H, nullptr, Image, Error))
					{
						break;
					}
					for (int64 i = 0; i < Image.Pixels.Num(); i += 4)
					{
						Swap(Image.Pixels[i], Image.Pixels[i + 2]);
					}
					Next.Data = MoveTemp(Image.Pixels);
				}
				Out->Mips.Add(MoveTemp(Next));
			}
		}
		const int32 NumStored = Out->Mips.Num() - 1;
		double Levels = 0.0;
		// (what has a single size in its package is drawn from that at every distance: smoke_a, the snow; most flashes of weapons)
		const bool bSingle = NumStored == 0 && Meta->TryGetNumberField(TEXT("mip_count"), Levels) && Levels == 1.0;
		while (!bSingle && (Out->Mips.Last().W > 1 || Out->Mips.Last().H > 1))
		{
			FMip Next = Downsample(Out->Mips.Last());
			Out->Mips.Add(MoveTemp(Next));
		}
		FString Source;
		Meta->TryGetStringField(TEXT("format"), Source);
		const bool bBlocks = Source.StartsWith(TEXT("DXT"));
		const bool bBlockAligned = Out->Mips[0].W % 4 == 0 && Out->Mips[0].H % 4 == 0;
		if (Use == EUse::Texture && CVarCompression.GetValueOnAnyThread() != 0 && bBlockAligned && bBlocks)
		{
			bool bHasAlpha = false;
			for (int32 i = 0; i < Out->Mips.Num() && !bHasAlpha; ++i)
			{
				const TArray64<uint8>& Data = Out->Mips[i].Data;
				for (int64 k = 3; k < Data.Num() && !bHasAlpha; k += 4)
				{
					bHasAlpha = Data[k] != 255;
				}
			}
			Out->Format = !bHasAlpha ? PF_DXT1 : Source == TEXT("DXT3") ? PF_DXT3 : PF_DXT5;
			const int32 OwnFormat = int32(Out->Format == PF_DXT1 ? ETexFormat::DXT1 : Out->Format == PF_DXT3 ? ETexFormat::DXT3 : ETexFormat::DXT5);
			for (int32 i = 0; i < Out->Mips.Num(); ++i)
			{
				FMip& M = Out->Mips[i];
				M.Data = i > 0 && i <= NumStored && StoredFormat == OwnFormat ? MoveTemp(Stored[i - 1].Data) : Compress(M, Out->Format);
			}
		}
		const TSharedPtr<FJsonObject>* Hints = nullptr;
		if (Meta->TryGetObjectField(TEXT("material_hints"), Hints) && Hints->IsValid())
		{
			// UE2 ETexClampMode: 0 wrap, 1 clamp
			double Mode = 0.0;
			Out->bClampU = (*Hints)->TryGetNumberField(TEXT("u_clamp_mode"), Mode) && Mode == 1.0;
			Out->bClampV = (*Hints)->TryGetNumberField(TEXT("v_clamp_mode"), Mode) && Mode == 1.0;
		}
		Out->bValid = true;
		return Out;
	}

	/** Decoded data waiting for the game thread (filled by PrefetchTextures). */
	FCriticalSection PendingLock;
	TMap<FString, FDecodedPtr> Pending;

	FDecodedPtr TakePending(const FString& Key)
	{
		FScopeLock Lock(&PendingLock);
		FDecodedPtr Out;
		Pending.RemoveAndCopyValue(Key, Out);
		return Out;
	}
}

void ArenaRuntimePrivate::PrefetchTextures(const TArray<FString>& ObjectPaths)
{
	using namespace ArenaRuntimeTextures;
	TArray<FString> Todo;
	{
		FScopeLock Lock(&PendingLock);
		for (const FString& P : ObjectPaths)
		{
			if (!Pending.Contains(P.ToLower()))
			{
				Todo.AddUnique(P);
			}
		}
	}
	FScopeUs Timer(Stats().TextureUs);
	FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper")); // load on the game thread, not in a worker
	ParallelFor(Todo.Num(), [&](int32 i)
	{
		FDecodedPtr D = Decode(Todo[i]);
		FScopeLock Lock(&PendingLock);
		Pending.Add(Todo[i].ToLower(), D);
	});
}

void ArenaRuntimePrivate::TrimTextures()
{
	using namespace ArenaRuntimeTextures;
	FScopeLock Lock(&PendingLock);
	Pending.Reset();
}

bool ArenaRuntimePrivate::ReadPixels(const FString& ObjectPath, int32& OutWidth, int32& OutHeight, TArray64<uint8>& OutPixels)
{
	const ArenaRuntimeTextures::FDecodedPtr D = ArenaRuntimeTextures::Decode(ObjectPath, ArenaRuntimeTextures::EUse::Largest);
	if (!D->bValid)
	{
		return false;
	}
	OutWidth = D->Mips[0].W;
	OutHeight = D->Mips[0].H;
	OutPixels = MoveTemp(D->Mips[0].Data);
	return true;
}

UTextureCube* ArenaRuntimePrivate::BuildCube(const TArray<FString>& Faces)
{
	using namespace ArenaRuntimeTextures;
	FScopeUs Timer(Stats().TextureUs);
	if (Faces.Num() != 6)
	{
		return nullptr;
	}
	FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	FDecodedPtr Decoded[6];
	ParallelFor(6, [&](int32 i) { Decoded[i] = Decode(Faces[i], EUse::Pixels); });
	int32 Size = 0;
	for (const FDecodedPtr& D : Decoded)
	{
		if (D->bValid)
		{
			Size = FMath::Max(Size, FMath::Max(D->Mips[0].W, D->Mips[0].H));
		}
	}
	if (Size <= 0)
	{
		return nullptr;
	}
	Size = FMath::RoundUpToPowerOfTwo(FMath::Min(Size, 1024));
	UObject* Outer = AssetOuter();
	UTextureCube* Cube = NewObject<UTextureCube>(Outer, MakeUniqueObjectName(Outer, UTextureCube::StaticClass(), FName(*(AssetName(Faces[0]) + TEXT("_Cube")))), RF_Transient);
	FTexturePlatformData* PD = new FTexturePlatformData();
	PD->SizeX = PD->SizeY = Size;
	PD->SetIsCubemap(true);
	PD->SetNumSlices(6);
	PD->PixelFormat = PF_B8G8R8A8;
	TArray<FMip> Mips;
	Mips.SetNum(6);
	int64 Bytes = 0;
	for (int32 Level = 0, MipSize = Size; ; ++Level, MipSize /= 2)
	{
		for (int32 f = 0; f < 6; ++f)
		{
			// (UT2004 looks its faces up like Direct3D does)
			FMip& M = Mips[f];
			M.W = M.H = MipSize;
			M.Data.Reset();
			M.Data.SetNumZeroed(int64(MipSize) * MipSize * 4);
			if (Decoded[f]->bValid)
			{
				// (a face smaller than the others is stretched)
				const FMip* Src = &Decoded[f]->Mips[0];
				for (const FMip& Other : Decoded[f]->Mips)
				{
					Src = FMath::Max(Other.W, Other.H) >= MipSize ? &Other : Src;
				}
				for (int32 y = 0; y < MipSize; ++y)
				{
					const int64 SrcY = int64(y) * Src->H / MipSize;
					for (int32 x = 0; x < MipSize; ++x)
					{
						FMemory::Memcpy(&M.Data[(int64(y) * MipSize + x) * 4], &Src->Data[(SrcY * Src->W + int64(x) * Src->W / MipSize) * 4], 4);
					}
				}
			}
		}
		const int64 FaceBytes = Mips[0].Data.Num();
		FTexture2DMipMap* Mip = new FTexture2DMipMap(Mips[0].W, Mips[0].H, 1);
		PD->Mips.Add(Mip);
		Mip->BulkData.Lock(LOCK_READ_WRITE);
		uint8* Dst = static_cast<uint8*>(Mip->BulkData.Realloc(FaceBytes * 6));
		for (int32 f = 0; f < 6; ++f)
		{
			FMemory::Memcpy(Dst + FaceBytes * f, Mips[f].Data.GetData(), FaceBytes);
		}
		Mip->BulkData.Unlock();
		Bytes += FaceBytes * 6;
		if (MipSize <= 1)
		{
			break;
		}
	}
	Cube->SetPlatformData(PD);
	Cube->SRGB = false; // like the material textures
	Cube->LODGroup = TEXTUREGROUP_World;
	Cube->NeverStream = true;
	Cube->UpdateResource();
	++Stats().Textures;
	Stats().TextureBytes += Bytes;
	return Cube;
}

UTexture2D* ArenaRuntimePrivate::BuildTexture(const FString& ObjectPath, int32 MipSkip, bool bBytes)
{
	using namespace ArenaRuntimeTextures;
	FDecodedPtr D = TakePending(ObjectPath.ToLower());
	{
		FScopeUs Timer(Stats().TextureUs);
		if (!D.IsValid())
		{
			D = Decode(ObjectPath);
		}
		if (!D->bValid || D->Mips.Num() == 0)
		{
			return nullptr;
		}
		UObject* Outer = AssetOuter();
		UTexture2D* Tex = NewObject<UTexture2D>(Outer, MakeUniqueObjectName(Outer, UTexture2D::StaticClass(), FName(*AssetName(ObjectPath))), RF_Transient);
		FTexturePlatformData* PD = new FTexturePlatformData();
		int32 FirstMip = 0;
		while (FirstMip < MipSkip && D->Mips.IsValidIndex(FirstMip + 1))
		{
			const FMip& Next = D->Mips[FirstMip + 1];
			if (FMath::Max(Next.W, Next.H) < 64)
			{
				break;
			}
			++FirstMip;
		}
		PD->SizeX = D->Mips[FirstMip].W;
		PD->SizeY = D->Mips[FirstMip].H;
		PD->PixelFormat = D->Format;
		int64 Bytes = 0;
		for (int32 Index = FirstMip; Index < D->Mips.Num(); ++Index)
		{
			FMip& M = D->Mips[Index];
			FTexture2DMipMap* Mip = new FTexture2DMipMap(M.W, M.H, 1);
			PD->Mips.Add(Mip);
			Mip->BulkData.Lock(LOCK_READ_WRITE);
			void* Dst = Mip->BulkData.Realloc(M.Data.Num());
			FMemory::Memcpy(Dst, M.Data.GetData(), M.Data.Num());
			Mip->BulkData.Unlock();
			Bytes += M.Data.Num();
		}
		Tex->SetPlatformData(PD);
		Tex->SRGB = !bBytes;
		Tex->LODGroup = TEXTUREGROUP_World;
		Tex->NeverStream = true;
		Tex->AddressX = D->bClampU ? TA_Clamp : TA_Wrap;
		Tex->AddressY = D->bClampV ? TA_Clamp : TA_Wrap;
		Tex->UpdateResource();
		++Stats().Textures;
		Stats().TextureBytes += Bytes;
		return Tex;
	}
}
