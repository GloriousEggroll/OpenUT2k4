#include "ArenaCharacterAnim.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "AnimationRuntime.h"
#include "ArenaCharacter.h"
#include "ArenaPawnAnim.h"
#include "ArenaRuntimeSkeletal.h"
#include "BonePose.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"

namespace ArenaCharAnim
{
	/** The head bone of the converted UT2004 skeletons ("Bip01 Head"), and UE2's own name for it. */
	static const FName HeadBone(TEXT("bip01-head"));
	static const FName HeadBoneUE2(TEXT("head"));

	void BlendTransform(FTransform& A, const FTransform& B, float W)
	{
		A.SetTranslation(FMath::Lerp(A.GetTranslation(), B.GetTranslation(), W));
		FQuat Q = FQuat::FastLerp(A.GetRotation(), B.GetRotation(), W);
		Q.Normalize();
		A.SetRotation(Q);
		A.SetScale3D(FMath::Lerp(A.GetScale3D(), B.GetScale3D(), W));
	}
}

FAnimInstanceProxy* UArenaCharacterAnimInstance::CreateAnimInstanceProxy()
{
	return new FArenaCharacterAnimProxy(this);
}

void FArenaCharacterAnimProxy::PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds)
{
	FAnimInstanceProxy::PreUpdate(InAnimInstance, DeltaSeconds);
	const AArenaCharacter* Char = Cast<AArenaCharacter>(InAnimInstance->GetOwningActor());
	const FArenaPawnAnim* Anim = Char ? Char->GetBodyAnim() : nullptr;
	for (int32 i = 0; i < 2; ++i)
	{
		Parts[i] = FPart();
		if (Anim)
		{
			const FArenaPawnAnim::FChannel& Channel = Anim->GetChannel(i);
			Parts[i] = { Channel.Sequence, Channel.GetTime(), Channel.bLoop, Channel.GetShare(), Channel.Serial, i == 0 ? 1.f : Anim->GetUpperAlpha() };
		}
	}
	if (!Anim)
	{
		return;
	}
	if (UpperName != Anim->GetUpperBone())
	{
		UpperName = Anim->GetUpperBone();
		UpperBone = ArenaRuntimeSkeletal::FindBone(*InAnimInstance->GetSkelMeshComponent(), UpperName);
	}
	for (int32 i = 0; i < 4; ++i)
	{
		if (TorsoNames[i] != Anim->GetTorsoBones()[i])
		{
			TorsoNames[i] = Anim->GetTorsoBones()[i];
			TorsoBones[i] = ArenaRuntimeSkeletal::FindBone(*InAnimInstance->GetSkelMeshComponent(), TorsoNames[i]);
		}
	}
	constexpr double Degrees = 360.0 / 65536.0;
	const FArenaPawnAnim::FTorso& Torso = Anim->GetTorso();
	Stance = FQuat(FRotator(0.0, Torso.Stance * Degrees, 0.0));
	Bend = FQuat(FRotator(Torso.Pitch / 4 * Degrees, 0.0, 0.0)) * FQuat(FRotator(0.0, Torso.Twist / 3 * Degrees, 0.0));
	HeadScale = Char->IsDead() ? HeadScale : Char->HeadScale;
	const TOptional<FRotator> Points = Char->GetArmRotation();
	bArm = Points.IsSet();
	if (bArm)
	{
		const USkeletalMeshComponent& Mesh = *InAnimInstance->GetSkelMeshComponent();
		if (ArmBones[0].IsNone())
		{
			// ('lfarm' is that forearm)
			ArmBones[0] = ArenaRuntimeSkeletal::FindBone(Mesh, TEXT("Bip01 L Forearm"));
			ArmBones[1] = ArenaRuntimeSkeletal::FindBone(Mesh, TEXT("bip01 l hand"));
		}
		const FQuat ToMesh = Mesh.GetComponentQuat().Inverse();
		Arm[0] = ToMesh * Points->Quaternion();
		Arm[1] = ToMesh * FRotator(Points->Pitch, Points->Yaw, Points->Roll + 180.0).Quaternion();
	}
}

void FArenaCharacterAnimProxy::Sample(const FPart& Part, FKept& Its, const TArray<FTransform>& Before, FPoseContext& Into) const
{
	const FBoneContainer& Bones = Into.Pose.GetBoneContainer();
	if (Its.Serial != Part.Serial)
	{
		Its.Serial = Part.Serial;
		Its.From = Before;
	}
	FAnimationPoseData Data(Into);
	Part.Sequence->GetAnimationPose(Data, FAnimExtractContext(double(Part.Time), false, FDeltaTimeRecord(), Part.bLoop));
	const FReferenceSkeleton& Skeleton = Bones.GetReferenceSkeleton();
	const bool bGoesOver = Part.Share < 1.f && Its.From.Num() == Skeleton.GetNum();
	if (Its.Last.Num() != Skeleton.GetNum())
	{
		Its.Last = Skeleton.GetRefBonePose();
	}
	for (const FCompactPoseBoneIndex Bone : Into.Pose.ForEachBoneIndex())
	{
		const int32 Index = Bones.MakeMeshPoseIndex(Bone).GetInt();
		if (bGoesOver)
		{
			FTransform Pose = Its.From[Index];
			ArenaCharAnim::BlendTransform(Pose, Into.Pose[Bone], Part.Share);
			Into.Pose[Bone] = Pose;
		}
		Its.Last[Index] = Into.Pose[Bone];
	}
}

