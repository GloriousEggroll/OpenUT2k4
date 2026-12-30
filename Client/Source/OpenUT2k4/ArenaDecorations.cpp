#include "ArenaDecorations.h"

#include "ArenaBakedLight.h"
#include "ArenaDrawOrder.h"
#include "ArenaRuntimeContent.h"
#include "ArenaSkybox.h"
#include "ArenaUE2World.h"
#include "ArenaUserSettings.h"
#include "Async/ParallelFor.h"
#include "Dom/JsonObject.h"
#include "DynamicMeshBuilder.h"
#include "GlobalRenderResources.h"
#include "LocalVertexFactory.h"
#include "MaterialShared.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialRenderProxy.h"
#include "MeshElementCollector.h"
#include "OpenUT2k4.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveUniformShaderParametersBuilder.h"
#include "SceneView.h"
#include "StaticMeshResources.h"

namespace ArenaDecorationsLocal
{
	/** (a map with more than these is broken) */
	constexpr int32 MaxPieces = 400000, MaxVertices = 40000000;
	/** What LitDirectional makes of a sun that shines straight on a triangle. */
	constexpr float SunShare = 2.575f;
	/** Bits of the custom depth that tell which piece and which of its blades a pixel shows (UE2_GROWN in Tools/GenerateContent.py), and how many are for the blade at most. */
	constexpr int32 OrderBits = 10, MaxBladeBits = 6;
	/** The table of the sectors that were drawn before one: that many numbers of the custom primitive data (from 20 on), with as many bits as a float is exact for. */
	constexpr int32 TableWords = 16, WordBits = 24;

	/** The highest EDetailMode that is shown, -1: no decorations at all. */
	TAtomic<int32> ShownDetail{ 2 };

	/** UT2004's random numbers, from 0 to 1. */
	struct FNumbers
	{
		uint32 State = 0;

		double Next()
		{
			State = State * 196314165u + 907633515u;
			return (State & 0x7fffffu) / 8388608.0;
		}
	};

	struct FRange
	{
		double Min = 0.0, Max = 0.0;

		/** Of a random number from 0 to 1. */
		double At(double Share) const { return Max - Share * (Max - Min); }
	};

	FRange ReadRange(const TArray<TSharedPtr<FJsonValue>>* Ends)
	{
		return Ends && Ends->Num() == 2 ? FRange{ (*Ends)[0]->AsNumber(), (*Ends)[1]->AsNumber() } : FRange();
	}

	FRange ReadRange(const FJsonObject& Of, const TCHAR* Key)
	{
		const TArray<TSharedPtr<FJsonValue>>* Ends = nullptr;
		return ReadRange(Of.TryGetArrayField(Key, Ends) ? Ends : nullptr);
	}

	double ReadNumber(const FJsonObject& Of, const TCHAR* Key, double Default = 0.0)
	{
		double Value = Default;
		return Of.TryGetNumberField(Key, Value) ? Value : Default;
	}

	bool ReadBool(const FJsonObject& Of, const TCHAR* Key)
	{
		bool bValue = false;
		return Of.TryGetBoolField(Key, bValue) && bValue;
	}

	/** An angle as UE2 keeps it: whole numbers, 65536 a turn. It makes them of 65535 (measured). */
	int32 ToUnits(double Turns) { return int32(Turns * 65535.0); }
	float ToDegrees(int32 Units) { return float(Units * (360.0 / 65536.0)); }
}

