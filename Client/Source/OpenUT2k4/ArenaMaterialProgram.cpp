#include "ArenaMaterialProgram.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeMaterialGraph.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureCube.h"
#include "Materials/MaterialInstanceDynamic.h"

/*
 * UT2004's rules, measured in its own client with test materials (textures of one colour, light L of 0, 0.5 and 1):
 *
 * Texture            colour x L; the alpha blends (bAlphaTexture) or cuts out at 0.5 (bMasked).
 * Shader             lerp(Diffuse x L, SelfIllumination, SelfIlluminationMask's alpha) + Specular x SpecularityMask's alpha.
 *                    Without a self illumination mask the self illumination covers everything, without a specularity mask the
 *                    specular layer counts fully; it is never lit. ModulateSpecular2X: 2 x Diffuse x L x Specular instead,
 *                    without the mask; with Opacity that pass multiplies everything seen there, incl. the scene behind.
 *                    Opacity's alpha blends (OB_Normal) or cuts out (OB_Masked, else the diffuse alpha does). With the other
 *                    blendings its alpha means nothing, but whatever they are, a Shader with Opacity is drawn in passes: the lit
 *                    diffuse layer, a masked self illumination that blends with the mask x Opacity, and the specular layer,
 *                    which is added on top. Without Opacity all of it is one colour, which modulates, darkens, brightens.
 * Alpha of the light The vertex colours of baked meshes have an alpha, often 0. It is multiplied with the alpha of the texture
 *                    that is lit where this one also is the alpha of a bare surface, the Shader's Opacity (the same material,
 *                    not just the same texture) or, without Opacity and self illumination, its SpecularityMask. When the self
 *                    illumination covers the diffuse texture, a SpecularityMask that is the same as the latter gives the self
 *                    illumination's alpha instead. No effect on Combiners.
 * Detail             2 x the lit and self illuminated colour x Detail, before the specular layer, at any distance. A texture's
 *                    own detail counts directly on a surface and as a Shader's diffuse or self illumination, a Shader's detail
 *                    comes before it. None in a Combiner, in a Shader with an opacity layer, under a FinalBlend around a bare
 *                    texture. A bare texture's detail moves with it, a Shader's only follows what is above the Shader.
 * Combiner           as a Shader's material it is calculated first and lit as a whole, and so it is by the lightmap of a BSP
 *                    surface. Directly on a mesh only what is drawn first is lit: the Combiner among its two materials (of that
 *                    one again only what is drawn first), else a constant colour (ConstantColor, FadeColor), else Material1.
 *                    That's how mods paint players (texture + colour): the colour gets brighter with the light, not the texture.
 *                    Add: 1 + 2. Subtract: 2 - 1. AlphaBlend_With_Mask: lerp(1, 2, mask), by Material1's alpha without a mask.
 *                    Add_With_Mask_Modulation: 2 + alpha of 2 x 1, all lit, where a Combiner or a constant colour as Material2
 *                    has the alpha of the mask, if there is one. Use_Color_From_Mask shows what is drawn first. Modulate2X and
 *                    4X only work on Multiply. (Two constant colours, or one beside a Combiner, are more than UT2004 can draw:
 *                    it shows Engine.DefaultTexture, this one what was meant.)
 *                    Its alpha has nothing to do with the colour operation: the mask's (Material1's without a mask), 1 x 2,
 *                    1 + 2, or that of one of the two. InvertMask turns the alpha of the mask's texture around wherever
 *                    this Combiner uses it.
 * FinalBlend         its blending replaces that of the material below. The alpha of a Shader without Opacity is that of the last
 *                    layer that has one: SpecularityMask, SelfIlluminationMask, SelfIllumination, Diffuse. With Opacity the
 *                    lit diffuse layer is blended by the latter, then a masked self illumination by mask x Opacity, then the
 *                    specular layer is added by its own mask alone.
 * ColorModifier      2 x colour x everything below it (1 x on an unlit surface), and its alpha; ignored inside a Shader or Combiner.
 * Two sides          read from the outside inwards: a FinalBlend's TwoSided replaces what was said around it, a ColorModifier's
 *                    RenderTwoSided (on unless switched off) comes on top. The Shader's TwoSided counts without a FinalBlend
 *                    around it, the texture's bTwoSided without either of them. Nothing inside a Shader or Combiner counts; a
 *                    Combiner has one side. A mesh particle with a colour is two-sided unless there is a FinalBlend.
 * OpacityModifier    does nothing.
 * Shader             below another Shader or a Combiner: nothing of it is calculated, the plain light comes through, without the
 *                    factor 2 it has everywhere else. As one side of a Multiply or an Add it does nothing.
 * Mesh particles     (MeshEmitter) have their own colour wherever the material has a constant one: ConstantColor, FadeColor and
 *                    ColorModifier. It is white unless the emitter scales or fades it; UseParticleColor comes on top of that.
 * TexModifier        each is a 3 x 3 matrix, which is always calculated (the one saved with it can be missing or wrong), the
 *                    outermost one is applied first to (u, v, 1). TexScaler: divided by the scale, plus the offset. TexRotator: yaw,
 *                    pitch and roll about the offset, like a rotator's axes; one that pitches or rolls changes the third number,
 *                    which every shift below it is multiplied by. Offsets are texels of the material below: of a Shader's
 *                    diffuse texture, of a Combiner's larger one. TexPanner: rate x seconds of the level, modulo 8 on each axis
 *                    (its sign stays), before the TexScaler below it.
 * TexEnvMap          the reflected view direction R, calculated per vertex, in world or view space (right, up, ahead), goes
 *                    through the matrices of all TexModifiers, those around the TexEnvMap as well as those inside, in that order.
 *                    View space on a flat texture: (R.x, R.y, R.z + 1) instead of (u, v, 1), then v is turned around (1 - v). So a
 *                    shift counts more the more the surface looks away, and while the shift of a TexPanner grows up to 8 its
 *                    pattern becomes denser and denser: the rings of the ion cannon's energy sphere.
 *                    With TexCoordProjected (R.x, R.y, R.z), divided by the third number.
 *                    View space on a Cubemap: R times the matrix, with its shift added to the first two numbers once more.
 *                    World space on a Cubemap: R, as it is in view space, times the transposed matrix, without anything added, and
 *                    only then turned into the world.
 *                    World space on a flat texture shows a corner, whatever the modifiers do. A Cubemap without a TexEnvMap is
 *                    looked up in the direction of the texture coordinates, (u, v, 0): streaks. One that lacks a face shows the
 *                    corner of the Shader's diffuse texture (the ponds of ONS-Dawn).
 * TexCoordSource     which UV set of the mesh its texture gets. That holds for the fixed parts of a level. On a movable actor all
 *                    textures of a material get the second set as soon as one of them asks for it (the mask of a Combiner is not
 *                    asked): the net of energy above a power core, whose first set has the same V everywhere. The meshes of a
 *                    MeshEmitter always show the second set if they have one, whatever the material says (a land mine's
 *                    rocks, whose second set was never filled).
 * VertexColor        the alpha stored in the mesh's vertices, as the mask of a Combiner or a Shader's Opacity.
 * Depth              what blends hides what is drawn after it but lies farther away (the order: ArenaDrawOrder.h), except a
 *                    Shader with Opacity or one that is Translucent, Modulated or Brightening and a FinalBlend without ZWrite.
 *                    The texels of a bare texture whose alpha is 0 don't, nor do those a FinalBlend's AlphaTest drops.
 * Second texture     of an actor (UV2Texture), drawn with the mesh's second UV set, on all its sections. A mesh without one shows
 *                    the texture's corner everywhere.
 *                    Light map, macro (the same): 2 x the diffuse texture x the second one, in a Shader before and else after
 *                    the light. The other layers of a Shader stay as they are. Any other material becomes opaque and loses its
 *                    colour. No detail texture except a Shader's own Detail. Shaders do nothing as a light map, Combiners work.
 *                    Skin: instead of the diffuse texture of a Shader, whose other layers stay (its Detail too, else the
 *                    second texture brings its own), and instead of any other material. A Shader as the second texture
 *                    replaces everything, with all its layers on the second UV set.
 *                    A FinalBlend around a Combiner ignores all this.
 *                    One thing is not like in the client these rules were measured in (OpenGL, Linux): that one also draws
 *                    the mesh's own textures with the second UV set. That is a light map's, each spot of the mesh once within
 *                    0..1, so it stretches a tiled floor up to 17 times (BR-DE-ElecFields, DM-Gestalt, DM-Flux2); the first
 *                    UV set is the one the maps were made with, and the one used here.
 */
namespace ArenaMaterialProgramLocal
{
	using namespace ArenaRuntimeMaterials;
	using FProgram = FArenaMaterialProgram;

	/** What the modifiers above a material do to its coordinates. */
	struct FCoords
	{
		/** Outermost first. */
		TArray<FNodePtr> Modifiers;
		FProgram::ESource Source = FProgram::ESource::UV0;
		double Scale = 1.0;
	};

	class FCompiler
	{
	public:
		FCompiler(FProgram& InOut, const FString& InBase, const double* BaseUV, FProgram::ESource InSource, const FProgram::FSecond* InSecond, bool bInLightMapped, bool bInParticle, int32 InDrop)
			: P(InOut), Base(InBase), Source(InSource), Second(InSecond), bLightMapped(bInLightMapped), bParticle(bInParticle), Drop(InDrop)
		{
			P = FProgram();
			P.bSequenceLit = bLightMapped;
			P.Layers.AddDefaulted();
			P.BaseSource = IsSkin() ? Second->Source() : Source;
			if (BaseUV)
			{
				FMemory::Memcpy(BaseTransform, BaseUV, sizeof(BaseTransform));
			}
		}

