// The script game server: where its actors are, what they meet and touch. See ArenaScriptServer.h.

#include "ArenaScriptServer.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaScriptHull.h"
#include "ArenaScriptProps.h"
#include "../ArenaCharacter.h"
#include "../ArenaDamage.h"
#include "../ArenaHitBoxes.h"
#include "../ArenaRuntimeMap.h"
#include "../ArenaUE2World.h"
#include "../ArenaWorldZones.h"
#include "../UScript/UScriptRuntime.h"
#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"

namespace
{
	constexpr double S = ArenaUE2World::Scale;

	/** An upright cylinder's way (its middle) past another that is larger by the first one's own size. Time 0 .. 1; from inside: nothing is met. */
	bool MeetsCylinder(const FVector& From, const FVector& To, const FVector& Middle, double Radius, double Height, double& OutTime, FVector& OutNormal)
	{
		const FVector Off = From - Middle, Way = To - From;
		const double Out = Off.SizeSquared2D() - Radius * Radius, Along = Way.SizeSquared2D(), Toward = Off.X * Way.X + Off.Y * Way.Y;
		if (Out <= 0.0 && FMath::Abs(Off.Z) < Height)
		{
			return false;
		}
		if (Out > 0.0 && Toward < 0.0 && Along > 0.0 && FMath::Square(Toward) >= Along * Out)
		{
			const double Time = (-Toward - FMath::Sqrt(FMath::Square(Toward) - Along * Out)) / Along;
			if (Time <= 1.0 && FMath::Abs(Off.Z + Time * Way.Z) < Height)
			{
				OutTime = Time;
				OutNormal = (Off + Time * Way).GetSafeNormal2D();
				return true;
			}
		}
		if (Off.Z * Way.Z < 0.0 && FMath::Abs(Off.Z) >= Height)
		{
			const double Time = (FMath::Abs(Off.Z) - Height) / FMath::Abs(Way.Z);
			if (Time <= 1.0 && (Off + Time * Way).SizeSquared2D() < Radius * Radius)
			{
				OutTime = Time;
				OutNormal = FVector(0.0, 0.0, FMath::Sign(Off.Z));
				return true;
			}
		}
		return false;
	}

	bool IsLine(const FVector& Extent)
	{
		return Extent.X <= 0.0 && Extent.Z <= 0.0;
	}
}

// =============================================================================================
// What there is to meet
// =============================================================================================

bool FUSServerGame::IsMadeGeometry(const FUSObject& Actor) const
{
	return !ServerProps().IsStatic(Actor) && !NativeOf(Actor) && !Shapes.Contains(&Actor) && AArenaScriptSolid::Is(Actor);
}

const TArray<FUSObject*>& FUSServerGame::GetColliding()
{
	if (!bCollidingKnown)
	{
		const FArenaServerProps& P = ServerProps();
		Colliding.Reset();
		for (FUSObject* const O : GetObjects())
		{
			// (the level's own parts are met by TraceLevel; what a script puts there and calls world geometry is none of them)
			if ((O->Flags & USF_Actor) && !O->IsPendingKill() && P.bCollideActors.Get(O) && (!P.bWorldGeometry.Get(O) || IsMadeGeometry(*O)) && O != Level)
			{
				Colliding.Add(O);
			}
		}
		bCollidingKnown = true;
		RefreshSolids(false); // (who spawned it may ask for it at once)
	}
	return Colliding;
}

FUSObject* FUSServerGame::FindScript(const AActor* Native) const
{
	if (!Native)
	{
		return Level;
	}
	FUSObject* const* Its = OfMap.Find(Native);
	if (!Its && Native->IsA<AStaticMeshActor>())
	{
		// (as the original has it, a trace that meets the terrain or a static mesh says which)
		for (const FName& Tag : Native->Tags)
		{
			if (FString Name = Tag.ToString(); Name.RemoveFromStart(ArenaRuntimeMap::NamePrefix))
			{
				FUSObject* const Part = Named.FindRef(FName(*Name));
				return Part && !Part->IsPendingKill() && ServerProps().bWorldGeometry.Get(Part) ? Part : Level;
			}
		}
	}
	return Its && *Its && !(*Its)->IsPendingKill() ? *Its : Level;
}

