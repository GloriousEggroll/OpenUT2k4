#include "ArenaMapBanner.h"
#include "ArenaArt.h"
#include "ArenaArtItems.h"
#include "ArenaGameState.h"
#include "ArenaMapPart.h"
#include "ArenaONS_PowerNode.h"
#include "ArenaRuntimeContent.h"
#include "Animation/AnimSequence.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"

namespace ArenaMapBannerLocal
{
	struct FTeamSkin
	{
		const TCHAR* Object;
		const TCHAR* Path;
		/** The modifier inside of it that takes the symbol of the team. */
		const TCHAR* SymbolNode;
	};
	const FTeamSkin OnPole[2] = {
		{ TEXT("XGameShaders.RedBannerShader"), TEXT("Materials/XGameShaders/RedBannerShader"), TEXT("XGameShaders.TexScaler3") },
		{ TEXT("XGameShaders.BlueBannerShader"), TEXT("Materials/XGameShaders/BlueBannerShader"), TEXT("XGameShaders.TexScaler2") } };
	const FTeamSkin Hanging[2] = {
		{ TEXT("SC_Volcano_T.Banners.SC_BannerRed_F"), TEXT("Materials/SC_Volcano_T/Banners_SC_BannerRed_F"), TEXT("SC_Volcano_T.Banners.TexScaler0") },
		{ TEXT("SC_Volcano_T.Banners.SC_BannerBlue_F"), TEXT("Materials/SC_Volcano_T/Banners_SC_BannerBlue_F"), TEXT("SC_Volcano_T.Banners.TexScaler1") } };

	/** The meshes of XGame_rc and what the classes with them play. */
	struct FCloth
	{
		const TCHAR* Mesh;
		const TCHAR* Animation;
		float Rate;
	};
	const FCloth Cloths[] = { { TEXT("TeamBannerMesh"), TEXT("AnimFlag"), 1.f }, { TEXT("banner"), TEXT("banner"), 1.f }, { TEXT("FlagMesh"), TEXT("flag"), 0.8f } };
}

AArenaMapBanner::AArenaMapBanner()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = 0.5f;
	Mesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;
	AArenaMapPart::SetUpMesh(*Mesh);
	Mesh->bComponentUseFixedSkelBounds = true;
	Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	SetActorEnableCollision(false);
}

void AArenaMapBanner::InitFromUE2(const FArenaUE2ActorDesc& Desc)
{
	Tag = Desc.Tag;
	bOnPole = Desc.IsA(TEXT("xTeamBanner"));
	Team = int32(Desc.Props.Num(TEXT("Team"), Desc.IsA(TEXT("banner_blue")) ? 1.0 : 0.0));
	Skin = Desc.Skins.Num() > 0 ? Desc.Skins[0] : FString();
	// (a map or a class of its own may give it another mesh)
	FString Package = TEXT("XGame_rc"), Object = bOnPole ? TEXT("TeamBannerMesh") : TEXT("banner"), Path;
	if (Desc.Json.IsValid() && Desc.Json->TryGetStringField(TEXT("mesh"), Path))
	{
		Path.Split(TEXT("."), &Package, &Object);
	}
	Mesh->SetSkeletalMeshAsset(ArenaArt::Load<USkeletalMesh>(*FString::Printf(TEXT("SkeletalMeshes/%s/%s"), *Package, *Object.Replace(TEXT("."), TEXT("_")))));
	for (const ArenaMapBannerLocal::FCloth& Cloth : ArenaMapBannerLocal::Cloths)
	{
		if (Package == TEXT("XGame_rc") && Object == Cloth.Mesh)
		{
			Animation = FString::Printf(TEXT("Animations/XGame_rc/%s_%s"), Cloth.Mesh, Cloth.Animation);
			Rate = Cloth.Rate;
		}
	}
	SetActorTransform(Desc.MeshTransform(Desc.Location, Desc.Rotation));
	SetActorHiddenInGame(Desc.bHidden);

	Look = FArenaActorLook();
	Look.Glow = uint8(FMath::Clamp(int32(Desc.Props.Num(TEXT("AmbientGlow"))), 0, 255));
	Look.bUnlit = Desc.Props.Bool(TEXT("bUnlit"), bOnPole);
	Look.MaxLights = uint8(FMath::Clamp(int32(Desc.Props.Num(TEXT("MaxLights"), 4.0)), 0, 8));
	Look.bDynamicLights = Desc.Props.Bool(TEXT("bUseDynamicLights"));
	Look.bSpecialLit = Desc.Props.Bool(TEXT("bSpecialLit"));
	Look.bProjectors = Desc.Props.Bool(TEXT("bAcceptsProjectors"), true);
}

void AArenaMapBanner::BeginPlay()
{
	Super::BeginPlay();
	if (UAnimSequence* Anim = Animation.IsEmpty() ? nullptr : ArenaArt::Load<UAnimSequence>(*Animation))
	{
		Mesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		Mesh->PlayAnimation(Anim, true);
		Mesh->SetPlayRate(Rate);
		if (bOnPole)
		{
			Mesh->SetPosition(FMath::FRand() * Anim->GetPlayLength());
		}
	}
	for (TActorIterator<AArenaONS_PowerNode> It(GetWorld()); bOnPole && It; ++It)
	{
		if (!Node.IsValid() || FVector::DistSquared(It->GetActorLocation(), GetActorLocation()) < FVector::DistSquared(Node->GetActorLocation(), GetActorLocation()))
		{
			Node = *It;
		}
	}
	SetSkin();
}

void AArenaMapBanner::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const AArenaONS_PowerNode* Near = Node.Get();
	const int32 NewTeam = Near ? (Near->IsOwnedBy(Near->GetTeam()) ? Near->GetTeam() : 255) : Team;
	const AArenaGameState* GS = GetWorld()->GetGameState<AArenaGameState>();
	if (NewTeam != Team || (GS && GS->GetTeamSymbol(Team) != Symbol))
	{
		Team = NewTeam;
		SetSkin();
	}
}

void AArenaMapBanner::SetSkin()
{
	using namespace ArenaMapBannerLocal;
	const AArenaGameState* GS = GetWorld()->GetGameState<AArenaGameState>();
	Symbol = GS ? GS->GetTeamSymbol(Team) : FString();
	const bool bTeam = Team == 0 || Team == 1;
	const FTeamSkin* Known = !bTeam ? nullptr : bOnPole ? &OnPole[Team] : Skin == Hanging[Team].Object ? &Hanging[Team] : nullptr;
	UMaterialInterface* Material = nullptr;
	if (Known)
	{
		Material = ArenaRuntimeContent::LoadMaterialWithInput(Known->Path, Known->SymbolNode, Symbol.IsEmpty() ? FString(ArenaArtItems::GetFlagArt().Symbol[Team]) : Symbol);
	}
	if (!Material)
	{
		Material = ArenaRuntimeContent::LoadMaterialByObjectPath(Known ? FString(Known->Object) : bOnPole ? FString(TEXT("XGameShaders.TeamBannerShader")) : Skin);
	}
	for (int32 i = 0; i < Mesh->GetNumMaterials(); ++i)
	{
		Mesh->SetMaterial(i, Material);
	}
}
