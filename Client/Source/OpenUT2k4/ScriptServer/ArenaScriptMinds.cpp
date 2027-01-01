// The script game server: those whom the computer leads. How they walk, what they see and hear. See ArenaScriptMinds.h.

#include "ArenaScriptMinds.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaScriptProps.h"
#include "ArenaScriptServer.h"
#include "../UScript/UScriptRuntime.h"

namespace USMinds
{
	enum : uint8 { PHYS_None, PHYS_Walking, PHYS_Falling, PHYS_Swimming, PHYS_Flying, PHYS_Spider = 9, PHYS_Ladder = 11, PHYS_Karma = 13 };
	/** How near a controller has to look to where it is told (FinishRotation). */
	constexpr int32 TurnedEnough = 2000;
	/** A move may take as long as it would at this share of the pawn's speed, and half a second more; one who walks is given more. */
	constexpr float Leisure = 0.3f, WalkingLeisure = 0.6f, MoreTime = 0.5f;
	/** So long goes a move to another pawn, before the script thinks again. */
	constexpr float ToPawnTime = 1.2f;
	constexpr float LookEvery = 0.2f;

	template <typename T> T Read(const FUSObject& O, const TCHAR* Name, T Default = T()) { return USValues::Read<T>(&O, Name, Default); }
	bool Flag(const FUSObject& O, const TCHAR* Name) { return USValues::Read<uint32>(&O, Name) != 0; }
	void SetFlag(FUSObject& O, const TCHAR* Name, bool b) { USValues::Put<uint32>(&O, Name, b ? 1u : 0u); }
	FVector Vec(const FUSObject& O, const TCHAR* Name) { return USValues::Read<FUSVector>(&O, Name).ToFVector(); }
	void SetVec(FUSObject& O, const TCHAR* Name, const FVector& V) { USValues::Put<FUSVector>(&O, Name, FUSVector(V)); }
	FUSObject* Live(FUSObject* O) { return O && !O->IsPendingKill() ? O : nullptr; }
	FUSObject* PawnOf(const FUSObject& Mind) { return Live(USProps().ControllerPawn.Get<FUSObject*>(const_cast<FUSObject*>(&Mind))); }
	uint8 PhysicsOf(const FUSObject& O) { return USProps().Physics.Get<uint8>(const_cast<FUSObject*>(&O)); }
	bool IsKind(const FUSObject* O, const TCHAR* Class) { return O && O->IsA(FName(Class)); }

	/** Asks for an event that the script may have turned off (Disable). False: nobody answers. */
	bool Ask(FUSObject& Whom, const TCHAR* Event, TFunctionRef<void(FUSParms&)> Fill, bool* OutAnswer = nullptr)
	{
		FUSFunction* const F = Whom.IsPendingKill() || !USVM::IsProbing(&Whom, FName(Event)) ? nullptr : USVM::FindFunction(&Whom, FName(Event));
		if (!F)
		{
			return false;
		}
		FUSParms Parms(F);
		Fill(Parms);
		Parms.Call(&Whom);
		if (OutAnswer)
		{
			*OutAnswer = Parms.ReturnBool();
		}
		return true;
	}
	void Tell(FUSObject& Whom, const TCHAR* Event) { Ask(Whom, Event, [](FUSParms&) {}); }

	float SpeedOf(FUSObject& Pawn)
	{
		const FUSEngineProps& E = USProps();
		switch (PhysicsOf(Pawn))
		{
		case PHYS_Flying: return E.AirSpeed.Get<float>(&Pawn);
		case PHYS_Swimming: return E.WaterSpeed.Get<float>(&Pawn);
		default: return E.GroundSpeed.Get<float>(&Pawn);
		}
	}
	bool GoesOnGround(const FUSObject& Pawn)
	{
		const uint8 Physics = PhysicsOf(Pawn);
		return Physics == PHYS_Walking || Physics == PHYS_Falling || Physics == PHYS_None || Physics == PHYS_Karma;
	}
	double Gravity(const FUSObject& O)
	{
		FUSObject* const Volume = USProps().PhysicsVolume.Get<FUSObject*>(const_cast<FUSObject*>(&O));
		const double Z = Volume ? USProps().Gravity.Get<FUSVector>(Volume).Z : -950.0;
		return Z < -1.0 ? -Z : 950.0;
	}
}

using namespace USMinds;

// =============================================================================================
// Moves
// =============================================================================================

float FArenaScriptMinds::TimeFor(FUSObject& Pawn, double Distance, bool bWalk) const
{
	const float Speed = SpeedOf(Pawn) * (bWalk ? WalkingLeisure * Read<float>(Pawn, TEXT("WalkingPct"), 0.5f) : Leisure * FMath::Max(Read<float>(Pawn, TEXT("MaxDesiredSpeed"), 1.f), 0.01f));
	if (PhysicsOf(Pawn) == PHYS_Karma)
	{
		return 2.5f + float(Distance) / FMath::Max(Speed * 0.7f, 1.f);
	}
	return MoreTime + float(Distance) / FMath::Max(Speed, 1.f);
}

