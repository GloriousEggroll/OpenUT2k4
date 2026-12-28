#pragma once

#include "CoreMinimal.h"
#include "ArenaMaterialAnim.h"
#include "ArenaRuntimeContent.h"

/**
 * A UE2 material as UT2004 calculates it. UE2 materials are graphs: a Shader has a diffuse, opacity, specular, self
 * illumination and detail material, a Combiner works on two materials and a mask, modifiers change coordinates, colour and
 * blending. Compile() turns such a graph into a few operations on up to five textures, a cube map and a detail texture, which
 * the "Layers" masters execute per pixel (Tools/GenerateContent.py, ue2_program); a material that is just one texture needs none and
 * uses the plain masters.
 *
 * The rules (what is lit, which alpha masks what, how each blend mode treats the picture behind) were measured in UT2004
 * with test materials, see the comments in ArenaMaterialProgram.cpp.
 */
struct FArenaMaterialProgram
{
	enum class EBlend : uint8
	{
		Opaque,
		/** Cut out where alpha <= MaskRef. */
		Masked,
		/** Colour * alpha + scene * (1 - alpha). */
		Alpha,
		/** FB_AlphaModulate: colour + scene * (1 - alpha). */
		AlphaModulate,
		/** An alpha blended Shader with a specular layer: the colour already contains colour * alpha + specular. */
		AlphaPlus,
		/** FB_Translucent, OB_Brighten: colour + scene * (1 - colour). */
		Translucent,
		/** OB_Translucent: colour + scene. */
		Additive,
		/** FB_Brighten: colour * alpha + scene. */
		Brighten,
		/** 2 * colour * scene. */
		Modulate,
		/** scene * (1 - colour). */
		Darken,
		/** A Shader with Opacity that modulates, and what its further passes put on top: 2 * Behind * scene + colour. */
		ModulatePlus,
		/** The same for all others: (1 - Behind) * scene + colour. */
		DarkenPlus,
		Invisible
	};

	/** Where a layer's texture coordinates come from ("LayerSource"). */
	enum class ESource : uint8
	{
		UV0,
		CameraReflection,
		/** World space TexEnvMap of a flat texture: UT2004 shows one corner of it. */
		Corner,
		UV1,
		/** CameraReflection with TexCoordProjected. */
		Projected
	};

	/** Registers of ue2_program. */
	enum : int16
	{
		RegCube = 5,
		RegConst = 6,
		RegLight = 8,
		RegOne = 9,
		RegResult = 10,
		RegZero = 18,
		RegDetail = 19
	};
	static constexpr int32 MaxLayers = 5;
	static constexpr int32 MaxConstants = 2;
	static constexpr int32 MaxOps = 8;

	/** Colour: Multiply2X, but Multiply on unlit surfaces. */
	enum class EOp : uint8 { None, Multiply, Multiply2X, Multiply4X, Add, Subtract, Blend, AddMasked, Mask, Colour };
	/** Alpha of a result: of A, of B, of the mask, product, sum. */
	enum class EAlpha : uint8 { A, B, Mask, Multiply, Add };

	struct FLayer
	{
		FString Texture;
		ESource Source = ESource::UV0;
		/** (u, v) -> (u a + v c + e, u b + v d + f), pan u, pan v. */
		double UV[8] = { 1, 0, 0, 1, 0, 0, 0, 0 };
		/** For FArenaMaterialAnim, when bMoves. */
		TArray<FArenaMaterialAnim::FStep> Steps;
		bool bMoves = false;

		bool IsReflection() const { return Source == ESource::CameraReflection || Source == ESource::Projected; }
	};
	struct FOp
	{
		EOp Op = EOp::None;
		EAlpha Alpha = EAlpha::A;
		int16 A = RegZero, B = RegZero, Mask = RegOne;
		bool bInvertMask = false;
	};
	struct FConstant
	{
		/** Gamma values. */
		FVector4f Value = FVector4f(1.f, 1.f, 1.f, 1.f);
		/** FadeColor: fades to Value2 and back. */
		FVector4f Value2 = FVector4f(1.f, 1.f, 1.f, 1.f);
		double Period = 0.0, Phase = 0.0;
		bool bSine = false;
		/** The ConstantColor it is ("Pkg.Group.Name"), for who changes it (ArenaRuntimeContent::SetConstantColor). */
		FString Source;
		/** The colour of the mesh particle instead (Compile with bParticle): white here, whoever moves the particle sets it. */
		bool bParticle = false;
	};

	/** Coordinates of a detail texture ("DetailScale"): UV 0 of the mesh, those of the base texture as it is shown, UV 1, a corner. */
	enum class EDetailUV : uint8 { Mesh, Follows, Second, Corner };
	/** A texture's Detail (or a Shader's, when it is a plain texture): 2 x colour x detail, on a sampler of its own. */
	struct FDetail
	{
		FString Texture;
		/** Repeats over the coordinates. */
		double Scale = 0.0;
		EDetailUV At = EDetailUV::Mesh;
	};

