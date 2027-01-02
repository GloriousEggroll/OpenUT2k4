// What UT2004's natives do in the script game server (FUSServerGame). Elsewhere they go on as they are.

#include "ArenaScriptServer.h"

#if OPENUT2K4_USCRIPT_ENABLED

#include "ArenaScriptHull.h"
#include "ArenaScriptLadder.h"
#include "ArenaScriptMinds.h"
#include "ArenaScriptProps.h"
#include "ArenaScriptReplication.h"
#include "../Net/UE2ServerConnection.h"
#include "../ArenaDamage.h"
#include "../ArenaUE2World.h"
#include "../UScript/UScriptRuntime.h"
#include "Components/BoxComponent.h"
#include "Engine/HitResult.h"

namespace USServerNativesLocal
{
	FUSServerGame* ServerOf(const FUSObject* O)
	{
		return O && O->World ? O->World->AsServerGame() : nullptr;
	}
	FUSObject* Live(FUSObject* O)
	{
		return O && !O->IsPendingKill() ? O : nullptr;
	}
	FVector At(const FUSObject* O)
	{
		return ServerProps().At(*O);
	}
	const FUSClass* AsClass(const FUSObject* O)
	{
		return O && (O->Flags & USF_Field) && O->Class && O->Class->Name == TEXT("Class") ? static_cast<const FUSClass*>(O) : nullptr;
	}

	/** foreach: those that are still there when their turn comes. */
	void Iterate(FUSFrame& Stack, FUSObject** Out, const FUSClass* Base, const TArray<FUSObject*>& Among, TFunctionRef<bool(FUSObject&)> Wanted)
	{
		int32 Next = 0;
		USRunIterator(Stack, [&]
		{
			while (Next < Among.Num())
			{
				FUSObject* const Its = Among[Next++];
				if (Live(Its) && (!Base || Its->Class->IsChildOf(Base)) && Wanted(*Its))
				{
					*Out = Its;
					return true;
				}
			}
			*Out = nullptr;
			return false;
		});
	}

	// ---- Karma (ArenaScriptVehicles.cpp). The numbers live in the actor's KParams, as in the original ----
	FUSObject* Numbers(FUSObject* Self)
	{
		FUSObject* const Its = USValues::Read<FUSObject*>(Self, TEXT("KParams"));
		return Its && FUSRuntime::Get().MaterializePlaceholder(Its) ? Its : nullptr;
	}
	void Number(FUSObject* Self, const TCHAR* Name, float Value)
	{
		USValues::Put<float>(Numbers(Self), Name, Value);
		ServerOf(Self)->RenewHull(*Self);
	}
	US_NATIVE(KSetMass) { USP_GET_FLOAT(V); USP_FINISH; Number(Self, TEXT("KMass"), V); }
	US_NATIVE(KGetMass) { USP_FINISH; US_RESULT(float) = USValues::Read<float>(Numbers(Self), TEXT("KMass")); }
	US_NATIVE(KSetFriction) { USP_GET_FLOAT(V); USP_FINISH; Number(Self, TEXT("KFriction"), V); }
	US_NATIVE(KGetFriction) { USP_FINISH; US_RESULT(float) = USValues::Read<float>(Numbers(Self), TEXT("KFriction")); }
	US_NATIVE(KSetRestitution) { USP_GET_FLOAT(V); USP_FINISH; Number(Self, TEXT("KRestitution"), V); }
	US_NATIVE(KGetRestitution) { USP_FINISH; US_RESULT(float) = USValues::Read<float>(Numbers(Self), TEXT("KRestitution")); }
	US_NATIVE(KSetImpactThreshold) { USP_GET_FLOAT(V); USP_FINISH; Number(Self, TEXT("KImpactThreshold"), V); }
	US_NATIVE(KGetImpactThreshold) { USP_FINISH; US_RESULT(float) = USValues::Read<float>(Numbers(Self), TEXT("KImpactThreshold")); }
	US_NATIVE(KSetActorGravScale) { USP_GET_FLOAT(V); USP_FINISH; Number(Self, TEXT("KActorGravScale"), V); }
	US_NATIVE(KGetActorGravScale) { USP_FINISH; US_RESULT(float) = USValues::Read<float>(Numbers(Self), TEXT("KActorGravScale"), 1.f); }
	US_NATIVE(KSetDampingProps)
	{
		USP_GET_FLOAT(Linear);
		USP_GET_FLOAT(Angular);
		USP_FINISH;
		USValues::Put<float>(Numbers(Self), TEXT("KLinearDamping"), Linear);
		Number(Self, TEXT("KAngularDamping"), Angular);
	}
	US_NATIVE(KGetDampingProps)
	{
		USP_GET_FLOAT_REF(Linear);
		USP_GET_FLOAT_REF(Angular);
		USP_FINISH;
		*Linear = USValues::Read<float>(Numbers(Self), TEXT("KLinearDamping"));
		*Angular = USValues::Read<float>(Numbers(Self), TEXT("KAngularDamping"));
	}
	US_NATIVE(KSetCOMOffset)
	{
		USP_GET_VECTOR(Offset);
		USP_FINISH;
		USValues::Put<FUSVector>(Numbers(Self), TEXT("KCOMOffset"), Offset);
		ServerOf(Self)->RenewHull(*Self);
	}
	US_NATIVE(KGetCOMOffset)
	{
		USP_GET_VECTOR_REF(Offset);
		USP_FINISH;
		*Offset = USValues::Read<FUSVector>(Numbers(Self), TEXT("KCOMOffset"), FUSVector(0.f, 0.f, 0.f));
	}
	US_NATIVE(KGetCOMPosition)
	{
		USP_GET_VECTOR_REF(Place);
		USP_FINISH;
		const AArenaScriptHull* const Hull = ServerOf(Self)->HullOf(*Self);
		*Place = Hull ? USUnits::ToUE2(Hull->Body->GetCenterOfMass()) : USProps().Location.Get<FUSVector>(Self);
	}
	US_NATIVE(KSetStayUpright)
	{
		USP_GET_UBOOL(bUpright);
		USP_GET_UBOOL(bRotate);
		USP_FINISH;
		USValues::Put<uint32>(Numbers(Self), TEXT("bKStayUpright"), bUpright);
		USValues::Put<uint32>(Numbers(Self), TEXT("bKAllowRotate"), bRotate);
		ServerOf(Self)->RenewHull(*Self);
	}
	US_NATIVE(KSetStayUprightParams)
	{
		USP_GET_FLOAT(Stiffness);
		USP_GET_FLOAT(Damping);
		USP_FINISH;
		USValues::Put<float>(Numbers(Self), TEXT("StayUprightStiffness"), Stiffness);
		Number(Self, TEXT("StayUprightDamping"), Damping);
	}
	US_NATIVE(KWake)
	{
		USP_FINISH;
		if (AArenaScriptHull* const Hull = ServerOf(Self)->HullOf(*Self))
		{
			Hull->Wake();
		}
	}
	US_NATIVE(KIsAwake)
	{
		USP_FINISH;
		const AArenaScriptHull* const Hull = ServerOf(Self)->HullOf(*Self);
		US_RESULT(uint32) = Hull && Hull->IsAwake() ? 1u : 0u;
	}
	US_NATIVE(KAddImpulse)
	{
		USP_GET_VECTOR(Impulse);
		USP_GET_VECTOR(Place);
		USP_GET_NAME_OPTX(Bone, NAME_None);
		USP_FINISH;
		const FVector At = Place.ToFVector();
		ServerOf(Self)->PushHull(*Self, Impulse.ToFVector(), At.IsZero() ? nullptr : &At);
	}

