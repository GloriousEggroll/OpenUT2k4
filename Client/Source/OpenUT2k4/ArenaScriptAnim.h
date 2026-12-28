#pragma once

#include "CoreMinimal.h"

struct FArenaAnimNotify;
struct FUSObject;
class UAnimSequence;
class USkeletalMeshComponent;

/**
 * Shows on a mesh what the script of its actor makes it do (UScript/UScriptPresentation.h): the animation it plays (PlayAnim, LoopAnim,
 * SetAnimFrame, StopAnimating), into which it goes over from the pose before if that is asked, and the bones it turns on top of that
 * (SetBoneRotation).
 */
struct OPENUT2K4_API FArenaScriptAnim
{
	/** Before the component is registered. */
	static void Prepare(USkeletalMeshComponent& Mesh);
	/**
	 * Each frame. AnimPrefix: of its animations' paths, empty: it has none. OnEvent gets what the animation has come to since the last
	 * time (AnimNotify). True once when an animation has come to its end that doesn't loop: the script is to know (AnimEnd).
	 */
	bool Show(USkeletalMeshComponent& Mesh, const FUSObject& Actor, const FString& AnimPrefix, TFunctionRef<void(const FArenaAnimNotify&)> OnEvent);
	/** One animation on such a component. The seconds it takes, 0: it has none of that kind. */
	static float Play(USkeletalMeshComponent& Mesh, UAnimSequence* Sequence, float Rate, float Tween, bool bLoop);
	int32 NumPlayed = 0;

private:
	/** Tells of the events between the last time and that one (seconds of the sequence). */
	void Pass(const class UArenaRuntimeAnimSequence& Sequence, float To, TFunctionRef<void(const FArenaAnimNotify&)> OnEvent);

	uint32 Serial = 0, FrameSerial = 0;
	bool bPlaying = false;
	/** World seconds, 0: nothing ends. */
	double End = 0.0;
	/** Its events are told up to there (seconds of the sequence). */
	float Told = -1.f;
};
