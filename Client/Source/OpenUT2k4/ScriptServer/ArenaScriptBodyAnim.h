#pragma once

#include "CoreMinimal.h"
#include "../ArenaPawnAnim.h"
#include "../UScript/UScriptCore.h"
#include "../UScript/UScriptPresentation.h"

#if OPENUT2K4_USCRIPT_ENABLED

class USkeletalMesh;

/**
 * What an actor's mesh plays in a game that UT2004's own code runs (ArenaScriptServer.h). Nobody sees it there, but the game goes by it: a
 * monster strikes when its animation has come to that (AnimNotify), its code goes on when it has ended (AnimEnd, FinishAnim), and a head is
 * where the pose has it. All of it measured on a dedicated server of UT2004:
 *
 *  - It plays what script asks for and nothing else: the engine's own part, by which pawns run and stand (FArenaPawnAnim), needs somebody who
 *    sees them. A bot is in the first frame of its run all the time, unless script has it do something.
 *  - First the animation goes on, with its events and its end, then come the actor's Tick, its state code and its movement.
 *  - A loop ends each time it comes to its last frame, but not if an event is on just that frame.
 *  - A mesh of vertices has one channel, whichever is asked for; FinishAnim doesn't wait for it, and StopAnimating forgets what it was.
 */
class FArenaScriptBodyAnim final : public USPresentation::IBody
{
public:
	FArenaScriptBodyAnim(USkeletalMesh& InMesh, const FString& InPath);

	/** One frame. The actor may be gone after it. */
	void Tick(FUSObject& Actor, float DeltaSeconds);
	/** Where a bone is in the frame of its parent. Bone: its index in the mesh. */
	FTransform GetBone(int32 Bone) const;
	bool IsOf(const USkeletalMesh* Other) const { return Mesh.Get() == Other; }
	bool IsOfVertices() const { return bVertices; }
	/** By UT2004's name. */
	static int32 FindBone(const USkeletalMesh& Mesh, FName Name);

	// USPresentation::IBody
	virtual bool Play(int32 Channel, FName Sequence, float Rate, float Tween, bool bLoop) override;
	virtual void Stop(bool bAllButBase) override;
	virtual void Blend(int32 Channel, float Alpha, float In, float Out, FName Bone) override;
	virtual void BlendTo(int32 Channel, float Alpha, float Seconds) override;
	virtual void SetFrame(int32 Channel, float Frame, bool bIsNumber) override;
	virtual bool Has(FName Sequence) const override;
	virtual bool IsPlaying(int32 Channel) const override;
	virtual void GetParams(int32 Channel, FName& OutSequence, float& OutFrame, float& OutRate) const override;
	virtual bool IsTweening(int32 Channel) const override;
	virtual void Freeze(int32 Channel, float Frame) override;
	virtual void StopLooping(int32 Channel) override;
	virtual bool AwaitEnd(int32 Channel) override;
	/** Actor.SimAnim, what clients are to know of its base: each tick, over whatever a script has written there. */
	void Show(FUSObject& Actor) const;

private:
	struct FLayer
	{
		FArenaPawnAnim::FChannel Now;
		/** Its pose when it began to go over into this one, bone by bone. */
		TArray<FTransform> Before;
		float Alpha = 0.f, Goal = 0.f, PerSecond = 0.f, FadeIn = 0.f;
		/** From which bone on. */
		int32 Bone = 0;
	};
	/** Null: there is none of that number. */
	FLayer* Get(int32 Channel, bool bMake = false);
	const FLayer* Get(int32 Channel) const { return const_cast<FArenaScriptBodyAnim*>(this)->Get(Channel); }
	const class UArenaRuntimeAnimSequence* Find(FName Sequence) const;
	FTransform GetBone(const FLayer& Layer, int32 Bone) const;
	static float GetShare(const FLayer& Layer);
	bool IsUnder(int32 Bone, int32 Upper) const;

	TWeakObjectPtr<USkeletalMesh> Mesh;
	FString Path;
	bool bVertices = false;
	TArray<FLayer> Layers;
	mutable TMap<FName, TStrongObjectPtr<const UArenaRuntimeAnimSequence>> Sequences;
};

#endif // OPENUT2K4_USCRIPT_ENABLED
