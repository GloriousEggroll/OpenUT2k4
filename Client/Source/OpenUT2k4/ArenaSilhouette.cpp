#include "ArenaSilhouette.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "StaticMeshResources.h"

/** The triangles of a mesh and what its vertices hang on. */
struct FArenaSilhouette::FGeometry
{
	struct FVertex
	{
		FVector3f Position;
		uint16 Bones[4] = { 0, 0, 0, 0 };
		float Weights[4] = { 1.f, 0.f, 0.f, 0.f };
	};
	TArray<FVertex> Vertices;
	TArray<uint32> Indices;
	bool bSkinned = false;
};

namespace ArenaSilhouetteLocal
{
	constexpr int32 Size = FArenaSilhouette::Size;

	/** One bit for each texel of a row. */
	struct FRow
	{
		uint64 Bits[2] = { 0, 0 };

		void Set(int32 First, int32 End)
		{
			for (int32 Half = 0; Half < 2; ++Half)
			{
				const int32 A = FMath::Clamp(First - Half * 64, 0, 64), B = FMath::Clamp(End - Half * 64, 0, 64);
				if (A < B)
				{
					Bits[Half] |= (B == 64 ? ~0ull : (1ull << B) - 1) & ~((1ull << A) - 1);
				}
			}
		}
		bool Any() const { return (Bits[0] | Bits[1]) != 0; }
		int32 Get(int32 X) const { return X >= 0 && X < Size ? int32(Bits[X >> 6] >> (X & 63)) & 1 : 0; }
	};

	/** Covers the texels whose centres are inside; triangles that share an edge leave no gap. */
	void Fill(FRow* Rows, const FVector2f& A, const FVector2f& B, const FVector2f& C)
	{
		const float Low = FMath::Min3(A.Y, B.Y, C.Y), High = FMath::Max3(A.Y, B.Y, C.Y);
		if (!(High - Low < 1.e4f) || High <= 0.5f || Low >= Size)
		{
			return;
		}
		const FVector2f* const Edges[3][2] = { { &A, &B }, { &B, &C }, { &C, &A } };
		const int32 First = FMath::Max(0, FMath::CeilToInt32(Low - 0.5f)), End = FMath::Min(Size, FMath::CeilToInt32(High - 0.5f));
		for (int32 Y = First; Y < End; ++Y)
		{
			const float Middle = float(Y) + 0.5f;
			float X[2] = { TNumericLimits<float>::Max(), TNumericLimits<float>::Lowest() };
			for (const auto& Edge : Edges)
			{
				const bool bDown = Edge[0]->Y < Edge[1]->Y;
				const FVector2f &P = *Edge[bDown ? 0 : 1], &Q = *Edge[bDown ? 1 : 0];
				if (P.Y <= Middle && Middle < Q.Y)
				{
					const float Cross = P.X + (Q.X - P.X) * ((Middle - P.Y) / (Q.Y - P.Y));
					X[0] = FMath::Min(X[0], Cross);
					X[1] = FMath::Max(X[1], Cross);
				}
			}
			if (X[0] < X[1])
			{
				Rows[Y].Set(FMath::CeilToInt32(FMath::Clamp(X[0], -1.f, Size + 1.f) - 0.5f), FMath::CeilToInt32(FMath::Clamp(X[1], -1.f, Size + 1.f) - 0.5f));
			}
		}
	}
}

FArenaSilhouette::FArenaSilhouette(const FTransform& InFrame, double InDistance, double InSlope)
	: Frame(InFrame)
	, Distance(float(InDistance))
	, Slope(float(InSlope))
{
}