		void Run(const FString& Path)
		{
			FString Ref = Path;
			FCoords Coords;
			Coords.Source = Source;
			bool bHaveBlend = false, bColourBlends = true;
			int32 Doubles = 0;
			FVector4f Colour(1.f, 1.f, 1.f, 1.f);
			P.bTwoSided = SidesOf(Path).bBoth;
			FNodePtr N;
			for (int32 Depth = 0; Depth < 24; ++Depth)
			{
				const FNodePtr Above = N;
				N = Next(Ref, Above);
				if (!N.IsValid())
				{
					return;
				}
				if (!N->bMaterial)
				{
					break;
				}
				if (N->IsA(TEXT("FinalBlend")))
				{
					if (!bHaveBlend)
					{
						static const FProgram::EBlend Modes[] = { FProgram::EBlend::Opaque, FProgram::EBlend::Modulate, FProgram::EBlend::Alpha, FProgram::EBlend::AlphaModulate,
							FProgram::EBlend::Translucent, FProgram::EBlend::Darken, FProgram::EBlend::Brighten, FProgram::EBlend::Invisible };
						const int32 Mode = int32(Num(Prop(*N, TEXT("FrameBufferBlending")), 0));
						P.Blend = Mode >= 0 && Mode < UE_ARRAY_COUNT(Modes) ? Modes[Mode] : FProgram::EBlend::Opaque;
						P.MaskRef = 0.f;
						if (Truthy(Prop(*N, TEXT("AlphaTest"))))
						{
							P.MaskRef = float((Num(Prop(*N, TEXT("AlphaRef")), 0.0) + 0.5) / 255.0);
							P.Blend = P.Blend == FProgram::EBlend::Opaque ? FProgram::EBlend::Masked : P.Blend;
						}
						const TSharedPtr<FJsonValue> Writes = Prop(*N, TEXT("ZWrite"));
						P.bWritesDepth = !Writes.IsValid() || Truthy(Writes);
						bHaveBlend = true;
					}
				}
				else if (N->IsA(TEXT("ColorModifier")))
				{
					Colour *= bParticle ? FVector4f(1.f, 1.f, 1.f, 1.f) : ColourOf(*N, TEXT("Color"), FVector4f(1.f, 1.f, 1.f, 1.f));
					++Doubles;
					const TSharedPtr<FJsonValue> Blends = Prop(*N, TEXT("AlphaBlend"));
					bColourBlends &= !Blends.IsValid() || Truthy(Blends);
				}
				else if (N->IsA(TEXT("MaterialSwitch")) || N->IsA(TEXT("MaterialSequence")) || N->IsA(TEXT("OpacityModifier")))
				{
					// (a sequence: the first item stands for all, its texture is layer 0, which changes over time)
				}
				else if (N->IsA(TEXT("Modifier")) && !IsReflection(*N))
				{
					Coords.Modifiers.Add(N);
					Channel(*N, Coords);
				}
				else
				{
					break;
				}
				Ref = Below(*N);
			}

			int32 Reg = INDEX_NONE, AlphaReg = INDEX_NONE;
			if (!N->bMaterial)
			{
				const int32 T = Texture(N, Coords);
				Reg = Emit(FProgram::EOp::Multiply, T, FProgram::RegLight, FProgram::RegOne, false, FProgram::EAlpha::Multiply);
				AlphaReg = Reg;
				const int32 Map = Second ? SecondLayer() : INDEX_NONE;
				if (Map != INDEX_NONE)
				{
					Reg = Emit(FProgram::EOp::Multiply2X, Reg, Map);
					P.Blend = FProgram::EBlend::Opaque;
					P.MaskRef = 0.f;
					P.bTwoSided = N->bTwoSided;
					bHaveBlend = true;
					Doubles = 0;
				}
				if (!bHaveBlend && T == VirtualLayer)
				{
					Reg = Detail(Reg, *N);
				}
				if (!bHaveBlend)
				{
					P.Blend = N->bMasked ? FProgram::EBlend::Masked : N->bAlphaTex ? FProgram::EBlend::Alpha : FProgram::EBlend::Opaque;
					// (what is fully transparent isn't drawn at all: no depth there either)
					P.MaskRef = P.Blend == FProgram::EBlend::Masked ? 0.5f : P.Blend == FProgram::EBlend::Alpha ? 0.5f / 255.f : 0.f;
				}
			}
			else if (N->IsA(TEXT("Shader")))
			{
				ShaderMaterial(*N, Coords, bHaveBlend, Reg, AlphaReg);
			}
			else
			{
				Reg = N->IsA(TEXT("Combiner")) && !bLightMapped ? CombinerMaterial(*N, Coords, 0, true) : INDEX_NONE;
				if (Reg == INDEX_NONE)
				{
					const int32 C = Evaluate(N->Path, Coords, 0, nullptr);
					Reg = C == INDEX_NONE ? INDEX_NONE : Emit(FProgram::EOp::Multiply, C, FProgram::RegLight);
				}
				AlphaReg = Reg;
				if (!bHaveBlend)
				{
					P.Blend = FProgram::EBlend::Opaque;
				}
			}
			if (Reg == INDEX_NONE || bOverflow)
			{
				return;
			}
			if (Doubles > 0)
			{
				FProgram::FConstant K;
				K.Value = FVector4f(Colour.X, Colour.Y, Colour.Z, Colour.W);
				float Extra = float(1 << FMath::Clamp(Doubles - 1, 0, 3));
				if (P.Blend == FProgram::EBlend::Opaque && Colour.W < 1.f && !bHaveBlend)
				{
					if (N->bMaterial || !bColourBlends)
					{
						Extra *= Colour.W; // over an opaque Shader the alpha only darkens
					}
					else
					{
						P.Blend = FProgram::EBlend::Alpha;
						P.MaskRef = 0.f;
					}
				}
				K.Value.X = FMath::Min(K.Value.X * Extra, 1.f);
				K.Value.Y = FMath::Min(K.Value.Y * Extra, 1.f);
				K.Value.Z = FMath::Min(K.Value.Z * Extra, 1.f);
				K.bParticle = bParticle;
				const int32 KReg = Constant(K);
				const int32 A = AlphaReg == INDEX_NONE ? FProgram::RegOne : AlphaReg;
				Reg = Emit(FProgram::EOp::Colour, Reg, KReg);
				P.Behind = P.Behind == FProgram::RegZero ? P.Behind : int16(Emit(FProgram::EOp::Colour, P.Behind, KReg));
				P.Limit = FProgram::RegZero;
				AlphaReg = Colour.W < 1.f ? Emit(FProgram::EOp::Multiply, A, KReg, FProgram::RegOne, false, FProgram::EAlpha::Multiply) : A;
			}
			if (bOverflow)
			{
				return;
			}
			P.Color = int16(Reg);
			P.Alpha = int16(AlphaReg == INDEX_NONE ? int32(FProgram::RegOne) : AlphaOf(AlphaReg));
			if (P.Blend != FProgram::EBlend::ModulatePlus && P.Blend != FProgram::EBlend::DarkenPlus)
			{
				P.Behind = P.Limit = FProgram::RegZero;
			}
			P.bValid = Finish();
			if (P.bValid)
			{
				Simplify();
			}
		}

	private:
		FProgram& P;
		FString Base;
		double BaseTransform[8] = { 1, 0, 0, 1, 0, 0, 0, 0 };
		FProgram::ESource Source;
		const FProgram::FSecond* Second;
		/** The light is a lightmap: it comes last. */
		bool bLightMapped;
		bool bParticle;
		/** 0: everything; 1: no detail texture; 2: no specular layer either. */
		int32 Drop;
		bool bOverflow = false;
		TSet<const FNode*> Active;
		/** The diffuse material of the Shader, whose first pass shows it. */
		FString PassBefore;
		/** The modifiers of every layer: the same texture through the same ones is the same layer. */
		TArray<TArray<const FNode*>> Chains;
		TArray<const FNode*> CubeChain;

		bool IsSkin() const { return Second && Second->Mode == FProgram::FSecond::EMode::Skin; }
		/** Register of the actor's second texture. */
		int32 SecondLayer()
		{
			FCoords Coords;
			Coords.Source = Second->Source();
			return Evaluate(Second->Material, Coords, 1, nullptr);
		}
		static FProgram::EDetailUV DetailUV(FProgram::ESource At)
		{
			return At == FProgram::ESource::UV1 ? FProgram::EDetailUV::Second : At == FProgram::ESource::Corner ? FProgram::EDetailUV::Corner : FProgram::EDetailUV::Mesh;
		}

		/** While compiling there is room for more than the masters have: Finish() keeps what the result needs. */
		enum : int32 { VirtualLayer = 1000, VirtualConst = 2000, VirtualResult = 3000, VirtualLimit = 64 };

		/** The register that a register's alpha comes from. */
		int32 AlphaOf(int32 Reg) const
		{
			while (Reg >= VirtualResult)
			{
				const FProgram::FOp& O = P.Ops[Reg - VirtualResult];
				const int32 From = O.Alpha == FProgram::EAlpha::A ? O.A : O.Alpha == FProgram::EAlpha::B ? O.B : O.Alpha == FProgram::EAlpha::Mask && !O.bInvertMask ? O.Mask : INDEX_NONE;
				if (From == INDEX_NONE)
				{
					break;
				}
				Reg = From;
			}
			return Reg;
		}

