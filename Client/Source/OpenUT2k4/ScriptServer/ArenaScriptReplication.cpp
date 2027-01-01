// The script game server's actors for those who have joined. See ArenaScriptReplication.h.

#include "ArenaScriptReplication.h"

#include "ArenaScriptVoice.h"

#if OPENUT2K4_USCRIPT_ENABLED && OPENUT2K4_UE2SERVER_BUILD

#include "ArenaScriptProps.h"
#include "ArenaScriptServer.h"
#include "../Net/UE2NetLog.h"
#include "../Net/UE2ServerConnection.h"
#include "../UScript/UScriptRuntime.h"

namespace
{
	const FName VectorName(TEXT("Vector")), RotatorName(TEXT("Rotator")), PlaneName(TEXT("Plane")), PositionName(TEXT("CompressedPosition"));
	const FName LocationName(TEXT("Location")), RotationName(TEXT("Rotation")), VelocityName(TEXT("Velocity")), RoleName(TEXT("Role")), RemoteRoleName(TEXT("RemoteRole"));
	constexpr uint8 RoleSimulated = 2, RoleAutonomous = 3, RoleAuthority = 4;

	FVector3f Where(const FUSObject& Its)
	{
		return FVector3f(ServerProps().At(Its));
	}
}

FArenaScriptReplication::FArenaScriptReplication(FUE2Server& InServer, FUSServerGame& InGame)
	: Voice(MakeUnique<FArenaScriptVoice>(InServer, InGame, *this)), Server(InServer), Game(InGame)
{
	FUSClass* const Actor = FUSRuntime::Get().ActorClass;
	for (const TPair<FUSPropRef*, const TCHAR*>& Its : { TPair<FUSPropRef*, const TCHAR*>(&P.bNetInitial, TEXT("bNetInitial")), { &P.bDemoRecording, TEXT("bDemoRecording") },
		{ &P.bAlwaysRelevant, TEXT("bAlwaysRelevant") }, { &P.bOnlyRelevantToOwner, TEXT("bOnlyRelevantToOwner") }, { &P.bOnlyOwnerSee, TEXT("bOnlyOwnerSee") }, { &P.bTearOff, TEXT("bTearOff") },
		{ &P.bBlockActors, TEXT("bBlockActors") }, { &P.NetUpdateTime, TEXT("NetUpdateTime") }, { &P.NetUpdateFrequency, TEXT("NetUpdateFrequency") }, { &P.NetPriority, TEXT("NetPriority") },
		{ &P.AmbientSound, TEXT("AmbientSound") }, { &P.bCollideActors, TEXT("bCollideActors") } })
	{
		Its.Key->Resolve(Actor, Its.Value);
	}
	const FArenaServerProps& S = ServerProps();
	P.bUseCompressedPosition.Resolve(S.Pawn, TEXT("bUseCompressedPosition"));
	P.Controller.Resolve(S.Pawn, TEXT("Controller"));
	P.Pawn.Resolve(S.Controller, TEXT("Pawn"));
	P.ViewTarget.Resolve(S.PlayerController, TEXT("ViewTarget"));
	Game.OnDestroyed.BindRaw(this, &FArenaScriptReplication::Gone);
	Game.Net = this;
}

FArenaScriptReplication::~FArenaScriptReplication()
{
	Game.OnDestroyed.Unbind();
	Game.Net = nullptr;
}

// =============================================================================================
// Players
// =============================================================================================

FUE2ServerConnection* FArenaScriptReplication::ConnOf(const FUSObject* Player) const
{
	const FRemote* const Its = Player ? Players.FindByPredicate([Player](const FRemote& R) { return R.Player == Player; }) : nullptr;
	return Its ? Server.FindConnection(Its->ConnId) : nullptr;
}

int32 FArenaScriptReplication::OwnerOf(const FUSObject* Its) const
{
	const FUSEngineProps& E = USProps();
	for (int32 i = 0; Its && i < 16 && Players.Num() > 0; ++i)
	{
		if (const FRemote* const Remote = Players.FindByPredicate([Its](const FRemote& R) { return R.Player == Its; }))
		{
			return Remote->ConnId;
		}
		Its = E.Owner.Get<FUSObject*>(const_cast<FUSObject*>(Its));
	}
	return 0;
}

FUSObject* FArenaScriptReplication::ViewerOf(const FRemote& Remote) const
{
	FUSObject* Its = P.ViewTarget.Get<FUSObject*>(Remote.Player);
	if (!Its || Its->IsPendingKill() || Its == Remote.Player)
	{
		Its = P.Pawn.Get<FUSObject*>(Remote.Player);
	}
	return Its && !Its->IsPendingKill() ? Its : Remote.Player;
}

