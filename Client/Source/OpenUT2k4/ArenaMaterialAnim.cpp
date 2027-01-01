#include "ArenaMaterialAnim.h"
#include "ArenaRuntimeContent.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"

void FArenaMaterialAnim::FStep::Turn(const double Turns[3], double Out[9]) const
{
	double SY, CY, SP, CP, SR, CR;
	FMath::SinCos(&SY, &CY, 2.0 * UE_DOUBLE_PI * Turns[0]);
	FMath::SinCos(&SP, &CP, 2.0 * UE_DOUBLE_PI * Turns[1]);
	FMath::SinCos(&SR, &CR, 2.0 * UE_DOUBLE_PI * Turns[2]);
	// (the rotation of a rotator between a move of Offset to the corner and one back)
	double Rows[3][3] = { { CP * CY, CP * SY, SP }, { SR * SP * CY - CR * SY, SR * SP * SY + CR * CY, -SR * CP }, { -(CR * SP * CY + SR * SY), CY * SR - CR * SP * SY, CR * CP } };
	for (int32 i = 0; i < 3; ++i)
	{
		Rows[2][i] -= Offset[0] * Rows[0][i] + Offset[1] * Rows[1][i];
	}
	for (int32 Row = 0; Row < 3; ++Row)
	{
		Out[Row * 2] = Rows[Row][0] + Rows[Row][2] * Offset[0];
		Out[Row * 2 + 1] = Rows[Row][1] + Rows[Row][2] * Offset[1];
		Out[6 + Row] = Rows[Row][2];
	}
}

void FArenaMaterialAnim::FStep::Evaluate(double Time, double Out[9]) const
{
	FMemory::Memcpy(Out, Matrix, sizeof(Matrix));
	switch (Type)
	{
	case EType::Pan:
		// (each axis starts again after 8, with its sign: seen where a TexScaler below makes something else than whole repeats
		// of them, and a texture that ends at its edges comes by once in that time)
		Out[4] = FMath::Fmod(Rate[0] * Time, PanLimit);
		Out[5] = FMath::Fmod(Rate[1] * Time, PanLimit);
		break;
	case EType::Rotate:
	case EType::Swing:
	{
		double Turns[3];
		for (int32 i = 0; i < 3; ++i)
		{
			Turns[i] = Type == EType::Rotate ? FMath::Frac(Rate[i] * Time) : Angle[i] + Amplitude[i] * FMath::Sin(2.0 * UE_DOUBLE_PI * (Rate[i] * Time + Phase[i]));
		}
		Turn(Turns, Out);
		break;
	}
	case EType::Oscillate:
		for (int32 Axis = 0; Axis < 2; ++Axis)
		{
			double Scale = 1.0, Move = 0.0;
			const double Cycles = Rate[Axis] * Time + Phase[Axis];
			if (Mode[Axis] == 3)
			{
				// a new random place each cycle
				Move = Amplitude[Axis] * FRandomStream(GetTypeHash(int64(FMath::FloorToDouble(Cycles)) * 2 + Axis)).FRand();
			}
			else
			{
				const double Wave = Amplitude[Axis] * FMath::Sin(2.0 * UE_DOUBLE_PI * FMath::Frac(Cycles));
				if (Mode[Axis] == 0)
				{
					Move = Wave;
				}
				else
				{
					Scale += Wave;
					Move = (1.0 - Scale) * Offset[Axis];
				}
			}
			Out[Axis * 3] = Scale;
			Out[4 + Axis] = Move;
		}
		break;
	default:
		break;
	}
}

float FArenaMaterialAnim::FFade::GetAlpha(double Time) const
{
	if (Period <= 0.0)
	{
		return 0.f;
	}
	// (measured: the linear fade takes FadePeriod to the second colour and as long back, the sinusoidal one twice that)
	const double Cycle = FMath::Frac((Time + Phase) / (Period * (bSine ? 4.0 : 2.0)));
	return float(bSine ? 0.5 - 0.5 * FMath::Cos(2.0 * UE_DOUBLE_PI * Cycle) : 1.0 - FMath::Abs(1.0 - 2.0 * Cycle));
}

