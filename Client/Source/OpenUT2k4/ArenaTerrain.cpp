#include "ArenaTerrain.h"

#include "ArenaLevelBuilder.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeContentPrivate.h"
#include "ArenaUE2World.h"
#include "Async/ParallelFor.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "OpenUT2k4.h"
#include "UObject/Package.h"

namespace ArenaTerrainLocal
{
	/** Texture parameters of the master (UE2_TERRAIN_LAYERS in Tools/GenerateContent.py). */
	constexpr int32 MaxLayers = 20;

	struct FLayer
	{
		FString Material;
		FString AlphaMap;
		/** Texture coordinates from the world position in centimetres. */
		FLinearColor U = FLinearColor(0.f, 0.f, 0.f, 0.f), V = FLinearColor(0.f, 0.f, 0.f, 0.f);
		/** The alpha map's own size and values, empty for the solid layer at the bottom. */
		int32 Width = 0, Height = 0;
		TArray<uint8> Alpha;

		float At(float X, float Y) const
		{
			X = FMath::Clamp(X * Width - 0.5f, 0.f, float(Width - 1));
			Y = FMath::Clamp(Y * Height - 0.5f, 0.f, float(Height - 1));
			const int32 X0 = int32(X), Y0 = int32(Y), X1 = FMath::Min(X0 + 1, Width - 1), Y1 = FMath::Min(Y0 + 1, Height - 1);
			return FMath::BiLerp(float(Alpha[Y0 * Width + X0]), float(Alpha[Y0 * Width + X1]), float(Alpha[Y1 * Width + X0]), float(Alpha[Y1 * Width + X1]), X - X0, Y - Y0);
		}
	};

	/**
	 * The layers UT2004 draws (all of this measured in it): in the order of their slots, up to the first slot without a
	 * texture or an alpha map; mappers kept notes and decoration masks behind such a gap. The lowest one ignores its alpha map.
	 */
	TArray<FLayer> ReadLayers(const TSharedPtr<FJsonObject>& Terrain)
	{
		constexpr double Scale = ArenaUE2World::Scale;
		TArray<FLayer> Out;
		const TArray<TSharedPtr<FJsonValue>>* Slots = nullptr;
		if (!Terrain.IsValid() || !Terrain->TryGetArrayField(TEXT("layers"), Slots))
		{
			return Out;
		}
		FVector Grid(1.0);
		AArenaLevelBuilder::ReadJsonVector(Terrain, TEXT("terrain_scale"), Grid);
		for (const TSharedPtr<FJsonValue>& Value : *Slots)
		{
			const TSharedPtr<FJsonObject>* Slot = nullptr;
			if (!Value.IsValid() || !Value->TryGetObject(Slot) || Out.Num() >= MaxLayers)
			{
				break;
			}
			FLayer L;
			int32 Index = Out.Num();
			(*Slot)->TryGetNumberField(TEXT("index"), Index);
			(*Slot)->TryGetStringField(TEXT("texture"), L.Material);
			(*Slot)->TryGetStringField(TEXT("alpha_map"), L.AlphaMap);
			if (Index != Out.Num() || L.Material.IsEmpty() || (Index > 0 && L.AlphaMap.IsEmpty()))
			{
				break;
			}
			const TArray<TSharedPtr<FJsonValue>>* M = nullptr;
			if ((*Slot)->TryGetArrayField(TEXT("matrix"), M) && M->Num() == 8)
			{
				// UT2004 leaves out the matrix's own offset (and with it the layer's pan), and takes the height one unit up
				const auto Row = [&](int32 First)
				{
					return FLinearColor(float((*M)[First]->AsNumber() / Scale), float((*M)[First + 1]->AsNumber() / Scale), float((*M)[First + 2]->AsNumber() / Scale), float((*M)[First + 2]->AsNumber()));
				};
				L.U = Row(0);
				L.V = Row(4);
			}
			else
			{
				double US = 1.0, VS = 1.0;
				(*Slot)->TryGetNumberField(TEXT("u_scale"), US);
				(*Slot)->TryGetNumberField(TEXT("v_scale"), VS);
				L.U.R = float(1.0 / (Grid.X * (US == 0.0 ? 1.0 : US)));
				L.V.G = float(1.0 / (Grid.Y * (VS == 0.0 ? 1.0 : VS)));
			}
			Out.Add(MoveTemp(L));
		}
		return Out;
	}

