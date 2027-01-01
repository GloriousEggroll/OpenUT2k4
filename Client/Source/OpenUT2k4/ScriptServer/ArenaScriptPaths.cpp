// The script game server: ways over the map's navigation points, for those whom the computer leads. See ArenaScriptMinds.h.
// Compared with the original on DM-Rankin, DM-Deck17 and CTF-FaceClassic: the same routes and lengths, the same items chosen.

#include "ArenaScriptMinds.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaScriptProps.h"
#include "ArenaScriptServer.h"
#include "../UScript/UScriptRuntime.h"

namespace USPaths
{
	/** ReachSpec.reachFlags */
	enum : int32 { R_WALK = 1, R_FLY = 2, R_SWIM = 4, R_JUMP = 8, R_DOOR = 16, R_SPECIAL = 32, R_LADDER = 64, R_PROSCRIBED = 128, R_FORCED = 256, R_PLAYERONLY = 512 };
	constexpr int32 Never = MAX_int32, Closed = 10000000;
	/** What is farther away isn't walked to without a path. */
	constexpr double StraightOn = 1200.0;
	constexpr int32 RouteLength = 16;
	constexpr double StepUp = 35.0, FloorZ = 0.7;

	template <typename T> T Read(const FUSObject& O, const TCHAR* Name, T Default = T()) { return USValues::Read<T>(&O, Name, Default); }
	bool Flag(const FUSObject& O, const TCHAR* Name) { return USValues::Read<uint32>(&O, Name) != 0; }
	FUSObject* Live(FUSObject* O) { return O && !O->IsPendingKill() ? O : nullptr; }
	FUSObject* PawnOf(FUSObject& Mind) { return Live(USProps().ControllerPawn.Get<FUSObject*>(&Mind)); }
	bool IsKind(const FUSObject* O, const TCHAR* Class) { return O && O->IsA(FName(Class)); }

	/** Calls a function that returns a number. */
	float Number(FUSObject& Whom, const TCHAR* Function, TFunctionRef<void(FUSParms&)> Fill, bool bInt = false)
	{
		FUSFunction* const F = USVM::FindFunction(&Whom, FName(Function));
		if (!F)
		{
			return 0.f;
		}
		FUSParms Parms(F);
		Fill(Parms);
		Parms.Call(&Whom);
		return bInt ? float(Parms.ReturnInt()) : Parms.ReturnFloat();
	}
	bool Yes(FUSObject& Whom, const TCHAR* Function, TFunctionRef<void(FUSParms&)> Fill)
	{
		FUSFunction* const F = USVM::FindFunction(&Whom, FName(Function));
		if (!F)
		{
			return false;
		}
		FUSParms Parms(F);
		Fill(Parms);
		Parms.Call(&Whom);
		return Parms.ReturnBool();
	}
	/** InventorySpot: the pickup there that can be taken now (or in so many seconds). */
	FUSObject* ItemAt(FUSObject& Spot, float Wait)
	{
		FUSObject* const Item = IsKind(&Spot, TEXT("InventorySpot")) ? Live(Read<FUSObject*>(Spot, TEXT("markedItem"))) : nullptr;
		return Item && Yes(*Item, TEXT("ReadyToPickup"), [Wait](FUSParms& Parms) { Parms.Float(Wait); }) ? Item : nullptr;
	}
}

using namespace USPaths;

void FArenaScriptMinds::ReadNodes()
{
	if (Nodes.Num() > 0 || !Server.Level)
	{
		return;
	}
	const FUSEngineProps& E = USProps();
	Of.Reset();
	Specs.Reset();
	for (FUSObject* N = Read<FUSObject*>(*Server.Level, TEXT("NavigationPointList")); N && Nodes.Num() < 65536 && !Of.Contains(N); N = Read<FUSObject*>(*N, TEXT("nextNavigationPoint")))
	{
		Of.Add(N, Nodes.Num());
		FNode& Node = Nodes.AddDefaulted_GetRef();
		Node.Its = N;
		Node.At = ServerProps().At(*N);
		Node.bSpecialForced = Flag(*N, TEXT("bSpecialForced"));
		if (IsKind(N, TEXT("FlyingPathNode")))
		{
			Node.Wide = ServerProps().CollisionRadius.Get(N);
			Node.High = ServerProps().CollisionHeight.Get(N);
		}
	}
	for (FNode& Node : Nodes)
	{
		Node.First = Specs.Num();
		for (FUSObject* const Its : USValues::ReadObjects(Node.Its, TEXT("PathList")))
		{
			FUSObject* const End = Its ? Read<FUSObject*>(*Its, TEXT("End")) : nullptr;
			const int32* const To = End ? Of.Find(End) : nullptr;
			if (To)
			{
				FSpec& Spec = Specs.AddDefaulted_GetRef();
				Spec.Its = Its;
				Spec.To = *To;
				Spec.Distance = Read<int32>(*Its, TEXT("Distance"));
				Spec.Radius = Read<int32>(*Its, TEXT("CollisionRadius"));
				Spec.Height = Read<int32>(*Its, TEXT("CollisionHeight"));
				Spec.Flags = Read<int32>(*Its, TEXT("reachFlags"));
				Spec.Landing = Read<int32>(*Its, TEXT("MaxLandingVelocity"));
				Spec.bForced = Flag(*Its, TEXT("bForced"));
			}
		}
		Node.Num = Specs.Num() - Node.First;
	}
}