bool FArenaDecorations::Strew(const FJsonObject& Record, const FGround& Ground, TFunctionRef<TConstArrayView<uint8>(int64, int64)> ReadMap)
{
	using namespace ArenaDecorationsLocal;
	const int32 W = Ground.Size.X, H = Ground.Size.Y, NumVertices = W * H;
	const TArray<TSharedPtr<FJsonValue>>* Records = nullptr;
	if (W < 2 || H < 2 || Ground.Places.Num() != NumVertices || !Record.TryGetArrayField(TEXT("layers"), Records))
	{
		return false;
	}
	/** What only matters while they are strewn. */
	struct FRules
	{
		TConstArrayView<uint8> Density, Sizes, Tints;
		FRange Scale[3], Share;
		int32 MaxPerQuad = 0, Seed = 0;
		bool bAlign = false, bRandomYaw = false, bOnInvisible = false, bNoGroundLight = false;
	};
	TArray<FRules> Rules;
	for (const TSharedPtr<FJsonValue>& Value : *Records)
	{
		const TSharedPtr<FJsonObject> L = Value->AsObject();
		// (none: true, and the map stays empty)
		const auto Read = [&](const TCHAR* Key, int32 Channels, TConstArrayView<uint8>& Out)
		{
			const double At = ReadNumber(*L, Key, -1.0);
			Out = At > 0.0 ? ReadMap(int64(At), int64(NumVertices) * Channels) : TConstArrayView<uint8>();
			return At < 0.0 || Out.Num() == NumVertices * Channels;
		};
		FRules R;
		FLayer Layer;
		if (!L.IsValid() || !L->TryGetStringField(TEXT("static_mesh"), Layer.Mesh) || !Read(TEXT("density"), 1, R.Density) || R.Density.IsEmpty()
			|| !Read(TEXT("scale_map"), 1, R.Sizes) || !Read(TEXT("color_map"), 3, R.Tints))
		{
			continue;
		}
		const TArray<TSharedPtr<FJsonValue>>* Axes = nullptr;
		for (int32 i = 0; i < 3 && L->TryGetArrayField(TEXT("scale"), Axes) && Axes->Num() == 3; ++i)
		{
			const TArray<TSharedPtr<FJsonValue>>* Ends = nullptr;
			R.Scale[i] = ReadRange((*Axes)[i]->TryGetArray(Ends) ? Ends : nullptr);
		}
		const FRange Fade = ReadRange(*L, TEXT("fade"));
		R.Share = ReadRange(*L, TEXT("density_multiplier"));
		R.MaxPerQuad = FMath::Min(int32(ReadNumber(*L, TEXT("max_per_quad"))), 1000);
		R.Seed = int32(ReadNumber(*L, TEXT("seed")));
		R.bAlign = ReadBool(*L, TEXT("align"));
		R.bRandomYaw = ReadBool(*L, TEXT("random_yaw"));
		R.bOnInvisible = ReadBool(*L, TEXT("on_invisible"));
		R.bNoGroundLight = ReadBool(*L, TEXT("no_terrain_light"));
		Layer.Index = int32(ReadNumber(*L, TEXT("index")));
		Layer.FadeStart = float(Fade.Min);
		Layer.FadeEnd = float(Fade.Max);
		Layer.DrawOrder = int32(ReadNumber(*L, TEXT("draw_order")));
		Layer.Detail = int32(ReadNumber(*L, TEXT("detail")));
		Layer.bLitBySuns = ReadBool(*L, TEXT("lit_by_sun"));
		Rules.Add(R);
		Layers.Add(MoveTemp(Layer));
	}
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	for (int32 i = 0; Record.TryGetArrayField(TEXT("suns"), List) && i < List->Num() && i < 32; ++i)
	{
		const TArray<TSharedPtr<FJsonValue>>* Axes = nullptr;
		const bool bRead = (*List)[i]->TryGetArray(Axes) && Axes->Num() == 3;
		Suns.Add(bRead ? FVector3f(float((*Axes)[0]->AsNumber()), float((*Axes)[1]->AsNumber()), float((*Axes)[2]->AsNumber())) : FVector3f::ZeroVector);
	}
	const TArray<TSharedPtr<FJsonValue>>* SunsOf = nullptr;
	Record.TryGetArrayField(TEXT("sector_suns"), SunsOf);
	bNearSectorsFirst = ReadBool(Record, TEXT("near_sectors_first"));

	const int32 Size = FMath::Max(1, int32(ReadNumber(Record, TEXT("sector_size"), 16.0)));
	SectorSize = Size;
	Corner = FVector2f(Ground.Places[0]);
	Quad = FVector2f(Ground.Places[1].X, Ground.Places[W].Y) - Corner;
	const double Lift = ReadNumber(Record, TEXT("offset"));
	const FIntPoint NumSectors(W / Size, H / Size);
	for (int32 Number = 0; Number < NumSectors.X * NumSectors.Y && Layers.Num() > 0; ++Number)
	{
		const FIntPoint Begin(Number % NumSectors.X * Size, Number / NumSectors.X * Size), End(FMath::Min(Begin.X + Size, W - 1), FMath::Min(Begin.Y + Size, H - 1));
		FSector Sector;
		for (int32 i = 0; i < Layers.Num(); ++i)
		{
			const FRules& R = Rules[i];
			FRun Run;
			Run.Layer = i;
			Run.First = Pieces.Num();
			FNumbers Numbers{ uint32(Number) + uint32(R.Seed) };
			for (int32 y = Begin.Y; y < End.Y; ++y)
			{
				for (int32 x = Begin.X; x < End.X; ++x)
				{
					const int32 V = y * W + x;
					if (!R.bOnInvisible && !Ground.Visible.IsEmpty() && !(Ground.Visible.IsValidIndex(V >> 5) && (Ground.Visible[V >> 5] >> (V & 31) & 1u)))
					{
						continue;
					}
					const double Density = R.Density[V] / 255.0;
					for (int32 k = 0; k < R.MaxPerQuad; ++k)
					{
						const double Chance = Numbers.Next(), Of = Numbers.Next();
						if (Chance >= Density * R.Share.At(Of))
						{
							continue;
						}
						double Px = Numbers.Next(), Py = Numbers.Next();
						if (Px <= Py)
						{
							const double Old = Px;
							Px = 1.0 - Py;
							Py = 1.0 - Old;
						}
						const double Yaw = R.bRandomYaw ? Numbers.Next() : 0.0;
						double Scale[3];
						for (int32 Axis = 0; Axis < 3; ++Axis)
						{
							Scale[Axis] = R.Scale[Axis].At(Numbers.Next()) * (R.Sizes.IsEmpty() ? 1.0 : R.Sizes[V] / 255.0);
						}
						if (Scale[0] == 0.0 && Scale[1] == 0.0 && Scale[2] == 0.0)
						{
							continue;
						}
						// the triangle of the first corner, the opposite one and one of the others
						const FVector A(Ground.Places[V]), B(Ground.Places[V + 1]), C(Ground.Places[V + W]), D(Ground.Places[V + W + 1]);
						const bool bLower = Px > Py;
						FVector Up = bLower ? (B - A) ^ (D - A) : (D - A) ^ (C - A);
						Up = (Up.Z < 0.0 ? -Up : Up).GetSafeNormal();
						FVector Place(A.X + Px * (B.X - A.X), A.Y + Py * (C.Y - A.Y),
							A.Z + (bLower ? Px * (B.Z - A.Z) + Py * (D.Z - B.Z) : Py * (C.Z - A.Z) + Px * (D.Z - C.Z)));
						Place += (R.bAlign ? Up : FVector::UpVector) * Lift;
						int32 Pitch = 0, Turn = 0;
						if (R.bAlign)
						{
							Pitch = ToUnits(FMath::Atan2(Up.Z, FMath::Sqrt(Up.X * Up.X + Up.Y * Up.Y)) / UE_DOUBLE_TWO_PI) - 16384;
							Turn = ToUnits(Up.X == 0.0 && Up.Y == 0.0 ? 0.5 : FMath::Atan2(Up.Y, Up.X) / UE_DOUBLE_TWO_PI);
						}
						if (R.bRandomYaw)
						{
							Turn = ToUnits(Yaw);
						}
						FPiece& Piece = Pieces.AddDefaulted_GetRef();
						Piece.Place = FVector3f(Place);
						Piece.Turn = FRotator3f(ToDegrees(Pitch), ToDegrees(Turn), 0.f);
						Piece.Scale = FVector3f(float(Scale[0]), float(Scale[1]), float(Scale[2]));
						Piece.Color = R.bNoGroundLight || Ground.Colors.Num() != NumVertices ? FColor(127, 127, 127) : Ground.Colors[V];
						if (!R.Tints.IsEmpty())
						{
							const uint8* Tint = &R.Tints[V * 3];
							Piece.Color = FColor(uint8(Piece.Color.R * Tint[0] / 255), uint8(Piece.Color.G * Tint[1] / 255), uint8(Piece.Color.B * Tint[2] / 255), Piece.Color.A);
						}
					}
				}
			}
			Run.Num = Pieces.Num() - Run.First;
			if (Run.Num > 0)
			{
				Sector.Runs.Add(Run);
			}
			if (Pieces.Num() > MaxPieces)
			{
				UE_LOG(LogOpenUT2k4, Warning, TEXT("Decorations: more than %d pieces on a terrain, the others are left out"), MaxPieces);
				Layers.SetNum(0);
				Rules.SetNum(0);
				Sectors.Reset();
				Pieces.Reset();
				return false;
			}
		}
		if (Sector.Runs.Num() > 0)
		{
			for (int32 y = Begin.Y; y <= End.Y; ++y)
			{
				for (int32 x = Begin.X; x <= End.X; ++x)
				{
					Sector.Box += FVector(Ground.Places[y * W + x]);
				}
			}
			Sector.Number = Number;
			Sector.At = FIntPoint(Number % NumSectors.X, Number / NumSectors.X);
			Sector.Suns = SunsOf && SunsOf->IsValidIndex(Number) ? uint32((*SunsOf)[Number]->AsNumber()) : 0u;
			Sectors.Add(MoveTemp(Sector));
		}
	}
	return Pieces.Num() > 0;
}