TSharedPtr<const FArenaSilhouette::FGeometry, ESPMode::ThreadSafe> FArenaSilhouette::GetGeometry(const UObject* Mesh)
{
	check(IsInGameThread());
	static TMap<TWeakObjectPtr<const UObject>, TSharedPtr<const FGeometry, ESPMode::ThreadSafe>> Known;
	if (const TSharedPtr<const FGeometry, ESPMode::ThreadSafe>* Found = Known.Find(Mesh))
	{
		return *Found;
	}
	for (auto It = Known.CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid())
		{
			It.RemoveCurrent();
		}
	}
	TSharedPtr<FGeometry, ESPMode::ThreadSafe> Out = MakeShared<FGeometry, ESPMode::ThreadSafe>();
	if (const USkinnedAsset* Skinned = Cast<USkinnedAsset>(Mesh))
	{
		const FSkeletalMeshRenderData* Data = Skinned->GetResourceForRendering();
		const FSkeletalMeshLODRenderData* LOD = Data && Data->LODRenderData.Num() > 0 ? &Data->LODRenderData[0] : nullptr;
		const FSkinWeightVertexBuffer* Weights = LOD ? LOD->GetSkinWeightVertexBuffer() : nullptr;
		const FRawStaticIndexBuffer16or32Interface* Indices = LOD && LOD->MultiSizeIndexContainer.IsIndexBufferValid() ? LOD->MultiSizeIndexContainer.GetIndexBuffer() : nullptr;
		const FPositionVertexBuffer* Positions = LOD ? &LOD->StaticVertexBuffers.PositionVertexBuffer : nullptr;
		if (Weights && Indices && Weights->GetNeedsCPUAccess() && Weights->GetDataVertexBuffer()->GetWeightData() && Positions->GetVertexData() && Indices->GetResourceDataSize() > 0)
		{
			Out->bSkinned = true;
			Out->Vertices.SetNum(int32(Positions->GetNumVertices()));
			for (const FSkelMeshRenderSection& Section : LOD->RenderSections)
			{
				for (uint32 v = Section.BaseVertexIndex; v < Section.BaseVertexIndex + Section.NumVertices && v < Positions->GetNumVertices(); ++v)
				{
					FGeometry::FVertex& V = Out->Vertices[int32(v)];
					V.Position = Positions->VertexPosition(v);
					const FSkinWeightInfo Info = Weights->GetVertexSkinWeights(v);
					float Sum = 0.f;
					for (int32 i = 0; i < 4; ++i)
					{
						V.Weights[i] = float(Info.InfluenceWeights[i]);
						V.Bones[i] = Section.BoneMap.IsValidIndex(Info.InfluenceBones[i]) ? Section.BoneMap[Info.InfluenceBones[i]] : 0;
						Sum += V.Weights[i];
					}
					for (float& W : V.Weights)
					{
						W = Sum > 0.f ? W / Sum : 0.f;
					}
				}
				for (uint32 i = Section.BaseIndex; i < Section.BaseIndex + Section.NumTriangles * 3 && int32(i) < Indices->Num(); ++i)
				{
					Out->Indices.Add(Indices->Get(i));
				}
			}
		}
	}
	else if (const UStaticMesh* Static = Cast<UStaticMesh>(Mesh))
	{
		const FStaticMeshRenderData* Data = Static->GetRenderData();
		const FStaticMeshLODResources* LOD = Data && Data->LODResources.Num() > 0 ? &Data->LODResources[0] : nullptr;
		if (LOD && LOD->VertexBuffers.PositionVertexBuffer.GetVertexData() && LOD->IndexBuffer.GetArrayView().Num() > 0)
		{
			const FPositionVertexBuffer& Positions = LOD->VertexBuffers.PositionVertexBuffer;
			Out->Vertices.SetNum(int32(Positions.GetNumVertices()));
			for (int32 v = 0; v < Out->Vertices.Num(); ++v)
			{
				Out->Vertices[v].Position = Positions.VertexPosition(uint32(v));
			}
			const FIndexArrayView Indices = LOD->IndexBuffer.GetArrayView();
			for (int32 i = 0; i < Indices.Num(); ++i)
			{
				Out->Indices.Add(Indices[i]);
			}
		}
	}
	for (uint32& i : Out->Indices)
	{
		i = i < uint32(Out->Vertices.Num()) ? i : 0;
	}
	return Known.Add(Mesh, Out);
}

