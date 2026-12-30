#include "ArenaGraphicsQuality.h"

#include "ArenaDecorations.h"
#include "ArenaRayTracing.h"
#include "ArenaUserSettings.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "OpenUT2k4.h"

namespace
{
	int32 SetInt(const TCHAR* Name, int32 Value, EConsoleVariableFlags Priority = ECVF_SetByGameSetting)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			if (Var->GetInt() != Value)
			{
				Var->Set(Value, Priority);
			}
			return Var->GetInt();
		}
		return -1;
	}

	bool CanApplyGraphics()
	{
		return !GIsEditor && FApp::CanEverRender() && !IsRunningDedicatedServer();
	}
}

const FName ArenaGraphicsQuality::DecorationTag(TEXT("ArenaDecorationDetail"));

TConstArrayView<ArenaGraphicsQuality::FOption> ArenaGraphicsQuality::Options()
{
	static const FOption Entries[] = {
		{ FName(TEXT("TextureDetail")), TEXT("Texture Detail"), TEXT("Sets the resolution of imported material textures. Requires a restart."), &UArenaUserSettings::TextureDetail },
		{ FName(TEXT("LightingDetail")), TEXT("Lighting Detail"), TEXT("Low uses direct lighting. Medium adds screen-space reflections. High enables Lumen."), &UArenaUserSettings::LightingDetail },
		{ FName(TEXT("ShadowDetail")), TEXT("Shadow Detail"), TEXT("Controls dynamic shadows. Low disables them."), &UArenaUserSettings::ShadowDetail },
		{ FName(TEXT("MeshDetail")), TEXT("Mesh Detail"), TEXT("Lower levels shorten the draw distance of decorative map meshes."), &UArenaUserSettings::MeshDetail },
		{ FName(TEXT("EffectsDetail")), TEXT("Effects Detail"), TEXT("Controls translucency, ambient occlusion and post-processing quality, and how long scorch marks and bullet holes stay."), &UArenaUserSettings::EffectsDetail },
	};
	return MakeArrayView(Entries);
}

const ArenaGraphicsQuality::FOption* ArenaGraphicsQuality::Find(FName Id)
{
	for (const FOption& Option : Options())
	{
		if (Option.Id == Id)
		{
			return &Option;
		}
	}
	return nullptr;
}

int32 ArenaGraphicsQuality::Clamp(int32 Value)
{
	return FMath::Clamp(Value, int32(Low), int32(High));
}

const TCHAR* ArenaGraphicsQuality::Label(int32 Level)
{
	static const TCHAR* Labels[] = { TEXT("Low"), TEXT("Medium"), TEXT("High") };
	return Labels[Clamp(Level)];
}

int32 ArenaGraphicsQuality::MaterialMipSkip()
{
	// Imported textures are resident and cached by the material system for the lifetime of the client.
	static const int32 MipSkip = High - Clamp(UArenaUserSettings::Get()->TextureDetail);
	return MipSkip;
}

bool ArenaGraphicsQuality::TextureRestartPending()
{
	return MaterialMipSkip() != High - Clamp(UArenaUserSettings::Get()->TextureDetail);
}

bool ArenaGraphicsQuality::UsesLumen()
{
	const IConsoleVariable* GI = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicGlobalIlluminationMethod"));
	return GI && GI->GetInt() == 1;
}

void ArenaGraphicsQuality::ApplyMeshDetail(UWorld* World)
{
	if (!World || !CanApplyGraphics())
	{
		return;
	}
	const int32 Detail = Clamp(UArenaUserSettings::Get()->MeshDetail);
	int32 Count = 0;
	for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
	{
		if (!It->ActorHasTag(DecorationTag))
		{
			continue;
		}
		UStaticMeshComponent* Mesh = It->GetStaticMeshComponent();
		if (!Mesh || Mesh->bVisibleInSceneCaptureOnly || Mesh->bNeverDistanceCull)
		{
			continue;
		}
		const double Radius = Mesh->Bounds.SphereRadius;
		const float Distance = Detail == High || Radius >= 250.f ? 0.f
			: float(FMath::Max(Detail == Low ? 1200.0 : 2400.0, Radius * (Detail == Low ? 30.0 : 60.0)));
		Mesh->SetCullDistance(Distance);
		Count += Distance > 0.f;
	}
	if (Count > 0)
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("Mesh detail: %s, %d decorative meshes with reduced draw distance"), Label(Detail), Count);
	}
}

void ArenaGraphicsQuality::Apply()
{
	if (!CanApplyGraphics())
	{
		return;
	}
	const UArenaUserSettings* Settings = UArenaUserSettings::Get();
	const int32 Lighting = Clamp(Settings->LightingDetail);
	// These two renderer methods start at project-setting priority, above ordinary game settings.
	const int32 GI = SetInt(TEXT("r.DynamicGlobalIlluminationMethod"), Lighting == High ? 1 : 0, ECVF_SetByGameOverride);
	// The renderer uses 0 = None, 1 = Lumen, 2 = screen-space reflections.
	const int32 Reflections = SetInt(TEXT("r.ReflectionMethod"), Lighting == High ? 1 : Lighting == Medium ? 2 : 0, ECVF_SetByGameOverride);
	const int32 Shadows = Clamp(Settings->ShadowDetail);
	const int32 Effects = Clamp(Settings->EffectsDetail);
	static const int32 ScalabilityLevels[] = { 0, 1, 3 };
	const int32 ShadowGroup = SetInt(TEXT("sg.ShadowQuality"), ScalabilityLevels[Shadows]);
	const int32 EffectsGroup = SetInt(TEXT("sg.EffectsQuality"), ScalabilityLevels[Effects]);
	const int32 PostGroup = SetInt(TEXT("sg.PostProcessQuality"), ScalabilityLevels[Effects]);

	ArenaRayTracing::Apply();
	UArenaDecorationsComponent::ApplySettings();
	if (GEngine)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			UWorld* World = Context.World();
			if (World && World->IsGameWorld())
			{
				ApplyMeshDetail(World);
			}
		}
	}
	UE_LOG(LogOpenUT2k4, Log, TEXT("Graphics: lighting %s (GI %d, reflections %d), shadows %s (group %d), effects %s (groups %d/%d), mesh detail %s, material mip skip %d"),
		Label(Lighting), GI, Reflections, Label(Shadows), ShadowGroup, Label(Effects), EffectsGroup, PostGroup,
		Label(Settings->MeshDetail), MaterialMipSkip());
}

void ArenaGraphicsQuality::RequestApply()
{
	static bool bPending = false;
	if (bPending)
	{
		return;
	}
	bPending = true;
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
	{
		bPending = false;
		Apply();
		return false;
	}));
}
