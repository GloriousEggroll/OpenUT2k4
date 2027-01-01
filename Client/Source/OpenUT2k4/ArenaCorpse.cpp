#include "ArenaCorpse.h"
#include "ArenaBakedLight.h"
#include "ArenaCharacter.h"
#include "ArenaRagdoll.h"
#include "ArenaScriptEffects.h"
#include "ArenaUE2World.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"
#include "Net/UE2NetModWeapons.h"
#include "OpenUT2k4.h"

namespace ArenaCorpseLocal
{
	/** KarmaParamsSkel.KVelDropBelowThreshold: slower than that (UE2 units per second) it has come to rest, or is at the top of its way. */
	constexpr double Rest = 50.0;
	/** Gibs, or nothing at all, are all there is to see: how long the player's own eyes stay there at least (s). */
	constexpr float NothingLeft = 6.f;
}

bool FArenaCorpse::Tick(AArenaCharacter& Body, float DeltaSeconds)
{
	using namespace ArenaCorpseLocal;
	const UWorld* World = Body.GetWorld();
	USkeletalMeshComponent* Mesh = Body.GetMesh();
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(&Body);
	const bool bBody = Mesh && Mesh->GetSkeletalMeshAsset() && Mesh->IsVisible();
	if (!bBegun)
	{
		bBegun = true;
		const UArenaScriptEffects::FBodyTimes Times = Effects ? Effects->GetBodyTimes(Body) : UArenaScriptEffects::FBodyTimes();
		Life = bBody ? Times.Life : NothingLeft;
		DissolveTime = Times.Dissolve;
		ToCheck = 2.f;
	}
	Life -= DeltaSeconds;
	if (bDissolves)
	{
		if (Life > 0.f)
		{
			Glow = Effects ? Effects->Fade(Body, Life, DeltaSeconds, Hum) : Glow;
			return true;
		}
		if (Effects)
		{
			Effects->EndDissolving(Body);
		}
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("%s has dissolved"), *Body.GetName());
		return false;
	}
	const APlayerController* PC = World->GetFirstPlayerController();
	const bool bLookedAt = PC && PC->GetViewTarget() == &Body, bWatched = bOwn && bLookedAt;
	if (!bBody)
	{
		return Life > 0.f || bWatched;
	}
	if (ArenaRagdoll::IsLimp(*Mesh) && Mesh->GetPhysicsLinearVelocity().SizeSquared() < FMath::Square(Rest * ArenaUE2World::Scale))
	{
		Life = FMath::Min(Life, DissolveTime + 3.5f);
	}
	ToCheck -= DeltaSeconds;
	if (ToCheck <= 0.f)
	{
		ToCheck = 1.f; // (its timer starts anew then: SetTimer)
		if (!bWatched && (!Mesh->WasRecentlyRendered(0.2f) || (bLookedAt && !Body.IsSeenFromBehind(*PC))))
		{
			UE_LOG(LogOpenUT2k4, Verbose, TEXT("%s goes unseen, %.2f s left"), *Body.GetName(), Life);
			return false;
		}
		if (Life <= DissolveTime && bWatched)
		{
			Life = FMath::Max(Life, DissolveTime + 2.f);
		}
		else if (Life <= DissolveTime)
		{
			Dissolve(Body);
		}
	}
	return Life > 0.f;
}

void FArenaCorpse::Dissolve(AArenaCharacter& Body)
{
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(&Body);
	TArray<FString> Skins;
	if (!Effects || !Effects->Dissolve(Body, Skins))
	{
		return;
	}
	bDissolves = true;
	Body.GetMesh()->SetCollisionResponseToChannel(ECC_Weapon, ECR_Ignore); // (StartDeRes: SetCollision(false))
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("%s dissolves, %.2f s left (%s)"), *Body.GetName(), Life, ArenaRagdoll::IsLimp(*Body.GetMesh()) ? TEXT("limp") : TEXT("it lies"));
	Glow = Effects->Fade(Body, Life, 0.f, Hum);
	Body.SetOverlay(FString(), 0.f, true);
	const TArray<UMaterialInterface*> Materials = UE2NetModWeapons::LoadSkins(Skins);
	USkeletalMeshComponent& Mesh = *Body.GetMesh();
	for (int32 i = 0; i < Materials.Num() && i < Mesh.GetNumMaterials(); ++i)
	{
		if (Materials[i])
		{
			Mesh.SetMaterial(i, Materials[i]);
		}
	}
	if (UArenaBakedLightSubsystem* Light = UArenaBakedLightSubsystem::Get(&Body))
	{
		Light->LookAgain(Body);
	}
}
