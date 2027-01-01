#include "../UScript/UScriptCore.h"


#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaScriptBodyAnim.h"
#include "ArenaScriptProps.h"
#include "../ArenaRuntimeSkeletal.h"
#include "../UScript/UScriptBridge.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"

namespace ArenaScriptBodyAnimLocal
{
	/** (UT2004's code goes up to 14 or so; what is beyond this is a mistake of the script) */
	constexpr int32 MaxChannels = 32;

	FTransform Mix(const FTransform& A, const FTransform& B, float Share)
	{
		return FTransform(FQuat::Slerp(A.GetRotation(), B.GetRotation(), Share).GetNormalized(), FMath::Lerp(A.GetLocation(), B.GetLocation(), double(Share)), FMath::Lerp(A.GetScale3D(), B.GetScale3D(), double(Share)));
	}
}

FArenaScriptBodyAnim::FArenaScriptBodyAnim(USkeletalMesh& InMesh, const FString& InPath)
	: Mesh(&InMesh), Path(InPath), bVertices(ArenaRuntimeSkeletal::IsVertexMesh(InPath))
{
	Layers.SetNum(1);
	Layers[0].Alpha = 1.f;
}

int32 FArenaScriptBodyAnim::FindBone(const USkeletalMesh& Mesh, FName Name)
{
	const FReferenceSkeleton& Ref = Mesh.GetRefSkeleton();
	const auto Find = [&Ref](FName Its)
	{
		const int32 Index = Ref.FindBoneIndex(Its);
		return Index != INDEX_NONE || Its.IsNone() ? Index : Ref.FindBoneIndex(FName(*Its.ToString().Replace(TEXT(" "), TEXT("-"))));
	};
	const int32 Its = Find(Name);
	const USkeletalMeshSocket* const Socket = Its != INDEX_NONE || Name.IsNone() ? nullptr : Mesh.FindSocket(Name);
	return Socket ? Find(Socket->BoneName) : Its;
}

const UArenaRuntimeAnimSequence* FArenaScriptBodyAnim::Find(FName Sequence) const
{
	if (Sequence.IsNone())
	{
		return nullptr;
	}
	if (const TStrongObjectPtr<const UArenaRuntimeAnimSequence>* const Known = Sequences.Find(Sequence))
	{
		return Known->Get();
	}
	const UArenaRuntimeAnimSequence* const Its = Cast<UArenaRuntimeAnimSequence>(ArenaRuntimeSkeletal::LoadAnimationByObjectPath(Path, Sequence.ToString()));
	Sequences.Emplace(Sequence, TStrongObjectPtr<const UArenaRuntimeAnimSequence>(Its));
	return Its;
}

FArenaScriptBodyAnim::FLayer* FArenaScriptBodyAnim::Get(int32 Channel, bool bMake)
{
	if (bVertices)
	{
		return &Layers[0];
	}
	if (bMake && Channel >= Layers.Num() && Channel < ArenaScriptBodyAnimLocal::MaxChannels)
	{
		Layers.SetNum(Channel + 1);
	}
	return Layers.IsValidIndex(Channel) ? &Layers[Channel] : nullptr;
}

bool FArenaScriptBodyAnim::Play(int32 Channel, FName Sequence, float Rate, float Tween, bool bLoop)
{
	const UArenaRuntimeAnimSequence* const Its = Find(Sequence);
	FLayer* const Layer = Its ? Get(Channel, true) : nullptr;
	if (!Layer)
	{
		return false;
	}
	FArenaPawnAnim::FChannel& C = Layer->Now;
	const int32 NumFrames = FMath::Max(Its->GetNumFrames(), 1);
	const float PerFrame = Its->GetFrameRate() / NumFrames;
	if (bLoop && C.bLoop && C.bPlaying && C.Name == Sequence)
	{
		C.Rate = Rate * PerFrame; // (it goes on)
		return true;
	}
	// (measured: it goes over from another animation only, not from none)
	Tween = C.Name.IsNone() ? 0.f : Tween;
	Layer->Before.Reset();
	if (Tween > 0.f && !bVertices && Mesh.IsValid())
	{
		TArray<FTransform> Before;
		Before.Reserve(Mesh->GetRefSkeleton().GetNum());
		for (int32 i = 0; i < Mesh->GetRefSkeleton().GetNum(); ++i)
		{
			Before.Add(GetBone(*Layer, i));
		}
		Layer->Before = MoveTemp(Before);
	}
	C.Name = Sequence;
	C.Sequence = Its;
	C.NumFrames = NumFrames;
	C.FrameRate = Its->GetFrameRate();
	C.Rate = Rate * PerFrame;
	C.Frame = Tween > 0.f ? -1.f / NumFrames : 0.f;
	C.TweenRate = Tween > 0.f ? 1.f / (NumFrames * Tween) : 0.f;
	C.bLoop = bLoop;
	C.bPlaying = true;
	C.Told = -1.f;
	++C.Serial;
	return true;
}