		/** Colours that are only needed without their alpha, or the other way round, take the shorter way. */
		void Shorten()
		{
			enum : uint8 { Rgb = 1, A = 2 };
			TArray<uint8> Needs;
			Needs.SetNumZeroed(P.Ops.Num());
			const auto Need = [&Needs](int32 Reg, uint8 What)
			{
				if (Reg >= VirtualResult)
				{
					Needs[Reg - VirtualResult] |= What;
				}
			};
			Need(P.Color, Rgb);
			Need(P.Behind, Rgb);
			Need(P.Limit, Rgb);
			Need(P.Alpha, A);
			for (int32 i = P.Ops.Num() - 1; i >= 0; --i)
			{
				FProgram::FOp& O = P.Ops[i];
				const bool bRgb = (Needs[i] & Rgb) != 0, bA = (Needs[i] & A) != 0;
				const bool bBoth = O.Alpha == FProgram::EAlpha::Multiply || O.Alpha == FProgram::EAlpha::Add;
				const uint8 OfA = (bRgb ? Rgb : 0) | (bA && (bBoth || O.Alpha == FProgram::EAlpha::A) ? A : 0);
				const uint8 OfB = (bRgb && O.Op != FProgram::EOp::Mask ? Rgb : 0) | ((bA && (bBoth || O.Alpha == FProgram::EAlpha::B)) || (bRgb && O.Op == FProgram::EOp::AddMasked) ? A : 0);
				const bool bMask = (bA && O.Alpha == FProgram::EAlpha::Mask) || (bRgb && (O.Op == FProgram::EOp::Add || O.Op == FProgram::EOp::Blend || O.Op == FProgram::EOp::Mask));
				if (!OfA)
				{
					O.A = FProgram::RegZero;
				}
				if (!OfB)
				{
					O.B = FProgram::RegZero;
				}
				if (!bMask)
				{
					O.Mask = FProgram::RegOne;
					O.bInvertMask = false;
				}
				Need(O.A, OfA);
				Need(O.B, OfB);
				Need(O.Mask, A);
			}
			// what only carried another alpha (x 1)
			const auto Skip = [this, &Needs](int16& Reg)
			{
				while (Reg >= VirtualResult && Needs[Reg - VirtualResult] == Rgb && P.Ops[Reg - VirtualResult].Op == FProgram::EOp::Multiply && P.Ops[Reg - VirtualResult].B == FProgram::RegOne)
				{
					Reg = P.Ops[Reg - VirtualResult].A;
				}
			};
			for (FProgram::FOp& O : P.Ops)
			{
				Skip(O.A);
				Skip(O.B);
			}
			Skip(P.Color);
			Skip(P.Behind);
			Skip(P.Limit);
		}

		/** Leaves out what the result does not use and numbers the rest like ue2_program. False: too much for the masters. */
		bool Finish()
		{
			Shorten();
			TArray<bool> Ops, Layers, Constants;
			Ops.SetNumZeroed(P.Ops.Num());
			Layers.SetNumZeroed(P.Layers.Num());
			Constants.SetNumZeroed(P.Constants.Num());
			bool bCube = false, bDetail = false;
			TArray<int32> Open = { P.Color, P.Behind, P.Limit, P.Alpha };
			while (Open.Num() > 0)
			{
				const int32 Reg = Open.Pop();
				if (Reg >= VirtualResult)
				{
					if (!Ops[Reg - VirtualResult])
					{
						Ops[Reg - VirtualResult] = true;
						const FProgram::FOp& O = P.Ops[Reg - VirtualResult];
						Open.Append({ O.A, O.B, O.Mask });
					}
				}
				else if (Reg >= VirtualConst)
				{
					Constants[Reg - VirtualConst] = true;
				}
				else if (Reg >= VirtualLayer)
				{
					Layers[Reg - VirtualLayer] = true;
				}
				bCube |= Reg == FProgram::RegCube;
				bDetail |= Reg == FProgram::RegDetail;
			}
			TMap<int32, int16> Final;
			const auto Keep = [&Final](auto& List, const TArray<bool>& Used, int32 From, int32 To, int32 Fixed)
			{
				int32 Kept = Fixed;
				for (int32 i = 0; i < Used.Num(); ++i)
				{
					if (i < Fixed || Used[i])
					{
						const int32 New = i < Fixed ? i : Kept++;
						Final.Add(From + i, int16(To + New));
						if (New != i)
						{
							List[New] = MoveTemp(List[i]);
						}
					}
				}
				List.SetNum(FMath::Min(Kept, List.Num()));
			};
			Keep(P.Layers, Layers, VirtualLayer, 0, 1);
			Keep(P.Constants, Constants, VirtualConst, FProgram::RegConst, 0);
			Keep(P.Ops, Ops, VirtualResult, FProgram::RegResult, 0);
			if (!Layers[0])
			{
				P.Layers[0] = FProgram::FLayer();
			}
			if (!bCube)
			{
				P.CubeFaces.Reset();
				P.CubeSteps.Reset();
			}
			if (!bDetail)
			{
				P.Detail = FProgram::FDetail();
			}
			if (P.Layers.Num() > FProgram::MaxLayers || P.Constants.Num() > FProgram::MaxConstants || P.Ops.Num() > FProgram::MaxOps)
			{
				return false;
			}
			const auto Renumber = [&Final](int16& Reg)
			{
				if (const int16* New = Final.Find(Reg))
				{
					Reg = *New;
				}
			};
			for (FProgram::FOp& O : P.Ops)
			{
				Renumber(O.A);
				Renumber(O.B);
				Renumber(O.Mask);
			}
			Renumber(P.Color);
			Renumber(P.Behind);
			Renumber(P.Limit);
			Renumber(P.Alpha);
			return true;
		}

		/** The material a reference below Above means: a texture with the material's own name counts as a texture. */
	public:
		/** FArenaMaterialProgram::GetSides */
		static FProgram::FSides SidesOf(const FString& Path)
		{
			FProgram::FSides Sides;
			bool bColour = false;
			FNodePtr N = Next(Path, nullptr);
			for (int32 Depth = 0; N.IsValid() && Depth < 24; ++Depth)
			{
				if (!N->bMaterial)
				{
					Sides.bBoth |= !Sides.bFinalBlend && !bColour && N->bTwoSided;
					break;
				}
				if (N->IsA(TEXT("FinalBlend")))
				{
					Sides.bBoth = Truthy(Prop(*N, TEXT("TwoSided")));
					Sides.bFinalBlend = true;
				}
				else if (N->IsA(TEXT("ColorModifier")))
				{
					const TSharedPtr<FJsonValue> Both = Prop(*N, TEXT("RenderTwoSided"));
					Sides.bBoth |= !Both.IsValid() || Truthy(Both);
					bColour = true;
				}
				else if (N->IsA(TEXT("Shader")))
				{
					Sides.bBoth |= !Sides.bFinalBlend && Truthy(Prop(*N, TEXT("TwoSided")));
					break;
				}
				else if (!N->IsA(TEXT("Modifier")) && !N->IsA(TEXT("MaterialSwitch")) && !N->IsA(TEXT("MaterialSequence")))
				{
					break;
				}
				N = Next(Below(*N), N);
			}
			return Sides;
		}

	private:
		static FNodePtr Next(const FString& Ref, const FNodePtr& Above)
		{
			FNodePtr N = Graph().Node(Ref);
			if (N.IsValid() && Above.IsValid() && N->bMaterial && N->Path.Equals(Above->Path, ESearchCase::IgnoreCase))
			{
				N = Graph().Node(Ref, true);
			}
			return N;
		}

		static FVector4f ColourOf(const FNode& N, const TCHAR* Key, const FVector4f& Default)
		{
			const TSharedPtr<FJsonValue> V = Prop(N, Key);
			if (!V.IsValid() || V->Type != EJson::Object)
			{
				return Default;
			}
			const TSharedPtr<FJsonObject> O = V->AsObject();
			auto C = [&O](const TCHAR* K) { return float(FMath::Clamp(Num(O->TryGetField(K), 0.0) / 255.0, 0.0, 1.0)); };
			return FVector4f(C(TEXT("R")), C(TEXT("G")), C(TEXT("B")), C(TEXT("A")));
		}

		/** Reference to the material a modifier, switch or sequence shows. */
		static FString Below(const FNode& N)
		{
			if (N.IsA(TEXT("MaterialSwitch")))
			{
				const TSharedPtr<FJsonValue> Mats = Prop(N, TEXT("Materials"));
				const int32 Cur = int32(Num(Prop(N, TEXT("Current")), 0));
				if (Mats.IsValid() && Mats->Type == EJson::Array)
				{
					const TArray<TSharedPtr<FJsonValue>>& A = Mats->AsArray();
					for (int32 i = 0; i < A.Num(); ++i)
					{
						const TSharedPtr<FJsonValue>& V = A[(FMath::Max(Cur, 0) + i) % A.Num()];
						if (IsRef(V))
						{
							return V->AsString();
						}
					}
				}
			}
			if (N.IsA(TEXT("MaterialSequence")))
			{
				const TSharedPtr<FJsonValue> Items = Prop(N, TEXT("SequenceItems"));
				if (Items.IsValid() && Items->Type == EJson::Array)
				{
					for (const TSharedPtr<FJsonValue>& It : Items->AsArray())
					{
						const TSharedPtr<FJsonObject> Item = It.IsValid() && It->Type == EJson::Object ? It->AsObject() : nullptr;
						const FString Ref = RefOf(Item.IsValid() ? Item->TryGetField(TEXT("Material")) : It);
						if (!Ref.IsEmpty())
						{
							return Ref;
						}
					}
				}
			}
			const FString Ref = PropRef(N, TEXT("Material"));
			return Ref.IsEmpty() ? PropRef(N, TEXT("FallbackMaterial")) : Ref;
		}

