#include "ArenaPawnAnim.h"

#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "ArenaArt.h"
#include "ArenaCharacter.h"
#include "ArenaCharacterMovement.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaScriptEffects.h"
#include "ArenaUE2World.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "OpenUT2k4.h"
#include "UScript/ArenaUScript.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptRuntime.h"

namespace ArenaPawnAnimLocal
{
	/** Slower than that a pawn stands (units/s), and in the air it does not matter which way it goes. */
	constexpr double Stands = 50.0, FallsStraight = 141.0;
	/** Cosine of the angle up to which it goes forwards or back, not sideways: measured between 33.8 and 35.7 degrees. */
	constexpr double Straight = 0.82;
	/** Who leaves the ground so much faster than he can run dodges. */
	constexpr double DodgeSpeed = 1.25;
	/** Its steps are made for a pawn that is faster than it is. */
	constexpr double StepSpeed = 1.1;
	/** So long the body goes over into the next animation, and so long until it stands still. */
	constexpr float Tween = 0.1f, IdleTween = 0.25f;
	/** Who does nothing for so long lets his gun hang. */
	constexpr double RestsAfter = 5.0;
	/** What nobody has seen for so long just goes on with what it did last, and its steps too. */
	constexpr double Unseen = 1.0;
	/** Slower than that (squared) the feet stand still while the body turns. */
	constexpr double FeetStand = 1000.0;
	/** The body follows the look by so much of what is missing in a second. */
	constexpr float FollowsYaw = 15.f, FollowsPitch = 5.f;
	/** So far the body turns until the feet step round, so far it stays turned meanwhile, and with so little left they stop (units). */
	constexpr int32 StepsFrom = 10922, StepsAt = 10000, StepsTo = 2048;
	/** So fast they step round (units/s), once the look has come to rest. */
	constexpr float StepsRound = 16384.f;

	int32 Wrap(int32 Angle) { return int32(int16(uint16(uint32(Angle)))); }

	/** By whole units, but at least one: that is why the original comes to rest at all. */
	int32 Follow(int32 From, int32 To, float PerSecond, float Seconds)
	{
		const int32 Left = Wrap(To - From);
		return Left == 0 ? From : Wrap(From + FMath::Sign(Left) * FMath::Max(1, int32(FMath::Abs(Left) * FMath::Min(PerSecond * Seconds, 1.f))));
	}

	enum EPhysics : uint8 { Walking = 1, Falling = 2, Swimming = 3, Flying = 4, Ladder = 11 };
}

void FArenaPawnAnim::AddReferencedObjects(FReferenceCollector& Collector)
{
	for (TPair<FName, FFound>& Pair : Sequences)
	{
		Collector.AddReferencedObject(Pair.Value.Sequence);
	}
}

bool FArenaPawnAnim::SetAnims(const FString& InPrefix, const USkeleton* InSkeleton, const FString& Kind)
{
	FUSClass* const Its = Kind.IsEmpty() || !ArenaUScript::EnsureRuntime() ? nullptr : FUSRuntime::Get().FindClass(Kind);
	FUSObject* const Defaults = Its && Its->EnsureLoaded() ? Its->GetDefaultObject() : nullptr;
	const TGuardValue<FUSObject*> Known(Script, Defaults);
	bOwnKind = Defaults != nullptr;
	bMoves = !Defaults || USValues::Read<uint32>(Defaults, TEXT("bPhysicsAnimUpdate"), 1u) != 0;
	bTwists = !Defaults || USValues::Read<uint32>(Defaults, TEXT("bDoTorsoTwist"), 0u) != 0;
	Prefix = InPrefix;
	Skeleton = InSkeleton;
	Sequences.Reset();
	for (FChannel& Channel : Channels)
	{
		const uint32 Serial = Channel.Serial + 1;
		Channel = FChannel();
		Channel.Serial = Serial;
	}
	Alpha = AlphaGoal = AlphaRate = 0.f;
	bIdle = bOver = false;
	bWasOnGround = true;
	Torso = FTorso();
	NamesOf = Its;
	ReadNames();
	// (what is of a class of its own and moves by its script or the server alone needs none for running)
	if ((bMoves && !Find(Names.Run[0])) || (!bOwnKind && (!Find(Names.IdleRifle) || !Find(Names.Run[1]) || !Find(Names.Run[2]) || !Find(Names.Run[3]))))
	{
		Prefix.Reset();
		return false;
	}
	// (xPawn.AssignInitialPose; who has never been seen stays that way, as one's own body does. What moves by its script alone hears that it is over)
	Start(0, Names.Run[0], 0.f, 0.f, false);
	Channels[0].bPlaying = !bMoves;
	return true;
}