bool FArenaScriptMinds::Begin(FUSObject& Mind, const FVector& Place, FUSObject* Target, FUSObject* View, float Offset, bool bStrafe, bool bWalk)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn)
	{
		return false;
	}
	FUSObject* const Before = Live(Read<FUSObject*>(Mind, TEXT("MoveTarget")));
	USValues::Put<FUSObject*>(&Mind, TEXT("MoveTarget"), Target);
	const FVector To = Target ? P.At(*Target) : Place;
	SetVec(Mind, TEXT("Destination"), To);
	SetFlag(Mind, TEXT("bAdjusting"), false);
	SetFlag(Mind, TEXT("bPreparingMove"), false);
	SetFlag(*Pawn, TEXT("bIsWalking"), bWalk);
	USValues::Put<float>(Pawn, TEXT("DesiredSpeed"), Read<float>(*Pawn, TEXT("MaxDesiredSpeed"), 1.f));
	USValues::Put<float>(Pawn, TEXT("DestinationOffset"), Target ? Offset : 0.f);
	USValues::Put<float>(Pawn, TEXT("NextPathRadius"), 0.f);
	USValues::Put<float>(Pawn, TEXT("SerpentineDist"), 0.f);
	USValues::Put<float>(Pawn, TEXT("SerpentineTime"), 999.f);
	USValues::Put<FUSObject*>(&Mind, TEXT("Focus"), View ? View : Target);
	if (!View && !Target)
	{
		SetVec(Mind, TEXT("FocalPoint"), To);
	}
	const bool bToPawn = Target && P.IsPawn(*Target);
	const double Far = FVector::Dist(To, P.At(*Pawn));
	USValues::Put<float>(&Mind, TEXT("MoveTimer"), bToPawn ? ToPawnTime : TimeFor(*Pawn, Far, bWalk));

	// ---- the way it takes among the map's points ----
	FUSObject* Path = nullptr;
	if (Target && IsKind(Target, TEXT("NavigationPoint")))
	{
		ReadNodes();
		FUSObject* const Anchor = Live(Read<FUSObject*>(*Pawn, TEXT("Anchor")));
		for (FUSObject* const From : { Anchor && Server.HasReached(*Pawn, *Anchor, true) ? Anchor : nullptr, Before && Before != Target && Server.HasReached(*Pawn, *Before, true) ? Before : nullptr })
		{
			const int32* const Its = From && !Path ? Of.Find(From) : nullptr;
			for (int32 i = 0; Its && i < Nodes[*Its].Num; ++i)
			{
				const FSpec& Spec = Specs[Nodes[*Its].First + i];
				if (Nodes[Spec.To].Its == Target)
				{
					Path = Spec.Its;
					SetVec(Mind, TEXT("CurrentPathDir"), (P.At(*Target) - P.At(*From)).GetSafeNormal());
					break;
				}
			}
		}
	}
	USValues::Put<FUSObject*>(&Mind, TEXT("CurrentPath"), Path);
	if (Path)
	{
		// where it goes on after that
		FUSObject* Then = nullptr;
		const int32* const Its = USValues::ReadAt<FUSObject*>(&Mind, TEXT("RouteCache"), 0) == Target ? Of.Find(Target) : nullptr;
		FUSObject* const Second = Its ? USValues::ReadAt<FUSObject*>(&Mind, TEXT("RouteCache"), 1) : nullptr;
		for (int32 i = 0; Second && i < Nodes[*Its].Num; ++i)
		{
			if (Nodes[Specs[Nodes[*Its].First + i].To].Its == Second)
			{
				Then = Specs[Nodes[*Its].First + i].Its;
			}
		}
		USValues::Put<FUSObject*>(&Mind, TEXT("NextRoutePath"), Then);

		const bool bForced = Flag(*Path, TEXT("bForced"));
		const FBody Body = BodyOf(*Pawn);
		if (Read<int32>(*Path, TEXT("CollisionRadius")) < Body.Radius || Read<int32>(*Path, TEXT("CollisionHeight")) < Body.Height)
		{
			Ask(Mind, TEXT("PrepareForMove"), [&](FUSParms& Parms) { Parms.Object(Target).Object(Path); });
		}
		if ((Flag(*Target, TEXT("bSpecialMove")) || (bForced && Flag(*Target, TEXT("bSpecialForced")))) && Live(Pawn))
		{
			bool bWaits = false;
			Ask(*Target, TEXT("SuggestMovePreparation"), [&](FUSParms& Parms) { Parms.Object(Pawn); }, &bWaits);
			if (!Live(PawnOf(Mind)))
			{
				return true;
			}
			if (bWaits)
			{
				SetFlag(Mind, TEXT("bPreparingMove"), true);
				E.Acceleration.Set<FUSVector>(Pawn, FUSVector());
				return true;
			}
		}

		// ---- in curves along it ----
		const float Room = Read<int32>(*Path, TEXT("CollisionRadius")) - P.CollisionRadius.Get(Pawn);
		if (bStrafe && !bForced && Room > 0.f && !Flag(*Target, TEXT("bForceNoStrafing")) && Pawn == PawnOf(Mind))
		{
			const FVector Along = Vec(Mind, TEXT("CurrentPathDir"));
			const FUSObject* const Start = Read<FUSObject*>(*Path, TEXT("Start"));
			const FVector Back = Start ? (P.At(*Start) - P.At(*Pawn)).GetSafeNormal() : FVector::ZeroVector;
			const double Lies = Back | Along;
			float Wide = FMath::Min(Room, 4.f * P.CollisionRadius.Get(Pawn)) * (0.5f + FMath::FRand());
			if (Lies < -0.9)
			{
				// (past its beginning already: straight on for a while)
				USValues::Put<float>(Pawn, TEXT("SerpentineTime"), 0.8f);
			}
			else
			{
				const double Straight = FMath::Abs(Lies);
				Wide *= Straight > 0.5 ? float(4.0 * Straight * (1.0 - Straight)) : 1.f;
				SetVec(*Pawn, TEXT("SerpentineDir"), Back);
				USValues::Put<float>(Pawn, TEXT("SerpentineTime"), 0.f);
			}
			USValues::Put<float>(Pawn, TEXT("SerpentineDist"), Wide);
		}
	}
	else
	{
		USValues::Put<FUSObject*>(&Mind, TEXT("NextRoutePath"), nullptr);
	}
	if (Target && FMath::FRand() < Read<float>(Mind, TEXT("DodgeToGoalPct")))
	{
		Tell(Mind, TEXT("MayDodgeToMoveTarget"));
	}
	FUSObject* const Now = PawnOf(Mind);
	if (Now && !HasArrived(Mind, *Now, Target ? MoveToward : MoveTo))
	{
		Steer(Mind, *Now, Target ? MoveToward : MoveTo, 0.f);
	}
	// (measured: also one who is there already takes a step for it)
	return Now != nullptr;
}

bool FArenaScriptMinds::HasArrived(FUSObject& Mind, FUSObject& Pawn, int32 Action) const
{
	const FArenaServerProps& P = ServerProps();
	FUSObject* const Target = Action == MoveToward ? Live(Read<FUSObject*>(Mind, TEXT("MoveTarget"))) : nullptr;
	if (Target && !P.IsPawn(*Target))
	{
		return Server.HasReached(Pawn, *Target, true);
	}
	const FVector Off = (Target ? P.At(*Target) : Vec(Mind, TEXT("Destination"))) - P.At(Pawn);
	float Near = P.CollisionRadius.Get(&Pawn);
	if (Target)
	{
		// (measured with ranges from 0 to 200)
		const float Range = Read<float>(Pawn, TEXT("MeleeRange"));
		Near = Near + P.CollisionRadius.Get(Target) + FMath::Max(FMath::Min(Range, 1.5f * Near), 0.8f * Range) + Read<float>(Pawn, TEXT("DestinationOffset"));
	}
	if (Off.SizeSquared2D() >= FMath::Square(Near))
	{
		return false;
	}
	return GoesOnGround(Pawn) || FMath::Abs(Off.Z) < P.CollisionHeight.Get(&Pawn) + (Target ? P.CollisionHeight.Get(Target) : 0.f);
}

void FArenaScriptMinds::Weave(FUSObject& Mind, FUSObject& Pawn, FVector& InOutWay, float DeltaSeconds)
{
	const FArenaServerProps& P = ServerProps();
	const float Wide = Read<float>(Pawn, TEXT("SerpentineDist"));
	float Time = Read<float>(Pawn, TEXT("SerpentineTime"));
	const FUSObject* const Path = Read<FUSObject*>(Mind, TEXT("CurrentPath"));
	const FUSObject* const Start = Path ? Read<FUSObject*>(*Path, TEXT("Start")) : nullptr;
	if (Wide <= 0.f || !Start)
	{
		return;
	}
	if (FVector::Dist(P.At(Pawn), Vec(Mind, TEXT("Destination"))) < 2.0 * Wide)
	{
		USValues::Put<float>(&Pawn, TEXT("SerpentineDist"), 0.f);
		USValues::Put<float>(&Pawn, TEXT("SerpentineTime"), 999.f);
		return;
	}
	if (Time > 0.f)
	{
		Time = FMath::Max(Time - DeltaSeconds, 0.f);
		USValues::Put<float>(&Pawn, TEXT("SerpentineTime"), Time);
	}
	// (how far it is off the straight line)
	const FVector Along = Vec(Mind, TEXT("CurrentPathDir"));
	const FVector From = P.At(Pawn) - P.At(*Start);
	const FVector Off = From - Along * (From | Along);
	FVector Side = Vec(Pawn, TEXT("SerpentineDir"));
	if (Time <= 0.f || Time > 5000.f)
	{
		if ((Off | Side) > 0.0 && Off.Size() > Wide)
		{
			Side = FVector::CrossProduct(Along, FVector::UpVector).GetSafeNormal() * (FMath::RandBool() ? 1.0 : -1.0);
			SetVec(Pawn, TEXT("SerpentineDir"), Side);
			USValues::Put<float>(&Pawn, TEXT("SerpentineDist"), FMath::FRand() * (Read<int32>(*Path, TEXT("CollisionRadius")) - P.CollisionRadius.Get(&Pawn)));
			USValues::Put<float>(&Pawn, TEXT("SerpentineTime"), 9999.f);
			Time = 9999.f;
		}
		InOutWay = (InOutWay + Side * (Time > 0.f ? 0.2 : 1.0)).GetSafeNormal();
	}
}