void FUSServerGame::FindScenery(const FVector& At, double Radius, TSet<FUSObject*>& Out)
{
	if (!bSceneryKnown)
	{
		bSceneryKnown = true;
		TMap<FUSObject*, FVector> Middles;
		for (TActorIterator<AStaticMeshActor> It(World.Get()); It; ++It)
		{
			const UStaticMeshComponent* const Mesh = It->GetStaticMeshComponent();
			if (FUSObject* const Part = Mesh ? FindScript(*It) : Level; Part != Level && ServerProps().bCollideActors.Get(Part))
			{
				// (with a second actor for a collision model of its own: it is the box of what is seen that counts)
				const bool bModel = Mesh->GetStaticMesh() && Mesh->GetStaticMesh()->GetName().Contains(TEXT("_UE2Collision"));
				if (FVector* const Known = Middles.Find(Part); !Known || !bModel)
				{
					Middles.Add(Part, Mesh->Bounds.Origin / S);
				}
			}
		}
		Scenery = Middles.Array();
		for (const TPair<const FUSObject*, const FArenaBrushShape*>& Volume : Shapes)
		{
			if (Volume.Value && Volume.Value->IsValid())
			{
				Scenery.Emplace(const_cast<FUSObject*>(Volume.Key), Volume.Value->Bounds.GetCenter() / S);
			}
		}
	}
	for (const TPair<FUSObject*, FVector>& One : Scenery)
	{
		if (FVector::DistSquared(One.Value, At) < FMath::Square(Radius) && !One.Key->IsPendingKill() && ServerProps().bCollideActors.Get(One.Key))
		{
			Out.Add(One.Key);
		}
	}
}

bool FUSServerGame::IsJoined(const FUSObject* One, const FUSObject* Other) const
{
	const FUSEngineProps& P = USProps();
	const auto Carrier = [&P](const FUSObject* O)
	{
		for (int32 i = 0; i < 16; ++i)
		{
			const FUSObject* const On = P.Base.Get<FUSObject*>(const_cast<FUSObject*>(O));
			if (!On || ServerProps().bWorldGeometry.Get(On))
			{
				break;
			}
			O = On;
		}
		return O;
	};
	return One && Other && Carrier(One) == Carrier(Other);
}

bool FUSServerGame::Blocks(const FUSObject& Mover, const FUSObject& Other) const
{
	const FArenaServerProps& P = ServerProps();
	return P.bBlockActors.Get(&Mover) && P.bBlockActors.Get(&Other) && !P.IsVolume(Other) && !P.IsVolume(Mover);
}

bool FUSServerGame::IsWallTo(const FUSObject& Mover, const FUSObject& Other) const
{
	// (measured with shots, falling things, owned and unowned: only who doesn't collide with the level touches such a body, whichever of them moves.
	// The original also shoves along what lies in the way of one: not done)
	const FArenaServerProps& P = ServerProps();
	return P.bCollideWorld.Get(&Mover) && !P.IsPawn(Mover) && USProps().Physics.Get<uint8>(const_cast<FUSObject*>(&Other)) == 13 /* PHYS_Karma */ && HullOf(Other);
}

bool FUSServerGame::Overlaps(const FUSObject& One, const FUSObject& Other) const
{
	const FArenaServerProps& P = ServerProps();
	const bool bVolume = P.IsVolume(One);
	if (bVolume || P.IsVolume(Other))
	{
		const FUSObject& Volume = bVolume ? One : Other;
		const FUSObject& Body = bVolume ? Other : One;
		const FArenaBrushShape* const Shape = P.IsVolume(Body) ? nullptr : Shapes.FindRef(&Volume);
		return Shape && Shape->Touches(P.At(Body) * S, P.Size(Body) * S);
	}
	const FVector Apart = P.At(One) - P.At(Other);
	return Apart.SizeSquared2D() < FMath::Square(P.CollisionRadius.Get(&One) + P.CollisionRadius.Get(&Other)) && FMath::Abs(Apart.Z) < P.CollisionHeight.Get(&One) + P.CollisionHeight.Get(&Other);
}

// =============================================================================================
// Traces
// =============================================================================================

bool FUSServerGame::TraceLevel(FUSObject* Asker, const FVector& From, const FVector& To, const FVector& Extent, FHit& OutHit, FHitResult* OutNative)
{
	OutHit = FHit();
	const double Length = FVector::Dist(From, To);
	if (!World.IsValid() || Length < UE_KINDA_SMALL_NUMBER)
	{
		return false;
	}
	FHitResult Hit;
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ScriptServerTrace), IsLine(Extent));
	Query.AddIgnoredActors(Bodies);
	Query.bReturnFaceIndex = OutNative && IsLine(Extent);
	if (IsLine(Extent))
	{
		// (one that ends right on a surface has not met it)
		if (!ArenaDamage::TraceShot(World.Get(), From * S, To * S, Query, Hit) || (!Hit.bStartPenetrating && FVector::DistSquared(Hit.ImpactPoint, To * S) <= FMath::Square(0.01)))
		{
			return false;
		}
		OutHit.Time = FMath::Clamp((FVector::Dist(Hit.ImpactPoint / S, From) - ArenaDamage::GetLineGap(Hit) / S) / Length, 0.0, 1.0);
	}
	else
	{
		if (!ArenaDamage::TraceBox(World.Get(), From * S, To * S, FVector(Extent.X, Extent.X, Extent.Z) * S, Query, Hit, true, Asker && Asker->Class ? Asker->Class->GetPathName() : FString()))
		{
			return false;
		}
		OutHit.Time = FMath::Clamp(Hit.Distance / S / Length, 0.0, 1.0);
	}
	OutHit.Normal = Hit.ImpactNormal;
	OutHit.Actor = FindScript(Hit.GetActor());
	if (OutNative)
	{
		*OutNative = Hit;
	}
	return true;
}