const FArenaPawnAnim::FFound* FArenaPawnAnim::Find(FName Sequence) const
{
	if (Prefix.IsEmpty() || Sequence.IsNone())
	{
		return nullptr;
	}
	FFound* Found = Sequences.Find(Sequence);
	if (!Found)
	{
		Found = &Sequences.Add(Sequence);
		const UAnimSequence* Its = ArenaArt::Load<UAnimSequence>(Prefix + Sequence.ToString());
		if (Its && Skeleton.IsValid() && Its->GetSkeleton() != Skeleton)
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("PawnAnim: %s uses skeleton %s, not %s - skipped"), *Its->GetPathName(), *GetNameSafe(Its->GetSkeleton()), *Skeleton->GetName());
			Its = nullptr;
		}
		if (const UArenaRuntimeAnimSequence* Own = Cast<UArenaRuntimeAnimSequence>(Its))
		{
			Found->NumFrames = Own->GetNumFrames();
			Found->FrameRate = Own->GetFrameRate();
		}
		else if (Its)
		{
			Found->FrameRate = FMath::Max(float(Its->GetSamplingFrameRate().AsDecimal()), 1.f);
			Found->NumFrames = FMath::Max(FMath::RoundToInt32(Its->GetPlayLength() * Found->FrameRate) + 1, 1);
		}
		Found->Sequence = Its;
	}
	return Found->Sequence ? Found : nullptr;
}

