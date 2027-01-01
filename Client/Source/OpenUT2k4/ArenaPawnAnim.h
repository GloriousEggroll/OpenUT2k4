#pragma once

#include "CoreMinimal.h"
#include "UObject/GCObject.h"
#include "UScript/UScriptPresentation.h"

struct FArenaAnimNotify;
struct FUSClass;
struct FUSObject;
class AArenaCharacter;
class UAnimSequence;
class USkeleton;

/**
 * What the body of a player does, by UT2004's rules.
 *
 * It has two channels: the first moves the whole body, the second all from the spine upwards while it has something to do. On the first
 * UT2004's engine itself plays what fits the movement, one sequence at a time and never a mixture of directions; the script of the
 * player's class plays on both as it does there (StartFiring, AnimEnd, SetAnimAction with its taunts and dodges, PlayTakeHit). It also
 * hears of what the animations come to on their way: that is what makes a footstep.
 *
 * The rules of the engine's part are measured with CamVeh (Docs/UE2Look.md): which sequence there is at which speed and direction, how
 * fast it goes, how long the body goes over into it, and what interrupts it. Everything is in units of UE2 and seconds of the game.
 */
class OPENUT2K4_API FArenaPawnAnim final : public USPresentation::IBody, public FGCObject
{
public:
	struct FChannel
	{
		FName Name;
		const UAnimSequence* Sequence = nullptr;
		int32 NumFrames = 1;
		float FrameRate = 30.f;
		/** A share of the sequence, whose last frame is at 1 - 1 / NumFrames. Below 0 the body still goes over from its last pose to the first frame. */
		float Frame = 0.f;
		/** Shares in a second, and how many it is below 0. */
		float Rate = 0.f, TweenRate = 0.f;
		bool bLoop = false;
		/** False: it has come to its end, and holds the last frame; scripts still hear of it, with a rate of 0. */
		bool bPlaying = false;
		/** Counts up with every sequence that starts. */
		uint32 Serial = 0;
		/** Its events are told up to there. */
		float Told = -1.f;

		/** Seconds of the sequence, and how much of the pose is it already. */
		float GetTime() const { return FMath::Max(Frame, 0.f) * NumFrames / FrameRate; }
		float GetShare() const { return Frame < 0.f ? FMath::Clamp(1.f + Frame * NumFrames, 0.f, 1.f) : 1.f; }
	};

	/**
	 * How the body turns with the look (Pawn.bDoTorsoTwist), in UE2's units of rotation, 65536 all round. The feet of who stands stay where
	 * they are while he looks around; the body turns above them, a third each in SpineBone1, SpineBone2 and HeadBone, and is bent by a
	 * quarter of the look up or down in each of them. When it is turned by more than 60 degrees the feet step round.
	 */
	struct FTorso
	{
		/** Pawn.SmoothViewYaw, SmoothViewPitch: they follow the look, which for others on a server comes in steps. */
		int32 Yaw = 0, Pitch = 0;
		/** Pawn.FootRot. */
		int32 Feet = 0;
		/** Pawn.FootTurning, FootStill. */
		bool bSteps = false, bStands = false;
		/** Pawn.TurnDir: 1 to the right, -1 to the left. */
		int32 Way = 0;
		/** So far the body is turned against the feet (Pawn.SetTwistLook), and so far the feet against the pawn itself. */
		int32 Twist = 0, Stance = 0;
	};

	/**
	 * The animations of a model ("Animations/HumanMaleA/BipedMaleA_"). False: it has no idle or running ones for that skeleton.
	 * Kind: UT2004's class, if it is no player's; what that class doesn't name it doesn't have.
	 */
	bool SetAnims(const FString& InPrefix, const USkeleton* InSkeleton, const FString& Kind = FString());
	void Tick(AArenaCharacter& Pawn, float DeltaSeconds);
	/** It carries a big gun, or a rifle (WeaponAttachment.bHeavy). */
	void SetHeavy(bool bInHeavy) { bHeavy = bInHeavy; }
	/** A dodge from a wall: the script's, but the game's own movement does it here. Direction: in the world. */
	void DodgeOff(const AArenaCharacter& Pawn, const FVector& Direction);
	/** Actor.Physics, as the client knows it: of others on a server it doesn't that they swim. For it they fly, and are seen that way. */
	static uint8 GetPhysics(const AArenaCharacter& Pawn);
	/** It dies where no ragdoll can take over. Push: which way it falls, in the world. */
	void Die(const AArenaCharacter& Pawn, const FVector& Push);
	/** Pawn.SetAnimAction of a monster: it does that, unless it is about something that nothing may interrupt. */
	bool Act(const AArenaCharacter& Pawn, FName Sequence);
	/**
	 * Actor.SimAnim, as a server sends it for whoever has bReplicateAnimations: once each time that something else is played. Measured with
	 * CamSim between UT2004's own programs: from there on it goes by itself, and hears of no end but the server's.
	 */
	void Take(FName Sequence, bool bLoop, uint8 Rate, uint8 Frame, uint8 TweenRate);
	/** Its script has given the animations other names. */
	void Relearn(const AArenaCharacter& Pawn);
	/** From here on only what its script says. */
	void End() { bOver = true; }