bool FArenaScriptReplication::GetView(int32 ConnId, FVector3f& Out) const
{
	const FRemote* const Remote = FindPlayer(ConnId);
	if (!Remote)
	{
		return false;
	}
	const FUSObject* const Its = ViewerOf(*Remote);
	Out = Where(*Its);
	if (ServerProps().IsPawn(*Its))
	{
		Out.Z += USValues::Read<float>(Its, TEXT("BaseEyeHeight"));
	}
	return true;
}

void FArenaScriptReplication::PreLogin(const FUE2ServerConnection& Conn, const FString& Url, FString& OutFailCode, FString& OutFailText)
{
	FUSFunction* const F = USVM::FindFunction(Game.Game, TEXT("PreLogin"));
	if (!F)
	{
		return;
	}
	const int32 Q = Url.Find(TEXT("?"));
	FUSParms Parms(F);
	Parms.Str(Q != INDEX_NONE ? Url.Mid(Q) : FString()).Str(Conn.GetAddrString()).Str(Conn.PlayerHashId).Call(Game.Game);
	OutFailText = Parms.GetStr(3);
	OutFailCode = Parms.GetStr(4);
	if (OutFailCode.IsEmpty())
	{
		OutFailCode = OutFailText;
	}
}

void FArenaScriptReplication::Joined(FUE2ServerConnection& Conn)
{
	const FUSEngineProps& E = USProps();
	FUSFunction* const Login = USVM::FindFunction(Game.Game, TEXT("Login"));
	if (!Login)
	{
		return;
	}
	const int32 Q = Conn.LoginOptions.Find(TEXT("#"));
	FUSParms Parms(Login);
	Parms.Str(Q != INDEX_NONE ? Conn.LoginOptions.Mid(Q + 1) : FString()).Str(Q != INDEX_NONE ? Conn.LoginOptions.Left(Q) : Conn.LoginOptions).Call(Game.Game);
	FUSObject* const Player = Parms.ReturnObject();
	if (!Player || Player->IsPendingKill())
	{
		const FString Why = Parms.GetStr(2);
		Conn.Close(TEXT("the game did not let them in"), Why, Why);
		return;
	}
	Players.Add({ Conn.GetId(), Player });

	// what script knows of the connection: that somebody is there (PlayerController.Player), and how fast
	FUSRuntime& Runtime = FUSRuntime::Get();
	FString Error;
	FUSClass* Kind = Runtime.FindClass(TEXT("Engine.NetConnection"), &Error);
	Kind = Kind ? Kind : Runtime.FindClass(TEXT("Engine.Player"), &Error);
	if (FUSObject* const Link = Kind ? Game.ConstructObject(Kind, Game.Level->Outer, NAME_None) : nullptr)
	{
		USValues::Put<FUSObject*>(Link, TEXT("Actor"), Player);
		USValues::Put<int32>(Link, TEXT("CurrentNetSpeed"), Conn.NetSpeed);
		USValues::Put<FUSObject*>(Player, TEXT("Player"), Link);
	}
	E.RemoteRole.Set<uint8>(Player, RoleAutonomous);
	if (FUSFunction* const PostLogin = USVM::FindFunction(Game.Game, TEXT("PostLogin")))
	{
		FUSParms(PostLogin).Object(Player).Call(Game.Game);
	}
	Game.Welcome(*Player);
}

void FArenaScriptReplication::Left(const FUE2ServerConnection& Conn)
{
	const FRemote* const Remote = FindPlayer(Conn.GetId());
	if (!Remote)
	{
		return;
	}
	Voice->Left(Conn.GetId());
	FUSObject* const Player = Remote->Player;
	// (from here on nobody can be told anything: what script calls on the way runs here)
	Players.RemoveAll([Player](const FRemote& R) { return R.Player == Player; });
	if (!Player->IsPendingKill())
	{
		USValues::Put<FUSObject*>(Player, TEXT("Player"), nullptr);
		Game.DestroyActor(Player);
	}
}