void FArenaPawnAnim::ReadNames()
{
	const auto Read = [this](const TCHAR* Property, int32 Index, const TCHAR* Default)
	{
		// (a server's monster looks like a player here: its own animations are none that this model has)
		const FName Its = Script ? USValues::ReadAt<FName>(Script, Property, Index) : NAME_None;
		return !Its.IsNone() && Find(Its) ? Its : bOwnKind ? NAME_None : FName(Default);
	};
	const auto Four = [&Read](FName* Out, const TCHAR* Property, const TCHAR* F, const TCHAR* B, const TCHAR* L, const TCHAR* R)
	{
		const TCHAR* const Defaults[] = { F, B, L, R };
		for (int32 i = 0; i < 4; ++i)
		{
			Out[i] = Read(Property, i, Defaults[i]);
		}
	};
	Four(Names.Run, TEXT("MovementAnims"), TEXT("RunF"), TEXT("RunB"), TEXT("RunL"), TEXT("RunR"));
	Four(Names.Walk, TEXT("WalkAnims"), TEXT("WalkF"), TEXT("WalkB"), TEXT("WalkL"), TEXT("WalkR"));
	Four(Names.Crouch, TEXT("CrouchAnims"), TEXT("CrouchF"), TEXT("CrouchB"), TEXT("CrouchL"), TEXT("CrouchR"));
	Four(Names.Swim, TEXT("SwimAnims"), TEXT("SwimF"), TEXT("SwimB"), TEXT("SwimL"), TEXT("SwimR"));
	Four(Names.Air, TEXT("AirAnims"), TEXT("JumpF_Mid"), TEXT("JumpB_Mid"), TEXT("JumpL_Mid"), TEXT("JumpR_Mid"));
	Four(Names.Takeoff, TEXT("TakeoffAnims"), TEXT("JumpF_Takeoff"), TEXT("JumpB_Takeoff"), TEXT("JumpL_Takeoff"), TEXT("JumpR_Takeoff"));
	Four(Names.Land, TEXT("LandAnims"), TEXT("JumpF_Land"), TEXT("JumpB_Land"), TEXT("JumpL_Land"), TEXT("JumpR_Land"));
	Four(Names.Dodge, TEXT("DodgeAnims"), TEXT("DodgeF"), TEXT("DodgeB"), TEXT("DodgeL"), TEXT("DodgeR"));
	Four(Names.WallDodge, TEXT("WallDodgeAnims"), TEXT("WallDodgeF"), TEXT("WallDodgeB"), TEXT("WallDodgeL"), TEXT("WallDodgeR"));
	Names.AirStill = Read(TEXT("AirStillAnim"), 0, TEXT("Jump_Mid"));
	Names.TakeoffStill = Read(TEXT("TakeoffStillAnim"), 0, TEXT("Jump_Takeoff"));
	Names.IdleCrouch = Read(TEXT("IdleCrouchAnim"), 0, TEXT("Crouch"));
	Names.IdleSwim = Read(TEXT("IdleSwimAnim"), 0, TEXT("Swim_Tread"));
	Names.IdleRest = Read(TEXT("IdleRestAnim"), 0, TEXT("Idle_Rest"));
	Names.IdleHeavy = Read(TEXT("IdleHeavyAnim"), 0, TEXT("Idle_Biggun"));
	Names.IdleRifle = Read(TEXT("IdleRifleAnim"), 0, TEXT("Idle_Rifle"));
	Names.IdleChat = Read(TEXT("IdleChatAnim"), 0, TEXT("idle_chat"));
	Names.Turn[0] = Read(TEXT("TurnLeftAnim"), 0, TEXT("TurnL"));
	Names.Turn[1] = Read(TEXT("TurnRightAnim"), 0, TEXT("TurnR"));
	Names.CrouchTurn[0] = Read(TEXT("CrouchTurnLeftAnim"), 0, TEXT("Crouch_TurnL"));
	Names.CrouchTurn[1] = Read(TEXT("CrouchTurnRightAnim"), 0, TEXT("Crouch_TurnR"));
	static const TCHAR* const TorsoBones[] = { TEXT("RootBone"), TEXT("SpineBone1"), TEXT("SpineBone2"), TEXT("HeadBone") };
	for (int32 i = 0; i < 4; ++i)
	{
		const FName Bone = Script ? USValues::Read<FName>(Script, TorsoBones[i]) : NAME_None;
		Names.Torso[i] = Bone.IsNone() ? FNames().Torso[i] : Bone;
	}
	const FUSObject* Class = Script && Script->Class ? Script->Class->GetDefaultObject() : nullptr;
	Names.GroundSpeed = FMath::Max(USValues::Read<float>(Class, TEXT("GroundSpeed"), 440.f), 1.f);
	Names.WalkingPct = FMath::Max(USValues::Read<float>(Class, TEXT("WalkingPct"), 0.4f), 0.01f);
	Names.CrouchedPct = FMath::Max(USValues::Read<float>(Class, TEXT("CrouchedPct"), 0.4f), 0.01f);
}

FUSObject* FArenaPawnAnim::FindScript(const AArenaCharacter& Pawn)
{
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(&Pawn);
	FUSObject* Its = Effects ? Effects->GetPawn(Pawn) : nullptr;
	if (Its && Its->Class != NamesOf)
	{
		const TGuardValue<FUSObject*> Now(Script, Its);
		NamesOf = Its->Class;
		ReadNames();
	}
	return Its;
}

FName FArenaPawnAnim::GetStand() const
{
	const FName Its = bOwnKind && Script ? USValues::Read<FName>(Script, TEXT("IdleWeaponAnim")) : NAME_None;
	return Find(Its) ? Its : bHeavy && !bOwnKind ? Names.IdleHeavy : Names.IdleRifle;
}

bool FArenaPawnAnim::IsWaiting() const
{
	return Script ? USValues::Read<uint32>(Script, TEXT("bWaitForAnim")) != 0 : bWaits;
}

