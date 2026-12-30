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
		FArenaCanvasShader(ArenaCanvasBlend::EBlend InBlend, float InClip, bool bInBytes, const FTexture* InPicture, const FSamplerStateInitializerRHI& InFilter)
			: Blend(InBlend), Clip(InClip), bBytes(bInBytes), Picture(InPicture), Filter(InFilter) {}

		virtual void BindShaders(FRHICommandList& RHICmdList, FGraphicsPipelineStateInitializer& PSO, ERHIFeatureLevel::Type FeatureLevel,
			const FMatrix& Transform, const float Gamma, const FMatrix& ColorWeights, const FTexture* Texture) override
		{
			const TShaderMapRef<FSimpleElementVS> Vertex(GetGlobalShaderMap(FeatureLevel));
			const TShaderMapRef<FSimpleElementGammaPS_SRGB> OfLight(GetGlobalShaderMap(FeatureLevel));
			const TShaderMapRef<FSimpleElementPS> OfBytes(GetGlobalShaderMap(FeatureLevel));
			const TShaderMapRef<FSimpleElementMaskedGammaPS<true>> CutLight(GetGlobalShaderMap(FeatureLevel));
			const TShaderMapRef<FSimpleElementMaskedGammaPS<false>> CutBytes(GetGlobalShaderMap(FeatureLevel));
			const bool bCuts = Clip > 0.f;
			PSO.BoundShaderState.VertexDeclarationRHI = GSimpleElementVertexDeclaration.VertexDeclarationRHI;
			PSO.BoundShaderState.VertexShaderRHI = Vertex.GetVertexShader();
			PSO.BoundShaderState.PixelShaderRHI = bCuts ? (bBytes ? CutBytes.GetPixelShader() : CutLight.GetPixelShader()) : bBytes ? OfBytes.GetPixelShader() : OfLight.GetPixelShader();
			switch (Blend)
			{
			case ArenaCanvasBlend::EBlend::Alpha:
				PSO.BlendState = TStaticBlendState<CW_RGB, BO_Add, BF_SourceAlpha, BF_InverseSourceAlpha>::GetRHI();
				break;
			case ArenaCanvasBlend::EBlend::Opaque:
				PSO.BlendState = TStaticBlendState<CW_RGB>::GetRHI();
				break;
			case ArenaCanvasBlend::EBlend::Screen:
				PSO.BlendState = TStaticBlendState<CW_RGB, BO_Add, BF_One, BF_InverseSourceColor>::GetRHI();
				break;
			case ArenaCanvasBlend::EBlend::Add:
				PSO.BlendState = TStaticBlendState<CW_RGB, BO_Add, BF_One, BF_One>::GetRHI();
				break;
			case ArenaCanvasBlend::EBlend::Premultiplied:
				PSO.BlendState = TStaticBlendState<CW_RGB, BO_Add, BF_One, BF_InverseSourceAlpha>::GetRHI();
				break;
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
			// (not the texture that the canvas names: it leaves out that of triangles with a shader of their own)
			FTexture Filtered;
			Filtered.TextureRHI = Picture->TextureRHI;
			Filtered.SamplerStateRHI = RHICreateSamplerState(Filter);
			SetGraphicsPipelineState(RHICmdList, PSO, 0);
			SetShaderParametersLegacyVS(RHICmdList, Vertex, Transform);
			if (bCuts && bBytes)
			{
				SetShaderParametersLegacyPS(RHICmdList, CutBytes, &Filtered, 1.f, Clip, SE_BLEND_Opaque);
			}
			else if (bCuts)
			{
				SetShaderParametersLegacyPS(RHICmdList, CutLight, &Filtered, Gamma, Clip, SE_BLEND_Opaque);
			}
			else if (bBytes)
			{
				SetShaderParametersLegacyPS(RHICmdList, OfBytes, &Filtered);
			}
			else
			{
				SetShaderParametersLegacyPS(RHICmdList, OfLight, &Filtered, Gamma, SE_BLEND_Opaque);
			}
		}

	private:
		ArenaCanvasBlend::EBlend Blend;
		/** The alpha of the texture that it takes to be drawn. */
		float Clip;
		bool bBytes;
		const FTexture* Picture;
		FSamplerStateInitializerRHI Filter;
	};

	/** One of them for all equal tiles of a frame: the canvas draws these in one go. */
	FArenaCanvasShader* ShaderFor(ArenaCanvasBlend::EBlend Blend, float Clip, bool bBytes, const FTexture* Picture, const UTexture* Texture)
	{
		using FKey = TTuple<const FTexture*, uint8, float>;
		static TMap<FKey, TRefCountPtr<FArenaCanvasShader>> Known;
		static uint64 Frame = 0;
		if (Frame != GFrameCounter)
		{
			Frame = GFrameCounter;
			Known.Reset();
		}
		TRefCountPtr<FArenaCanvasShader>& Shader = Known.FindOrAdd(FKey(Picture, uint8(Blend), Clip));
		if (!Shader)
		{
			Shader = new FArenaCanvasShader(Blend, Clip, bBytes, Picture, ArenaRuntimeContent::GetCanvasFilter(Texture));
		}
		return Shader;
	}
}

template <typename TItem>
static void SetOn(TItem& Item, ArenaCanvasBlend::EBlend Blend, UTexture* Texture, const FColor& Color, int32 AlphaRef)
{
	UTexture* Bytes = ArenaRuntimeContent::GetMaterialTexture(Texture, true);
	const bool bBytes = Bytes && !Bytes->SRGB && Bytes->GetResource();
	if (bBytes)
	{
		Item.Texture = Bytes->GetResource();
	}
	Item.SetColor(bBytes ? Color.ReinterpretAsLinear() : FLinearColor(Color));
	// (the shader looks at the alpha of the texture alone)
	const float Clip = AlphaRef < 0 ? 0.f : (float(AlphaRef) + 0.5f) / FMath::Max(float(Color.A), 1.f);
	Item.BatchedElementParameters = ShaderFor(Blend, Clip, bBytes, Item.Texture, Texture);
}

#else

template <typename TItem>
static void SetOn(TItem& Item, ArenaCanvasBlend::EBlend Blend, UTexture* Texture, const FColor& Color, int32 AlphaRef)
{
	using ArenaCanvasBlend::EBlend;
	switch (Blend)
	{
	case EBlend::Alpha:
	case EBlend::Premultiplied:
		Item.SetColor(FLinearColor(Color));
		Item.BlendMode = SE_BLEND_Translucent;
		break;
	case EBlend::Opaque:
		Item.SetColor(FLinearColor(Color));
		Item.BlendMode = AlphaRef < 0 ? SE_BLEND_Opaque : SE_BLEND_Masked;
		break;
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
	case EBlend::Screen:
	case EBlend::Add:
	case EBlend::Brighten:
		Item.SetColor(FLinearColor(Color));
		Item.BlendMode = SE_BLEND_Additive;
		break;
	}
}

#endif

void ArenaCanvasBlend::Set(FCanvasTileItem& Item, EBlend Blend, UTexture* Texture, const FColor& Color, int32 AlphaRef)
{
	SetOn(Item, Blend, Texture, Color, AlphaRef);
}

void ArenaCanvasBlend::Set(FCanvasTriangleItem& Item, EBlend Blend, UTexture* Texture, const FColor& Color, int32 AlphaRef)
{
	SetOn(Item, Blend, Texture, Color, AlphaRef);
}
