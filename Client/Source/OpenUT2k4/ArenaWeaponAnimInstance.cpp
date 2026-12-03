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
		TArray<FTransform> TweenPose;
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
			if (!TweenPose.IsEmpty())
			{
				for (auto Index : Output.Pose.ForEachBoneIndex())
				{
					const int32 MeshIndex = Bones.MakeMeshPoseIndex(Index).GetInt();
					if (TweenPose.IsValidIndex(MeshIndex))
					{
						const FTransform FirstFrame = Output.Pose[Index];
						Output.Pose[Index].Blend(TweenPose[MeshIndex], FirstFrame, TweenAlpha);
					}
				}
				return true;
			}
			const FReferenceSkeleton& Ref = Bones.GetReferenceSkeleton();
			auto ApplyRoll = [&](FName Bone, float Degrees)
			{
				const int32 MeshIndex = Ref.FindBoneIndex(Bone);
				if (MeshIndex == INDEX_NONE) return;
				const auto Index = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshIndex));
				if (Index.IsValid())
				{
					FTransform& Pose = Output.Pose[Index];
					Pose.SetRotation(Pose.GetRotation() * FRotator(0.f, 0.f, Degrees).Quaternion());
				}
			};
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
		Proxy.TweenPose = GetSkelMeshComponent()->GetBoneSpaceTransforms();
		Proxy.TweenStart = GetWorld()->GetTimeSeconds();
		Proxy.TweenSeconds = Seconds;
	}
}