bool FUSServerGame::Trace(FUSObject* Asker, const FVector& From, const FVector& To, const FVector& Extent, bool bActors, FHit& OutHit, FHitResult* OutNative)
{
	bool bMet = TraceLevel(Asker, From, To, Extent, OutHit, OutNative);
	if (!bActors)
	{
		return bMet;
	}
	const FArenaServerProps& P = ServerProps();
	const FArenaServerProps::FFlag& Wanted = IsLine(Extent) ? P.bBlockZeroExtentTraces : P.bBlockNonZeroExtentTraces;
	for (FUSObject* const Its : TArray<FUSObject*>(GetColliding()))
	{
		// (who asks is not in its own way, nor is who has it: a weapon's pawn)
		if (Its == Asker || Its->IsPendingKill() || HasOwnShape(*Its) || !Wanted.Get(Its) || P.IsVolume(*Its) || (!P.bBlockActors.Get(Its) && !P.bProjTarget.Get(Its)) || P.Owns(*Its, Asker))
		{
			continue;
		}
		double Time = 1.0;
		FVector Normal;
		if (MeetsActor(From, To, Extent, *Its, Time, Normal) && (!bMet || Time < OutHit.Time))
		{
			OutHit.Time = Time;
			OutHit.Normal = Normal;
			OutHit.Actor = Its;
			bMet = true;
		}
	}
	return bMet;
}

void FUSServerGame::TraceAll(FUSObject* Asker, const FVector& From, const FVector& To, const FVector& Extent, TArray<FHit>& OutHits)
{
	const FArenaServerProps& P = ServerProps();
	const FArenaServerProps::FFlag& Wanted = IsLine(Extent) ? P.bBlockZeroExtentTraces : P.bBlockNonZeroExtentTraces;
	FHit OfLevel;
	const bool bLevel = TraceLevel(Asker, From, To, Extent, OfLevel);
	for (FUSObject* const Its : GetColliding())
	{
		FHit Hit;
		if (Its != Asker && !Its->IsPendingKill() && Wanted.Get(Its) && !P.IsVolume(*Its) && !P.Owns(*Its, Asker) && TraceOne(*Its, From, To, Extent, Hit) && Hit.Time < OfLevel.Time)
		{
			OutHits.Add(Hit);
		}
	}
	OutHits.StableSort([](const FHit& A, const FHit& B) { return A.Time < B.Time; });
	if (bLevel)
	{
		OutHits.Add(OfLevel);
	}
}

bool FUSServerGame::TraceOne(FUSObject& Whom, const FVector& From, const FVector& To, const FVector& Extent, FHit& OutHit)
{
	const FArenaServerProps& P = ServerProps();
	OutHit = FHit();
	if (const FArenaBrushShape* const Shape = Shapes.FindRef(&Whom))
	{
		if (!Shape->LineCheck(From * S, To * S, OutHit.Time, OutHit.Normal))
		{
			return false;
		}
	}
	else if (P.bWorldGeometry.Get(&Whom) && !IsMadeGeometry(Whom))
	{
		return TraceLevel(nullptr, From, To, Extent, OutHit) && OutHit.Actor == &Whom;
	}
	else if (!MeetsActor(From, To, Extent, Whom, OutHit.Time, OutHit.Normal))
	{
		return false;
	}
	OutHit.Actor = &Whom;
	return true;
}

bool FUSServerGame::Contains(const FUSObject& Volume, const FVector& At) const
{
	const FArenaBrushShape* const Shape = Shapes.FindRef(&Volume);
	return Shape && Shape->Encompasses(At * S);
}