// ---------------------------------------------------------------------------------------------
// The scene proxy
// ---------------------------------------------------------------------------------------------

class FArenaDecorationsProxy final : public FPrimitiveSceneProxy
{
public:
	/**
	 * What the vertices hold: texture coordinates, the mesh's second ones, the place of the piece (2, and x of 3) and the light of the
	 * suns (y of 3), see ue2_decoration in Tools/GenerateContent.py; the colour of the piece, and as its alpha the number of the blade.
	 */
	static constexpr int32 NumTexCoords = 4;

	explicit FArenaDecorationsProxy(const UArenaDecorationsComponent& Comp)
		: FPrimitiveSceneProxy(&Comp)
		, What(Comp.Decorations.ToSharedRef())
		, Covers(Comp.Covers)
		, BladeBits(Comp.BladeBits)
		, FirstBlade(Comp.FirstBlade)
		, NumBlades(Comp.NumBlades)
		, VertexFactory(GetScene().GetFeatureLevel(), "ArenaDecorations")
		, SkyScale(Comp.Sky.IsValid() ? float(AArenaSkybox::Distance) : 1.f)
	{
		bVerifyUsedMaterials = false;
		for (const UArenaDecorationsComponent::FMesh& Mesh : Comp.Meshes)
		{
			TArray<FPart>& Of = Parts.AddDefaulted_GetRef();
			for (const UArenaDecorationsComponent::FPart& Part : Mesh.Parts)
			{
				MaterialRelevance |= Comp.Materials[Part.Material]->GetRelevance_Concurrent(GetScene().GetShaderPlatform());
				Of.Add({ Comp.Materials[Part.Material]->GetRenderProxy(), Part.Cover != INDEX_NONE ? Comp.Materials[Part.Cover]->GetRenderProxy() : nullptr, Part.Indices });
			}
		}
		// all pieces, one after the other
		TArray<int32> LayerOf;
		LayerOf.SetNumUninitialized(What->Pieces.Num());
		TArray<uint32> SunsOf;
		SunsOf.SetNumUninitialized(What->Pieces.Num());
		for (const FArenaDecorations::FSector& Sector : What->Sectors)
		{
			for (const FArenaDecorations::FRun& Run : Sector.Runs)
			{
				for (int32 i = Run.First; i < Run.First + Run.Num; ++i)
				{
					LayerOf[i] = Run.Layer;
					SunsOf[i] = Sector.Suns;
				}
			}
		}
		FirstVertices.SetNumUninitialized(What->Pieces.Num());
		NumVertices = 0;
		for (int32 i = 0; i < What->Pieces.Num(); ++i)
		{
			FirstVertices[i] = NumVertices;
			NumVertices += Comp.Meshes[LayerOf[i]].Places.Num();
		}
		Buffers.PositionVertexBuffer.Init(NumVertices, false);
		Buffers.StaticMeshVertexBuffer.SetUseFullPrecisionUVs(true);
		Buffers.StaticMeshVertexBuffer.Init(NumVertices, NumTexCoords, false);
		Buffers.ColorVertexBuffer.Init(NumVertices, false);
		ParallelFor(What->Pieces.Num(), [&](int32 i)
		{
			const FArenaDecorations::FPiece& Piece = What->Pieces[i];
			const UArenaDecorationsComponent::FMesh& Mesh = Comp.Meshes[LayerOf[i]];
			const FMatrix44f Turn = FRotationMatrix44f(Piece.Turn);
			const FVector3f Shrink(Piece.Scale.X != 0.f ? 1.f / Piece.Scale.X : 0.f, Piece.Scale.Y != 0.f ? 1.f / Piece.Scale.Y : 0.f, Piece.Scale.Z != 0.f ? 1.f / Piece.Scale.Z : 0.f);
			const bool bLit = What->Layers[LayerOf[i]].bLitBySuns;
			for (int32 v = 0; v < Mesh.Places.Num(); ++v)
			{
				const uint32 At = FirstVertices[i] + v;
				const FVector3f Normal = FVector3f(Turn.TransformVector(Mesh.Normals[v] * Shrink)).GetSafeNormal(UE_SMALL_NUMBER, FVector3f::UpVector);
				float Light = bLit ? 0.f : 1.f;
				for (int32 Sun = 0; bLit && Sun < What->Suns.Num(); ++Sun)
				{
					Light += SunsOf[i] >> Sun & 1u ? ArenaDecorationsLocal::SunShare * FMath::Max(0.f, FVector3f::DotProduct(Normal, What->Suns[Sun])) : 0.f;
				}
				const FVector3f Side = FVector3f(Normal.Z, 0.f, -Normal.X).GetSafeNormal(UE_SMALL_NUMBER, FVector3f::ForwardVector);
				Buffers.PositionVertexBuffer.VertexPosition(At) = Piece.Place + FVector3f(Turn.TransformVector(Mesh.Places[v] * Piece.Scale));
				Buffers.StaticMeshVertexBuffer.SetVertexTangents(At, Side, Normal ^ Side, Normal);
				Buffers.StaticMeshVertexBuffer.SetVertexUV(At, 0, Mesh.UV0[v]);
				Buffers.StaticMeshVertexBuffer.SetVertexUV(At, 1, Mesh.UV1[v]);
				Buffers.StaticMeshVertexBuffer.SetVertexUV(At, 2, FVector2f(Piece.Place.X, Piece.Place.Y));
				Buffers.StaticMeshVertexBuffer.SetVertexUV(At, 3, FVector2f(Piece.Place.Z, FMath::Min(Light, 2.f)));
				Buffers.ColorVertexBuffer.VertexColor(At) = FColor(Piece.Color.R, Piece.Color.G, Piece.Color.B, uint8(Covers[LayerOf[i]].Get(Mesh.Blades[v])));
			}
		});
	}