	/**
	 * The layer of each square, by UT2004's own arithmetic (measured in it with alpha maps made for that; right for every square
	 * of eight maps). Each layer lowers the weight of those below it by its alpha, but as whole numbers from 0 to 255 and not
	 * from 0 to 1: they are multiplied by 1 - alpha, and what doesn't fit into a byte is lost. So the lowest layer also gets
	 * squares it can't be seen on. The heaviest sum of the four corners wins, the lower layer if two are the same; the lowest
	 * one starts with a weight of 1 whatever its own alpha map says.
	 */
	UArenaTerrainFloor* MakeFloor(const TSharedPtr<FJsonObject>& Terrain, const TArray<FLayer>& Layers, int32 Width, int32 Height)
	{
		const int32 Num = Layers.Num();
		UArenaTerrainFloor* Floor = NewObject<UArenaTerrainFloor>(GetTransientPackage());
		FVector Grid(1.0), Middle(0.0);
		AArenaLevelBuilder::ReadJsonVector(Terrain, TEXT("terrain_scale"), Grid);
		AArenaLevelBuilder::ReadJsonVector(Terrain, TEXT("location"), Middle);
		Floor->Side = FVector2D(Grid.X, Grid.Y);
		Floor->Corner = FVector2D(Middle.X - Width * 0.5 * Grid.X, Middle.Y - Height * 0.5 * Grid.Y);
		Floor->Size = FIntPoint(Width - 1, Height - 1);
		for (const FLayer& L : Layers)
		{
			Floor->Materials.Add(L.Material);
		}
		TArray<uint8> Weights;
		Weights.SetNumZeroed(Width * Height * Num);
		ParallelFor(Height, [&](int32 Y)
		{
			for (int32 X = 0; X < Width; ++X)
			{
				uint8* Own = &Weights[(Y * Width + X) * Num];
				Own[0] = 1;
				for (int32 i = 1; i < Num; ++i)
				{
					const FLayer& L = Layers[i];
					const uint8 Alpha = L.Alpha.Num() ? L.Alpha[Y * L.Height / Height * L.Width + X * L.Width / Width] : 0;
					for (int32 Below = 0; Below < i; ++Below)
					{
						Own[Below] = uint8(Own[Below] * (1 - Alpha));
					}
					Own[i] = Alpha;
				}
			}
		});
		Floor->Squares.SetNumZeroed(Floor->Size.X * Floor->Size.Y);
		ParallelFor(Floor->Size.Y, [&](int32 Y)
		{
			for (int32 X = 0; X < Floor->Size.X; ++X)
			{
				const uint8* Corners[4] = { &Weights[(Y * Width + X) * Num], &Weights[(Y * Width + X + 1) * Num], &Weights[((Y + 1) * Width + X) * Num], &Weights[((Y + 1) * Width + X + 1) * Num] };
				int32 Most = -1;
				for (int32 i = 0; i < Num; ++i)
				{
					const int32 Sum = Corners[0][i] + Corners[1][i] + Corners[2][i] + Corners[3][i];
					if (Sum > Most)
					{
						Most = Sum;
						Floor->Squares[Y * Floor->Size.X + X] = uint8(i);
					}
				}
			}
		});
		return Floor;
	}

	/** Four alpha maps in the channels of one texture. */
	UTexture2D* MakeWeights(const TArray<FLayer>& Layers, int32 First, int32 Width, int32 Height)
	{
		UTexture2D* Texture = UTexture2D::CreateTransient(Width, Height, PF_B8G8R8A8); // (no name: a second object of the same name replaces the first)
		if (!Texture)
		{
			return nullptr;
		}
		Texture->SRGB = false;
		Texture->Filter = TF_Bilinear;
		Texture->AddressX = Texture->AddressY = TA_Clamp;
		Texture->NeverStream = true;
		uint8* Data = static_cast<uint8*>(Texture->GetPlatformData()->Mips[0].BulkData.Lock(LOCK_READ_WRITE));
		FMemory::Memzero(Data, SIZE_T(Width) * Height * 4);
		constexpr int32 Offsets[4] = { 2, 1, 0, 3 }; // r, g, b, a in BGRA
		for (int32 i = 0; i < 4 && Layers.IsValidIndex(First + i); ++i)
		{
			const FLayer& L = Layers[First + i];
			if (L.Alpha.Num() == 0)
			{
				continue;
			}
			const bool bSame = L.Width == Width && L.Height == Height;
			for (int32 Y = 0; Y < Height; ++Y)
			{
				for (int32 X = 0; X < Width; ++X)
				{
					Data[(Y * Width + X) * 4 + Offsets[i]] = bSame ? L.Alpha[Y * Width + X]
						: uint8(FMath::RoundToInt(L.At((X + 0.5f) / Width, (Y + 0.5f) / Height)));
				}
			}
		}
		Texture->GetPlatformData()->Mips[0].BulkData.Unlock();
		Texture->UpdateResource();
		return Texture;
	}
}

FString UArenaTerrainFloor::GetMaterialAt(const FVector& Location) const
{
	const int32 X = FMath::FloorToInt32((Location.X - Corner.X) / Side.X), Y = FMath::FloorToInt32((Location.Y - Corner.Y) / Side.Y);
	return X >= 0 && Y >= 0 && X < Size.X && Y < Size.Y ? Materials[Squares[Y * Size.X + X]] : FString();
}