void FArenaPawnAnim::SetWaiting(bool bNow)
{
	bWaits = bNow;
	USValues::Put<uint32>(Script, TEXT("bWaitForAnim"), bNow ? 1u : 0u);
}

bool FArenaPawnAnim::Start(int32 Channel, FName Sequence, float Rate, float TweenTime, bool bLoop)
{
	const FFound* Its = Find(Sequence);
	if (!Its)
	{
		return false;
	}
	FChannel& C = Channels[Channel];
	C.Name = Sequence;
	C.Sequence = Its->Sequence;
	C.NumFrames = Its->NumFrames;
	C.FrameRate = Its->FrameRate;
	C.Rate = Rate * C.FrameRate / C.NumFrames;
	C.Frame = TweenTime > 0.f ? -1.f / C.NumFrames : 0.f;
	C.TweenRate = TweenTime > 0.f ? 1.f / (C.NumFrames * TweenTime) : 0.f;
	C.bLoop = bLoop;
	C.bPlaying = true;
	C.Told = -1.f;
	++C.Serial;
	return true;
}

bool FArenaPawnAnim::Advance(FChannel& C, float Seconds, TArray<const FArenaAnimNotify*, TInlineAllocator<4>>& OutEvents)
{
	if (!C.bPlaying)
	{
		return false;
	}
	if (C.Frame < 0.f)
	{
		if (C.TweenRate <= 0.f)
		{
			return false; // (a server's: it stays on its way there)
		}
		const float Left = -C.Frame / C.TweenRate;
		if (Seconds < Left)
		{
			C.Frame += Seconds * C.TweenRate;
			return false;
		}
		Seconds -= Left;
		C.Frame = 0.f;
	}
	if (C.Rate <= 0.f)
	{
		C.bPlaying = false; // (TweenAnim: that was all)
		return true;
	}
	const UArenaRuntimeAnimSequence* Own = Cast<UArenaRuntimeAnimSequence>(C.Sequence);
	const auto Tell = [&C, Own, &OutEvents](float To)
	{
		for (int32 i = 0; Own && i < Own->UE2Notifies.Num(); ++i)
		{
			const float At = Own->UE2Notifies[i].Time * C.FrameRate / C.NumFrames;
			if (At > C.Told && At <= To)
			{
				OutEvents.Add(&Own->UE2Notifies[i]);
			}
		}
		C.Told = To;
	};
	const float Last = 1.f - 1.f / C.NumFrames;
	float To = C.Frame + Seconds * C.Rate;
	bool bAtLast = C.Told < Last && To >= Last;
	if (!C.bLoop)
	{
		C.bPlaying = To < Last;
		To = FMath::Min(To, Last);
	}
	else if (To >= 1.f)
	{
		Tell(1.f);
		C.Told = -1.f;
		To = FMath::Fmod(To, 1.f);
		bAtLast |= To >= Last;
	}
	Tell(To);
	C.Frame = To;
	return bAtLast;
}

int32 FArenaPawnAnim::GetWay(const FVector& Velocity)
{
	const double Forwards = Velocity.X / FMath::Max(Velocity.Size2D(), 1.0);
	return Forwards > ArenaPawnAnimLocal::Straight ? 0 : Forwards < -ArenaPawnAnimLocal::Straight ? 1 : Velocity.Y < 0.0 ? 2 : 3;
}