FArenaScriptMinds::FBody FArenaScriptMinds::BodyOf(FUSObject& Pawn) const
{
	const FArenaServerProps& P = ServerProps();
	FBody Body;
	Body.Pawn = &Pawn;
	Body.Radius = P.CollisionRadius.Get(&Pawn);
	Body.Height = P.CollisionHeight.Get(&Pawn);
	if (Flag(Pawn, TEXT("bIsCrouched")) && Pawn.Class)
	{
		// (it can stand up on its way)
		Body.Height = FMath::Max(Body.Height, P.CollisionHeight.Get(Pawn.Class->GetDefaultObject()));
	}
	Body.MaxFall = Read<float>(Pawn, TEXT("MaxFallSpeed"));
	Body.Able = R_SPECIAL | R_FORCED | R_DOOR;
	const TPair<const TCHAR*, int32> Can[] = { { TEXT("bCanWalk"), R_WALK }, { TEXT("bCanFly"), R_FLY }, { TEXT("bCanSwim"), R_SWIM }, { TEXT("bCanJump"), R_JUMP }, { TEXT("bCanClimbLadders"), R_LADDER } };
	for (const TPair<const TCHAR*, int32>& Its : Can)
	{
		Body.Able |= Flag(Pawn, Its.Key) ? Its.Value : 0;
	}
	FUSObject* const Controller = USProps().PawnController.Get<FUSObject*>(&Pawn);
	if (Controller && USProps().bIsPlayer.Get<uint32>(Controller) != 0)
	{
		Body.Able |= R_PLAYERONLY;
	}
	return Body;
}

// =============================================================================================
// Straight on
// =============================================================================================

bool FArenaScriptMinds::CanReach(FUSObject& Pawn, const FVector& Place, const FUSObject* Goal)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const FVector From = P.At(Pawn), Size = P.Size(Pawn);
	const FVector Off = Place - From;
	if (Off.SizeSquared() > FMath::Square(StraightOn))
	{
		return false;
	}
	FUSServerGame::FHit Hit;
	const FVector Eyes = From + FVector(0.0, 0.0, Read<float>(Pawn, TEXT("BaseEyeHeight")));
	if (Server.TraceLevel(&Pawn, Eyes, Place, FVector::ZeroVector, Hit))
	{
		return false;
	}
	const double Near = Goal && !IsKind(Goal, TEXT("NavigationPoint")) ? P.CollisionRadius.Get(Goal) + Size.X : 0.0;
	const double High = Size.Z + (Goal ? P.CollisionHeight.Get(Goal) : Size.Z);
	const uint8 Physics = E.Physics.Get<uint8>(&Pawn);
	if (Physics == 4 || Physics == 3 || Flag(Pawn, TEXT("bCanFly")))
	{
		// (flying, swimming: nothing in the way)
		return !Server.TraceLevel(&Pawn, From, Place, Size, Hit) || Hit.Time * Off.Size() > Off.Size() - FMath::Max(Near, Size.X);
	}
	// ---- on foot: in steps, up what it can step or jump on, and down again ----
	const double G = FMath::Max(-double((E.PhysicsVolume.Get<FUSObject*>(&Pawn) ? E.Gravity.Get<FUSVector>(E.PhysicsVolume.Get<FUSObject*>(&Pawn)).Z : -950.f)), 1.0);
	const bool bJumps = Flag(Pawn, TEXT("bCanJump"));
	const double Jump = bJumps ? FMath::Square(double(E.JumpZ.Get<float>(&Pawn))) / (2.0 * G) : 0.0;
	const double Drop = bJumps ? FMath::Square(double(Read<float>(Pawn, TEXT("MaxFallSpeed")))) / (2.0 * G) : StepUp;
	const FVector Down(0.0, 0.0, -1.0);
	FVector At = From;
	const auto Settle = [&](FVector& Its)
	{
		FUSServerGame::FHit Floor;
		if (!Server.TraceLevel(&Pawn, Its, Its + Down * (FMath::Max(Drop, StepUp) + StepUp), Size, Floor))
		{
			return false;
		}
		Its += Down * FMath::Max(Floor.Time * (FMath::Max(Drop, StepUp) + StepUp) - 0.1, 0.0);
		return Floor.Normal.Z >= FloorZ || Floor.Time > 0.0;
	};
	const double Stride = FMath::Max(Size.X * 0.5, 8.0);
	for (int32 i = 0; i < 256; ++i)
	{
		const FVector Left = Place - At;
		const double Far = Left.Size2D();
		if (Far <= FMath::Max(Near, 1.0))
		{
			return FMath::Abs(Left.Z) <= High;
		}
		const FVector Way = Left.GetSafeNormal2D() * FMath::Min(Stride, Far);
		FVector Next = At + Way;
		if (Server.TraceLevel(&Pawn, At, Next, Size, Hit))
		{
			bool bOver = false;
			for (const double Up : { StepUp, Jump })
			{
				if (Up < 1.0)
				{
					continue;
				}
				FUSServerGame::FHit Roof;
				const double Room = Server.TraceLevel(&Pawn, At, At - Down * Up, Size, Roof) ? Roof.Time * Up - 0.1 : Up;
				const FVector Over = At - Down * FMath::Max(Room, 0.0);
				if (Room > 1.0 && !Server.TraceLevel(&Pawn, Over, Over + Way, Size, Roof))
				{
					Next = Over + Way;
					bOver = true;
					break;
				}
			}
			if (!bOver)
			{
				// (what is left of it may be in reach all the same)
				return Far - Hit.Time * Way.Size() < FMath::Max(Near, Size.X) && FMath::Abs(Left.Z) <= High;
			}
		}
		if (!Settle(Next))
		{
			return false;
		}
		if ((Next - At).SizeSquared2D() < 0.01)
		{
			return false;
		}
		At = Next;
	}
	return false;
}