		static int32 CoordSource(const FNode& N) { return int32(Num(Prop(N, TEXT("TexCoordSource")), TCS_NoChange)); }
		static bool IsReflection(const FNode& N) { const int32 S = CoordSource(N); return N.IsA(TEXT("TexEnvMap")) || S == 10 || S == 11; }
	public:
		static bool HasOwnSet(const FNode& N)
		{
			// TexCoordSource 0-7: that UV set of the mesh (a mesh with one set repeats it)
			const int32 S = N.IsA(TEXT("TexCoordSource")) ? int32(Num(Prop(N, TEXT("SourceChannel")), FMath::Min(CoordSource(N), TCS_NoChange))) : CoordSource(N);
			return S >= 1 && S <= 7;
		}
	private:
		static void Channel(const FNode& N, FCoords& Coords)
		{
			if (HasOwnSet(N))
			{
				Coords.Source = FProgram::ESource::UV1;
			}
		}

		int32 Emit(FProgram::EOp Op, int32 A, int32 B, int32 Mask = FProgram::RegOne, bool bInvert = false, FProgram::EAlpha Alpha = FProgram::EAlpha::A)
		{
			using EOp = FProgram::EOp;
			if (P.Ops.Num() >= VirtualLimit)
			{
				bOverflow = true;
				return FProgram::RegZero;
			}
			const bool bMasks = Op == EOp::Add || Op == EOp::Blend || Op == EOp::Mask || Alpha == FProgram::EAlpha::Mask;
			FProgram::FOp O;
			O.Op = Op;
			O.Alpha = Alpha;
			O.A = int16(A);
			O.B = int16(B);
			O.Mask = int16(bMasks ? AlphaOf(Mask) : int32(FProgram::RegOne));
			O.bInvertMask = bMasks && bInvert;
			const int32 Known = P.Ops.IndexOfByPredicate([&O](const FProgram::FOp& Q)
				{ return Q.Op == O.Op && Q.Alpha == O.Alpha && Q.A == O.A && Q.B == O.B && Q.Mask == O.Mask && Q.bInvertMask == O.bInvertMask; });
			return VirtualResult + (Known != INDEX_NONE ? Known : P.Ops.Add(O));
		}

		int32 Constant(const FProgram::FConstant& K)
		{
			if (K.Period <= 0.0)
			{
				if (K.Value == FVector4f(1.f, 1.f, 1.f, 1.f) && !K.bParticle)
				{
					return FProgram::RegOne;
				}
				const int32 Known = P.Constants.IndexOfByPredicate([&K](const FProgram::FConstant& C) { return C.Period <= 0.0 && C.Value == K.Value && C.bParticle == K.bParticle; });
				if (Known != INDEX_NONE)
				{
					return VirtualConst + Known;
				}
			}
			if (P.Constants.Num() >= VirtualLimit)
			{
				bOverflow = true;
				return FProgram::RegOne;
			}
			return VirtualConst + P.Constants.Add(K);
		}

		static TArray<const FNode*> ChainOf(const FCoords& Coords)
		{
			TArray<const FNode*> Chain;
			for (const FNodePtr& M : Coords.Modifiers)
			{
				Chain.Add(M.Get());
			}
			return Chain;
		}

		/** What the modifiers do to the coordinates of a texture; bMoves: only the steps say it all. */
		static FUV StepsOf(const FCoords& Coords, const FNode& T, TArray<FArenaMaterialAnim::FStep>& Steps, bool& bMoves)
		{
			FUV UV;
			UV.V[0] = UV.V[3] = Coords.Scale;
			if (Coords.Scale != 1.0)
			{
				FArenaMaterialAnim::FStep& Step = Steps.AddDefaulted_GetRef();
				Step.Matrix[0] = Step.Matrix[3] = Coords.Scale;
			}
			for (const FNodePtr& M : Coords.Modifiers)
			{
				bool bHasStep;
				FUV Step;
				FString Flag;
				ModifierUV(*M, T, bHasStep, Step, Flag);
				if (Flag == TEXT("texgen"))
				{
					continue;
				}
				if (bHasStep)
				{
					UV = Compose(UV, Step);
				}
				Steps.Add(AnimStep(*M, bHasStep, Step, T));
			}
			bMoves = ArenaMaterialAnim::NeedsSteps(Steps, T.bClampU, T.bClampV, Coords.Source == FProgram::ESource::CameraReflection || Coords.Source == FProgram::ESource::Projected);
			return UV;
		}

		/** Register of a flat texture seen through the modifiers. */
		int32 Texture(const FNodePtr& T, const FCoords& Coords)
		{
			if (T->Png.IsEmpty())
			{
				return INDEX_NONE;
			}
			FProgram::FLayer L;
			L.Texture = T->Path;
			L.Source = Coords.Source;
			if (L.Source != FProgram::ESource::Corner)
			{
				const FUV UV = StepsOf(Coords, *T, L.Steps, L.bMoves);
				FMemory::Memcpy(L.UV, UV.V, sizeof(L.UV));
			}
			auto Same = [](const double* A, const double* B)
			{
				for (int32 i = 0; i < 8; ++i)
				{
					if (FMath::Abs(A[i] - B[i]) > 1e-6)
					{
						return false;
					}
				}
				return true;
			};
			const TArray<const FNode*> Chain = ChainOf(Coords);
			Chains.SetNum(P.Layers.Num());
			for (int32 i = 0; i < P.Layers.Num(); ++i)
			{
				if (P.Layers[i].Texture == L.Texture && P.Layers[i].Source == L.Source && Same(P.Layers[i].UV, L.UV) && (Chains[i] == Chain || (!P.Layers[i].bMoves && !L.bMoves)))
				{
					return VirtualLayer + i;
				}
			}
			// layer 0 is the texture the resolver picked
			if (P.Layers[0].Texture.IsEmpty() && L.Source == P.BaseSource && L.Texture.Equals(Base, ESearchCase::IgnoreCase) && Same(L.UV, BaseTransform))
			{
				P.Layers[0] = L;
				Chains[0] = Chain;
				return VirtualLayer;
			}
			if (P.Layers.Num() >= VirtualLimit)
			{
				bOverflow = true;
				return FProgram::RegOne;
			}
			Chains.Add(Chain);
			return VirtualLayer + P.Layers.Add(MoveTemp(L));
		}

		/** Coords: what is around it, without a TexEnvMap (ECube::Coordinates) it does nothing here. */
		int32 CubeMap(const FNode& N, FProgram::ECube Space, const FCoords& Coords = FCoords())
		{
			TArray<FString> Faces;
			for (int32 i = 0; i < 6; ++i)
			{
				Faces.Add(PropRef(N, i == 0 ? TEXT("Faces") : *FString::Printf(TEXT("Faces[%d]"), i)));
			}
			if (Faces[0].IsEmpty())
			{
				return INDEX_NONE;
			}
			if (Faces.Contains(FString()))
			{
				// such a cube map never gets to the graphics card: it goes on with the texture it had
				const FNodePtr Before = Graph().Node(PassBefore);
				FCoords Corner;
				Corner.Source = FProgram::ESource::Corner;
				return Before.IsValid() && !Before->bMaterial ? Texture(Before, Corner) : INDEX_NONE;
			}
			TArray<const FNode*> Chain = ChainOf(Coords);
			if (P.CubeFaces.Num() > 0)
			{
				if (P.CubeFaces == Faces && P.CubeSpace == Space && CubeChain == Chain)
				{
					return FProgram::RegCube;
				}
				bOverflow = true;
				return FProgram::RegZero;
			}
			P.CubeFaces = Faces;
			P.CubeSpace = Space;
			CubeChain = MoveTemp(Chain);
			if (CubeChain.Num() > 0)
			{
				const FNodePtr Face = Graph().Node(Faces[0], true);
				bool bMoves = false;
				StepsOf(Coords, Face.IsValid() ? *Face : N, P.CubeSteps, bMoves);
			}
			return FProgram::RegCube;
		}

		int32 Reflection(const FNodePtr& Node, const FCoords& Coords, int32 Depth)
		{
			const FNode& N = *Node;
			const bool bWorld = N.IsA(TEXT("TexEnvMap")) && Prop(N, TEXT("EnvMapType")).IsValid() ? Num(Prop(N, TEXT("EnvMapType")), 1.0) == 0.0 : CoordSource(N) == 10;
			FCoords Env = Coords;
			Env.Scale = 1.0;
			Env.Source = bWorld ? FProgram::ESource::Corner : Truthy(Prop(N, TEXT("TexCoordProjected"))) ? FProgram::ESource::Projected : FProgram::ESource::CameraReflection;
			if (!N.IsA(TEXT("TexEnvMap")))
			{
				Env.Modifiers.Add(Node); // (another modifier with such coordinates)
			}
			FString Ref = Below(N);
			FNodePtr T;
			for (int32 i = 0; i < 8; ++i)
			{
				T = Next(Ref, T);
				if (!T.IsValid() || !T->bMaterial || T->IsA(TEXT("Cubemap")) || !T->IsA(TEXT("Modifier")))
				{
					break;
				}
				if (T->IsA(TEXT("TexModifier")))
				{
					Env.Modifiers.Add(T);
				}
				Ref = Below(*T);
			}
			if (!T.IsValid())
			{
				return INDEX_NONE;
			}
			if (T->bMaterial && T->IsA(TEXT("Cubemap")))
			{
				return CubeMap(*T, bWorld ? FProgram::ECube::World : FProgram::ECube::Camera, Env);
			}
			if (!T->bMaterial)
			{
				return Texture(T, Env);
			}
			return Evaluate(Ref, Env, Depth + 1, nullptr);
		}