bool FUSServerGame::HasReached(const FUSObject& Pawn, const FUSObject& Goal, bool bDrives) const
{
	const FArenaServerProps& P = ServerProps();
	if (USValues::ReadObjects(&Pawn, TEXT("Touching")).Contains(&Goal))
	{
		return true;
	}
	// (its foot at the height of the goal, its middle over it)
	const FVector Off = P.At(Goal) - P.At(Pawn);
	if (USProps().Physics.Get<uint8>(const_cast<FUSObject*>(&Pawn)) == 13)
	{
		if (!bDrives && !USValues::Read<uint32>(&Pawn, TEXT("bDriving")))
		{
			// (measured, 1,200 places: one that nobody drives is there within its own radius; its height and 9 to 11 more up or down)
			return Off.SizeSquared2D() < FMath::Square(P.CollisionRadius.Get(&Pawn)) && FMath::Abs(Off.Z) < P.CollisionHeight.Get(&Pawn) + 10.0;
		}
		// (measured on its way: a vehicle is there at 250, a tank at its own 260, whether it stands higher or lower; in the air within the point's own cylinder too)
		static const FName InAir(TEXT("FlyingPathNode"));
		const double Reach = Goal.IsA(InAir) ? P.CollisionRadius.Get(&Goal) : 0.0;
		return Off.SizeSquared2D() < FMath::Square(FMath::Max3(double(P.CollisionRadius.Get(&Pawn)), 250.0, Reach)) && FMath::Abs(Off.Z) < (Reach > 0.0 ? FMath::Max(P.CollisionHeight.Get(&Goal), 250.f) : 350.f);
	}
	if (USProps().Physics.Get<uint8>(const_cast<FUSObject*>(&Pawn)) == 4 && Goal.IsA(FName(TEXT("FlyingPathNode"))) && Off.SizeSquared2D() < FMath::Square(P.CollisionRadius.Get(&Goal)) && FMath::Abs(Off.Z) < P.CollisionHeight.Get(&Goal))
	{
		return true; // (measured with space fighters: anywhere in the point's own cylinder, which can be 14,000 wide)
	}
	const double High = P.CollisionHeight.Get(&Pawn) + P.CollisionHeight.Get(&Goal);
	return Off.SizeSquared2D() < FMath::Square(P.CollisionRadius.Get(&Pawn) + USValues::Read<float>(&Pawn, TEXT("DestinationOffset"))) && FMath::Abs(Off.Z) < High;
}

bool FUSServerGame::FindSpot(FUSObject* Asker, const FVector& Extent, FVector& At)
{
	const FString Class = Asker && Asker->Class ? Asker->Class->GetPathName() : FString();
	const auto Fits = [&](const FVector& Middle)
	{
		return ArenaDamage::FitsBox(World.Get(), Middle * S, FVector(Extent.X, Extent.X, Extent.Z) * S, Class);
	};
	if (IsLine(Extent) || !World.IsValid() || Fits(At))
	{
		return true;
	}
	// away from what it is in: along each axis first, then toward the corners, by its own size at most
	for (int32 Many = 1; Many <= 3; ++Many)
	{
		for (int32 X = -1; X <= 1; ++X)
		{
			for (int32 Y = -1; Y <= 1; ++Y)
			{
				for (int32 Z = -1; Z <= 1; ++Z)
				{
					const FVector There = At + FVector(X * Extent.X, Y * Extent.X, Z * Extent.Z);
					FHit Hit;
					if (FMath::Abs(X) + FMath::Abs(Y) + FMath::Abs(Z) != Many || !Fits(There) || TraceLevel(Asker, There, At, FVector::ZeroVector, Hit))
					{
						continue;
					}
					// as near to the place as it can stand
					TraceLevel(Asker, There, At, Extent, Hit);
					const FVector Near = FMath::Lerp(There, At, Hit.Time);
					At = Fits(Near) ? Near : There;
					return true;
				}
			}
		}
	}
	return false;
}

// =============================================================================================
// Touches
// =============================================================================================

namespace
{
	void Tell(FUSObject& Whom, const TCHAR* Event, FUSObject* Of)
	{
		if (FUSFunction* const F = Whom.IsPendingKill() ? nullptr : USVM::FindFunction(&Whom, FName(Event)))
		{
			FUSParms(F).Object(Of && !Of->IsPendingKill() ? Of : nullptr).Call(&Whom);
		}
	}
}

void FUSServerGame::BeginTouch(FUSObject& One, FUSObject& Other)
{
	static const FName Touching(TEXT("Touching"));
	TArray<FUSObject*> His = USValues::ReadObjects(&One, Touching), Its = USValues::ReadObjects(&Other, Touching);
	if (His.Contains(&Other))
	{
		return;
	}
	His.Add(&Other);
	Its.AddUnique(&One);
	USValues::PutObjects(&One, Touching, His);
	USValues::PutObjects(&Other, Touching, Its);
	Tell(One, TEXT("Touch"), &Other);
	Tell(Other, TEXT("Touch"), &One);
}

void FUSServerGame::EndTouch(FUSObject& One, FUSObject& Other)
{
	static const FName Touching(TEXT("Touching"));
	TArray<FUSObject*> His = USValues::ReadObjects(&One, Touching), Its = USValues::ReadObjects(&Other, Touching);
	His.Remove(&Other);
	USValues::PutObjects(&One, Touching, His);
	Tell(One, TEXT("UnTouch"), &Other);
	// (measured: the other one still has it among those it touches when it is told)
	Tell(Other, TEXT("UnTouch"), &One);
	Its = USValues::ReadObjects(&Other, Touching);
	Its.Remove(&One);
	USValues::PutObjects(&Other, Touching, Its);
}

