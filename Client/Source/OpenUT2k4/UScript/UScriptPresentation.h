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

	/**
	 * A body of several channels, that of a player: the script plays on them itself, and its engine does so too (ArenaPawnAnim.h). What
	 * is said above is not for it: the natives ask it at once.
	 */
	class IBody
	{
	public:
		virtual ~IBody() = default;
		/** Actor.PlayAnim, LoopAnim, TweenAnim (Rate 0). False: it has no such sequence. */
		virtual bool Play(int32 Channel, FName Sequence, float Rate, float Tween, bool bLoop) = 0;
		/** Actor.StopAnimating. */
		virtual void Stop(bool bAllButBase) = 0;
		/** Actor.AnimBlendParams, AnimBlendToAlpha. In: the share of the sequence over which it fades in. Out does nothing in UT2004. */
		virtual void Blend(int32 Channel, float Alpha, float In, float Out, FName Bone) = 0;
		virtual void BlendTo(int32 Channel, float Alpha, float Seconds) = 0;
		/** Actor.SetAnimFrame. */
		virtual void SetFrame(int32 Channel, float Frame, bool bIsNumber) = 0;
		virtual bool Has(FName Sequence) const = 0;
		/** Actor.IsAnimating, GetAnimParams. */
		virtual bool IsPlaying(int32 Channel) const = 0;
		virtual void GetParams(int32 Channel, FName& OutSequence, float& OutFrame, float& OutRate) const = 0;
		/** Actor.IsTweening, FreezeAnimAt (the number of a frame), AnimStopLooping. */
		virtual bool IsTweening(int32 Channel) const { return false; }
		virtual void Freeze(int32 Channel, float Frame) {}
		virtual void StopLooping(int32 Channel) {}
		/** Actor.FinishAnim. False: there is nothing to wait for. */
		virtual bool AwaitEnd(int32 Channel) { return false; }
	};
	/** That of a pawn which one of the game's characters stands for (FUSWorld::GetPresentationActor), or what the world has for it (GetAnimBody). */
	IBody* FindBody(FUSObject* Actor);

	struct FEmitterCall
	{
		/** ParticleEmitter.SpawnParticle, Trigger, Reset; TrailEmitter.ResetTrail; Emitter.Kill. */
		enum class EKind : uint8 { Spawn, Trigger, Reset, ResetTrail, Kill };
		EKind Kind = EKind::Spawn;
		/** Which of the actor's Emitters, and how many particles. */
		int32 Index = 0, Num = 0;
	};
	OPENUT2K4_API void AddCall(const FUSObject* Emitter, const FEmitterCall& Call);
	/** What was called since the last time, in that order. */
	OPENUT2K4_API TArray<FEmitterCall> TakeCalls(const FUSObject* Emitter);

	OPENUT2K4_API void Forget(const FUSObject* Actor);
}