void FArenaScriptMinds::Steer(FUSObject& Mind, FUSObject& Pawn, int32 Action, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const uint8 Physics = PhysicsOf(Pawn);
	if (Physics == PHYS_Karma)
	{
		Drive(Mind, Pawn, DeltaSeconds);
		return;
	}
	if (Physics == PHYS_Falling)
	{
		return; // (in the air it goes as it left the ground)
	}
	const bool bAdjusting = Flag(Mind, TEXT("bAdjusting"));
	const FVector Off = Vec(Mind, bAdjusting ? TEXT("AdjustLoc") : TEXT("Destination")) - P.At(Pawn);
	const bool bLevel = Physics == PHYS_Walking || Physics == PHYS_None;
	FVector Way = bLevel ? Off.GetSafeNormal2D() : Off.GetSafeNormal();
	if (!bAdjusting && Action == MoveToward)
	{
		Weave(Mind, Pawn, Way, DeltaSeconds);
		if (bLevel)
		{
			Way = Way.GetSafeNormal2D();
		}
	}
	E.Acceleration.Set<FUSVector>(&Pawn, FUSVector(Way * Read<float>(Pawn, TEXT("AccelRate"))));
	// (it comes to a place slowly enough not to run past it)
	const double Speed = E.Velocity.Get<FUSVector>(&Pawn).ToFVector().Size();
	if ((bAdjusting ? Physics == PHYS_Flying : Action == MoveTo) && Speed > 200.0 && Off.Size() < 1.4 * DeltaSeconds * Speed)
	{
		USValues::Put<float>(&Pawn, TEXT("DesiredSpeed"), FMath::Min(float(200.0 / Speed), Read<float>(Pawn, TEXT("MaxDesiredSpeed"), 1.f)));
	}
}

bool FArenaScriptMinds::IsMoving(const FUSObject& Mind)
{
	return Mind.StateFrame && (Mind.StateFrame->LatentAction == MoveTo || Mind.StateFrame->LatentAction == MoveToward);
}

/*
 * How the original's bots drive (measured on ONS-Torlan and ONS-Dria: every step of theirs in five kinds of vehicles, 9,800 in all; what follows gives the same
 * throttle and steering in 99.6 % of those with wheels, all of the tank's and 99.4 % of the hover bike's). Directions are level, in the vehicle's frame.
 */