void FUSServerGame::UpdateTouching(FUSObject& Actor)
{
	static const FName Touching(TEXT("Touching"));
	const FArenaServerProps& P = ServerProps();
	for (FUSObject* const Was : USValues::ReadObjects(&Actor, Touching))
	{
		if (Was && (Was->IsPendingKill() || !P.bCollideActors.Get(&Actor) || !P.bCollideActors.Get(Was) || !Overlaps(Actor, *Was)))
		{
			EndTouch(Actor, *Was);
		}
	}
	if (Actor.IsPendingKill() || !P.bCollideActors.Get(&Actor))
	{
		return;
	}
	for (FUSObject* const Its : TArray<FUSObject*>(GetColliding()))
	{
		// (what stands still touches nobody by itself)
		if (Its != &Actor && !Its->IsPendingKill() && !(P.IsStatic(Actor) && P.IsStatic(*Its)) && !IsWallTo(Actor, *Its) && !IsWallTo(*Its, Actor) && !Blocks(Actor, *Its) && !IsJoined(&Actor, Its) && Overlaps(Actor, *Its))
		{
			BeginTouch(Actor, *Its);
			if (Actor.IsPendingKill())
			{
				return;
			}
		}
	}
}

void FUSServerGame::UpdateVolume(FUSObject& Actor)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const UArenaWorldZoneSubsystem* const Zones = UArenaWorldZoneSubsystem::Get(World.Get());
	if (!Zones || !Level || P.IsVolume(Actor))
	{
		return;
	}
	const FVector At = P.At(Actor);
	const auto VolumeAt = [&](const FVector& Point)
	{
		const AArenaPhysicsVolume* const Native = Zones->GetPhysicsVolumeAt(Point * S);
		FUSObject* const Its = Native ? Named.FindRef(FName(*Native->UE2Name, FNAME_Find)) : nullptr;
		return Its && !Its->IsPendingKill() ? Its : E.PhysicsVolume.Get<FUSObject*>(Level);
	};
	const bool bPawn = P.IsPawn(Actor);

	const AArenaZoneInfo* const Zone = Zones->GetZoneAt(At * S);
	FUSObject* ZoneNow = Zone ? Named.FindRef(FName(*Zone->UE2Name, FNAME_Find)) : nullptr;
	ZoneNow = ZoneNow ? ZoneNow : Level;
	if (FUSObject* const Was = P.GetZone(Actor); Was != ZoneNow)
	{
		if (bBegun && Was)
		{
			Tell(*Was, TEXT("ActorLeaving"), &Actor);
			Tell(Actor, TEXT("ZoneChange"), ZoneNow);
		}
		P.SetZone(Actor, ZoneNow, Zones->GetZoneNumberAt(At * S));
		if (bBegun)
		{
			Tell(*ZoneNow, TEXT("ActorEntered"), &Actor);
		}
	}
	FUSObject* const Now = VolumeAt(At);
	if (FUSObject* const Was = E.PhysicsVolume.Get<FUSObject*>(&Actor); Was != Now && !Actor.IsPendingKill())
	{
		if (bBegun && Was)
		{
			Tell(*Was, TEXT("ActorLeavingVolume"), &Actor);
			if (bPawn)
			{
				Tell(*Was, TEXT("PawnLeavingVolume"), &Actor);
			}
			Tell(Actor, TEXT("PhysicsVolumeChange"), Now);
			// (a player's controller wants to know as well: it swims now)
			if (FUSObject* const Controller = bPawn ? E.PawnController.Get<FUSObject*>(&Actor) : nullptr)
			{
				Tell(*Controller, TEXT("NotifyPhysicsVolumeChange"), Now);
			}
		}
		E.PhysicsVolume.Set<FUSObject*>(&Actor, Now);
		if (bBegun)
		{
			Tell(*Now, TEXT("ActorEnteredVolume"), &Actor);
			if (bPawn)
			{
				Tell(*Now, TEXT("PawnEnteredVolume"), &Actor);
			}
		}
	}
	if (bPawn && !Actor.IsPendingKill())
	{
		FUSObject* const Head = VolumeAt(At + FVector(0.0, 0.0, USValues::Read<float>(&Actor, TEXT("BaseEyeHeight"))));
		if (E.HeadVolume.Get<FUSObject*>(&Actor) != Head)
		{
			if (bBegun)
			{
				FUSObject* const Controller = E.PawnController.Get<FUSObject*>(&Actor);
				FUSFunction* const Notify = Controller ? USVM::FindFunction(Controller, TEXT("NotifyHeadVolumeChange")) : nullptr;
				if (Notify)
				{
					FUSParms(Notify).Object(Head).Call(Controller);
				}
				Tell(Actor, TEXT("HeadVolumeChange"), Head);
			}
			E.HeadVolume.Set<FUSObject*>(&Actor, Head);
		}
	}
}

// =============================================================================================
// Moves
// =============================================================================================