	/** The second texture of an actor (UE2 UV2Texture, UV2Mode), which its mesh shows with the second UV set. */
	struct FSecond
	{
		/** Macro and light map: 2 x the diffuse texture x the second one. Skin: the second one instead of the diffuse texture. */
		enum class EMode : uint8 { Macro, LightMap, Skin };
		FString Material;
		EMode Mode = EMode::Macro;
		/** False: the mesh has no second UV set, all of it shows the corner of the texture. */
		bool bHasUVs = true;

		ESource Source() const { return bHasUVs ? ESource::UV1 : ESource::Corner; }
	};

	/** False: the graph has nothing to draw (or too much); use the resolved base texture. */
	bool bValid = false;
	/** Nothing but Layers[0] and light: the plain masters show it, unlit with bUnlit, unlit where its alpha is set with bGlowAlpha. */
	bool bPlain = false;
	bool bUnlit = false;
	bool bGlowAlpha = false;
	/** A MaterialSequence inside a Shader or with a lightmap: its next item is lit while it fades in, on a bare mesh it is not. */
	bool bSequenceLit = false;

	/** [0] is the texture the masters call "Base": the one the resolver picked, unused (Texture empty) when it is not part of the program. */
	TArray<FLayer> Layers;
	/** Coordinates of layer 0 ("BaseUV"). */
	ESource BaseSource = ESource::UV0;
	TArray<FString> CubeFaces;
	/** Where the cube map is looked up: the reflected view direction, or the texture coordinates as they are (u, v, 0). */
	enum class ECube : uint8 { World, Camera, Coordinates };
	ECube CubeSpace = ECube::World;
	/** What the modifiers around it do to that direction ("CubeTurn<Row>"). */
	TArray<FArenaMaterialAnim::FStep> CubeSteps;
	FDetail Detail;
	TArray<FConstant> Constants;
	TArray<FOp> Ops;
	int16 Color = RegZero;
	int16 Alpha = RegOne;
	/** What the scene behind is multiplied with, for ModulatePlus and DarkenPlus. */
	int16 Behind = RegZero;
	/** ModulatePlus: scene and colour together end at 2 * Limit, because what they are the product of ends at 1 (RegZero: at 1). */
	int16 Limit = RegZero;

	EBlend Blend = EBlend::Opaque;
	bool bTwoSided = false;
	/**
	 * UE2 writes the depth of a surface even if it is see-through, but not that of a Shader that blends, nor below a FinalBlend
	 * without ZWrite (UArenaDrawOrder).
	 */
	bool bWritesDepth = true;
	float MaskRef = 0.5f;
	/** Layers of the original left out because the masters are full. */
	int32 Dropped = 0;

	/**
	 * Compiles a material or texture ("Pkg.Group.Name"). Base, BaseUV: the resolver's texture for it, and its transform (null:
	 * none), which becomes layer 0. Source: the coordinates of everything in it. Second: the actor's second texture, with the
	 * material of the mesh as ObjectPath; as a skin it is the Base (only a Shader keeps its other layers with one, any other
	 * material is replaced by the second texture: compile that with its Source instead). bLightMapped: for a BSP surface, where
	 * the light comes last. bParticle: for a mesh particle. Thread-safe.
	 */
	static FArenaMaterialProgram Compile(const FString& ObjectPath, const FString& Base, const double* BaseUV, ESource Source = ESource::UV0, const FSecond* Second = nullptr,
		bool bLightMapped = false, bool bParticle = false);

	struct FSides
	{
		/** UE2 draws the back of a surface with this material, too. */
		bool bBoth = false;
		/** A FinalBlend says so: a mesh particle with a colour is two-sided with any other material. */
		bool bFinalBlend = false;
	};
	/** Which sides of a surface show this material (see ArenaMaterialProgram.cpp, Two sides). */
	static FSides GetSides(const FString& ObjectPath);

	/** One of its textures asks for the mesh's second UV set: on a movable actor they all get it then (Source of Compile). */
	static bool AsksForSecondUV(const FString& ObjectPath, int32 Depth = 0);

	/** Master suffix-free name: "Opaque", "Masked", "Translucent", "Additive", "Modulate". */
	const TCHAR* MasterName() const;
	/** Textures it samples. */
	void AppendTextures(TArray<FString>& Out) const;
	/** Sets its parameters on an instance of a "Layers" master, and Anim's tracks for what moves. */
	void Apply(class UMaterialInstanceDynamic& Material, FArenaMaterialAnim& Anim) const;
	/** The name of constant Index as a parameter of the masters. */
	static FName ConstantName(int32 Index);
	/** Sets its detail texture, on any master. */
	void ApplyDetail(class UMaterialInstanceDynamic& Material) const;
	/** For logs and the survey command. */
	FString Describe() const;
};