void FArenaScriptReplication::Called(FUE2ServerConnection& Conn, int32 ActorId, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
{
	const FUSEngineProps& E = USProps();
	FUSObject* const Its = ObjectOf(ActorId);
	if (!Its || Its->IsPendingKill() || !Function || OwnerOf(Its) != Conn.GetId())
	{
		return;
	}
	if (Game.IsPrivate() && Function->Name == TEXT("Admin") && Params.Num() && Its == PlayerOf(Conn.GetId()))
	{
		// (what they typed into the console: in a game of one's own it isn't for administrators alone)
		FString Said;
		if (!Game.RunConsoleCommand(Its, Params[0].Value.S, Said))
		{
			Said = TEXT("Unrecognized command");
		}
		if (FUSFunction* const Tell = Said.IsEmpty() ? nullptr : USVM::FindFunction(Its, TEXT("ClientMessage")))
		{
			FUSParms(Tell).Str(Said).Call(Its);
		}
		return;
	}
	// only what his game may ask of a server: the condition as it is there
	{
		const uint8 Role = E.Role.Get<uint8>(Its), Remote = E.RemoteRole.Get<uint8>(Its);
		const uint32 bOwner = E.bNetOwner.Get<uint32>(Its);
		E.Role.Set<uint8>(Its, Remote);
		E.RemoteRole.Set<uint8>(Its, Role);
		E.bNetOwner.Set<uint32>(Its, 1u);
		const bool bMay = USVM::EvalNetCondition(Its, Function);
		E.Role.Set<uint8>(Its, Role);
		E.RemoteRole.Set<uint8>(Its, Remote);
		E.bNetOwner.Set<uint32>(Its, bOwner);
		if (!bMay)
		{
			UE_LOG(LogUE2Net, Verbose, TEXT("UE2Server: %s may not call %s"), *Conn.PlayerName, *Function->GetPathName());
			return;
		}
	}
	FUSFunction* const F = USVM::FindFunction(Its, Function->Name);
	if (!F)
	{
		return;
	}
	FUSParms Args(F);
	for (int32 i = 0; i < F->Parms.Num(); ++i)
	{
		const FUSProperty* const Its1 = F->Parms[i];
		const FUSProperty* const Sent = Function->Parms.IsValidIndex(i) ? Function->Parms[i] : Its1;
		if (Its1 == F->ReturnProperty || Sent->Type != Its1->Type)
		{
			continue;
		}
		if (const TPair<FName, FUE2NetValue>* const Value = Params.FindByPredicate([Sent](const TPair<FName, FUE2NetValue>& V) { return V.Key == Sent->Name; }))
		{
			FromNet(*Its1, Args.ParmAddr(i), Value->Value, Conn);
		}
	}
	if (Server.IsTracing())
	{
		FString Text;
		for (int32 i = 0; i < F->Parms.Num(); ++i)
		{
			if (F->Parms[i] != F->ReturnProperty)
			{
				Text += TEXT(" ");
				F->Parms[i]->ExportText(Text, Args.ParmAddr(i));
			}
		}
		UE_LOG(LogUE2Net, Log, TEXT("UE2ServerTrace: [%d] client call %s%s"), Conn.GetId(), *F->GetPathName(), *Text);
	}
	Args.Call(Its);
}

// =============================================================================================
// Values
// =============================================================================================

FUE2NetValue FArenaScriptReplication::RefTo(const FUSObject* Its)
{
	if (!Its || Its->IsPendingKill())
	{
		return UE2Codec::None();
	}
	if (const FUE2ObjectRef* const Known = Statics.Find(Its))
	{
		return UE2Codec::Static(*Known);
	}
	if (Its->World == &Game && (Its->Flags & USF_Actor))
	{
		// (what the map has and nobody can take away is there with everybody who has loaded it)
		const FUSEngineProps& E = USProps();
		FUSObject* const Mine = const_cast<FUSObject*>(Its);
		if (const int32 Export = Game.ExportOf(*Its); Export != INDEX_NONE && (Its == Game.Level || E.bStatic.Get<uint32>(Mine) || E.bNoDelete.Get<uint32>(Mine)))
		{
			FUE2ObjectRef Ref;
			Ref.PackageIndex = Server.GetMasterMap().FindPackage(Game.GetMapName());
			Ref.ExportIndex = Export;
			Statics.Add(Its, Ref);
			return UE2Codec::Static(Ref);
		}
		const FUE2SvActor* const Actor = ActorFor(*Mine);
		return Actor ? UE2Codec::Actor(Actor->Id) : UE2Codec::None();
	}
	const FUE2ObjectRef Ref = Server.FindStatic(Its->GetPathName());
	if (Its->World != &Game)
	{
		Statics.Add(Its, Ref);
	}
	return Ref.IsStatic() ? UE2Codec::Static(Ref) : UE2Codec::None();
}

FUE2NetValue FArenaScriptReplication::ToNet(const FUSProperty& Prop, const uint8* Its)
{
	switch (Prop.Type)
	{
	case EUSType::Byte: return UE2Codec::Byte(*Its);
	case EUSType::Int: return UE2Codec::Int(*reinterpret_cast<const int32*>(Its));
	case EUSType::Bool: return UE2Codec::Bool(*reinterpret_cast<const uint32*>(Its) != 0);
	case EUSType::Float: return UE2Codec::Float(*reinterpret_cast<const float*>(Its));
	case EUSType::Str: return UE2Codec::Str(*reinterpret_cast<const FString*>(Its));
	case EUSType::Name: return UE2Codec::Name(*reinterpret_cast<const FName*>(Its));
	case EUSType::Object:
	case EUSType::Class: return RefTo(*reinterpret_cast<FUSObject* const*>(Its));
	case EUSType::Struct:
	{
		FUE2NetValue Out;
		if (!Prop.Struct)
		{
			return Out;
		}
		if (Prop.Struct->Name == VectorName)
		{
			const FUSVector& V = *reinterpret_cast<const FUSVector*>(Its);
			return UE2Codec::Vec(FVector3f(V.X, V.Y, V.Z));
		}
		if (Prop.Struct->Name == RotatorName)
		{
			const FUSRotator& R = *reinterpret_cast<const FUSRotator*>(Its);
			return UE2Codec::Rot(FIntVector(R.Pitch, R.Yaw, R.Roll));
		}
		if (Prop.Struct->Name == PlaneName)
		{
			const FUSPlane& V = *reinterpret_cast<const FUSPlane*>(Its);
			Out.Kind = FUE2NetValue::EKind::Plane;
			Out.P = FVector4f(V.X, V.Y, V.Z, V.W);
			return Out;
		}
		Out.Kind = FUE2NetValue::EKind::Struct;
		for (const FUSProperty* const Member : Prop.Struct->AllProps)
		{
			for (int32 i = 0; i < Member->ArrayDim; ++i)
			{
				Out.Members.Emplace(Member->ArrayDim > 1 ? FName(*FString::Printf(TEXT("%s[%d]"), *Member->Name.ToString(), i)) : Member->Name,
					ToNet(*Member, Its + Member->Offset + i * Member->ElementSize));
			}
		}
		return Out;
	}
	default: return FUE2NetValue();
	}
}

FUSObject* FArenaScriptReplication::Resolve(const FUE2ObjectRef& Ref, FUE2ServerConnection& Conn)
{
	if (Ref.IsDynamic())
	{
		FUSObject* const Its = ObjectOf(Ref.Channel);
		return Its && !Its->IsPendingKill() ? Its : nullptr;
	}
	if (!Ref.IsStatic())
	{
		return nullptr;
	}
	FUE2PackageMap& Map = Conn.GetPackageMap();
	if (Map.GetObjectClassName(Ref) == TEXT("Class"))
	{
		return Map.GetClass(Ref);
	}
	const FString Path = Map.GetObjectPath(Ref);
	FString Package;
	Path.Split(TEXT("."), &Package, nullptr);
	if (Package.Equals(Game.GetMapName(), ESearchCase::IgnoreCase))
	{
		return Game.OfExport(Ref.ExportIndex);
	}
	FUSRuntime& Runtime = FUSRuntime::Get();
	const FString Kind = Map.GetObjectClassName(Ref);
	FUSClass* const Class = Runtime.FindLoadedClass(FName(*Kind));
	return Path.IsEmpty() ? nullptr : Runtime.GetPlaceholder(Path, Class ? Class : Runtime.GetIntrinsicClass(FName(*Kind)));
}

void FArenaScriptReplication::FromNet(const FUSProperty& Prop, uint8* Its, const FUE2NetValue& V, FUE2ServerConnection& Conn)
{
	using EK = FUE2NetValue::EKind;
	switch (Prop.Type)
	{
	case EUSType::Byte: *Its = uint8(V.I); break;
	case EUSType::Int: *reinterpret_cast<int32*>(Its) = V.I; break;
	case EUSType::Bool: *reinterpret_cast<uint32*>(Its) = V.I != 0 ? 1u : 0u; break;
	// (no script reckons with a value that is none)
	case EUSType::Float: *reinterpret_cast<float*>(Its) = FMath::IsFinite(V.F) ? V.F : 0.f; break;
	case EUSType::Name: *reinterpret_cast<FName*>(Its) = V.N; break;
	case EUSType::Str: *reinterpret_cast<FString*>(Its) = V.GetScriptText(); break;
	case EUSType::Object:
	case EUSType::Class:
	{
		FUSObject* Got = Resolve(V.Obj, Conn);
		const bool bClass = Got && Got->Class && Got->Class->Name == TEXT("Class");
		if (Prop.Type == EUSType::Class)
		{
			Got = bClass && (!Prop.MetaClass || static_cast<FUSClass*>(Got)->IsChildOf(Prop.MetaClass)) ? Got : nullptr;
		}
		else if (Got && Prop.PropertyClass && Prop.PropertyClass->Name != TEXT("Object") && (!Got->Class || !Got->Class->IsChildOf(Prop.PropertyClass)))
		{
			Got = nullptr;
		}
		*reinterpret_cast<FUSObject**>(Its) = Got;
		break;
	}
	case EUSType::Struct:
		if (V.Kind == EK::Vector && Prop.ElementSize >= int32(sizeof(FUSVector)))
		{
			*reinterpret_cast<FUSVector*>(Its) = FUSVector(V.V.X, V.V.Y, V.V.Z);
		}
		else if (V.Kind == EK::Rotator && Prop.ElementSize >= int32(sizeof(FUSRotator)))
		{
			*reinterpret_cast<FUSRotator*>(Its) = FUSRotator(V.R.X, V.R.Y, V.R.Z);
		}
		else if (V.Kind == EK::Plane && Prop.ElementSize >= int32(sizeof(FUSPlane)))
		{
			FUSPlane& Plane = *reinterpret_cast<FUSPlane*>(Its);
			Plane.X = V.P.X;
			Plane.Y = V.P.Y;
			Plane.Z = V.P.Z;
			Plane.W = V.P.W;
		}
		else if (V.Kind == EK::Struct && Prop.Struct)
		{
			for (const FUSProperty* const Member : Prop.Struct->AllProps)
			{
				for (int32 i = 0; i < Member->ArrayDim; ++i)
				{
					const FName Key = Member->ArrayDim > 1 ? FName(*FString::Printf(TEXT("%s[%d]"), *Member->Name.ToString(), i)) : Member->Name;
					if (const TPair<FName, FUE2NetValue>* const M = V.Members.FindByPredicate([Key](const TPair<FName, FUE2NetValue>& Of) { return Of.Key == Key; }))
					{
						FromNet(*Member, Its + Member->Offset + i * Member->ElementSize, M->Value, Conn);
					}
				}
			}
		}
		break;
	default: break;
	}
}

// =============================================================================================
// Actors
// =============================================================================================

FUE2SvActor* FArenaScriptReplication::ActorFor(FUSObject& Its)
{
	if (const int32* const Id = Ids.Find(&Its))
	{
		return Server.FindActor(*Id);
	}
	const FUSEngineProps& E = USProps();
	const bool bStatic = E.bStatic.Get<uint32>(&Its) != 0;
	if (Its.IsPendingKill() || !Its.Class || E.RemoteRole.Get<uint8>(&Its) == 0 || (bStatic && &Its != Game.Level) || Unknown.Contains(Its.Class))
	{
		return nullptr;
	}
	const FArenaServerProps& S = ServerProps();
	const FName Kind = FArenaServerProps::Is(Its, S.PlayerController) ? FName(TEXT("PC")) : S.IsPawn(Its) ? FName(TEXT("Pawn")) : &Its == Game.Level ? FName(TEXT("LevelInfo"))
		: Its.IsA(TEXT("GameReplicationInfo")) ? FName(TEXT("GRI")) : FName(TEXT("Script"));
	// (what the map has and nobody can take away: his own of it. What else was placed there, he hasn't got before he is told)
	const int32 Export = &Its == Game.Level || E.bNoDelete.Get<uint32>(&Its) ? Game.ExportOf(Its) : INDEX_NONE;
	FUE2SvActor* const Actor = Export != INDEX_NONE ? Server.CreateMapActor(Game.PathOfExport(Export), Its.Class->GetPathName(), Kind) : Server.CreateActor(Its.Class->GetPathName(), Kind);
	if (!Actor)
	{
		Unknown.Add(Its.Class);
		return nullptr;
	}
	Actor->bByScript = true;
	Actor->DueAt = Server.GetTime();
	Actor->UpdateInterval = 0.f;
	Actor->Location = Where(Its);
	const FUSRotator Turned = E.Rotation.Get<FUSRotator>(&Its);
	Actor->Rotation = FIntVector(Turned.Pitch, Turned.Yaw, Turned.Roll);
	Actor->OwnerConn = OwnerOf(&Its);
	Ids.Add(&Its, Actor->Id);
	Objects.Add(Actor->Id, &Its);
	return Actor;
}

void FArenaScriptReplication::Gone(FUSObject& Its)
{
	Statics.Remove(&Its);
	int32 Id = 0;
	if (Ids.RemoveAndCopyValue(&Its, Id))
	{
		Objects.Remove(Id);
		Server.DestroyActor(Id);
	}
	if (const FRemote* const Remote = Players.FindByPredicate([&Its](const FRemote& R) { return R.Player == &Its; }))
	{
		// the script has thrown him out (AccessControl.KickPlayer destroys the controller)
		const int32 ConnId = Remote->ConnId;
		Players.RemoveAll([&Its](const FRemote& R) { return R.Player == &Its; });
		if (FUE2ServerConnection* const Conn = Server.FindConnection(ConnId))
		{
			Conn->Close(TEXT("the game has removed them"));
		}
	}
}

void FArenaScriptReplication::Refresh(double Now)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& S = ServerProps();
	// their pawns are not where they think: PlayerController.SendClientAdjustment
	Voice->Tick();
	const TArray<FRemote> Present = Players;
	for (const FRemote& Remote : Present)
	{
		if (Remote.Player->IsPendingKill())
		{
			continue;
		}
		if (const FUSProperty* const Pending = Remote.Player->FindProperty(TEXT("PendingAdjustment")); Pending && Pending->Struct)
		{
			const FUSProperty* const Stamp = Pending->Struct->FindPropertyByName(TEXT("TimeStamp"));
			if (Stamp && *reinterpret_cast<const float*>(Remote.Player->Data + Pending->Offset + Stamp->Offset) > 0.f)
			{
				USActors::CallEvent(Remote.Player, TEXT("SendClientAdjustment"));
			}
		}
		// whom somebody watches looks where they look
		if (FUSObject* const Viewed = P.ViewTarget.Get<FUSObject*>(Remote.Player); Viewed && !Viewed->IsPendingKill() && S.IsPawn(*Viewed) && Viewed != P.Pawn.Get<FUSObject*>(Remote.Player))
		{
			FUSObject* const By = P.Controller.Get<FUSObject*>(Viewed);
			USValues::Put<FUSRotator>(Remote.Player, TEXT("TargetViewRotation"), E.Rotation.Get<FUSRotator>(By ? By : Viewed));
			USValues::Put<float>(Remote.Player, TEXT("TargetEyeHeight"), USValues::Read<float>(Viewed, TEXT("BaseEyeHeight")));
		}
	}
	for (FUSObject* const Its : Game.GetActors())
	{
		if (E.RemoteRole.Get<uint8>(Its) == 0)
		{
			int32 Id = 0;
			if (Ids.RemoveAndCopyValue(Its, Id))
			{
				Objects.Remove(Id);
				Server.DestroyActor(Id);
			}
			continue;
		}
		FUE2SvActor* const Actor = ActorFor(*Its);
		if (!Actor)
		{
			continue;
		}
		Actor->Location = Where(*Its);
		const FUSRotator Turned = E.Rotation.Get<FUSRotator>(Its);
		Actor->Rotation = FIntVector(Turned.Pitch, Turned.Yaw, Turned.Roll);
		Actor->OwnerConn = OwnerOf(Its);
		Actor->NetPriority = FMath::Max(P.NetPriority.Get<float>(Its), 0.01f);
		Actor->bTearOff = P.bTearOff.Get<uint32>(Its) != 0;
		// (script wants something to be sent at once: NetUpdateTime = Level.TimeSeconds - 1)
		// (a pause stops the clock by which that goes: everybody has to hear of it nevertheless)
		if (Its == Game.Level)
		{
			FUSObject* const By = USValues::Read<FUSObject*>(Its, TEXT("Pauser"));
			if (By != Pauser)
			{
				Pauser = By;
				Actor->DueAt = Now;
			}
		}
		if (Game.TimeSeconds >= P.NetUpdateTime.Get<float>(Its))
		{
			P.NetUpdateTime.Set<float>(Its, Game.TimeSeconds + 1.f / FMath::Max(P.NetUpdateFrequency.Get<float>(Its), 0.01f));
			Actor->DueAt = Now;
		}
	}
}