	virtual ~FArenaDecorationsProxy() override
	{
		Buffers.PositionVertexBuffer.ReleaseResource();
		Buffers.StaticMeshVertexBuffer.ReleaseResource();
		Buffers.ColorVertexBuffer.ReleaseResource();
		VertexFactory.ReleaseResource();
	}

	virtual void CreateRenderThreadResources(FRHICommandListBase& RHICmdList) override
	{
		Buffers.PositionVertexBuffer.InitResource(RHICmdList);
		Buffers.StaticMeshVertexBuffer.InitResource(RHICmdList);
		Buffers.ColorVertexBuffer.InitResource(RHICmdList);
		FLocalVertexFactory::FDataType Data;
		Buffers.PositionVertexBuffer.BindPositionVertexBuffer(&VertexFactory, Data);
		Buffers.StaticMeshVertexBuffer.BindTangentVertexBuffer(&VertexFactory, Data);
		Buffers.StaticMeshVertexBuffer.BindPackedTexCoordVertexBuffer(&VertexFactory, Data);
		Buffers.StaticMeshVertexBuffer.BindLightMapVertexBuffer(&VertexFactory, Data, 0);
		Buffers.ColorVertexBuffer.BindColorVertexBuffer(&VertexFactory, Data);
		VertexFactory.SetData(RHICmdList, Data);
		VertexFactory.InitResource(RHICmdList);
	}

	virtual SIZE_T GetTypeHash() const override
	{
		static size_t UniquePointer;
		return reinterpret_cast<size_t>(&UniquePointer);
	}

	virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily, uint32 VisibilityMap, FMeshElementCollector& Collector) const override
	{
		const int32 Detail = ArenaDecorationsLocal::ShownDetail.Load(EMemoryOrder::Relaxed);
		for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
		{
			if (VisibilityMap & (1 << ViewIndex))
			{
				Draw(*Views[ViewIndex], ViewIndex, Detail, Collector);
			}
		}
	}

	virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
	{
		FPrimitiveViewRelevance Result;
		Result.bDrawRelevance = IsShown(View) && ArenaDecorationsLocal::ShownDetail.Load(EMemoryOrder::Relaxed) >= 0;
		Result.bDynamicRelevance = true;
		Result.bShadowRelevance = false;
		Result.bRenderInMainPass = ShouldRenderInMainPass();
		Result.bRenderCustomDepth = ShouldRenderCustomDepth();
		MaterialRelevance.SetPrimitiveViewRelevance(Result);
		Result.bVelocityRelevance = false;
		return Result;
	}

	virtual bool CanBeOccluded() const override { return false; }
	virtual uint32 GetMemoryFootprint() const override { return sizeof(*this) + GetAllocatedSize() + FirstVertices.GetAllocatedSize(); }

