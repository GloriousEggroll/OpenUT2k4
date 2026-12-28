#include "ArenaMovingMesh.h"
#include "ArenaProjectile.h"
#include "ArenaSkybox.h"
#include "ArenaUE2World.h"
#include "Net/UE2NetActors.h"
#include "DynamicMeshBuilder.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "LocalVertexFactory.h"
#include "Materials/Material.h"
#include "Materials/MaterialRenderProxy.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveUniformShaderParametersBuilder.h"
#include "SceneManagement.h"
#include "SceneView.h"
#include "StaticMeshResources.h"

namespace ArenaMovingMeshLocal
{
	using namespace ArenaUE2World;
	using FVertices = UArenaMovingMeshComponent::FVertices;

	class FMovingMeshProxy final : public FPrimitiveSceneProxy
	{
	public:
		FMovingMeshProxy(const UArenaMovingMeshComponent& Comp, const FVertices& Vertices)
			: FPrimitiveSceneProxy(&Comp)
			, VertexFactory(GetScene().GetFeatureLevel(), "FMovingMeshProxy")
			, CullDistance(Comp.Sky.IsValid() ? 0.f : Comp.CullDistance)
		{
			const UMaterialInterface* Material = Comp.GetMaterial(0) ? Comp.GetMaterial(0) : UMaterial::GetDefaultMaterial(MD_Surface);
			MaterialRelevance = Material->GetRelevance_Concurrent(GetScene().GetShaderPlatform());
			MaterialProxy = Material->GetRenderProxy();
			bVerifyUsedMaterials = false;

			TArray<FVector2f> UVs;
			Comp.GetShape(IndexBuffer.Indices, UVs);
			const int32 Num = Vertices.Places.Num();
			check(UVs.Num() == Num);
			Buffers.PositionVertexBuffer.Init(Num);
			Buffers.StaticMeshVertexBuffer.SetUseHighPrecisionTangentBasis(true);
			Buffers.StaticMeshVertexBuffer.SetUseFullPrecisionUVs(true);
			Buffers.StaticMeshVertexBuffer.Init(Num, 1);
			Buffers.ColorVertexBuffer.InitFromSingleColor(FColor::White, Num);
			for (int32 i = 0; i < Num; ++i)
			{
				Buffers.PositionVertexBuffer.VertexPosition(i) = Vertices.Places[i];
				Buffers.StaticMeshVertexBuffer.SetVertexUV(i, 0, UVs[i]);
			}
			check(Buffers.StaticMeshVertexBuffer.GetTangentSize() == Vertices.Axes.Num() * Vertices.Axes.GetTypeSize());
			FMemory::Memcpy(Buffers.StaticMeshVertexBuffer.GetTangentData(), Vertices.Axes.GetData(), Buffers.StaticMeshVertexBuffer.GetTangentSize());
		}

		virtual ~FMovingMeshProxy() override
		{
			Buffers.PositionVertexBuffer.ReleaseResource();
			Buffers.StaticMeshVertexBuffer.ReleaseResource();
			Buffers.ColorVertexBuffer.ReleaseResource();
			IndexBuffer.ReleaseResource();
			VertexFactory.ReleaseResource();
		}

		virtual void CreateRenderThreadResources(FRHICommandListBase& RHICmdList) override
		{
			Buffers.PositionVertexBuffer.InitResource(RHICmdList);
			Buffers.StaticMeshVertexBuffer.InitResource(RHICmdList);
			Buffers.ColorVertexBuffer.InitResource(RHICmdList);
			IndexBuffer.InitResource(RHICmdList);
			FLocalVertexFactory::FDataType Data;
			Buffers.PositionVertexBuffer.BindPositionVertexBuffer(&VertexFactory, Data);
			Buffers.StaticMeshVertexBuffer.BindTangentVertexBuffer(&VertexFactory, Data);
			Buffers.StaticMeshVertexBuffer.BindPackedTexCoordVertexBuffer(&VertexFactory, Data);
			Buffers.StaticMeshVertexBuffer.BindLightMapVertexBuffer(&VertexFactory, Data, 0);
			Buffers.ColorVertexBuffer.BindColorVertexBuffer(&VertexFactory, Data);
			VertexFactory.SetData(RHICmdList, Data);
			VertexFactory.InitResource(RHICmdList);
		}

