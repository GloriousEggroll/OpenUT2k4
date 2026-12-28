#include "ArenaOverlay.h"
#include "ArenaRuntimeContent.h"
#include "Components/MeshComponent.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Net/UE2NetModContent.h"

namespace ArenaOverlayLocal
{
	const UObject* GetAsset(const UMeshComponent& Mesh)
	{
		if (const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(&Mesh))
		{
			return Skinned->GetSkinnedAsset();
		}
		const UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(&Mesh);
		return Static ? Static->GetStaticMesh() : nullptr;
	}
}

void FArenaOverlay::Set(const FString& InPath, float Seconds, bool bOverride, double Now)
{
	const bool bNone = InPath.IsEmpty() || InPath == TEXT("None"), bSame = !bNone && Path.Equals(InPath, ESearchCase::IgnoreCase);
	if (IsOn() && Now < End && !bOverride && !bSame)
	{
		return;
	}
	End = Now + Seconds;
	if (bNone || Seconds <= 0.f)
	{
		Path.Reset();
	}
	else if (!bSame)
	{
		Path = InPath;
		UE2NetModContent::EnsureConverted(Path, FString()); // (that of a mod)
	}
}

void FArenaOverlay::Show(UMeshComponent* Mesh, double Now)
{
	if (IsOn() && Now >= End)
	{
		Path.Reset();
	}
	if (!IsOn() && Shown.Num() == 0)
	{
		return;
	}
	const UObject* Model = Mesh ? ArenaOverlayLocal::GetAsset(*Mesh) : nullptr;
	if (Path != ShownPath || Mesh != On || Model != Asset.Get() || (Mesh && Shown.Num() != Mesh->GetNumMaterials()))
	{
		Remove();
		if (!IsOn() || !Mesh || !Model)
		{
			return;
		}
		On = Mesh;
		Asset = Model;
		ShownPath = Path;
		Shown.SetNum(Mesh->GetNumMaterials());
		Own.SetNum(Shown.Num());
		Fades.SetNum(Shown.Num());
		ShownAlpha = 1.f;
	}
	const float Alpha = FMath::Clamp(float((End - Now) / 0.5), 0.f, 1.f);
	for (int32 i = 0; i < Shown.Num(); ++i)
	{
		// (somebody else may give it another skin meanwhile)
		UMaterialInterface* Has = Mesh->GetMaterial(i);
		const bool bNew = Has != (Shown[i] ? Shown[i] : Own[i]);
		if (bNew)
		{
			Own[i] = Has;
			Shown[i] = Has ? ArenaRuntimeContent::MakeOverlayMaterial(Path, Has, Fades[i]) : nullptr;
			if (Shown[i])
			{
				Mesh->SetMaterial(i, Shown[i]);
			}
		}
		if ((bNew || Alpha != ShownAlpha) && Shown[i] && !Fades[i].IsNone())
		{
			CastChecked<UMaterialInstanceDynamic>(Shown[i])->SetVectorParameterValue(Fades[i], FLinearColor(0.f, 0.f, 0.f, Alpha));
		}
	}
	ShownAlpha = Alpha;
}

void FArenaOverlay::Remove()
{
	if (UMeshComponent* Mesh = On.Get())
	{
		const bool bSameMesh = ArenaOverlayLocal::GetAsset(*Mesh) == Asset.Get();
		for (int32 i = 0; i < Shown.Num(); ++i)
		{
			if (Shown[i] && Mesh->GetMaterial(i) == Shown[i])
			{
				Mesh->SetMaterial(i, bSameMesh ? Own[i] : nullptr);
			}
		}
	}
	On.Reset();
	Asset.Reset();
	Shown.Reset();
	Own.Reset();
	Fades.Reset();
	ShownPath.Reset();
}
