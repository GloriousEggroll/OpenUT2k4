#include "ArenaMarks.h"
#include "ArenaUE2World.h"
#include "DynamicMeshBuilder.h"
#include "LocalVertexFactory.h"
#include "MaterialShared.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialRenderProxy.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveUniformShaderParametersBuilder.h"
#include "PrimitiveViewRelevance.h"
#include "RenderingThread.h"
#include "SceneInterface.h"
#include "SceneManagement.h"
#include "SceneView.h"
#include "StaticMeshResources.h"

// ---------------------------------------------------------------------------------------------
// FArenaPolygonTree
// ---------------------------------------------------------------------------------------------

int32 FArenaPolygonTree::EndOfFan(TConstArrayView<uint32> Indices, int32 First)
{
	// (v0, v1, v2), (v0, v2, v3)... or (v0, v2, v1), (v0, v3, v2)...
	int32 End = First + 3;
	while (End + 2 < Indices.Num() && Indices[End] == Indices[First] && (Indices[End + 1] == Indices[End - 1] || Indices[End + 2] == Indices[End - 2]))
	{
		End += 3;
	}
	return End;
}

void FArenaPolygonTree::Build(bool bFans)
{
	Nodes.Reset();
	Polygons.Reset();
	TArray<FBox3f> Boxes;
	for (int32 i = 0; i + 2 < Indices.Num();)
	{
		const int32 End = bFans ? EndOfFan(Indices, i) : i + 3;
		FBox3f Box(ForceInit);
		for (int32 k = i; k < End; ++k)
		{
			Box += Positions[Indices[k]];
		}
		Polygons.Add({ i, End - i });
		Boxes.Add(Box);
		i = End;
	}
	if (Polygons.Num() == 0)
	{
		return;
	}
	TArray<int32> Order;
	Order.SetNumUninitialized(Polygons.Num());
	for (int32 i = 0; i < Order.Num(); ++i)
	{
		Order[i] = i;
	}
	constexpr int32 Few = 8;
	Nodes.Reserve(4 * Polygons.Num() / Few + 1);
	Nodes.Add({ FVector3f::ZeroVector, FVector3f::ZeroVector, 0, Polygons.Num() });
	for (int32 n = 0; n < Nodes.Num(); ++n)
	{
		const int32 First = Nodes[n].First, Num = Nodes[n].Num;
		FBox3f Box(ForceInit), Middles(ForceInit);
		for (int32 i = First; i < First + Num; ++i)
		{
			Box += Boxes[Order[i]];
			Middles += Boxes[Order[i]].GetCenter();
		}
		Nodes[n].Min = Box.Min;
		Nodes[n].Max = Box.Max;
		if (Num <= Few)
		{
			continue;
		}
		const FVector3f Size = Middles.GetSize();
		const int32 Axis = Size.X >= Size.Y && Size.X >= Size.Z ? 0 : Size.Y >= Size.Z ? 1 : 2;
		const float Middle = Middles.GetCenter()[Axis];
		int32 Split = First;
		for (int32 i = First; i < First + Num; ++i)
		{
			if (Boxes[Order[i]].GetCenter()[Axis] < Middle)
			{
				Swap(Order[i], Order[Split++]);
			}
		}
		if (Split == First || Split == First + Num)
		{
			// (all in one place)
			Split = First + Num / 2;
		}
		Nodes[n].First = Nodes.Num();
		Nodes[n].Num = 0;
		Nodes.Add({ FVector3f::ZeroVector, FVector3f::ZeroVector, First, Split - First });
		Nodes.Add({ FVector3f::ZeroVector, FVector3f::ZeroVector, Split, First + Num - Split });
	}
	TArray<FPolygon> Sorted;
	Sorted.Reserve(Polygons.Num());
	for (const int32 i : Order)
	{
		Sorted.Add(Polygons[i]);
	}
	Polygons = MoveTemp(Sorted);
	Nodes.Shrink();
}

void FArenaPolygonTree::Find(TConstArrayView<FPlane> Planes, TFunctionRef<void(TConstArrayView<uint32>)> Visit) const
{
	TArray<int32, TInlineAllocator<64>> Open;
	if (Nodes.Num() > 0)
	{
		Open.Add(0);
	}
	while (Open.Num() > 0)
	{
		const FNode& Node = Nodes[Open.Pop(EAllowShrinking::No)];
		const FVector Centre = FVector(Node.Min + Node.Max) * 0.5, Extent = FVector(Node.Max - Node.Min) * 0.5;
		if (Planes.ContainsByPredicate([&](const FPlane& P) { return P.PlaneDot(Centre) > FVector::DotProduct(P.GetNormal().GetAbs(), Extent) + 0.01; }))
		{
			continue;
		}
		if (Node.Num == 0)
		{
			Open.Append({ Node.First, Node.First + 1 });
			continue;
		}
		for (int32 i = Node.First; i < Node.First + Node.Num; ++i)
		{
			Visit(TConstArrayView<uint32>(Indices).Slice(Polygons[i].First, Polygons[i].Num));
		}
	}
}