bool FUSServerGame::Move(FUSObject& Actor, const FVector& Way, const FUSRotator& Rotation, FHit& OutHit)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	OutHit = FHit();
	const FVector From = P.At(Actor), Extent = P.Size(Actor);
	const FUSRotator Before = E.Rotation.Get<FUSRotator>(&Actor);
	const double Length = Way.Size();
	const bool bTouches = P.bCollideActors.Get(&Actor);
	if (Length > UE_KINDA_SMALL_NUMBER && P.bCollideWorld.Get(&Actor))
	{
		TraceLevel(&Actor, From, From + Way, Extent, OutHit);
	}
	TArray<TPair<double, FUSObject*>> Met;
	if (Length > UE_KINDA_SMALL_NUMBER && bTouches)
	{
		for (FUSObject* const Its : TArray<FUSObject*>(GetColliding()))
		{
			if (Its == &Actor || Its->IsPendingKill() || IsJoined(&Actor, Its) || HasOwnShape(*Its))
			{
				continue;
			}
			double Time = 1.0;
			FVector Normal;
			if (P.IsVolume(*Its))
			{
				continue; // (UpdateTouching)
			}
			const bool bWall = IsWallTo(Actor, *Its);
			if (bWall && (!(IsLine(Extent) ? P.bBlockZeroExtentTraces : P.bBlockNonZeroExtentTraces).Get(Its) || P.Owns(*Its, &Actor)))
			{
				continue; // (its own shots leave it)
			}
			if (!MeetsActor(From, From + Way, Extent, *Its, Time, Normal))
			{
				continue;
			}
			if (!bWall && !Blocks(Actor, *Its))
			{
				Met.Emplace(Time, Its);
			}
			else if (Time < OutHit.Time)
			{
				OutHit.Time = FMath::Max(Time - 0.1 / Length, 0.0);
				OutHit.Normal = Normal;
				OutHit.Actor = Its;
			}
		}
	}
	const FVector Gone = Way * OutHit.Time;
	E.Location.Set<FUSVector>(&Actor, FUSVector(From + Gone));
	E.Rotation.Set<FUSRotator>(&Actor, Rotation);

	CarryAlong(Actor, From, Before);

	if (OutHit.Time < 1.0 && OutHit.Actor && OutHit.Actor != Level && !P.bWorldGeometry.Get(OutHit.Actor))
	{
		Bump(Actor, *OutHit.Actor);
	}
	Met.StableSort([](const TPair<double, FUSObject*>& A, const TPair<double, FUSObject*>& B) { return A.Key < B.Key; });
	for (const TPair<double, FUSObject*>& Its : Met)
	{
		if (Its.Key < OutHit.Time && !Actor.IsPendingKill() && !Its.Value->IsPendingKill())
		{
			BeginTouch(Actor, *Its.Value);
		}
	}
	if (!Actor.IsPendingKill() && (bTouches || USValues::ReadObjects(&Actor, TEXT("Touching")).Num() > 0))
	{
		UpdateTouching(Actor);
	}
	if (!Actor.IsPendingKill() && !Gone.IsZero())
	{
		UpdateVolume(Actor);
	}
	if (FUSObject* const Pending = Actor.IsPendingKill() ? nullptr : P.PendingTouch.Get(&Actor))
	{
		P.PendingTouch.Set(&Actor, nullptr);
		Tell(*Pending, TEXT("PostTouch"), &Actor);
	}
	return OutHit.Time > 0.0;
}

void FUSServerGame::CarryAlong(FUSObject& Actor, const FVector& From, const FUSRotator& Before)
{
	static const FName Attached(TEXT("Attached"));
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	const FVector Gone = P.At(Actor) - From;
	const FUSRotator Rotation = E.Rotation.Get<FUSRotator>(&Actor);
	// what stands on it, or hangs on it, comes along
	for (FUSObject* const On : USValues::ReadObjects(&Actor, Attached))
	{
		if (!On || On->IsPendingKill() || (Gone.IsNearlyZero() && Rotation == Before) || RidesNatively(*On))
		{
			continue;
		}
		if (!USValues::Read<FName>(On, TEXT("AttachmentBone")).IsNone())
		{
			PlaceOnBone(*On, Actor);
			continue;
		}
		const FQuat Turn = USUnits::FromUE2(Rotation).Quaternion() * USUnits::FromUE2(Before).Quaternion().Inverse();
		const FVector Off = P.At(*On) - From;
		FUSRotator Its = E.Rotation.Get<FUSRotator>(On);
		if (Turn.IsIdentity(1.e-6) == false)
		{
			// (a pawn is only turned about, not tilted)
			Its = P.IsPawn(*On) ? FUSRotator(Its.Pitch, Its.Yaw + (Rotation.Yaw - Before.Yaw), Its.Roll) : USUnits::ToUE2((Turn * USUnits::FromUE2(Its).Quaternion()).Rotator());
		}
		FHit Hit;
		Move(*On, Gone + Turn.RotateVector(Off) - Off, Its, Hit);
	}
}