bool FArenaScriptReplication::IsRelevant(const FUE2SvActor& Actor, FUE2ServerConnection& Conn, const FVector3f& View, double Now)
{
	const FUSEngineProps& E = USProps();
	FUSObject* const Its = ObjectOf(Actor.Id);
	const FRemote* const Remote = FindPlayer(Conn.GetId());
	if (!Its || !Remote)
	{
		return false;
	}
	const FUSObject* const Viewer = ViewerOf(*Remote);
	if (Actor.OwnerConn == Conn.GetId() || Its == Viewer || P.bAlwaysRelevant.Get<uint32>(Its))
	{
		return true;
	}
	if (P.bOnlyRelevantToOwner.Get<uint32>(Its))
	{
		// (with the eyes of whom he watches he sees what is theirs)
		return Viewer != Remote->Player && ServerProps().Owns(*Viewer, Its);
	}
	if (E.Instigator.Get<FUSObject*>(Its) == Viewer && Viewer != Remote->Player)
	{
		return true;
	}
	// what is on a pawn goes with it
	if (const FUSObject* const Base = E.Base.Get<FUSObject*>(Its); Base && ServerProps().IsPawn(*Base) && !ServerProps().IsPawn(*Its))
	{
		const int32 Id = Ids.FindRef(Base);
		return Id != 0 && Conn.ChannelOfActor(Id) != 0;
	}
	const bool bSilent = P.AmbientSound.Get<FUSObject*>(Its) == nullptr;
	if (bSilent && (E.bHidden.Get<uint32>(Its) || P.bOnlyOwnerSee.Get<uint32>(Its)) && !P.bBlockActors.Get<uint32>(Its))
	{
		return false;
	}
	return Actor.bStatic || Server.IsSeen(Actor, Conn, View, Now);
}