SIZE_T FArenaPolygonTree::GetAllocatedSize() const
{
	return Positions.GetAllocatedSize() + Normals.GetAllocatedSize() + Indices.GetAllocatedSize() + Nodes.GetAllocatedSize() + Polygons.GetAllocatedSize();
}

// ---------------------------------------------------------------------------------------------
// UArenaMarksComponent and its scene proxy
// ---------------------------------------------------------------------------------------------

namespace ArenaMarksLocal
{
	/** What they hold: see build_projector_material in Tools/GenerateContent.py. */
	constexpr int32 NumTexCoords = 4;

	class FMarksSceneProxy final : public FPrimitiveSceneProxy
	{
	public:
		FMarksSceneProxy(const UPrimitiveComponent* Component, const UMaterialInterface& Material)
			: FPrimitiveSceneProxy(Component)
			, MaterialProxy(Material.GetRenderProxy())
			, MaterialRelevance(Material.GetRelevance_Concurrent(GetScene().GetShaderPlatform()))
			, VertexFactory(GetScene().GetFeatureLevel(), "ArenaMarks")
		{
			bVerifyUsedMaterials = false;
			Buffers.StaticMeshVertexBuffer.SetUseFullPrecisionUVs(true);
			Buffers.StaticMeshVertexBuffer.SetUseHighPrecisionTangentBasis(true);
		}

		virtual ~FMarksSceneProxy() override
		{
			Buffers.PositionVertexBuffer.ReleaseResource();
			Buffers.StaticMeshVertexBuffer.ReleaseResource();
			Buffers.ColorVertexBuffer.ReleaseResource();
			IndexBuffer.ReleaseResource();
			VertexFactory.ReleaseResource();
		}

		virtual SIZE_T GetTypeHash() const override
		{
			static size_t UniquePointer;
			return reinterpret_cast<size_t>(&UniquePointer);
		}

		void SetData_RenderThread(FRHICommandListBase& RHICmdList, TArray<FDynamicMeshVertex>&& Vertices, TArray<uint32>&& Indices)
		{
			NumTriangles = Indices.Num() / 3;
			if (NumTriangles == 0)
			{
				return;
			}
			Buffers.InitFromDynamicVertex(RHICmdList, &VertexFactory, Vertices, NumTexCoords);
			IndexBuffer.Indices = MoveTemp(Indices);
			if (IndexBuffer.IsInitialized())
			{
				IndexBuffer.UpdateRHI(RHICmdList);
			}
			else
			{
				IndexBuffer.InitResource(RHICmdList);
			}
		}

		virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily, uint32 VisibilityMap, FMeshElementCollector& Collector) const override
		{
			if (NumTriangles == 0)
			{
				return;
			}
			for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
			{
				if (!(VisibilityMap & (1 << ViewIndex)))
				{
					continue;
				}
				FMeshBatch& Mesh = Collector.AllocateMesh();
				Mesh.VertexFactory = &VertexFactory;
				Mesh.MaterialRenderProxy = MaterialProxy;
				Mesh.Type = PT_TriangleList;
				Mesh.DepthPriorityGroup = SDPG_World;
				Mesh.bCanApplyViewModeOverrides = false;
				Mesh.CastShadow = false;
				FDynamicPrimitiveUniformBuffer& Uniforms = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
				FPrimitiveUniformShaderParametersBuilder Builder;
				BuildUniformShaderParameters(Builder);
				Uniforms.Set(Collector.GetRHICommandList(), Builder);
				FMeshBatchElement& Element = Mesh.Elements[0];
				Element.IndexBuffer = &IndexBuffer;
				Element.PrimitiveUniformBufferResource = &Uniforms.UniformBuffer;
				Element.FirstIndex = 0;
				Element.NumPrimitives = NumTriangles;
				Element.MinVertexIndex = 0;
				Element.MaxVertexIndex = Buffers.PositionVertexBuffer.GetNumVertices() - 1;
				Collector.AddMesh(ViewIndex, Mesh);
			}
		}

		virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
		{
			FPrimitiveViewRelevance Result;
			Result.bDrawRelevance = IsShown(View);
			Result.bDynamicRelevance = true;
			Result.bShadowRelevance = false;
			MaterialRelevance.SetPrimitiveViewRelevance(Result);
			Result.bVelocityRelevance = false;
			return Result;
		}