		/** Register with the colour of a material inside another one, INDEX_NONE without any. */
		int32 Evaluate(const FString& Ref, const FCoords& InCoords, int32 Depth, const FNode* Above)
		{
			FNodePtr N = Graph().Node(Ref);
			if (N.IsValid() && N->bMaterial && ((Above && N->Path.Equals(Above->Path, ESearchCase::IgnoreCase)) || Active.Contains(N.Get())))
			{
				N = Graph().Node(Ref, true); // a texture with the same name
			}
			if (!N.IsValid() || Depth > 24)
			{
				return INDEX_NONE;
			}
			if (!N->bMaterial)
			{
				return Texture(N, InCoords);
			}
			Active.Add(N.Get());
			ON_SCOPE_EXIT { Active.Remove(N.Get()); };
			if (IsReflection(*N))
			{
				return Reflection(N, InCoords, Depth);
			}
			if (N->IsA(TEXT("Combiner")))
			{
				return CombinerMaterial(*N, InCoords, Depth, false);
			}
			if (N->IsA(TEXT("Shader")))
			{
				FProgram::FConstant Half;
				Half.Value = FVector4f(0.5f, 0.5f, 0.5f, 1.f);
				return Emit(FProgram::EOp::Multiply, Constant(Half), FProgram::RegLight);
			}
			if (N->IsA(TEXT("Cubemap")))
			{
				return CubeMap(*N, FProgram::ECube::Coordinates);
			}
			if (bParticle && (N->IsA(TEXT("ConstantColor")) || N->IsA(TEXT("FadeColor"))))
			{
				FProgram::FConstant K;
				K.bParticle = true;
				return Constant(K);
			}
			if (N->IsA(TEXT("ConstantColor")))
			{
				FProgram::FConstant K;
				K.Value = ColourOf(*N, TEXT("Color"), FVector4f(0.f, 0.f, 0.f, 0.f));
				K.Source = N->Path;
				return Constant(K);
			}
			if (N->IsA(TEXT("FadeColor")))
			{
				FProgram::FConstant K;
				K.Value = ColourOf(*N, TEXT("Color1"), FVector4f(0.f, 0.f, 0.f, 0.f));
				K.Value2 = ColourOf(*N, TEXT("Color2"), FVector4f(0.f, 0.f, 0.f, 0.f));
				K.Period = Num(Prop(*N, TEXT("FadePeriod")), 0.0);
				K.Phase = Num(Prop(*N, TEXT("FadePhase")), 0.0);
				K.bSine = Num(Prop(*N, TEXT("ColorFadeType")), 0.0) == 1.0;
				if (K.Period <= 0.0)
				{
					K.Value = FVector4f(0.f, 0.f, 0.f, 0.f); // (UT2004 shows black)
				}
				return Constant(K);
			}
			if (N->IsA(TEXT("VertexColor")))
			{
				return FProgram::RegLight; // (every known one is a mask: the alpha stored in the mesh's vertices blends two textures)
			}
			if (N->IsA(TEXT("MaterialSequence")))
			{
				P.bSequenceLit = true;
			}
			if (N->IsA(TEXT("Modifier")) || N->IsA(TEXT("MaterialSwitch")) || N->IsA(TEXT("MaterialSequence")))
			{
				FCoords Coords = InCoords;
				if (N->IsA(TEXT("TexModifier")))
				{
					Coords.Modifiers.Add(N);
					Channel(*N, Coords);
				}
				return Evaluate(Below(*N), Coords, Depth + 1, N.Get());
			}
			return Evaluate(PropRef(*N, TEXT("FallbackMaterial")), InCoords, Depth + 1, N.Get());
		}

		/** Reg with the detail texture of the bare texture on a surface, which is layer 0. */
		int32 Detail(int32 Reg, const FNode& Texture)
		{
			const FNodePtr D = Drop < 1 && !Texture.Detail.IsEmpty() ? Graph().Node(Texture.Detail, true) : nullptr;
			return D.IsValid() && SetDetail(*D, Texture.DetailScale, FProgram::EDetailUV::Follows) ? Emit(FProgram::EOp::Multiply2X, Reg, FProgram::RegDetail) : Reg;
		}

		bool SetDetail(const FNode& Texture, double Scale, FProgram::EDetailUV At)
		{
			if (Texture.Png.IsEmpty() || Scale == 0.0 || !P.Detail.Texture.IsEmpty())
			{
				return false;
			}
			P.Detail.Texture = Texture.Path;
			P.Detail.Scale = Scale;
			P.Detail.At = At;
			return true;
		}

		/** Reg with a Shader's own detail layer, or else that of its diffuse (self illumination) texture. */
		int32 ShaderDetail(const FNode& N, const FCoords& Coords, int32 Reg)
		{
			if (Drop >= 1)
			{
				return Reg;
			}
			double Scale = Num(Prop(N, TEXT("DetailScale")), 8.0);
			FString Ref = PropRef(N, TEXT("Detail"));
			FProgram::ESource At = Coords.Source;
			if (Ref.IsEmpty())
			{
				if (Second && !IsSkin())
				{
					return Reg;
				}
				Ref = Second ? Second->Material : PropRef(N, TEXT("Diffuse"));
				At = Second ? Second->Source() : At;
				FNodePtr T = Next(Ref.IsEmpty() ? PropRef(N, TEXT("SelfIllumination")) : Ref, nullptr);
				for (int32 i = 0; i < 16 && T.IsValid() && T->bMaterial; ++i)
				{
					const bool bThrough = (T->IsA(TEXT("Modifier")) && !IsReflection(*T)) || T->IsA(TEXT("MaterialSwitch")) || T->IsA(TEXT("MaterialSequence"));
					T = bThrough ? Next(Below(*T), T) : nullptr;
				}
				if (!T.IsValid() || T->Detail.IsEmpty())
				{
					return Reg;
				}
				Ref = T->Detail;
				Scale = T->DetailScale;
			}
			const FNodePtr D = Graph().Node(Ref);
			// (only a texture is a detail layer, also one below modifiers: combiners, shaders and constant colours do nothing)
			FNodePtr Lowest = D;
			for (int32 i = 0; i < 16 && Lowest.IsValid() && Lowest->bMaterial && Lowest->IsA(TEXT("Modifier")); ++i)
			{
				Lowest = Next(Below(*Lowest), Lowest);
			}
			if (!Lowest.IsValid() || Lowest->bMaterial)
			{
				return Reg;
			}
			FCoords Fine = Coords;
			Fine.Source = At;
			if (D.IsValid() && !D->bMaterial && Coords.Modifiers.Num() == 0 && SetDetail(*D, Scale, DetailUV(At)))
			{
				return Emit(FProgram::EOp::Multiply2X, Reg, FProgram::RegDetail);
			}
			Fine.Scale *= Scale;
			const int32 Layer = Evaluate(Ref, Fine, 1, &N);
			return Layer == INDEX_NONE ? Reg : Emit(FProgram::EOp::Multiply2X, Reg, Layer);
		}

		static bool IsCombiner(const FString& Ref)
		{
			const FNodePtr N = Graph().Node(Ref);
			return N.IsValid() && N->bMaterial && N->IsA(TEXT("Combiner"));
		}

		/** Whether Ref, or what is below its modifiers, is one of these. */
		static bool IsAnyOf(const FString& Ref, std::initializer_list<const TCHAR*> Classes)
		{
			FNodePtr N = Graph().Node(Ref);
			for (int32 i = 0; i < 16 && N.IsValid() && N->bMaterial && N->IsA(TEXT("Modifier")) && !IsReflection(*N); ++i)
			{
				N = Next(Below(*N), N);
			}
			for (const TCHAR* Class : Classes)
			{
				if (N.IsValid() && N->bMaterial && N->IsA(Class))
				{
					return true;
				}
			}
			return false;
		}

		/** Ref, a material of the Combiner Above, if it is another Combiner (and not that one again: scripts have made such). */
		FNodePtr InnerCombiner(const FString& Ref, const FNode& Above) const
		{
			const FNodePtr N = Graph().Node(Ref);
			return N.IsValid() && N->bMaterial && N->IsA(TEXT("Combiner")) && !N->Path.Equals(Above.Path, ESearchCase::IgnoreCase) && !Active.Contains(N.Get()) ? N : nullptr;
		}

		/** Which of a Combiner's two materials is drawn first: another Combiner, else a constant colour, else Material1. True: Material2. */
		static bool IsSecondFirst(const FString& Ref1, const FString& Ref2, bool bInner1, bool bInner2)
		{
			const auto IsConstant = [](const FString& Ref) { return IsAnyOf(Ref, { TEXT("ConstantColor"), TEXT("FadeColor") }); };
			return !bInner1 && (bInner2 || (IsConstant(Ref2) && !IsConstant(Ref1)));
		}

		/** Register with Colour's colour and the alpha of From. */
		int32 WithAlpha(int32 Colour, int32 From, bool bInvert = false)
		{
			return !bInvert && AlphaOf(From) == AlphaOf(Colour) ? Colour : Emit(FProgram::EOp::Multiply, Colour, FProgram::RegOne, From, bInvert, FProgram::EAlpha::Mask);
		}