void FArenaScriptMinds::Drive(FUSObject& Mind, FUSObject& Vehicle, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FLife& Life = Lives.FindOrAdd(&Mind);
	// (measured: who drives has the place it looks at in FocalPoint, 2061 of 2062 ticks; on foot it stays what script made it. What
	// FocusLead does here is not measured, it was 0)
	if (const FUSObject* const Focus = Live(Read<FUSObject*>(Mind, TEXT("Focus"))))
	{
		SetVec(Mind, TEXT("FocalPoint"), P.At(*Focus));
	}
	const bool bMoving = IsMoving(Mind), bAdjusting = bMoving && Flag(Mind, TEXT("bAdjusting")), bFollowsLook = Flag(Vehicle, TEXT("bFollowLookDir"));
	const FVector Velocity = E.Velocity.Get<FUSVector>(&Vehicle).ToFVector();
	const FQuat Yaw = FRotator(0.0, USUnits::FromUE2(E.Rotation.Get<FUSRotator>(&Vehicle)).Yaw, 0.0).Quaternion();
	FVector Off = Vec(Mind, bAdjusting ? TEXT("AdjustLoc") : TEXT("Destination")) - P.At(Vehicle);
	if (!bFollowsLook && !bAdjusting)
	{
		// (measured, moving and standing: what turns its gun by itself steers to its MoveTarget, also after the move, and goes straight on without one; what
		// does not looks where it goes, so it steers to what it looks at)
		if (!Flag(Vehicle, TEXT("bSeparateTurretFocus")))
		{
			Off = Vec(Mind, TEXT("FocalPoint")) - P.At(Vehicle);
		}
		else if (const FUSObject* const Goal = Live(Read<FUSObject*>(Mind, TEXT("MoveTarget"))))
		{
			Off = P.At(*Goal) - P.At(Vehicle);
		}
		else
		{
			Off = Yaw.RotateVector(FVector::XAxisVector) * 1000.0;
		}
	}
	const FVector To = Yaw.UnrotateVector(FVector(Off.X, Off.Y, 0.0)), Goes = Yaw.UnrotateVector(FVector(Velocity.X, Velocity.Y, 0.0));
	const double Far = FMath::Max(To.Size(), 1.0), Speed = Velocity.Size();
	const FVector Way = To / Far;
	const auto Set = [&Vehicle](const TCHAR* Name, double Value) { USValues::Put<float>(&Vehicle, Name, float(Value)); };
	const bool bFlies = Flag(Vehicle, TEXT("bCanFly"));

	// ---- it gets nowhere: after a second the move is given up, and so is every other for the next second ----
	// (measured: a second later it is either still stuck and counted once more, or not at all any longer. One that does not push at all, as a tank that turns on
	// the spot, is never stuck)
	const auto SinceStuck = [this, &Vehicle]() { return Server.TimeSeconds - Read<float>(Vehicle, TEXT("StuckTime")); };
	if (Speed >= 100.0 || Read<float>(Vehicle, TEXT("Throttle")) == 0.f)
	{
		Set(TEXT("ThrottleTime"), Server.TimeSeconds);
	}
	if (SinceStuck() > 1.f)
	{
		if (Server.TimeSeconds - Read<float>(Vehicle, TEXT("ThrottleTime")) > 1.f)
		{
			const uint8 Times = Read<uint8>(Vehicle, TEXT("StuckCount"));
			USValues::Put<uint8>(&Vehicle, TEXT("StuckCount"), uint8(FMath::Min(Times + 1, 255))); // (after more than three its driver gets out: SquadAI.CheckVehicle)
			Set(TEXT("StuckTime"), Server.TimeSeconds);
		}
		else if (bMoving)
		{
			USValues::Put<uint8>(&Vehicle, TEXT("StuckCount"), 0);
		}
	}
	const bool bStuck = Read<uint8>(Vehicle, TEXT("StuckCount")) > 0 && SinceStuck() <= 1.f;
	if (bStuck && bMoving)
	{
		USValues::Put<float>(&Mind, TEXT("MoveTimer"), -1.f);
	}

	if (bFollowsLook)
	{
		// ---- what glides or flies pushes where it wants to go, against its drift ----
		FVector Push = Way;
		const FVector Drift = Goes - Way * (Goes | Way);
		if (const double Aside = Drift.Size(); Aside > 100.0)
		{
			Push = (Way - Drift / (Aside < 400.0 ? Far : FMath::Min(Aside, Far))).GetSafeNormal();
		}
		if (Push.X > 0.98)
		{
			Push = FVector::XAxisVector;
		}
		Push.X *= FMath::Min(1.0, 2.0 * Far / FMath::Max(Speed, 1.0));
		if (bFlies && Off.Z > Far)
		{
			Push = FVector::ZeroVector; // (straight up first)
		}
		Set(TEXT("Throttle"), Push.X);
		Set(TEXT("Steering"), -Push.Y);
		const bool bLook = Server.TimeSeconds >= Life.NextLookOut;
		const auto Free = [this, &Vehicle](const FVector& By)
		{
			FUSServerGame::FHit Hit;
			const FVector From = ServerProps().At(Vehicle);
			return !Server.TraceLevel(&Vehicle, From, From + By, FVector::ZeroVector, Hit);
		};
		if (bFlies)
		{
			// (it looks twice a second how high it is)
			if (bLook)
			{
				Life.NextLookOut = Server.TimeSeconds + 0.5f;
				Life.bLow = !Free(FVector(0.0, 0.0, -4500.0));
			}
			if (Server.TimeSeconds <= Read<float>(Vehicle, TEXT("VehicleMovingTime")))
			{
				return; // (ONSAttackCraft.Dodge)
			}
			const FUSObject* const Target = Live(Read<FUSObject*>(Mind, TEXT("MoveTarget")));
			const bool bOverGround = !Target || !IsKind(Target, TEXT("FlyingPathNode"));
			// (how it comes off the ground is not measured in detail: about a quarter of a second at full power)
			if (Off.Z > 0.0 || (Speed < 130.0 && !Free(FVector(0.0, 0.0, -1.5 * P.CollisionHeight.Get(&Vehicle)))))
			{
				Set(TEXT("Rise"), 1.0);
				return;
			}
			const double Sinks = Off.Z > -70.0 ? 0.0 : bOverGround && Life.bLow && Far > 150.0 && Off.Z < -500.0 ? -49.5 : Off.Z;
			Set(TEXT("Rise"), FMath::Clamp((Sinks - Velocity.Z) / 50.0, -1.0, 1.0));
		}
		else if (Flag(Vehicle, TEXT("bScriptedRise")) && bLook)
		{
			// (it jumps over what is in its way, five looks a second. What exactly it looks for is not measured)
			Life.NextLookOut = Server.TimeSeconds + 0.2f;
			Set(TEXT("AIMoveCheckTime"), Server.TimeSeconds);
			const FVector Ahead = FVector(Off.X, Off.Y, 0.0).GetSafeNormal() * FMath::Min(Far, FMath::Max(0.5 * Speed, 200.0));
			Set(TEXT("Rise"), Free(Ahead) ? 0.0 : 1.0);
		}
		return;
	}

	// ---- wheels and tracks steer as far as they can, or not at all ----
	const double Turns = Way.X < 0.98 ? (Way.Y > 0.0 ? -1.0 : 1.0) : 0.0;
	Set(TEXT("Rise"), 0.0);
	if (Turns == 0.0)
	{
		// (measured: only when it points where it should its DesiredRotation is its own, so FinishRotation waits for that)
		USValues::Put<FUSRotator>(&Vehicle, TEXT("DesiredRotation"), FUSRotator(0, E.Rotation.Get<FUSRotator>(&Vehicle).Yaw & 65535, 0));
	}
	if (Flag(Vehicle, TEXT("bTurnInPlace")))
	{
		const bool bBack = bStuck && Turns != 0.0; // (measured: as those with wheels, below)
		Set(TEXT("Throttle"), bBack ? -1.0 : !bMoving || Way.X < 0.9 ? 0.0 : 1.0);
		Set(TEXT("Steering"), bBack ? -Turns : Turns);
		return;
	}
	if (!bMoving && Turns == 0.0)
	{
		Life.bBacks = false;
		Set(TEXT("Throttle"), 0.0);
		Set(TEXT("Steering"), 0.0);
		return;
	}
	Life.bBacks = Way.X < (Life.bBacks ? 0.3 : 0.0);
	if (Life.bBacks || (bStuck && Turns != 0.0))
	{
		// (measured: also for a second after it got stuck)
		Set(TEXT("Throttle"), -1.0);
		Set(TEXT("Steering"), Way.Y < 0.0 ? -1.0 : 1.0);
		return;
	}
	// (too fast for the bend: it brakes with the handbrake)
	const bool bFast = Speed > 490.0;
	Set(TEXT("Throttle"), bFast && Way.X < 0.7 ? 0.0 : 1.0);
	Set(TEXT("Steering"), Turns);
	Set(TEXT("Rise"), bFast && Way.X < 0.9 ? 1.0 : 0.0);
}

bool FArenaScriptMinds::IsOver(FUSObject& Mind, int32 Action, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn)
	{
		return true;
	}
	switch (Action)
	{
	case MoveTo: case MoveToward:
	{
		FUSObject* const Target = Action == MoveToward ? Live(Read<FUSObject*>(Mind, TEXT("MoveTarget"))) : nullptr;
		if (Action == MoveToward && !Target)
		{
			return true;
		}
		if (Flag(Mind, TEXT("bPreparingMove")))
		{
			// (it waits for a lift; as long as that one is on its way nothing is lost)
			E.Acceleration.Set<FUSVector>(Pawn, FUSVector());
			if (Read<FUSObject*>(Mind, TEXT("PendingMover")))
			{
				USValues::Put<float>(&Mind, TEXT("MoveTimer"), FMath::Max(Read<float>(Mind, TEXT("MoveTimer")), 0.f) + DeltaSeconds);
			}
			return Read<float>(Mind, TEXT("MoveTimer")) < 0.f;
		}
		if (Read<float>(Mind, TEXT("MoveTimer")) < 0.f)
		{
			SetFlag(Mind, TEXT("bAdjusting"), false);
			return true;
		}
		if (Target)
		{
			// (one that moves is followed)
			SetVec(Mind, TEXT("Destination"), P.At(*Target));
		}
		if (Flag(Mind, TEXT("bAdjusting")))
		{
			if ((Vec(Mind, TEXT("AdjustLoc")) - P.At(*Pawn)).SizeSquared2D() < FMath::Square(P.CollisionRadius.Get(Pawn)))
			{
				SetFlag(Mind, TEXT("bAdjusting"), false);
			}
		}
		else if (HasArrived(Mind, *Pawn, Action))
		{
			if (Target && IsKind(Target, TEXT("NavigationPoint")))
			{
				USValues::Put<FUSObject*>(Pawn, TEXT("Anchor"), Target);
				USValues::Put<FUSObject*>(Pawn, TEXT("LastAnchor"), Target);
				USValues::Put<float>(Pawn, TEXT("LastValidAnchorTime"), Server.TimeSeconds);
			}
			return true;
		}
		Steer(Mind, *Pawn, Action, DeltaSeconds);
		return false;
	}
	case FinishRotation:
	{
		const int32 Off = (Read<FUSRotator>(*Pawn, TEXT("DesiredRotation")).Yaw - E.Rotation.Get<FUSRotator>(Pawn).Yaw) & 65535;
		if (FMath::Min(Off, 65536 - Off) < TurnedEnough)
		{
			return true;
		}
		// (measured with bikes and raptors in 24 directions: to the west half, it is also over at once when its number is below that of where it points)
		const int32 Wants = Read<FUSRotator>(*Pawn, TEXT("DesiredRotation")).Yaw & 65535;
		return PhysicsOf(*Pawn) == PHYS_Karma && Wants >= 32768 && Wants < (E.Rotation.Get<FUSRotator>(Pawn).Yaw & 65535);
	}
	case WaitForLanding:
	{
		FLife& Life = Lives.FindOrAdd(&Mind);
		if (PhysicsOf(*Pawn) != PHYS_Falling)
		{
			Life.Falls = 0.f;
			return true;
		}
		if ((Life.Falls += DeltaSeconds) > 4.f)
		{
			Life.Falls = 0.f;
			Tell(Mind, TEXT("LongFall"));
		}
		return false;
	}
	case WaitToSeeEnemy:
	{
		FUSObject* const Enemy = Live(Read<FUSObject*>(Mind, TEXT("Enemy")));
		if (!Enemy)
		{
			return true;
		}
		const int32 Off = (Read<FUSRotator>(*Pawn, TEXT("DesiredRotation")).Yaw - E.Rotation.Get<FUSRotator>(Pawn).Yaw) & 65535;
		return FMath::Min(Off, 65536 - Off) < TurnedEnough && SeesAny(Mind, *Enemy);
	}
	default:
		return true;
	}
}