private:
	struct FPart
	{
		const FMaterialRenderProxy* Material = nullptr;
		const FMaterialRenderProxy* Cover = nullptr;
		TArray<uint32> Indices;
	};

	/** Which sectors are drawn before one, of those in a part of the terrain. */
	struct FTable
	{
		FIntPoint Low = FIntPoint(MAX_int32, MAX_int32), Size = FIntPoint::ZeroValue;
		uint32 Words[ArenaDecorationsLocal::TableWords] = {};

		void Mark(const FIntPoint& Sector)
		{
			const FIntPoint In = Sector - Low;
			if (In.X >= 0 && In.Y >= 0 && In.X < Size.X && In.Y < Size.Y)
			{
				const int32 Bit = In.Y * Size.X + In.X;
				Words[Bit / ArenaDecorationsLocal::WordBits] |= 1u << (Bit % ArenaDecorationsLocal::WordBits);
			}
		}
	};

	/** What the material wants to know of a layer in a sector: floats 8 to 35 of the custom primitive data (UE2_GROWN in Tools/GenerateContent.py). */
	void Describe(int32 Index, const FTable& Before, TArray<float>& Out) const
	{
		const FArenaDecorations::FLayer& Layer = What->Layers[Index];
		const UArenaDecorationsComponent::FCover& Cover = Covers[Index];
		const bool bSorted = UArenaDecorationsComponent::IsSorted(Layer);
		const float Steps = float((1 << (ArenaDecorationsLocal::OrderBits - BladeBits - 1)) - 1);
		const float Values[] = {
			Layer.FadeStart, Layer.FadeEnd, float((bSorted ? Layer.DrawOrder : 0) + 4 * Cover.First + 1024 * Cover.Num), 1.f / SkyScale,
			What->Corner.X, What->Corner.Y, What->Quad.X * What->SectorSize, What->Quad.Y * What->SectorSize,
			float(BladeBits + 8 * FirstBlade + 1024 * NumBlades), float(What->SectorSize), bSorted ? FMath::Max(Cover.Radius, 1.f) / Steps : float(Cover.Reach),
			float(Before.Low.X + 128 * Before.Low.Y + 16384 * Before.Size.X) };
		constexpr int32 Num = UE_ARRAY_COUNT(Values);
		Out.SetNumZeroed(8 + Num + ArenaDecorationsLocal::TableWords);
		for (int32 i = 0; i < Num; ++i)
		{
			Out[8 + i] = Values[i];
		}
		for (int32 i = 0; i < ArenaDecorationsLocal::TableWords; ++i)
		{
			Out[8 + Num + i] = float(Before.Words[i]);
		}
	}

	/** Of a piece or a sector. */
	struct FPlaced
	{
		int32 Index = 0;
		float Distance = 0.f;
	};
	using FOrder = TArray<FPlaced, SceneRenderingAllocator>;

	static void Sort(FOrder& Order, bool bNearFirst)
	{
		Order.StableSort([bNearFirst](const FPlaced& A, const FPlaced& B) { return bNearFirst ? A.Distance < B.Distance : A.Distance > B.Distance; });
	}

	void Draw(const FSceneView& View, int32 ViewIndex, int32 Detail, FMeshElementCollector& Collector) const
	{
		// (what is in the sky is drawn somewhere else, much larger)
		const FMatrix& ToWorld = GetLocalToWorld();
		const FVector3f Eye(ToWorld.InverseTransformPosition(View.ViewMatrices.GetViewOrigin()));
		FOrder Sectors;
		for (int32 i = 0; i < What->Sectors.Num(); ++i)
		{
			const FBox& Ground = What->Sectors[i].Box;
			const FBox Box = SkyScale == 1.f ? Ground : Ground.TransformBy(ToWorld);
			if (View.ViewFrustum.IntersectBox(Box.GetCenter(), Box.GetExtent()))
			{
				Sectors.Add({ i, FVector3f::DistSquared(FVector3f(Ground.GetCenter()), Eye) });
			}
		}
		Sort(Sectors, What->bNearSectorsFirst);

		// the pieces one after the other, and those with the same material together
		struct FBatch
		{
			int32 Sector = 0, Layer = 0, Part = 0, NumIndices = 0;
		};
		struct FDrawn
		{
			int32 Piece = 0, Layer = 0, Part = 0;
		};
		TArray<FBatch, SceneRenderingAllocator> Batches;
		TArray<FDrawn, SceneRenderingAllocator> Drawn;
		FOrder Pieces;
		int32 NumIndices = 0;
		for (const FPlaced& Sector : Sectors)
		{
			for (const FArenaDecorations::FRun& Run : What->Sectors[Sector.Index].Runs)
			{
				const FArenaDecorations::FLayer& Layer = What->Layers[Run.Layer];
				if (Layer.Detail > Detail)
				{
					continue;
				}
				Pieces.Reset();
				for (int32 i = Run.First; i < Run.First + Run.Num; ++i)
				{
					const float Distance = FVector3f::DistSquared(What->Pieces[i].Place, Eye);
					if (Distance < Layer.FadeEnd * Layer.FadeEnd)
					{
						Pieces.Add({ i, Distance });
					}
				}
				if (UArenaDecorationsComponent::IsSorted(Layer))
				{
					Sort(Pieces, Layer.DrawOrder == 2);
				}
				const TArray<FPart>& Of = Parts[Run.Layer];
				for (const FPlaced& Piece : Pieces)
				{
					for (int32 Part = 0; Part < Of.Num(); ++Part)
					{
						if (Batches.Num() == 0 || Batches.Last().Sector != Sector.Index || Batches.Last().Layer != Run.Layer || Batches.Last().Part != Part)
						{
							Batches.Add({ Sector.Index, Run.Layer, Part, 0 });
						}
						Batches.Last().NumIndices += Of[Part].Indices.Num();
						NumIndices += Of[Part].Indices.Num();
						Drawn.Add({ Piece.Index, Run.Layer, Part });
					}
				}
			}
		}
		if (NumIndices == 0)
		{
			return;
		}
		const FGlobalDynamicIndexBufferAllocationEx Space = Collector.GetDynamicIndexBuffer().Allocate<uint32>(NumIndices);
		if (!Space.IsValid())
		{
			return;
		}
		uint32* Out = reinterpret_cast<uint32*>(Space.Buffer);
		for (const FDrawn& D : Drawn)
		{
			const uint32 First = FirstVertices[D.Piece];
			for (const uint32 Index : Parts[D.Layer][D.Part].Indices)
			{
				*Out++ = First + Index;
			}
		}
		// (the sectors that are seen; if there is no room for all of them, those around the camera)
		FTable Before;
		FIntPoint High(MIN_int32, MIN_int32);
		for (const FBatch& Batch : Batches)
		{
			Before.Low = Before.Low.ComponentMin(What->Sectors[Batch.Sector].At);
			High = High.ComponentMax(What->Sectors[Batch.Sector].At);
		}
		if (const FIntPoint All = High - Before.Low; (All.X + 1) * (All.Y + 1) > ArenaDecorationsLocal::TableWords * ArenaDecorationsLocal::WordBits)
		{
			const FVector2f In = (FVector2f(Eye) - What->Corner) / (What->Quad * float(What->SectorSize));
			const FIntPoint Middle(FMath::Clamp(FMath::FloorToInt32(In.X), Before.Low.X, High.X), FMath::Clamp(FMath::FloorToInt32(In.Y), Before.Low.Y, High.Y));
			Before.Low = Before.Low.ComponentMax(Middle - 9);
			High = High.ComponentMin(Middle + 9);
		}
		Before.Size = High - Before.Low + 1;
		TArray<FDynamicPrimitiveUniformBuffer*, TInlineAllocator<16>> Uniforms;
		int32 Current = INDEX_NONE;
		uint32 FirstIndex = Space.FirstIndex;
		for (const FBatch& Batch : Batches)
		{
			if (Batch.Sector != Current)
			{
				if (Current != INDEX_NONE)
				{
					Before.Mark(What->Sectors[Current].At);
				}
				Current = Batch.Sector;
				Uniforms.Reset();
				Uniforms.SetNumZeroed(What->Layers.Num());
			}
			FDynamicPrimitiveUniformBuffer*& Uniform = Uniforms[Batch.Layer];
			if (!Uniform)
			{
				FCustomPrimitiveData Data = *GetCustomPrimitiveData();
				Describe(Batch.Layer, Before, Data.Data);
				FPrimitiveUniformShaderParametersBuilder Builder;
				BuildUniformShaderParameters(Builder);
				Builder.CustomPrimitiveData(&Data);
				Uniform = &Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
				Uniform->Set(Collector.GetRHICommandList(), Builder);
			}
			// (what it covers: only for the custom depth)
			const FPart& Part = Parts[Batch.Layer][Batch.Part];
			for (const FMaterialRenderProxy* Material : { Part.Material, Part.Cover })
			{
				if (!Material)
				{
					continue;
				}
				FMeshBatch& Mesh = Collector.AllocateMesh();
				Mesh.VertexFactory = &VertexFactory;
				Mesh.MaterialRenderProxy = Material;
				Mesh.Type = PT_TriangleList;
				Mesh.DepthPriorityGroup = SDPG_World;
				Mesh.bCanApplyViewModeOverrides = false;
				Mesh.CastShadow = false;
				Mesh.bUseForMaterial = Material == Part.Material;
				Mesh.bUseForDepthPass = false;
				Mesh.bUseAsOccluder = false;
				FMeshBatchElement& Element = Mesh.Elements[0];
				Element.IndexBuffer = Space.IndexBuffer;
				Element.PrimitiveUniformBufferResource = &Uniform->UniformBuffer;
				Element.FirstIndex = FirstIndex;
				Element.NumPrimitives = Batch.NumIndices / 3;
				Element.MinVertexIndex = 0;
				Element.MaxVertexIndex = NumVertices - 1;
				Collector.AddMesh(ViewIndex, Mesh);
			}
			FirstIndex += Batch.NumIndices;
		}
	}

	TSharedRef<const FArenaDecorations> What;
	/** Of each layer: its mesh. */
	TArray<TArray<FPart>> Parts;
	const TArray<UArenaDecorationsComponent::FCover> Covers;
	const int32 BladeBits, FirstBlade, NumBlades;
	/** Of each piece. */
	TArray<uint32> FirstVertices;
	uint32 NumVertices = 0;
	FStaticMeshVertexBuffers Buffers;
	FLocalVertexFactory VertexFactory;
	FMaterialRelevance MaterialRelevance;
	float SkyScale = 1.f;
};

