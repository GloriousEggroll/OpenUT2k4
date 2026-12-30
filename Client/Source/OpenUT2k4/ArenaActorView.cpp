#include "ArenaActorView.h"
#include "ArenaBakedLight.h"
#include "OpenUT2k4.h"
#include "CanvasItem.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/Canvas.h"
#include "Engine/PointLight.h"
#include "Engine/SceneCapture2D.h"
#include "Engine/World.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "TextureResource.h"

using namespace ArenaGUI2K4;

AActor* FArenaActorView::Spawn(UWorld* World, UClass* Class)
{
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	P.ObjectFlags |= RF_Transient;
	AActor* Actor = World ? World->SpawnActor<AActor>(Class, Stage(), FRotator::ZeroRotator, P) : nullptr;
	if (Actor)
	{
		Actor->Tags.Add(UArenaBakedLightSubsystem::OverlayTag);
	}
	return Actor;
}

void FArenaActorView::Light(UPrimitiveComponent& Comp)
{
	UWorld* World = Comp.GetWorld();
	const bool bLit = Lights.ContainsByPredicate([World](const TWeakObjectPtr<APointLight>& L) { return L.IsValid() && L->GetWorld() == World; });
	if (UArenaBakedLightSubsystem::ShowPreview(Comp) || !World || bLit)
	{
		return;
	}
	Lights.Reset();
	// a key light from the front above, a dimmer one from the side, one from behind
	struct FLamp { FVector At; float Intensity; };
	for (const FLamp& Lamp : { FLamp{ FVector(300.f, 120.f, 160.f), 12000.f }, FLamp{ FVector(200.f, -260.f, 20.f), 4800.f }, FLamp{ FVector(-250.f, 0.f, 120.f), 4000.f } })
	{
		APointLight* L = Cast<APointLight>(Spawn(World, APointLight::StaticClass()));
		if (UPointLightComponent* C = L ? L->PointLightComponent.Get() : nullptr)
		{
			C->SetMobility(EComponentMobility::Movable);
			L->SetActorLocation(Stage() + Lamp.At);
			C->SetIntensityUnits(ELightUnits::Unitless);
			C->SetIntensity(Lamp.Intensity);
			C->SetAttenuationRadius(900.f);
			C->SetCastShadows(false);
			Lights.Add(L);
		}
	}
}

void FArenaActorView::Draw(const FGUI& G, const FRect& R, AActor& Actor, const FVector& Eye, const FRotator& Look, float FOV)
{
	UWorld* World = Actor.GetWorld();
	UCanvas* Canvas = G.GetCanvas();
	if (!World || !Canvas || R.W < 1.f || R.H < 1.f)
	{
		return;
	}
	if (!Camera.IsValid() || Camera->GetWorld() != World)
	{
		Camera = Cast<ASceneCapture2D>(Spawn(World, ASceneCapture2D::StaticClass()));
		if (!Camera.IsValid())
		{
			return;
		}
		USceneCaptureComponent2D* C = Camera->GetCaptureComponent2D();
		// only the actor, with the part of the picture that it covers in the alpha channel
		C->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDR;
		C->ShowFlags.SetPostProcessing(false);
		C->ShowFlags.SetAtmosphere(false);
		C->ShowFlags.SetFog(false);
		C->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
		C->bCaptureEveryFrame = false;
		C->bCaptureOnMovement = false;
		C->bAlwaysPersistRenderingState = true;
	}
	// twice as fine as the screen, for smooth edges
	const float Fine = FMath::Min(2.f, 2048.f / FMath::Max(R.W, R.H));
	const FIntPoint Size(FMath::Max(16, FMath::RoundToInt(R.W * Fine)), FMath::Max(16, FMath::RoundToInt(R.H * Fine)));
	auto Provide = [&Size](TStrongObjectPtr<UTextureRenderTarget2D>& Target, ETextureRenderTargetFormat Format, const FLinearColor& Clear)
	{
		if (!Target.IsValid())
		{
			Target.Reset(NewObject<UTextureRenderTarget2D>());
			Target->RenderTargetFormat = Format;
			Target->ClearColor = Clear;
			Target->InitAutoFormat(Size.X, Size.Y);
		}
		else if (Target->SizeX != Size.X || Target->SizeY != Size.Y)
		{
			Target->ResizeTarget(Size.X, Size.Y);
		}
	};
	Provide(Picture, RTF_RGBA16f, FLinearColor(0.f, 0.f, 0.f, 1.f));
	Provide(Background, RTF_RGBA8, FLinearColor::White);

	USceneCaptureComponent2D* C = Camera->GetCaptureComponent2D();
	C->TextureTarget = Picture.Get();
	C->ShowOnlyActors = { &Actor };
	C->FOVAngle = FOV;
	Camera->SetActorLocationAndRotation(Eye, Look);
	C->CaptureSceneDeferred(); // (is there in the next frame)

	// the picture's alpha is 1 where nothing was drawn: as a grey picture (the view of the alpha channel alone)
	UCanvas* Mask = nullptr;
	FVector2D MaskSize;
	FDrawToRenderTargetContext Ctx;
	UKismetRenderingLibrary::BeginDrawCanvasToRenderTarget(World, Background.Get(), Mask, MaskSize, Ctx);
	if (Mask)
	{
		FCanvasTileItem M(FVector2D::ZeroVector, Picture->GetResource(), MaskSize, FLinearColor::White);
		M.BlendMode = ESimpleElementBlendMode(SE_BLEND_RGBA_MASK_START + (1 << 3));
		Mask->DrawItem(M);
	}
	UKismetRenderingLibrary::EndDrawCanvasToRenderTarget(World, Ctx);

	// over the page: it goes where the model is, then the model's colours (which its alpha has already been applied to) are added
	FCanvasTileItem Hold(FVector2D(R.X, R.Y), Background->GetResource(), FVector2D(R.W, R.H), FLinearColor::White);
	Hold.BlendMode = SE_BLEND_Modulate;
	Canvas->DrawItem(Hold);
	FCanvasTileItem Tile(FVector2D(R.X, R.Y), Picture->GetResource(), FVector2D(R.W, R.H), FLinearColor::White);
	Tile.BlendMode = SE_BLEND_Additive;
	Canvas->DrawItem(Tile);
}