bool FArenaScriptMinds::ActorReachable(FUSObject& Mind, FUSObject& Goal)
{
	const FUSEngineProps& E = USProps();
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn || !Live(&Goal))
	{
		return false;
	}
	if (Server.HasReached(*Pawn, Goal))
	{
		return true;
	}
	if (IsKind(&Goal, TEXT("NavigationPoint")))
	{
		// (from one point to the next: the map knows)
		ReadNodes();
		FUSObject* const Anchor = Live(Read<FUSObject*>(*Pawn, TEXT("Anchor")));
		const int32* const Its = Anchor && Server.HasReached(*Pawn, *Anchor) ? Of.Find(Anchor) : nullptr;
		if (Its)
		{
			const FBody Body = BodyOf(*Pawn);
			for (int32 i = 0; i < Nodes[*Its].Num; ++i)
			{
				const FSpec& Spec = Specs[Nodes[*Its].First + i];
				if (Nodes[Spec.To].Its == &Goal && !(Spec.Flags & (R_PROSCRIBED | R_SPECIAL | R_FORCED)) && Spec.Radius >= Body.Radius && Spec.Height >= Body.Height && (Spec.Flags & ~Body.Able) == 0)
				{
					return Spec.Distance <= StraightOn;
				}
			}
		}
	}
	return CanReach(*Pawn, ServerProps().At(Goal), &Goal);
}

// =============================================================================================
// Over the map's points
// =============================================================================================

namespace
{
	template <typename TNode> bool IsIn(const TNode& Node, const FVector& Place)
	{
		const FVector Off = Place - Node.At;
		return Off.SizeSquared2D() < FMath::Square(Node.Wide) && FMath::Abs(Off.Z) < Node.High;
	}
}

int32 FArenaScriptMinds::NodeNear(const FVector& Place, const FUSObject* Whom)
{
	ReadNodes();
	const bool bFlies = Whom && USProps().Physics.Get<uint8>(const_cast<FUSObject*>(Whom)) == 4;
	TArray<TPair<double, int32>> Near;
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		const double Far = FVector::DistSquared(Nodes[i].At, Place);
		if ((Far < FMath::Square(StraightOn) || (bFlies && IsIn(Nodes[i], Place))) && !Flag(*Nodes[i].Its, TEXT("bBlocked")))
		{
			Near.Emplace(Far, i);
		}
	}
	Near.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
	for (int32 i = 0; i < FMath::Min(Near.Num(), 24); ++i)
	{
		FUSServerGame::FHit Hit;
		if (!Server.TraceLevel(const_cast<FUSObject*>(Whom), Place, Nodes[Near[i].Value].At, FVector::ZeroVector, Hit))
		{
			return Near[i].Value;
		}
	}
	return INDEX_NONE;
}