void FArenaScriptMinds::Before(FUSObject& Mind, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	USValues::Put<float>(&Mind, TEXT("MoveTimer"), Read<float>(Mind, TEXT("MoveTimer")) - DeltaSeconds);
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn)
	{
		return;
	}
	E.Rotation.Set<FUSRotator>(&Mind, [&]
	{
		FUSRotator Its = E.Rotation.Get<FUSRotator>(Pawn);
		if (GoesOnGround(*Pawn))
		{
			// (its body stays upright, its view does not)
			Its.Pitch = Read<FUSRotator>(*Pawn, TEXT("DesiredRotation")).Pitch;
			if (const FVector To = Vec(Mind, TEXT("FocalPoint")); true)
			{
				const FUSObject* const Focus = Live(Read<FUSObject*>(Mind, TEXT("Focus")));
				const FVector Off = (Focus ? ServerProps().At(*Focus) : To) - ServerProps().At(*Pawn);
				Its.Pitch = Off.IsNearlyZero() ? 0 : USUnits::ToUE2(Off.Rotation()).Pitch;
			}
		}
		return Its;
	}());
	if (const float Due = Read<float>(Mind, TEXT("WarningDelay")); Due > 0.f && Server.TimeSeconds > Due)
	{
		USValues::Put<float>(&Mind, TEXT("WarningDelay"), 0.f);
		if (Live(Read<FUSObject*>(Mind, TEXT("WarningProjectile"))))
		{
			Tell(Mind, TEXT("DelayedWarning"));
		}
	}
	if (Mind.IsPendingKill() || PawnOf(Mind) != Pawn)
	{
		return;
	}
	if (FUSObject* const Watched = Live(Read<FUSObject*>(Mind, TEXT("MonitoredPawn"))))
	{
		const FVector At = ServerProps().At(*Watched);
		const float Far = Read<float>(Mind, TEXT("MonitorMaxDistSq"));
		if (E.Health.Get<int32>(Watched) <= 0 || FVector::DistSquared(At, Vec(Mind, TEXT("MonitorStartLoc"))) > Far || FVector::DistSquared(At, ServerProps().At(*Pawn)) > Far)
		{
			Tell(Mind, TEXT("MonitoredPawnAlert"));
		}
	}
}

void FArenaScriptMinds::Turn(FUSObject& Pawn, FUSObject& Mind, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const FUSObject* const Focus = Live(Read<FUSObject*>(Mind, TEXT("Focus")));
	FVector To = Focus ? P.At(*Focus) : Vec(Mind, TEXT("FocalPoint"));
	if (Focus)
	{
		To += E.Velocity.Get<FUSVector>(const_cast<FUSObject*>(Focus)).ToFVector() * Read<float>(Mind, TEXT("FocusLead"));
	}
	const FVector Off = To - P.At(Pawn);
	FUSRotator Is = E.Rotation.Get<FUSRotator>(&Pawn);
	FUSRotator Rate = Read<FUSRotator>(Pawn, TEXT("RotationRate"));
	const bool bTilts = !GoesOnGround(Pawn) && PhysicsOf(Pawn) != PHYS_Ladder;
	const bool bPilot = PhysicsOf(Pawn) == PHYS_Flying && Read<float>(Pawn, TEXT("MinFlySpeed"), 0.f) > 0.f;
	FVector Look = Off;
	if (const float Least = PhysicsOf(Pawn) == PHYS_Flying ? Read<float>(Pawn, TEXT("MaxRotation"), 0.f) : 0.f; Least > 0.f)
	{
		// (Pawn.MaxRotation, "minimum dot product of movement direction and rotation vector": too far to the side, it points where it flies)
		const FVector Goes = E.Velocity.Get<FUSVector>(&Pawn).ToFVector();
		if (!Goes.IsNearlyZero() && (Off.IsNearlyZero() || (!Focus && To.IsZero()) || (Goes.GetSafeNormal() | Off.GetSafeNormal()) < Least))
		{
			Look = Goes;
		}
	}
	FUSRotator Wanted = Read<FUSRotator>(Pawn, TEXT("DesiredRotation"));
	if (!Look.IsNearlyZero() && (Focus || !To.IsZero() || bPilot))
	{
		const FUSRotator Looks = USUnits::ToUE2(Look.Rotation());
		Wanted.Pitch = Looks.Pitch & 65535;
		Wanted.Yaw = Look.SizeSquared2D() > 1.0 ? Looks.Yaw & 65535 : Wanted.Yaw;
		USValues::Put<uint8>(&Pawn, TEXT("ViewPitch"), uint8(Wanted.Pitch >> 8));
		if (!bTilts && !Flag(Pawn, TEXT("bCrawler")))
		{
			Wanted.Pitch = 0;
		}
		USValues::Put<FUSRotator>(&Pawn, TEXT("DesiredRotation"), Wanted);
	}
	if (bPilot && Focus && Focus == Live(Read<FUSObject*>(Mind, TEXT("Enemy"))))
	{
		// (by its skill. Measured; in one frame of six it was its AcquisitionYawRate, 3/4 of that. When isn't known)
		Rate.Yaw = Rate.Pitch = Read<FUSRotator>(Mind, TEXT("RotationRate")).Yaw;
	}
	// (measured: far from where it wants to look it turns faster; a space fighter does not)
	const auto TurnBy = [DeltaSeconds, bPilot](int32 From, int32 Goal, int32 PerSecond)
	{
		From &= 65535;
		Goal &= 65535;
		const int32 Most = FMath::Max(FMath::RoundToInt32(FMath::Abs(PerSecond) * DeltaSeconds), bPilot ? 0 : int32((FMath::Abs(From - Goal) & 32767) * 2.f * DeltaSeconds));
		int32 Off16 = (Goal - From) & 65535;
		Off16 = Off16 > 32768 ? Off16 - 65536 : Off16;
		return (From + FMath::Clamp(Off16, -Most, Most)) & 65535;
	};
	Is.Yaw = TurnBy(Is.Yaw, Wanted.Yaw, Rate.Yaw);
	Is.Pitch = bTilts || Flag(Pawn, TEXT("bCrawler")) ? TurnBy(Is.Pitch, Wanted.Pitch, Rate.Pitch) : 0;
	if (Flag(Pawn, TEXT("bRollToDesired")))
	{
		Is.Roll = TurnBy(Is.Roll, Wanted.Roll, Rate.Roll);
	}
	E.Rotation.Set<FUSRotator>(&Pawn, Is);
}