bool ArenaMaterialAnim::NeedsSteps(const TArray<FArenaMaterialAnim::FStep>& Steps, bool bClampU, bool bClampV, bool bReflection)
{
	using FStep = FArenaMaterialAnim::FStep;
	// what the steps after this one do to a shift
	double After[4] = { 1, 0, 0, 1 };
	const bool bClamps[2] = { bClampU, bClampV };
	for (int32 i = Steps.Num() - 1; i >= 0; --i)
	{
		const FStep& Step = Steps[i];
		if (Step.Moves())
		{
			return true;
		}
		for (int32 Axis = 0; Axis < 2 && Step.Type == FStep::EType::Pan; ++Axis)
		{
			for (int32 To = 0; To < 2 && Step.Rate[Axis] != 0.0; ++To)
			{
				const double Whole = FStep::PanLimit * After[Axis * 2 + To];
				if (bReflection || (bClamps[To] && FMath::Abs(Step.Rate[Axis] * After[Axis * 2 + To]) > 1e-6) || FMath::Abs(Whole - FMath::RoundToDouble(Whole)) > 1e-3)
				{
					return true;
				}
			}
		}
		const double* M = Step.Matrix;
		const double Now[4] = { M[0] * After[0] + M[1] * After[2], M[0] * After[1] + M[1] * After[3], M[2] * After[0] + M[3] * After[2], M[2] * After[1] + M[3] * After[3] };
		FMemory::Memcpy(After, Now, sizeof(After));
	}
	return false;
}

void ArenaMaterialAnim::Compose(const TArray<FArenaMaterialAnim::FStep>& Steps, double Time, double Out[9])
{
	double T[9] = { 1, 0, 0, 1, 0, 0, 0, 0, 1 };
	for (const FArenaMaterialAnim::FStep& Step : Steps)
	{
		double M[9], N[9];
		Step.Evaluate(Time, M);
		for (int32 Row = 0; Row < 3; ++Row)
		{
			const double U = T[Row * 2], V = T[Row * 2 + 1], W = T[6 + Row];
			N[Row * 2] = U * M[0] + V * M[2] + W * M[4];
			N[Row * 2 + 1] = U * M[1] + V * M[3] + W * M[5];
			N[6 + Row] = U * M[6] + V * M[7] + W * M[8];
		}
		FMemory::Memcpy(T, N, sizeof(T));
	}
	FMemory::Memcpy(Out, T, sizeof(T));
}

void ArenaMaterialAnim::TurnCube(UMaterialInstanceDynamic& Material, const TArray<FArenaMaterialAnim::FStep>& Steps, double Time)
{
	static const FName Rows[3] = { TEXT("CubeTurn0"), TEXT("CubeTurn1"), TEXT("CubeTurn2") };
	double T[9];
	Compose(Steps, Time, T);
	for (int32 Row = 0; Row < 3; ++Row)
	{
		Material.SetVectorParameterValue(Rows[Row], FLinearColor(float(T[Row * 2]), float(T[Row * 2 + 1]), float(T[6 + Row]), 0.f));
	}
}

namespace ArenaMaterialAnimLocal
{
	struct FEntry
	{
		TWeakObjectPtr<UMaterialInstanceDynamic> Material;
		TSharedPtr<const FArenaMaterialAnim> Anim;
		/** World time at which its items begin; below 0: now. */
		double Start = 0.0;
	};
	TArray<FEntry> Entries;

	void ApplySteps(UMaterialInstanceDynamic& Material, const TArray<FArenaMaterialAnim::FStep>& Steps, double Time, FName Transform, FName Offset)
	{
		double T[9];
		ArenaMaterialAnim::Compose(Steps, Time, T);
		Material.SetVectorParameterValue(Transform, FLinearColor(float(T[0]), float(T[1]), float(T[2]), float(T[3])));
		Material.SetVectorParameterValue(Offset, FLinearColor(float(T[4]), float(T[5]), 0.f, 0.f));
	}