void FArenaPawnAnim::Move(const FMotion& Motion, bool bLooped)
{
	using namespace ArenaPawnAnimLocal;
	const double Speed = Motion.Velocity.Size2D();
	const int32 Way = GetWay(Motion.Velocity);
	const bool bInAir = Motion.Physics == Falling || Motion.Physics == Flying || Motion.Physics == Ladder;
	const bool bLands = !bInAir && !bWasOnGround, bLeaves = bInAir && bWasOnGround;
	bWasOnGround = !bInAir;
	if (bInAir || Motion.Physics == Swimming || Speed >= Stands)
	{
		bIdle = false;
	}
	if (IsWaiting())
	{
		if (Channels[0].bPlaying)
		{
			return; // (it dodges, or lands: nothing interrupts that but the script)
		}
		SetWaiting(false);
	}
	const auto Change = [this](FName To, float TweenTime, bool bLoop)
	{
		return (Channels[0].Name == To && (Channels[0].bPlaying || !bLoop)) || Start(0, To, 1.f, TweenTime, bLoop);
	};
	if (bInAir)
	{
		const bool bRises = Motion.Velocity.Z > 0.0 || (Motion.Velocity.Z == 0.0 && Motion.Physics != Falling);
		if (bLeaves && bRises && Speed > DodgeSpeed * Motion.GroundSpeed)
		{
			SetWaiting(Start(0, Names.Dodge[Way], 1.f, Tween, false));
			return;
		}
		const bool bStraight = Speed < FallsStraight;
		Change(bRises ? (bStraight ? Names.TakeoffStill : Names.Takeoff[Way]) : bStraight ? Names.AirStill : Names.Air[Way], Tween, false);
	}
	else if (Motion.Physics == Swimming)
	{
		Change(Speed < Stands ? Names.IdleSwim : Names.Swim[Way], Tween, true);
	}
	else if (bLands)
	{
		SetWaiting(Start(0, Names.Land[Speed < Stands ? 0 : Way], 1.f, Tween, false));
	}
	else if (Speed >= Stands)
	{
		const FName* Set = Motion.bCrouched ? Names.Crouch : Motion.bWalking ? Names.Walk : Names.Run;
		if (Change(Set[Way], Tween, true))
		{
			const double Meant = Names.GroundSpeed * (Motion.bCrouched ? Names.CrouchedPct : Motion.bWalking ? Names.WalkingPct : 1.f);
			FChannel& C = Channels[0];
			C.Rate = float(Speed / (StepSpeed * Meant)) * C.FrameRate / C.NumFrames;
		}
	}
	else if (const FName* const Steps = Motion.bCrouched ? Names.CrouchTurn : Names.Turn; Torso.bSteps)
	{
		bIdle = false;
		Change(Steps[Torso.Way > 0 ? 1 : 0], Tween, true);
	}
	else if (!bIdle && !bLooped && Channels[0].bPlaying && (Channels[0].Name == Steps[0] || Channels[0].Name == Steps[1]))
	{
		// (the last step is made to its end)
	}
	else
	{
		const bool bStops = !bIdle;
		if (bStops)
		{
			bIdle = true;
			IdleSince = Motion.Now;
			USValues::Put<float>(Script, TEXT("IdleTime"), float(Motion.Now));
		}
		// (the script knows better: whoever shoots does not rest)
		const double Since = Script ? double(USValues::Read<float>(Script, TEXT("IdleTime"))) : IdleSince;
		const FName Stand = GetStand();
		const bool bCrouches = Channels[0].Name == Names.IdleCrouch;
		if (Motion.bCrouched)
		{
			if (!bCrouches || !Channels[0].bPlaying)
			{
				Start(0, Names.IdleCrouch, 1.f, Tween, true);
			}
		}
		else if (bStops || bCrouches || !Channels[0].bPlaying || (bLooped && Channels[0].bLoop))
		{
			const FName Next = bStops ? Stand : Motion.bTyping ? Names.IdleChat : Motion.Now - Since > RestsAfter && !Names.IdleRest.IsNone() ? Names.IdleRest : Stand;
			if (Channels[0].Name != Next || !Channels[0].bPlaying)
			{
				Start(0, Next, 1.f, IdleTween, true);
			}
		}
	}
}