void FArenaScriptBodyAnim::Stop(bool bAllButBase)
{
	// (measured: the base stops, too; what is not cleared stays in the pose)
	for (int32 i = 0; i < Layers.Num(); ++i)
	{
		FArenaPawnAnim::FChannel& C = Layers[i].Now;
		C.bPlaying = false;
		if (bVertices)
		{
			C = FArenaPawnAnim::FChannel();
		}
		else if (bAllButBase && i > 0)
		{
			C.Name = NAME_None;
			C.Sequence = nullptr;
		}
	}
}

void FArenaScriptBodyAnim::Blend(int32 Channel, float Alpha, float In, float Out, FName Bone)
{
	FLayer* const Layer = bVertices || Channel < 1 ? nullptr : Get(Channel, true);
	if (!Layer)
	{
		return;
	}
	Layer->Alpha = Layer->Goal = Alpha;
	Layer->PerSecond = 0.f;
	Layer->FadeIn = In;
	if (const int32 Its = Bone.IsNone() || !Mesh.IsValid() ? INDEX_NONE : FindBone(*Mesh, Bone); Its != INDEX_NONE)
	{
		Layer->Bone = Its;
	}
}

void FArenaScriptBodyAnim::BlendTo(int32 Channel, float Alpha, float Seconds)
{
	if (FLayer* const Layer = bVertices || Channel < 1 ? nullptr : Get(Channel, true))
	{
		Layer->Goal = Alpha;
		Layer->PerSecond = Seconds > 0.f ? FMath::Abs(Alpha - Layer->Alpha) / Seconds : 0.f;
		Layer->Alpha = Seconds > 0.f ? Layer->Alpha : Alpha;
	}
}

void FArenaScriptBodyAnim::SetFrame(int32 Channel, float Frame, bool bIsNumber)
{
	if (FLayer* const Layer = Get(Channel))
	{
		FArenaPawnAnim::FChannel& C = Layer->Now;
		C.Frame = C.Told = FMath::Clamp(bIsNumber ? Frame / FMath::Max(C.NumFrames, 1) : Frame, 0.f, 1.f);
	}
}

bool FArenaScriptBodyAnim::Has(FName Sequence) const
{
	return Find(Sequence) != nullptr;
}

bool FArenaScriptBodyAnim::IsPlaying(int32 Channel) const
{
	const FLayer* const Layer = bVertices && Channel != 0 ? nullptr : Get(Channel);
	return Layer && Layer->Now.bPlaying;
}

bool FArenaScriptBodyAnim::IsTweening(int32 Channel) const
{
	const FLayer* const Layer = bVertices ? nullptr : Get(Channel);
	return Layer && Layer->Now.bPlaying && Layer->Now.Frame < 0.f;
}

void FArenaScriptBodyAnim::GetParams(int32 Channel, FName& OutSequence, float& OutFrame, float& OutRate) const
{
	if (const FLayer* const Layer = bVertices && Channel != 0 ? nullptr : Get(Channel))
	{
		OutSequence = Layer->Now.Name;
		OutFrame = Layer->Now.Frame;
		OutRate = Layer->Now.bPlaying ? Layer->Now.Rate : 0.f;
	}
}