bool FUSServerGame::MeetsActor(const FVector& From, const FVector& To, const FVector& Extent, const FUSObject& Its, double& OutTime, FVector& OutNormal) const
{
	const FArenaServerProps& P = ServerProps();
	if (const AArenaScriptHull* const Hull = HullOf(Its))
	{
		return ArenaHitBoxes::Find(Hull->GetParts(), From * S, To * S, FVector(Extent.X, Extent.X, Extent.Z) * S, OutTime, OutNormal);
	}
	if (const AArenaScriptSolid* const Solid = SolidOf(Its); Solid && Solid->IsAny())
	{
		return ArenaHitBoxes::Find(Solid->GetParts(IsLine(Extent)), From * S, To * S, FVector(Extent.X, Extent.X, Extent.Z) * S, OutTime, OutNormal);
	}
	if (!MeetsCylinder(From, To, P.At(Its), P.CollisionRadius.Get(&Its) + Extent.X, P.CollisionHeight.Get(&Its) + Extent.Z, OutTime, OutNormal))
	{
		return false;
	}
	// (measured, with a size and without: a thousandth of the way less)
	OutTime = FMath::Max(OutTime - 0.001, 0.0);
	return true;
}

bool FUSServerGame::HasOwnShape(const FUSObject& Actor) const
{
	return FArenaServerProps::Is(Actor, ServerProps().Mover) && NativeOf(Actor);
}

bool FUSServerGame::Meets(const FUSObject& Mover, const FVector& From, const FVector& To, const FUSObject& Other, double& OutTime, FVector& OutNormal) const
{
	const FArenaServerProps& P = ServerProps();
	return !HasOwnShape(Other) && MeetsActor(From, To, P.Size(Mover), Other, OutTime, OutNormal);
}

void FUSServerGame::Moved(FUSObject& Actor, const FVector& From)
{
	const FArenaServerProps& P = ServerProps();
	const FVector To = P.At(Actor);
	if (P.bCollideActors.Get(&Actor) && From != To)
	{
		TArray<TPair<double, FUSObject*>> Met;
		for (FUSObject* const Its : TArray<FUSObject*>(GetColliding()))
		{
			double Time = 1.0;
			FVector Normal;
			if (Its != &Actor && !Its->IsPendingKill() && !P.IsVolume(*Its) && !IsWallTo(Actor, *Its) && !IsWallTo(*Its, Actor) && !Blocks(Actor, *Its) && !IsJoined(&Actor, Its) && Meets(Actor, From, To, *Its, Time, Normal))
			{
				Met.Emplace(Time, Its);
			}
		}
		Met.StableSort([](const TPair<double, FUSObject*>& A, const TPair<double, FUSObject*>& B) { return A.Key < B.Key; });
		for (const TPair<double, FUSObject*>& Its : Met)
		{
			if (!Actor.IsPendingKill() && !Its.Value->IsPendingKill())
			{
				BeginTouch(Actor, *Its.Value);
			}
		}
	}
	if (!Actor.IsPendingKill())
	{
		UpdateTouching(Actor);
	}
	if (!Actor.IsPendingKill())
	{
		UpdateVolume(Actor);
	}
	if (FUSObject* const Pending = Actor.IsPendingKill() ? nullptr : P.PendingTouch.Get(&Actor))
	{
		P.PendingTouch.Set(&Actor, nullptr);
		Tell(*Pending, TEXT("PostTouch"), &Actor);
	}
}

bool FUSServerGame::Place(FUSObject& Actor, const FVector& At, bool bAnyway)
{
	static const FName Attached(TEXT("Attached"));
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	FVector There = At;
	if (!bAnyway && (P.bCollideWorld.Get(&Actor) || P.bCollideWhenPlacing.Get(&Actor)) && !FindSpot(&Actor, P.Size(Actor), There))
	{
		return false;
	}
	const FVector Was = P.At(Actor), Gone = There - Was;
	if (bBegun && P.bCollideActors.Get(&Actor))
	{
		// (measured: those there are touched while it is still where it was, so an item behind a wall isn't taken; whom it leaves behind hears of that when it moves next)
		TArray<FUSObject*> Met;
		E.Location.Set<FUSVector>(&Actor, FUSVector(There));
		for (FUSObject* const Its : GetColliding())
		{
			if (Its != &Actor && !Its->IsPendingKill() && !(P.IsStatic(Actor) && P.IsStatic(*Its)) && !IsWallTo(Actor, *Its) && !IsWallTo(*Its, Actor) && !Blocks(Actor, *Its) && !IsJoined(&Actor, Its) && Overlaps(Actor, *Its))
			{
				Met.Add(Its);
			}
		}
		E.Location.Set<FUSVector>(&Actor, FUSVector(Was));
		for (FUSObject* const Its : Met)
		{
			if (!Its->IsPendingKill() && P.bCollideActors.Get(Its))
			{
				BeginTouch(Actor, *Its);
			}
			if (Actor.IsPendingKill())
			{
				return true;
			}
		}
	}
	E.Location.Set<FUSVector>(&Actor, FUSVector(There));
	if (PawnBodies.Contains(&Actor))
	{
		PlaceBody(Actor);
	}
	if (AArenaScriptHull* const Hull = HullOf(Actor))
	{
		Hull->Put(There, USUnits::FromUE2(E.Rotation.Get<FUSRotator>(&Actor)).Quaternion());
	}
	for (FUSObject* const On : USValues::ReadObjects(&Actor, Attached))
	{
		if (On && !On->IsPendingKill())
		{
			Place(*On, P.At(*On) + Gone, true);
		}
	}
	UpdateVolume(Actor);
	return true;
}

