#include "ArenaScriptActor.h"
#include "ArenaUScript.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "../ArenaArt.h"
#include "../ArenaMapPart.h"
#include "../ArenaRuntimeContent.h"
#include "../Net/UE2NetModWeapons.h"
#include "../OpenUT2k4.h"

void AArenaScriptActor::SetupScript(FName InTag, FName InEvent, float InRadius, float InHeight, bool bInCollide, bool bShootable)
{
	Tag = InTag;
	Event = InEvent;
	CollisionRadius = InRadius;
	CollisionHeight = InHeight;
	bCollideActors = bInCollide;
	bWantsTouch = bInCollide && InRadius > 0.f;
	if (bShootable && InRadius > 0.f && !ShootCollision)
	{
		ShootCollision = NewObject<UCapsuleComponent>(this, TEXT("ShootCollision"));
		ShootCollision->InitCapsuleSize(InRadius, FMath::Max(InHeight, InRadius));
		ShootCollision->SetupAttachment(RootComponent);
		ShootCollision->SetCollisionProfileName(TEXT("NoCollision"));
		ShootCollision->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		ShootCollision->SetCollisionObjectType(ECC_WorldDynamic);
		ShootCollision->SetCollisionResponseToAllChannels(ECR_Ignore);
		ShootCollision->SetCollisionResponseToChannel(ECC_GameTraceChannel1, ECR_Block); // weapon traces
		ShootCollision->SetCollisionResponseToChannel(ECC_GameTraceChannel2, ECR_Block); // projectiles
		ShootCollision->RegisterComponent();
	}
}

void AArenaScriptActor::Trigger(AActor* Other, APawn* EventInstigator)
{
	ArenaUScriptHooks::ScriptActorEvent(this, Other, EventInstigator, 0);
}

void AArenaScriptActor::UnTrigger(AActor* Other, APawn* EventInstigator)
{
	ArenaUScriptHooks::ScriptActorEvent(this, Other, EventInstigator, 1);
}

void AArenaScriptActor::Touch(APawn* Other)
{
	ArenaUScriptHooks::ScriptActorEvent(this, Other, Other, 2);
}

void AArenaScriptActor::UnTouch(APawn* Other)
{
	ArenaUScriptHooks::ScriptActorEvent(this, Other, Other, 3);
}

float AArenaScriptActor::TakeDamage(float DamageAmount, FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser)
{
	ArenaUScriptHooks::ScriptActorDamage(this, DamageAmount, EventInstigator, DamageCauser);
	return DamageAmount;
}

void AArenaScriptActor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	ArenaUScriptHooks::ShowScriptActor(*this);
}

USkeletalMeshComponent* AArenaScriptActor::GetAnimated() const
{
	return Cast<USkeletalMeshComponent>(MeshComponent);
}

void AArenaScriptActor::Show(const FShown& Now)
{
	if (Now.Mesh != Shown.Mesh || Now.bAnimated != Shown.bAnimated)
	{
		if (MeshComponent)
		{
			MeshComponent->DestroyComponent();
			MeshComponent = nullptr;
		}
		Shown = FShown();
		Shown.Mesh = Now.Mesh;
		Shown.bAnimated = Now.bAnimated;
		Anim = FArenaScriptAnim();
		AnimPrefix.Reset();
		if (USkeletalMesh* Skeletal = Now.bAnimated && !Now.Mesh.IsEmpty() ? ArenaArt::Load<USkeletalMesh>(UE2NetModWeapons::ArtPathOf(TEXT("SkeletalMeshes"), Now.Mesh)) : nullptr)
		{
			USkeletalMeshComponent* const Comp = NewObject<USkeletalMeshComponent>(this);
			FArenaScriptAnim::Prepare(*Comp);
			// (what it plays may take it far away from where its mesh is stored: that has to be known before it is seen)
			Comp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
			Comp->SetSkeletalMeshAsset(Skeletal);
			AnimPrefix = UE2NetModWeapons::AnimPrefixForMesh(Now.Mesh);
			MeshComponent = Comp;
		}
		else if (UStaticMesh* Static = !Now.bAnimated && !Now.Mesh.IsEmpty() ? ArenaRuntimeContent::LoadStaticMeshByObjectPath(Now.Mesh) : nullptr)
		{
			UStaticMeshComponent* const Comp = NewObject<UStaticMeshComponent>(this);
			Comp->SetStaticMesh(Static);
			MeshComponent = Comp;
		}
		else if (!Now.Mesh.IsEmpty())
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("UScript: %s has no mesh %s"), *GetName(), *Now.Mesh);
		}
		if (MeshComponent)
		{
			AArenaMapPart::SetUpMesh(*MeshComponent);
			MeshComponent->SetupAttachment(RootComponent);
			MeshComponent->SetVisibility(!bScriptHidden);
			SetActorHiddenInGame(false);
			MeshComponent->RegisterComponent();
		}
	}
	if (!MeshComponent)
	{
		return;
	}
	if (Now.Skins != Shown.Skins)
	{
		Shown.Skins = Now.Skins;
		MeshComponent->EmptyOverrideMaterials();
		const TArray<UMaterialInterface*> Materials = UE2NetModWeapons::LoadSkins(Now.Skins);
		for (int32 i = 0; i < MeshComponent->GetNumMaterials() && i < Materials.Num(); ++i)
		{
			if (Materials[i])
			{
				MeshComponent->SetMaterial(i, Now.bAnimated ? Materials[i] : ArenaRuntimeContent::GetMovableMaterial(Materials[i]));
			}
		}
	}
	if (!MeshComponent->GetComponentTransform().Equals(Now.Place, 1e-3))
	{
		MeshComponent->SetWorldTransform(Now.Place);
	}
}

void AArenaScriptActor::SetScriptHidden(bool bHide)
{
	bScriptHidden = bHide;
	if (MeshComponent)
	{
		MeshComponent->SetVisibility(!bHide);
	}
}