		/** bLit: directly on a surface, else inside another material. */
		int32 CombinerMaterial(const FNode& N, const FCoords& Coords, int32 Depth, bool bLit)
		{
			using EOp = FProgram::EOp;
			using EAlpha = FProgram::EAlpha;
			const FString Ref1 = PropRef(N, TEXT("Material1")), Ref2 = PropRef(N, TEXT("Material2")), RefMask = PropRef(N, TEXT("Mask"));
			const int32 Op = int32(Num(Prop(N, TEXT("CombineOperation")), 0));
			const int32 AlphaOp = FMath::Clamp(int32(Num(Prop(N, TEXT("AlphaOperation")), 0)), 0, 4);
			// (UE2 inverts the alpha of the texture, wherever this combiner uses it)
			const bool bInvert = !RefMask.IsEmpty() && Truthy(Prop(N, TEXT("InvertMask")));
			const bool bInvert1 = bInvert && RefMask.Equals(Ref1, ESearchCase::IgnoreCase), bInvert2 = bInvert && !bInvert1 && RefMask.Equals(Ref2, ESearchCase::IgnoreCase);
			const FNodePtr Inner1 = InnerCombiner(Ref1, N), Inner2 = InnerCombiner(Ref2, N);
			const bool bSecondFirst = IsSecondFirst(Ref1, Ref2, Inner1.IsValid(), Inner2.IsValid());
			const bool bUse2 = Op == 1 || (Op == 7 && (bInvert2 || bSecondFirst)), bUse1 = !bUse2 && (Op == 0 || Op == 7);
			int32 R1 = bUse2 ? INDEX_NONE : Evaluate(Ref1, Coords, Depth + 1, &N);
			int32 R2 = bUse1 ? INDEX_NONE : Evaluate(Ref2, Coords, Depth + 1, &N);
			if (R1 == INDEX_NONE && R2 == INDEX_NONE)
			{
				R1 = Evaluate(bUse2 ? Ref1 : Ref2, Coords, Depth + 1, &N);
				if (R1 == INDEX_NONE)
				{
					R1 = Evaluate(PropRef(N, TEXT("FallbackMaterial")), Coords, Depth + 1, &N);
				}
				if (R1 == INDEX_NONE)
				{
					return INDEX_NONE;
				}
			}
			const int32 Mask = RefMask.IsEmpty() ? INDEX_NONE : Evaluate(RefMask, Coords, Depth + 1, &N);
			auto Light = [this, bLit](int32 Reg) { return bLit ? Emit(EOp::Multiply, Reg, FProgram::RegLight) : Reg; };
			// of what is drawn first, if that is another Combiner, only its first
			auto LightFirst = [&](int32 Reg, const FNodePtr& Inner)
			{
				if (!bLit || !Inner.IsValid() || Depth > 24)
				{
					return Light(Reg);
				}
				Active.Add(Inner.Get());
				const int32 Lit = CombinerMaterial(*Inner, Coords, Depth + 1, true);
				Active.Remove(Inner.Get());
				return Lit != INDEX_NONE ? Lit : Light(Reg);
			};
			// the alpha, whatever the operation for the colour is
			auto Finished = [&](int32 Colour)
			{
				if (AlphaOp == 0 && Mask != INDEX_NONE)
				{
					return WithAlpha(Colour, Mask, bInvert);
				}
				const auto Of = [&](int32 Reg, const FString& Ref, bool bInverted)
				{
					const int32 A = Reg != INDEX_NONE ? Reg : Evaluate(Ref, Coords, Depth + 1, &N);
					return A == INDEX_NONE ? Colour : bInverted ? WithAlpha(FProgram::RegOne, A, true) : A;
				};
				const int32 A1 = AlphaOp == 4 ? INDEX_NONE : Of(R1, Ref1, bInvert1), A2 = AlphaOp == 0 || AlphaOp == 3 ? INDEX_NONE : Of(R2, Ref2, bInvert2);
				return WithAlpha(Colour, A1 == INDEX_NONE ? A2 : A2 == INDEX_NONE ? A1 : Emit(EOp::Multiply, A1, A2, FProgram::RegOne, false, AlphaOp == 1 ? EAlpha::Multiply : EAlpha::Add));
			};
			const bool bShader1 = IsAnyOf(Ref1, { TEXT("Shader") }), bShader2 = IsAnyOf(Ref2, { TEXT("Shader") });
			if ((Op == 2 || Op == 3) && bShader1 != bShader2)
			{
				(bShader1 ? R1 : R2) = INDEX_NONE;
			}
			if (R1 == INDEX_NONE || R2 == INDEX_NONE)
			{
				const int32 Only = R1 == INDEX_NONE ? R2 : R1;
				const bool bNotFirst = bUse2 ? !bSecondFirst && !bShader2 : bUse1 && bSecondFirst;
				return Finished(bNotFirst ? Only : LightFirst(Only, R1 == INDEX_NONE ? Inner2 : Inner1));
			}
			if (Op == 6)
			{
				if (Mask != INDEX_NONE && IsAnyOf(Ref2, { TEXT("Combiner"), TEXT("ConstantColor"), TEXT("FadeColor") }))
				{
					return Light(Finished(Emit(EOp::AddMasked, R1, WithAlpha(R2, Mask, bInvert))));
				}
				return Light(Finished(bInvert2 ? Emit(EOp::Add, R2, R1, R2, true) : Emit(EOp::AddMasked, R1, R2)));
			}
			const int32 L1 = bSecondFirst ? R1 : LightFirst(R1, Inner1), L2 = bSecondFirst ? LightFirst(R2, Inner2) : R2;
			switch (Op)
			{
			case 2:
				return Finished(Emit(Truthy(Prop(N, TEXT("Modulate4X"))) ? EOp::Multiply4X : Truthy(Prop(N, TEXT("Modulate2X"))) ? EOp::Multiply2X : EOp::Multiply, L1, L2));
			case 3:
				return Finished(Emit(EOp::Add, L1, L2));
			case 4:
				return Finished(Emit(EOp::Subtract, L1, L2));
			default:
				return Finished(Emit(EOp::Blend, L1, L2, Mask != INDEX_NONE ? Mask : R1, bInvert && Mask != INDEX_NONE));
			}
		}

		/** Another pass follows one that multiplies the picture behind: Reg becomes what has been added to that so far. */
		void SecondPass(int32& Reg)
		{
			using EBlend = FProgram::EBlend;
			if (P.Blend == EBlend::Modulate || P.Blend == EBlend::Darken || P.Blend == EBlend::Translucent)
			{
				P.Behind = int16(Reg);
				Reg = P.Blend == EBlend::Translucent ? Reg : int32(FProgram::RegZero);
				P.Blend = P.Blend == EBlend::Modulate ? EBlend::ModulatePlus : EBlend::DarkenPlus;
			}
			else if (P.Blend == EBlend::Additive)
			{
				P.Behind = FProgram::RegZero;
				P.Blend = EBlend::DarkenPlus;
			}
		}

		/** The next pass multiplies everything seen there with 2 x Factor: Reg becomes what has been added to the scene so far, Behind the scene's share. */
		void TwicePass(int32& Reg, int32 AlphaReg, int32 Factor)
		{
			using EOp = FProgram::EOp;
			using EBlend = FProgram::EBlend;
			int32 Share = Factor;
			switch (P.Blend)
			{
			case EBlend::Alpha:
				Reg = Emit(EOp::Mask, Reg, FProgram::RegZero, AlphaReg);
				Share = Emit(EOp::Mask, Factor, FProgram::RegZero, AlphaReg, true);
				break;
			case EBlend::AlphaModulate:
			case EBlend::AlphaPlus:
				Share = Emit(EOp::Mask, Factor, FProgram::RegZero, AlphaReg, true);
				break;
			case EBlend::Brighten:
				Reg = Emit(EOp::Mask, Reg, FProgram::RegZero, AlphaReg);
				break;
			case EBlend::Modulate:
			case EBlend::ModulatePlus:
				Share = Emit(EOp::Multiply2X, P.Blend == EBlend::Modulate ? Reg : int32(P.Behind), Factor);
				Reg = P.Blend == EBlend::Modulate ? int32(FProgram::RegZero) : Reg;
				break;
			case EBlend::Translucent:
			case EBlend::Darken:
			case EBlend::DarkenPlus:
				Share = Emit(EOp::Multiply, Emit(EOp::Subtract, P.Blend == EBlend::DarkenPlus ? int32(P.Behind) : Reg, FProgram::RegOne), Factor);
				Reg = P.Blend == EBlend::Darken ? int32(FProgram::RegZero) : Reg;
				break;
			default: // (Additive: all of it)
				break;
			}
			P.Behind = int16(Share);
			P.Limit = int16(Factor);
			P.Blend = EBlend::ModulatePlus;
		}

