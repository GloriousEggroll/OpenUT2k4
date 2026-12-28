#include "ArenaScriptAnim.h"

#include "Animation/AnimSequence.h"
#include "ArenaArt.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaWeaponAnimInstance.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Engine/World.h"
#include "UScript/UScriptPresentation.h"

void FArenaScriptAnim::Prepare(USkeletalMeshComponent& Mesh)
{
	Mesh.SetAnimInstanceClass(UArenaWeaponAnimInstance::StaticClass());
}

float FArenaScriptAnim::Play(USkeletalMeshComponent& Mesh, UAnimSequence* Sequence, float Rate, float Tween, bool bLoop)
{
	UArenaWeaponAnimInstance* Player = Cast<UArenaWeaponAnimInstance>(Mesh.GetSingleNodeInstance());
	if (!Sequence || !Player || Rate <= 0.f)
	{
		return 0.f;
	}
	Player->BeginTween(Tween);
	Mesh.bPauseAnims = false;
	Mesh.SetAnimation(Sequence);
	Mesh.Play(bLoop);
	Mesh.SetPlayRate(Rate);
	return Tween + Sequence->GetPlayLength() / Rate;
}

void FArenaScriptAnim::Pass(const UArenaRuntimeAnimSequence& Sequence, float To, TFunctionRef<void(const FArenaAnimNotify&)> OnEvent)
{
	for (const FArenaAnimNotify& Event : Sequence.UE2Notifies)
	{
		if (Event.Time > Told && Event.Time <= To)
		{
			OnEvent(Event);
		}
	}
	Told = To;
}

bool FArenaScriptAnim::Show(USkeletalMeshComponent& Mesh, const FUSObject& Actor, const FString& AnimPrefix, TFunctionRef<void(const FArenaAnimNotify&)> OnEvent)
{
	const double Now = Mesh.GetWorld()->GetTimeSeconds();
	UArenaWeaponAnimInstance* Player = Cast<UArenaWeaponAnimInstance>(Mesh.GetSingleNodeInstance());
	const USPresentation::FAnim* Anim = USPresentation::FindAnim(&Actor);
	if (Anim && Anim->Serial != Serial)
	{
		Serial = Anim->Serial;
		if (Anim->bStopped)
		{
			Mesh.bPauseAnims = true;
			bPlaying = false;
			End = 0.0;
		}
		// (one that the mesh doesn't have changes nothing)
		else if (const float Seconds = AnimPrefix.IsEmpty() ? 0.f : Play(Mesh, ArenaArt::Load<UAnimSequence>(AnimPrefix + Anim->Sequence.ToString()), Anim->Rate, Anim->Tween, Anim->bLoop); Seconds > 0.f)
		{
			End = Anim->bLoop ? 0.0 : Now + Seconds;
			bPlaying = true;
			Told = -1.f;
			++NumPlayed;
		}
	}
	const UArenaRuntimeAnimSequence* Sequence = Player ? Cast<UArenaRuntimeAnimSequence>(Player->GetCurrentAsset()) : nullptr;
	if (Anim && Anim->FrameSerial != FrameSerial)
	{
		FrameSerial = Anim->FrameSerial;
		if (Sequence)
		{
			// it is there at once, and goes on from there
			const float Share = Anim->bFrameIsNumber ? Anim->Frame / Sequence->GetNumberOfSampledKeys() : Anim->Frame;
			Told = FMath::Clamp(Share * Sequence->GetNumberOfSampledKeys() / float(Sequence->GetSamplingFrameRate().AsDecimal()), 0.f, Sequence->GetPlayLength());
			Player->BeginTween(0.f);
			Player->SetPosition(Told, false);
			End = End > 0.0 ? Now + (Sequence->GetPlayLength() - Told) / FMath::Max(Anim->Rate, UE_KINDA_SMALL_NUMBER) : 0.0;
		}
	}
	else if (Sequence && bPlaying && !Player->IsTweening())
	{
		const float At = Player->GetCurrentTime();
		if (At < Told)
		{
			Pass(*Sequence, TNumericLimits<float>::Max(), OnEvent); // (a loop has begun again)
			Told = -1.f;
		}
		Pass(*Sequence, At, OnEvent);
	}
	if (const TMap<FName, FQuat>* Turns = Player ? USPresentation::FindTurns(&Actor) : nullptr)
	{
		Player->Turns.Reset();
		for (const TPair<FName, FQuat>& Turn : *Turns)
		{
			// (scripts call many bones by an alias)
			const USkeletalMeshSocket* Alias = Mesh.GetBoneIndex(Turn.Key) == INDEX_NONE ? Mesh.GetSocketByName(Turn.Key) : nullptr;
			Player->Turns.Emplace(Alias ? Alias->BoneName : Turn.Key, Turn.Value);
		}
	}
	const bool bEnds = End > 0.0 && Now >= End;
	if (bEnds)
	{
		if (Sequence)
		{
			Pass(*Sequence, TNumericLimits<float>::Max(), OnEvent);
		}
		End = 0.0;
		bPlaying = false;
	}
	USPresentation::FollowAnim(Actor, bPlaying);
	return bEnds;
}
