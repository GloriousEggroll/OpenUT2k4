#include "ArenaWeaponAnimInstance.h"
#include "Animation/AnimationPoseData.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstanceProxy.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"

namespace
{
	struct FWeaponAnimProxy : FAnimSingleNodeInstanceProxy
	{
		using FAnimSingleNodeInstanceProxy::FAnimSingleNodeInstanceProxy;
		float Roll = 0.f;
		float Gear = 0.f;
		bool bMinigun = false;
		UAnimSequence* Loader = nullptr;
		float LoaderTime = -1.f;
		TArray<TPair<FName, FQuat>> Turns;
		/** The last pose without what turns by itself, and the one that the gun goes over from, by bone of the mesh. */
		TArray<FTransform> LastPose, TweenPose;
		double TweenStart = 0.0;
		float TweenSeconds = 0.f;
		float TweenAlpha = 1.f;

		virtual void PreUpdate(UAnimInstance* Instance, float DeltaSeconds) override
		{
			FAnimSingleNodeInstanceProxy::PreUpdate(Instance, DeltaSeconds);
			const auto* View = CastChecked<UArenaWeaponAnimInstance>(Instance);
			Roll = View->BarrelRoll;
			Gear = View->GearRoll;
			bMinigun = View->bMinigun;
			Loader = View->LoadSequence;
			LoaderTime = View->LoadPosition;
			Turns = View->Turns;
			if (!TweenPose.IsEmpty())
			{
				TweenAlpha = FMath::Clamp(float((Instance->GetWorld()->GetTimeSeconds() - TweenStart) / TweenSeconds), 0.f, 1.f);
				// UE2 tweens to the first frame before advancing the sequence clock.
				SetPlaying(TweenAlpha >= 1.f);
				if (TweenAlpha >= 1.f) TweenPose.Reset();
			}
		}

		virtual bool Evaluate(FPoseContext& Output) override
		{
			FAnimSingleNodeInstanceProxy::Evaluate(Output);
			const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
			const FReferenceSkeleton& Ref = Bones.GetReferenceSkeleton();
			LastPose.SetNum(Ref.GetNum());
			for (auto Index : Output.Pose.ForEachBoneIndex())
			{
				const int32 MeshIndex = Bones.MakeMeshPoseIndex(Index).GetInt();
				if (TweenPose.IsValidIndex(MeshIndex))
				{
					const FTransform FirstFrame = Output.Pose[Index];
					Output.Pose[Index].Blend(TweenPose[MeshIndex], FirstFrame, TweenAlpha);
				}
				LastPose[MeshIndex] = Output.Pose[Index];
			}
			auto Turn = [&](FName Bone, const FQuat& By)
			{
				const int32 MeshIndex = Ref.FindBoneIndex(Bone);
				if (MeshIndex == INDEX_NONE) return;
				const auto Index = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshIndex));
				if (Index.IsValid())
				{
					FTransform& Pose = Output.Pose[Index];
					Pose.SetRotation(Pose.GetRotation() * By);
				}
			};
			auto ApplyRoll = [&](FName Bone, float Degrees) { Turn(Bone, FRotator(0.f, 0.f, Degrees).Quaternion()); };
			for (const TPair<FName, FQuat>& Asked : Turns)
			{
				Turn(Asked.Key, Asked.Value);
			}
			if (bMinigun)
			{
				ApplyRoll(TEXT("Bone-Barrels"), Roll);
				ApplyRoll(TEXT("Bone-gear"), Gear);
			}
			else
			{
				ApplyRoll(TEXT("Bone_Barrel"), Roll);
				if (Loader && LoaderTime >= 0.f && LoaderTime <= Loader->GetPlayLength())
				{
					FPoseContext Layer(Output);
					FAnimationPoseData Data(Layer);
					Loader->GetAnimationPose(Data, FAnimExtractContext(double(LoaderTime), false, FDeltaTimeRecord(), false));
					const int32 Shell = Ref.FindBoneIndex(TEXT("bone_shell"));
					const int32 Feed = Ref.FindBoneIndex(TEXT("bone_feed"));
					for (auto Index : Output.Pose.ForEachBoneIndex())
					{
						const int32 Mesh = Bones.MakeMeshPoseIndex(Index).GetInt();
						if (Mesh == Shell || Mesh == Feed || (Shell != INDEX_NONE && Ref.BoneIsChildOf(Mesh, Shell))
							|| (Feed != INDEX_NONE && Ref.BoneIsChildOf(Mesh, Feed)))
						{
							Output.Pose[Index] = Layer.Pose[Index];
						}
					}
				}
			}
			return true;
		}
	};
}

FAnimInstanceProxy* UArenaWeaponAnimInstance::CreateAnimInstanceProxy()
{
	return new FWeaponAnimProxy(this);
}

void UArenaWeaponAnimInstance::BeginTween(float Seconds)
{
	auto& Proxy = GetProxyOnGameThread<FWeaponAnimProxy>();
	Proxy.TweenPose.Reset();
	if (Seconds > 0.f && GetCurrentAsset())
	{
		Proxy.TweenPose = Proxy.LastPose;
		Proxy.TweenStart = GetWorld()->GetTimeSeconds();
		Proxy.TweenSeconds = Seconds;
	}
}

bool UArenaWeaponAnimInstance::IsTweening()
{
	return !GetProxyOnGameThread<FWeaponAnimProxy>().TweenPose.IsEmpty();
}