void FUSServerGame::HurtRadius(FUSObject& From, float Damage, float Radius, FUSObject* DamageType, float Momentum, const FVector& At)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& P = ServerProps();
	if (P.bHurtEntry.Get(&From) || Radius <= 0.f)
	{
		return;
	}
	P.bHurtEntry.Set(&From, true);
	static const FName Projectile(TEXT("Projectile")), Fluid(TEXT("FluidSurfaceInfo")), Vehicle(TEXT("Vehicle"));
	const bool bProjectile = From.IsA(Projectile);
	FUSObject* const Wall = bProjectile ? USValues::Read<FUSObject*>(&From, TEXT("HurtWall")) : nullptr;
	FUSObject* const Blamed = E.Instigator.Get<FUSObject*>(&From);
	FUSObject* const Whose = bProjectile ? USValues::Read<FUSObject*>(&From, TEXT("InstigatorController")) : nullptr;
	const FUSClass* const Kind = DamageType && (DamageType->Flags & USF_Field) ? static_cast<const FUSClass*>(DamageType) : nullptr;
	const bool bDelayed = Kind && Kind->DefaultObject && USValues::Read<uint32>(Kind->DefaultObject, TEXT("bDelayedDamage")) != 0;

	const auto Hurt = [&](FUSObject& Whom, double Least)
	{
		const double Wide = P.CollisionRadius.Get(&Whom), High = P.CollisionHeight.Get(&Whom);
		FVector Way = P.At(Whom) - At;
		const double Far = FMath::Max(1.0, Way.Size());
		Way /= Far;
		const double Share = FMath::Max(Least < 0.0 ? 0.0 : Wide / FMath::Max(Wide + High, 1.0), 1.0 - FMath::Max(0.0, (Far - Wide) / Radius));
		FUSObject* const By = Blamed && !Blamed->IsPendingKill() ? Blamed : nullptr;
		if (bDelayed && (!By || !E.PawnController.Get<FUSObject*>(By)))
		{
			if (FUSFunction* const F = USVM::FindFunction(&Whom, TEXT("SetDelayedDamageInstigatorController")))
			{
				FUSParms(F).Object(Whose).Call(&Whom);
			}
		}
		if (FUSFunction* const F = USVM::FindFunction(&Whom, TEXT("TakeDamage")))
		{
			FUSParms(F).Int(int32(Share * Damage)).Object(By).Vector(FUSVector(P.At(Whom) - 0.5 * (High + Wide) * Way)).Vector(FUSVector(Share * Momentum * Way)).Object(DamageType).Call(&Whom);
		}
		if (!Whom.IsPendingKill() && Whom.IsA(Vehicle) && E.Health.Get<int32>(&Whom) > 0)
		{
			if (FUSFunction* const F = USVM::FindFunction(&Whom, TEXT("DriverRadiusDamage")))
			{
				FUSParms(F).Float(Damage).Float(Radius).Object(Whose).Object(DamageType).Float(Momentum).Vector(FUSVector(At)).Call(&Whom);
			}
		}
	};
	FUSObject* Last = bProjectile ? USValues::Read<FUSObject*>(&From, TEXT("LastTouched")) : nullptr;
	for (FUSObject* const Whom : TArray<FUSObject*>(GetColliding()))
	{
		if (Whom == &From || Whom == Wall || Whom->IsPendingKill() || P.IsVolume(*Whom) || E.Role.Get<uint8>(Whom) != 4 || Whom->IsA(Fluid)
			|| FVector::Dist(P.At(*Whom), At) > Radius + P.CollisionRadius.Get(Whom))
		{
			continue;
		}
		FHit Hit;
		if (TraceLevel(&From, At, P.At(*Whom), FVector::ZeroVector, Hit))
		{
			continue;
		}
		if (Whom == Last)
		{
			Last = nullptr;
			USValues::Put<FUSObject*>(&From, TEXT("LastTouched"), nullptr);
		}
		Hurt(*Whom, -1.0);
	}
	if (Last && !Last->IsPendingKill() && Last != &From && E.Role.Get<uint8>(Last) == 4 && !Last->IsA(Fluid))
	{
		USValues::Put<FUSObject*>(&From, TEXT("LastTouched"), nullptr);
		Hurt(*Last, 0.0);
	}
	P.bHurtEntry.Set(&From, false);
}

#endif // OPENUT2K4_USCRIPT_ENABLED