// ---------------------------------------------------------------------------------------------
// UArenaDecorationsComponent
// ---------------------------------------------------------------------------------------------

UArenaDecorationsComponent::UArenaDecorationsComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	SetCanEverAffectNavigation(false);
	CastShadow = false;
	bReceivesDecals = false;
	bUseAsOccluder = false;
	bAffectDistanceFieldLighting = false;
	bVisibleInRayTracing = false;
	TranslucencySortPriority = ArenaUE2World::DrawDecorations;
	SetUsingAbsoluteLocation(true);
	SetUsingAbsoluteRotation(true);
	SetUsingAbsoluteScale(true);
}

void UArenaDecorationsComponent::FMesh::Add(const ArenaRuntimeContent::FMeshSection& Section, int32 Material, int32 Cover)
{
	FPart& Part = Parts.AddDefaulted_GetRef();
	Part.Material = Material;
	Part.Cover = Cover;
	TSet<FVector3f> Corners;
	TMap<uint32, uint32> Added; // (of this blade; no two have a vertex in common)
	for (int32 i = 0; i + 2 < Section.Indices.Num(); i += 3)
	{
		int32 Shared = 0;
		for (int32 k = 0; k < 3; ++k)
		{
			Shared += Corners.Contains(Section.Positions[Section.Indices[i + k]]);
		}
		if (Shared < 2)
		{
			++NumBlades;
			Corners.Reset();
			Added.Reset();
		}
		for (int32 k = 0; k < 3; ++k)
		{
			const uint32 From = Section.Indices[i + k];
			Corners.Add(Section.Positions[From]);
			const uint32* At = Added.Find(From);
			if (!At)
			{
				At = &Added.Add(From, uint32(Places.Num()));
				Places.Add(Section.Positions[From]);
				Normals.Add(Section.Normals[From]);
				UV0.Add(Section.UV0[From]);
				UV1.Add(Section.UV1.Num() == Section.Positions.Num() ? Section.UV1[From] : Section.UV0[From]);
				Blades.Add(NumBlades - 1);
			}
			Part.Indices.Add(*At);
		}
	}
}

