#include "ArenaCanvasBlend.h"

#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "Engine/Texture.h"

#if IS_MONOLITHIC && !UE_SERVER
#include "ArenaRuntimeContent.h"
#include "BatchedElements.h"
#include "PipelineStateCache.h"
#include "RHICommandList.h"
#include "RHIStaticStates.h"
#include "ShaderParameterUtils.h"
#include "SimpleElementShaders.h"

namespace
{
	/** The canvas' own shaders with another way to blend. bBytes: the texture's and the tile's colours are what is shown, not light. */
	class FArenaCanvasShader final : public FBatchedElementParameters
	{
	public:
		FArenaCanvasShader(ArenaCanvasBlend::EBlend InBlend, bool bInBytes) : Blend(InBlend), bBytes(bInBytes) {}

		virtual void BindShaders(FRHICommandList& RHICmdList, FGraphicsPipelineStateInitializer& PSO, ERHIFeatureLevel::Type FeatureLevel,
			const FMatrix& Transform, const float Gamma, const FMatrix& ColorWeights, const FTexture* Texture) override
		{
			const TShaderMapRef<FSimpleElementVS> Vertex(GetGlobalShaderMap(FeatureLevel));
			const TShaderMapRef<FSimpleElementGammaPS_SRGB> OfLight(GetGlobalShaderMap(FeatureLevel));
			const TShaderMapRef<FSimpleElementPS> OfBytes(GetGlobalShaderMap(FeatureLevel));
			PSO.BoundShaderState.VertexDeclarationRHI = GSimpleElementVertexDeclaration.VertexDeclarationRHI;
			PSO.BoundShaderState.VertexShaderRHI = Vertex.GetVertexShader();
			PSO.BoundShaderState.PixelShaderRHI = bBytes ? OfBytes.GetPixelShader() : OfLight.GetPixelShader();
			switch (Blend)
			{
			case ArenaCanvasBlend::EBlend::Modulate:
				PSO.BlendState = TStaticBlendState<CW_RGB, BO_Add, BF_DestColor, BF_SourceColor>::GetRHI();
				break;
			case ArenaCanvasBlend::EBlend::Darken:
				PSO.BlendState = TStaticBlendState<CW_RGB, BO_Add, BF_Zero, BF_InverseSourceColor>::GetRHI();
				break;
			case ArenaCanvasBlend::EBlend::Brighten:
				PSO.BlendState = TStaticBlendState<CW_RGB, BO_Add, BF_SourceAlpha, BF_One>::GetRHI();
				break;
			}
			SetGraphicsPipelineState(RHICmdList, PSO, 0);
			SetShaderParametersLegacyVS(RHICmdList, Vertex, Transform);
			if (bBytes)
			{
				SetShaderParametersLegacyPS(RHICmdList, OfBytes, Texture);
			}
			else
			{
				SetShaderParametersLegacyPS(RHICmdList, OfLight, Texture, Gamma, SE_BLEND_Opaque);
			}
		}

	private:
		ArenaCanvasBlend::EBlend Blend;
		bool bBytes;
	};
}

void ArenaCanvasBlend::Set(FCanvasTileItem& Item, EBlend Blend, UTexture* Texture, const FColor& Color)
{
	static const TRefCountPtr<FArenaCanvasShader> Shaders[][2] =
	{
		{ new FArenaCanvasShader(EBlend::Modulate, false), new FArenaCanvasShader(EBlend::Modulate, true) },
		{ new FArenaCanvasShader(EBlend::Darken, false), new FArenaCanvasShader(EBlend::Darken, true) },
		{ new FArenaCanvasShader(EBlend::Brighten, false), new FArenaCanvasShader(EBlend::Brighten, true) }
	};
	UTexture* Bytes = ArenaRuntimeContent::GetMaterialTexture(Texture, true);
	const bool bBytes = Bytes && !Bytes->SRGB && Bytes->GetResource();
	if (bBytes)
	{
		Item.Texture = Bytes->GetResource();
	}
	Item.SetColor(bBytes ? Color.ReinterpretAsLinear() : FLinearColor(Color));
	Item.BatchedElementParameters = Shaders[uint8(Blend)][bBytes];
}

#else

void ArenaCanvasBlend::Set(FCanvasTileItem& Item, EBlend Blend, UTexture* Texture, const FColor& Color)
{
	switch (Blend)
	{
	case EBlend::Modulate:
	{
		// (the canvas multiplies colours in linear light, where twice on the screen is 4.6 times; it cannot brighten)
		const FLinearColor Light(Color);
		Item.SetColor(FLinearColor(Light.R * 4.6f, Light.G * 4.6f, Light.B * 4.6f, Light.A));
		Item.BlendMode = SE_BLEND_Modulate;
		break;
	}
	case EBlend::Darken:
		Item.SetColor(FLinearColor(0.f, 0.f, 0.f, 0.35f * FLinearColor(Color).GetLuminance()));
		Item.BlendMode = SE_BLEND_Translucent;
		break;
	case EBlend::Brighten:
		Item.SetColor(FLinearColor(Color));
		Item.BlendMode = SE_BLEND_Additive;
		break;
	}
}

#endif