void FArenaScriptMinds::Bank(FUSObject& Pawn, const FVector& Was, float DeltaSeconds) const
{
	const FUSEngineProps& E = USProps();
	const FUSObject* const Mind = E.PawnController.Get<FUSObject*>(&Pawn);
	if (!Mind || DeltaSeconds <= 0.f || Read<float>(Pawn, TEXT("MinFlySpeed"), 0.f) <= 0.f || Flag(Pawn, TEXT("bRollToDesired")) || FArenaServerProps::Is(*Mind, ServerProps().PlayerController))
	{
		return;
	}
	// (measured on AS-MotherShip, 18,700 frames: 14 units of roll for each unit/s^2 to the side, at most half a turn; it gets there at 5 a second)
	FUSRotator Is = E.Rotation.Get<FUSRotator>(&Pawn);
	const double Yaw = FMath::DegreesToRadians(Is.Yaw * 360.0 / 65536.0);
	const FVector Gains = (E.Velocity.Get<FUSVector>(&Pawn).ToFVector() - Was) / DeltaSeconds;
	const double Leans = FMath::Clamp(14.0 * (Gains | FVector(-FMath::Sin(Yaw), FMath::Cos(Yaw), 0.0)), -32768.0, 32767.0);
	const int32 Roll = ((Is.Roll & 65535) ^ 32768) - 32768;
	Is.Roll = (Roll + FMath::TruncToInt32((Leans - Roll) * FMath::Min(5.0 * DeltaSeconds, 1.0))) & 65535;
	E.Rotation.Set<FUSRotator>(&Pawn, Is);
}

void FArenaScriptMinds::MeetsVehicle(FUSObject& Mind, const FUSObject& Vehicle)
{
	const FUSStateFrame* const Frame = Mind.StateFrame;
	const FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn || !Frame || (Frame->LatentAction != MoveTo && Frame->LatentAction != MoveToward) || Read<FUSObject*>(Mind, TEXT("MoveTarget")) == &Vehicle)
	{
		return;
	}
	// (measured with cars, bikes and raptors, 180 times: to the left by 1.2 times the vehicle's radius, or twice as far to the right, about 7 to 3
	// at random; neither bAdjustFromWalls nor MinHitWall matter, and it never jumps)
	const FVector At = ServerProps().At(*Pawn);
	const FVector Left = FVector::CrossProduct((Vec(Mind, TEXT("Destination")) - At).GetSafeNormal2D(), FVector::UpVector);
	SetVec(Mind, TEXT("AdjustLoc"), At + Left * (ServerProps().CollisionRadius.Get(&Vehicle) * (FMath::FRand() < 0.7f ? 1.2 : -2.4)));
	SetFlag(Mind, TEXT("bAdjusting"), true);
}

void FArenaScriptMinds::MeetsWall(FUSObject& Mind, const FVector& Normal)
{
	const FUSStateFrame* const Frame = Mind.StateFrame;
	if (!Frame || (Frame->LatentAction != MoveTo && Frame->LatentAction != MoveToward))
	{
		return;
	}
	const bool bAround = Mind.IsA(FName(TEXT("AIController"))) && Flag(Mind, TEXT("bAdjustFromWalls"));
	if (!bAround || !PickWallAdjust(Mind, Normal))
	{
		USValues::Put<float>(&Mind, TEXT("MoveTimer"), -1.f);
	}
}

bool FArenaScriptMinds::PickWallAdjust(FUSObject& Mind, const FVector& Normal)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn || PhysicsOf(*Pawn) == PHYS_Falling)
	{
		return false;
	}
	const FVector At = P.At(*Pawn), Extent = P.Size(*Pawn);
	const bool bGround = GoesOnGround(*Pawn);
	const FVector Off = Vec(Mind, TEXT("Destination")) - At;
	const FVector Way = bGround ? Off.GetSafeNormal2D() : Off.GetSafeNormal();
	const auto IsFree = [&](const FVector& From, const FVector& To, const FVector& Size)
	{
		FUSServerGame::FHit Hit;
		return !Server.TraceLevel(Pawn, From, To, Size, Hit);
	};
	const auto Jump = [&]
	{
		const float Up = E.JumpZ.Get<float>(Pawn);
		E.Velocity.Set<FUSVector>(Pawn, FUSVector(Way * E.GroundSpeed.Get<float>(Pawn) + FVector(0.0, 0.0, Up)));
		E.Acceleration.Set<FUSVector>(Pawn, FUSVector(Way * Read<float>(*Pawn, TEXT("AccelRate"))));
		SetFlag(Mind, TEXT("bJumpOverWall"), true);
		SetFlag(Mind, TEXT("bPlannedJump"), true);
		Server.SetPhysics(*Pawn, PHYS_Falling);
		return true;
	};
	// (measured on DM-Rankin, 1,792 walls: its rules never differ from run to run)
	const FVector Goal = At + Off;
	const bool bSeen = IsFree(At, Goal, FVector::ZeroVector);
	const double Up = FMath::Square(double(E.JumpZ.Get<float>(Pawn))) / (2.0 * Gravity(*Pawn));
	const FVector Ahead = Way * Extent.X;
	// ---- over it: only when the goal can be seen ----
	if (bSeen && bGround && Flag(*Pawn, TEXT("bCanJump")) && Up > 1.0)
	{
		const FVector Over = At + FVector(0.0, 0.0, FMath::Min(Up, 60.0));
		if (IsFree(At, Over, Extent) && IsFree(Over, Over + Ahead, Extent))
		{
			return Jump();
		}
	}
	// ---- to one side of it, further when the goal is hidden: from there it must be seen ----
	const FVector Left = FVector::CrossProduct(Way, FVector::UpVector).GetSafeNormal() * (16.0 + (bSeen ? 1.5 : 2.5) * Extent.X);
	const FVector First = (Left | Normal) >= 0.0 ? Left : -Left;
	for (const FVector& Side : { First, -First })
	{
		const FVector There = At + Side;
		// (measured: a hidden goal wants the way to it free for 0.43 of its length; fitted, 5 of 1,792 walls differ)
		const FVector Next = bSeen ? There + Ahead : There + (Goal - There) * 0.425;
		if (IsFree(There, Goal, FVector::ZeroVector) && IsFree(At, There, Extent) && IsFree(There, Next, Extent))
		{
			SetVec(Mind, TEXT("AdjustLoc"), There);
			SetFlag(Mind, TEXT("bAdjusting"), true);
			return true;
		}
	}
	return false;
}