void FArenaPawnAnim::Turn(const FMotion& Motion, float Seconds)
{
	using namespace ArenaPawnAnimLocal;
	FTorso& T = Torso;
	T.Yaw = Follow(T.Yaw, Motion.Yaw, FollowsYaw, Seconds);
	T.Pitch = Follow(T.Pitch, Motion.Pitch, FollowsPitch, Seconds);
	const bool bStands = Motion.Physics == Walking && Motion.Velocity.SizeSquared() < FeetStand;
	if (bStands && !T.bStands)
	{
		T.bSteps = false;
		T.Yaw = T.Feet = Wrap(Motion.Yaw);
	}
	else if (!bStands && T.bStands)
	{
		T.bSteps = true; // (who starts to run brings his feet round, too)
	}
	T.bStands = bStands;
	T.Twist = Wrap(T.Yaw - T.Feet);
	const int32 Far = FMath::Abs(T.Twist), Side = FMath::Sign(T.Twist);
	if (T.bSteps)
	{
		if (Far > StepsAt)
		{
			T.Twist = Side * StepsAt;
			T.Feet = Wrap(T.Yaw - T.Twist);
		}
		else if (Far > StepsTo)
		{
			T.Feet = Wrap(T.Feet + Side * int32(StepsRound * Seconds));
		}
		else
		{
			T.bSteps = false;
		}
	}
	else if (bStands && Far > StepsFrom)
	{
		T.bSteps = true;
		T.Way = Side;
	}
	if (!bStands && !T.bSteps)
	{
		T.Twist = 0;
	}
	T.Stance = Wrap(T.Yaw - T.Twist - Motion.Yaw);
}

uint8 FArenaPawnAnim::GetPhysics(const AArenaCharacter& Pawn)
{
	using namespace ArenaPawnAnimLocal;
	const UCharacterMovementComponent* Movement = Pawn.GetCharacterMovement();
	return !Movement || Movement->MovementMode == MOVE_None ? 0 : Movement->IsFalling() ? Falling : Movement->IsFlying() ? Flying : Movement->IsSwimming() ? Swimming : Walking;
}