int32 FArenaScriptMinds::NodeOf(FUSObject& Goal)
{
	ReadNodes();
	if (const int32* const Its = Of.Find(&Goal))
	{
		return *Its;
	}
	const auto Known = [this](FUSObject* Node) { const int32* const Its = Node ? Of.Find(Node) : nullptr; return Its ? *Its : INDEX_NONE; };
	int32 Its = INDEX_NONE;
	if (IsKind(&Goal, TEXT("Pickup")))
	{
		Its = Known(Read<FUSObject*>(Goal, TEXT("myMarker")));
	}
	else if (ServerProps().IsPawn(Goal))
	{
		FUSObject* const Anchor = Live(Read<FUSObject*>(Goal, TEXT("Anchor")));
		Its = Anchor && Server.HasReached(Goal, *Anchor) ? Known(Anchor) : INDEX_NONE;
	}
	return Its != INDEX_NONE ? Its : NodeNear(ServerProps().At(Goal), &Goal);
}

bool FArenaScriptMinds::Touches(const FUSObject& Pawn, const FUSObject& Point)
{
	const FArenaServerProps& P = ServerProps();
	const FVector Way = P.At(Point) - P.At(Pawn), Its = P.Size(Point), Size = P.Size(Pawn);
	return Way.SizeSquared2D() < FMath::Square(Size.X + Its.X) && FMath::Abs(Way.Z) < Size.Z + Its.Z;
}

int32 FArenaScriptMinds::FindAnchor(FUSObject& Mind, FUSObject& Pawn)
{
	ReadNodes();
	// (one that has found none doesn't look again in the same tick)
	if (Server.TimeSeconds > 0.f && Read<float>(Pawn, TEXT("FindAnchorFailedTime")) == Server.TimeSeconds)
	{
		return INDEX_NONE;
	}
	const FVector At = ServerProps().At(Pawn);
	FUSObject* const Had = Live(Read<FUSObject*>(Pawn, TEXT("Anchor")));
	int32 Found = INDEX_NONE;
	if (const int32* const Its = Had ? Of.Find(Had) : nullptr; Its && !Flag(*Had, TEXT("bBlocked")) && Server.HasReached(Pawn, *Had))
	{
		Found = *Its;
	}
	if (Found == INDEX_NONE)
	{
		TArray<TPair<double, int32>> Near;
		// (measured: a vehicle starts only where a way leads on that is wide enough for it)
		const bool bVehicle = FArenaServerProps::Is(Pawn, ServerProps().Vehicle), bFlies = USProps().Physics.Get<uint8>(&Pawn) == 4;
		const FBody Body = BodyOf(Pawn);
		const auto LeadsOn = [&](const FNode& Node)
		{
			for (int32 i = Node.First; i < Node.First + Node.Num; ++i)
			{
				const FSpec& Spec = Specs[i];
				if (!(Spec.Flags & R_PROSCRIBED) && (Spec.Flags & ~Body.Able) == 0 && Spec.Radius >= Body.Radius && Spec.Height >= Body.Height)
				{
					return true;
				}
			}
			return false;
		};
		for (int32 i = 0; i < Nodes.Num(); ++i)
		{
			const double Far = FVector::DistSquared(Nodes[i].At, At);
			if ((Far < FMath::Square(StraightOn) || (bFlies && IsIn(Nodes[i], At))) && !Flag(*Nodes[i].Its, TEXT("bBlocked")) && (!bVehicle || LeadsOn(Nodes[i])))
			{
				Near.Emplace(Far, i);
			}
		}
		// (measured: who flies in an air point's cylinder is at that one, though a start lies nearer)
		Near.Sort([&](const TPair<double, int32>& A, const TPair<double, int32>& B)
		{
			const bool bInA = bFlies && IsIn(Nodes[A.Value], At), bInB = bFlies && IsIn(Nodes[B.Value], At);
			return bInA != bInB ? bInA : A.Key < B.Key;
		});
		for (int32 i = 0; i < FMath::Min(Near.Num(), 16) && Found == INDEX_NONE; ++i)
		{
			const FNode& Node = Nodes[Near[i].Value];
			FUSServerGame::FHit Hit;
			if (Server.HasReached(Pawn, *Node.Its) || (bVehicle ? !Server.TraceLevel(&Pawn, At, Node.At, FVector::ZeroVector, Hit) : CanReach(Pawn, Node.At, Node.Its)))
			{
				Found = Near[i].Value;
			}
		}
	}
	if (Found != INDEX_NONE)
	{
		USValues::Put<FUSObject*>(&Pawn, TEXT("Anchor"), Nodes[Found].Its);
		USValues::Put<FUSObject*>(&Pawn, TEXT("LastAnchor"), Nodes[Found].Its);
		USValues::Put<float>(&Pawn, TEXT("LastValidAnchorTime"), Server.TimeSeconds);
	}
	else
	{
		USValues::Put<float>(&Pawn, TEXT("FindAnchorFailedTime"), Server.TimeSeconds);
	}
	return Found;
}