bool FArenaSilhouette::Add(const UMeshComponent& Mesh)
{
	const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(&Mesh);
	const UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(&Mesh);
	const UObject* Asset = Skinned ? static_cast<const UObject*>(Skinned->GetSkinnedAsset()) : Static ? static_cast<const UObject*>(Static->GetStaticMesh()) : nullptr;
	const TSharedPtr<const FGeometry, ESPMode::ThreadSafe> Geometry = Asset ? GetGeometry(Asset) : nullptr;
	if (!Geometry || Geometry->Indices.Num() == 0)
	{
		return false;
	}
	FPart Part;
	Part.Geometry = Geometry;
	const FMatrix44f ToFrame = FMatrix44f(Mesh.GetComponentTransform().ToMatrixWithScale() * Frame.ToInverseMatrixWithScale());
	if (Geometry->bSkinned)
	{
		Skinned->GetCurrentRefToLocalMatrices(Part.Bones, 0);
		for (FMatrix44f& Bone : Part.Bones)
		{
			Bone = Bone * ToFrame;
		}
	}
	else
	{
		Part.Bones.Add(ToFrame);
	}
	if (Part.Bones.Num() == 0)
	{
		return false;
	}
	Parts.Add(MoveTemp(Part));
	return true;
}

bool FArenaSilhouette::Draw(TArray<uint8>& OutPixels, FBox2D& OutBounds) const
{
	using namespace ArenaSilhouetteLocal;
	FRow Rows[Size];
	TArray<FVector2f> Points;
	for (const FPart& Part : Parts)
	{
		const FGeometry& G = *Part.Geometry;
		Points.SetNumUninitialized(G.Vertices.Num());
		for (int32 v = 0; v < G.Vertices.Num(); ++v)
		{
			const FGeometry::FVertex& V = G.Vertices[v];
			FVector3f P = FVector3f::ZeroVector;
			for (int32 i = 0; i < 4 && V.Weights[i] > 0.f; ++i)
			{
				if (Part.Bones.IsValidIndex(V.Bones[i]))
				{
					P += FVector3f(Part.Bones[V.Bones[i]].TransformPosition(V.Position)) * V.Weights[i];
				}
			}
			const float Depth = P.X + Distance;
			// (behind the light: far outside, Fill leaves its triangles out)
			const float Scale = Depth > 1.f ? 0.5f * Size / (Depth * Slope) : 1.e9f;
			Points[v] = FVector2f(0.5f * Size + P.Y * Scale, 0.5f * Size - P.Z * Scale);
		}
		for (int32 i = 0; i + 2 < G.Indices.Num(); i += 3)
		{
			Fill(Rows, Points[G.Indices[i]], Points[G.Indices[i + 1]], Points[G.Indices[i + 2]]);
		}
	}

	OutPixels.Init(0, Size * Size);
	int32 First[2] = { Size, Size }, Last[2] = { -1, -1 };
	uint8 Across[Size + 4][Size];
	FMemory::Memzero(Across);
	for (int32 Y = 0; Y < Size; ++Y)
	{
		if (Rows[Y].Any())
		{
			First[1] = FMath::Min(First[1], Y);
			Last[1] = Y;
			for (int32 X = 0; X < Size; ++X)
			{
				const FRow& R = Rows[Y];
				Across[Y + 2][X] = uint8(R.Get(X - 2) + R.Get(X - 1) + 2 * R.Get(X) + R.Get(X + 1) + R.Get(X + 2));
			}
		}
	}
	if (Last[1] < 0)
	{
		return false;
	}
	for (int32 Y = FMath::Max(0, First[1] - 2); Y <= FMath::Min(Size - 1, Last[1] + 2); ++Y)
	{
		for (int32 X = 0; X < Size; ++X)
		{
			const int32 Sum = Across[Y][X] + Across[Y + 1][X] + 2 * Across[Y + 2][X] + Across[Y + 3][X] + Across[Y + 4][X];
			if (Sum > 0)
			{
				OutPixels[Y * Size + X] = uint8((Sum * 255 + 18) / 36);
				First[0] = FMath::Min(First[0], X);
				Last[0] = FMath::Max(Last[0], X);
			}
		}
	}
	// (one texel more on each side: the texture is filtered)
	const auto ToUnit = [](int32 Texel) { return FMath::Clamp(Texel * 2.0 / Size - 1.0, -1.0, 1.0); };
	OutBounds = FBox2D(FVector2D(ToUnit(First[0] - 1), -ToUnit(Last[1] + 4)), FVector2D(ToUnit(Last[0] + 2), -ToUnit(First[1] - 3)));
	return true;
}