const TArray<FArenaScriptReplication::FGroup>& FArenaScriptReplication::GetGroups(FUSClass* Class)
{
	if (const TArray<FGroup>* const Known = Groups.Find(Class))
	{
		return *Known;
	}
	TArray<FGroup> Out;
	const FUE2ClassNetCache* const Cache = Server.GetNetCache(Class);
	for (int32 i = 0; Cache && i < Cache->GetMaxIndex(); ++i)
	{
		FUSField* const Field = Cache->GetFromIndex(i);
		if (!Field || !Field->Class || !Field->Class->Name.ToString().EndsWith(TEXT("Property")))
		{
			continue;
		}
		FUSProperty* const Prop = static_cast<FUSProperty*>(Field);
		FUSClass* const Owner = static_cast<FUSClass*>(Prop->Outer);
		if (!(Prop->PropertyFlags & USFlags::CPF_Net) || Prop->RepOffset == 0xFFFF || !Owner)
		{
			continue;
		}
		FGroup* Group = Out.FindByPredicate([&](const FGroup& G) { return G.Owner == Owner && G.Condition == Prop->RepOffset; });
		if (!Group)
		{
			Group = &Out.AddDefaulted_GetRef();
			Group->Owner = Owner;
			Group->Condition = Prop->RepOffset;
		}
		for (int32 Element = 0; Element < Prop->ArrayDim; ++Element)
		{
			Group->Values.Add({ Prop->ArrayDim > 1 ? FString::Printf(TEXT("%s[%d]"), *Prop->Name.ToString(), Element) : Prop->Name.ToString(), Prop, Element });
		}
	}
	return Groups.Add(Class, MoveTemp(Out));
}