// =============================================================================================
// Eyes and ears
// =============================================================================================

bool FArenaScriptMinds::SeesAny(FUSObject& Mind, FUSObject& Other)
{
	FUSFunction* const F = USVM::FindFunction(&Mind, TEXT("LineOfSightTo"));
	if (!F)
	{
		return false;
	}
	FUSParms Parms(F);
	Parms.Object(&Other);
	Parms.Call(&Mind);
	return Parms.ReturnBool();
}

namespace
{
	/** How far a pawn sees another, by how visible that is. */
	double SightTo(const FUSObject& Pawn, const FUSObject& Other)
	{
		return Read<float>(Pawn, TEXT("SightRadius")) * FMath::Min(Read<uint8>(Other, TEXT("Visibility")) / 128.0, 1.0);
	}
}

bool FArenaScriptMinds::CanSee(FUSObject& Mind, FUSObject& Other)
{
	const FArenaServerProps& P = ServerProps();
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn || &Other == Pawn || !Live(&Other))
	{
		return false;
	}
	if (Read<FUSObject*>(Mind, TEXT("Enemy")) != &Other)
	{
		const FVector Off = P.At(Other) - P.At(*Pawn);
		const double Far = Off.Size(), Sight = SightTo(*Pawn, Other);
		if (Far >= Sight)
		{
			return false;
		}
		const FVector Looks = USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Pawn)).Vector();
		if (Far > 0.0 && (Off | Looks) / Far < Read<float>(*Pawn, TEXT("PeripheralVision")))
		{
			return false;
		}
	}
	return SeesAny(Mind, Other);
}

void FArenaScriptMinds::Look(FUSObject& Mind, float DeltaSeconds)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn || E.Health.Get<int32>(Pawn) <= 0)
	{
		return;
	}
	float ToLook = Read<float>(Mind, TEXT("SightCounter")) - DeltaSeconds;
	const bool bLooks = ToLook < 0.f;
	if (bLooks)
	{
		ToLook = FMath::Max(ToLook + LookEvery, 0.f);
	}
	USValues::Put<float>(&Mind, TEXT("SightCounter"), ToLook);

	// ---- the enemy ----
	FLife& Life = Lives.FindOrAdd(&Mind);
	Life.ToWatch -= DeltaSeconds;
	if (FUSObject* const Enemy = Live(Read<FUSObject*>(Mind, TEXT("Enemy"))); Enemy && Life.ToWatch < 0.f && USVM::IsProbing(&Mind, TEXT("EnemyNotVisible")))
	{
		Life.ToWatch = 0.05f + 0.1f * FMath::FRand();
		if (SeesAny(Mind, *Enemy))
		{
			SetVec(Mind, TEXT("LastSeenPos"), P.At(*Enemy));
			SetVec(Mind, TEXT("LastSeeingPos"), P.At(*Pawn));
			USValues::Put<float>(&Mind, TEXT("LastSeenTime"), Server.TimeSeconds);
			SetFlag(Mind, TEXT("bEnemyInfoValid"), true);
		}
		else
		{
			Tell(Mind, TEXT("EnemyNotVisible"));
		}
	}
	if (!bLooks || Mind.IsPendingKill())
	{
		return;
	}

	// ---- the others ----
	const bool bPlayer = E.bIsPlayer.Get<uint32>(&Mind) != 0;
	const bool bPlayers = USVM::IsProbing(&Mind, TEXT("SeePlayer")), bMonsters = bPlayer && USVM::IsProbing(&Mind, TEXT("SeeMonster"));
	if (!bPlayers && !bMonsters)
	{
		return;
	}
	TArray<FUSObject*, TInlineAllocator<32>> Others;
	for (FUSObject* C = E.ControllerList.Get<FUSObject*>(Server.Level); C && Others.Num() < 1024; C = E.NextController.Get<FUSObject*>(C))
	{
		Others.Add(C);
	}
	for (FUSObject* const Other : Others)
	{
		if (Mind.IsPendingKill() || PawnOf(Mind) != Pawn)
		{
			return;
		}
		FUSObject* const Its = Other != &Mind && Live(Other) ? PawnOf(*Other) : nullptr;
		if (!Its || Its == Pawn || E.Health.Get<int32>(Its) <= 0 || Flag(*Its, TEXT("bAmbientCreature")))
		{
			continue;
		}
		const bool bIts = E.bIsPlayer.Get<uint32>(Other) != 0;
		if (bIts ? !bPlayers : !bMonsters)
		{
			continue;
		}
		if (Read<FUSObject*>(Mind, TEXT("Enemy")) != Its)
		{
			// (the farther away somebody is, the longer it takes to notice him; who isn't seen as easily above or below, longer still)
			const FVector Off = P.At(*Its) - P.At(*Pawn);
			const double Far = FMath::Max(Off.Size(), 1.0);
			double Chance = SightTo(*Pawn, *Its) / (10.0 * Far);
			if (Flag(Mind, TEXT("bSlowerZAcquire")))
			{
				Chance *= FMath::Pow(Off.Size2D() / Far, 3.0);
			}
			if (FMath::FRand() > Chance)
			{
				continue;
			}
		}
		if (CanSee(Mind, *Its))
		{
			Ask(Mind, bIts ? TEXT("SeePlayer") : TEXT("SeeMonster"), [Its](FUSParms& Parms) { Parms.Object(Its); });
		}
	}
}