bool FArenaScriptMinds::Search(FUSObject& Mind, FSearch& Out)
{
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn)
	{
		return false;
	}
	USActors::CallEvent(&Mind, TEXT("SetupSpecialPathAbilities"));
	const int32 Start = FindAnchor(Mind, *Pawn);
	if (Start == INDEX_NONE)
	{
		return false;
	}
	const FBody Body = BodyOf(*Pawn);
	Out.Start = Start;
	Out.Weight.Init(Never, Nodes.Num());
	Out.Before.Init(INDEX_NONE, Nodes.Num());
	Out.Spec.Init(INDEX_NONE, Nodes.Num());
	Out.Lead = Server.HasReached(*Pawn, *Nodes[Start].Its) || Touches(*Pawn, *Nodes[Start].Its) ? 0 : FMath::RoundToInt32(FVector::Dist(ServerProps().At(*Pawn), Nodes[Start].At));
	Out.Weight[Start] = Out.Lead;
	// (what a point costs whoever goes there. Measured: 4000 more to who can fly, unless it is a point to fly to)
	const bool bFlies = (Body.Able & R_FLY) != 0;
	TArray<int32> Cost;
	Cost.SetNumUninitialized(Nodes.Num());
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		FUSObject& Its = *Nodes[i].Its;
		int32& Transient = Cost[i];
		const int32 Once = Read<int32>(Its, TEXT("TransientCost"));
		Transient = Flag(Its, TEXT("bBlocked")) ? Closed : FMath::Max(Read<int32>(Its, TEXT("ExtraCost")) + Once + Read<int32>(Its, TEXT("FearCost")) + (bFlies && !Flag(Its, TEXT("bFlyingPreferred")) ? 4000 : 0), 0);
		if (Once != 0)
		{
			USValues::Put<int32>(&Its, TEXT("TransientCost"), 0);
		}
	}
	using FOpen = TPair<int32, int32>;
	const auto Nearer = [](const FOpen& A, const FOpen& B) { return A.Key < B.Key; };
	TArray<FOpen> Open;
	Open.HeapPush(FOpen(Out.Lead, Start), Nearer);
	while (Open.Num() > 0)
	{
		FOpen Top;
		Open.HeapPop(Top, Nearer, EAllowShrinking::No);
		if (Top.Key > Out.Weight[Top.Value])
		{
			continue;
		}
		const FNode& Node = Nodes[Top.Value];
		for (int32 i = Node.First; i < Node.First + Node.Num; ++i)
		{
			const FSpec& Spec = Specs[i];
			if ((Spec.Flags & R_PROSCRIBED) || (Spec.Flags & ~Body.Able) != 0 || Spec.Radius < Body.Radius || Spec.Height < Body.Height || Cost[Spec.To] >= Closed)
			{
				continue;
			}
			int64 Weight = int64(Top.Key) + FMath::Max(Spec.Distance, 1) + Cost[Spec.To];
			if (Weight >= Out.Weight[Spec.To])
			{
				continue;
			}
			if (Spec.bForced && Nodes[Spec.To].bSpecialForced)
			{
				Weight += FMath::RoundToInt32(Number(*Nodes[Spec.To].Its, TEXT("SpecialCost"), [&](FUSParms& Parms) { Parms.Object(Pawn).Object(Spec.Its); }, true));
				if (Weight - Top.Key >= Closed || Weight >= Out.Weight[Spec.To])
				{
					continue;
				}
			}
			Out.Weight[Spec.To] = int32(Weight);
			Out.Before[Spec.To] = Top.Value;
			Out.Spec[Spec.To] = i;
			Open.HeapPush(FOpen(int32(Weight), Spec.To), Nearer);
		}
	}
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		USValues::Put<int32>(Nodes[i].Its, TEXT("visitedWeight"), Out.Weight[i] == Never ? Closed : Out.Weight[i]);
	}
	return true;
}