void FArenaScriptReplication::Collect(const FUE2SvActor& Actor, FUE2ServerConnection& Conn, bool bOpening, TFunctionRef<bool(const FString&)> IsKnown, TArray<FItem>& Out)
{
	const FUSEngineProps& E = USProps();
	const FArenaServerProps& S = ServerProps();
	FUSObject* const Its = ObjectOf(Actor.Id);
	if (!Its || Its->IsPendingKill())
	{
		return;
	}
	const bool bOwner = Actor.OwnerConn != 0 && Actor.OwnerConn == Conn.GetId();
	const uint8 Remote = E.RemoteRole.Get<uint8>(Its);
	const bool bPacked = S.IsPawn(*Its) && P.bUseCompressedPosition.Get<uint32>(Its) != 0;
	// (he alone who has it leads it: for everybody else it is one like others)
	E.RemoteRole.Set<uint8>(Its, Remote == RoleAutonomous && !bOwner ? RoleSimulated : Remote);
	E.bNetOwner.Set<uint32>(Its, bOwner ? 1u : 0u);
	P.bNetInitial.Set<uint32>(Its, bOpening ? 1u : 0u);
	P.bDemoRecording.Set<uint32>(Its, Conn.IsDemo() ? 1u : 0u);
	S.bNetDirty.Set(Its, true);
	const FUSObject* const Usual = Its->Class->GetDefaultObject();
	static const TSet<FName> Moving = { LocationName, RotationName, VelocityName, TEXT("PawnPosition"), TEXT("RelativeLocation"), TEXT("RelativeRotation"), TEXT("ViewPitch"),
		TEXT("TargetViewRotation"), TEXT("TargetEyeHeight") };
	for (const FGroup& Group : GetGroups(Its->Class))
	{
		if (!USVM::EvalCondition(Its, Group.Owner, Group.Condition))
		{
			continue;
		}
		for (const FGroup::FValue& Value : Group.Values)
		{
			const FName Name = Value.Prop->Name;
			// (where a pawn is, how it is turned and how fast it goes is all in its PawnPosition)
			const bool bWhere = Name == LocationName || Name == RotationName;
			if (bPacked && !bOwner && (bWhere || Name == VelocityName))
			{
				continue;
			}
			FItem& Item = Out.AddDefaulted_GetRef();
			Item.Key = &Value.Key;
			Item.Prop = Value.Prop;
			Item.Element = Value.Element;
			Item.bMoves = Moving.Contains(Name);
			const auto Read = [&](const FUSObject& From)
			{
				// (his roles are ours the other way round)
				const FUSPropRef& Role = Name == RoleName ? E.RemoteRole : E.Role;
				if (Name == RoleName || Name == RemoteRoleName)
				{
					return UE2Codec::Byte(Role.Get<uint8>(const_cast<FUSObject*>(&From)));
				}
				return ToNet(*Value.Prop, From.Data + Value.Prop->Offset + Value.Element * Value.Prop->ElementSize);
			};
			if (Value.Prop->Struct && Value.Prop->Struct->Name == PositionName)
			{
				Item.Value.Kind = FUE2NetValue::EKind::Struct;
				const FUSVector Speed = E.Velocity.Get<FUSVector>(Its);
				Item.Value.Members.Emplace(LocationName, UE2Codec::Vec(Actor.Location));
				Item.Value.Members.Emplace(RotationName, UE2Codec::Rot(Actor.Rotation));
				Item.Value.Members.Emplace(VelocityName, UE2Codec::Vec(FVector3f(Speed.X, Speed.Y, Speed.Z)));
				continue;
			}
			Item.Value = Read(*Its);
			if (IsKnown(Value.Key))
			{
				continue;
			}
			// the first time: he has what its class says, and has made it where it was. (What the map has made of one of its own, he is told anew.)
			if (Name == LocationName && bOpening && !Actor.bStatic)
			{
				Item.bHasUsual = true;
				Item.Usual = UE2Codec::Vec(Actor.Location);
			}
			else if (Name == RotationName && bOpening && !Actor.bStatic && Actor.bNetInitialRotation)
			{
				Item.bHasUsual = true;
				Item.Usual = UE2Codec::Rot(Actor.Rotation);
			}
			else if (Usual && Usual->Data && !Actor.bStatic)
			{
				Item.bHasUsual = true;
				Item.Usual = Read(*Usual);
			}
		}
	}
	E.RemoteRole.Set<uint8>(Its, Remote);
	P.bNetInitial.Set<uint32>(Its, 0u);
	P.bDemoRecording.Set<uint32>(Its, 0u);
	E.bNetOwner.Set<uint32>(Its, 0u);
}