void FArenaScriptBodyAnim::Freeze(int32 Channel, float Frame)
{
	if (FLayer* const Layer = bVertices ? nullptr : Get(Channel))
	{
		SetFrame(Channel, Frame, true);
		Layer->Now.bPlaying = false;
	}
}

void FArenaScriptBodyAnim::StopLooping(int32 Channel)
{
	// (not measured: what a mesh of vertices does then)
	if (FLayer* const Layer = Get(Channel))
	{
		Layer->Now.bLoop = false;
	}
}

bool FArenaScriptBodyAnim::AwaitEnd(int32 Channel)
{
	FLayer* const Layer = bVertices ? nullptr : Get(Channel);
	if (!Layer || !Layer->Now.bPlaying)
	{
		return false;
	}
	Layer->Now.bLoop = false; // (a loop is made to its end, and that was it)
	return true;
}

void FArenaScriptBodyAnim::Tick(FUSObject& Actor, float DeltaSeconds)
{
	struct FEnd
	{
		int32 Channel;
		uint32 Serial;
	};
	TArray<const FArenaAnimNotify*, TInlineAllocator<4>> Events;
	TArray<FEnd, TInlineAllocator<2>> Ends;
	TArray<TStrongObjectPtr<const UAnimSequence>, TInlineAllocator<2>> Kept; // (script may let go of what the events are from)
	for (int32 i = 0; i < Layers.Num(); ++i)
	{
		FLayer& Layer = Layers[i];
		Layer.Alpha = Layer.PerSecond > 0.f ? FMath::FInterpConstantTo(Layer.Alpha, Layer.Goal, DeltaSeconds, Layer.PerSecond) : Layer.Alpha;
		FArenaPawnAnim::FChannel& C = Layer.Now;
		if (!C.bPlaying)
		{
			continue;
		}
		const int32 Before = Events.Num();
		const bool bEnds = FArenaPawnAnim::Advance(C, DeltaSeconds, Events);
		if (Events.Num() > Before)
		{
			Kept.Emplace(C.Sequence);
		}
		if (bEnds)
		{
			const UArenaRuntimeAnimSequence* const Its = Cast<UArenaRuntimeAnimSequence>(C.Sequence);
			const float Last = 1.f - 1.f / C.NumFrames;
			if (!C.bLoop || !Its || !Its->UE2Notifies.ContainsByPredicate([&](const FArenaAnimNotify& Event) { return FMath::Abs(Event.Time * C.FrameRate / C.NumFrames - Last) < 0.1f / C.NumFrames; }))
			{
				Ends.Add({ i, C.Serial });
			}
		}
	}
	// (measured: a pawn never waits for an animation that isn't there any more, whoever has set it)
	if (const TCHAR* const Waits = TEXT("bWaitForAnim"); !Layers[0].Now.bPlaying && ServerProps().IsPawn(Actor) && USValues::Read<uint32>(&Actor, Waits) != 0)
	{
		USValues::Put<uint32>(&Actor, Waits, 0u);
	}
	for (int32 i = 0; i < Events.Num() && !Actor.IsPendingKill(); ++i)
	{
		USActors::AnimEvent(&Actor, *Events[i]);
	}
	for (int32 i = 0; i < Ends.Num() && !Actor.IsPendingKill(); ++i)
	{
		// (not if an event has just begun something else there)
		if (Layers.IsValidIndex(Ends[i].Channel) && Layers[Ends[i].Channel].Now.Serial == Ends[i].Serial)
		{
			USActors::AnimEnd(&Actor, Ends[i].Channel);
		}
	}
}