FUSObject* FArenaScriptMinds::TakeRoute(FUSObject& Mind, const FSearch& Search, int32 Goal, bool bDetours)
{
	if (!Search.Weight.IsValidIndex(Goal) || Search.Weight[Goal] == Never)
	{
		return nullptr;
	}
	FUSObject* const Pawn = PawnOf(Mind);
	TArray<int32> Way;
	for (int32 i = Goal; i != INDEX_NONE && Way.Num() <= Nodes.Num(); i = Search.Before[i])
	{
		Way.Insert(i, 0);
	}
	if (Way.Num() == 1)
	{
		// (measured: nothing else is told of the way to where it is)
		USValues::PutAt<FUSObject*>(&Mind, TEXT("RouteCache"), 0, Nodes[Goal].Its);
		return Nodes[Goal].Its;
	}
	// The first of them is where it is. (measured, 2,000 places in two maps: it makes for the second at once if it is there or touches it, or if it can
	// go straight to the second and has less far to there than from the first)
	// (a vehicle always does)
	bool bAtFirst = Search.Lead == 0 || (Pawn && FArenaServerProps::Is(*Pawn, ServerProps().Vehicle));
	if (!bAtFirst && Pawn)
	{
		const FVector At = ServerProps().At(*Pawn), First = Nodes[Way[0]].At, Second = Nodes[Way[1]].At;
		bAtFirst = FVector::DistSquared(At, Second) < FVector::DistSquared(First, Second) && CanReach(*Pawn, Second, Nodes[Way[1]].Its);
	}
	if (bAtFirst)
	{
		Way.RemoveAt(0);
	}
	USValues::Put<float>(&Mind, TEXT("RouteDist"), float(Search.Weight[Goal]));
	USValues::Put<FUSObject*>(&Mind, TEXT("RouteGoal"), Nodes[Goal].Its);

	// ---- an item right beside it, if a way leads back from there ----
	if (bDetours && Pawn && Search.Lead == 0 && Flag(*Pawn, TEXT("bCanPickupInventory")))
	{
		const FBody Body = BodyOf(*Pawn);
		const FNode& Start = Nodes[Search.Start];
		int32 Best = INDEX_NONE;
		float Most = 0.f;
		const auto Fits = [&Body](const FSpec& Spec) { return !(Spec.Flags & R_PROSCRIBED) && (Spec.Flags & ~Body.Able) == 0 && Spec.Radius >= Body.Radius && Spec.Height >= Body.Height; };
		for (int32 i = Start.First; i < Start.First + Start.Num; ++i)
		{
			const FSpec& Spec = Specs[i];
			FUSObject& Spot = *Nodes[Spec.To].Its;
			if (!Fits(Spec) || !ItemAt(Spot, 0.f))
			{
				continue;
			}
			if (Spec.To != Way[0])
			{
				const FNode& There = Nodes[Spec.To];
				bool bBack = false;
				for (int32 k = There.First; k < There.First + There.Num && !bBack; ++k)
				{
					bBack = Specs[k].To == Search.Start && Fits(Specs[k]);
				}
				if (!bBack)
				{
					continue;
				}
			}
			const float Worth = Number(Spot, TEXT("DetourWeight"), [&](FUSParms& Parms) { Parms.Object(Pawn).Float(float(FMath::Max(Spec.Distance, 1))); });
			USValues::Put<float>(&Spot, TEXT("LastDetourWeight"), Worth);
			if (Worth > Most && (Spec.To == Way[0] || Yes(Mind, TEXT("AllowDetourTo"), [&](FUSParms& Parms) { Parms.Object(&Spot); })))
			{
				Most = Worth;
				Best = Spec.To;
			}
		}
		if (Best != INDEX_NONE && Best != Way[0])
		{
			Way.Insert(Best, 0);
		}
	}

	TArray<FUSObject*> Cache;
	for (int32 i = 0; i < RouteLength; ++i)
	{
		FUSObject* const Its = Way.IsValidIndex(i) ? Nodes[Way[i]].Its : nullptr;
		USValues::PutAt<FUSObject*>(&Mind, TEXT("RouteCache"), i, Its);
	}
	return Nodes[Way[0]].Its;
}

FUSObject* FArenaScriptMinds::FindPathTo(FUSObject& Mind, const FVector& Place)
{
	FSearch Ways;
	const int32 Goal = NodeNear(Place, PawnOf(Mind));
	return Goal != INDEX_NONE && Search(Mind, Ways) ? TakeRoute(Mind, Ways, Goal, false) : nullptr;
}

FUSObject* FArenaScriptMinds::FindPathToward(FUSObject& Mind, FUSObject& Goal, bool bDetours)
{
	FSearch Ways;
	int32 Its = NodeOf(Goal);
	const bool bFound = Its != INDEX_NONE && Search(Mind, Ways);
	if (bFound && Its != Ways.Start && FArenaServerProps::Is(*PawnOf(Mind), ServerProps().Vehicle))
	{
		// (measured with five vehicles, 720 routes: theirs ends at the goal or beside it, whichever is nearer: at a point that the goal leads to
		// and that has a way back there on the ground, however narrow)
		const FNode& Last = Nodes[Its];
		for (int32 i = Last.First, End = Its; i < Last.First + Last.Num; ++i)
		{
			const int32 Beside = Specs[i].To;
			if (Beside == Ways.Start || Ways.Weight[Beside] == Never || (Ways.Weight[Its] != Never && Ways.Weight[Beside] >= Ways.Weight[Its]))
			{
				continue;
			}
			for (int32 k = Nodes[Beside].First; k < Nodes[Beside].First + Nodes[Beside].Num; ++k)
			{
				if (Specs[k].To == End && !(Specs[k].Flags & R_FLY))
				{
					Its = Beside;
					break;
				}
			}
		}
	}
	FUSObject* const Next = bFound ? TakeRoute(Mind, Ways, Its, bDetours) : nullptr;
	if (Next && Its != Ways.Start && !Of.Contains(&Goal))
	{
		// (and how far a goal is from its point)
		USValues::Put<float>(&Mind, TEXT("RouteDist"), float(Ways.Weight[Its] + FVector::Dist(ServerProps().At(Goal), Nodes[Its].At)));
	}
	return Next;
}