void FArenaPawnAnim::Tick(AArenaCharacter& Pawn, float DeltaSeconds)
{
	using namespace ArenaPawnAnimLocal;
	const USkeletalMeshComponent* Mesh = Pawn.GetMesh();
	if (Prefix.IsEmpty() || !Mesh || Mesh->bPauseAnims)
	{
		return;
	}
	UArenaScriptEffects* Effects = UArenaScriptEffects::Get(&Pawn);
	const TGuardValue<FUSObject*> Known(Script, FindScript(Pawn));
	const float Seconds = FMath::Clamp(DeltaSeconds, 0.f, 0.25f);

	TArray<const FArenaAnimNotify*, TInlineAllocator<4>> Events;
	bool bAtLast[2];
	for (int32 i = 0; i < 2; ++i)
	{
		bAtLast[i] = Advance(Channels[i], Seconds, Events);
	}
	Alpha = AlphaRate > 0.f ? FMath::FInterpConstantTo(Alpha, AlphaGoal, Seconds, AlphaRate) : Alpha;

	const double Now = Pawn.GetWorld()->GetTimeSeconds();
	if (!bOver && !Pawn.IsDead())
	{
		// (the net play pawn's box never turns: its body does)
		const FRotator Heading(0.0, Pawn.GetMovementYaw(), 0.0);
		const int32 Yaw = Wrap(FMath::RoundToInt32(Heading.Yaw * 65536.0 / 360.0));
		if (const FRotator Lies(Pawn.GetBodyPitch(), FRotator::NormalizeAxis(Heading.Yaw - Pawn.GetActorRotation().Yaw), 0.0);
			!Pawn.IsRiding() && !Mesh->GetRelativeRotation().Equals(Lies, 0.001))
		{
			Pawn.GetMesh()->SetRelativeRotation(Lies);
		}
		const UArenaCharacterMovement* Movement = Cast<UArenaCharacterMovement>(Pawn.GetCharacterMovement());
		if (Pawn.IsRiding())
		{
			Channels[0].bPlaying = false; // (what sits in the vehicle is another body)
			Channels[0].Name = NAME_None;
			bWasOnGround = true;
			Torso = FTorso();
			Torso.Yaw = Yaw;
		}
		else if (Movement && Now - UArenaScriptEffects::GetLastSeen(Pawn) <= Unseen)
		{
			FMotion Motion;
			Motion.Velocity = Heading.UnrotateVector(Pawn.GetVelocity()) / ArenaUE2World::Scale;
			Motion.GroundSpeed = Pawn.IsRemote() ? Names.GroundSpeed : Pawn.GetGroundSpeed();
			Motion.Physics = GetPhysics(Pawn);
			Motion.bCrouched = Pawn.bIsCrouched;
			Motion.bWalking = Movement->bUE2Walking;
			Motion.bTyping = Pawn.bIsTyping;
			Motion.Now = Now;
			Motion.Yaw = Yaw;
			Motion.Pitch = Wrap(Pawn.GetViewPitch() << 8);
			if (Script)
			{
				USProps().Physics.Set<uint8>(Script, Motion.Physics);
				USProps().Velocity.Set<FUSVector>(Script, USUnits::ToUE2(Pawn.GetVelocity()));
				if (bOwnKind && !Pawn.IsRemote())
				{
					USProps().Acceleration.Set<FUSVector>(Script, USUnits::ToUE2(Movement->GetCurrentAcceleration()));
				}
				USValues::Put<uint32>(Script, TEXT("bIsCrouched"), Motion.bCrouched ? 1u : 0u);
				USValues::Put<uint32>(Script, TEXT("bIsIdle"), bIdle ? 1u : 0u);
				USValues::Put<FName>(Script, TEXT("IdleWeaponAnim"), GetStand());
			}
			if (bMoves)
			{
				Move(Motion, bAtLast[0]);
			}
			if (bTwists)
			{
				Turn(Motion, Seconds);
			}
		}
	}
	if (Effects)
	{
		// (who looks out of his own eyes hears himself step by how his view bobs, xPawn.PlayFootStep)
		const bool bOwnEyes = Pawn.IsLocallyControlled() && Pawn.IsPlayerControlled() && Pawn.IsViewedInFirstPerson();
		for (int32 i = 0; i < Events.Num() && !bOwnEyes; ++i)
		{
			if (!Pawn.OnBodyEvent(*Events[i]))
			{
				Effects->TellPawn(Pawn, *Events[i], bOwnKind);
			}
		}
		for (int32 i = 0; i < 2; ++i)
		{
			if (bAtLast[i])
			{
				if (i == 0 && !bMoves && !Channels[0].bPlaying)
				{
					SetWaiting(false); // (Move does it for the others)
				}
				Effects->RunPawn(Pawn, TEXT("AnimEnd"), [i](FUSParms& Parms) { Parms.Int(i); });
				Pawn.OnBodyAnimEnd(i);
			}
		}
	}
	else if (bAtLast[1])
	{
		BlendTo(1, 0.f, 0.12f);
	}
	if (!Effects)
	{
		for (int32 i = 0; i < Events.Num(); ++i)
		{
			Pawn.OnBodyEvent(*Events[i]);
		}
		if (bAtLast[0])
		{
			Pawn.OnBodyAnimEnd(0);
		}
	}
}

bool FArenaPawnAnim::Act(const AArenaCharacter& Pawn, FName Sequence)
{
	const TGuardValue<FUSObject*> Known(Script, FindScript(Pawn));
	// (Monster.SetAnimAction; what it waits for may have been cut off by a pose that comes to no end)
	if ((IsWaiting() && Channels[0].bPlaying) || !Start(0, Sequence, 1.f, ArenaPawnAnimLocal::Tween, false))
	{
		return false;
	}
	SetWaiting(true);
	return true;
}

void FArenaPawnAnim::Take(FName Sequence, bool bLoop, uint8 Rate, uint8 Frame, uint8 TweenRate)
{
	if (!Start(0, Sequence, float(int32(Rate) - 124) / 31.f, 0.f, bLoop))
	{
		return;
	}
	// (measured: rates of 0.5, 0.7, 1, 1.2, 2 and 2.5 are 139, 145, 155, 161, 186 and 201. The way there the server writes as four times
	// what it does of the sequence in a second, but the client takes it for four times what it does of a frame: it goes over more slowly)
	FChannel& C = Channels[0];
	C.Frame = float(int32(Frame) - 127) / 127.f;
	C.TweenRate = TweenRate / 4.f / C.NumFrames;
	C.bPlaying = C.Frame < 0.f ? C.TweenRate > 0.f : C.Rate > 0.f;
	C.Told = C.Frame;
}