void UArenaDecorationsComponent::Show(TSharedRef<const FArenaDecorations> What, int32 Number)
{
	Decorations = What;
	Meshes.Reset();
	Materials.Reset();
	Box.Init();
	TArray<FBox> Boxes;
	for (const FArenaDecorations::FLayer& Layer : What->Layers)
	{
		FMesh& Mesh = Meshes.AddDefaulted_GetRef();
		for (const ArenaRuntimeContent::FMeshSection& Section : ArenaRuntimeContent::ReadStaticMesh(Layer.Mesh))
		{
			if (Section.Indices.Num() < 3)
			{
				continue;
			}
			UMaterialInterface* Material = ArenaRuntimeContent::LoadMaterialByObjectPath(Section.Material, ArenaRuntimeContent::EMaterialVariant::Decoration);
			if (!Material)
			{
				continue;
			}
			float Writes = 0.f;
			const bool bWrites = Material->GetScalarParameterValue(FHashedMaterialParameterInfo(ArenaRuntimeContent::WritesDepthName), Writes) && Writes > 0.5f;
			UMaterialInterface* Cover = bWrites ? ArenaRuntimeContent::LoadMaterialByObjectPath(Section.Material, ArenaRuntimeContent::EMaterialVariant::DecorationCover) : nullptr;
			const int32 At = Materials.AddUnique(Material);
			Mesh.Add(Section, At, Cover ? Materials.AddUnique(Cover) : INDEX_NONE);
		}
		Boxes.Add(FBox(Mesh.Places.GetData() ? FBox3f(Mesh.Places.GetData(), Mesh.Places.Num()) : FBox3f(FVector3f::ZeroVector, FVector3f::ZeroVector)));
	}
	int64 NumVertices = 0;
	for (const FArenaDecorations::FSector& Sector : What->Sectors)
	{
		for (const FArenaDecorations::FRun& Run : Sector.Runs)
		{
			NumVertices += int64(Run.Num) * Meshes[Run.Layer].Places.Num();
			for (int32 i = Run.First; i < Run.First + Run.Num; ++i)
			{
				const FArenaDecorations::FPiece& Piece = What->Pieces[i];
				Box += Boxes[Run.Layer].TransformBy(FTransform(FRotator(Piece.Turn), FVector(Piece.Place), FVector(Piece.Scale)));
			}
		}
	}
	if (NumVertices > ArenaDecorationsLocal::MaxVertices || Materials.Num() == 0)
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Decorations: %lld vertices with %d materials, not shown"), NumVertices, Materials.Num());
		Decorations.Reset();
	}
	// (one terrain after the other, all of them before the particles)
	TranslucencySortPriority = FMath::Min(ArenaUE2World::DrawDecorations + Number, ArenaUE2World::DrawMeshParticles - 1);
	SetCustomPrimitiveDataFloat(7, float(int32(EArenaSurfaceKind::Plain) + 16 * UArenaDrawOrder::LastInLevel));
	SetCustomDepthStencilValue(UArenaDrawOrder::LastInLevel);
	SetRenderCustomDepth(true);
	ApplySettings();
	UpdateBounds();
	MarkRenderStateDirty();
}

