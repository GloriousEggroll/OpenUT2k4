#pragma once

#include "CoreMinimal.h"
#include "UObject/StrongObjectPtr.h"

class UMaterialInstanceDynamic;
class UTexture2D;

/**
 * UE2 materials that change over time: TexOscillator, TexRotator and MaterialSequence. The masters only pan by themselves
 * (TexPanner); for anything else this sets the texture transform and the textures of the material's dynamic instances
 * every frame.
 */
struct FArenaMaterialAnim
{
	/**
	 * One TexModifier. UE2 multiplies 3 x 3 matrices (measured): the coordinates (u, v, w), where w is 1 at first, become
	 * (u a + v c + w e, u b + v d + w f, u p + v q + w r). Only a TexRotator that also pitches or rolls has a third column other than
	 * (0, 0, 1), which stretches the offsets and pans of what is below it.
	 */
	struct FStep
	{
		enum class EType : uint8
		{
			Fixed,
			/** TexPanner: (Rate) per second, modulo PanLimit. */
			Pan,
			/** TexRotator, TR_ConstantlyRotating: Rate turns per second about Offset; yaw, pitch and roll. */
			Rotate,
			/** TexRotator, TR_OscillatingRotation: Angle + Amplitude * sin(Rate * time + Phase), all in turns; yaw, pitch and roll. */
			Swing,
			/** TexOscillator: Mode per axis. */
			Oscillate
		};
		EType Type = EType::Fixed;
		/** a, b, c, d, e, f, p, q, r. */
		double Matrix[9] = { 1, 0, 0, 1, 0, 0, 0, 0, 1 };
		/** UE2 ETexOscillationType: 0 pan, 1 stretch, 2 stretch repeat, 3 jitter. */
		int32 Mode[2] = { 0, 0 };
		double Rate[3] = { 0, 0, 0 };
		double Amplitude[3] = { 0, 0, 0 };
		double Phase[3] = { 0, 0, 0 };
		double Offset[2] = { 0, 0 };
		double Angle[3] = { 0, 0, 0 };

		void Evaluate(double Time, double Out[9]) const;
		/** The matrix of a TexRotator with these turns (yaw, pitch, roll) about Offset. */
		void Turn(const double Turns[3], double Out[9]) const;
		bool IsTilted() const { return Matrix[6] != 0.0 || Matrix[7] != 0.0 || Matrix[8] != 1.0; }
		static constexpr double PanLimit = 8.0;
		/** More than a fixed matrix and a speed. */
		bool Moves() const { return (Type != EType::Fixed && Type != EType::Pan) || IsTilted(); }
	};

	/** MaterialSequence item: shown for Time seconds, or faded in from the item before it. */
	struct FItem
	{
		TStrongObjectPtr<UTexture2D> Texture;
		double Time = 0;
		bool bFade = false;
	};

	/** The coordinates of one of the further textures of a "Layers" master ("UVTransform<Layer>"). */
	struct FLayer
	{
		int32 Layer = 1;
		TArray<FStep> Steps;
	};

	/** FadeColor: "Const<Index>" goes from A to B and back, see Apply(). Period > 0. */
	struct FFade
	{
		int32 Index = 0;
		FVector4f A = FVector4f(1.f, 1.f, 1.f, 1.f), B = FVector4f(1.f, 1.f, 1.f, 1.f);
		double Period = 1, Phase = 0;
		bool bSine = false;

		/** How much of B is seen at a time. */
		float GetAlpha(double Time) const;
	};

	/** Outermost modifier (the first applied to the coordinates) first. Empty: the transform does not move. */
	TArray<FStep> Steps;
	TArray<FLayer> Layers;
	/** The cube map's ("CubeTurn<Row>"). */
	TArray<FStep> Cube;
	TArray<FFade> Fades;
	TArray<FItem> Items;
	bool bLoop = true;

	bool IsEmpty() const { return Steps.Num() == 0 && Layers.Num() == 0 && Cube.Num() == 0 && Fades.Num() == 0 && Items.Num() == 0; }
};

namespace ArenaMaterialAnim
{
	/** What the steps do together at a time, see FStep. */
	void Compose(const TArray<FArenaMaterialAnim::FStep>& Steps, double Time, double Out[9]);
	/**
	 * False: one matrix and one speed ("UVTransform" and "UVOffsetPan") say it all, for a texture which ends at its edges or not
	 * (bClampU, bClampV). bReflection: the coordinates are one, which a shift is multiplied into.
	 */
	bool NeedsSteps(const TArray<FArenaMaterialAnim::FStep>& Steps, bool bClampU, bool bClampV, bool bReflection = false);
	/** Sets "CubeTurn<Row>" to what they do together at a time. */
	void TurnCube(UMaterialInstanceDynamic& Material, const TArray<FArenaMaterialAnim::FStep>& Steps, double Time);
	/** Animates the instance for as long as it lives. */
	void Register(UMaterialInstanceDynamic* Material, const TSharedRef<const FArenaMaterialAnim>& Anim);
	/** The items of a MaterialSequence begin anew: it is seen for the first time. */
	void Restart(const UMaterialInstanceDynamic* Material);
	/** Null for a material that does not move. */
	TSharedPtr<const FArenaMaterialAnim> Find(const UMaterialInstanceDynamic* Material);
	/** Number of animated instances. */
	int32 Num();
}