void FArenaPawnAnim::Relearn(const AArenaCharacter& Pawn)
{
	const TGuardValue<FUSObject*> Known(Script, FindScript(Pawn));
	ReadNames();
}

void FArenaPawnAnim::DodgeOff(const AArenaCharacter& Pawn, const FVector& Direction)
{
	const TGuardValue<FUSObject*> Known(Script, FindScript(Pawn));
	SetWaiting(Start(0, Names.WallDodge[GetWay(FRotator(0.0, Pawn.GetMovementYaw(), 0.0).UnrotateVector(Direction) * 100.0)], 1.f, ArenaPawnAnimLocal::Tween, false));
}

void FArenaPawnAnim::Die(const AArenaCharacter& Pawn, const FVector& Push)
{
	static const FName Deaths[] = { TEXT("DeathF"), TEXT("DeathB"), TEXT("DeathL"), TEXT("DeathR") };
	bOver = true;
	Alpha = AlphaGoal = 0.f;
	Start(0, Deaths[GetWay(FRotator(0.0, Pawn.GetMovementYaw(), 0.0).UnrotateVector(Push) * 100.0)], 1.f, 0.2f, false);
}

float FArenaPawnAnim::GetUpperAlpha() const
{
	const FChannel& C = Channels[1];
	float Share = C.Sequence ? Alpha : 0.f;
	// (measured: over that share of the sequence, each time a loop begins, too)
	if (FadeIn > 0.f)
	{
		Share *= FMath::Clamp(C.Frame / FadeIn, 0.f, 1.f);
	}
	return Share;
}

bool FArenaPawnAnim::Play(int32 Channel, FName Sequence, float Rate, float TweenTime, bool bLoop)
{
	if (Channel < 0 || Channel > 1)
	{
		return Has(Sequence);
	}
	FChannel& C = Channels[Channel];
	if (bLoop && C.bLoop && C.bPlaying && C.Name == Sequence)
	{
		C.Rate = Rate * C.FrameRate / C.NumFrames; // (it goes on)
		return true;
	}
	return Start(Channel, Sequence, Rate, TweenTime, bLoop);
}

void FArenaPawnAnim::Stop(bool bAllButBase)
{
	Channels[1].bPlaying = false;
	Alpha = AlphaGoal = 0.f;
	if (!bAllButBase)
	{
		Channels[0].bPlaying = false;
	}
}

void FArenaPawnAnim::Blend(int32 Channel, float InAlpha, float In, float Out, FName Bone)
{
	if (Channel == 1)
	{
		Alpha = AlphaGoal = InAlpha;
		AlphaRate = 0.f;
		FadeIn = In;
		UpperBone = Bone.IsNone() ? UpperBone : Bone;
	}
}

void FArenaPawnAnim::BlendTo(int32 Channel, float InAlpha, float Seconds)
{
	if (Channel == 1)
	{
		AlphaGoal = InAlpha;
		AlphaRate = Seconds > 0.f ? FMath::Abs(InAlpha - Alpha) / Seconds : 0.f;
		Alpha = Seconds > 0.f ? Alpha : InAlpha;
	}
}

void FArenaPawnAnim::SetFrame(int32 Channel, float Frame, bool bIsNumber)
{
	if (Channel == 0 || Channel == 1)
	{
		FChannel& C = Channels[Channel];
		C.Frame = C.Told = FMath::Clamp(bIsNumber ? Frame / C.NumFrames : Frame, 0.f, 1.f);
	}
}

void FArenaPawnAnim::GetParams(int32 Channel, FName& OutSequence, float& OutFrame, float& OutRate) const
{
	if (Channel == 0 || Channel == 1)
	{
		const FChannel& C = Channels[Channel];
		OutSequence = C.Name;
		OutFrame = C.Frame;
		OutRate = C.bPlaying ? C.Rate : 0.f;
	}
}