		void ShaderMaterial(const FNode& N, const FCoords& Coords, bool bHaveBlend, int32& Reg, int32& AlphaReg)
		{
			using EOp = FProgram::EOp;
			using EBlend = FProgram::EBlend;
			using EAlpha = FProgram::EAlpha;
			const int32 Output = int32(Num(Prop(N, TEXT("OutputBlending")), 0));
			const FString DiffuseRef = PropRef(N, TEXT("Diffuse")), OpacityRef = PropRef(N, TEXT("Opacity"));
			int32 Diffuse = IsSkin() ? INDEX_NONE : Evaluate(DiffuseRef, Coords, 1, &N);
			if (const int32 Map = Second ? SecondLayer() : INDEX_NONE; Map != INDEX_NONE && (IsSkin() || Diffuse != INDEX_NONE))
			{
				Diffuse = IsSkin() ? Map : Emit(EOp::Multiply2X, Diffuse, Map);
			}
			const int32 Glow = Evaluate(PropRef(N, TEXT("SelfIllumination")), Coords, 1, &N);
			PassBefore = DiffuseRef;
			int32 Specular = Drop >= 2 ? INDEX_NONE : Evaluate(PropRef(N, TEXT("Specular")), Coords, 1, &N);
			const int32 Opacity = Evaluate(OpacityRef, Coords, 1, &N);
			if (Diffuse == INDEX_NONE && Glow == INDEX_NONE && Specular == INDEX_NONE)
			{
				Diffuse = Evaluate(PropRef(N, TEXT("FallbackMaterial")), Coords, 1, &N);
				if (Diffuse == INDEX_NONE)
				{
					return;
				}
			}
			if (!bHaveBlend)
			{
				static const EBlend Modes[] = { EBlend::Opaque, EBlend::Masked, EBlend::Modulate, EBlend::Additive, EBlend::Invisible, EBlend::Translucent, EBlend::Darken };
				P.Blend = Output >= 0 && Output < UE_ARRAY_COUNT(Modes) ? Modes[Output] : EBlend::Opaque;
				if (P.Blend == EBlend::Opaque && Opacity != INDEX_NONE)
				{
					P.Blend = EBlend::Alpha;
				}
				P.MaskRef = P.Blend == EBlend::Masked ? 0.5f : 0.f;
				P.bWritesDepth = P.Blend == EBlend::Opaque || P.Blend == EBlend::Masked;
			}
			AlphaReg = Opacity != INDEX_NONE ? Opacity : Diffuse != INDEX_NONE ? Diffuse : Glow;

			const FString GlowMaskRef = PropRef(N, TEXT("SelfIlluminationMask"));
			const int32 GlowMask = Glow == INDEX_NONE || GlowMaskRef.IsEmpty() ? INDEX_NONE : Evaluate(GlowMaskRef, Coords, 1, &N);
			// the lit texture with the light's alpha
			int32 Lit = INDEX_NONE;
			if (Glow != INDEX_NONE && GlowMask == INDEX_NONE)
			{
				Reg = Glow;
			}
			else
			{
				if (Diffuse != INDEX_NONE)
				{
					const bool bAlpha = IsSkin() || (!DiffuseRef.IsEmpty() && !IsCombiner(DiffuseRef));
					Reg = Emit(EOp::Multiply, Diffuse, FProgram::RegLight, FProgram::RegOne, false, bAlpha ? EAlpha::Multiply : EAlpha::A);
					Lit = bAlpha ? Reg : INDEX_NONE;
					if (bAlpha && (Opacity == INDEX_NONE || (!IsSkin() && OpacityRef.Equals(DiffuseRef, ESearchCase::IgnoreCase))))
					{
						AlphaReg = Reg;
					}
				}
				else
				{
					FProgram::FConstant Grey; // no diffuse: middle grey
					Grey.Value = Glow != INDEX_NONE ? FVector4f(0.5f, 0.5f, 0.5f, 1.f) : FVector4f(0.f, 0.f, 0.f, 1.f);
					Reg = Emit(EOp::Multiply, Constant(Grey), FProgram::RegLight);
				}
				if (Glow != INDEX_NONE && Opacity == INDEX_NONE)
				{
					Reg = Emit(EOp::Blend, Reg, Glow, GlowMask);
				}
				else if (Glow != INDEX_NONE)
				{
					const int32 Share = Emit(EOp::Multiply, GlowMask, Opacity, FProgram::RegOne, false, EAlpha::Multiply);
					if (P.Blend == EBlend::Brighten)
					{
						Reg = Emit(EOp::Blend, Emit(EOp::Mask, Reg, FProgram::RegZero, AlphaReg), Glow, Share);
						AlphaReg = Share;
						P.Blend = EBlend::AlphaPlus;
					}
					else if (P.Blend == EBlend::Alpha || P.Blend == EBlend::AlphaModulate)
					{
						// what is left of the picture behind: (1 - alpha of the first pass) x (1 - that of the second)
						const int32 First = P.Blend == EBlend::AlphaModulate ? Reg : Emit(EOp::Mask, Reg, FProgram::RegZero, AlphaReg);
						const int32 Rest = Emit(EOp::Multiply, FProgram::RegOne, FProgram::RegOne, AlphaReg, true, EAlpha::Mask);
						const int32 Pass2 = Emit(EOp::Multiply, Share, Rest, FProgram::RegOne, false, EAlpha::Multiply);
						Reg = Emit(EOp::Blend, First, Glow, Share);
						AlphaReg = Emit(EOp::Multiply, AlphaReg, Pass2, FProgram::RegOne, false, EAlpha::Add);
						P.Blend = P.Blend == EBlend::Alpha ? EBlend::AlphaPlus : P.Blend;
					}
					else
					{
						SecondPass(Reg);
						if (P.Blend == EBlend::ModulatePlus || P.Blend == EBlend::DarkenPlus)
						{
							P.Behind = int16(P.Blend == EBlend::ModulatePlus ? Emit(EOp::Mask, P.Behind, FProgram::RegZero, Share, true)
								: Emit(EOp::Blend, P.Behind, FProgram::RegOne, Share));
						}
						Reg = Emit(EOp::Blend, Reg, Glow, Share);
					}
				}
			}
			if (Opacity == INDEX_NONE && (Diffuse != INDEX_NONE || Glow != INDEX_NONE))
			{
				Reg = ShaderDetail(N, Coords, Reg);
			}
			const FString SpecularMaskRef = PropRef(N, TEXT("SpecularityMask"));
			int32 SpecularMask = PropRef(N, TEXT("Specular")).IsEmpty() || SpecularMaskRef.IsEmpty() ? INDEX_NONE : Evaluate(SpecularMaskRef, Coords, 1, &N);
			if (SpecularMask != INDEX_NONE && Opacity == INDEX_NONE && GlowMask == INDEX_NONE && !IsSkin() && SpecularMaskRef.Equals(DiffuseRef, ESearchCase::IgnoreCase))
			{
				SpecularMask = Glow != INDEX_NONE ? Glow : Lit != INDEX_NONE ? Lit : SpecularMask;
			}
			if (Specular != INDEX_NONE)
			{
				// with an opacity layer it is a pass of its own, on top of the picture
				const bool bTwice = Truthy(Prop(N, TEXT("ModulateSpecular2X")));
				if (Opacity != INDEX_NONE && bTwice && P.Blend != EBlend::Opaque && P.Blend != EBlend::Masked && P.Blend != EBlend::Invisible)
				{
					TwicePass(Reg, AlphaReg, Specular);
				}
				else if (Opacity != INDEX_NONE && (P.Blend == EBlend::Alpha || P.Blend == EBlend::Brighten))
				{
					Reg = Emit(EOp::Mask, Reg, FProgram::RegZero, AlphaReg);
					P.Blend = P.Blend == EBlend::Alpha ? EBlend::AlphaPlus : EBlend::Additive;
				}
				else if (Opacity != INDEX_NONE && P.Blend != EBlend::Additive)
				{
					SecondPass(Reg);
				}
				Reg = bTwice ? Emit(EOp::Multiply2X, Reg, Specular)
					: Emit(EOp::Add, Reg, Specular, SpecularMask == INDEX_NONE ? int32(FProgram::RegOne) : SpecularMask);
			}
			if (bHaveBlend && Opacity == INDEX_NONE && !FNodeInput::Replaces(N.Path, TEXT("Diffuse")))
			{
				// a FinalBlend gets the alpha of the last layer that has one (around an overlay that of the skin)
				AlphaReg = SpecularMask != INDEX_NONE ? SpecularMask : GlowMask != INDEX_NONE ? GlowMask : Glow != INDEX_NONE ? Glow : AlphaReg;
			}
		}

		/** Recognises what the plain masters do. */
		void Simplify()
		{
			using EOp = FProgram::EOp;
			// (their alpha is that of the texture x that of the light, like the first operation's)
			if (P.Blend == FProgram::EBlend::ModulatePlus || P.Blend == FProgram::EBlend::DarkenPlus)
			{
				return;
			}
			if (P.Layers.Num() != 1 || P.CubeFaces.Num() > 0 || P.Constants.Num() > 0 || (P.Alpha > 0 && P.Alpha != FProgram::RegOne && P.Alpha != P.Color && P.Alpha != FProgram::RegResult))
			{
				return;
			}
			const auto Is = [this](int32 i, EOp Op, int32 A, int32 B, int32 M)
			{
				const FProgram::FOp& O = P.Ops[i];
				return O.Op == Op && O.A == A && O.B == B && (M == INDEX_NONE || O.Mask == M) && !O.bInvertMask && (O.Alpha == FProgram::EAlpha::A || (i == 0 && O.Alpha == FProgram::EAlpha::Multiply));
			};
			// (they multiply with the detail texture last)
			int32 Count = P.Ops.Num(), Colour = P.Color;
			if (Count > 0 && Colour == FProgram::RegResult + Count - 1 && P.Ops[Count - 1].Op == EOp::Multiply2X && P.Ops[Count - 1].B == FProgram::RegDetail)
			{
				Colour = P.Ops[--Count].A;
			}
			if (Colour == 0 && Count == 0)
			{
				P.bPlain = P.bUnlit = true;
			}
			else if (Colour == FProgram::RegResult && Count == 1 && Is(0, EOp::Multiply, 0, FProgram::RegLight, INDEX_NONE))
			{
				P.bPlain = true;
			}
			else if (Colour == FProgram::RegResult + 1 && Count == 2 && Is(0, EOp::Multiply, 0, FProgram::RegLight, INDEX_NONE) && Is(1, EOp::Blend, FProgram::RegResult, 0, 0))
			{
				P.bPlain = P.bGlowAlpha = true;
			}
		}
	};
}

FArenaMaterialProgram::FSides FArenaMaterialProgram::GetSides(const FString& ObjectPath)
{
	return ArenaMaterialProgramLocal::FCompiler::SidesOf(ObjectPath);
}

bool FArenaMaterialProgram::AsksForSecondUV(const FString& ObjectPath, int32 Depth)
{
	using namespace ArenaMaterialProgramLocal;
	const FNodePtr N = ObjectPath.IsEmpty() || Depth > 16 ? nullptr : Graph().Node(ObjectPath);
	if (!N.IsValid() || !N->bMaterial)
	{
		return false;
	}
	if (N->IsA(TEXT("TexModifier")) && FCompiler::HasOwnSet(*N))
	{
		return true;
	}
	for (const TCHAR* Input : { TEXT("Material"), TEXT("Material1"), TEXT("Material2"), TEXT("Diffuse"), TEXT("Opacity"), TEXT("Specular"), TEXT("SpecularityMask"), TEXT("SelfIllumination"), TEXT("SelfIlluminationMask") })
	{
		if (AsksForSecondUV(PropRef(*N, Input), Depth + 1))
		{
			return true;
		}
	}
	return false;
}