void FArenaScriptBodyAnim::Show(FUSObject& Actor) const
{
	const FArenaPawnAnim::FChannel& C = Layers[0].Now;
	const FUSProperty* const Its = C.Name.IsNone() ? nullptr : Actor.FindProperty(TEXT("SimAnim"));
	const FUSStruct* const Kind = Its ? Its->Struct : nullptr;
	if (!Kind)
	{
		return; // (measured: as long as nothing has been played, it is the script's)
	}
	uint8* const Data = Actor.Data + Its->Offset;
	const auto Member = [Kind, Data](const TCHAR* Name) -> uint8*
	{
		const FUSProperty* const M = Kind->FindPropertyByName(Name);
		return M ? Data + M->Offset : nullptr;
	};
	uint8* const Name = Member(TEXT("AnimSequence")), *const Loops = Member(TEXT("bAnimLoop")), *const Rate = Member(TEXT("AnimRate")), *const Frame = Member(TEXT("AnimFrame")), *const Tween = Member(TEXT("TweenRate"));
	if (!Name || !Loops || !Rate || !Frame || !Tween)
	{
		return;
	}
	// (all cut off, not rounded: measured, see FArenaPawnAnim::Take)
	const float PerFrame = C.FrameRate / FMath::Max(C.NumFrames, 1);
	const auto Byte = [](float Value) { return uint8(FMath::Clamp(int32(Value), 0, 255)); };
	*reinterpret_cast<FName*>(Name) = C.Name;
	*reinterpret_cast<uint32*>(Loops) = C.bLoop ? 1u : 0u;
	*Rate = Byte(124.f + (C.bPlaying && PerFrame > 0.f ? FMath::Clamp(31.f * C.Rate / PerFrame + 0.001f, 0.f, 124.f) : 0.f));
	*Frame = uint8(127 + int32(127.f * FMath::Clamp(C.Frame, -1.f, 1.f)));
	*Tween = Byte(4.f * C.TweenRate + 0.001f);
}

bool FArenaScriptBodyAnim::IsUnder(int32 Bone, int32 Upper) const
{
	const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
	while (Bone > Upper)
	{
		Bone = Ref.GetParentIndex(Bone);
	}
	return Bone == Upper;
}

float FArenaScriptBodyAnim::GetShare(const FLayer& Layer)
{
	const FArenaPawnAnim::FChannel& C = Layer.Now;
	float Share = C.Sequence ? Layer.Alpha : 0.f;
	// (measured: it fades in over that share of the sequence, each time a loop begins, too. What the script gives to fade out does nothing)
	if (Layer.FadeIn > 0.f)
	{
		Share *= FMath::Clamp(C.Frame / Layer.FadeIn, 0.f, 1.f);
	}
	return Share;
}

FTransform FArenaScriptBodyAnim::GetBone(const FLayer& Layer, int32 Bone) const
{
	using namespace ArenaScriptBodyAnimLocal;
	const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
	const FTransform Rest = Ref.GetRefBonePose()[Bone];
	const FArenaPawnAnim::FChannel& C = Layer.Now;
	const UArenaRuntimeAnimSequence* const Its = Cast<UArenaRuntimeAnimSequence>(C.Sequence);
	if (!Its)
	{
		return Rest;
	}
	const FName Name = Ref.GetBoneName(Bone);
	const auto At = [&](float Frame)
	{
		FTransform Out = Rest;
		Its->GetBoneAt(Name, Frame / FMath::Max(C.FrameRate, 0.01f), Out);
		return Out;
	};
	if (C.Frame < 0.f)
	{
		return Layer.Before.IsValidIndex(Bone) ? Mix(Layer.Before[Bone], At(0.f), FMath::Clamp(1.f + C.Frame * C.NumFrames, 0.f, 1.f)) : At(0.f);
	}
	const float Frame = C.Frame * C.NumFrames, Last = C.NumFrames - 1.f;
	// (a loop goes from its last frame back to the first)
	return Frame <= Last || !C.bLoop ? At(FMath::Min(Frame, Last)) : Mix(At(Last), At(0.f), FMath::Clamp(Frame - Last, 0.f, 1.f));
}

FTransform FArenaScriptBodyAnim::GetBone(int32 Bone) const
{
	FTransform Out = GetBone(Layers[0], Bone);
	for (int32 i = 1; i < Layers.Num(); ++i)
	{
		if (const float Share = GetShare(Layers[i]); Share > 0.f && IsUnder(Bone, Layers[i].Bone))
		{
			Out = ArenaScriptBodyAnimLocal::Mix(Out, GetBone(Layers[i], Bone), FMath::Min(Share, 1.f));
		}
	}
	return Out;
}

#endif // OPENUT2K4_USCRIPT_ENABLED