void FArenaScriptMinds::Noise(FUSObject& Maker, float Loudness)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FUSObject* const By = P.IsPawn(Maker) ? &Maker : Live(E.Instigator.Get<FUSObject*>(&Maker));
	FUSObject* const Its = By ? Live(E.PawnController.Get<FUSObject*>(By)) : nullptr;
	if (!Its || E.bIsPlayer.Get<uint32>(Its) == 0)
	{
		return;
	}
	const FVector At = P.At(Maker);
	const float Now = Server.TimeSeconds;
	// ---- the same again at the same place says nothing new ----
	const TCHAR* const Slots[2][4] = { { TEXT("noise1time"), TEXT("noise1spot"), TEXT("noise1loudness"), TEXT("noise1other") }, { TEXT("noise2time"), TEXT("noise2spot"), TEXT("noise2loudness"), TEXT("noise2other") } };
	int32 Free = INDEX_NONE;
	for (int32 i = 0; i < 2; ++i)
	{
		const float Since = Now - Read<float>(*By, Slots[i][0]);
		if (Since >= 0.f && Since < 0.2f)
		{
			if (FVector::DistSquared(At, Vec(*By, Slots[i][1])) < FMath::Square(50.0) && Read<float>(*By, Slots[i][2]) >= 0.9f * Loudness)
			{
				return;
			}
		}
		else if (Free == INDEX_NONE)
		{
			Free = i;
		}
	}
	const TCHAR* const* const Slot = Slots[Free == INDEX_NONE ? (Read<float>(*By, Slots[0][0]) < Read<float>(*By, Slots[1][0]) ? 0 : 1) : Free];
	USValues::Put<float>(By, Slot[0], Now);
	SetVec(*By, Slot[1], At);
	USValues::Put<float>(By, Slot[2], Loudness);

	// (one who is invisible is quieter)
	const float Heard = Loudness * (Read<uint8>(*By, TEXT("Visibility"), 128) < 2 ? 0.3f : 1.f) * Read<float>(*By, TEXT("SoundDampening"), 1.f);
	const FUSObject* const Zone = P.GetZone(Maker);
	TArray<FUSObject*, TInlineAllocator<32>> All;
	for (FUSObject* C = E.ControllerList.Get<FUSObject*>(Server.Level); C && All.Num() < 1024; C = E.NextController.Get<FUSObject*>(C))
	{
		All.Add(C);
	}
	for (FUSObject* const Mind : All)
	{
		FUSObject* const Pawn = Live(Mind) && Mind != Its && !FArenaServerProps::Is(*Mind, P.PlayerController) ? PawnOf(*Mind) : nullptr;
		if (!Pawn || Pawn == By || !USVM::IsProbing(Mind, TEXT("HearNoise")))
		{
			continue;
		}
		const double Far = FVector::Dist(At, P.At(*Pawn));
		const double Reach = Read<float>(*Pawn, TEXT("HearingThreshold")) * FMath::Sqrt(FMath::Max(Heard * (1.f + Read<float>(*Pawn, TEXT("Alertness"))), 0.f));
		if (Far >= Reach)
		{
			continue;
		}
		bool bHears = (Flag(*Pawn, TEXT("bSameZoneHearing")) || Flag(*Pawn, TEXT("bAdjacentZoneHearing"))) && Zone && P.GetZone(*Pawn) == Zone;
		if (!bHears && Flag(*Pawn, TEXT("bLOSHearing")))
		{
			FUSServerGame::FHit Hit, Behind;
			bHears = SeesAny(*Mind, Maker) || !Server.TraceLevel(Pawn, P.At(*Pawn), At, FVector::ZeroVector, Hit);
			// (through a wall, measured in 520 places: as if it were twice as far away, and four times what the wall is thick)
			if (!bHears && Flag(*Pawn, TEXT("bMuffledHearing")) && 2.0 * Far < Reach && Server.TraceLevel(Pawn, At, P.At(*Pawn), FVector::ZeroVector, Behind))
			{
				bHears = 2.0 * Far + 4.0 * FMath::Max(1.0 - Hit.Time - Behind.Time, 0.0) * Far < Reach;
			}
			// (around a corner: past one of the map's points that both can see)
			if (!bHears && Flag(*Pawn, TEXT("bAroundCornerHearing")))
			{
				ReadNodes();
				for (int32 i = 0; i < Nodes.Num() && !bHears; ++i)
				{
					FUSServerGame::FHit One;
					bHears = FVector::Dist(Nodes[i].At, At) + FVector::Dist(Nodes[i].At, P.At(*Pawn)) < Reach && !Server.TraceLevel(Pawn, P.At(*Pawn), Nodes[i].At, FVector::ZeroVector, One) && !Server.TraceLevel(&Maker, Nodes[i].At, At, FVector::ZeroVector, One);
				}
			}
		}
		if (bHears)
		{
			Ask(*Mind, TEXT("HearNoise"), [&](FUSParms& Parms) { Parms.Float(Heard).Object(&Maker); });
			if (Maker.IsPendingKill())
			{
				return;
			}
		}
	}
}

// =============================================================================================
// Aim
// =============================================================================================

FVector FArenaScriptMinds::SuggestFall(const FVector& To, const FVector& From, float MaxZ, float MaxSpeed, double Gravity)
{
	const FVector Off = To - From;
	const double Far = Off.Size2D();
	if (Far < 1.0 || MaxSpeed <= 0.f)
	{
		return FVector(0.0, 0.0, FMath::Clamp(Off.Z > 0.0 ? FMath::Sqrt(2.0 * Gravity * Off.Z) + 50.0 : 0.0, 0.0, double(MaxZ)));
	}
	const double Time = Far / MaxSpeed;
	double Up = Off.Z / Time + 0.5 * Gravity * Time + (Off.Z > 0.0 ? 50.0 : 0.0), Speed = MaxSpeed;
	if (Up > MaxZ)
	{
		Speed *= MaxZ / Up;
		Up = MaxZ;
	}
	return Off.GetSafeNormal2D() * Speed + FVector(0.0, 0.0, FMath::Max(Up, 0.0));
}

FVector FArenaScriptMinds::AdjustJump(FUSObject& Mind, float BaseZ, float Speed) const
{
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn)
	{
		return FVector::ZeroVector;
	}
	const FVector Off = Vec(Mind, TEXT("Destination")) - ServerProps().At(*Pawn);
	const FVector Way = Off.GetSafeNormal2D();
	const double Far = Off.Size2D(), G = Gravity(*Pawn), Jump = USProps().JumpZ.Get<float>(Pawn);
	// (as high as it has to, in halves of a jump)
	for (int32 i = 0; i <= 2; ++i)
	{
		const double Up = BaseZ + 0.5 * i * Jump, Under = Up * Up - 2.0 * G * Off.Z;
		if (Under < 0.0)
		{
			continue;
		}
		const double Time = (Up + FMath::Sqrt(Under)) / G;
		if (Time > 0.0 && Far / Time <= Speed)
		{
			return Way * (Far / Time) + FVector(0.0, 0.0, Up);
		}
	}
	return Way * Speed + FVector(0.0, 0.0, BaseZ + Jump);
}

FUSObject* FArenaScriptMinds::PickTarget(FUSObject& Mind, float& Aim, float& Distance, const FVector& Way, const FVector& From, float Range, bool bAny)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FUSObject* Best = nullptr;
	FUSObject* const Own = PawnOf(Mind);
	const FUSObject* const Info = E.ControllerPRI.Get<FUSObject*>(&Mind);
	const FUSObject* const Team = Info ? E.PRITeam.Get<FUSObject*>(const_cast<FUSObject*>(Info)) : nullptr;
	const FVector Along = Way.GetSafeNormal();
	const auto Consider = [&](FUSObject& Its)
	{
		const FVector Off = P.At(Its) - From;
		const double Ahead = Off | Along;
		if (Ahead <= 0.0)
		{
			return;
		}
		const double Far = Off.Size();
		if (Far > Range)
		{
			return;
		}
		const double Is = Ahead / FMath::Max(Far, 1.0);
		if (Is <= Aim || !SeesAny(Mind, Its))
		{
			return;
		}
		Best = &Its;
		Aim = float(Is);
		Distance = float(Far);
	};
	if (bAny)
	{
		for (FUSObject* const Its : Server.GetActors())
		{
			if (Live(Its) && Its != Own && !P.IsPawn(*Its) && P.bProjTarget.Get(Its))
			{
				Consider(*Its);
			}
		}
		return Best;
	}
	for (FUSObject* C = E.ControllerList.Get<FUSObject*>(Server.Level); C; C = E.NextController.Get<FUSObject*>(C))
	{
		FUSObject* const Its = C != &Mind && Live(C) ? PawnOf(*C) : nullptr;
		if (!Its || Its == Own || E.Health.Get<int32>(Its) <= 0 || !P.bProjTarget.Get(Its))
		{
			continue;
		}
		const FUSObject* const Other = E.ControllerPRI.Get<FUSObject*>(C);
		if (Team && Other && E.PRITeam.Get<FUSObject*>(const_cast<FUSObject*>(Other)) == Team)
		{
			continue;
		}
		Consider(*Its);
	}
	return Best;
}

#endif // OPENUT2K4_USCRIPT_ENABLED