	/** Forwards, back, left, right: where one goes at that velocity, as he sees it himself (X forwards, Y to the right). */
	static int32 GetWay(const FVector& Velocity);
	/** 0, 1. */
	const FChannel& GetChannel(int32 Index) const { return Channels[Index]; }
	/** How much of the second one there is, and from which bone upwards. */
	float GetUpperAlpha() const;
	FName GetUpperBone() const { return UpperBone; }
	const FTorso& GetTorso() const { return Torso; }
	/** The bones that turn: Pawn.RootBone, SpineBone1, SpineBone2, HeadBone. */
	const FName* GetTorsoBones() const { return Names.Torso; }

	/** True when it comes to its last frame, which a loop does each time. */
	static bool Advance(FChannel& Channel, float Seconds, TArray<const FArenaAnimNotify*, TInlineAllocator<4>>& OutEvents);

	// USPresentation::IBody
	virtual bool Play(int32 Channel, FName Sequence, float Rate, float Tween, bool bLoop) override;
	virtual void Stop(bool bAllButBase) override;
	virtual void Blend(int32 Channel, float Alpha, float In, float Out, FName Bone) override;
	virtual void BlendTo(int32 Channel, float Alpha, float Seconds) override;
	virtual void SetFrame(int32 Channel, float Frame, bool bIsNumber) override;
	virtual bool Has(FName Sequence) const override { return Find(Sequence) != nullptr; }
	/** Null: the model has none of that name. */
	const UAnimSequence* GetSequence(FName Name) const { const FFound* const Found = Find(Name); return Found ? Found->Sequence.Get() : nullptr; }
	virtual bool IsPlaying(int32 Channel) const override { return Channel >= 0 && Channel < 2 && Channels[Channel].bPlaying; }
	virtual void GetParams(int32 Channel, FName& OutSequence, float& OutFrame, float& OutRate) const override;

	// FGCObject
	virtual void AddReferencedObjects(FReferenceCollector& Collector) override;
	virtual FString GetReferencerName() const override { return TEXT("FArenaPawnAnim"); }

private:
	struct FFound
	{
		TObjectPtr<const UAnimSequence> Sequence;
		int32 NumFrames = 1;
		float FrameRate = 30.f;
	};
	/** The names of what the engine plays: Pawn.MovementAnims (forwards, back, left, right) ... */
	struct FNames
	{
		FName Run[4], Walk[4], Crouch[4], Swim[4], Air[4], Takeoff[4], Land[4], Dodge[4], WallDodge[4];
		FName AirStill, TakeoffStill, IdleCrouch, IdleSwim, IdleRest, IdleHeavy, IdleRifle, IdleChat;
		/** Left, right. */
		FName Turn[2], CrouchTurn[2];
		FName Torso[4] = { TEXT("Bip01"), TEXT("Bip01 Spine1"), TEXT("Bip01 Spine2"), TEXT("Bip01 Head") };
		/** Of its class: what the sequences are made for. */
		float GroundSpeed = 440.f, WalkingPct = 0.4f, CrouchedPct = 0.4f;
	};
	/** The state of the pawn. Velocity: as it sees it (X forwards, Y to the right). */
	struct FMotion
	{
		FVector Velocity = FVector::ZeroVector;
		float GroundSpeed = 440.f;
		uint8 Physics = 1;
		bool bCrouched = false, bWalking = false, bTyping = false;
		double Now = 0.0;
		/** Where it looks, in UE2's units of rotation; of the pitch the pawn only knows the high byte (Pawn.ViewPitch). */
		int32 Yaw = 0, Pitch = 0;
	};

	const FFound* Find(FName Sequence) const;
	/** Starts it anew. False: there is none of that name. */
	bool Start(int32 Channel, FName Sequence, float Rate, float Tween, bool bLoop);
	void ReadNames();
	/** What stands for the pawn in the scripts just now. */
	FUSObject* FindScript(const AArenaCharacter& Pawn);
	/** How it stands, by its script (Pawn.IdleWeaponAnim). */
	FName GetStand() const;
	/** The engine's part. bLooped: the first channel has just come to its last frame. */
	void Move(const FMotion& Motion, bool bLooped);
	void Turn(const FMotion& Motion, float Seconds);
	bool IsWaiting() const;
	void SetWaiting(bool bWaits);

	FString Prefix;
	TWeakObjectPtr<const USkeleton> Skeleton;
	mutable TMap<FName, FFound> Sequences;
	/** Only known while it is needed. */
	FUSObject* Script = nullptr;
	FNames Names;
	/** Whose they are. */
	const FUSClass* NamesOf = nullptr;
	FChannel Channels[2];
	FTorso Torso;

	/** Of the second channel: AnimBlendParams, AnimBlendToAlpha. */
	float Alpha = 0.f, AlphaGoal = 0.f, AlphaRate = 0.f, FadeIn = 0.f;
	FName UpperBone;

	bool bHeavy = false, bIdle = false, bWasOnGround = true, bOver = false;
	/** One of a class of its own; the engine animates its movement (Pawn.bPhysicsAnimUpdate); its body turns with the look (bDoTorsoTwist). */
	bool bOwnKind = false, bMoves = true, bTwists = true;
	/** Pawn.bWaitForAnim, as long as no script keeps it. */
	bool bWaits = false;
	/** Since then it stands there without having done anything (Pawn.IdleTime). */
	double IdleSince = 0.0;
};