	void Apply(UMaterialInstanceDynamic& Material, const FArenaMaterialAnim& Anim, double Time, double ItemTime)
	{
		if (Anim.Steps.Num() > 0)
		{
			static const FName Transform(TEXT("UVTransform")), Offset(TEXT("UVOffsetPan"));
			ApplySteps(Material, Anim.Steps, Time, Transform, Offset);
		}
		for (const FArenaMaterialAnim::FLayer& Layer : Anim.Layers)
		{
			static const FName Transforms[] = { TEXT("UVTransform1"), TEXT("UVTransform2"), TEXT("UVTransform3"), TEXT("UVTransform4") };
			static const FName Offsets[] = { TEXT("UVOffsetPan1"), TEXT("UVOffsetPan2"), TEXT("UVOffsetPan3"), TEXT("UVOffsetPan4") };
			if (Layer.Layer >= 1 && Layer.Layer <= UE_ARRAY_COUNT(Transforms))
			{
				ApplySteps(Material, Layer.Steps, Time, Transforms[Layer.Layer - 1], Offsets[Layer.Layer - 1]);
			}
		}
		if (Anim.Cube.Num() > 0)
		{
			ArenaMaterialAnim::TurnCube(Material, Anim.Cube, Time);
		}
		for (const FArenaMaterialAnim::FFade& Fade : Anim.Fades)
		{
			static const FName Constants[] = { TEXT("Const0"), TEXT("Const1") };
			if (Fade.Index >= 0 && Fade.Index < UE_ARRAY_COUNT(Constants))
			{
				const FVector4f C = FMath::Lerp(Fade.A, Fade.B, Fade.GetAlpha(Time));
				Material.SetVectorParameterValue(Constants[Fade.Index], FLinearColor(C.X, C.Y, C.Z, C.W));
			}
		}
		const int32 Num = Anim.Items.Num();
		if (Num > 0)
		{
			double Total = 0.0;
			for (const FArenaMaterialAnim::FItem& Item : Anim.Items)
			{
				Total += Item.Time;
			}
			double At = Total <= 0.0 ? 0.0 : Anim.bLoop ? FMath::Fmod(ItemTime, Total) : FMath::Min(ItemTime, Total);
			int32 I = 0;
			while (I < Num - 1 && At >= Anim.Items[I].Time)
			{
				At -= Anim.Items[I++].Time;
			}
			const FArenaMaterialAnim::FItem& Item = Anim.Items[I];
			const FArenaMaterialAnim::FItem& From = !Item.bFade || (I == 0 && !Anim.bLoop) ? Item : Anim.Items[(I + Num - 1) % Num];
			ArenaRuntimeContent::SetMaterialTexture(Material, TEXT("Base"), From.Texture.Get());
			ArenaRuntimeContent::SetMaterialTexture(Material, TEXT("Base2"), Item.Texture.Get());
			Material.SetScalarParameterValue(TEXT("SeqBlend"), Item.bFade && Item.Time > 0.0 ? float(FMath::Clamp(At / Item.Time, 0.0, 1.0)) : 0.f);
		}
	}

	void Tick(UWorld* World, ELevelTick TickType, float)
	{
		if (!World || !World->IsGameWorld() || TickType == LEVELTICK_TimeOnly || !World->IsInitialized())
		{
			return;
		}
		const double Time = World->GetTimeSeconds();
		for (int32 i = Entries.Num() - 1; i >= 0; --i)
		{
			if (UMaterialInstanceDynamic* Material = Entries[i].Material.Get())
			{
				double& Start = Entries[i].Start;
				if (Start < 0.0 || Start > Time) // (new, or of a world before this one)
				{
					Start = Start < 0.0 ? Time : 0.0;
				}
				Apply(*Material, *Entries[i].Anim, Time, Time - Start);
			}
			else
			{
				Entries.RemoveAtSwap(i, EAllowShrinking::No);
			}
		}
	}
}

void ArenaMaterialAnim::Register(UMaterialInstanceDynamic* Material, const TSharedRef<const FArenaMaterialAnim>& Anim)
{
	using namespace ArenaMaterialAnimLocal;
	check(IsInGameThread());
	if (!Material)
	{
		return;
	}
	static const FDelegateHandle Handle = FWorldDelegates::OnWorldTickStart.AddStatic(&ArenaMaterialAnimLocal::Tick);
	FEntry* Entry = Entries.FindByPredicate([Material](const FEntry& E) { return E.Material == Material; });
	(Entry ? *Entry : Entries.AddDefaulted_GetRef()) = { Material, Anim };
	Apply(*Material, *Anim, 0.0, 0.0);
}

void ArenaMaterialAnim::Restart(const UMaterialInstanceDynamic* Material)
{
	using namespace ArenaMaterialAnimLocal;
	if (FEntry* Entry = Entries.FindByPredicate([Material](const FEntry& E) { return E.Material == Material; }))
	{
		Entry->Start = -1.0;
	}
}

TSharedPtr<const FArenaMaterialAnim> ArenaMaterialAnim::Find(const UMaterialInstanceDynamic* Material)
{
	using namespace ArenaMaterialAnimLocal;
	const FEntry* Entry = Entries.FindByPredicate([Material](const FEntry& E) { return E.Material == Material; });
	return Entry ? Entry->Anim : nullptr;
}

int32 ArenaMaterialAnim::Num()
{
	return ArenaMaterialAnimLocal::Entries.Num();
}