FUSObject* FArenaScriptMinds::FindPathToIntercept(FUSObject& Mind, FUSObject& Whom, FUSObject* Goal, bool bDetours)
{
	FSearch Ways;
	const int32 Its = NodeOf(Whom), Last = Goal ? NodeOf(*Goal) : INDEX_NONE;
	if (Its == INDEX_NONE || !Search(Mind, Ways))
	{
		return nullptr;
	}
	// (not measured: where one gets to on the other's way before the other does)
	if (Last != INDEX_NONE && Last != Its)
	{
		const FBody Body = BodyOf(Whom);
		TArray<int32> Far, Before;
		Far.Init(Never, Nodes.Num());
		Before.Init(INDEX_NONE, Nodes.Num());
		Far[Its] = 0;
		TArray<TPair<int32, int32>> Open;
		const auto Nearer = [](const TPair<int32, int32>& A, const TPair<int32, int32>& B) { return A.Key < B.Key; };
		Open.HeapPush(TPair<int32, int32>(0, Its), Nearer);
		while (Open.Num() > 0 && Far[Last] == Never)
		{
			TPair<int32, int32> Top;
			Open.HeapPop(Top, Nearer, EAllowShrinking::No);
			for (int32 i = Nodes[Top.Value].First; Top.Key == Far[Top.Value] && i < Nodes[Top.Value].First + Nodes[Top.Value].Num; ++i)
			{
				const FSpec& Spec = Specs[i];
				const int32 There = Top.Key + FMath::Max(Spec.Distance, 1);
				if (!(Spec.Flags & R_PROSCRIBED) && !Spec.bForced && Spec.Radius >= Body.Radius && Spec.Height >= Body.Height && There < Far[Spec.To])
				{
					Far[Spec.To] = There;
					Before[Spec.To] = Top.Value;
					Open.HeapPush(TPair<int32, int32>(There, Spec.To), Nearer);
				}
			}
		}
		int32 Meet = INDEX_NONE;
		for (int32 i = Last; Far[Last] != Never && i != INDEX_NONE; i = Before[i])
		{
			if (Ways.Weight[i] < Far[i])
			{
				Meet = i;
			}
		}
		if (Meet != INDEX_NONE)
		{
			return TakeRoute(Mind, Ways, Meet, bDetours);
		}
	}
	return TakeRoute(Mind, Ways, Its, bDetours);
}

FUSObject* FArenaScriptMinds::FindPathTowardNearest(FUSObject& Mind, const FUSClass& Kind, bool bDetours)
{
	FSearch Ways;
	if (!Search(Mind, Ways))
	{
		return nullptr;
	}
	int32 Best = INDEX_NONE;
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		if (Ways.Weight[i] != Never && Nodes[i].Its->Class->IsChildOf(&Kind) && (Best == INDEX_NONE || Ways.Weight[i] < Ways.Weight[Best]))
		{
			Best = i;
		}
	}
	return Best != INDEX_NONE ? TakeRoute(Mind, Ways, Best, bDetours) : nullptr;
}

FUSObject* FArenaScriptMinds::FindRandomDest(FUSObject& Mind)
{
	FSearch Ways;
	if (!Search(Mind, Ways))
	{
		return nullptr;
	}
	TArray<int32> Among;
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		if (Ways.Weight[i] != Never && i != Ways.Start)
		{
			Among.Add(i);
		}
	}
	if (Among.Num() == 0)
	{
		return nullptr;
	}
	const int32 Goal = Among[FMath::RandHelper(Among.Num())];
	TakeRoute(Mind, Ways, Goal, false);
	return Nodes[Goal].Its;
}