// =============================================================================================
// The script's calls
// =============================================================================================

bool FArenaScriptReplication::IsRemoteCall(FUSObject& Actor, FUSFunction& Function)
{
	// (what belongs to nobody who has joined runs here: a bot's weapon gets its ClientWeaponSet, too)
	if (!(Actor.Flags & USF_Actor) || Players.Num() == 0 || Actor.IsPendingKill() || OwnerOf(&Actor) == 0)
	{
		return false;
	}
	const FUSEngineProps& E = USProps();
	const uint32 bOwner = E.bNetOwner.Get<uint32>(&Actor);
	E.bNetOwner.Set<uint32>(&Actor, 1u);
	const bool bRemote = USVM::EvalNetCondition(&Actor, &Function);
	E.bNetOwner.Set<uint32>(&Actor, bOwner);
	return bRemote;
}

void FArenaScriptReplication::CallRemote(FUSObject& Actor, FUSFunction& Function, uint8* Parms)
{
	const int32 ConnId = OwnerOf(&Actor);
	const FUE2SvActor* const Its = ActorFor(Actor);
	if (!ConnId || !Its || !Parms)
	{
		return;
	}
	TArray<FUE2NetValue> Values;
	for (const FUSProperty* const Parm : Function.Parms)
	{
		if (Parm != Function.ReturnProperty)
		{
			Values.Add(ToNet(*Parm, Parms + Parm->Offset));
		}
	}
	Server.CallClient(ConnId, Its->Id, Function.Name, Values);
}