void UArenaDecorationsComponent::NumberBlades(TConstArrayView<UArenaDecorationsComponent*> Level)
{
	TArray<FCover*> All;
	int32 PieceBits = 4;
	for (UArenaDecorationsComponent* Comp : Level)
	{
		if (!Comp->Decorations)
		{
			continue;
		}
		const FArenaDecorations& What = *Comp->Decorations;
		TArray<FVector3f> Largest;
		Largest.SetNumZeroed(What.Layers.Num());
		for (const FArenaDecorations::FSector& Sector : What.Sectors)
		{
			for (const FArenaDecorations::FRun& Run : Sector.Runs)
			{
				for (int32 i = Run.First; i < Run.First + Run.Num; ++i)
				{
					Largest[Run.Layer] = Largest[Run.Layer].ComponentMax(What.Pieces[i].Scale.GetAbs());
				}
			}
		}
		const float Quad = FMath::Max(1.f, FMath::Min(FMath::Abs(What.Quad.X), FMath::Abs(What.Quad.Y)));
		Comp->Covers.Reset();
		Comp->Covers.SetNum(What.Layers.Num());
		for (int32 i = 0; i < Comp->Covers.Num(); ++i)
		{
			FCover& Cover = Comp->Covers[i];
			for (const FVector3f& Place : Comp->Meshes[i].Places)
			{
				Cover.Radius = FMath::Max(Cover.Radius, float((Place * Largest[i]).Size()));
			}
			Cover.Num = Comp->Meshes[i].Parts.ContainsByPredicate([](const FPart& Part) { return Part.Cover != INDEX_NONE; }) ? Comp->Meshes[i].NumBlades : 0;
			Cover.Reach = FMath::Clamp(FMath::CeilToInt32(Cover.Radius / Quad), 1, 3);
			if (Cover.Num > 0 && !IsSorted(What.Layers[i]))
			{
				PieceBits = FMath::Max(PieceBits, int32(FMath::CeilLogTwo(FMath::Square(2 * Cover.Reach + 1))));
			}
			All.Add(&Cover);
		}
	}
	// (more blades than there are numbers: neighbours share one, in the mesh that has the most of them)
	const int32 MaxBlades = 1 << FMath::Min(ArenaDecorationsLocal::MaxBladeBits, ArenaDecorationsLocal::OrderBits - PieceBits);
	int32 Total = 0;
	for (;;)
	{
		Total = 0;
		FCover* Most = nullptr;
		for (FCover* Cover : All)
		{
			Cover->First = Total;
			Total += Cover->Num;
			Most = !Most || Cover->Num > Most->Num ? Cover : Most;
		}
		if (Total <= MaxBlades || Most->Num <= 1)
		{
			break;
		}
		++Most->Shift;
		Most->Num = FMath::DivideAndRoundUp(Most->Num, 2);
	}
	for (UArenaDecorationsComponent* Comp : Level)
	{
		Comp->BladeBits = FMath::Max(1, int32(FMath::CeilLogTwo(uint32(FMath::Max(Total, 1)))));
		Comp->FirstBlade = Comp->Covers.Num() ? Comp->Covers[0].First : 0;
		Comp->NumBlades = 0;
		for (const FCover& Cover : Comp->Covers)
		{
			Comp->NumBlades += Cover.Num;
		}
	}
}

bool UArenaDecorationsComponent::IsSorted(const FArenaDecorations::FLayer& Layer)
{
	return Layer.DrawOrder == 1 || Layer.DrawOrder == 2;
}

void UArenaDecorationsComponent::SetSky(const AArenaSkybox* InSky)
{
	Sky = InSky;
	const int32 Number = InSky ? UArenaDrawOrder::LastInSky : UArenaDrawOrder::LastInLevel;
	SetCustomPrimitiveDataFloat(7, float(int32(InSky ? EArenaSurfaceKind::Sky : EArenaSurfaceKind::Plain) + 16 * Number));
	SetCustomDepthStencilValue(Number);
	UpdateBounds();
	MarkRenderStateDirty();
}

void UArenaDecorationsComponent::ApplySettings()
{
	const UArenaUserSettings* Settings = UArenaUserSettings::Get();
	ArenaDecorationsLocal::ShownDetail.Store(Settings->bFoliage ? FMath::Clamp(Settings->EffectsDetail, 0, 2) : -1);
}

FPrimitiveSceneProxy* UArenaDecorationsComponent::CreateSceneProxy()
{
	return Decorations && Decorations->Pieces.Num() > 0 ? new FArenaDecorationsProxy(*this) : nullptr;
}

FBoxSphereBounds UArenaDecorationsComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	return Box.IsValid ? FBoxSphereBounds(Box) : FBoxSphereBounds(LocalToWorld.GetLocation(), FVector(1.0), 1.0);
}

FMatrix UArenaDecorationsComponent::GetRenderMatrix() const
{
	const AArenaSkybox* In = Sky.Get();
	return In ? Super::GetRenderMatrix() * In->GetZoneToWorld() : Super::GetRenderMatrix();
}

void UArenaDecorationsComponent::UpdateBounds()
{
	Super::UpdateBounds();
	if (const AArenaSkybox* In = Sky.Get())
	{
		Bounds = Bounds.TransformBy(In->GetZoneToWorld());
	}
}

void UArenaDecorationsComponent::GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials) const
{
	for (UMaterialInterface* Material : Materials)
	{
		OutMaterials.AddUnique(Material);
	}
}