	US_NATIVE(KAddAngularImpulse)
	{
		USP_GET_VECTOR(Impulse);
		USP_FINISH;
		ServerOf(Self)->SpinHull(*Self, Impulse.ToFVector());
	}

	/** Actor.KRigidBodyState (its KRBVec is three floats, like a vector). */
	struct FRigidBody
	{
		FUSVector Place;
		FUSPlane Turn;
		FUSVector Velocity, Spin;
	};
	static_assert(sizeof(FRigidBody) == 52);

	FUSPlane QuatOf(FUSObject* Self)
	{
		const AArenaScriptHull* const Hull = ServerOf(Self)->HullOf(*Self);
		const FQuat Q = Hull ? Hull->GetTurn() : USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Self)).Quaternion();
		return FUSPlane{ float(Q.X), float(Q.Y), float(Q.Z), float(Q.W) };
	}

	US_NATIVE(KGetRBQuaternion)
	{
		USP_FINISH;
		US_RESULT(FUSPlane) = QuatOf(Self);
	}
	US_NATIVE(KGetRigidBodyState)
	{
		USP_GET_REF(FRigidBody, State);
		USP_FINISH;
		// (measured with vehicles that drive: Location and Velocity as they are, no units of Karma's own; the spin in radians)
		const AArenaScriptHull* const Hull = ServerOf(Self)->HullOf(*Self);
		State->Place = USProps().Location.Get<FUSVector>(Self);
		State->Turn = QuatOf(Self);
		State->Velocity = USProps().Velocity.Get<FUSVector>(Self);
		State->Spin = Hull ? FUSVector(Hull->GetKarmaSpin()) : FUSVector(0.f, 0.f, 0.f);
	}
	US_NATIVE(KRBVecToVector)
	{
		USP_GET_VECTOR(V);
		USP_FINISH;
		US_RESULT(FUSVector) = V;
	}
	US_NATIVE(SetTwistLook)
	{
		// how a body turns its waist and head is only to be seen, and every client does that by itself
		USP_GET_INT(Twist);
		USP_GET_INT(Look);
		USP_FINISH;
	}

	// ---- places ----
	US_NATIVE(AddToPackageMap)
	{
		USP_GET_STR_OPTX(Package, FString());
		USP_FINISH;
		ServerOf(Self)->AddPackageToSend(Package.IsEmpty() ? Self->Class->GetPackageName().ToString() : Package);
	}
	US_NATIVE(SetLocation)
	{
		USP_GET_VECTOR(There);
		USP_FINISH;
		US_RESULT(uint32) = ServerOf(Self)->Place(*Self, There.ToFVector()) ? 1u : 0u;
	}
	US_NATIVE(SetRotation)
	{
		USP_GET_ROTATOR(Rotation);
		USP_FINISH;
		FUSServerGame::FHit Hit;
		ServerOf(Self)->Move(*Self, FVector::ZeroVector, Rotation, Hit);
		US_RESULT(uint32) = 1u;
	}
	void MoveBy(FUSObject* Self, FUSFrame& Stack, void* Result, bool bAlong)
	{
		USP_GET_VECTOR(Way);
		USP_FINISH;
		FUSServerGame& Server = *ServerOf(Self);
		const FUSRotator Rotation = USProps().Rotation.Get<FUSRotator>(Self);
		FUSServerGame::FHit Hit;
		bool bMoved = Server.Move(*Self, Way.ToFVector(), Rotation, Hit);
		if (bAlong && Hit.Time < 1.0 && Live(Self))
		{
			FVector Rest = Way.ToFVector() * (1.0 - Hit.Time);
			Rest -= Hit.Normal * FMath::Min(Rest | Hit.Normal, 0.0);
			bMoved |= Server.Move(*Self, Rest, Rotation, Hit);
		}
		if (Live(Self) && ServerProps().IsPawn(*Self))
		{
			Server.PlaceBody(*Self);
		}
		US_RESULT(uint32) = bMoved ? 1u : 0u;
	}
	US_NATIVE(Move) { MoveBy(Self, Stack, Result, false); }
	US_NATIVE(MoveSmooth) { MoveBy(Self, Stack, Result, true); }
	US_NATIVE(AutonomousPhysics)
	{
		USP_GET_FLOAT(DeltaSeconds);
		USP_FINISH;
		ServerOf(Self)->Move(*Self, DeltaSeconds);
	}
	US_NATIVE(SetPhysics)
	{
		USP_GET_BYTE(NewPhysics);
		USP_FINISH;
		ServerOf(Self)->SetPhysics(*Self, NewPhysics);
	}
	/** Where it is on what it hangs on. */
	void NoteRelative(FUSObject& Actor, const FUSObject* Base)
	{
		if (!Base)
		{
			return;
		}
		const FUSEngineProps& P = USProps();
		const FTransform Carrier(USUnits::FromUE2(P.Rotation.Get<FUSRotator>(const_cast<FUSObject*>(Base))), At(Base));
		const FTransform Own = FTransform(USUnits::FromUE2(P.Rotation.Get<FUSRotator>(&Actor)), At(&Actor)).GetRelativeTransform(Carrier);
		USValues::Put<FUSVector>(&Actor, TEXT("RelativeLocation"), FUSVector(Own.GetLocation()));
		USValues::Put<FUSRotator>(&Actor, TEXT("RelativeRotation"), USUnits::ToUE2(Own.Rotator()));
	}
	US_NATIVE(SetBase)
	{
		USP_GET_OBJECT(NewBase);
		USP_GET_VECTOR_OPTX(Floor, FUSVector(0, 0, 1));
		USP_FINISH;
		NewBase = Live(NewBase);
		if (NewBase == Self)
		{
			return;
		}
		USValues::Put<FName>(Self, TEXT("AttachmentBone"), NAME_None);
		ServerOf(Self)->SetBase(*Self, NewBase);
		if (Live(Self))
		{
			NoteRelative(*Self, USProps().Base.Get<FUSObject*>(Self));
		}
	}
	void SetRelative(FUSObject* Self, const TOptional<FUSVector>& Place, const TOptional<FUSRotator>& Turn)
	{
		if (Place)
		{
			USValues::Put<FUSVector>(Self, TEXT("RelativeLocation"), *Place);
		}
		if (Turn)
		{
			USValues::Put<FUSRotator>(Self, TEXT("RelativeRotation"), *Turn);
		}
		FUSObject* const Base = USProps().Base.Get<FUSObject*>(Self);
		if (!Base)
		{
			return;
		}
		const FTransform Carrier(USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Base)), At(Base));
		const FTransform Own(USUnits::FromUE2(USValues::Read<FUSRotator>(Self, TEXT("RelativeRotation"))), USValues::Read<FUSVector>(Self, TEXT("RelativeLocation")).ToFVector());
		const FTransform Is = Own * Carrier;
		USProps().Rotation.Set<FUSRotator>(Self, USUnits::ToUE2(Is.Rotator()));
		ServerOf(Self)->Place(*Self, Is.GetLocation(), true);
	}
	US_NATIVE(SetRelativeLocation)
	{
		USP_GET_VECTOR(Place);
		USP_FINISH;
		SetRelative(Self, Place, {});
		US_RESULT(uint32) = 1u;
	}
	US_NATIVE(SetRelativeRotation)
	{
		USP_GET_ROTATOR(Turn);
		USP_FINISH;
		SetRelative(Self, {}, Turn);
		US_RESULT(uint32) = 1u;
	}
	US_NATIVE(SetCollision)
	{
		USP_GET_UBOOL_OPTX(bCollides, false);
		USP_GET_UBOOL_OPTX(bBlocks, false);
		USP_GET_UBOOL_OPTX(bBlocksPlayers, false);
		USP_FINISH;
		const FArenaServerProps& P = ServerProps();
		P.bCollideActors.Set(Self, bCollides != 0);
		P.bBlockActors.Set(Self, bBlocks != 0);
		FUSServerGame& Server = *ServerOf(Self);
		Server.ForgetColliding();
		if (P.IsPawn(*Self))
		{
			Server.PlaceBody(*Self);
		}
		Server.UpdateTouching(*Self);
	}
	US_NATIVE(SetCollisionSize)
	{
		USP_GET_FLOAT(Radius);
		USP_GET_FLOAT(Height);
		USP_FINISH;
		const FArenaServerProps& P = ServerProps();
		P.CollisionRadius.Set(Self, Radius);
		P.CollisionHeight.Set(Self, Height);
		FUSServerGame& Server = *ServerOf(Self);
		if (P.IsPawn(*Self))
		{
			Server.PlaceBody(*Self);
		}
		Server.UpdateTouching(*Self);
		US_RESULT(uint32) = 1u;
	}

	// ---- traces ----
	US_NATIVE(Trace)
	{
		USP_GET_VECTOR_REF(HitLocation);
		USP_GET_VECTOR_REF(HitNormal);
		USP_GET_VECTOR(End);
		USP_GET_VECTOR_OPTX(Start, FUSVector(At(Self)));
		USP_GET_UBOOL_OPTX(bActors, Self && ServerProps().bCollideActors.Get(Self));
		USP_GET_VECTOR_OPTX(Extent, FUSVector());
		USP_GET_OBJECT_REF(Material);
		USP_FINISH;
		FUSServerGame& Server = *ServerOf(Self);
		const FVector From = Start.ToFVector(), To = End.ToFVector();
		FUSServerGame::FHit Hit;
		FHitResult Native;
		*HitLocation = *HitNormal = FUSVector();
		FUSObject* Met = nullptr;
		if (Server.Trace(Self, From, To, Extent.ToFVector(), bActors != 0, Hit, &Native))
		{
			*HitLocation = FUSVector(FMath::Lerp(From, To, Hit.Time));
			*HitNormal = FUSVector(Hit.Normal);
			Met = Hit.Actor;
			if (Material != &MaterialTemp)
			{
				*Material = Native.GetComponent() && ServerProps().bWorldGeometry.Get(Met) ? Server.GetHitMaterial(Native) : nullptr;
			}
		}
		else if (Material != &MaterialTemp)
		{
			*Material = nullptr;
		}
		US_RESULT(FUSObject*) = Met;
	}
	US_NATIVE(FastTrace)
	{
		USP_GET_VECTOR(End);
		USP_GET_VECTOR_OPTX(Start, FUSVector(At(Self)));
		USP_FINISH;
		FUSServerGame::FHit Hit;
		US_RESULT(uint32) = ServerOf(Self)->TraceLevel(Self, Start.ToFVector(), End.ToFVector(), FVector::ZeroVector, Hit) ? 0u : 1u;
	}
	US_NATIVE(TraceActors)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_GET_VECTOR_REF(HitLocation);
		USP_GET_VECTOR_REF(HitNormal);
		USP_GET_VECTOR(End);
		USP_GET_VECTOR_OPTX(Start, FUSVector(At(Self)));
		USP_GET_VECTOR_OPTX(Extent, FUSVector());
		USP_FINISH;
		const FVector From = Start.ToFVector(), To = End.ToFVector(), Size = Extent.ToFVector();
		TArray<FUSServerGame::FHit> Hits;
		ServerOf(Self)->TraceAll(Self, From, To, Size, Hits);
		const FUSClass* const Base = AsClass(BaseClass);
		int32 Next = 0;
		USRunIterator(Stack, [&]
		{
			while (Next < Hits.Num())
			{
				const FUSServerGame::FHit& Hit = Hits[Next++];
				if (Live(Hit.Actor) && (!Base || Hit.Actor->Class->IsChildOf(Base)))
				{
					*Out = Hit.Actor;
					*HitLocation = FUSVector(FMath::Lerp(From, To, Hit.Time));
					*HitNormal = FUSVector(Hit.Normal);
					return true;
				}
			}
			*Out = nullptr;
			return false;
		});
	}
	US_NATIVE(TraceThisActor)
	{
		USP_GET_VECTOR_REF(HitLocation);
		USP_GET_VECTOR_REF(HitNormal);
		USP_GET_VECTOR(End);
		USP_GET_VECTOR(Start);
		USP_GET_VECTOR_OPTX(Extent, FUSVector());
		USP_FINISH;
		// (true: the line misses it)
		const FVector From = Start.ToFVector(), To = End.ToFVector();
		FUSServerGame::FHit Hit;
		const bool bHit = ServerOf(Self)->TraceOne(*Self, From, To, Extent.ToFVector(), Hit);
		if (bHit)
		{
			*HitLocation = FUSVector(FMath::Lerp(From, To, Hit.Time));
			*HitNormal = FUSVector(Hit.Normal);
		}
		US_RESULT(uint32) = bHit ? 0u : 1u;
	}

	// ---- who is around ----
	US_NATIVE(TouchingActors)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_FINISH;
		Iterate(Stack, Out, AsClass(BaseClass), USValues::ReadObjects(Self, TEXT("Touching")), [](FUSObject&) { return true; });
	}
	void Around(FUSObject* Self, FUSFrame& Stack, bool bColliding, bool bVisible)
	{
		USP_GET_OBJECT(BaseClass);
		USP_GET_OBJECT_REF(Out);
		USP_GET_FLOAT_OPTX(Radius, 0.f);
		USP_GET_VECTOR_OPTX(Center, FUSVector(At(Self)));
		USP_GET_UBOOL_OPTX(bIgnoreHidden, false);
		USP_FINISH;
		FUSServerGame& Server = *ServerOf(Self);
		const FVector Middle = Center.ToFVector();
		// (measured on DM-Rankin, at eight places with radii of 0 to 900: RadiusActors and VisibleActors have those whose cylinder is as near, CollidingActors
		// those whose middle is. Without a radius VisibleActors has all, the others have next to none)
		const bool bAll = Radius == 0.f && bVisible && !bColliding;
		TArray<FUSObject*> Those = bColliding ? TArray<FUSObject*>(Server.GetColliding()) : Server.GetActors();
		const FUSClass* const Kind = AsClass(BaseClass);
		TSet<FUSObject*> Solid;
		if (bColliding && Radius > 0.f && (!Kind || !ServerProps().Pawn || !Kind->IsChildOf(ServerProps().Pawn)))
		{
			// (... and of the level what has its middle in there)
			Server.FindScenery(Middle, Radius, Solid);
			for (FUSObject* const Part : Solid)
			{
				Those.AddUnique(Part);
			}
		}
		Iterate(Stack, Out, AsClass(BaseClass), Those, [&](FUSObject& Its)
		{
			const double Reach = Radius + (bColliding ? 0.f : ServerProps().CollisionRadius.Get(&Its));
			FUSServerGame::FHit Hit;
			return (bAll || Solid.Contains(&Its) || (FVector::DistSquared(At(&Its), Middle) < FMath::Square(Reach) && !(bColliding && (ServerProps().IsVolume(Its) || ServerProps().IsStatic(Its)))))
				&& !(bIgnoreHidden && USProps().bHidden.Get<uint32>(&Its)) && !(bVisible && Server.TraceLevel(Self, Middle, At(&Its), FVector::ZeroVector, Hit) && Hit.Actor != &Its);
		});
	}
	US_NATIVE(RadiusActors) { Around(Self, Stack, false, false); }
	US_NATIVE(VisibleActors) { Around(Self, Stack, false, true); }
	US_NATIVE(CollidingActors) { Around(Self, Stack, true, false); }
	US_NATIVE(VisibleCollidingActors) { Around(Self, Stack, true, true); }
	US_NATIVE(HurtRadius)
	{
		USP_GET_FLOAT(Damage);
		USP_GET_FLOAT(Radius);
		USP_GET_OBJECT(DamageType);
		USP_GET_FLOAT(Momentum);
		USP_GET_VECTOR(HitLocation);
		USP_FINISH;
		ServerOf(Self)->HurtRadius(*Self, Damage, Radius, DamageType, Momentum, HitLocation.ToFVector());
	}
	US_NATIVE(Encompasses)
	{
		USP_GET_OBJECT(Other);
		USP_FINISH;
		US_RESULT(uint32) = Live(Other) && ServerOf(Self)->Contains(*Self, At(Other)) ? 1u : 0u;
	}
	US_NATIVE(OnlyAffectPawns)
	{
		USP_GET_UBOOL(bOnly);
		USP_FINISH;
		USValues::Put<uint32>(Self, TEXT("bOnlyAffectPawns"), bOnly ? 1u : 0u);
	}
	US_NATIVE(GetURLMap)
	{
		USP_GET_UBOOL_OPTX(bOptions, false);
		USP_FINISH;
		const FUSServerGame& Server = *ServerOf(Self);
		US_RESULT(FString) = Server.GetMapName() + (bOptions ? Server.GetOptions() : FString());
	}
	US_NATIVE(GetUrlOption)
	{
		USP_GET_STR(Option);
		USP_FINISH;
		FString Value;
		TArray<FString> Parts;
		ServerOf(Self)->GetOptions().ParseIntoArray(Parts, TEXT("?"));
		for (const FString& Part : Parts)
		{
			FString Key, Its;
			if (Part.Split(TEXT("="), &Key, &Its) ? Key.Equals(Option, ESearchCase::IgnoreCase) : Part.Equals(Option, ESearchCase::IgnoreCase))
			{
				Value = Its;
				break;
			}
		}
		US_RESULT(FString) = Value;
	}
	US_NATIVE(SetViewTarget)
	{
		USP_GET_OBJECT(Target);
		USP_FINISH;
		USValues::Put<FUSObject*>(Self, TEXT("ViewTarget"), Live(Target) ? Target : Self);
	}
	US_NATIVE(GetLocalURL)
	{
		USP_FINISH;
		US_RESULT(FString) = ServerOf(Self)->GetLocalUrl();
	}
	US_NATIVE(GetMapName)
	{
		USP_GET_STR(Prefix);
		USP_GET_STR(Name);
		USP_GET_INT(Dir);
		USP_FINISH;
		// (measured: the maps whose names begin so, as their folder lists them, the last first, and round again; a name without its ending comes back if there is
		// such a map, and everything else gives the first of them)
		TArray<FString> Maps;
		const TArray<FString> All = FUSRuntime::Get().GetPackageFilenames(TEXT("Maps"), TEXT("*.ut2"));
		TArray<FString> Listed;
		IFileManager::Get().FindFiles(Listed, *(FPaths::GetPath(FUSRuntime::Get().FindPackageFile(ServerOf(Self)->GetMapName())) / TEXT("*.ut2")), true, false);
		for (int32 i = Listed.Num() - 1; i >= 0; --i)
		{
			Maps.AddUnique(Listed[i]);
		}
		for (const FString& File : All)
		{
			Maps.AddUnique(FPaths::GetCleanFilename(File));
		}
		if (Maps.ContainsByPredicate([&Name](const FString& Its) { return FPaths::GetBaseFilename(Its).Equals(Name, ESearchCase::IgnoreCase); }))
		{
			US_RESULT(FString) = Name;
			return;
		}
		Maps.RemoveAll([&Prefix](const FString& Its) { return !Prefix.IsEmpty() && !Its.StartsWith(Prefix, ESearchCase::IgnoreCase); });
		const int32 At = Maps.IndexOfByPredicate([&Name](const FString& Its) { return Its.Equals(Name, ESearchCase::IgnoreCase); });
		US_RESULT(FString) = Maps.IsEmpty() ? FString() : At == INDEX_NONE ? Maps[0] : Maps[(At + FMath::Sign(Dir) + Maps.Num()) % Maps.Num()];
	}
	US_NATIVE(ReachedDestination)
	{
		USP_GET_OBJECT(Goal);
		USP_FINISH;
		US_RESULT(uint32) = Live(Goal) && ServerOf(Self)->HasReached(*Self, *Goal) ? 1u : 0u;
	}
	US_NATIVE(ForceCrouch)
	{
		USP_FINISH;
		USValues::Put<uint32>(Self, TEXT("bWantsToCrouch"), 1u);
	}
	US_NATIVE(SetViewPitch)
	{
		USP_GET_INT(Pitch);
		USP_FINISH;
		USValues::Put<uint8>(Self, TEXT("ViewPitch"), uint8((Pitch >> 8) & 255));
	}
	/** The only one that the game asks for is its player's profile (GameInfo.InitGame, ?SaveGame=). */
	US_NATIVE(LoadDataObject)
	{
		USP_GET_OBJECT(Class);
		USP_GET_STR(Name);
		USP_GET_STR(Package);
		USP_FINISH;
		US_RESULT(FUSObject*) = Package.Equals(ArenaScriptLadder::SaveGame, ESearchCase::IgnoreCase) ? ArenaScriptLadder::MakeProfile(*ServerOf(Self)) : nullptr;
	}
	US_NATIVE(SavePackage)
	{
		USP_GET_STR(Package);
		USP_FINISH;
		US_RESULT(uint32) = Package.Equals(ArenaScriptLadder::SaveGame, ESearchCase::IgnoreCase) && ArenaScriptLadder::Leave() ? 1u : 0u;
	}
	US_NATIVE(GetTickRate)
	{
		USP_FINISH;
		US_RESULT(float) = 1.f / FMath::Max(float(FApp::GetDeltaTime()), 0.001f);
	}
	US_NATIVE(CheckSpeedHack)
	{
		USP_GET_FLOAT(DeltaSeconds);
		USP_FINISH;
		// how much more time his moves have taken than has gone by here (LevelInfo's limits). True: it is all right.
		FUSObject* const Level = ServerOf(Self)->Level;
		const float Most = USValues::Read<float>(Level, TEXT("MaxTimeMargin"));
		const float Last = USValues::Read<float>(Self, TEXT("ServerTimeStamp"));
		if (Most <= 0.f || Last <= 0.f)
		{
			US_RESULT(uint32) = 1u;
			return;
		}
		const float Gone = FMath::Max(USProps().TimeSeconds.Get<float>(Level) - Last, 0.f) * FMath::Max(USValues::Read<float>(Level, TEXT("TimeMarginSlack")), 1.f);
		const float Margin = FMath::Max(USValues::Read<float>(Self, TEXT("TimeMargin")) + DeltaSeconds - Gone, USValues::Read<float>(Level, TEXT("MinTimeMargin")));
		USValues::Put<float>(Self, TEXT("TimeMargin"), FMath::Min(Margin, 2.f * Most));
		US_RESULT(uint32) = Margin <= Most ? 1u : 0u;
	}


	// ---- players ----
	void PlayIts(FUSObject* Self, FUSFrame& Stack, bool bAttenuates, bool bOwned)
	{
		USP_GET_OBJECT(Sound);
		USP_GET_BYTE_OPTX(Slot, 0);
		USP_GET_FLOAT_OPTX(Volume, USValues::Read<float>(Self, TEXT("TransientSoundVolume")));
		USP_GET_UBOOL_OPTX(bNoOverride, false);
		USP_GET_FLOAT_OPTX(Radius, USValues::Read<float>(Self, TEXT("TransientSoundRadius")));
		USP_GET_FLOAT_OPTX(Pitch, 1.f);
		USP_GET_UBOOL_OPTX(bAttenuate, bAttenuates);
		USP_FINISH;
		if (FArenaScriptReplication* const Net = Sound ? ServerOf(Self)->Net : nullptr)
		{
			Net->PlaySound(*Self, *Sound, Slot, Volume, bNoOverride != 0, Radius, Pitch, bAttenuate != 0, bOwned);
		}
	}
	US_NATIVE(PlaySound) { PlayIts(Self, Stack, true, false); }
	US_NATIVE(PlayOwnedSound) { PlayIts(Self, Stack, false, true); }
	const FUE2ServerConnection* ConnOf(const FUSObject* Player)
	{
		const FArenaScriptReplication* const Net = ServerOf(Player)->Net;
		return Net ? Net->ConnOf(Player) : nullptr;
	}
	US_NATIVE(GetPlayerIDHash)
	{
		USP_FINISH;
		const FUE2ServerConnection* const Conn = ConnOf(Self);
		US_RESULT(FString) = Conn ? Conn->PlayerHashId : FString();
	}
	US_NATIVE(GetPlayerNetworkAddress)
	{
		USP_FINISH;
		const FUE2ServerConnection* const Conn = ConnOf(Self);
		US_RESULT(FString) = Conn ? Conn->GetAddrString() : FString();
	}

	// ---- those whom the computer leads (ArenaScriptMinds.h) ----
	FArenaScriptMinds& MindsOf(const FUSObject* O) { return *ServerOf(O)->Minds; }
	void Await(FUSObject* Self, int32 Action, bool bWait)
	{
		if (bWait && Self->StateFrame)
		{
			Self->StateFrame->LatentAction = Action;
		}
	}
	US_NATIVE(MoveTo)
	{
		USP_GET_VECTOR(Place);
		USP_GET_OBJECT_OPTX(View, nullptr);
		USP_GET_UBOOL_OPTX(bWalk, false);
		USP_FINISH;
		Await(Self, FArenaScriptMinds::MoveTo, MindsOf(Self).Begin(*Self, Place.ToFVector(), nullptr, Live(View), 0.f, false, bWalk != 0));
	}
	US_NATIVE(MoveToward)
	{
		USP_GET_OBJECT(Target);
		USP_GET_OBJECT_OPTX(View, nullptr);
		USP_GET_FLOAT_OPTX(Offset, 0.f);
		USP_GET_UBOOL_OPTX(bStrafe, false);
		USP_GET_UBOOL_OPTX(bWalk, false);
		USP_FINISH;
		Await(Self, FArenaScriptMinds::MoveToward, Live(Target) && MindsOf(Self).Begin(*Self, FVector::ZeroVector, Target, Live(View), Offset, bStrafe != 0, bWalk != 0));
	}
	US_NATIVE(FinishRotation)
	{
		USP_FINISH;
		Await(Self, FArenaScriptMinds::FinishRotation, true);
	}
	US_NATIVE(WaitForLanding)
	{
		USP_FINISH;
		FUSObject* const Pawn = Live(USProps().ControllerPawn.Get<FUSObject*>(Self));
		Await(Self, FArenaScriptMinds::WaitForLanding, Pawn && USProps().Physics.Get<uint8>(Pawn) == 2);
	}
	US_NATIVE(WaitToSeeEnemy)
	{
		USP_FINISH;
		Await(Self, FArenaScriptMinds::WaitToSeeEnemy, Live(USValues::Read<FUSObject*>(Self, TEXT("Enemy"))) != nullptr);
	}
	US_NATIVE(InLatentExecution)
	{
		USP_GET_INT(Action);
		USP_FINISH;
		US_RESULT(uint32) = Self->StateFrame && Self->StateFrame->LatentAction == Action ? 1u : 0u;
	}
	US_NATIVE(StopWaiting)
	{
		USP_FINISH;
		if (Self->StateFrame && Self->StateFrame->LatentAction == USLatent::Sleep)
		{
			Self->StateFrame->LatentFloat = -1.f;
		}
	}
	US_NATIVE(EndClimbLadder)
	{
		USP_FINISH;
		if (Self->StateFrame && (Self->StateFrame->LatentAction == FArenaScriptMinds::MoveTo || Self->StateFrame->LatentAction == FArenaScriptMinds::MoveToward))
		{
			USValues::Put<float>(Self, TEXT("MoveTimer"), -1.f);
		}
	}
	US_NATIVE(CanSee)
	{
		USP_GET_OBJECT(Other);
		USP_FINISH;
		US_RESULT(uint32) = Live(Other) && MindsOf(Self).CanSee(*Self, *Other) ? 1u : 0u;
	}
	US_NATIVE(FindPathTo)
	{
		USP_GET_VECTOR(Place);
		USP_FINISH;
		US_RESULT(FUSObject*) = MindsOf(Self).FindPathTo(*Self, Place.ToFVector());
	}
	US_NATIVE(FindPathToward)
	{
		USP_GET_OBJECT(Goal);
		USP_GET_UBOOL_OPTX(bDetours, false);
		USP_FINISH;
		US_RESULT(FUSObject*) = Live(Goal) ? MindsOf(Self).FindPathToward(*Self, *Goal, bDetours != 0) : nullptr;
	}
	US_NATIVE(FindPathToIntercept)
	{
		USP_GET_OBJECT(Whom);
		USP_GET_OBJECT(Goal);
		USP_GET_UBOOL_OPTX(bDetours, false);
		USP_FINISH;
		US_RESULT(FUSObject*) = Live(Whom) ? MindsOf(Self).FindPathToIntercept(*Self, *Whom, Live(Goal), bDetours != 0) : nullptr;
	}
	US_NATIVE(FindPathTowardNearest)
	{
		USP_GET_OBJECT(Kind);
		USP_GET_UBOOL_OPTX(bDetours, false);
		USP_FINISH;
		const FUSClass* const Class = AsClass(Kind);
		US_RESULT(FUSObject*) = Class ? MindsOf(Self).FindPathTowardNearest(*Self, *Class, bDetours != 0) : nullptr;
	}
	US_NATIVE(FindRandomDest)
	{
		USP_FINISH;
		US_RESULT(FUSObject*) = MindsOf(Self).FindRandomDest(*Self);
	}
	US_NATIVE(FindBestInventoryPath)
	{
		USP_GET_FLOAT_REF(Weight);
		USP_FINISH;
		US_RESULT(FUSObject*) = MindsOf(Self).FindBestInventory(*Self, *Weight);
	}
	US_NATIVE(FindBestSuperPickup)
	{
		USP_GET_FLOAT(Far);
		USP_FINISH;
		US_RESULT(FUSObject*) = MindsOf(Self).FindBestSuperPickup(*Self, Far);
	}
	US_NATIVE(CanMakePathTo)
	{
		USP_GET_OBJECT(Next);
		USP_FINISH;
		US_RESULT(uint32) = Live(Next) && MindsOf(Self).CanJoinPaths(*Self, *Next) ? 1u : 0u;
	}
	US_NATIVE(ActorReachable)
	{
		USP_GET_OBJECT(Goal);
		USP_FINISH;
		US_RESULT(uint32) = Live(Goal) && MindsOf(Self).ActorReachable(*Self, *Goal) ? 1u : 0u;
	}
	US_NATIVE(PointReachable)
	{
		USP_GET_VECTOR(Place);
		USP_FINISH;
		FUSObject* const Pawn = Live(USProps().ControllerPawn.Get<FUSObject*>(Self));
		US_RESULT(uint32) = Pawn && MindsOf(Self).CanReach(*Pawn, Place.ToFVector(), nullptr) ? 1u : 0u;
	}
	US_NATIVE(PickWallAdjust)
	{
		USP_GET_VECTOR(Normal);
		USP_FINISH;
		US_RESULT(uint32) = MindsOf(Self).PickWallAdjust(*Self, Normal.ToFVector()) ? 1u : 0u;
	}
	US_NATIVE(EAdjustJump)
	{
		USP_GET_FLOAT(BaseZ);
		USP_GET_FLOAT(Speed);
		USP_FINISH;
		US_RESULT(FUSVector) = FUSVector(MindsOf(Self).AdjustJump(*Self, BaseZ, Speed));
	}
	void Pick(FUSObject* Self, FUSFrame& Stack, void* Result, bool bAny)
	{
		USP_GET_FLOAT_REF(Aim);
		USP_GET_FLOAT_REF(Distance);
		USP_GET_VECTOR(Way);
		USP_GET_VECTOR(From);
		USP_GET_FLOAT_OPTX(Range, UE_BIG_NUMBER);
		USP_FINISH;
		US_RESULT(FUSObject*) = MindsOf(Self).PickTarget(*Self, *Aim, *Distance, Way.ToFVector(), From.ToFVector(), Range, bAny);
	}
	US_NATIVE(PickTarget) { Pick(Self, Stack, Result, false); }
	US_NATIVE(PickAnyTarget) { Pick(Self, Stack, Result, true); }
	US_NATIVE(SetBaseDistance)
	{
		USP_GET_INT(Team);
		USP_FINISH;
		MindsOf(Self).MeasureFrom(*Self, Team);
	}
	US_NATIVE(MakeNoise)
	{
		USP_GET_FLOAT(Loudness);
		USP_FINISH;
		MindsOf(Self).Noise(*Self, Loudness);
	}
	US_NATIVE(SuggestFallVelocity)
	{
		USP_GET_VECTOR(To);
		USP_GET_VECTOR(From);
		USP_GET_FLOAT(MaxZ);
		USP_GET_FLOAT(MaxSpeed);
		USP_FINISH;
		FUSObject* const Volume = USProps().PhysicsVolume.Get<FUSObject*>(Self);
		const double Gravity = Volume ? -USProps().Gravity.Get<FUSVector>(Volume).Z : 950.0;
		US_RESULT(FUSVector) = FUSVector(FArenaScriptMinds::SuggestFall(To.ToFVector(), From.ToFVector(), MaxZ, MaxSpeed, FMath::Max(Gravity, 1.0)));
	}
	/** Pawn.Get4WayDirection: 0 forward, 1 back, 2 left, 3 right (the order of xPawn.DoubleJumpAnims). */
	US_NATIVE(Get4WayDirection)
	{
		USP_FINISH;
		const FRotationMatrix Its(FRotator(0.0, USUnits::FromUE2(USProps().Rotation.Get<FUSRotator>(Self)).Yaw, 0.0));
		const FVector Way = USProps().Velocity.Get<FUSVector>(Self).ToFVector();
		const double Ahead = Way | Its.GetUnitAxis(EAxis::X), Right = Way | Its.GetUnitAxis(EAxis::Y);
		US_RESULT(int32) = FMath::Abs(Ahead) >= FMath::Abs(Right) ? (Ahead >= 0.0 ? 0 : 1) : (Right < 0.0 ? 2 : 3);
	}

	// =========================================================================================

	constexpr FUSNativeEntry Entries[] = {
		{ TEXT("Actor"), TEXT("AddToPackageMap"), &AddToPackageMap },
		{ TEXT("Actor"), TEXT("KSetMass"), &KSetMass }, { TEXT("Actor"), TEXT("KGetMass"), &KGetMass }, { TEXT("Actor"), TEXT("KSetFriction"), &KSetFriction },
		{ TEXT("Actor"), TEXT("KGetFriction"), &KGetFriction }, { TEXT("Actor"), TEXT("KSetRestitution"), &KSetRestitution }, { TEXT("Actor"), TEXT("KGetRestitution"), &KGetRestitution },
		{ TEXT("Actor"), TEXT("KSetImpactThreshold"), &KSetImpactThreshold }, { TEXT("Actor"), TEXT("KGetImpactThreshold"), &KGetImpactThreshold },
		{ TEXT("Actor"), TEXT("KSetActorGravScale"), &KSetActorGravScale }, { TEXT("Actor"), TEXT("KGetActorGravScale"), &KGetActorGravScale },
		{ TEXT("Actor"), TEXT("KSetDampingProps"), &KSetDampingProps }, { TEXT("Actor"), TEXT("KGetDampingProps"), &KGetDampingProps },
		{ TEXT("Actor"), TEXT("KSetCOMOffset"), &KSetCOMOffset }, { TEXT("Actor"), TEXT("KGetCOMOffset"), &KGetCOMOffset }, { TEXT("Actor"), TEXT("KGetCOMPosition"), &KGetCOMPosition },
		{ TEXT("Actor"), TEXT("KSetStayUpright"), &KSetStayUpright }, { TEXT("Actor"), TEXT("KSetStayUprightParams"), &KSetStayUprightParams },
		{ TEXT("Actor"), TEXT("KWake"), &KWake }, { TEXT("Actor"), TEXT("KIsAwake"), &KIsAwake }, { TEXT("Actor"), TEXT("KAddImpulse"), &KAddImpulse },
		{ TEXT("Actor"), TEXT("KAddAngularImpulse"), &KAddAngularImpulse }, { TEXT("Actor"), TEXT("KGetRBQuaternion"), &KGetRBQuaternion },
		{ TEXT("Actor"), TEXT("KGetRigidBodyState"), &KGetRigidBodyState }, { TEXT("Actor"), TEXT("KRBVecToVector"), &KRBVecToVector },
		{ TEXT("Actor"), TEXT("KRBVecFromVector"), &KRBVecToVector }, { TEXT("Pawn"), TEXT("SetTwistLook"), &SetTwistLook },
		{ TEXT("Controller"), TEXT("MoveTo"), &MoveTo }, { TEXT("Controller"), TEXT("MoveToward"), &MoveToward }, { TEXT("Controller"), TEXT("FinishRotation"), &FinishRotation },
		{ TEXT("Controller"), TEXT("WaitForLanding"), &WaitForLanding }, { TEXT("AIController"), TEXT("WaitToSeeEnemy"), &WaitToSeeEnemy },
		{ TEXT("Controller"), TEXT("InLatentExecution"), &InLatentExecution }, { TEXT("Controller"), TEXT("StopWaiting"), &StopWaiting }, { TEXT("Controller"), TEXT("EndClimbLadder"), &EndClimbLadder },
		{ TEXT("Controller"), TEXT("CanSee"), &CanSee }, { TEXT("Controller"), TEXT("FindPathTo"), &FindPathTo }, { TEXT("Controller"), TEXT("FindPathToward"), &FindPathToward },
		{ TEXT("Controller"), TEXT("FindPathToIntercept"), &FindPathToIntercept }, { TEXT("Controller"), TEXT("FindPathTowardNearest"), &FindPathTowardNearest },
		{ TEXT("Controller"), TEXT("FindRandomDest"), &FindRandomDest }, { TEXT("Controller"), TEXT("FindBestInventoryPath"), &FindBestInventoryPath },
		{ TEXT("Controller"), TEXT("FindBestSuperPickup"), &FindBestSuperPickup }, { TEXT("Controller"), TEXT("CanMakePathTo"), &CanMakePathTo },
		{ TEXT("Controller"), TEXT("actorReachable"), &ActorReachable }, { TEXT("Controller"), TEXT("pointReachable"), &PointReachable },
		{ TEXT("Controller"), TEXT("PickWallAdjust"), &PickWallAdjust }, { TEXT("Controller"), TEXT("EAdjustJump"), &EAdjustJump },
		{ TEXT("Controller"), TEXT("PickTarget"), &PickTarget }, { TEXT("Controller"), TEXT("PickAnyTarget"), &PickAnyTarget },
		{ TEXT("NavigationPoint"), TEXT("SetBaseDistance"), &SetBaseDistance }, { TEXT("Actor"), TEXT("MakeNoise"), &MakeNoise },
		{ TEXT("Actor"), TEXT("SuggestFallVelocity"), &SuggestFallVelocity }, { TEXT("Pawn"), TEXT("Get4WayDirection"), &Get4WayDirection },
		{ TEXT("Actor"), TEXT("PlaySound"), &PlaySound }, { TEXT("Actor"), TEXT("PlayOwnedSound"), &PlayOwnedSound },
		{ TEXT("PlayerController"), TEXT("GetPlayerIDHash"), &GetPlayerIDHash }, { TEXT("PlayerController"), TEXT("GetPlayerNetworkAddress"), &GetPlayerNetworkAddress },
		{ TEXT("Actor"), TEXT("SetLocation"), &SetLocation }, { TEXT("Actor"), TEXT("SetRotation"), &SetRotation }, { TEXT("Actor"), TEXT("Move"), &Move },
		{ TEXT("Actor"), TEXT("MoveSmooth"), &MoveSmooth }, { TEXT("Actor"), TEXT("AutonomousPhysics"), &AutonomousPhysics }, { TEXT("Actor"), TEXT("SetPhysics"), &SetPhysics },
		{ TEXT("Actor"), TEXT("SetBase"), &SetBase }, { TEXT("Actor"), TEXT("SetRelativeLocation"), &SetRelativeLocation }, { TEXT("Actor"), TEXT("SetRelativeRotation"), &SetRelativeRotation },
		{ TEXT("Actor"), TEXT("SetCollision"), &SetCollision }, { TEXT("Actor"), TEXT("SetCollisionSize"), &SetCollisionSize },
		{ TEXT("Actor"), TEXT("Trace"), &Trace }, { TEXT("Actor"), TEXT("FastTrace"), &FastTrace }, { TEXT("Actor"), TEXT("TraceActors"), &TraceActors },
		{ TEXT("Actor"), TEXT("TraceThisActor"), &TraceThisActor }, { TEXT("Actor"), TEXT("TouchingActors"), &TouchingActors }, { TEXT("Actor"), TEXT("RadiusActors"), &RadiusActors },
		{ TEXT("Actor"), TEXT("VisibleActors"), &VisibleActors }, { TEXT("Actor"), TEXT("CollidingActors"), &CollidingActors },
		{ TEXT("Actor"), TEXT("VisibleCollidingActors"), &VisibleCollidingActors }, { TEXT("Actor"), TEXT("HurtRadius"), &HurtRadius }, { TEXT("Projectile"), TEXT("HurtRadius"), &HurtRadius },
		{ TEXT("Volume"), TEXT("Encompasses"), &Encompasses }, { TEXT("Actor"), TEXT("OnlyAffectPawns"), &OnlyAffectPawns }, { TEXT("Actor"), TEXT("GetURLMap"), &GetURLMap },
		{ TEXT("Actor"), TEXT("GetMapName"), &GetMapName }, { TEXT("LevelInfo"), TEXT("GetLocalURL"), &GetLocalURL },
		{ TEXT("Actor"), TEXT("GetUrlOption"), &GetUrlOption }, { TEXT("PlayerController"), TEXT("SetViewTarget"), &SetViewTarget },
		{ TEXT("Pawn"), TEXT("ReachedDestination"), &ReachedDestination }, { TEXT("Pawn"), TEXT("ForceCrouch"), &ForceCrouch }, { TEXT("Pawn"), TEXT("SetViewPitch"), &SetViewPitch },
		{ TEXT("GameInfo"), TEXT("LoadDataObject"), &LoadDataObject }, { TEXT("GameInfo"), TEXT("SavePackage"), &SavePackage },
		{ TEXT("GameInfo"), TEXT("GetCurrentTickRate"), &GetTickRate }, { TEXT("PlayerController"), TEXT("CheckSpeedHack"), &CheckSpeedHack },
	};
	constexpr int32 NumEntries = UE_ARRAY_COUNT(Entries);
	FUSNativeFunc Before[NumEntries] = {};

	template <int32 N>
	void Choose(FUSObject* Self, FUSFrame& Stack, void* Result)
	{
		if (ServerOf(Self))
		{
			Entries[N].Func(Self, Stack, Result);
		}
		else if (Before[N])
		{
			Before[N](Self, Stack, Result);
		}
		else
		{
			USNatives::CallMissing(&Choose<N>, Self, Stack, Result);
		}
	}

	template <int32... N>
	void RegisterAll(TIntegerSequence<int32, N...>)
	{
		static const FUSNativeFunc Choices[] = { &Choose<N>... };
		for (int32 i = 0; i < NumEntries; ++i)
		{
			const FUSNativeFunc Had = USNatives::Find(FName(Entries[i].ClassName), FName(Entries[i].FuncName));
			if (Had == Choices[i])
			{
				continue;
			}
			Before[i] = Had;
			const FUSNativeEntry Entry{ Entries[i].ClassName, Entries[i].FuncName, Choices[i] };
			USNatives::Register(&Entry, 1, !Had);
		}
	}
}

void USServerNatives::Register()
{
	using namespace USServerNativesLocal;
	RegisterAll(TMakeIntegerSequence<int32, NumEntries>());
}

#endif // OPENUT2K4_USCRIPT_ENABLED