void FArenaScriptReplication::PlaySound(FUSObject& From, FUSObject& Sound, uint8 Slot, float Volume, bool bNoOverride, float Radius, float Pitch, bool bAttenuate, bool bOwned)
{
	const FUE2NetValue Its = RefTo(&Sound);
	if (!Its.Obj.IsStatic())
	{
		return;
	}
	const FVector3f At = Where(From);
	const FUE2SvActor* const Actor = ActorFor(From);
	const int32 Id = Actor ? Actor->Id : 0;
	const int32 Owner = bOwned ? OwnerOf(&From) : 0;
	const FVector3f Params(FMath::Clamp(Volume, 0.f, 4.f) * 1000.f, FMath::Max(Radius, 1.f), FMath::Max(Pitch, 0.01f) * 1000.f);
	for (const FRemote& Remote : Players)
	{
		FVector3f View;
		if (Remote.ConnId == Owner || (GetView(Remote.ConnId, View) && FVector3f::DistSquared(View, At) > FMath::Square(FMath::Max(4000.f, Radius * 10.f))))
		{
			continue;
		}
		// (an actor that he doesn't know of has only a place)
		const FUE2ServerConnection* const Conn = Server.FindConnection(Remote.ConnId);
		const FUE2SvActor* const Player = ActorFor(*Remote.Player);
		if (Conn && Player)
		{
			Server.CallClient(Remote.ConnId, Player->Id, TEXT("ClientHearSound"), { Id && Conn->ChannelOfActor(Id) != 0 ? UE2Codec::Actor(Id) : UE2Codec::None(),
				UE2Codec::Int(Id * 16 + (Slot & 7) * 2 + (bNoOverride ? 1 : 0)), Its, UE2Codec::Vec(At), UE2Codec::Vec(Params), UE2Codec::Bool(bAttenuate) }, true);
		}
	}
}

#endif
