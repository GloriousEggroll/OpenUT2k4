#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimInstanceProxy.h"
#include "ArenaCharacterAnim.generated.h"

class UAnimSequence;

/**
 * The pose of a player: no AnimBlueprint and no anim graph. What the body does is for its FArenaPawnAnim to say (AArenaCharacter::GetBodyAnim);
 * the proxy takes that over on the game thread (PreUpdate), and samples and blends the sequences on a worker thread (Evaluate): the one of the
 * whole body, over it the one from the spine upwards, and then the turns of the torso (FArenaPawnAnim::FTorso).
 */
UCLASS(Transient, NotBlueprintable)
class OPENUT2K4_API UArenaCharacterAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

protected:
	virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
};

/** Worker-thread side of UArenaCharacterAnimInstance. */
struct FArenaCharacterAnimProxy : public FAnimInstanceProxy
{
	FArenaCharacterAnimProxy() = default;
	explicit FArenaCharacterAnimProxy(UAnimInstance* InInstance) : FAnimInstanceProxy(InInstance) {}

protected:
	virtual void PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds) override;
	virtual bool Evaluate(FPoseContext& Output) override;

private:
	/** A channel of the body, as it is in this frame (FArenaPawnAnim::FChannel). */
	struct FPart
	{
		const UAnimSequence* Sequence = nullptr;
		float Time = 0.f;
		bool bLoop = false;
		/** How much of the pose is it already, and how much is still the one before. */
		float Share = 1.f;
		uint32 Serial = 0;
		/** How much of this part there is. */
		float Alpha = 0.f;
	};
	/** Poses by the bones of the mesh: the last one of a part, and the one its sequence has begun with. */
	struct FKept
	{
		TArray<FTransform> Last, From;
		uint32 Serial = 0;
	};

	/** Before: what was there when this part had nothing to do. */
	void Sample(const FPart& Part, FKept& Its, const TArray<FTransform>& Before, FPoseContext& Into) const;

	FPart Parts[2];
	FKept Kept[2];
	/** The second one begins with that bone. */
	FName UpperName, UpperBone;
	/** Pawn.RootBone, SpineBone1, SpineBone2, HeadBone by the names of the script, and as this skeleton has them. */
	FName TorsoNames[4], TorsoBones[4];
	/** By so much the feet are turned, and each of the other three bones against the one below it: about the axes of the pawn. */
	FQuat Stance = FQuat::Identity, Bend = FQuat::Identity;
	/** Actor.SetBoneDirection: the left forearm and that hand point there (in the frame of the mesh), whatever the animation does (AssaultAttachment.Tick). */
	FName ArmBones[2];
	FQuat Arm[2] = { FQuat::Identity, FQuat::Identity };
	bool bArm = false;
	/** Pawn.HeadScale (xPawn.SetHeadScale: SetBoneScale on the head bone). */
	float HeadScale = 1.f;
};