bool FArenaCharacterAnimProxy::Evaluate(FPoseContext& Output)
{
	using namespace ArenaCharAnim;
	if (!Parts[0].Sequence)
	{
		Output.ResetToRefPose();
		return true;
	}
	Sample(Parts[0], Kept[0], Kept[0].Last, Output);

	// ---- bone lookups ----
	const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
	const FReferenceSkeleton& RefSkel = Bones.GetReferenceSkeleton();
	const int32 NumBones = Output.Pose.GetNumBones();
	TArray<bool, TInlineAllocator<64>> Upper;
	Upper.SetNumZeroed(NumBones);
	FCompactPoseBoneIndex Turned[] = { FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE) };
	FCompactPoseBoneIndex Pointing[] = { FCompactPoseBoneIndex(INDEX_NONE), FCompactPoseBoneIndex(INDEX_NONE) };
	FCompactPoseBoneIndex Head(INDEX_NONE);
	for (FCompactPoseBoneIndex B : Output.Pose.ForEachBoneIndex())
	{
		const FName Name = RefSkel.GetBoneName(Bones.MakeMeshPoseIndex(B).GetInt());
		if (Name == HeadBone || (Head.GetInt() < 0 && Name == HeadBoneUE2))
		{
			Head = B;
		}
		const FCompactPoseBoneIndex Parent = Bones.GetParentBoneIndex(B);
		Upper[B.GetInt()] = Name == UpperBone || (Parent.GetInt() >= 0 && Upper[Parent.GetInt()]);
		for (int32 i = 0; i < 4; ++i)
		{
			if (Name == TorsoBones[i])
			{
				Turned[i] = B;
			}
		}
		for (int32 i = 0; bArm && i < 2; ++i)
		{
			if (Name == ArmBones[i])
			{
				Pointing[i] = B;
			}
		}
	}

	// ---- what the arms do ----
	if (Parts[1].Sequence && Parts[1].Alpha > 0.001f)
	{
		FPoseContext Its(Output);
		Sample(Parts[1], Kept[1], Kept[1].Last.IsEmpty() ? Kept[0].Last : Kept[1].Last, Its);
		for (FCompactPoseBoneIndex B : Output.Pose.ForEachBoneIndex())
		{
			if (Upper[B.GetInt()])
			{
				BlendTransform(Output.Pose[B], Its.Pose[B], Parts[1].Alpha);
			}
		}
	}
	else
	{
		Kept[1].Last.Reset(); // (the next one goes over from what the whole body does)
	}

	// ---- the turns of the torso, about the axes of the pawn (Pawn.SetTwistLook) ----
	const bool bTurns = !Stance.IsIdentity(1e-5) || !Bend.IsIdentity(1e-5);
	if (bTurns || bArm)
	{
		FCSPose<FCompactPose> CS;
		CS.InitPose(Output.Pose);
		const auto Turn = [&CS](FCompactPoseBoneIndex Bone, TFunctionRef<FQuat(const FQuat&)> To)
		{
			if (Bone.GetInt() >= 0)
			{
				FTransform T = CS.GetComponentSpaceTransform(Bone);
				T.SetRotation(To(T.GetRotation()).GetNormalized());
				const FBoneTransform Mod(Bone, T);
				CS.SafeSetCSBoneTransforms(MakeArrayView(&Mod, 1));
			}
		};
		for (int32 i = 0; bTurns && i < 4; ++i)
		{
			Turn(Turned[i], [&](const FQuat& Was) { return (i == 0 ? Stance : Bend) * Was; });
		}
		// ---- the arm with the second rifle ----
		for (int32 i = 0; bArm && i < 2; ++i)
		{
			Turn(Pointing[i], [&](const FQuat&) { return Arm[i]; });
		}
		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(CS), Output.Pose);
	}
	// ---- head scale (xPawn.SetHeadScale -> SetBoneScale(4, HeadScale, 'head'): the head and everything under it) ----
	if (Head.GetInt() >= 0 && !FMath::IsNearlyEqual(HeadScale, 1.f))
	{
		Output.Pose[Head].SetScale3D(Output.Pose[Head].GetScale3D() * HeadScale);
	}
	return true;
}