		void SetVertices_RenderThread(FRHICommandListBase& RHICmdList, const FVertices& Vertices)
		{
			const auto Upload = [&RHICmdList](FRHIBuffer* Buffer, const void* Source, uint32 Size)
			{
				if (Buffer && Buffer->GetSize() == Size)
				{
					FMemory::Memcpy(RHICmdList.LockBuffer(Buffer, 0, Size, RLM_WriteOnly), Source, Size);
					RHICmdList.UnlockBuffer(Buffer);
				}
			};
			Upload(Buffers.PositionVertexBuffer.VertexBufferRHI, Vertices.Places.GetData(), Vertices.Places.Num() * Vertices.Places.GetTypeSize());
			Upload(Buffers.StaticMeshVertexBuffer.TangentsVertexBuffer.VertexBufferRHI, Vertices.Axes.GetData(), Vertices.Axes.Num() * Vertices.Axes.GetTypeSize());
		}

		virtual SIZE_T GetTypeHash() const override
		{
			static size_t UniquePointer;
			return reinterpret_cast<size_t>(&UniquePointer);
		}

		virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily, uint32 VisibilityMap, FMeshElementCollector& Collector) const override
		{
			for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
			{
				if (!(VisibilityMap & (1 << ViewIndex)))
				{
					continue;
				}
				FDynamicPrimitiveUniformBuffer& Uniforms = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
				FPrimitiveUniformShaderParametersBuilder Builder;
				BuildUniformShaderParameters(Builder);
				Uniforms.Set(Collector.GetRHICommandList(), Builder);

				FMeshBatch& Mesh = Collector.AllocateMesh();
				Mesh.VertexFactory = &VertexFactory;
				Mesh.MaterialRenderProxy = MaterialProxy;
				Mesh.ReverseCulling = IsLocalToWorldDeterminantNegative();
				Mesh.Type = PT_TriangleList;
				Mesh.DepthPriorityGroup = SDPG_World;
				Mesh.bCanApplyViewModeOverrides = false;
				FMeshBatchElement& Element = Mesh.Elements[0];
				Element.IndexBuffer = &IndexBuffer;
				Element.PrimitiveUniformBufferResource = &Uniforms.UniformBuffer;
				Element.FirstIndex = 0;
				Element.NumPrimitives = IndexBuffer.Indices.Num() / 3;
				Element.MinVertexIndex = 0;
				Element.MaxVertexIndex = Buffers.PositionVertexBuffer.GetNumVertices() - 1;
				Collector.AddMesh(ViewIndex, Mesh);
			}
		}

		virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
		{
			FPrimitiveViewRelevance Result;
			Result.bDrawRelevance = IsShown(View) && !IsTooFar(GetBounds().GetBox(), CullDistance, *View);
			Result.bDynamicRelevance = true;
			Result.bRenderInMainPass = ShouldRenderInMainPass();
			Result.bRenderCustomDepth = ShouldRenderCustomDepth();
			MaterialRelevance.SetPrimitiveViewRelevance(Result);
			return Result;
		}

		virtual uint32 GetMemoryFootprint() const override { return sizeof(*this) + GetAllocatedSize() + IndexBuffer.Indices.GetAllocatedSize(); }

	private:
		FStaticMeshVertexBuffers Buffers;
		FDynamicMeshIndexBuffer32 IndexBuffer;
		FLocalVertexFactory VertexFactory;
		const FMaterialRenderProxy* MaterialProxy = nullptr;
		FMaterialRelevance MaterialRelevance;
		float CullDistance = 0.f;
	};
}