FUSObject* FArenaScriptMinds::FindBestInventory(FUSObject& Mind, float& Weight)
{
	FSearch Ways;
	FUSObject* const Pawn = PawnOf(Mind);
	if (!Pawn || !Search(Mind, Ways))
	{
		return nullptr;
	}
	TArray<int32> Among;
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		if (Ways.Weight[i] != Never && (IsKind(Nodes[i].Its, TEXT("InventorySpot")) || Live(Read<FUSObject*>(*Nodes[i].Its, TEXT("InventoryCache")))))
		{
			Among.Add(i);
		}
	}
	Among.Sort([&Ways](int32 A, int32 B) { return Ways.Weight[A] < Ways.Weight[B]; });
	const float Wait = Read<float>(Mind, TEXT("RespawnPredictionTime"));
	int32 Best = INDEX_NONE;
	float Most = Weight;
	for (const int32 i : Among)
	{
		const float Far = float(FMath::Max(Ways.Weight[i], 1));
		// (what lies farther away than this isn't looked at any more)
		if (Best != INDEX_NONE && Most * Far > 0.9f)
		{
			break;
		}
		FUSObject* Item = ItemAt(*Nodes[i].Its, Wait);
		if (!Item)
		{
			// (one that somebody has dropped there)
			Item = Live(Read<FUSObject*>(*Nodes[i].Its, TEXT("InventoryCache")));
			Item = Item && Yes(*Item, TEXT("ReadyToPickup"), [](FUSParms& Parms) { Parms.Float(0.f); }) ? Item : nullptr;
		}
		const float Want = Item ? Number(Mind, TEXT("Desireability"), [Item](FUSParms& Parms) { Parms.Object(Item); }) : 0.f;
		if (Want > 1.f)
		{
			// (that badly: it goes there at once)
			Best = i;
			Most = 2.f;
			break;
		}
		if (Want / Far > Most)
		{
			Best = i;
			Most = Want / Far;
		}
	}
	if (Best == INDEX_NONE)
	{
		return nullptr;
	}
	Weight = Most;
	return TakeRoute(Mind, Ways, Best, false);
}

FUSObject* FArenaScriptMinds::FindBestSuperPickup(FUSObject& Mind, float MaxDistance)
{
	FSearch Ways;
	if (!Search(Mind, Ways))
	{
		return nullptr;
	}
	// (the nearest one that is wanted at all)
	int32 Best = INDEX_NONE;
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		if (Ways.Weight[i] == Never || Ways.Weight[i] > MaxDistance || (Best != INDEX_NONE && Ways.Weight[i] >= Ways.Weight[Best]) || !IsKind(Nodes[i].Its, TEXT("InventorySpot")) || !Flag(*Nodes[i].Its, TEXT("bSuperPickup")))
		{
			continue;
		}
		FUSObject* const Item = ItemAt(*Nodes[i].Its, Read<float>(Mind, TEXT("RespawnPredictionTime")));
		if (Item && Number(Mind, TEXT("SuperDesireability"), [Item](FUSParms& Parms) { Parms.Object(Item); }) > 0.f)
		{
			Best = i;
		}
	}
	return Best != INDEX_NONE ? TakeRoute(Mind, Ways, Best, false) : nullptr;
}

void FArenaScriptMinds::MeasureFrom(FUSObject& Node, int32 Team)
{
	ReadNodes();
	const int32* const Its = Of.Find(&Node);
	if (!Its)
	{
		return;
	}
	TArray<int32> Far;
	Far.Init(Never, Nodes.Num());
	Far[*Its] = 0;
	TArray<TPair<int32, int32>> Open;
	const auto Nearer = [](const TPair<int32, int32>& A, const TPair<int32, int32>& B) { return A.Key < B.Key; };
	Open.HeapPush(TPair<int32, int32>(0, *Its), Nearer);
	while (Open.Num() > 0)
	{
		TPair<int32, int32> Top;
		Open.HeapPop(Top, Nearer, EAllowShrinking::No);
		for (int32 i = Nodes[Top.Value].First; Top.Key == Far[Top.Value] && i < Nodes[Top.Value].First + Nodes[Top.Value].Num; ++i)
		{
			const FSpec& Spec = Specs[i];
			const int32 There = Top.Key + FMath::Max(Spec.Distance, 1);
			if (!(Spec.Flags & R_PROSCRIBED) && There < Far[Spec.To])
			{
				Far[Spec.To] = There;
				Open.HeapPush(TPair<int32, int32>(There, Spec.To), Nearer);
			}
		}
	}
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		if (Far[i] != Never)
		{
			USValues::PutAt<float>(Nodes[i].Its, TEXT("BaseDist"), Team, float(Far[i]));
		}
	}
}

bool FArenaScriptMinds::CanJoinPaths(FUSObject& Mind, FUSObject& Next)
{
	FUSObject* const Pawn = PawnOf(Mind);
	const FUSObject* const Path = Read<FUSObject*>(Mind, TEXT("CurrentPath"));
	if (!Pawn || !Path || Flag(*Path, TEXT("bForced")))
	{
		return false;
	}
	// (not measured: whether it could leave out the point between)
	return CanReach(*Pawn, ServerProps().At(Next), &Next);
}

#endif // OPENUT2K4_USCRIPT_ENABLED