void ArenaTerrain::AppendMaterials(const TSharedPtr<FJsonObject>& Terrain, TArray<FString>& Out)
{
	for (const ArenaTerrainLocal::FLayer& L : ArenaTerrainLocal::ReadLayers(Terrain))
	{
		Out.AddUnique(L.Material);
	}
}

UMaterialInterface* ArenaTerrain::CreateMaterial(const TSharedPtr<FJsonObject>& Terrain, int32 Width, int32 Height, UArenaTerrainFloor*& OutFloor)
{
	using namespace ArenaTerrainLocal;
	check(IsInGameThread());
	OutFloor = nullptr;
	TArray<FLayer> Layers = ReadLayers(Terrain);
	if (Layers.Num() == 0 || Width <= 0 || Height <= 0)
	{
		return nullptr;
	}
	ParallelFor(Layers.Num(), [&](int32 i)
	{
		FLayer& L = Layers[i];
		TArray64<uint8> Pixels;
		if (i > 0 && ArenaRuntimePrivate::ReadPixels(L.AlphaMap, L.Width, L.Height, Pixels))
		{
			L.Alpha.SetNumUninitialized(L.Width * L.Height);
			for (int32 P = 0; P < L.Alpha.Num(); ++P)
			{
				L.Alpha[P] = Pixels[int64(P) * 4 + 3];
			}
		}
	});
	OutFloor = Width > 1 && Height > 1 ? MakeFloor(Terrain, Layers, Width, Height) : nullptr;
	// a layer that is empty everywhere is not worth drawing, neither is what a solid one covers
	for (int32 i = Layers.Num() - 1; i > 0; --i)
	{
		const uint8 Most = Layers[i].Alpha.Num() ? FMath::Max(Layers[i].Alpha) : 0;
		if (Most == 0)
		{
			Layers.RemoveAt(i);
		}
		else if (FMath::Min(Layers[i].Alpha) == 255)
		{
			Layers.RemoveAt(0, i);
			Layers[0].Alpha.Reset();
			break;
		}
	}
	UMaterialInterface* Master = ArenaRuntimePrivate::GetMaster(TEXT("M_ImportedTerrain"));
	UMaterialInstanceDynamic* Material = Master ? UMaterialInstanceDynamic::Create(Master, ArenaRuntimePrivate::AssetOuter()) : nullptr;
	if (!Material)
	{
		return nullptr;
	}
	FIntPoint Size(1, 1);
	int32 Srgb = 0;
	for (int32 i = 0; i < Layers.Num(); ++i)
	{
		const FLayer& L = Layers[i];
		if (L.Alpha.Num())
		{
			Size = Size.ComponentMax(FIntPoint(L.Width, L.Height));
		}
		// a Shader as a layer: its texture
		const TArray<FString> Textures = ArenaRuntimePrivate::MaterialBaseTextures({ L.Material });
		if (UTexture2D* Texture = ArenaRuntimeContent::LoadTextureByObjectPath(Textures.Num() ? Textures[0] : L.Material, true))
		{
			Material->SetTextureParameterValue(FName(*FString::Printf(TEXT("Layer%d"), i)), Texture);
			Srgb |= Texture->SRGB ? 1 << i : 0;
		}
		Material->SetVectorParameterValue(FName(*FString::Printf(TEXT("LayerU%d"), i)), L.U);
		Material->SetVectorParameterValue(FName(*FString::Printf(TEXT("LayerV%d"), i)), L.V);
	}
	Material->SetScalarParameterValue(TEXT("LayerCount"), float(Layers.Num()));
	Material->SetScalarParameterValue(TEXT("LayerSRGB"), float(Srgb));
	for (int32 First = 0; First < Layers.Num(); First += 4)
	{
		if (UTexture2D* Weights = MakeWeights(Layers, First, Size.X, Size.Y))
		{
			Material->SetTextureParameterValue(FName(*FString::Printf(TEXT("Weights%d"), First / 4)), Weights);
		}
	}
	// a texel of an alpha map belongs to a vertex of the terrain
	FVector Grid(1.0), Middle(0.0);
	AArenaLevelBuilder::ReadJsonVector(Terrain, TEXT("terrain_scale"), Grid);
	AArenaLevelBuilder::ReadJsonVector(Terrain, TEXT("location"), Middle);
	Material->SetVectorParameterValue(TEXT("WeightMap"), FLinearColor(float(1.0 / (Width * Grid.X)), float(1.0 / (Height * Grid.Y)),
		float((Width * 0.5 - Middle.X / Grid.X + 0.5) / Width), float((Height * 0.5 - Middle.Y / Grid.Y + 0.5) / Height)));
	ArenaRuntimeContent::KeepAlive(Material);
	return Material;
}