void UArenaMovingMeshComponent::FVertices::SetNum(int32 Num)
{
	Places.SetNumUninitialized(Num);
	Axes.SetNumUninitialized(2 * Num);
}

void UArenaMovingMeshComponent::FVertices::Set(int32 Index, const FVector3f& Place, const FVector3f& Normal)
{
	Places[Index] = Place;
	Axes[2 * Index] = FVector4f(FVector3f(Normal.Z, 0.f, -Normal.X).GetSafeNormal(UE_SMALL_NUMBER, FVector3f::ForwardVector), 0.f);
	Axes[2 * Index + 1] = FVector4f(Normal, 1.f);
}

UArenaMovingMeshComponent::UArenaMovingMeshComponent()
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
	TranslucencySortPriority = ArenaUE2World::DrawMeshes;
}

void UArenaMovingMeshComponent::ShowShape()
{
	UpdateBounds();
	MarkRenderStateDirty();
}

FPrimitiveSceneProxy* UArenaMovingMeshComponent::CreateSceneProxy()
{
	const FVertices Vertices = MakeVertices();
	return Vertices.Places.Num() > 0 ? new ArenaMovingMeshLocal::FMovingMeshProxy(*this, Vertices) : nullptr;
}

void UArenaMovingMeshComponent::SendRenderDynamicData_Concurrent()
{
	Super::SendRenderDynamicData_Concurrent();
	if (ArenaMovingMeshLocal::FMovingMeshProxy* Proxy = static_cast<ArenaMovingMeshLocal::FMovingMeshProxy*>(SceneProxy))
	{
		ENQUEUE_RENDER_COMMAND(ArenaMovingMeshVertices)([Proxy, Vertices = MakeVertices()](FRHICommandListImmediate& RHICmdList)
		{
			Proxy->SetVertices_RenderThread(RHICmdList, Vertices);
		});
	}
}

FMatrix UArenaMovingMeshComponent::GetRenderMatrix() const
{
	const AArenaSkybox* Box = Sky.Get();
	return Box ? Super::GetRenderMatrix() * Box->GetZoneToWorld() : Super::GetRenderMatrix();
}

void UArenaMovingMeshComponent::UpdateBounds()
{
	Super::UpdateBounds();
	if (const AArenaSkybox* Box = Sky.Get())
	{
		Bounds = Bounds.TransformBy(Box->GetZoneToWorld());
	}
}

void UArenaMovingMeshComponent::ForEachToucher(const UWorld& World, TFunctionRef<void(const AActor&, float)> Visit)
{
	for (TActorIterator<APawn> It(&World); It; ++It)
	{
		Visit(**It, 1.f);
	}
	for (TActorIterator<AArenaProjectile> It(&World); It; ++It)
	{
		float Share = 1.f;
		switch (It->GetParams().Kind)
		{
		case EArenaProjKind::Rocket: Share = 10.f; break;
		case EArenaProjKind::ShockBall: Share = 8.f; break;
		case EArenaProjKind::LinkBolt: Share = 6.f; break;
		case EArenaProjKind::BioGlob: Share = 5.f + 0.3f * It->GetGoopLevel(); break;
		case EArenaProjKind::Grenade: Share = 3.f; break;
		default: break;
		}
		Visit(**It, Share);
	}
	for (TActorIterator<AUE2NetProjectile> It(&World); It; ++It)
	{
		const FString Style = It->GetStyle().ToString();
		Visit(**It, Style.Contains(TEXT("Rocket")) ? 10.f : Style.Contains(TEXT("Shock")) ? 8.f : Style.Contains(TEXT("Link")) ? 6.f : Style.Contains(TEXT("Bio")) ? 5.f : Style.Contains(TEXT("Grenade")) ? 3.f : 1.f);
	}
}