FArenaMaterialProgram FArenaMaterialProgram::Compile(const FString& ObjectPath, const FString& Base, const double* BaseUV, ESource Source, const FSecond* Second, bool bLightMapped, bool bParticle)
{
	FArenaMaterialProgram Out;
	for (int32 Drop = 0; Drop < 3 && !Out.bValid; ++Drop)
	{
		ArenaMaterialProgramLocal::FCompiler Compiler(Out, Base, BaseUV, Source, Second, bLightMapped, bParticle, Drop);
		Compiler.Run(ObjectPath);
		Out.Dropped = Drop;
	}
	return Out;
}

const TCHAR* FArenaMaterialProgram::MasterName() const
{
	switch (Blend)
	{
	case EBlend::Masked:
	case EBlend::Invisible:
		return TEXT("Masked");
	case EBlend::Alpha:
	case EBlend::AlphaModulate:
	case EBlend::AlphaPlus:
		return TEXT("Translucent");
	case EBlend::Translucent:
	case EBlend::Additive:
	case EBlend::Brighten:
	case EBlend::ModulatePlus:
	case EBlend::DarkenPlus:
		return TEXT("Additive");
	case EBlend::Modulate:
	case EBlend::Darken:
		return TEXT("Modulate");
	default:
		return TEXT("Opaque");
	}
}

void FArenaMaterialProgram::AppendTextures(TArray<FString>& Out) const
{
	for (const FLayer& L : Layers)
	{
		if (!L.Texture.IsEmpty())
		{
			Out.AddUnique(L.Texture);
		}
	}
	if (!Detail.Texture.IsEmpty())
	{
		Out.AddUnique(Detail.Texture);
	}
}

void FArenaMaterialProgram::ApplyDetail(UMaterialInstanceDynamic& Material) const
{
	if (UTexture2D* Tex = Detail.Texture.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadTextureByObjectPath(Detail.Texture, true))
	{
		ArenaRuntimeContent::SetMaterialTexture(Material, TEXT("Detail"), Tex);
		Material.SetVectorParameterValue(TEXT("DetailScale"), FLinearColor(float(Detail.Scale), float(Detail.Scale), float(Detail.At), 0.f));
	}
}

FName FArenaMaterialProgram::ConstantName(int32 Index)
{
	return FName(*FString::Printf(TEXT("Const%d"), Index));
}

void FArenaMaterialProgram::Apply(UMaterialInstanceDynamic& Material, FArenaMaterialAnim& Anim) const
{
	FLinearColor Sources(0.f, 0.f, 0.f, 0.f);
	for (int32 i = 1; i < Layers.Num(); ++i)
	{
		const FLayer& L = Layers[i];
		if (UTexture2D* Tex = ArenaRuntimeContent::LoadTextureByObjectPath(L.Texture, true))
		{
			ArenaRuntimeContent::SetMaterialTexture(Material, FName(*FString::Printf(TEXT("Layer%d"), i)), Tex);
		}
		Sources.Component(i - 1) = float(L.Source);
		Material.SetVectorParameterValue(FName(*FString::Printf(TEXT("UVTransform%d"), i)), FLinearColor(float(L.UV[0]), float(L.UV[1]), float(L.UV[2]), float(L.UV[3])));
		Material.SetVectorParameterValue(FName(*FString::Printf(TEXT("UVOffsetPan%d"), i)), FLinearColor(float(L.UV[4]), float(L.UV[5]), float(L.UV[6]), float(L.UV[7])));
		if (L.bMoves)
		{
			Anim.Layers.Add({ i, L.Steps });
		}
	}
	Material.SetVectorParameterValue(TEXT("LayerSource"), Sources);
	if (CubeFaces.Num() == 6)
	{
		if (UTextureCube* Cube = ArenaRuntimePrivate::LoadCube(CubeFaces))
		{
			ArenaRuntimeContent::SetMaterialTexture(Material, TEXT("Cube"), Cube);
		}
		Material.SetScalarParameterValue(TEXT("CubeCamera"), float(CubeSpace));
		if (CubeSteps.Num() > 0)
		{
			ArenaMaterialAnim::TurnCube(Material, CubeSteps, 0.0);
			if (CubeSteps.ContainsByPredicate([](const FArenaMaterialAnim::FStep& Step) { return Step.Type != FArenaMaterialAnim::FStep::EType::Fixed; }))
			{
				Anim.Cube = CubeSteps;
			}
		}
	}
	for (int32 i = 0; i < Constants.Num(); ++i)
	{
		const FConstant& K = Constants[i];
		Material.SetVectorParameterValue(ConstantName(i), FLinearColor(K.Value.X, K.Value.Y, K.Value.Z, K.Value.W));
		if (K.Period > 0.0)
		{
			Anim.Fades.Add({ i, K.Value, K.Value2, K.Period, K.Phase, K.bSine });
		}
	}
	for (int32 i = 0; i < Ops.Num(); ++i)
	{
		const FOp& O = Ops[i];
		const float Mask = float(O.Mask + 1);
		Material.SetVectorParameterValue(FName(*FString::Printf(TEXT("Op%d"), i)),
			FLinearColor(float(int32(O.Op) + 16 * int32(O.Alpha)), float(O.A), float(O.B), O.bInvertMask ? -Mask : Mask));
	}
	Material.SetVectorParameterValue(TEXT("Output"), FLinearColor(float(Color), float(Alpha), float(Behind), Limit == RegZero ? 0.f : float(Limit + 1)));
}

FString FArenaMaterialProgram::Describe() const
{
	static const TCHAR* const OpNames[] = { TEXT("-"), TEXT("mul"), TEXT("mul2"), TEXT("mul4"), TEXT("add"), TEXT("sub"), TEXT("lerp"), TEXT("addmask"), TEXT("mask"), TEXT("colour") };
	static const TCHAR* const BlendNames[] = { TEXT("opaque"), TEXT("masked"), TEXT("alpha"), TEXT("alphamodulate"), TEXT("alphaplus"), TEXT("translucent"), TEXT("additive"), TEXT("brighten"), TEXT("modulate"), TEXT("darken"), TEXT("modulateplus"), TEXT("darkenplus"), TEXT("invisible") };
	static const TCHAR* const Sources[] = { TEXT(""), TEXT(":cam"), TEXT(":corner"), TEXT(":uv1"), TEXT(":proj") };
	auto Reg = [](int32 R) { return R < 5 ? FString::Printf(TEXT("t%d"), R) : R == RegCube ? FString(TEXT("cube")) : R < RegLight ? FString::Printf(TEXT("k%d"), R - RegConst)
		: R == RegLight ? FString(TEXT("L")) : R == RegOne ? FString(TEXT("1")) : R == RegZero ? FString(TEXT("0")) : R == RegDetail ? FString(TEXT("D")) : FString::Printf(TEXT("r%d"), R - RegResult); };
	if (!bValid)
	{
		return TEXT("invalid");
	}
	FString Out = FString::Printf(TEXT("%s%s%s%s"), BlendNames[int32(Blend)], bTwoSided ? TEXT(" 2s") : TEXT(""), bPlain ? bUnlit ? TEXT(" plain-unlit") : bGlowAlpha ? TEXT(" plain-glowalpha") : TEXT(" plain") : TEXT(""),
		MaskRef > 0.f ? *FString::Printf(TEXT(" ref%.2f"), MaskRef) : TEXT(""));
	if (Dropped > 0)
	{
		Out += FString::Printf(TEXT(" dropped%d"), Dropped);
	}
	for (int32 i = 0; i < Layers.Num(); ++i)
	{
		Out += FString::Printf(TEXT(" t%d=%s%s%s"), i, Layers[i].Texture.IsEmpty() ? TEXT("-") : *Layers[i].Texture, Sources[int32(i == 0 ? BaseSource : Layers[i].Source)], Layers[i].bMoves ? TEXT("~") : TEXT(""));
	}
	if (CubeFaces.Num() > 0)
	{
		Out += FString::Printf(TEXT(" cube=%s%s"), *CubeFaces[0], CubeSpace == ECube::Camera ? TEXT(":cam") : CubeSpace == ECube::World ? TEXT(":world") : TEXT(":uv"));
	}
	if (!Detail.Texture.IsEmpty())
	{
		static const TCHAR* const At[] = { TEXT(""), TEXT(":follows"), TEXT(":uv1"), TEXT(":corner") };
		Out += FString::Printf(TEXT(" D=%s*%g%s"), *Detail.Texture, Detail.Scale, At[int32(Detail.At)]);
	}
	for (int32 i = 0; i < Constants.Num(); ++i)
	{
		Out += FString::Printf(TEXT(" k%d=(%.2f,%.2f,%.2f,%.2f)%s"), i, Constants[i].Value.X, Constants[i].Value.Y, Constants[i].Value.Z, Constants[i].Value.W, Constants[i].Period > 0.0 ? TEXT("~") : TEXT(""));
	}
	for (int32 i = 0; i < Ops.Num(); ++i)
	{
		const FOp& O = Ops[i];
		Out += FString::Printf(TEXT(" | r%d=%s(%s,%s;%s%s)"), i, OpNames[int32(O.Op)], *Reg(O.A), *Reg(O.B), O.bInvertMask ? TEXT("!") : TEXT(""), *Reg(O.Mask));
	}
	return Out + FString::Printf(TEXT(" -> %s a=%s%s"), *Reg(Color), *Reg(Alpha), Behind == RegZero ? TEXT("") : *(TEXT(" behind=") + Reg(Behind)));
}
