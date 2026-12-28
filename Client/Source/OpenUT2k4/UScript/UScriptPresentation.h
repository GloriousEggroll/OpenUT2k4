#pragma once

#include "CoreMinimal.h"

struct FUSObject;

/**
 * What script asks an actor to show that has no value of its own to keep it in (UE2 keeps it in the mesh instance):
 * the animation it plays (Actor.PlayAnim / LoopAnim / SetAnimFrame / StopAnimating), and the bones it turns (SetBoneRotation). The natives
 * record it here; whatever draws the actor (the UE2 client mirror's script actors, Net/UE2NetScriptVisuals.h, by
 * ArenaScriptAnim.h) plays it. Bone attachments, draw type, static mesh and relative placement are the actor's own properties
 * (AttachToBone sets Base and AttachmentBone, as UE2 does). Likewise what it calls on an Emitter and the ParticleEmitters of one.
 */
namespace USPresentation
{
	struct FAnim
	{
		FName Sequence;
		float Rate = 1.f;
		/** So long it goes over from the pose before to the first frame. */
		float Tween = 0.f;
		bool bLoop = false;
		bool bStopped = false;
		/** Counts up with every command (the same sequence played again restarts it). */
		uint32 Serial = 0;
		/** It is to go on from there: a share of the sequence, or the number of a frame. Counts up with every command as well. */
		float Frame = 0.f;
		bool bFrameIsNumber = false;
		uint32 FrameSerial = 0;
		/** Something shows it, and whether that plays an animation at the moment. */
		bool bFollowed = false, bPlaying = false;
	};
	OPENUT2K4_API const FAnim* FindAnim(const FUSObject* Actor);
	OPENUT2K4_API void SetAnim(const FUSObject* Actor, FName Sequence, float Rate, float Tween, bool bLoop, bool bStopped);
	OPENUT2K4_API void SetAnimFrame(const FUSObject* Actor, float Frame, bool bIsNumber);
	/** From what shows it, each frame. */
	OPENUT2K4_API void FollowAnim(const FUSObject& Actor, bool bPlaying);
	/** False too for an actor that nothing shows. */
	OPENUT2K4_API bool IsAnimating(const FUSObject* Actor);

	/** Bones by name, and how they are turned in their own frame on top of the animation. */
	OPENUT2K4_API const TMap<FName, FQuat>* FindTurns(const FUSObject* Actor);
	OPENUT2K4_API void TurnBone(const FUSObject* Actor, FName Bone, const FQuat& Turn);

	struct FEmitterCall
	{
		/** ParticleEmitter.SpawnParticle, Trigger, Reset; Emitter.Kill. */
		enum class EKind : uint8 { Spawn, Trigger, Reset, Kill };
		EKind Kind = EKind::Spawn;
		/** Which of the actor's Emitters, and how many particles. */
		int32 Index = 0, Num = 0;
	};
	OPENUT2K4_API void AddCall(const FUSObject* Emitter, const FEmitterCall& Call);
	/** What was called since the last time, in that order. */
	OPENUT2K4_API TArray<FEmitterCall> TakeCalls(const FUSObject* Emitter);

	OPENUT2K4_API void Forget(const FUSObject* Actor);
}