		virtual bool CanBeOccluded() const override { return false; }
		virtual uint32 GetMemoryFootprint() const override { return sizeof(*this) + GetAllocatedSize() + IndexBuffer.Indices.GetAllocatedSize(); }

	private:
		const FMaterialRenderProxy* MaterialProxy;
		FMaterialRelevance MaterialRelevance;
		FStaticMeshVertexBuffers Buffers;
		FDynamicMeshIndexBuffer32 IndexBuffer;
		FLocalVertexFactory VertexFactory;
		int32 NumTriangles = 0;
	};
}

UArenaMarksComponent::UArenaMarksComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	CastShadow = false;
	bReceivesDecals = false;
	SetCanEverAffectNavigation(false);
	bUseAsOccluder = false;
	bAffectDistanceFieldLighting = false;
	bVisibleInRayTracing = false;
	TranslucencySortPriority = ArenaUE2World::DrawProjectors;
	SetUsingAbsoluteLocation(true);
	SetUsingAbsoluteRotation(true);
	SetUsingAbsoluteScale(true);
}

void UArenaMarksComponent::SetLook(UMaterialInterface* InMaterial)
{
	Material = InMaterial;
	MarkRenderStateDirty();
}

void UArenaMarksComponent::Put(int32 Id, TArray<FDynamicMeshVertex>&& Vertices, TArray<uint32>&& Indices, const FBox& InBox)
{
	FMark& Mark = Marks.AddDefaulted_GetRef();
	Mark.Id = Id;
	Mark.Vertices = MoveTemp(Vertices);
	Mark.Indices = MoveTemp(Indices);
	Mark.Box = InBox;
	bChanged = true;
}

void UArenaMarksComponent::SetEnd(int32 Id, double End)
{
	for (FMark& Mark : Marks)
	{
		if (Mark.Id == Id)
		{
			Mark.End = End;
			bChanged = true;
		}
	}
}

void UArenaMarksComponent::Remove(int32 Id)
{
	bChanged |= Marks.RemoveAll([Id](const FMark& Mark) { return Mark.Id == Id; }) > 0;
}

int32 UArenaMarksComponent::NumTriangles() const
{
	int32 Num = 0;
	for (const FMark& Mark : Marks)
	{
		Num += Mark.Indices.Num() / 3;
	}
	return Num;
}

void UArenaMarksComponent::Update(double Now)
{
	// (what is gone doesn't show any more: it can wait until there is something else to do)
	const auto IsGone = [Now](const FMark& Mark) { return Mark.End <= Now; };
	if (bChanged || (Marks.Num() > 0 && !Marks.ContainsByPredicate([&](const FMark& Mark) { return !IsGone(Mark); })))
	{
		Marks.RemoveAll(IsGone);
		bChanged = false;
		FBox New(ForceInit);
		for (const FMark& Mark : Marks)
		{
			New += Mark.Box;
		}
		if (New.IsValid && !(Box.IsValid && Box == New))
		{
			Box = New;
			UpdateBounds();
			MarkRenderTransformDirty();
		}
		Send();
	}
}

void UArenaMarksComponent::Send()
{
	ArenaMarksLocal::FMarksSceneProxy* Proxy = static_cast<ArenaMarksLocal::FMarksSceneProxy*>(SceneProxy);
	if (!Proxy)
	{
		return;
	}
	TArray<FDynamicMeshVertex> Vertices;
	TArray<uint32> Indices;
	for (const FMark& Mark : Marks)
	{
		const uint32 First = uint32(Vertices.Num());
		Vertices.Append(Mark.Vertices);
		for (int32 i = First; i < Vertices.Num(); ++i)
		{
			Vertices[i].TextureCoordinate[3].Y = float(Mark.End);
		}
		for (const uint32 i : Mark.Indices)
		{
			Indices.Add(First + i);
		}
	}
	ENQUEUE_RENDER_COMMAND(ArenaMarks)([Proxy, Vertices = MoveTemp(Vertices), Indices = MoveTemp(Indices)](FRHICommandListImmediate& RHICmdList) mutable
	{
		Proxy->SetData_RenderThread(RHICmdList, MoveTemp(Vertices), MoveTemp(Indices));
	});
}

FPrimitiveSceneProxy* UArenaMarksComponent::CreateSceneProxy()
{
	bChanged |= Marks.Num() > 0; // (a new one knows nothing yet)
	return Material ? new ArenaMarksLocal::FMarksSceneProxy(this, *Material) : nullptr;
}

FBoxSphereBounds UArenaMarksComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	return Box.IsValid ? FBoxSphereBounds(Box) : FBoxSphereBounds(LocalToWorld.GetLocation(), FVector(1.0), 1.0);
}

void UArenaMarksComponent::GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials) const
{
	if (Material)
	{
		OutMaterials.Add(Material);
	}
}
