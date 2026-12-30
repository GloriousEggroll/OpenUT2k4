#include "UE2ServerWorld.h"

#include "../ArenaCommands.h"
#include "UE2BoxPawn.h"
#include "UE2Server.h"

#if OPENUT2K4_UE2SERVER_BUILD

#include "UE2ServerConnection.h"
#include "UE2ServerCodec.h"
#include "UE2ServerPlayer.h"
#include "UE2ServerUplink.h"
#include "UE2NetLog.h"
#include "../ArenaCharacter.h"
#include "../ArenaChat.h"
#include "../ArenaCharacterMovement.h"
#include "../ArenaAS_Info.h"
#include "../ArenaAS_Objective.h"
#include "../ArenaArtItems.h"
#include "../ArenaBR_Ball.h"
#include "../ArenaINV_Monster.h"
#include "../ArenaINV_WaveState.h"
#include "../ArenaContent.h"
#include "../ArenaDOM_ControlPoint.h"
#include "../ArenaBotController.h"
#include "../ArenaDroppedWeapon.h"
#include "../ArenaFlag.h"
#include "../ArenaGameMode.h"
#include "../ArenaGameRules.h"
#include "../ArenaGameState.h"
#include "../ArenaLevelBuilder.h"
#include "../ArenaMover.h"
#include "../ArenaONS_PowerNode.h"
#include "../ArenaONS_Vehicle.h"
#include "../ArenaPickup.h"
#include "../ArenaPlayerController.h"
#include "../ArenaPlayerState.h"
#include "../ArenaProjectile.h"
#include "../ArenaRules_MUT.h"
#include "../ArenaRules_ONS.h"
#include "../ArenaRuntimeContent.h"
#include "../ArenaSounds.h"
#include "../ArenaSPData.h"
#include "../ArenaUE2World.h"
#include "../ArenaWeapon.h"
#include "../ArenaWeapons.h"
#include "../ArenaArtVehicles.h"
#include "../ArenaWorldZones.h"
#include "../UScript/UScriptBridge.h"
#include "../UScript/UScriptCore.h"
#include "../UScript/UScriptRuntime.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameSession.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Parse.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace UE2ServerWorldLocal
{
	UArenaGameRules* RulesOf(const UWorld* World)
	{
		const AArenaGameMode* const GM = World ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
		return GM ? GM->GetRules() : nullptr;
	}

	constexpr float S = ArenaUE2World::Scale;
	/** Client positions closer than this (UU) to ours are taken as they are (no correction): our movement is not
	 *  bit-identical to UE2's, and UE2's own threshold (error^2 > 3) would correct nearly every move. */
	constexpr float TrustDistance = 48.f;
	/** UE2 MaxResponseTime. */
	constexpr float MaxResponseTime = 0.125f;

	/**
	 * Of two who go the same way at nearly the same speed: how much faster (UU/s) the one goes whose lead over the other these rows hold (time, UU), by the
	 * line through them. Places come as whole numbers, so each may be half a unit off that line, which can make up for OutDoubt (UU/s) of it. If one is
	 * further off, their speeds have changed meanwhile.
	 */
	TOptional<FVector> GetFaster(TConstArrayView<TPair<float, FVector>> Rows, double& OutDoubt)
	{
		OutDoubt = 0.0;
		constexpr int32 Enough = 5;
		constexpr double Rounding = 0.8;
		if (Rows.Num() < Enough)
		{
			return {};
		}
		double Middle = 0.0, Width = 0.0;
		FVector Mean = FVector::ZeroVector, Slope = FVector::ZeroVector;
		for (const TPair<float, FVector>& Row : Rows)
		{
			Middle += double(Row.Key) / Rows.Num();
			Mean += Row.Value / double(Rows.Num());
		}
		for (const TPair<float, FVector>& Row : Rows)
		{
			Width += FMath::Square(Row.Key - Middle);
			Slope += (Row.Value - Mean) * (Row.Key - Middle);
			OutDoubt += 0.5 * FMath::Abs(Row.Key - Middle);
		}
		if (Width <= 0.0)
		{
			return {};
		}
		Slope /= Width;
		OutDoubt /= Width;
		for (const TPair<float, FVector>& Row : Rows)
		{
			if ((Row.Value - Mean - Slope * (Row.Key - Middle)).GetAbsMax() > Rounding)
			{
				return {};
			}
		}
		return Slope;
	}

	FVector3f UU(const FVector& Cm) { return FVector3f(Cm / S); }
	FVector Cm(const FVector& UUVec) { return UUVec * S; }
	int32 RotUU(double Degrees) { return int32(FMath::RoundToInt64(Degrees * 65536.0 / 360.0)) & 65535; }
	double RotDeg(int32 UUValue) { return double(UUValue & 65535) * 360.0 / 65536.0; }

	FUE2NetValue PawnPosition(const FVector& LocCm, const FIntVector& Rot, const FVector& VelCm)
	{
		FUE2NetValue V;
		V.Kind = FUE2NetValue::EKind::Struct;
		V.Members.Emplace(TEXT("Location"), UE2Codec::Vec(UU(LocCm)));
		V.Members.Emplace(TEXT("Rotation"), UE2Codec::Rot(Rot));
		V.Members.Emplace(TEXT("Velocity"), UE2Codec::Vec(UU(VelCm)));
		return V;
	}

	/** UE2 EPhysics of a character. */
	uint8 PhysicsOf(const AArenaCharacter* C)
	{
		const UCharacterMovementComponent* M = C ? C->GetCharacterMovement() : nullptr;
		if (!M)
		{
			return 0;
		}
		switch (M->MovementMode)
		{
		case MOVE_Walking:
		case MOVE_NavWalking: return 1;
		case MOVE_Falling: return 2;
		case MOVE_Swimming: return 3;
		case MOVE_Flying: return 4;
		default: return 0;
		}
	}

	struct FWeaponNames
	{
		const TCHAR* Native;
		const TCHAR* Weapon;
		const TCHAR* Attachment;
	};
	const FWeaponNames WeaponTable[] = {
		{ TEXT("Weap_Gauntlet"), TEXT("XWeapons.ShieldGun"), TEXT("XWeapons.ShieldAttachment") },
		{ TEXT("Weap_Carbine"), TEXT("XWeapons.AssaultRifle"), TEXT("XWeapons.AssaultAttachment") },
		{ TEXT("Weap_GooLauncher"), TEXT("XWeapons.BioRifle"), TEXT("XWeapons.BioAttachment") },
		{ TEXT("Weap_PulseRifle"), TEXT("XWeapons.ShockRifle"), TEXT("XWeapons.ShockAttachment") },
		{ TEXT("Weap_ArcLinker"), TEXT("XWeapons.LinkGun"), TEXT("XWeapons.LinkAttachment") },
		{ TEXT("Weap_RotaryGun"), TEXT("XWeapons.Minigun"), TEXT("XWeapons.MinigunAttachment") },
		{ TEXT("Weap_ShardCannon"), TEXT("XWeapons.FlakCannon"), TEXT("XWeapons.FlakAttachment") },
		{ TEXT("Weap_RocketLauncher"), TEXT("XWeapons.RocketLauncher"), TEXT("XWeapons.RocketAttachment") },
		{ TEXT("Weap_MarksmanRifle"), TEXT("UTClassic.ClassicSniperRifle"), TEXT("UTClassic.ClassicSniperAttachment") },
		{ TEXT("Weap_RailRifle"), TEXT("XWeapons.SniperRifle"), TEXT("XWeapons.SniperAttachment") },
		{ TEXT("Weap_InstaRifle"), TEXT("XWeapons.SuperShockRifle"), TEXT("XWeapons.SuperShockRifleAttachment") },
		{ TEXT("Weap_Translocator"), TEXT("XWeapons.TransLauncher"), TEXT("XWeapons.TransAttachment") },
		{ TEXT("Weap_WarheadLauncher"), TEXT("XWeapons.Redeemer"), TEXT("XWeapons.RedeemerAttachment") },
		{ TEXT("Weap_OrbitalDesignator"), TEXT("XWeapons.Painter"), TEXT("XWeapons.PainterAttachment") },
		{ TEXT("Weap_SeekerLauncher"), TEXT("Onslaught.ONSAVRiL"), TEXT("Onslaught.ONSAVRiLAttachment") },
		{ TEXT("Weap_StickyLauncher"), TEXT("Onslaught.ONSGrenadeLauncher"), TEXT("Onslaught.ONSGrenadeAttachment") },
		{ TEXT("Weap_CrawlerLayer"), TEXT("Onslaught.ONSMineLayer"), TEXT("Onslaught.ONSMineLayerAttachment") },
		{ TEXT("ArenaBR_BallLauncher"), TEXT("XWeapons.BallLauncher"), TEXT("XWeapons.BallAttachment") },
	};

	/** A class that the stock game names (HUDType, ScoreBoardType, GameReplicationInfoClass). */
	FString GameValue(const FString& ModeId, const TCHAR* Property, const TCHAR* Fallback)
	{
		const FString Value = ArenaSP::GetStockValue(USGameClassOf(ModeId), Property);
		return Value.IsEmpty() ? FString(Fallback) : Value;
	}

	/** UT2004's game has teams. Invasion's players are one there, the first. */
	bool HasTeams(const AArenaGameState& GS, const FString& ModeId)
	{
		return GS.IsTeamGame() || ModeId.Equals(TEXT("INV"), ESearchCase::IgnoreCase);
	}

	FString GameNameOf(const FString& ModeId)
	{
		static const TMap<FString, FString> Names = {
			{ TEXT("DM"), TEXT("DeathMatch") }, { TEXT("TDM"), TEXT("Team DeathMatch") }, { TEXT("CTF"), TEXT("Capture the Flag") },
			{ TEXT("BR"), TEXT("Bombing Run") }, { TEXT("DOM"), TEXT("Double Domination") }, { TEXT("ONS"), TEXT("Onslaught") },
			{ TEXT("AS"), TEXT("Assault") }, { TEXT("INV"), TEXT("Invasion") }, { TEXT("LMS"), TEXT("Last Man Standing") }, { TEXT("MUT"), TEXT("Mutant") },
		};
		const FString* N = Names.Find(ModeId.ToUpper());
		return N ? *N : FString(TEXT("DeathMatch"));
	}

	FString ProjectileClass(const AArenaProjectile* P)
	{
		const FArenaProjectileParams& Params = P->GetParams();
		switch (Params.Kind)
		{
		case EArenaProjKind::Grenade: return TEXT("XWeapons.Grenade");
		case EArenaProjKind::BioGlob: return TEXT("XWeapons.BioGlob");
		case EArenaProjKind::ShockBall: return TEXT("XWeapons.ShockProjectile");
		case EArenaProjKind::LinkBolt: return TEXT("XWeapons.LinkProjectile");
		case EArenaProjKind::FlakChunk: return TEXT("XWeapons.FlakChunk");
		case EArenaProjKind::FlakShell: return TEXT("XWeapons.FlakShell");
		case EArenaProjKind::Rocket: return TEXT("XWeapons.RocketProj");
		default: break;
		}
		const FString& W = Params.WeaponName;
		if (W.Contains(TEXT("Seeker"))) return TEXT("Onslaught.ONSAVRiLRocket");
		if (W.Contains(TEXT("Sticky"))) return TEXT("Onslaught.ONSGrenadeProjectile");
		if (W.Contains(TEXT("Crawler"))) return TEXT("Onslaught.ONSMineProjectile");
		if (W.Contains(TEXT("Warhead"))) return TEXT("XWeapons.RedeemerProjectile");
		if (W.Contains(TEXT("Translocator"))) return TEXT("XWeapons.TransBeacon");
		return FString();
	}

	/** The map's actors from the content cache (map.json "actors": name, class, location). */
	struct FMapActor
	{
		FString Name;
		FString Class;
		FVector Location = FVector::ZeroVector;
	};
	TArray<FMapActor> LoadMapActors(const FString& MapName)
	{
		TArray<FMapActor> Out;
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *FPaths::Combine(ArenaContent::GetCacheDir(), TEXT("maps"), MapName, TEXT("map.json"))))
		{
			return Out;
		}
		TSharedPtr<FJsonObject> Root;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
		{
			return Out;
		}
		const TArray<TSharedPtr<FJsonValue>>* Actors = nullptr;
		if (!Root->TryGetArrayField(TEXT("actors"), Actors))
		{
			return Out;
		}
		for (const TSharedPtr<FJsonValue>& V : *Actors)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			if (!O.IsValid())
			{
				continue;
			}
			FMapActor A;
			O->TryGetStringField(TEXT("name"), A.Name);
			O->TryGetStringField(TEXT("class"), A.Class);
			const TArray<TSharedPtr<FJsonValue>>* L = nullptr;
			if (O->TryGetArrayField(TEXT("location"), L) && L->Num() == 3)
			{
				A.Location = FVector((*L)[0]->AsNumber(), (*L)[1]->AsNumber(), (*L)[2]->AsNumber());
			}
			Out.Add(MoveTemp(A));
		}
		return Out;
	}
}

using namespace UE2ServerWorldLocal;

// =================================================================================================
// Setup
// =================================================================================================

FUE2ServerWorld::FUE2ServerWorld(FUE2Server& InServer, UWorld* InWorld)
	: Server(InServer)
	, World(InWorld)
{
	MapName = Server.GetMapName();
	const AArenaGameMode* GM = InWorld ? InWorld->GetAuthGameMode<AArenaGameMode>() : nullptr;
	ModeId = GM ? GM->GetModeId() : FString(TEXT("DM"));
	StartTime = FPlatformTime::Seconds();

	// map actors the clients have from their own copy of the map: the level info and the flag bases
	const TArray<FMapActor> MapActors = LoadMapActors(MapName);
	FString LevelInfoName = TEXT("LevelInfo0");
	for (const FMapActor& A : MapActors)
	{
		if (A.Class == TEXT("LevelInfo"))
		{
			LevelInfoName = A.Name;
		}
		else if (A.Class == TEXT("xDomPointA") || A.Class == TEXT("xDomPointB"))
		{
			DomPointNames.Add(A.Class.Right(1), A.Name);
		}
		else if ((A.Class == TEXT("xRedFlagBase") || A.Class == TEXT("xBlueFlagBase")) && ModeId.Equals(TEXT("CTF"), ESearchCase::IgnoreCase))
		{
			const int32 Team = A.Class == TEXT("xRedFlagBase") ? 0 : 1;
			if (!FlagBaseActors[Team])
			{
				if (FUE2SvActor* Base = Server.CreateMapActor(MapName + TEXT(".") + A.Name, FString(), TEXT("FlagBase")))
				{
					FlagBaseActors[Team] = Base->Id;
					Base->Location = UU(A.Location * S);
				}
			}
		}
	}
	if (FUE2SvActor* LI = Server.CreateMapActor(MapName + TEXT(".") + LevelInfoName, TEXT("Engine.LevelInfo"), TEXT("LevelInfo")))
	{
		LevelInfoActor = LI->Id;
		LI->UpdateInterval = 1.f;
	}
	// remote players driving our vehicles: their ServerDrive / VehicleFire input (ArenaONS_Vehicle.h)
	GArenaONSExternalInput = [this](const APawn* Seat, AController* Controller, FArenaONS_VehicleInput& Out)
	{
		FRemotePlayer* P = FindPlayerByController(Controller);
		if (!P)
		{
			return false;
		}
		Out.Throttle = FMath::Clamp(P->DriveForward / 5000.f, -1.f, 1.f);
		Out.Steer = FMath::Clamp(P->DriveStrafe / 5000.f, -1.f, 1.f);
		Out.Rise = FMath::Clamp(P->DriveUp / 5000.f, -1.f, 1.f) + (P->bDriveJump ? 1.f : 0.f);
		Out.bJump = P->bDriveJump;
		Out.bFire = P->bVehicleFire[0];
		Out.bAltFire = P->bVehicleFire[1];
		Out.bUse = P->bVehicleUse;
		P->bVehicleUse = false;
		Out.AimRotation = P->View;
		Out.DesiredYaw = float(P->View.Yaw);
		Out.bHasDesiredYaw = true;
		return true;
	};
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: world %s (%s): level info %s, %d map actors read"), *MapName, *ModeId, LevelInfoActor ? *LevelInfoName : TEXT("missing"), MapActors.Num());
}

FUE2ServerWorld::~FUE2ServerWorld()
{
	GArenaONSExternalInput = nullptr;
	// remote players leave the match with the server
	for (TPair<int32, FRemotePlayer>& P : Players)
	{
		AUE2RemoteController* C = P.Value.Controller.Get();
		UWorld* CW = C ? C->GetWorld() : nullptr;
		if (C && CW && !CW->bIsTearingDown)
		{
			if (AArenaGameMode* GM = CW->GetAuthGameMode<AArenaGameMode>())
			{
				GM->RemovePawn(C);
				GM->Logout(C);
			}
			C->Destroy();
		}
	}
	Players.Reset();
}

FUE2SvActor* FUE2ServerWorld::ActorFor(UObject* Native, const FString& ClassPath, FName Kind, bool* bOutNew)
{
	if (bOutNew)
	{
		*bOutNew = false;
	}
	if (int32* Id = NativeActors.Find(Native))
	{
		FUE2SvActor* A = Server.FindActor(*Id);
		if (A && A->ClassPath == ClassPath)
		{
			A->SeenFrame = Server.Frame;
			return A;
		}
		if (A)
		{
			Server.DestroyActor(*Id);
		}
		NativeActors.Remove(Native);
	}
	if (ClassPath.IsEmpty())
	{
		return nullptr;
	}
	FUE2SvActor* A = Server.CreateActor(ClassPath, Kind);
	if (!A)
	{
		return nullptr;
	}
	A->Native = Native;
	A->SeenFrame = Server.Frame;
	NativeActors.Add(Native, A->Id);
	if (bOutNew)
	{
		*bOutNew = true;
	}
	return A;
}

int32 FUE2ServerWorld::PRIActorOf(const APlayerState* PS) const
{
	const int32* Id = PS ? NativeActors.Find(const_cast<APlayerState*>(PS)) : nullptr;
	return Id ? *Id : 0;
}

int32 FUE2ServerWorld::PawnActorOf(const AActor* Pawn) const
{
	const int32* Id = Pawn ? NativeActors.Find(const_cast<AActor*>(Pawn)) : nullptr;
	return Id ? *Id : 0;
}

int32 FUE2ServerWorld::GetControllerActor(int32 ConnId) const
{
	const FRemotePlayer* P = Players.Find(ConnId);
	return P ? P->PCActor : 0;
}

bool FUE2ServerWorld::GetViewLocation(int32 ConnId, FVector3f& OutLocation) const
{
	const FRemotePlayer* P = Players.Find(ConnId);
	if (!P)
	{
		return false;
	}
	const AUE2RemoteController* C = P->Controller.Get();
	if (const APawn* Pawn = C ? C->GetPawn() : nullptr)
	{
		// the eyes (UE2 relevancy traces from the viewer's eyes)
		OutLocation = UU(Pawn->GetPawnViewLocation());
	}
	else if (const FUE2SvActor* Target = P->ViewTargetActor ? Server.FindActor(P->ViewTargetActor) : nullptr)
	{
		OutLocation = Target->Location + FVector3f(0.f, 0.f, 30.f);
	}
	else
	{
		OutLocation = UU(P->SpectatorLocation);
	}
	return true;
}

FString FUE2ServerWorld::UE2WeaponClass(const UClass* WeaponClass, int32 Which)
{
	for (const UClass* C = WeaponClass; C; C = C->GetSuperClass())
	{
		const FString Name = C->GetName();
		for (const FWeaponNames& W : WeaponTable)
		{
			if (Name == W.Native)
			{
				return Which == 0 ? W.Weapon : W.Attachment;
			}
		}
	}
	return FString();
}

// =================================================================================================
// Refresh: the native game -> server actors
// =================================================================================================

void FUE2ServerWorld::Refresh(float DeltaSeconds)
{
	UWorld* W = World.Get();
	AArenaGameMode* GM = W ? W->GetAuthGameMode<AArenaGameMode>() : nullptr;
	AArenaGameState* GS = GM ? GM->GetArenaGameState() : nullptr;
	if (!W || !GM || !GS)
	{
		return;
	}
	if (FUE2SvActor* LI = Server.FindActor(LevelInfoActor))
	{
		LI->SeenFrame = Server.Frame;
		LI->bAlwaysRelevant = true;
	}
	Server.bOver = GS->Phase == EArenaMatchPhase::Ended || GS->Phase == EArenaMatchPhase::RoundOver;
	RefreshGame(GM, GS);
	RefreshPlayerStates(GS);
#if !UE_BUILD_SHIPPING
	{
		// test hook -UE2ServerTestDrive=<seconds>: the remote players' pawns then enter the nearest free vehicle (they cannot
		// be steered there in tests)
		static float DriveAt = -1.f;
		static bool bParsed = false;
		if (!bParsed)
		{
			bParsed = true;
			FParse::Value(FCommandLine::Get(), TEXT("UE2ServerTestDrive="), DriveAt);
		}
		static double NextDriveTry = 0.0;
		if (DriveAt > 0.f && FPlatformTime::Seconds() - StartTime > DriveAt && FPlatformTime::Seconds() >= NextDriveTry)
		{
			// tried once a second until a remote player is in a vehicle (a pawn and a free vehicle are needed)
			NextDriveTry = FPlatformTime::Seconds() + 1.0;
			for (TPair<int32, FRemotePlayer>& P : Players)
			{
				AArenaCharacter* Ch = P.Value.Controller.IsValid() ? Cast<AArenaCharacter>(P.Value.Controller->GetPawn()) : nullptr;
				AArenaONS_Vehicle* Best = nullptr;
				double BestD = TNumericLimits<double>::Max();
				for (TActorIterator<AArenaONS_Vehicle> It(World.Get()); It && Ch; ++It)
				{
					const double D = FVector::DistSquared(It->GetActorLocation(), Ch->GetActorLocation());
					static const bool bMulti = FParse::Param(FCommandLine::Get(), TEXT("UE2ServerTestDriveSeats"));
					if (!It->HasDriver() && !It->IsDestroyedVehicle() && D < BestD && (!bMulti || It->GetNumSeats() > 1))
					{
						BestD = D;
						Best = *It;
					}
				}
				if (Best && Ch)
				{
					const bool bIn = Best->EnterSeat(Ch, 0);
					if (bIn)
					{
						DriveAt = -1.f;
					}
					UE_LOG(LogUE2Net, Log, TEXT("UE2ServerTestDrive: %s into %s: %s"), *P.Value.Controller->PlayerState->GetPlayerName(), *Best->GetVehicleName(), bIn ? TEXT("entered") : TEXT("refused"));
				}
			}
		}
	}
	{
		// test hook -UE2ServerTestGunner=<seconds>: a bot takes the gunner seat of the free multi-seat vehicle nearest to the
		// first remote player (its turret then turns to its targets on the clients); retaken every second while free
		static float GunnerAt = -1.f;
		static bool bGunnerParsed = false;
		static double NextGunnerTry = 0.0;
		if (!bGunnerParsed)
		{
			bGunnerParsed = true;
			FParse::Value(FCommandLine::Get(), TEXT("UE2ServerTestGunner="), GunnerAt);
		}
		const double TNow = FPlatformTime::Seconds();
		if (GunnerAt > 0.f && TNow - StartTime > GunnerAt && TNow >= NextGunnerTry && Players.Num() > 0)
		{
			NextGunnerTry = TNow + 1.0;
			const APawn* Viewer = nullptr;
			for (TPair<int32, FRemotePlayer>& P : Players)
			{
				Viewer = P.Value.Controller.IsValid() ? P.Value.Controller->GetPawn() : nullptr;
				if (Viewer)
				{
					break;
				}
			}
			AArenaCharacter* Bot = nullptr;
			for (TActorIterator<AArenaCharacter> It(World.Get()); It && !Bot; ++It)
			{
				if (!It->IsDead() && It->GetController() && It->GetController()->GetPawn() == *It && !It->GetController()->IsPlayerController()
					&& !Cast<AUE2RemoteController>(It->GetController()))
				{
					Bot = *It;
				}
			}
			AArenaONS_Vehicle* Best = nullptr;
			double BestD = TNumericLimits<double>::Max();
			for (TActorIterator<AArenaONS_Vehicle> It(World.Get()); It && Viewer; ++It)
			{
				const double D = FVector::DistSquared(It->GetActorLocation(), Viewer->GetActorLocation());
				if (It->GetNumSeats() > 1 && !It->GetSeatCharacter(1) && !It->IsDestroyedVehicle() && D < BestD)
				{
					BestD = D;
					Best = *It;
				}
			}
			// kept up for the test: a bot takes the seat again whenever it is left
			if (Best && Bot && Best->EnterSeat(Bot, 1))
			{
				UE_LOG(LogUE2Net, Log, TEXT("UE2ServerTestGunner: %s in the gunner seat of %s"), Bot->GetPlayerState() ? *Bot->GetPlayerState()->GetPlayerName() : TEXT("?"), *Best->GetVehicleName());
			}
		}
	}
	{
		// test hook -UE2ServerTestMessages=<seconds>: from then on, one message every 2 s to each remote player through the
		// same path as the game's events (head shot, multi kills 1..3, then sprees: ours, another's, its end), for on-screen checks of the stock clients
		static float MsgAt = -1.f;
		static bool bMsgParsed = false;
		static int32 MsgStep = 0;
		if (!bMsgParsed)
		{
			bMsgParsed = true;
			FParse::Value(FCommandLine::Get(), TEXT("UE2ServerTestMessages="), MsgAt);
		}
		if (MsgAt > 0.f && FPlatformTime::Seconds() - StartTime > MsgAt + 2.f * MsgStep && MsgStep < 7)
		{
			for (TPair<int32, FRemotePlayer>& P : Players)
			{
				AUE2RemoteController* C = P.Value.Controller.Get();
				if (!C)
				{
					continue;
				}
				// another player for the spree lines (a bot)
				APlayerState* Other = nullptr;
				if (AGameStateBase* MGS = World.IsValid() ? World->GetGameState() : nullptr)
				{
					for (APlayerState* PS : MGS->PlayerArray)
					{
						if (PS && PS != C->PlayerState && !Other)
						{
							Other = PS;
						}
					}
				}
				if (MsgStep == 0)
				{
					ArenaMessages::Send(World.Get(), TEXT("XGame.SpecialKillMessage"), 0, nullptr, nullptr, {}, ArenaMessages::FTo::One(C));
				}
				else if (MsgStep <= 3)
				{
					ArenaMessages::Send(World.Get(), TEXT("XGame.MultiKillMessage"), MsgStep, nullptr, nullptr, {}, ArenaMessages::FTo::One(C));
				}
				else if (MsgStep == 4)
				{
					// KillingSpreeMessage as the game sends it (ArenaGameMode): our own spree, another's, its end
					ArenaMessages::Send(World.Get(), TEXT("UnrealGame.KillingSpreeMessage"), 0, C->PlayerState, nullptr, {}, ArenaMessages::FTo::One(C));
				}
				else if (MsgStep == 5 && Other)
				{
					ArenaMessages::Send(World.Get(), TEXT("UnrealGame.KillingSpreeMessage"), 1, Other, nullptr, {}, ArenaMessages::FTo::One(C));
				}
				else if (MsgStep == 6 && Other)
				{
					ArenaMessages::Send(World.Get(), TEXT("UnrealGame.KillingSpreeMessage"), 0, Other, C->PlayerState, {}, ArenaMessages::FTo::One(C));
				}
			}
			UE_LOG(LogUE2Net, Log, TEXT("UE2ServerTestMessages: step %d"), MsgStep);
			++MsgStep;
		}
	}
#endif
	RefreshVehicles();
	RefreshPawns(DeltaSeconds);
	RefreshControllers();
	RefreshProjectiles();
	RefreshPickups();
	RefreshMovers();
	RefreshFlags();
	RefreshObjectives();
	// actors whose native object is gone
	TArray<int32> Stale;
	for (auto It = NativeActors.CreateIterator(); It; ++It)
	{
		FUE2SvActor* A = Server.FindActor(It.Value());
		if (!A || A->SeenFrame != Server.Frame)
		{
			Stale.Add(It.Value());
			It.RemoveCurrent();
		}
	}
	for (int32 Id : Stale)
	{
		Server.DestroyActor(Id);
		Attachments.Remove(Id);
		DeadPawns.Remove(Id);
		FlashCounts.Remove(Id);
	}
	// beams and shields of pawns that are gone
	for (TMap<int32, int32>* Effects : { &BeamActors, &ShieldActors })
	{
		for (auto It = Effects->CreateIterator(); It; ++It)
		{
			FUE2SvActor* E = Server.FindActor(It.Value());
			if (!E || E->SeenFrame != Server.Frame)
			{
				Server.DestroyActor(It.Value());
				It.RemoveCurrent();
			}
		}
	}
	for (auto It = PawnStates.CreateIterator(); It; ++It)
	{
		if (!Server.FindActor(It.Key()))
		{
			It.RemoveCurrent();
		}
	}
	for (auto It = TauntsShown.CreateIterator(); It; ++It)
	{
		if (!Server.FindActor(It.Key()))
		{
			It.RemoveCurrent();
		}
	}
	// shot effects: sent for a moment, then gone (their clients keep bNetTemporary ones)
	const double NowTemp = FPlatformTime::Seconds();
	for (auto It = TempActors.CreateIterator(); It; ++It)
	{
		if (NowTemp - It.Value() > 0.5)
		{
			Server.DestroyActor(It.Key());
			It.RemoveCurrent();
		}
	}
	for (auto It = Attachments.CreateIterator(); It; ++It)
	{
		FUE2SvActor* A = Server.FindActor(It.Value());
		if (!A || A->SeenFrame != Server.Frame)
		{
			Server.DestroyActor(It.Value());
			It.RemoveCurrent();
		}
	}
}

void FUE2ServerWorld::RefreshGame(AArenaGameMode* GM, AArenaGameState* GS)
{
	bool bNew = false;
	// the game's own GRI class (Assault: round time and objectives progress, Invasion: waves, Mutant: who he is)
	if (GRIClass.IsEmpty())
	{
		GRIClass = GameValue(ModeId, TEXT("GameReplicationInfoClass"), TEXT("Engine.GameReplicationInfo"));
	}
	if (!Server.FindClass(GRIClass))
	{
		GRIClass = TEXT("Engine.GameReplicationInfo");
	}
	FUE2SvActor* GRI = ActorFor(GS, GRIClass, TEXT("GRI"), &bNew);
	if (!GRI)
	{
		return;
	}
	GRIActor = GRI->Id;
	GRI->bAlwaysRelevant = true;
	GRI->UpdateInterval = 0.25f;
	GRI->NetPriority = 1.f;
	const bool bTeams = HasTeams(*GS, ModeId);
	const bool bPlaying = GS->Phase == EArenaMatchPhase::Playing;
	GRI->Set(TEXT("bStopCountDown"), UE2Codec::Bool(!bPlaying || GS->TimeLimit <= 0 || GS->bOvertime));
	GRI->Set(TEXT("bMatchHasBegun"), UE2Codec::Bool(GS->Phase != EArenaMatchPhase::Countdown));
	GRI->Set(TEXT("GameName"), UE2Codec::Str(GameNameOf(ModeId)), FUE2SvProp::InitialOnly);
	GRI->Set(TEXT("GameClass"), UE2Codec::Str(Server.GetGameClass()), FUE2SvProp::InitialOnly);
	GRI->Set(TEXT("bTeamGame"), UE2Codec::Bool(bTeams), FUE2SvProp::InitialOnly);
	GRI->Set(TEXT("RemainingTime"), UE2Codec::Int(GS->RemainingTime), FUE2SvProp::InitialOnly);
	GRI->Set(TEXT("ElapsedTime"), UE2Codec::Int(int32(FPlatformTime::Seconds() - StartTime)), FUE2SvProp::InitialOnly);
	const FString Name = Server.GetSettings().ServerName;
	GRI->Set(TEXT("ServerName"), UE2Codec::Str(Name), FUE2SvProp::InitialOnly);
	// server info from the host's options (a dedicated server's ini): ?ShortName= ?AdminName= ?AdminEmail= ?MOTD=<lines|...>
	{
		const FString Opt = TEXT("?") + GM->GetMatchOptions();
		auto Decode = [](const FString& In)
		{
			FString Out;
			for (int32 i = 0; i < In.Len(); ++i)
			{
				if (In[i] == '%' && i + 2 < In.Len() && FChar::IsHexDigit(In[i + 1]) && FChar::IsHexDigit(In[i + 2]))
				{
					Out.AppendChar(TCHAR(FParse::HexNumber(*In.Mid(i + 1, 2))));
					i += 2;
				}
				else
				{
					Out.AppendChar(In[i]);
				}
			}
			return Out;
		};
		const FString Short = Decode(UGameplayStatics::ParseOption(Opt, TEXT("ShortName")));
		GRI->Set(TEXT("ShortName"), UE2Codec::Str(Short.IsEmpty() ? Name.Left(20) : Short.Left(20)), FUE2SvProp::InitialOnly);
		const FString Admin = Decode(UGameplayStatics::ParseOption(Opt, TEXT("AdminName")));
		const FString Email = Decode(UGameplayStatics::ParseOption(Opt, TEXT("AdminEmail")));
		const FString Motd = Decode(UGameplayStatics::ParseOption(Opt, TEXT("MOTD")));
		if (!Admin.IsEmpty())
		{
			GRI->Set(TEXT("AdminName"), UE2Codec::Str(Admin), FUE2SvProp::InitialOnly);
		}
		if (!Email.IsEmpty())
		{
			GRI->Set(TEXT("AdminEmail"), UE2Codec::Str(Email), FUE2SvProp::InitialOnly);
		}
		if (!Motd.IsEmpty())
		{
			// GameReplicationInfo.MessageOfTheDay: the lines as one text (UT2004's server info page shows it)
			GRI->Set(TEXT("MessageOfTheDay"), UE2Codec::Str(Motd.Replace(TEXT("|"), TEXT(" "))), FUE2SvProp::InitialOnly);
		}
	}
	GRI->Set(TEXT("GoalScore"), UE2Codec::Int(GS->GoalScore), FUE2SvProp::InitialOnly);
	GRI->Set(TEXT("TimeLimit"), UE2Codec::Int(GS->TimeLimit / 60), FUE2SvProp::InitialOnly);
	GRI->Set(TEXT("MinNetPlayers"), UE2Codec::Int(1), FUE2SvProp::InitialOnly);
	// RemainingMinute: the clients count down themselves; the server corrects them once a minute (GameInfo.Timer)
	const double Now = FPlatformTime::Seconds();
	if (bNew || Now - LastRemainingMinute >= 60.0 || !bPlaying)
	{
		LastRemainingMinute = Now;
		GRI->Set(TEXT("RemainingMinute"), UE2Codec::Int(GS->RemainingTime));
	}
	if (bTeams)
	{
		for (int32 T = 0; T < 2; ++T)
		{
			FUE2SvActor* Team = TeamActors[T] ? Server.FindActor(TeamActors[T]) : nullptr;
			if (!Team)
			{
				Team = Server.CreateActor(TEXT("XGame.xTeamRoster"), TEXT("Team"));
				TeamActors[T] = Team ? Team->Id : 0;
			}
			if (!Team)
			{
				continue;
			}
			Team->SeenFrame = Server.Frame;
			Team->bAlwaysRelevant = true;
			Team->UpdateInterval = 0.25f;
			Team->Set(TEXT("TeamIndex"), UE2Codec::Int(T), FUE2SvProp::InitialOnly);
			Team->Set(TEXT("Score"), UE2Codec::Float(float(GS->TeamScores[T])));
			if (FlagBaseActors[T])
			{
				Team->Set(TEXT("HomeBase"), UE2Codec::Actor(FlagBaseActors[T]));
			}
			GRI->Set(FString::Printf(TEXT("Teams[%d]"), T), UE2Codec::Actor(Team->Id));
			// the signs beside the scores and on the flags
			if (const FUE2ObjectRef Symbol = Server.FindStatic(ArenaArtItems::GetTeamSymbolObject(GS->GetTeamSymbol(T))); Symbol.IsStatic())
			{
				GRI->Set(FString::Printf(TEXT("TeamSymbols[%d]"), T), UE2Codec::Static(Symbol), FUE2SvProp::InitialOnly);
			}
		}
	}
	// last man standing: the HUD shows MaxLives - Deaths
	int32 MaxLives = 0;
	for (APlayerState* Base : GS->PlayerArray)
	{
		if (const AArenaPlayerState* PS = Cast<AArenaPlayerState>(Base))
		{
			if (PS->Lives >= 0)
			{
				MaxLives = FMath::Max(MaxLives, PS->Lives + PS->Deaths);
			}
		}
	}
	if (MaxLives > 0)
	{
		GRI->Set(TEXT("MaxLives"), UE2Codec::Int(MaxLives));
	}
	if (GRI->ClassPath.Equals(TEXT("UT2k4Assault.ASGameReplicationInfo"), ESearchCase::IgnoreCase))
	{
		TActorIterator<AArenaAS_Info> It(GM->GetWorld());
		if (It)
		{
			GRI->Set(TEXT("bTeamZeroIsAttacking"), UE2Codec::Bool(It->AttackingTeam == 0));
			GRI->Set(TEXT("CurrentRound"), UE2Codec::Int((It->PairNumber - 1) * 2 + It->PairRound + 1));
			GRI->Set(TEXT("MaxRounds"), UE2Codec::Int(It->PairNumber * 2));
			GRI->Set(TEXT("ObjectiveProgress"), UE2Codec::Byte(It->CurrentStage));
			GRI->Set(TEXT("RoundWinner"), UE2Codec::Byte(It->RoundWinner));
			GRI->Set(TEXT("RoundOverTime"), UE2Codec::Int(It->RoundOverTime));
			// (the clock says how much of the round is left)
			GRI->Set(TEXT("RoundTimeLimit"), UE2Codec::Int(GS->TimeLimit));
			GRI->Set(TEXT("RoundStartTime"), UE2Codec::Int(GS->TimeLimit));
		}
	}
	else if (GRI->ClassPath.Equals(TEXT("BonusPack.MutantGameReplicationInfo"), ESearchCase::IgnoreCase))
	{
		const APlayerState *Mutant = nullptr, *Lowest = nullptr;
		for (const APlayerState* Base : GS->PlayerArray)
		{
			const AArenaPlayerState* const PS = Cast<AArenaPlayerState>(Base);
			Mutant = PS && (PS->ModeFlags & UArenaRules_MUT::FlagMutant) ? PS : Mutant;
			Lowest = PS && (PS->ModeFlags & UArenaRules_MUT::FlagBottomFeeder) ? PS : Lowest;
		}
		GRI->Set(TEXT("MutantPRI"), UE2Codec::Actor(PRIActorOf(Mutant)));
		GRI->Set(TEXT("BottomFeederPRI"), UE2Codec::Actor(PRIActorOf(Lowest)));
		if (const APawn* const Body = Mutant ? Mutant->GetPawn() : nullptr)
		{
			GRI->Set(TEXT("MutantLocation"), UE2Codec::Vec(UU(Body->GetActorLocation())));
		}
	}
	else if (GRI->ClassPath.Equals(TEXT("SkaarjPack.InvasionGameReplicationInfo"), ESearchCase::IgnoreCase))
	{
		if (const AArenaINV_WaveState* WS = AArenaINV_WaveState::Get(GM))
		{
			GRI->Set(TEXT("WaveNumber"), UE2Codec::Byte(WS->GetUE2Number()));
			// InvasionGameReplicationInfo replicates WaveNumber and BaseDifficulty (FinalWave is the game's, not replicated)
			GRI->Set(TEXT("BaseDifficulty"), UE2Codec::Byte(uint8(FMath::Clamp(GM ? GM->GetBotSkill() : 3, 0, 7))), FUE2SvProp::InitialOnly);
		}
	}
	if (GS->Phase == EArenaMatchPhase::Ended)
	{
		if (bTeams && (GS->WinningTeam == 0 || GS->WinningTeam == 1))
		{
			GRI->Set(TEXT("Winner"), UE2Codec::Actor(TeamActors[GS->WinningTeam]));
		}
		else if (GS->WinningPlayer)
		{
			GRI->Set(TEXT("Winner"), UE2Codec::Actor(PRIActorOf(GS->WinningPlayer)));
		}
	}
}

void FUE2ServerWorld::RefreshPlayerStates(AArenaGameState* GS)
{
	const bool bTeams = HasTeams(*GS, ModeId);
	// (the default mutators of Onslaught and Assault, ONSDefaultMut and ASMutator)
	const TCHAR* const Class = ModeId.Equals(TEXT("ONS"), ESearchCase::IgnoreCase) ? TEXT("Onslaught.ONSPlayerReplicationInfo")
		: ModeId.Equals(TEXT("AS"), ESearchCase::IgnoreCase) ? TEXT("UT2k4Assault.ASPlayerReplicationInfo") : TEXT("XGame.xPlayerReplicationInfo");
	for (APlayerState* Base : GS->PlayerArray)
	{
		AArenaPlayerState* PS = Cast<AArenaPlayerState>(Base);
		if (!PS)
		{
			continue;
		}
		FUE2SvActor* A = ActorFor(PS, Class, TEXT("PRI"));
		if (!A)
		{
			continue;
		}
		A->bAlwaysRelevant = true;
		A->UpdateInterval = 0.5f;
		A->NetPriority = 1.f;
		const FRemotePlayer* const Whose = FindPlayerByController(PS->GetOwningController());
		A->OwnerConn = Whose ? Whose->ConnId : 0;
		A->Set(TEXT("PlayerName"), UE2Codec::Str(PS->GetPlayerName()));
		A->Set(TEXT("Score"), UE2Codec::Float(PS->GetScore()));
		A->Set(TEXT("Deaths"), UE2Codec::Float(float(PS->Deaths)));
		A->Set(TEXT("CharacterName"), UE2Codec::Str(PS->CharacterName.IsEmpty() ? FString(TEXT("Jakob")) : PS->CharacterName));
		{
			// PlayerReplicationInfo.bIsFemale (xPawn.Setup from the record's Sex): female voices and taunts on the clients
			const ArenaSP::FPlayerRecord* Rec = ArenaSP::FindPlayer(PS->CharacterName.IsEmpty() ? FString(TEXT("Jakob")) : PS->CharacterName);
			A->Set(TEXT("bIsFemale"), UE2Codec::Bool(Rec && Rec->Sex.Equals(TEXT("Female"), ESearchCase::IgnoreCase)));
		}
		A->Set(TEXT("PlayerID"), UE2Codec::Int(PS->GetPlayerId()), FUE2SvProp::InitialOnly);
		if (!PS->VoiceName.IsEmpty())
		{
			A->Set(TEXT("VoiceTypeName"), UE2Codec::Str(PS->VoiceName), FUE2SvProp::InitialOnly);
		}
		if (const UArenaRules_ONS* const Ons = Cast<UArenaRules_ONS>(RulesOf(World.Get())); Ons && !PS->IsABot())
		{
			const AArenaONS_PowerNode* const Start = Ons->GetStartNode(PS->GetOwningController());
			const int32* const Id = Start ? NativeActors.Find(const_cast<AArenaONS_PowerNode*>(Start)) : nullptr;
			A->Set(TEXT("StartCore"), UE2Codec::Actor(Id ? *Id : 0));
		}
		A->Set(TEXT("bBot"), UE2Codec::Bool(PS->IsABot()), FUE2SvProp::InitialOnly);
		A->Set(TEXT("bNoTeam"), UE2Codec::Bool(!bTeams), FUE2SvProp::InitialOnly);
		A->Set(TEXT("bOnlySpectator"), UE2Codec::Bool(PS->IsOnlyASpectator()));
		A->Set(TEXT("bIsSpectator"), UE2Codec::Bool(PS->IsSpectator() || PS->IsOnlyASpectator()));
		A->Set(TEXT("bOutOfLives"), UE2Codec::Bool(PS->bEliminated));
		A->Set(TEXT("Ping"), UE2Codec::Byte(PS->IsABot() ? 0 : FMath::Clamp(int32(PS->GetPingInMilliseconds()) / 4, 0, 255)), FUE2SvProp::NotOwner);
		if (bTeams)
		{
			A->Set(TEXT("Team"), UE2Codec::Actor(TeamActor(GS->IsTeamGame() || PS->IsOnlyASpectator() ? int32(PS->Team) : 0)));
			A->Set(TEXT("TeamID"), UE2Codec::Int(PS->TeamSlot));
		}
		// the CTF flag the player carries (HUD flag icons)
		int32 FlagActor = 0;
		if (const AController* C = PS->GetOwningController())
		{
			if (const AArenaCharacter* Ch = Cast<AArenaCharacter>(C->GetPawn()))
			{
				FlagActor = Ch->CarriedFlag ? PawnActorOf(Ch->CarriedFlag) : 0;
			}
		}
		A->Set(TEXT("HasFlag"), UE2Codec::Actor(FlagActor));
		// PlayerReplicationInfo.UpdatePlayerLocation: PlayerZone / PlayerVolume of the pawn (map actors, static
		// references), for GetLocationName (team chat "Name (location): text", the scoreboard); none while dead
		FUE2NetValue Zone = UE2Codec::None(), Volume = UE2Codec::None();
		const APawn* LocPawn = PS->GetPawn();
		const UArenaWorldZoneSubsystem* Zones = LocPawn ? UArenaWorldZoneSubsystem::Get(LocPawn) : nullptr;
		if (Zones)
		{
			const FVector Loc = LocPawn->GetActorLocation();
			if (const AArenaZoneInfo* Z = Zones->GetZoneAt(Loc))
			{
				const FUE2ObjectRef Ref = Z->UE2Name.IsEmpty() ? FUE2ObjectRef() : Server.FindStatic(MapName + TEXT(".") + Z->UE2Name);
				if (Ref.IsStatic())
				{
					Zone = UE2Codec::Static(Ref);
				}
			}
			if (const UArenaWorldZoneSubsystem::FPlace* const Place = Zones->GetPlaceAt(Loc))
			{
				const FUE2ObjectRef Ref = Server.FindStatic(MapName + TEXT(".") + Place->UE2Name);
				if (Ref.IsStatic())
				{
					Volume = UE2Codec::Static(Ref);
				}
			}
		}
		A->Set(TEXT("PlayerZone"), Zone);
		A->Set(TEXT("PlayerVolume"), Volume);
	}
}

void FUE2ServerWorld::RefreshControllers()
{
	const double Now = FPlatformTime::Seconds();
	for (TPair<int32, FRemotePlayer>& KV : Players)
	{
		FRemotePlayer& P = KV.Value;
		FUE2SvActor* PC = Server.FindActor(P.PCActor);
		AUE2RemoteController* C = P.Controller.Get();
		if (!PC || !C)
		{
			continue;
		}
		PC->SeenFrame = Server.Frame;
		PC->OwnerConn = P.ConnId;
		if (const FUE2ServerConnection* Conn = Server.FindConnection(P.ConnId))
		{
			if (C->PlayerState)
			{
				C->PlayerState->SetCompressedPing(uint8(FMath::Clamp(Conn->PingMs / 4, 0, 255)));
			}
		}
		PC->bOnlyRelevantToOwner = true;
		PC->UpdateInterval = 0.1f;
		PC->NetPriority = 3.f;
		APawn* Pawn = C->GetPawn();
		AArenaCharacter* Ch = Cast<AArenaCharacter>(Pawn);
		const bool bAlive = Ch && !Ch->IsDead();
		const FVector Loc = Pawn ? Pawn->GetActorLocation() : P.SpectatorLocation;
		PC->Location = UU(Loc);
		PC->Set(TEXT("Role"), UE2Codec::Byte(3));
		PC->Set(TEXT("bNetOwner"), UE2Codec::Bool(true));
		PC->Set(TEXT("PlayerReplicationInfo"), UE2Codec::Actor(PRIActorOf(C->PlayerState)));
		PC->Set(TEXT("GameReplicationInfo"), UE2Codec::Actor(GRIActor));
		const bool bInVehicle = Pawn && !Ch && (Cast<AArenaONS_Vehicle>(Pawn) || Cast<AArenaONS_VehicleSeat>(Pawn));
		PC->Set(TEXT("Pawn"), UE2Codec::Actor((bAlive || bInVehicle) ? PawnActorOf(Pawn) : 0));
		const AArenaPlayerState* const Info = C->GetPlayerState<AArenaPlayerState>();
		const AArenaGameMode* const GM = World->GetAuthGameMode<AArenaGameMode>();
		PC->Set(TEXT("Adrenaline"), UE2Codec::Int(bAlive ? int32(Ch->Adrenaline) : Info ? int32(Info->KeptAdrenaline) : 0));
		PC->Set(TEXT("bAdrenalineEnabled"), UE2Codec::Bool(!GM || !GM->GetRules() || GM->GetRules()->HasAdrenaline()));
		UpdatePossession(P);
		(void)Now;
	}
}

void FUE2ServerWorld::RefreshPawns(float DeltaSeconds)
{
	UWorld* W = World.Get();
	const double Now = FPlatformTime::Seconds();
	for (TActorIterator<AArenaCharacter> It(W); It; ++It)
	{
		AArenaCharacter* Ch = *It;
		if (!IsValid(Ch))
		{
			continue;
		}
		bool bNew = false;
		// invasion monsters are the stock SkaarjPack monsters
		FString PawnClass = TEXT("XGame.xPawn");
		const AArenaINV_Monster* Monster = Cast<AArenaINV_Monster>(Ch);
		if (Monster)
		{
			static const TCHAR* MonsterClasses[] = { TEXT("SkaarjPack.SkaarjPupae"), TEXT("SkaarjPack.RazorFly"), TEXT("SkaarjPack.Manta"), TEXT("SkaarjPack.Krall"),
				TEXT("SkaarjPack.EliteKrall"), TEXT("SkaarjPack.GasBag"), TEXT("SkaarjPack.Brute"), TEXT("SkaarjPack.Behemoth"), TEXT("SkaarjPack.Skaarj"),
				TEXT("SkaarjPack.IceSkaarj"), TEXT("SkaarjPack.FireSkaarj"), TEXT("SkaarjPack.Warlord") };
			const int32 Type = int32(Monster->GetMonsterType());
			PawnClass = Type >= 0 && Type < int32(UE_ARRAY_COUNT(MonsterClasses)) ? MonsterClasses[Type] : TEXT("SkaarjPack.Skaarj");
		}
		FUE2SvActor* A = ActorFor(Ch, PawnClass, TEXT("Pawn"), &bNew);
		if (!A)
		{
			continue;
		}
		const AUE2RemoteController* RC = Cast<AUE2RemoteController>(Ch->GetController());
		if (RC)
		{
			A->OwnerConn = RC->ConnId;
		}
		else if (!Ch->IsDead())
		{
			A->OwnerConn = 0;
		}
		const FRemotePlayer* Owner = A->OwnerConn ? Players.Find(A->OwnerConn) : nullptr;
		const int32 OwnerPC = Owner ? Owner->PCActor : 0;
		const FVector Loc = Ch->GetActorLocation();
		const FVector Vel = Ch->GetVelocity();
		const FRotator Turned = Ch->GetBodyRotation();
		A->Location = UU(Loc);
		A->Rotation = FIntVector(RotUU(Turned.Pitch), RotUU(Turned.Yaw), 0);
		A->UpdateInterval = 1.f / 30.f;
		// CheckEndGame: EndGameFocus.bAlwaysRelevant
		A->bAlwaysRelevant = A->Id == EndGameFocusActor;
		A->CullDistance = 0.f;
		A->bUseLineOfSight = true;
		A->NetPriority = 3.f;

		// roles from the client's side: our pawn is autonomous to its owner, simulated to everyone else
		A->Set(TEXT("Role"), UE2Codec::Byte(2));
		A->SetOwnerValue(TEXT("Role"), UE2Codec::Byte(3));
		if (OwnerPC)
		{
			A->Set(TEXT("Owner"), UE2Codec::Actor(OwnerPC), FUE2SvProp::OwnerOnly);
			A->Set(TEXT("Controller"), UE2Codec::Actor(OwnerPC), FUE2SvProp::OwnerOnly);
		}
		// (UE2's pawn is higher than ours: where the clients expect it)
		const FVector NetLoc = Loc + FVector(0.0, 0.0, Ch->GetRise());
		A->Set(TEXT("PawnPosition"), PawnPosition(NetLoc, A->Rotation, Vel), FUE2SvProp::NotOwner, true);
		A->Set(TEXT("Physics"), UE2Codec::Byte(PhysicsOf(Ch)), FUE2SvProp::InitialOnly);
		if (const int32* Vehicle = DriverVehicles.Find(Ch))
		{
			A->Set(TEXT("DrivenVehicle"), UE2Codec::Actor(*Vehicle));
		}
		else
		{
			A->Set(TEXT("DrivenVehicle"), UE2Codec::None());
		}
		const FRotator View = Ch->GetViewRotation();
		A->Set(TEXT("ViewPitch"), UE2Codec::Byte((RotUU(View.Pitch) >> 8) & 255), FUE2SvProp::NotOwner, true);
		const APlayerState* PS = Ch->GetPlayerState();
		if (PS)
		{
			A->Set(TEXT("PlayerReplicationInfo"), UE2Codec::Actor(PRIActorOf(PS)));
		}
		A->Set(TEXT("Health"), UE2Codec::Int(FMath::Max(0, FMath::RoundToInt(Ch->Health))));
		A->Set(TEXT("ShieldStrength"), UE2Codec::Float(Ch->Shield));
		A->Set(TEXT("bIsCrouched"), UE2Codec::Bool(Ch->bIsCrouched));
		const UArenaCharacterMovement* Movement = Cast<UArenaCharacterMovement>(Ch->GetCharacterMovement());
		A->Set(TEXT("bIsWalking"), UE2Codec::Bool(Movement && Movement->bUE2Walking));
		A->Set(TEXT("bIsTyping"), UE2Codec::Bool(Ch->bIsTyping));
		if (!Monster)
		{
			A->Set(TEXT("bInvis"), UE2Codec::Bool(Ch->IsInvisible()));
		}
		PawnEventSounds(*A, Ch);

		if (Ch->IsDead())
		{
			if (!DeadPawns.Contains(A->Id))
			{
				DeadPawns.Add(A->Id, Now);
				A->Set(TEXT("TearOffMomentum"), UE2Codec::Vec(UU(Vel * 0.5f)));
				A->Set(TEXT("TakeHitLocation"), UE2Codec::Vec(UU(Loc)));
			}
			A->Set(TEXT("bTearOff"), UE2Codec::Bool(true));
			A->bTearOff = true;
			continue;
		}

		if (Monster)
		{
			continue; // monsters fight with their own (client side) attacks: no weapon or attachment
		}
		if (int32& Shown = TauntsShown.FindOrAdd(A->Id, 0); Shown != Ch->NumTaunts)
		{
			Shown = Ch->NumTaunts;
			A->Set(TEXT("AnimAction"), UE2Codec::Name(Ch->TauntShown));
		}
		// inventory (owner only) and the third person weapon
		AArenaWeapon* Current = Ch->GetCurrentWeapon();
		int32 AttachId = 0;
		if (Current)
		{
			const FString AttachClass = UE2WeaponClass(Current->GetClass(), 1);
			int32* Existing = Attachments.Find(A->Id);
			FUE2SvActor* Att = Existing ? Server.FindActor(*Existing) : nullptr;
			if (Att && Att->ClassPath != AttachClass)
			{
				Server.DestroyActor(Att->Id);
				Attachments.Remove(A->Id);
				Att = nullptr;
			}
			if (!Att && !AttachClass.IsEmpty())
			{
				Att = Server.CreateActor(AttachClass, TEXT("Attachment"));
				if (Att)
				{
					Attachments.Add(A->Id, Att->Id);
					FlashCounts.Add(Att->Id, Current->NetShotCount);
					A->Set(TEXT("AnimAction"), UE2Codec::Name(TEXT("Weapon_Switch")));
				}
			}
			if (Att)
			{
				Att->SeenFrame = Server.Frame;
				Att->Location = A->Location;
				Att->UpdateInterval = 1.f / 30.f;
				Att->OwnerConn = A->OwnerConn;
				Att->RelevancyParent = A->Id;
				Att->NetPriority = 2.f;
				Att->Set(TEXT("Instigator"), UE2Codec::Actor(A->Id));
				Att->Set(TEXT("Base"), UE2Codec::Actor(A->Id));
				// FlashCount: changes with every shot (0 = not firing), the fire mode with it
				int32& Last = FlashCounts.FindOrAdd(Att->Id);
				const FUE2SvProp* FC = Att->Props.Find(TEXT("FlashCount"));
				int32 Flash = FC ? FC->Value.I : 0;
				if (Current->NetShotCount != Last)
				{
					Last = Current->NetShotCount;
					PlayFireSound(*A, UE2WeaponClass(Current->GetClass(), 0), Current->NetShotMode);
					int32& LastHit = HitscanCounts.FindOrAdd(Att->Id);
					if (Current->NetHitscanCount != LastHit)
					{
						LastHit = Current->NetHitscanCount;
						SpawnShotEffect(*A, *Att, Current);
					}
					Flash = (Flash % 254) + 1;
					Att->Set(TEXT("FiringMode"), UE2Codec::Byte(Current->NetShotMode), FUE2SvProp::NotOwner);
				}
				else if (!Current->IsFiring(0) && !Current->IsFiring(1))
				{
					Flash = 0;
				}
				Att->Set(TEXT("FlashCount"), UE2Codec::Byte(Flash), FUE2SvProp::NotOwner);
				AttachId = Att->Id;
			}
		}
		// what it hums, like its weapon as long as that fires (Pawn.AmbientSound; the others are only sent along with it)
		const ArenaSounds::FHum& Hum = Ch->GetHum();
		const FUE2ObjectRef Ambient = Hum.Sound.IsEmpty() ? FUE2ObjectRef() : FindShared(Hum.Sound);
		A->Set(TEXT("AmbientSound"), Ambient.IsStatic() ? UE2Codec::Static(Ambient) : UE2Codec::None());
		if (Ambient.IsStatic())
		{
			A->Set(TEXT("SoundRadius"), UE2Codec::Float(Hum.Radius));
			A->Set(TEXT("SoundVolume"), UE2Codec::Byte(Hum.Volume));
			A->Set(TEXT("SoundPitch"), UE2Codec::Byte(Hum.Pitch));
		}
		{
			const AArenaPlayerState* TeamPS = Ch->GetPlayerState<AArenaPlayerState>();
			RefreshWeaponEffects(*A, AttachId, Current, TeamPS ? TeamPS->Team : -1);
		}
		if (Owner)
		{
			// the owner's inventory: each weapon an owner-only actor, linked through Inventory like UE2's list
			const TArray<TObjectPtr<AArenaWeapon>>& Weapons = Ch->GetWeapons();
			TArray<FUE2SvActor*> List;
			for (AArenaWeapon* Wp : Weapons)
			{
				if (!IsValid(Wp))
				{
					continue;
				}
				const FString WeaponClass = UE2WeaponClass(Wp->GetClass(), 0);
				FUE2SvActor* WA = ActorFor(Wp, WeaponClass, TEXT("Weapon"));
				if (!WA)
				{
					continue;
				}
				WA->OwnerConn = A->OwnerConn;
				WA->bOnlyRelevantToOwner = true;
				WA->Location = A->Location;
				WA->UpdateInterval = 0.2f;
				WA->NetPriority = 1.f;
				WA->Set(TEXT("Owner"), UE2Codec::Actor(A->Id));
				WA->Set(TEXT("Instigator"), UE2Codec::Actor(A->Id));
				WA->Set(TEXT("AmmoCharge[0]"), UE2Codec::Int(Wp->bInfiniteAmmo ? 999 : Wp->Ammo));
				WA->Set(TEXT("AmmoCharge[1]"), UE2Codec::Int(Wp->bInfiniteAmmo ? 999 : (Wp->AltMaxAmmo > 0 ? Wp->AltAmmo : Wp->Ammo)));
				WA->Set(TEXT("ThirdPersonActor"), UE2Codec::Actor(Wp == Current ? AttachId : 0));
				List.Add(WA);
			}
			for (int32 i = 0; i < List.Num(); ++i)
			{
				List[i]->Set(TEXT("Inventory"), UE2Codec::Actor(i + 1 < List.Num() ? List[i + 1]->Id : 0));
			}
			A->Set(TEXT("Inventory"), UE2Codec::Actor(List.Num() > 0 ? List[0]->Id : 0), FUE2SvProp::OwnerOnly);
		}
	}
	(void)DeltaSeconds;
}

void FUE2ServerWorld::RefreshProjectiles()
{
	for (TActorIterator<AArenaProjectile> It(World.Get()); It; ++It)
	{
		AArenaProjectile* P = *It;
		if (!IsValid(P))
		{
			continue;
		}
		const FString Class = ProjectileClass(P);
		bool bNew = false;
		FUE2SvActor* A = ActorFor(P, Class, TEXT("Projectile"), &bNew);
		if (!A)
		{
			continue;
		}
		const FVector Vel = P->GetVelocity();
		A->Location = UU(P->GetActorLocation());
		const FRotator Rot = Vel.IsNearlyZero() ? P->GetActorRotation() : Vel.Rotation();
		A->Rotation = FIntVector(RotUU(Rot.Pitch), RotUU(Rot.Yaw), RotUU(Rot.Roll));
		A->UpdateInterval = 0.1f;
		A->bUseLineOfSight = true;
		A->NetPriority = 2.5f;
		if (APawn* Inst = P->GetInstigator())
		{
			A->Set(TEXT("Instigator"), UE2Codec::Actor(PawnActorOf(Inst)), FUE2SvProp::InitialOnly);
		}
		A->Set(TEXT("Velocity"), UE2Codec::Vec(UU(Vel)), A->bNetTemporary ? FUE2SvProp::InitialOnly : FUE2SvProp::All, !A->bNetTemporary);
		if (!A->bNetTemporary)
		{
			A->Set(TEXT("Location"), UE2Codec::Vec(A->Location), FUE2SvProp::All, true);
		}
	}
}

void FUE2ServerWorld::RefreshPickups()
{
	for (TActorIterator<AArenaPickup> It(World.Get()); It; ++It)
	{
		AArenaPickup* P = *It;
		if (!IsValid(P))
		{
			continue;
		}
		const FString& Class = P->GetUE2Class();
		FUE2SvActor* A = ActorFor(P, Class, TEXT("Pickup"));
		if (!A)
		{
			continue;
		}
		A->Location = UU(P->GetActorLocation());
		A->bAlwaysRelevant = true;
		A->UpdateInterval = 0.5f;
		A->NetPriority = 1.4f;
		if (const AArenaDroppedWeapon* const Dropped = Cast<AArenaDroppedWeapon>(P))
		{
			// Pickup.InitDroppedPickupFor
			const FArenaFalling& Fall = Dropped->GetFall();
			A->bAlwaysRelevant = false;
			A->bUseLineOfSight = true;
			A->UpdateInterval = 1.f / 8.f;
			A->Rotation = FIntVector(RotUU(Fall.Turn.Pitch), RotUU(Fall.Turn.Yaw), RotUU(Fall.Turn.Roll));
			A->Set(TEXT("Physics"), UE2Codec::Byte(Dropped->GetShare() < 1.f ? 5 : Dropped->IsFalling() ? 2 : 0), FUE2SvProp::InitialOnly); // (PHYS_Rotating, PHYS_Falling, PHYS_None)
			A->Set(TEXT("Velocity"), UE2Codec::Vec(UU(Fall.Velocity)), FUE2SvProp::All, true);
			A->Set(TEXT("Location"), UE2Codec::Vec(A->Location), FUE2SvProp::All, true);
			A->Set(TEXT("Rotation"), UE2Codec::Rot(A->Rotation), FUE2SvProp::All, true);
			if (Dropped->GetShare() < 1.f)
			{
				A->Set(TEXT("DrawScale"), UE2Codec::Float(float(P->GetItem().Scale.Z) * FMath::Max(Dropped->GetShare(), 0.01f)));
			}
		}
		A->Set(TEXT("bHidden"), UE2Codec::Bool(!P->IsAvailable()));
		bool& bWasAvailable = PickupStates.FindOrAdd(A->Id, P->IsAvailable());
		if (bWasAvailable && !P->IsAvailable())
		{
			// taken: the pickup's PickupSound for everyone near (Pickup.AnnouncePickup)
			HearSound(DefaultObject(Class, TEXT("PickupSound")), A->Location, 1.f, 300.f, 0, A->Id * 16 + 7, true);
		}
		bWasAvailable = P->IsAvailable();
	}
}

void FUE2ServerWorld::RefreshMovers()
{
	struct FMoveSeen
	{
		int32 Serial = -1;
		FVector FromLoc = FVector::ZeroVector;
		FRotator FromRot = FRotator::ZeroRotator;
		float Alpha = 0.f;
		float Rate = 1.f;
		int32 Key = 0;
		int32 PrevKey = 0;
	};
	static TMap<int32, FMoveSeen> Moves;
	for (TActorIterator<AArenaMover> It(World.Get()); It; ++It)
	{
		AArenaMover* M = *It;
		if (!IsValid(M) || M->UE2Name.IsEmpty())
		{
			continue;
		}
		int32* Id = NativeActors.Find(M);
		FUE2SvActor* A = Id ? Server.FindActor(*Id) : nullptr;
		if (!A)
		{
			if (Id)
			{
				continue; // not in the map package (tried before)
			}
			A = Server.CreateMapActor(MapName + TEXT(".") + M->UE2Name, FString(), TEXT("Mover"));
			NativeActors.Add(M, A ? A->Id : 0);
			if (!A)
			{
				continue;
			}
			A->Native = M;
		}
		A->SeenFrame = Server.Frame;
		A->UpdateInterval = 0.05f;
		A->Location = UU(M->GetNetLocation());
		FVector FromLoc;
		FRotator FromRot;
		int32 Key = 0, PrevKey = 0, Serial = 0;
		float Alpha = 0.f, Rate = 1.f;
		M->GetNetMoveState(FromLoc, FromRot, Key, PrevKey, Alpha, Rate, Serial);
		FMoveSeen& Seen = Moves.FindOrAdd(A->Id);
		if (Seen.Serial != Serial)
		{
			// a move started: UE2 Mover.InterpolateTo replicates where it starts and how fast it goes
			Seen.Serial = Serial;
			Seen.FromLoc = FromLoc;
			Seen.FromRot = FromRot;
			Seen.Alpha = Alpha;
			Seen.Rate = Rate;
			Seen.Key = Key;
			Seen.PrevKey = PrevKey;
		}
		if (Serial > 0)
		{
			A->Set(TEXT("SimOldPos"), UE2Codec::Vec(UU(Seen.FromLoc)));
			A->Set(TEXT("SimOldRotPitch"), UE2Codec::Int(RotUU(Seen.FromRot.Pitch)));
			A->Set(TEXT("SimOldRotYaw"), UE2Codec::Int(RotUU(Seen.FromRot.Yaw)));
			A->Set(TEXT("SimOldRotRoll"), UE2Codec::Int(RotUU(Seen.FromRot.Roll)));
			A->Set(TEXT("SimInterpolate"), UE2Codec::Vec(FVector3f(100.f * Seen.Alpha, 100.f * FMath::Max(0.01f, Seen.Rate), float(256 * Seen.PrevKey + Seen.Key))));
		}
		if (!M->IsMoving())
		{
			const FRotator R = M->GetNetRotation();
			A->Set(TEXT("RealPosition"), UE2Codec::Vec(UU(M->GetNetLocation())));
			A->Set(TEXT("RealRotation"), UE2Codec::Rot(FIntVector(RotUU(R.Pitch), RotUU(R.Yaw), RotUU(R.Roll))));
		}
	}
}

void FUE2ServerWorld::RefreshFlags()
{
	for (TActorIterator<AArenaFlag> It(World.Get()); It; ++It)
	{
		AArenaFlag* F = *It;
		if (!IsValid(F))
		{
			continue;
		}
		const int32 Team = F->GetTeam();
		FUE2SvActor* A = ActorFor(F, Team == 0 ? TEXT("XGame.xRedFlag") : TEXT("XGame.xBlueFlag"), TEXT("Flag"));
		if (!A)
		{
			continue;
		}
		A->bAlwaysRelevant = true;
		A->UpdateInterval = 0.1f;
		A->NetPriority = 2.5f;
		A->Location = UU(F->GetState() == EArenaFlagState::Dropped ? F->GetLightLocation() : F->GetFlagLocation());
		const AArenaCharacter* Holder = F->GetHolder();
		const bool bHeld = F->GetState() == EArenaFlagState::Carried && Holder;
		A->Set(TEXT("Team"), UE2Codec::Actor(TeamActor(Team)));
		A->Set(TEXT("bHome"), UE2Codec::Bool(F->IsHome()));
		A->Set(TEXT("bHeld"), UE2Codec::Bool(bHeld));
		A->Set(TEXT("HolderPRI"), UE2Codec::Actor(bHeld ? PRIActorOf(Holder->GetPlayerState()) : 0));
		A->Set(TEXT("Base"), UE2Codec::Actor(bHeld ? PawnActorOf(Holder) : 0));
		A->Set(TEXT("bOnlyDrawIfAttached"), UE2Codec::Bool(bHeld));
		A->Set(TEXT("AttachmentBone"), UE2Codec::Name(bHeld ? FName(TEXT("FlagHand")) : NAME_None));
		A->Set(TEXT("bCollideActors"), UE2Codec::Bool(!bHeld));
		A->Set(TEXT("bHidden"), UE2Codec::Bool(F->IsSeenAtBase())); // (then the base shows one of its own)
		if (!bHeld)
		{
			A->Set(TEXT("Location"), UE2Codec::Vec(A->Location));
			if (F->GetState() == EArenaFlagState::Dropped)
			{
				const FRotator Turn = F->GetDropTurn();
				A->Rotation = FIntVector(RotUU(Turn.Pitch), RotUU(Turn.Yaw), RotUU(Turn.Roll));
				A->Set(TEXT("Rotation"), UE2Codec::Rot(A->Rotation));
				A->Set(TEXT("Velocity"), UE2Codec::Vec(UU(F->GetDropVelocity())));
			}
		}
		if (FUE2SvActor* Base = Server.FindActor(FlagBaseActors[FMath::Clamp(Team, 0, 1)]))
		{
			Base->SeenFrame = Server.Frame;
			Base->UpdateInterval = 0.25f;
			Base->Set(TEXT("bHidden"), UE2Codec::Bool(!F->IsSeenAtBase()));
		}
		if (FUE2SvActor* GRI = Server.FindActor(GRIActor))
		{
			// GRI.FlagState: 0 home, 1 held by its own team, 2 held by the enemy, 3 down
			const int32 State = F->IsHome() ? 0 : (bHeld ? 2 : 3);
			GRI->Set(FString::Printf(TEXT("FlagState[%d]"), FMath::Clamp(Team, 0, 1)), UE2Codec::Byte(State));
		}
	}
}

void FUE2ServerWorld::RefreshObjectives()
{
	UWorld* W = World.Get();
	// double domination: the map's xDomPointA / xDomPointB
	for (TActorIterator<AArenaDOM_ControlPoint> It(W); It; ++It)
	{
		AArenaDOM_ControlPoint* Point = *It;
		const FString* Name = IsValid(Point) ? DomPointNames.Find(Point->Label.ToUpper()) : nullptr;
		if (!Name)
		{
			continue;
		}
		int32* Id = NativeActors.Find(Point);
		FUE2SvActor* A = Id ? Server.FindActor(*Id) : nullptr;
		if (!A)
		{
			if (Id)
			{
				continue;
			}
			A = Server.CreateMapActor(MapName + TEXT(".") + *Name, FString(), TEXT("DomPoint"));
			NativeActors.Add(Point, A ? A->Id : 0);
			if (!A)
			{
				continue;
			}
			A->Native = Point;
		}
		A->SeenFrame = Server.Frame;
		A->UpdateInterval = 0.2f;
		A->Location = UU(Point->GetActorLocation());
		A->Set(TEXT("ControllingTeam"), UE2Codec::Actor(TeamActor(Point->OwnerTeam)));
		A->Set(TEXT("bControllable"), UE2Codec::Bool(Point->bEnabled));
	}
	// onslaught: power nodes and cores are the map's own ONSPowerNode / ONSPowerCore actors (their state only)
	for (TActorIterator<AArenaONS_PowerNode> It(W); It; ++It)
	{
		AArenaONS_PowerNode* Node = *It;
		if (!IsValid(Node) || Node->UE2SourceName.IsEmpty())
		{
			continue;
		}
		int32* Id = NativeActors.Find(Node);
		FUE2SvActor* A = Id ? Server.FindActor(*Id) : nullptr;
		if (!A)
		{
			if (Id)
			{
				continue;
			}
			A = Server.CreateMapActor(MapName + TEXT(".") + Node->UE2SourceName, FString(), TEXT("Objective"));
			NativeActors.Add(Node, A ? A->Id : 0);
			if (!A)
			{
				continue;
			}
			A->Native = Node;
		}
		A->SeenFrame = Server.Frame;
		A->bAlwaysRelevant = true;
		A->UpdateInterval = 0.25f;
		const int32 Team = Node->GetTeam();
		// ONSPowerCore.CoreStage: 0 active, 1 destroyed, 2 constructing, 4 neutral; DefenderTeamIndex 2 = nobody
		const uint8 Stage = Node->GetStage() == EArenaONS_Stage::None ? 4 : uint8(Node->GetStage());
		A->Set(TEXT("CoreStage"), UE2Codec::Byte(Stage));
		A->Set(TEXT("DefenderTeamIndex"), UE2Codec::Byte((Team == 0 || Team == 1) && !Node->IsNeutral() ? Team : 2));
		A->Set(TEXT("Health"), UE2Codec::Int(FMath::Max(0, FMath::RoundToInt(Node->GetHealth()))));
		A->Set(TEXT("bSevered"), UE2Codec::Bool(Node->IsSevered()));
		A->Set(TEXT("bUnderAttack"), UE2Codec::Bool(Node->IsUnderAttack()));
		A->Set(TEXT("bPoweredByRed"), UE2Codec::Bool(Node->IsAttackableBy(0) || Node->IsBuildableBy(0)));
		A->Set(TEXT("bPoweredByBlue"), UE2Codec::Bool(Node->IsAttackableBy(1) || Node->IsBuildableBy(1)));
	}
	// assault: the map's objectives (GameObjective: active, disabled when done, the defending team, health)
	for (TActorIterator<AArenaAS_Objective> It(W); It; ++It)
	{
		AArenaAS_Objective* Obj = *It;
		if (!IsValid(Obj) || Obj->UE2SourceName.IsEmpty())
		{
			continue;
		}
		int32* Id = NativeActors.Find(Obj);
		FUE2SvActor* A = Id ? Server.FindActor(*Id) : nullptr;
		if (!A)
		{
			if (Id)
			{
				continue;
			}
			A = Server.CreateMapActor(MapName + TEXT(".") + Obj->UE2SourceName, FString(), TEXT("Objective"));
			NativeActors.Add(Obj, A ? A->Id : 0);
			if (!A)
			{
				continue;
			}
			A->Native = Obj;
		}
		A->SeenFrame = Server.Frame;
		A->bAlwaysRelevant = true;
		A->UpdateInterval = 0.25f;
		A->Set(TEXT("bActive"), UE2Codec::Bool(Obj->IsActive()));
		A->Set(TEXT("bDisabled"), UE2Codec::Bool(Obj->IsCompleted()));
		A->Set(TEXT("DefenderTeamIndex"), UE2Codec::Byte(FMath::Clamp(Obj->GetDefendingTeam(), 0, 2)));
		A->Set(TEXT("bIsCritical"), UE2Codec::Bool(Obj->IsContested()));
		if (Obj->GetMaxHealth() > 0.f && A->Class && A->Class->FindPropertyByName(TEXT("Health")))
		{
			A->Set(TEXT("Health"), UE2Codec::Int(FMath::Max(0, FMath::RoundToInt(Obj->GetHealth()))));
		}
	}
	// bombing run: the ball (XGame.xBombFlag, a GameObject like the CTF flags)
	for (TActorIterator<AArenaBR_Ball> It(W); It; ++It)
	{
		AArenaBR_Ball* Ball = *It;
		if (!IsValid(Ball))
		{
			continue;
		}
		FUE2SvActor* A = ActorFor(Ball, TEXT("XGame.xBombFlag"), TEXT("Ball"));
		if (!A)
		{
			continue;
		}
		A->bAlwaysRelevant = true;
		A->UpdateInterval = 0.05f;
		const AArenaCharacter* Carrier = Ball->GetCarrier();
		const bool bHeld = Ball->IsCarried() && Carrier;
		const FVector Loc = Ball->GetObjectLocation();
		A->Location = UU(Loc);
		A->Set(TEXT("bHome"), UE2Codec::Bool(Ball->IsHome()));
		A->Set(TEXT("bHeld"), UE2Codec::Bool(bHeld));
		A->Set(TEXT("HolderPRI"), UE2Codec::Actor(bHeld ? PRIActorOf(Carrier->GetPlayerState()) : 0));
		A->Set(TEXT("Base"), UE2Codec::Actor(bHeld ? PawnActorOf(Carrier) : 0));
		A->Set(TEXT("bOnlyDrawIfAttached"), UE2Codec::Bool(bHeld));
		A->Set(TEXT("AttachmentBone"), UE2Codec::Name(bHeld ? FName(TEXT("FlagHand")) : NAME_None));
		A->Set(TEXT("bHidden"), UE2Codec::Bool(false));
		if (!bHeld)
		{
			// thrown or lying: simulated by the clients from location, velocity and physics (falling while it moves)
			const FVector Vel = Ball->GetVelocity();
			A->Set(TEXT("Location"), UE2Codec::Vec(A->Location), FUE2SvProp::All, true);
			A->Set(TEXT("Velocity"), UE2Codec::Vec(UU(Vel)), FUE2SvProp::All, true);
			A->Set(TEXT("Physics"), UE2Codec::Byte(Vel.IsNearlyZero(1.f) ? 0 : 2));
		}
	}
}

void FUE2ServerWorld::SpawnShotEffect(const FUE2SvActor& Pawn, FUE2SvActor& Attachment, const AArenaWeapon* Weapon)
{
	const FString Native = Weapon->GetClass()->GetName();
	const FVector3f End = UU(Weapon->NetShotEnd);
	// bullets: the attachment spawns the impacts from mHitLocation each time SpawnHitCount changes
	if (Native.Contains(TEXT("Carbine")) || Native.Contains(TEXT("RotaryGun")))
	{
		const FUE2SvProp* Count = Attachment.Props.Find(TEXT("SpawnHitCount"));
		Attachment.Set(TEXT("mHitLocation"), UE2Codec::Vec(End));
		Attachment.Set(TEXT("SpawnHitCount"), UE2Codec::Byte(((Count ? Count->Value.I : 0) + 1) & 255));
		return;
	}
	// beams: an effect actor from the start of the shot, aimed at where it hit (ShockBeamFire.SpawnBeamEffect)
	FString BeamClass;
	if (Native.Contains(TEXT("InstaRifle"))) BeamClass = TEXT("XWeapons.SuperShockBeamEffect");
	else if (Native.Contains(TEXT("PulseRifle"))) BeamClass = TEXT("XWeapons.ShockBeamEffect");
	else if (Native.Contains(TEXT("RailRifle")) && !Native.Contains(TEXT("Marksman"))) BeamClass = TEXT("XWeapons.NewLightningBolt");
	if (BeamClass.IsEmpty())
	{
		return;
	}
	FUE2SvActor* Beam = Server.CreateActor(BeamClass, TEXT("Effect"));
	if (!Beam)
	{
		return;
	}
	const FVector Start = Weapon->NetShotStart;
	// (a bolt turns like what it hits, SniperFire.DoTrace)
	const bool bBolt = BeamClass == TEXT("XWeapons.NewLightningBolt");
	const FRotator Dir = (bBolt ? Weapon->NetShotNormal : Weapon->NetShotEnd - Start).Rotation();
	Beam->Location = UU(Start);
	Beam->Rotation = FIntVector(RotUU(Dir.Pitch), RotUU(Dir.Yaw), RotUU(Dir.Roll));
	Beam->UpdateInterval = 0.f;
	Beam->bUseLineOfSight = true;
	Beam->NetPriority = 3.f;
	Beam->Set(TEXT("mSpawnVecA"), UE2Codec::Vec(End));
	if (!bBolt && !Weapon->NetShotNormal.IsZero())
	{
		Beam->Set(TEXT("HitNormal"), UE2Codec::Vec(FVector3f(Weapon->NetShotNormal)));
	}
	Beam->Set(TEXT("Instigator"), UE2Codec::Actor(Pawn.Id));
	TempActors.Add(Beam->Id, FPlatformTime::Seconds());
}

TArray<TPair<FString, FName>> FUE2ServerWorld::DefaultVehicleWeapons(const FString& VehicleClass, const TCHAR* Array, const TCHAR* ClassMember)
{
	TArray<TPair<FString, FName>> Out;
	FUSClass* Class = Server.FindClass(VehicleClass);
	FUSObject* Def = Class ? Class->GetDefaultObject() : nullptr;
	FUSProperty* Prop = Def ? Def->FindProperty(FName(Array)) : nullptr;
	if (!Prop || !Def->Data || Prop->Type != EUSType::Array || !Prop->Inner || !Prop->Inner->Struct)
	{
		return Out;
	}
	FUSProperty* ClassProp = Prop->Inner->Struct->FindPropertyByName(FName(ClassMember));
	FUSProperty* BoneProp = Prop->Inner->Struct->FindPropertyByName(TEXT("WeaponBone"));
	const FUSScriptArray* Arr = reinterpret_cast<const FUSScriptArray*>(Def->Data + Prop->Offset);
	for (int32 i = 0; ClassProp && Arr->Data && i < Arr->Num && i < 8; ++i)
	{
		const uint8* Elem = Arr->Data + i * Prop->Inner->ElementSize;
		const FUSObject* WC = *reinterpret_cast<FUSObject* const*>(Elem + ClassProp->Offset);
		const FName Bone = BoneProp ? *reinterpret_cast<const FName*>(Elem + BoneProp->Offset) : NAME_None;
		if (WC)
		{
			Out.Emplace(WC->GetPathName(), Bone);
		}
	}
	return Out;
}

void FUE2ServerWorld::RefreshVehicles()
{
	DriverVehicles.Reset();
	for (TActorIterator<AArenaONS_Vehicle> It(World.Get()); It; ++It)
	{
		AArenaONS_Vehicle* V = *It;
		if (!IsValid(V))
		{
			continue;
		}
		// our vehicles as their stock counterparts (the same roles in ONS)
		static const TCHAR* Classes[] = { TEXT("Onslaught.ONSHoverBike"), TEXT("Onslaught.ONSRV"), TEXT("Onslaught.ONSHoverTank"), TEXT("Onslaught.ONSAttackCraft"),
			TEXT("Onslaught.ONSPRV") };
		const int32 Type = int32(V->GetVehicleType());
		const FString Class = Type >= 0 && Type < int32(UE_ARRAY_COUNT(Classes)) ? Classes[Type] : TEXT("Onslaught.ONSRV");
		bool bNew = false;
		FUE2SvActor* A = ActorFor(V, Class, TEXT("Vehicle"), &bNew);
		if (!A)
		{
			continue;
		}
		const FRotator Rot = V->GetActorRotation();
		// the stock vehicle's origin is its mesh's origin: our actor sits at the collision box centre, the mesh at
		// MeshOffset from it (ArenaArtVehicles). Without this the clients' Karma chassis floats above the ground (wheels
		// without contact: "Daredevil" stunt messages while standing still)
		const ArenaArtVehicles::FVehicleArt* Art = ArenaArtVehicles::Find(V->GetVehicleType());
		const FVector Loc = V->GetActorLocation() + (Art ? Rot.RotateVector(Art->MeshOffset) : FVector::ZeroVector);
		A->Location = UU(Loc);
		A->Rotation = FIntVector(RotUU(Rot.Pitch), RotUU(Rot.Yaw), RotUU(Rot.Roll));
		A->bUseLineOfSight = true;
		A->NetPriority = 3.f;
		A->UpdateInterval = 1.f / 20.f;
		const FRemotePlayer* Owner = FindPlayerByController(V->GetController());
		A->OwnerConn = Owner ? Owner->ConnId : 0;
		A->Set(TEXT("Role"), UE2Codec::Byte(2));
		A->SetOwnerValue(TEXT("Role"), UE2Codec::Byte(3));
		if (Owner)
		{
			A->Set(TEXT("Owner"), UE2Codec::Actor(Owner->PCActor), FUE2SvProp::OwnerOnly);
			A->Set(TEXT("Controller"), UE2Codec::Actor(Owner->PCActor), FUE2SvProp::OwnerOnly);
		}
		// the KRigidBody state struct of its kind: position, rotation, velocity (x10, unpacked with 0.1 by KUpdateState)
		static const TCHAR* StateNames[] = { TEXT("CarState"), TEXT("HoverState"), TEXT("TreadState"), TEXT("CopState") };
		for (const TCHAR* StateName : StateNames)
		{
			if (A->Class->FindPropertyByName(StateName))
			{
				const FQuat Q = Rot.Quaternion();
				FUE2NetValue Quat;
				Quat.Kind = FUE2NetValue::EKind::Struct;
				Quat.Members.Emplace(TEXT("X"), UE2Codec::Float(float(Q.X)));
				Quat.Members.Emplace(TEXT("Y"), UE2Codec::Float(float(Q.Y)));
				Quat.Members.Emplace(TEXT("Z"), UE2Codec::Float(float(Q.Z)));
				Quat.Members.Emplace(TEXT("W"), UE2Codec::Float(float(Q.W)));
				FUE2NetValue State;
				State.Kind = FUE2NetValue::EKind::Struct;
				State.Members.Emplace(TEXT("ChassisPosition"), UE2Codec::Vec(A->Location));
				State.Members.Emplace(TEXT("ChassisQuaternion"), MoveTemp(Quat));
				State.Members.Emplace(TEXT("ChassisLinVel"), UE2Codec::Vec(UU(V->GetVelocity()) * 10.f));
				// the driver's controls as range bytes (FloatToRangeByte: -1..1 -> 0..255, 128 neutral) and view
				const FRemotePlayer* Drv = FindPlayerByController(V->GetController());
				const float Throttle = Drv ? FMath::Clamp(Drv->DriveForward / 5000.f, -1.f, 1.f) : 0.f;
				const float Steer = Drv ? FMath::Clamp(Drv->DriveStrafe / 5000.f, -1.f, 1.f) : 0.f;
				const float Rise = Drv ? FMath::Clamp(Drv->DriveUp / 5000.f, -1.f, 1.f) : 0.f;
				auto RangeByte = [](float X) { return UE2Codec::Byte(uint8(FMath::Clamp(FMath::RoundToInt((X + 1.f) * 127.5f), 0, 255))); };
				const FRotator ViewRot = V->GetController() ? V->GetController()->GetControlRotation() : Rot;
				State.Members.Emplace(TEXT("ServerViewPitch"), UE2Codec::Int(RotUU(ViewRot.Pitch)));
				State.Members.Emplace(TEXT("ServerViewYaw"), UE2Codec::Int(RotUU(ViewRot.Yaw)));
				if (FCString::Strcmp(StateName, TEXT("CarState")) == 0)
				{
					State.Members.Emplace(TEXT("ServerGas"), RangeByte(Throttle));
					State.Members.Emplace(TEXT("ServerBrake"), RangeByte(FMath::Abs(Throttle) < 0.01f ? 1.f : 0.f));
					State.Members.Emplace(TEXT("ServerHandbrake"), RangeByte(0.f));
					State.Members.Emplace(TEXT("ServerSteering"), RangeByte(Steer));
					State.Members.Emplace(TEXT("ServerGear"), UE2Codec::Byte(Throttle < -0.01f ? 0 : 1));
				}
				else
				{
					State.Members.Emplace(TEXT("ServerThrust"), RangeByte(Throttle));
					State.Members.Emplace(TEXT("ServerStrafe"), RangeByte(Steer));
					State.Members.Emplace(TEXT("ServerTurn"), RangeByte(Steer));
					State.Members.Emplace(TEXT("ServerRise"), RangeByte(Rise));
				}
				A->Set(StateName, State, FUE2SvProp::All, true);
				break;
			}
		}
		AArenaCharacter* Driver = V->GetDriverCharacter();
		if (Driver)
		{
			DriverVehicles.Add(Driver, A->Id);
		}
		A->Set(TEXT("Team"), UE2Codec::Byte(V->GetTeam() == 0 || V->GetTeam() == 1 ? V->GetTeam() : 255));
		A->Set(TEXT("bDriving"), UE2Codec::Bool(Driver != nullptr));
		A->Set(TEXT("Driver"), UE2Codec::Actor(Driver ? PawnActorOf(Driver) : 0));
		A->Set(TEXT("Health"), UE2Codec::Int(FMath::Max(0, FMath::RoundToInt(V->GetHealth()))));
		A->Set(TEXT("HealthMax"), UE2Codec::Float(V->GetMaxHealth()));
		A->Set(TEXT("bTeamLocked"), UE2Codec::Bool(V->IsLocked()));
		if (V->IsDestroyedVehicle())
		{
			A->Set(TEXT("bVehicleDestroyed"), UE2Codec::Bool(true));
			A->Set(TEXT("bDestroyAppearance"), UE2Codec::Bool(true));
			A->Set(TEXT("ExplosionCount"), UE2Codec::Byte(1));
		}
		// its guns (ONSWeapon actors on their bones), as the vehicle's DriverWeapons spawn them
		TArray<int32>& Guns = VehicleGuns.FindOrAdd(A->Id);
		if (bNew || Guns.Num() == 0)
		{
			for (const TPair<FString, FName>& W : DefaultVehicleWeapons(Class, TEXT("DriverWeapons"), TEXT("WeaponClass")))
			{
				if (FUE2SvActor* G = Server.CreateActor(W.Key, TEXT("VehicleWeapon")))
				{
					G->Set(TEXT("AttachmentBone"), UE2Codec::Name(W.Value), FUE2SvProp::All);
					Guns.Add(G->Id);
				}
			}
		}
		for (const int32 GunId : Guns)
		{
			if (FUE2SvActor* G = Server.FindActor(GunId))
			{
				G->SeenFrame = Server.Frame;
				G->Location = A->Location;
				G->RelevancyParent = A->Id;
				G->OwnerConn = A->OwnerConn;
				G->UpdateInterval = 0.1f;
				G->Set(TEXT("Base"), UE2Codec::Actor(A->Id));
				G->Set(TEXT("Owner"), UE2Codec::Actor(A->Id));
				G->Set(TEXT("Instigator"), UE2Codec::Actor(A->Id));
				G->Set(TEXT("Team"), UE2Codec::Byte(V->GetTeam() == 0 || V->GetTeam() == 1 ? V->GetTeam() : 255));
				// ONSWeapon.CurrentHitLocation (to everyone but the driver, who aims itself): the turret turns to it
				if (Driver)
				{
					const FQuat Aim = V->GetActorQuat() * V->GetTurretAim(false).Quaternion();
					const FVector Hit = V->GetTurretPivot(false) + Aim.GetForwardVector() * 5000.f;
					G->Set(TEXT("CurrentHitLocation"), UE2Codec::Vec(UU(Hit)), FUE2SvProp::NotOwner);
				}
			}
		}
		// a gunner seat (the Caravan's): the vehicle's PassengerWeapons pawn
		if (AArenaONS_VehicleSeat* Seat = V->GetSeatPawn())
		{
			const TArray<TPair<FString, FName>> Pawns = DefaultVehicleWeapons(Class, TEXT("PassengerWeapons"), TEXT("WeaponPawnClass"));
			FUE2SvActor* SA = Pawns.Num() ? ActorFor(Seat, Pawns[0].Key, TEXT("Vehicle")) : nullptr;
			if (SA)
			{
				SA->Location = A->Location;
				SA->RelevancyParent = A->Id;
				SA->UpdateInterval = 0.1f;
				const FRemotePlayer* Gunner = FindPlayerByController(Seat->GetController());
				SA->OwnerConn = Gunner ? Gunner->ConnId : 0;
				SA->Set(TEXT("Role"), UE2Codec::Byte(2));
				SA->SetOwnerValue(TEXT("Role"), UE2Codec::Byte(3));
				if (Gunner)
				{
					SA->Set(TEXT("Owner"), UE2Codec::Actor(Gunner->PCActor), FUE2SvProp::OwnerOnly);
					SA->Set(TEXT("Controller"), UE2Codec::Actor(Gunner->PCActor), FUE2SvProp::OwnerOnly);
				}
				SA->Set(TEXT("VehicleBase"), UE2Codec::Actor(A->Id));
				// ONSWeaponPawn.BeginPlay / AttachToVehicle: the seat's own gun (GunClass), on the vehicle's WeaponBone;
				// its CurrentHitLocation turns the passenger turret on the other clients
				TArray<int32>& SeatGuns = VehicleGuns.FindOrAdd(SA->Id);
				if (SeatGuns.Num() == 0)
				{
					FUSClass* SeatClass = Server.FindClass(Pawns[0].Key);
					FUSObject* SeatDef = SeatClass ? SeatClass->GetDefaultObject() : nullptr;
					FUSProperty* GunProp = SeatDef ? SeatDef->FindProperty(TEXT("GunClass")) : nullptr;
					const FUSObject* GunClass = GunProp && SeatDef->Data && (GunProp->Type == EUSType::Class || GunProp->Type == EUSType::Object)
						? *reinterpret_cast<FUSObject* const*>(SeatDef->Data + GunProp->Offset) : nullptr;
					if (FUE2SvActor* G = GunClass ? Server.CreateActor(GunClass->GetPathName(), TEXT("VehicleWeapon")) : nullptr)
					{
						G->Set(TEXT("AttachmentBone"), UE2Codec::Name(Pawns[0].Value), FUE2SvProp::All);
						SeatGuns.Add(G->Id);
					}
				}
				for (const int32 GunId : SeatGuns)
				{
					if (FUE2SvActor* G = Server.FindActor(GunId))
					{
						G->SeenFrame = Server.Frame;
						G->Location = A->Location;
						G->RelevancyParent = A->Id;
						G->OwnerConn = SA->OwnerConn;
						G->UpdateInterval = 0.1f;
						G->Set(TEXT("Base"), UE2Codec::Actor(A->Id));
						G->Set(TEXT("Owner"), UE2Codec::Actor(SA->Id));
						G->Set(TEXT("Instigator"), UE2Codec::Actor(SA->Id));
						G->Set(TEXT("Team"), UE2Codec::Byte(V->GetTeam() == 0 || V->GetTeam() == 1 ? V->GetTeam() : 255));
						if (Seat->GetRider())
						{
							const FQuat Aim = V->GetActorQuat() * V->GetTurretAim(true).Quaternion();
							G->Set(TEXT("CurrentHitLocation"), UE2Codec::Vec(UU(V->GetTurretPivot(true) + Aim.GetForwardVector() * 5000.f)), FUE2SvProp::NotOwner);
						}
						SA->Set(TEXT("Gun"), UE2Codec::Actor(GunId));
					}
				}
				AArenaCharacter* Rider = Seat->GetRider();
				SA->Set(TEXT("Driver"), UE2Codec::Actor(Rider ? PawnActorOf(Rider) : 0));
				SA->Set(TEXT("bDriving"), UE2Codec::Bool(Rider != nullptr));
				if (Rider)
				{
					DriverVehicles.Add(Rider, SA->Id);
				}
			}
		}
	}
	for (auto It = VehicleGuns.CreateIterator(); It; ++It)
	{
		if (!Server.FindActor(It.Key()) || Server.FindActor(It.Key())->SeenFrame != Server.Frame)
		{
			for (const int32 GunId : It.Value())
			{
				Server.DestroyActor(GunId);
			}
			It.RemoveCurrent();
		}
	}
}

// =================================================================================================
// Sounds (PlayerController.ClientHearSound: what the server's PlaySound / PlayOwnedSound sends)
// =================================================================================================

bool FUE2ServerWorld::GetFireSound(const FString& WeaponClass, int32 Mode, FUE2ObjectRef& OutSound, float& OutVolume, float& OutRadius)
{
	const FString Key = FString::Printf(TEXT("%s:%d"), *WeaponClass, Mode);
	if (const FFireSound* Hit = FireSounds.Find(Key))
	{
		OutSound = Hit->Sound;
		OutVolume = Hit->Volume;
		OutRadius = Hit->Radius;
		return Hit->Sound.IsStatic();
	}
	FFireSound F;
	// the weapon's fire mode class (Weapon.FireModeClass[Mode]) and its FireSound / TransientSound* defaults
	FUSClass* Weapon = Server.FindClass(WeaponClass);
	FUSObject* WeaponDef = Weapon ? Weapon->GetDefaultObject() : nullptr;
	FUSProperty* ModeProp = WeaponDef ? WeaponDef->FindProperty(TEXT("FireModeClass")) : nullptr;
	if (ModeProp && WeaponDef->Data && Mode >= 0 && Mode < ModeProp->ArrayDim)
	{
		FUSObject* FireClassObj = *reinterpret_cast<FUSObject**>(WeaponDef->Data + ModeProp->Offset + Mode * ModeProp->ElementSize);
		FUSClass* FireClass = FireClassObj ? Server.FindClass(FireClassObj->GetPathName()) : nullptr;
		FUSObject* FireDef = FireClass ? FireClass->GetDefaultObject() : nullptr;
		FUSPropRef SoundRef, VolumeRef, RadiusRef;
		if (FireDef && SoundRef.Resolve(FireClass, TEXT("FireSound")))
		{
			if (const FUSObject* Snd = SoundRef.Get<FUSObject*>(FireDef))
			{
				F.Sound = Server.FindStatic(Snd->GetPathName());
			}
			F.Volume = VolumeRef.Resolve(FireClass, TEXT("TransientSoundVolume")) ? VolumeRef.Get<float>(FireDef) : 1.f;
			F.Radius = RadiusRef.Resolve(FireClass, TEXT("TransientSoundRadius")) ? RadiusRef.Get<float>(FireDef) : 300.f;
		}
	}
	FireSounds.Add(Key, F);
	OutSound = F.Sound;
	OutVolume = F.Volume;
	OutRadius = F.Radius;
	return F.Sound.IsStatic();
}

void FUE2ServerWorld::PlayFireSound(const FUE2SvActor& Pawn, const FString& WeaponClass, int32 Mode)
{
	FUE2ObjectRef Sound;
	float Volume = 1.f, Radius = 300.f;
	if (WeaponClass.IsEmpty() || !GetFireSound(WeaponClass, Mode, Sound, Volume, Radius))
	{
		return;
	}
	// PlayOwnedSound: everyone in hearing range but the owner (whose own client plays it)
	HearSound(Sound, Pawn.Location, Volume, Radius, Pawn.OwnerConn, Pawn.Id * 16 + int32(ArenaSounds::ESlot::Interact) * 2, false);
}

void FUE2ServerWorld::HearSound(const FUE2ObjectRef& Sound, const FVector3f& Location, float Volume, float Radius, int32 ExcludeConn, int32 Id, bool bAttenuate)
{
	if (!Sound.IsStatic())
	{
		return;
	}
	const FVector3f Params(FMath::Clamp(Volume, 0.f, 4.f) * 1000.f, FMath::Max(Radius, 1.f), 1000.f);
	for (const TPair<int32, FRemotePlayer>& P : Players)
	{
		if (P.Key == ExcludeConn)
		{
			continue;
		}
		FVector3f View;
		if (GetViewLocation(P.Key, View) && FVector3f::DistSquared(View, Location) > FMath::Square(FMath::Max(4000.f, Radius * 10.f)))
		{
			continue;
		}
		// (an actor that he doesn't know of has only a place)
		const FUE2ServerConnection* const Conn = Server.FindConnection(P.Key);
		const bool bKnown = Conn && Conn->ChannelOfActor(Id / 16) != 0;
		CallPC(P.Key, TEXT("ClientHearSound"), { bKnown ? UE2Codec::Actor(Id / 16) : UE2Codec::None(), UE2Codec::Int(Id), UE2Codec::Static(Sound), UE2Codec::Vec(Location),
			UE2Codec::Vec(Params), UE2Codec::Bool(bAttenuate) }, true);
		++SoundsSent;
	}
}

FUE2ObjectRef FUE2ServerWorld::DefaultObject(const FString& ClassPath, const TCHAR* Property, int32 Element)
{
	FUSClass* Class = Server.FindClass(ClassPath);
	FUSObject* Def = Class ? Class->GetDefaultObject() : nullptr;
	FUSProperty* Prop = Def ? Def->FindProperty(FName(Property)) : nullptr;
	if (!Prop || !Def->Data || Element < 0 || Element >= Prop->ArrayDim || (Prop->Type != EUSType::Object && Prop->Type != EUSType::Class))
	{
		return FUE2ObjectRef();
	}
	const FUSObject* O = *reinterpret_cast<FUSObject* const*>(Def->Data + Prop->Offset + Element * Prop->ElementSize);
	return O ? Server.FindStatic(O->GetPathName()) : FUE2ObjectRef();
}

TArray<FUE2ObjectRef> FUE2ServerWorld::DefaultObjectArray(const FString& ClassPath, const TCHAR* Property)
{
	TArray<FUE2ObjectRef> Out;
	FUSClass* Class = Server.FindClass(ClassPath);
	FUSObject* Def = Class ? Class->GetDefaultObject() : nullptr;
	FUSProperty* Prop = Def ? Def->FindProperty(FName(Property)) : nullptr;
	if (!Prop || !Def->Data || Prop->Type != EUSType::Array || !Prop->Inner)
	{
		return Out;
	}
	const FUSScriptArray* Arr = reinterpret_cast<const FUSScriptArray*>(Def->Data + Prop->Offset);
	for (int32 i = 0; Arr->Data && i < Arr->Num && i < 64; ++i)
	{
		const FUSObject* O = *reinterpret_cast<FUSObject* const*>(Arr->Data + i * Prop->Inner->ElementSize);
		Out.Add(O ? Server.FindStatic(O->GetPathName()) : FUE2ObjectRef());
	}
	return Out;
}

FName FUE2ServerWorld::DefaultName(const FString& ClassPath, const TCHAR* Property, int32 Element)
{
	FUSClass* Class = Server.FindClass(ClassPath);
	FUSObject* Def = Class ? Class->GetDefaultObject() : nullptr;
	FUSProperty* Prop = Def ? Def->FindProperty(FName(Property)) : nullptr;
	if (!Prop || !Def->Data || Prop->Type != EUSType::Name || Element < 0 || Element >= Prop->ArrayDim)
	{
		return NAME_None;
	}
	return *reinterpret_cast<const FName*>(Def->Data + Prop->Offset + Element * Prop->ElementSize);
}

FString FUE2ServerWorld::SoundGroupOf(const AArenaCharacter* Ch)
{
	// SpeciesType.Setup: the species' MaleSoundGroup / FemaleSoundGroup by the character record's Sex (the .upl's
	// Species=, e.g. xGame.SPECIES_Merc -> XGame.xMercFemaleSoundGroup; robots xBotSoundGroup, Skaarj, Juggernauts ...)
	const AArenaPlayerState* PS = Ch ? Ch->GetPlayerState<AArenaPlayerState>() : nullptr;
	const FString Character = PS && !PS->CharacterName.IsEmpty() ? PS->CharacterName : FString(TEXT("Jakob"));
	if (const FString* Known = SoundGroups.Find(Character))
	{
		return *Known;
	}
	FString Group = TEXT("XGame.xMercMaleSoundGroup"); // xPawn.SoundGroupClass default
	if (const ArenaSP::FPlayerRecord* Rec = ArenaSP::FindPlayer(Character))
	{
		const bool bFemale = Rec->Sex.Equals(TEXT("Female"), ESearchCase::IgnoreCase);
		const FString Species = Rec->Species.IsEmpty() ? FString(TEXT("XGame.SPECIES_Human")) : Rec->Species;
		FUSClass* Class = Server.FindClass(Species);
		FUSObject* Def = Class ? Class->GetDefaultObject() : nullptr;
		FUSProperty* Prop = Def ? Def->FindProperty(FName(bFemale ? TEXT("FemaleSoundGroup") : TEXT("MaleSoundGroup"))) : nullptr;
		if (Prop && Def->Data && Prop->Type == EUSType::Str)
		{
			const FString Value = *reinterpret_cast<const FString*>(Def->Data + Prop->Offset);
			if (!Value.IsEmpty() && Server.FindClass(Value))
			{
				Group = Value;
			}
		}
		else if (bFemale)
		{
			Group = TEXT("XGame.xMercFemaleSoundGroup");
		}
		UE_LOG(LogUE2Net, Log, TEXT("UE2Server: %s (%s, %s) sounds %s"), *Character, *Species, *Rec->Sex, *Group);
	}
	SoundGroups.Add(Character, Group);
	return Group;
}

void FUE2ServerWorld::PlayPawnSound(const FUE2SvActor& Pawn, const AArenaCharacter* Ch, const TCHAR* Array, int32 Index, float Volume, float Radius, int32 ExcludeConn)
{
	// xPawn.SoundGroupClass (an xPawnSoundGroup subclass): Sounds[ESoundType], DeathSounds[], PainSounds[]
	static TMap<FString, TArray<FUE2ObjectRef>> Cache;
	const FString Group = SoundGroupOf(Ch);
	const FString Key = Group + TEXT(".") + Array;
	TArray<FUE2ObjectRef>* Sounds = Cache.Find(Key);
	if (!Sounds)
	{
		Sounds = &Cache.Add(Key, DefaultObjectArray(Group, Array));
		if (Sounds->Num() == 0)
		{
			*Sounds = DefaultObjectArray(TEXT("XGame.xPawnSoundGroup"), Array);
		}
	}
	if (Sounds->Num() == 0)
	{
		return;
	}
	const int32 I = Index >= 0 ? Index : FMath::RandRange(0, Sounds->Num() - 1);
	if (Sounds->IsValidIndex(I))
	{
		// (one's own cries at jumping and landing are PlayOwnedSound, which isn't attenuated: that is for those who watch him through his eyes)
		HearSound((*Sounds)[I], Pawn.Location, Volume, Radius, ExcludeConn, Pawn.Id * 16 + 5, ExcludeConn == 0);
	}
}

void FUE2ServerWorld::PawnEventSounds(FUE2SvActor& A, AArenaCharacter* Ch)
{
	FPawnState& St = PawnStates.FindOrAdd(A.Id);
	const uint8 Physics = PhysicsOf(Ch);
	const double Now = FPlatformTime::Seconds();
	if (St.Health >= 0.f && Ch->Health < St.Health - 1.f && !Ch->IsDead() && Now - St.LastPain > 0.5)
	{
		// xPawn.PlayHit: a pain sound (the stock server plays it for everyone)
		St.LastPain = Now;
		PlayPawnSound(A, Ch, TEXT("PainSounds"), -1, 1.f, 200.f, 0);
	}
	if (St.Physics == 2 && Physics == 1 && St.FallSpeed < -400.f)
	{
		// xPawn.Landed: EST_Land (0), to everyone but the owner
		PlayPawnSound(A, Ch, TEXT("Sounds"), 0, FMath::Clamp(-St.FallSpeed / 1000.f, 0.2f, 1.f), 300.f, A.OwnerConn);
	}
	else if (St.Physics == 1 && Physics == 2 && Ch->GetVelocity().Z / S > 200.f)
	{
		// xPawn.DoJump: EST_Jump (3)
		PlayPawnSound(A, Ch, TEXT("Sounds"), 3, 0.5f, 300.f, A.OwnerConn);
	}
	St.Health = Ch->Health;
	St.Physics = Physics;
	St.FallSpeed = float(Ch->GetVelocity().Z / S);
}

void FUE2ServerWorld::RefreshWeaponEffects(FUE2SvActor& Pawn, int32 AttachmentId, AArenaWeapon* Weapon, int32 Team)
{
	const double WorldNow = World.IsValid() ? World->GetTimeSeconds() : 0.0;
	const FString Native = Weapon ? Weapon->GetClass()->GetName() : FString();
	// link gun beam: an actor of its own while the beam fires (LinkFire spawns it, owned by the pawn)
	const bool bBeam = Weapon && Native.Contains(TEXT("ArcLinker")) && WorldNow - Weapon->NetBeamTime < 0.25;
	const AWeap_ArcLinker* Linker = Cast<AWeap_ArcLinker>(Weapon);
	const int32 Links = Linker ? Linker->GetLinks() : 0;
	const APawn* const LinkedTo = Linker && bBeam ? Linker->GetLinkedPawn() : nullptr;
	int32* BeamId = BeamActors.Find(Pawn.Id);
	FUE2SvActor* Beam = BeamId ? Server.FindActor(*BeamId) : nullptr;
	if (bBeam)
	{
		if (!Beam)
		{
			Beam = Server.CreateActor(TEXT("XWeapons.LinkBeamEffect"), TEXT("Effect"));
			if (Beam)
			{
				BeamActors.Add(Pawn.Id, Beam->Id);
			}
		}
		if (Beam)
		{
			Beam->SeenFrame = Server.Frame;
			Beam->Location = UU(Weapon->NetShotStart);
			Beam->OwnerConn = Pawn.OwnerConn;
			Beam->RelevancyParent = Pawn.Id;
			Beam->UpdateInterval = 0.05f;
			Beam->NetPriority = 3.f;
			Beam->Set(TEXT("Instigator"), UE2Codec::Actor(Pawn.Id));
			Beam->Set(TEXT("Owner"), UE2Codec::Actor(Pawn.Id));
			Beam->Set(TEXT("StartEffect"), UE2Codec::Vec(UU(Weapon->NetShotStart)), FUE2SvProp::NotOwner, true);
			Beam->Set(TEXT("EndEffect"), UE2Codec::Vec(UU(Weapon->NetShotEnd)), FUE2SvProp::NotOwner, true);
			Beam->Set(TEXT("bHitSomething"), UE2Codec::Bool(!Weapon->NetShotNormal.IsZero()));
			// LinkFire.ModeTick: Links (beam size and children), LinkColor 0 / team + 1 while linked to a team mate, LinkedPawn
			Beam->Set(TEXT("Links"), UE2Codec::Byte(uint8(FMath::Clamp(Links, 0, 255))));
			Beam->Set(TEXT("LinkColor"), UE2Codec::Byte(Linker && Linker->IsBeamOfTeam() ? uint8(FMath::Clamp(Team, 0, 1) + 1) : 0));
			Beam->Set(TEXT("LinkedPawn"), LinkedTo ? UE2Codec::Actor(PawnActorOf(LinkedTo)) : UE2Codec::None());
			Beam->Set(TEXT("bLockedOn"), UE2Codec::Bool(Linker && Linker->IsBeamLockedOn()));
		}
	}
	else if (Beam)
	{
		Server.DestroyActor(Beam->Id);
		BeamActors.Remove(Pawn.Id);
	}
	if (Linker && AttachmentId)
	{
		if (FUE2SvActor* Att = Server.FindActor(AttachmentId))
		{
			// LinkGun: LinkAttachment.Links; SetLinkColor LC_Red / LC_Blue while linking a team mate, LC_Gold when linked, LC_Green
			const uint8 Color = bBeam && Linker->IsBeamOfTeam() ? uint8(Team == 1 ? 2 : 1) : (Links > 0 ? 3 : 0);
			Att->Set(TEXT("Links"), UE2Codec::Int(Links));
			Att->Set(TEXT("LinkColor"), UE2Codec::Byte(Color), FUE2SvProp::NotOwner);
		}
	}
	// shield gun: the attachment's ShieldEffect3rd (team colour), shown while the shield is up (alt fire)
	const bool bShieldGun = Weapon && Native.Contains(TEXT("Gauntlet")) && AttachmentId;
	int32* ShieldId = ShieldActors.Find(Pawn.Id);
	FUE2SvActor* Shield = ShieldId ? Server.FindActor(*ShieldId) : nullptr;
	if (bShieldGun)
	{
		if (!Shield)
		{
			Shield = Server.CreateActor(Team == 0 ? TEXT("XWeapons.ShieldEffect3rdRED") : (Team == 1 ? TEXT("XWeapons.ShieldEffect3rdBLUE") : TEXT("XWeapons.ShieldEffect3rd")),
				TEXT("Effect"));
			if (Shield)
			{
				ShieldActors.Add(Pawn.Id, Shield->Id);
			}
		}
		if (Shield)
		{
			Shield->SeenFrame = Server.Frame;
			Shield->Location = Pawn.Location;
			Shield->RelevancyParent = Pawn.Id;
			Shield->UpdateInterval = 0.05f;
			Shield->Set(TEXT("Owner"), UE2Codec::Actor(Pawn.Id));
			Shield->Set(TEXT("Instigator"), UE2Codec::Actor(Pawn.Id));
			Shield->Set(TEXT("Base"), UE2Codec::Actor(Pawn.Id));
			Shield->Set(TEXT("bHidden"), UE2Codec::Bool(!Weapon->IsFiring(1)));
			if (const AWeap_Gauntlet* Gun = Cast<AWeap_Gauntlet>(Weapon))
			{
				Shield->Set(TEXT("HitCount"), UE2Codec::Int(Gun->GetShieldHits()));
			}
			if (FUE2SvActor* Att = Server.FindActor(AttachmentId))
			{
				Att->Set(TEXT("ShieldEffect3rd"), UE2Codec::Actor(Shield->Id));
			}
		}
	}
	else if (Shield)
	{
		Server.DestroyActor(Shield->Id);
		ShieldActors.Remove(Pawn.Id);
	}
}

// =================================================================================================
// Players
// =================================================================================================

FUE2ServerWorld::FRemotePlayer* FUE2ServerWorld::FindPlayerByController(const AController* C)
{
	for (TPair<int32, FRemotePlayer>& P : Players)
	{
		if (P.Value.Controller.Get() == C)
		{
			return &P.Value;
		}
	}
	return nullptr;
}

void FUE2ServerWorld::PlayerJoined(FUE2ServerConnection& Conn)
{
	FRemotePlayer& P = Players.Add(Conn.GetId());
	P.ConnId = Conn.GetId();
	P.bSpectator = Conn.bSpectatorOnly;
	SpawnRemotePlayer(P, Conn);
}

int32 FUE2ServerWorld::PickTeam(const AArenaPlayerState& Player, const AArenaGameState& GS, const FString& Wish)
{
	if (const int32 Team = FCString::Atoi(*Wish); !Wish.IsEmpty() && (Team == 0 || Team == 1))
	{
		return Team;
	}
	int32 Count[2] = { 0, 0 };
	for (const APlayerState* const Other : GS.PlayerArray)
	{
		const AArenaPlayerState* const Its = Cast<AArenaPlayerState>(Other);
		if (Its && Its != &Player && (Its->Team == 0 || Its->Team == 1))
		{
			++Count[Its->Team];
		}
	}
	return Count[1] < Count[0] ? 1 : 0;
}

void FUE2ServerWorld::BecomeSpectator(FRemotePlayer& P, FUE2ServerConnection& Conn)
{
	UWorld* const W = World.Get();
	AUE2RemoteController* const C = P.Controller.Get();
	AArenaPlayerState* const PS = C ? C->GetPlayerState<AArenaPlayerState>() : nullptr;
	AArenaGameMode* const GM = W ? W->GetAuthGameMode<AArenaGameMode>() : nullptr;
	const AArenaGameState* const GS = GM ? GM->GetArenaGameState() : nullptr;
	const FString Messages = TEXT("Engine.GameMessage");
	// GameInfo.BecomeSpectator
	if (!PS || !GS || GS->Phase != EArenaMatchPhase::Playing || P.bSpectator || !Server.HasRoom(Conn, true))
	{
		ArenaMessages::Send(W, *Messages, 12, nullptr, nullptr, ArenaMessages::FValue(), ArenaMessages::FTo::One(C));
		return;
	}
	// PlayerController.BecomeSpectator: the pawn dies, and be it the vehicle that he drives
	if (AArenaONS_Vehicle* const Driven = Cast<AArenaONS_Vehicle>(C->GetPawn()))
	{
		Driven->Explode(C, FString());
	}
	else if (AArenaONS_Vehicle* const Ridden = ArenaONS::GetControlledVehicle(C))
	{
		Ridden->LeaveSeat(ArenaONS::GetControlledSeat(C), true);
	}
	if (AArenaCharacter* const Ch = Cast<AArenaCharacter>(C->GetPawn()); Ch && !Ch->IsDead())
	{
		P.SpectatorLocation = Ch->GetActorLocation();
		Ch->Suicide(TEXT("Engine.DamageType"));
	}
	if (UArenaGameRules* const Rules = GM->GetRules())
	{
		Rules->OnPlayerLeft(C);
	}
	GM->CancelRespawn(C);
	P.bSpectator = Conn.bSpectatorOnly = C->bRemoteSpectator = true;
	P.bWatching = false;
	PS->SetIsSpectator(true);
	PS->SetIsOnlyASpectator(true);
	GM->SetPlayerTeam(C, -1);
	PS->SetScore(0.f);
	PS->Deaths = PS->Kills = PS->Captures = PS->ObjectiveScore = 0;
	// (ServerSpectate: from where he was)
	P.ViewTargetActor = 0;
	UpdatePossession(P);
	ArenaMessages::Send(W, *Messages, 14, PS);
	CallPC(P.ConnId, TEXT("ClientBecameSpectator"), {});
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: %s became a spectator"), *PS->GetPlayerName());
}

void FUE2ServerWorld::BecomeActivePlayer(FRemotePlayer& P, FUE2ServerConnection& Conn)
{
	UWorld* const W = World.Get();
	AUE2RemoteController* const C = P.Controller.Get();
	AArenaPlayerState* const PS = C ? C->GetPlayerState<AArenaPlayerState>() : nullptr;
	AArenaGameMode* const GM = W ? W->GetAuthGameMode<AArenaGameMode>() : nullptr;
	const AArenaGameState* const GS = GM ? GM->GetArenaGameState() : nullptr;
	const FString Messages = TEXT("Engine.GameMessage");
	// GameInfo.AllowBecomeActivePlayer: not into a game whose players have only so many lives
	const bool bLives = ModeId.Equals(TEXT("LMS"), ESearchCase::IgnoreCase) || FCString::Atoi(*ArenaMessages::GetGameValue(W, TEXT("MaxLives"))) > 0;
	if (!PS || !GS || GS->Phase != EArenaMatchPhase::Playing || !P.bSpectator || bLives || !Server.HasRoom(Conn, false))
	{
		ArenaMessages::Send(W, *Messages, 13, nullptr, nullptr, ArenaMessages::FValue(), ArenaMessages::FTo::One(C));
		return;
	}
	// (PlayerController.SwitchCount)
	if (const float Now = W->GetTimeSeconds(); Now - P.SwitchTime < 60.f)
	{
		if (P.NumSwitches > 10)
		{
			return;
		}
		++P.NumSwitches;
	}
	else
	{
		P.NumSwitches = 0;
		P.SwitchTime = Now;
	}
	HandleViewChange(P, false);
	P.bSpectator = Conn.bSpectatorOnly = C->bRemoteSpectator = false;
	P.bWatching = false;
	PS->SetIsSpectator(false);
	PS->SetIsOnlyASpectator(false);
	PS->Reset();
	PS->KeptAdrenaline = 0.f;
	ArenaMessages::Send(W, *Messages, 1, PS);
	if (GS->IsTeamGame())
	{
		GM->SetPlayerTeam(C, PickTeam(*PS, *GS, UGameplayStatics::ParseOption(Conn.LoginOptions, TEXT("Team"))));
		ArenaMessages::Send(W, *Messages, 3, PS, nullptr, ArenaMessages::FValue::Team(PS->Team)); // (TeamGame.ChangeTeam)
	}
	if (UArenaGameRules* const Rules = GM->GetRules())
	{
		Rules->OnPlayerJoined(C);
	}
	// (they come in with Fire, ServerRestartPlayer, as on UT2004's servers: its RestartPlayer(PlayerController(Owner)) is for nobody)
	P.State = P.LastSentState = TEXT("PlayerWaiting");
	CallPC(P.ConnId, TEXT("ClientGotoState"), { UE2Codec::Name(P.State), UE2Codec::Name(NAME_None) });
	CallPC(P.ConnId, TEXT("ClientBecameActivePlayer"), {});
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: %s became a player%s"), *PS->GetPlayerName(), GS->IsTeamGame() ? *FString::Printf(TEXT(", team %d"), PS->Team) : TEXT(""));
}

void FUE2ServerWorld::SpawnRemotePlayer(FRemotePlayer& P, FUE2ServerConnection& Conn)
{
	UWorld* W = World.Get();
	AArenaGameMode* GM = W ? W->GetAuthGameMode<AArenaGameMode>() : nullptr;
	AArenaGameState* GS = GM ? GM->GetArenaGameState() : nullptr;
	if (!GM || !GS)
	{
		return;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AUE2RemoteController* C = W->SpawnActor<AUE2RemoteController>(AUE2RemoteController::StaticClass(), FTransform::Identity, Params);
	if (!C)
	{
		Conn.Close(TEXT("cannot create the player"));
		return;
	}
	C->ConnId = P.ConnId;
	C->bRemoteSpectator = P.bSpectator;
	C->InitPlayerState();
	P.Controller = C;
	AArenaPlayerState* PS = C->GetPlayerState<AArenaPlayerState>();
	const FString Url = Conn.LoginOptions;
	auto Option = [&Url](const TCHAR* Key) { return UGameplayStatics::ParseOption(Url, Key); };
	if (PS)
	{
		PS->SetIsABot(false); // (the engine takes every controller but its own APlayerController for a bot's)
		if (GM->GameSession)
		{
			PS->SetPlayerId(GM->GameSession->GetNextPlayerID());
		}
		// unique names, like GameInfo.ChangeName
		FString Name = Conn.PlayerName;
		for (int32 Try = 2; Try < 100; ++Try)
		{
			bool bTaken = false;
			for (APlayerState* Other : GS->PlayerArray)
			{
				bTaken |= Other && Other != PS && Other->GetPlayerName().Equals(Name, ESearchCase::IgnoreCase);
			}
			if (!bTaken)
			{
				break;
			}
			Name = FString::Printf(TEXT("%s%d"), *Conn.PlayerName, Try);
		}
		PS->SetPlayerName(Name);
		// the connection goes by the name the game gave the player (the admin list, logs)
		Conn.PlayerName = Name;
		PS->CharacterName = Option(TEXT("Character"));
		PS->VoiceName = Option(TEXT("Voice")).Left(64);
		if (P.bSpectator)
		{
			PS->SetIsSpectator(true);
			PS->SetIsOnlyASpectator(true);
		}
	}
	if (GS->IsTeamGame() && !P.bSpectator && PS)
	{
		GM->SetPlayerTeam(C, PickTeam(*PS, *GS, Option(TEXT("Team"))));
	}
	// the game info and the players first: the controller, its weapons and HUD refer to them (Weapon.PutDown reads the GRI)
	RefreshGame(GM, GS);
	RefreshPlayerStates(GS);
	for (int32 Id : { LevelInfoActor, GRIActor, TeamActors[0], TeamActors[1] })
	{
		if (FUE2SvActor* A = Server.FindActor(Id))
		{
			Conn.ReplicateActor(*A, Server.GetTime(), false);
		}
	}
	for (APlayerState* Other : GS->PlayerArray)
	{
		if (FUE2SvActor* A = Server.FindActor(PRIActorOf(Other)))
		{
			Conn.ReplicateActor(*A, Server.GetTime(), false);
		}
	}
	// the PlayerController this client controls (owner only)
	if (FUE2SvActor* PC = Server.CreateActor(TEXT("XGame.xPlayer"), TEXT("PC")))
	{
		P.PCActor = PC->Id;
		PC->OwnerConn = P.ConnId;
		PC->bOnlyRelevantToOwner = true;
		PC->Native = C;
		NativeActors.Add(C, PC->Id);
	}
	P.State = P.bSpectator ? FName(TEXT("Spectating")) : FName(TEXT("PlayerWaiting"));
	// a first view point: a player start
	if (AActor* Start = GM->ChoosePlayerStart(C))
	{
		P.SpectatorLocation = Start->GetActorLocation();
	}
	// what the stock server tells a new player first
	RefreshPlayerStates(GS);
	RefreshControllers();
	CallPC(P.ConnId, TEXT("ClientSetHUD"), { UE2Codec::Static(Server.FindStatic(GameValue(ModeId, TEXT("HUDType"), TEXT("XInterface.HudCDeathMatch")))),
		UE2Codec::Static(Server.FindStatic(GameValue(ModeId, TEXT("ScoreBoardType"), TEXT("XInterface.ScoreBoardDeathMatch")))) });
	if (!P.bSpectator && GS->Phase != EArenaMatchPhase::Ended)
	{
		GM->RestartPlayer(C);
	}
	if (UArenaGameRules* Rules = GM->GetRules())
	{
		Rules->OnPlayerJoined(C);
	}
	// "<name> entered the game." (GameMessage switch 1) to everyone
	ArenaMessages::Send(W, TEXT("Engine.GameMessage"), 1, PS);
	for (FConstPlayerControllerIterator It = W->GetPlayerControllerIterator(); It; ++It)
	{
		if (AArenaPlayerController* LocalPC = Cast<AArenaPlayerController>(It->Get()))
		{
			LocalPC->AddConsoleLine(FString::Printf(TEXT("%s entered the game."), PS ? *PS->GetPlayerName() : TEXT("A player")), FColor::White);
		}
	}
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: %s is in the match (%s%s)"), PS ? *PS->GetPlayerName() : TEXT("?"), P.bSpectator ? TEXT("spectator") : TEXT("player"),
		PS && GS->IsTeamGame() ? *FString::Printf(TEXT(", team %d"), PS->Team) : TEXT(""));
}

void FUE2ServerWorld::PlayerLeft(FUE2ServerConnection& Conn)
{
	FRemotePlayer P;
	if (!Players.RemoveAndCopyValue(Conn.GetId(), P))
	{
		return;
	}
	AUE2RemoteController* C = P.Controller.Get();
	const APlayerState* PS = C ? C->PlayerState : nullptr;
	ArenaMessages::Send(World.Get(), TEXT("Engine.GameMessage"), 4, PS);
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: %s left (moves %d, steps %d, adjustments %d, corrections %d, confirmations %d, pushes %d, client positions taken %d, average error %.1f UU, max %.1f UU, fire %d, restarts %d)"),
		*Conn.PlayerName, P.Moves, P.Steps, P.Adjustments, P.Corrections, P.Confirmations, P.Pushes, P.Trusted, P.Moves ? P.ErrorSum / P.Moves : 0.0, P.MaxError, P.FireCommands, P.Restarts);
	if (C)
	{
		if (AArenaGameMode* GM = C->GetWorld() ? C->GetWorld()->GetAuthGameMode<AArenaGameMode>() : nullptr)
		{
			if (UArenaGameRules* Rules = GM->GetRules())
			{
				Rules->OnPlayerLeft(C);
			}
			GM->RemovePawn(C);
			GM->Logout(C);
		}
		NativeActors.Remove(C);
		C->Destroy();
	}
	Server.DestroyActor(P.PCActor);
}

void FUE2ServerWorld::UpdatePossession(FRemotePlayer& P)
{
	AUE2RemoteController* C = P.Controller.Get();
	if (!C)
	{
		return;
	}
	AArenaCharacter* Ch = Cast<AArenaCharacter>(C->GetPawn());
	const bool bAlive = Ch && !Ch->IsDead();
	APawn* Vehicle = (!Ch && C->GetPawn() && (Cast<AArenaONS_Vehicle>(C->GetPawn()) || Cast<AArenaONS_VehicleSeat>(C->GetPawn()))) ? C->GetPawn() : nullptr;
	const AArenaGameState* GS = C->GetWorld() ? C->GetWorld()->GetGameState<AArenaGameState>() : nullptr;
	// (Vehicle.LandMovementState, ONSWeaponPawn's)
	const FName SeatState = Cast<AArenaONS_VehicleSeat>(Vehicle) ? TEXT("PlayerTurreting") : TEXT("PlayerDriving");
	const EArenaMatchPhase Phase = GS ? GS->Phase : EArenaMatchPhase::Playing;
	const bool bOver = Phase == EArenaMatchPhase::Ended || (Phase == EArenaMatchPhase::RoundOver && P.bEndShown);
	if (P.bEndShown && !bOver)
	{
		// the next round (the ResetLevel of the games with rounds): they wait for their new pawns
		P.bEndShown = P.bWatching = false;
		P.ViewTargetActor = 0;
		CallPC(P.ConnId, TEXT("ClientReset"), {});
	}
	// driving: the client's controller drives the vehicle pawn (Vehicle.KDriverEnter / KDriverLeave)
	if (Vehicle != P.DrivenPawn.Get())
	{
		const int32 PCActor = P.PCActor;
		if (APawn* Old = P.DrivenPawn.Get())
		{
			Server.CallClient(P.ConnId, PawnActorOf(Old), TEXT("ClientKDriverLeave"), { UE2Codec::Actor(PCActor) });
		}
		P.DrivenPawn = Vehicle;
		if (Vehicle)
		{
			const int32 VehicleActor = PawnActorOf(Vehicle);
			if (FUE2SvActor* VA = Server.FindActor(VehicleActor))
			{
				if (FUE2ServerConnection* Conn = Server.FindConnection(P.ConnId))
				{
					Conn->ReplicateActor(*VA, Server.GetTime(), true);
				}
			}
			P.AcknowledgedPawn = 0;
			P.bVehicleFire[0] = P.bVehicleFire[1] = false;
			CallPC(P.ConnId, TEXT("ClientRestart"), { UE2Codec::Actor(VehicleActor) });
			Server.CallClient(P.ConnId, VehicleActor, TEXT("ClientKDriverEnter"), { UE2Codec::Actor(PCActor) });
			P.State = SeatState;
			P.LastSentState = P.State;
		}
		P.RestartedPawn.Reset();
	}
	if (Vehicle && !bOver)
	{
		P.State = SeatState;
		return;
	}
	if (bOver)
	{
		// (a match that ends with a round, Assault's, leaves everyone in the state that the round's end has put them in)
		P.State = Phase == EArenaMatchPhase::Ended && P.LastSentState != TEXT("RoundEnded") ? FName(TEXT("GameEnded")) : FName(TEXT("RoundEnded"));
	}
	else if (bAlive)
	{
		P.State = (Ch->GetCharacterMovement() && Ch->GetCharacterMovement()->IsSwimming()) ? FName(TEXT("PlayerSwimming")) : FName(TEXT("PlayerWalking"));
	}
	else if (P.bSpectator || P.bWatching)
	{
		P.State = TEXT("Spectating");
	}
	else if (P.RestartedPawn.IsValid() || P.State == TEXT("PlayerWalking") || P.State == TEXT("PlayerSwimming"))
	{
		P.State = TEXT("Dead");
	}
	if (bAlive && P.RestartedPawn.Get() != Ch)
	{
		// a new pawn: the client possesses it (ClientRestart), after the pawn's channel is open there
		P.RestartedPawn = Ch;
		P.AcknowledgedPawn = 0;
		P.CurrentTimeStamp = 0.f;
		P.bWatching = false;
		P.ViewTargetActor = 0;
		P.WeaponsSet.Reset();
		++P.Restarts;
		const int32 PawnActor = PawnActorOf(Ch);
		FUE2ServerConnection* Conn = Server.FindConnection(P.ConnId);
		if (FUE2SvActor* PA = Server.FindActor(PawnActor))
		{
			if (Conn)
			{
				Conn->ReplicateActor(*PA, Server.GetTime(), true);
			}
		}
		CallPC(P.ConnId, TEXT("ClientRestart"), { UE2Codec::Actor(PawnActor) });
		// GameInfo.RestartPlayer: the view faces where the pawn spawned
		CallPC(P.ConnId, TEXT("ClientSetRotation"), { UE2Codec::Rot(FIntVector(0, RotUU(Ch->GetActorRotation().Yaw), 0)) });
		P.LastSentState = P.State;
	}
	else if (!bAlive && P.RestartedPawn.IsValid())
	{
		P.RestartedPawn.Reset();
		if (Ch)
		{
			P.SpectatorLocation = Ch->GetActorLocation();
		}
	}
	if (P.State != P.LastSentState && (!bAlive || bOver))
	{
		if (bOver)
		{
			CallPC(P.ConnId, P.State == TEXT("GameEnded") ? TEXT("ClientGameEnded") : TEXT("ClientRoundEnded"), {}); // (with or without a pawn)
		}
		else
		{
			// the client's controller state (UE2 also tells it through ClientAdjustPosition's newState)
			CallPC(P.ConnId, TEXT("ClientGotoState"), { UE2Codec::Name(P.State), UE2Codec::Name(NAME_None) });
		}
		P.LastSentState = P.State;
	}
	// weapons given: ClientWeaponSet once each (the client brings the first / a better one up)
	if (bAlive)
	{
		for (AArenaWeapon* Wp : Ch->GetWeapons())
		{
			const int32* WId = Wp ? NativeActors.Find(Wp) : nullptr;
			if (WId && !P.WeaponsSet.Contains(*WId))
			{
				P.WeaponsSet.Add(*WId);
				Server.CallClient(P.ConnId, *WId, TEXT("ClientWeaponSet"), { UE2Codec::Bool(Wp == Ch->GetCurrentWeapon()) });
			}
			// ShieldGun.DoReflectEffect
			if (const AWeap_Gauntlet* Gun = WId ? Cast<AWeap_Gauntlet>(Wp) : nullptr; Gun && Gun->GetShieldHits() != P.ShieldHits)
			{
				if (Gun->GetShieldHits() > P.ShieldHits)
				{
					Server.CallClient(P.ConnId, *WId, TEXT("ClientTakeHit"), { UE2Codec::Int(Gun->GetLastDrain()) });
				}
				P.ShieldHits = Gun->GetShieldHits();
			}
		}
	}
}

void FUE2ServerWorld::CallPC(int32 ConnId, FName Function, const TArray<FUE2NetValue>& Params, bool bForceUnreliable)
{
	if (const FRemotePlayer* const P = Players.Find(ConnId))
	{
		CallActor(ConnId, P->PCActor, Function, Params, bForceUnreliable);
	}
}

void FUE2ServerWorld::CallActor(int32 ConnId, int32 ActorId, FName Function, const TArray<FUE2NetValue>& Params, bool bForceUnreliable)
{
	FUE2ServerConnection* Conn = Server.FindConnection(ConnId);
	if (!Conn)
	{
		return;
	}
	// actors the call names go out first (a reference to an actor without a channel there arrives as None)
	for (const FUE2NetValue& V : Params)
	{
		if (V.Kind == FUE2NetValue::EKind::Object && V.Obj.Channel != 0 && !V.Obj.IsStatic() && !Conn->ChannelOfActor(V.Obj.Channel))
		{
			if (FUE2SvActor* A = Server.FindActor(V.Obj.Channel))
			{
				if (!A->bOnlyRelevantToOwner || A->OwnerConn == ConnId)
				{
					Conn->ReplicateActor(*A, Server.GetTime(), A->OwnerConn == ConnId);
				}
			}
		}
	}
	Server.CallClient(ConnId, ActorId, Function, Params, bForceUnreliable);
}

void FUE2ServerWorld::Call(const AController& Player, FName Function, const TArray<ArenaMessages::FValue>& Values)
{
	using EKind = ArenaMessages::FValue::EKind;
	const FRemotePlayer* const P = FindPlayerByController(&Player);
	if (!P)
	{
		return;
	}
	TArray<FUE2NetValue> Params;
	for (const ArenaMessages::FValue& Value : Values)
	{
		FUE2NetValue& Param = Params.AddDefaulted_GetRef();
		switch (Value.Kind)
		{
		// (what is zero isn't sent)
		case EKind::Bool: Param = UE2Codec::Bool(Value.Number != 0.0); break;
		case EKind::Byte: Param = Value.Number != 0.0 ? UE2Codec::Byte(int32(Value.Number)) : Param; break;
		case EKind::Int: Param = Value.Number != 0.0 ? UE2Codec::Int(int32(Value.Number)) : Param; break;
		case EKind::Float: Param = Value.Number != 0.0 ? UE2Codec::Float(float(Value.Number)) : Param; break;
		case EKind::Name: Param = Value.String != TEXT("None") ? UE2Codec::Name(FName(*Value.String)) : Param; break;
		case EKind::Text: Param = UE2Codec::Str(Value.String); break;
		case EKind::Team: Param = UE2Codec::Actor(TeamActor(int32(Value.Number))); break;
		case EKind::Asset:
		{
			const FUE2ObjectRef Shared = FindShared(Value.String);
			if (!Shared.IsStatic() && Params.Num() == 1)
			{
				return; // a message that they don't have
			}
			Param = UE2Codec::Static(Shared);
			break;
		}
		case EKind::Actor:
		{
			const int32* const Id = NativeActors.Find(const_cast<AActor*>(Value.Its.Get()));
			Param = UE2Codec::Actor(Id ? *Id : 0);
			break;
		}
		default: break;
		}
	}
	CallPC(P->ConnId, Function, Params);
}

FUE2ObjectRef FUE2ServerWorld::FindShared(const FString& Path)
{
	FUE2ObjectRef Found = Server.FindStatic(Path);
	if (!Found.IsStatic())
	{
		for (FUSClass* Class = FUSRuntime::Get().FindClass(Path); Class && Class->EnsureLoaded() && Class->GetSuperClass() && !Found.IsStatic();)
		{
			Class = Class->GetSuperClass();
			Found = Server.FindStatic(Class->GetPathName());
		}
	}
	return Found;
}

// =================================================================================================
// Client calls
// =================================================================================================

void FUE2ServerWorld::ClientFunction(FUE2ServerConnection& Conn, int32 ActorId, FUSFunction* Function, const TArray<TPair<FName, FUE2NetValue>>& Params)
{
	FRemotePlayer* P = Players.Find(Conn.GetId());
	if (!P || !Function)
	{
		return;
	}
	AUE2RemoteController* C = P->Controller.Get();
	AArenaCharacter* Ch = C ? Cast<AArenaCharacter>(C->GetPawn()) : nullptr;
	AArenaGameMode* GM = C && C->GetWorld() ? C->GetWorld()->GetAuthGameMode<AArenaGameMode>() : nullptr;
	const FString Name = Function->Name.ToString();
	auto Arg = [&Params](int32 i) -> const FUE2NetValue& { static const FUE2NetValue Empty; return Params.IsValidIndex(i) ? Params[i].Value : Empty; };
	auto ArgF = [&Arg](int32 i) { const FUE2NetValue& V = Arg(i); return V.Kind == FUE2NetValue::EKind::Float ? V.F : float(V.I); };
	auto ArgV = [&Arg](int32 i) { return FVector(Arg(i).V); };
	// the look of who sits in a vehicle: pitch and yaw / 2, packed in 15 bits each
	auto LookThere = [P, C](int32 View)
	{
		int32 ViewPitch = View / 32768;
		const int32 ViewYaw = 2 * (View - 32768 * ViewPitch);
		ViewPitch *= 2;
		P->View = FRotator(RotDeg(ViewPitch) > 180.0 ? RotDeg(ViewPitch) - 360.0 : RotDeg(ViewPitch), RotDeg(ViewYaw), 0.0);
		if (C)
		{
			C->SetControlRotation(P->View);
		}
	};
	if (Server.bTrace && !Name.Contains(TEXT("ServerMove")))
	{
		UE_LOG(LogUE2Net, Log, TEXT("UE2ServerTrace: [%d] client call %s"), Conn.GetId(), *Name);
	}

	if (Name == TEXT("ServerMove"))
	{
		ServerMove(*P, ArgF(0), ArgV(1), ArgV(2), Arg(3).I != 0, Arg(4).I != 0, Arg(5).I != 0, Arg(6).I != 0, uint8(Arg(7).I), Arg(9).I,
			uint8(Arg(10).I), Arg(11).I);
	}
	else if (Name == TEXT("ShortServerMove"))
	{
		ServerMove(*P, ArgF(0), FVector::ZeroVector, ArgV(1), Arg(2).I != 0, Arg(3).I != 0, Arg(4).I != 0, false, 0, Arg(6).I, 0, 0);
	}
	else if (Name == TEXT("DualServerMove"))
	{
		const int32 Compress = Arg(2).I;
		ServerMove(*P, ArgF(0), ArgV(1), FVector::ZeroVector, (Compress & 1) != 0, (Compress & 2) != 0, (Compress & 4) != 0, (Compress & 8) != 0, uint8(Arg(3).I),
			Arg(4).I, 0, 0);
		FVector ClientLoc = ArgV(7);
		if (ClientLoc.IsZero())
		{
			ClientLoc = FVector(0.1f, 0.f, 0.f);
		}
		ServerMove(*P, ArgF(5), ArgV(6), ClientLoc, (Compress & 16) != 0, (Compress & 32) != 0, (Compress & 64) != 0, (Compress & 128) != 0, uint8(Arg(8).I),
			Arg(10).I, uint8(Arg(11).I), Arg(12).I);
	}
	else if (Name == TEXT("ServerAcknowledgePossession"))
	{
		P->AcknowledgedPawn = Arg(0).Obj.Channel;
	}
	else if (Name == TEXT("AskForPawn"))
	{
		const int32 PawnActor = Ch && !Ch->IsDead() ? PawnActorOf(Ch) : 0;
		if (PawnActor)
		{
			CallPC(P->ConnId, TEXT("GivePawn"), { UE2Codec::Actor(PawnActor) });
		}
		else
		{
			CallPC(P->ConnId, TEXT("ClientGotoState"), { UE2Codec::Name(P->State), UE2Codec::Name(NAME_None) });
		}
	}
	else if (Name == TEXT("ServerReStartPlayer") || Name == TEXT("ServerRestartPlayer"))
	{
		if (GM && C && !P->bSpectator && (!Ch || Ch->IsDead()))
		{
			GM->RequestRespawn(C);
		}
	}
	else if (Name == TEXT("ServerStartFire") || Name == TEXT("ServerStopFire"))
	{
		const FUE2SvActor* WA = Server.FindActor(ActorId);
		AArenaWeapon* Wp = WA ? Cast<AArenaWeapon>(WA->Native.Get()) : nullptr;
		const uint8 Mode = uint8(FMath::Clamp(Arg(0).I, 0, 1));
		if (Ch && !Ch->IsDead() && Wp && Wp->GetArenaOwner() == Ch)
		{
			if (Name == TEXT("ServerStartFire"))
			{
				if (Ch->GetCurrentWeapon() != Wp)
				{
					Ch->SwitchToWeapon(Wp);
				}
				Ch->StartFire(Mode);
				++P->FireCommands;
			}
			else
			{
				Ch->StopFire(Mode);
			}
		}
	}
	else if (Name == TEXT("ServerChangedWeapon"))
	{
		const FUE2SvActor* WA = Server.FindActor(Arg(1).Obj.Channel);
		AArenaWeapon* Wp = WA ? Cast<AArenaWeapon>(WA->Native.Get()) : nullptr;
		if (Ch && Wp && Wp->GetArenaOwner() == Ch && Ch->GetCurrentWeapon() != Wp)
		{
			Ch->SwitchToWeapon(Wp);
		}
	}
	else if (Name == TEXT("ServerUse"))
	{
		if (Ch && !Ch->IsDead())
		{
			Ch->Use();
		}
		else if (P->DrivenPawn.IsValid())
		{
			P->bVehicleUse = true; // leave the vehicle
		}
	}
	else if (Name == TEXT("Suicide"))
	{
		if (Ch && !Ch->IsDead())
		{
			Ch->Suicide();
		}
	}
	else if (Name == TEXT("ServerChangeTeam"))
	{
		const int32 Team = Arg(0).I;
		AArenaPlayerState* PS = C ? C->GetPlayerState<AArenaPlayerState>() : nullptr;
		if (GM && PS && GM->IsTeamGame() && (Team == 0 || Team == 1) && PS->Team != Team)
		{
			GM->SetPlayerTeam(C, Team);
			ArenaMessages::Send(World.Get(), TEXT("Engine.GameMessage"), 3, PS, nullptr, ArenaMessages::FValue::Team(PS->Team));
			if (Ch && !Ch->IsDead())
			{
				Ch->Suicide();
			}
		}
	}
	else if (Name == TEXT("Typing"))
	{
		if (AArenaCharacter* Body = C ? Cast<AArenaCharacter>(C->GetPawn()) : nullptr)
		{
			Body->bIsTyping = Arg(0).I != 0;
		}
	}
	else if (Name == TEXT("ServerSay") || Name == TEXT("ServerTeamSay"))
	{
		OnChat(C ? C->PlayerState : nullptr, Arg(0).S.Left(128), Name == TEXT("ServerTeamSay"));
	}
	else if (Name == TEXT("ServerDoCombo"))
	{
		const FString Combo = Server.GetMasterMap().GetObjectPath(Arg(0).Obj);
		EArenaCombo Which = EArenaCombo::None;
		if (Combo.Contains(TEXT("Speed"))) Which = EArenaCombo::Speed;
		else if (Combo.Contains(TEXT("Berserk"))) Which = EArenaCombo::Berserk;
		else if (Combo.Contains(TEXT("Defensive")) || Combo.Contains(TEXT("Booster"))) Which = EArenaCombo::Booster;
		else if (Combo.Contains(TEXT("Invis"))) Which = EArenaCombo::Invisible;
		if (Ch && !Ch->IsDead() && Which != EArenaCombo::None)
		{
			Ch->ActivateCombo(Which);
		}
	}
	else if (Name == TEXT("ServerThrowWeapon"))
	{
		if (C && ArenaCommands::ThrowWeapon(*C))
		{
			CallPC(P->ConnId, TEXT("ClientSwitchToBestWeapon"), {});
		}
	}
	else if (Name == TEXT("ServerDropFlag"))
	{
		if (C)
		{
			ArenaCommands::DropFlag(*C);
		}
	}
	else if (Name == TEXT("ServerPlayVehicleHorn"))
	{
		if (C)
		{
			ArenaCommands::PlayHorn(*C, Arg(0).I);
		}
	}
	else if (Name == TEXT("ServerPlayHorn"))
	{
		if (AArenaONS_Vehicle* const Vehicle = C ? Cast<AArenaONS_Vehicle>(C->GetPawn()) : nullptr)
		{
			ArenaCommands::SoundHorn(*Vehicle, Arg(0).I);
		}
	}
	else if (Name == TEXT("ServerTaunt"))
	{
		if (C)
		{
			ArenaCommands::Taunt(*C, Arg(0).N);
		}
	}
	else if (Name == TEXT("ServerSpeech"))
	{
		if (C)
		{
			ArenaCommands::Speak(*C, Arg(0).N, Arg(1).I, Arg(2).S);
		}
	}
	else if (Name == TEXT("BecomeSpectator"))
	{
		BecomeSpectator(*P, Conn);
	}
	else if (Name == TEXT("BecomeActivePlayer"))
	{
		BecomeActivePlayer(*P, Conn);
	}
	else if (Name == TEXT("SetStartCore") || Name == TEXT("TeleportTo"))
	{
		// ONSPlayerReplicationInfo
		UArenaRules_ONS* const Ons = Cast<UArenaRules_ONS>(RulesOf(World.Get()));
		AArenaONS_PowerNode* const Node = FindNode(Arg(0).Obj);
		if (Server.bTrace)
		{
			UE_LOG(LogUE2Net, Log, TEXT("UE2ServerTrace: %s: node %s (%s), of actor %d, their info %d"), *Name, Node ? *Node->UE2SourceName : TEXT("none"),
				*Server.GetMasterMap().GetObjectPath(Arg(0).Obj), ActorId, C ? PRIActorOf(C->PlayerState) : 0);
		}
		if (Ons && C && ActorId == PRIActorOf(C->PlayerState) && (Node || Arg(0).Obj.IsNone()))
		{
			if (Name == TEXT("SetStartCore"))
			{
				Ons->SetStartNode(C, Node, Arg(1).I != 0);
				UE_CLOG(Server.bTrace, LogUE2Net, Log, TEXT("UE2ServerTrace: they always begin at %s"), Ons->GetStartNode(C) ? *Ons->GetStartNode(C)->UE2SourceName : TEXT("any node"));
			}
			else if (Ons->Teleport(C, Node))
			{
				CallPC(P->ConnId, TEXT("ClientSetRotation"), { UE2Codec::Rot(FIntVector(0, RotUU(C->GetControlRotation().Yaw), 0)) });
			}
		}
	}
	else if (Name == TEXT("ServerSpectate"))
	{
		// (Fire after the last death)
		const AArenaPlayerState* const Its = C ? C->GetPlayerState<AArenaPlayerState>() : nullptr;
		const bool bPlaying = Ch && !Ch->IsDead();
		if (Its && Its->bEliminated && !bPlaying && !Server.bOver)
		{
			P->bWatching = true;
			HandleViewChange(*P, true);
		}
	}
	else if (Name == TEXT("ServerViewNextPlayer") || Name == TEXT("ServerViewSelf"))
	{
		HandleViewChange(*P, Name == TEXT("ServerViewNextPlayer"));
	}
	else if (Name == TEXT("ServerVerifyViewTarget"))
	{
		// (what they were to look at wasn't there yet)
		if (const int32 Seen = P->ViewTargetActor ? P->ViewTargetActor : PawnActorOf(C ? C->GetPawn() : nullptr))
		{
			CallPC(P->ConnId, TEXT("ClientSetViewTarget"), { UE2Codec::Actor(Seen) });
		}
	}
	else if (Name == TEXT("ServerSendPowerLinks"))
	{
		// ONSPlayerReplicationInfo: what is linked to what. The radar shows no node without a link.
		for (TActorIterator<AArenaONS_PowerNode> It(World.Get()); It; ++It)
		{
			const int32 From = NativeActors.FindRef(*It);
			for (const TObjectPtr<AArenaONS_PowerNode>& Other : It->GetLinks())
			{
				const int32 To = Other ? NativeActors.FindRef(Other.Get()) : 0;
				if (From && To && (From < To || !Other->GetLinks().Contains(*It)))
				{
					CallActor(Conn.GetId(), ActorId, TEXT("ClientReceivePowerLink"), { UE2Codec::Actor(From), UE2Codec::Actor(To) });
				}
			}
		}
	}
	else if (Name == TEXT("ServerUpdatePing"))
	{
		if (C && C->PlayerState)
		{
			C->PlayerState->SetCompressedPing(uint8(FMath::Clamp(Arg(0).I / 4, 0, 255)));
		}
	}
	else if (Name == TEXT("TurretServerMove") || Name == TEXT("DualTurretServerMove"))
	{
		// state PlayerTurreting, a gunner's: ([TimeStamp0, bDuck0, Roll0, View0,] TimeStamp, ClientLoc, bDuck, Roll, View). How he looks is all there is to it.
		const int32 First = Name == TEXT("DualTurretServerMove") ? 4 : 0;
		if (const float TimeStamp = ArgF(First); TimeStamp > P->CurrentTimeStamp)
		{
			P->CurrentTimeStamp = TimeStamp;
			LookThere(Arg(First + 4).I);
		}
	}
	else if (Name == TEXT("ServerDrive"))
	{
		// PlayerController.ServerDrive(InForward, InStrafe, aUp, InJump, View): the vehicle's controls (ProcessDrive / 5000)
		P->DriveForward = ArgF(0);
		P->DriveStrafe = ArgF(1);
		P->DriveUp = ArgF(2);
		P->bDriveJump = Arg(3).I != 0;
		LookThere(Arg(4).I);
		if (Server.bTrace && (++P->DriveCalls % 40) == 0)
		{
			const APawn* Driven = C ? C->GetPawn() : nullptr;
			UE_LOG(LogUE2Net, Log, TEXT("UE2ServerTrace: ServerDrive forward %.0f strafe %.0f up %.0f jump %d view %s; %s at %s speed %.0f"), P->DriveForward, P->DriveStrafe,
				P->DriveUp, P->bDriveJump ? 1 : 0, *P->View.ToCompactString(), Driven ? *Driven->GetName() : TEXT("-"),
				Driven ? *Driven->GetActorLocation().ToCompactString() : TEXT("-"), Driven ? Driven->GetVelocity().Size() : 0.0);
		}
	}
	else if (Name == TEXT("ServerChangeDriverPosition"))
	{
		// Vehicle.ServerChangeDriverPosition(F) (number keys while driving): 1 the driver's seat, 2.. the WeaponPawns
		AArenaONS_Vehicle* V = nullptr;
		int32 From = -1;
		APawn* Cur = C ? C->GetPawn() : nullptr;
		if (AArenaONS_Vehicle* AsVehicle = Cast<AArenaONS_Vehicle>(Cur))
		{
			V = AsVehicle;
			From = 0;
		}
		else if (AArenaONS_VehicleSeat* AsSeat = Cast<AArenaONS_VehicleSeat>(Cur))
		{
			V = AsSeat->GetVehicle();
			From = AsSeat->GetSeatIndex();
		}
		const int32 To = int32(Arg(0).I) - 1;
		if (V && From >= 0 && To >= 0 && To != From && To < V->GetNumSeats() && !V->GetSeatCharacter(To))
		{
			AArenaCharacter* Rider = V->LeaveSeat(From, true);
			const bool bIn = Rider && V->EnterSeat(Rider, To);
			UE_LOG(LogUE2Net, Log, TEXT("UE2Server: %s changes seat %d -> %d in %s: %s"), C->PlayerState ? *C->PlayerState->GetPlayerName() : TEXT("?"),
				From, To, *V->GetVehicleName(), bIn ? TEXT("done") : TEXT("refused"));
		}
	}
	else if (Name == TEXT("VehicleFire") || Name == TEXT("VehicleCeaseFire"))
	{
		P->bVehicleFire[Arg(0).I != 0 ? 1 : 0] = Name == TEXT("VehicleFire");
	}
	else if (Name == TEXT("ServerValidationResponse"))
	{
		if (FUE2MasterUplink* Uplink = Server.GetUplink())
		{
			Uplink->ClientValidationResponse(Conn.GetId(), Arg(0).S);
		}
	}
	else if (Name == TEXT("ChangeName"))
	{
		if (C && C->PlayerState && !Arg(0).S.IsEmpty())
		{
			C->PlayerState->SetPlayerName(Arg(0).S.Left(20));
		}
	}
}

void FUE2ServerWorld::HandleViewChange(FRemotePlayer& P, bool bNext)
{
	const AUE2RemoteController* const C = P.Controller.Get();
	const AArenaPlayerState* const Own = C ? C->GetPlayerState<AArenaPlayerState>() : nullptr;
	const AArenaGameState* const GS = World.IsValid() ? World->GetGameState<AArenaGameState>() : nullptr;
	if ((!P.bSpectator && !P.bWatching) || !Own || !GS || Server.bOver)
	{
		return;
	}
	if (!bNext)
	{
		// PlayerController.ServerViewSelf: on from where the one was whom they have watched
		if (const FUE2SvActor* const Seen = P.ViewTargetActor ? Server.FindActor(P.ViewTargetActor) : nullptr)
		{
			P.SpectatorLocation = Cm(FVector(Seen->Location));
			CallPC(P.ConnId, TEXT("ClientSetLocation"), { UE2Codec::Vec(Seen->Location), UE2Codec::Rot(FIntVector(RotUU(P.View.Pitch), RotUU(P.View.Yaw), 0)) });
		}
		P.ViewTargetActor = 0;
		CallPC(P.ConnId, TEXT("ClientSetViewTarget"), { UE2Codec::Actor(P.PCActor) });
		CallPC(P.ConnId, TEXT("ClientSetBehindView"), { UE2Codec::Bool(false) });
		return;
	}
	// CanSpectate: whoever plays; one who is out of lives sees only the living, and those of their own team
	const bool bTeams = HasTeams(*GS, ModeId);
	TArray<int32> Pawns;
	for (const APlayerState* const Base : GS->PlayerArray)
	{
		const AArenaPlayerState* const Other = Cast<AArenaPlayerState>(Base);
		const APawn* const Pawn = Other && Other != Own && !Other->IsOnlyASpectator() ? Other->GetPawn() : nullptr;
		const AArenaCharacter* const Ch = Cast<AArenaCharacter>(Pawn);
		if (Pawn && !(Ch && Ch->IsDead()) && (P.bSpectator || (!Other->bEliminated && (!bTeams || Other->Team == Own->Team))))
		{
			if (const int32 Id = PawnActorOf(Pawn))
			{
				Pawns.Add(Id);
			}
		}
	}
	if (Pawns.Num() == 0)
	{
		return;
	}
	P.ViewTargetActor = Pawns[(Pawns.IndexOfByKey(P.ViewTargetActor) + 1) % Pawns.Num()];
	if (const FUE2SvActor* const A = Server.FindActor(P.ViewTargetActor))
	{
		P.SpectatorLocation = Cm(FVector(A->Location));
	}
	CallPC(P.ConnId, TEXT("ClientSetViewTarget"), { UE2Codec::Actor(P.ViewTargetActor) });
	CallPC(P.ConnId, TEXT("ClientSetBehindView"), { UE2Codec::Bool(true) });
}

// =================================================================================================
// Movement (PlayerController.ServerMove / MoveAutonomous / SendClientAdjustment)
// =================================================================================================

void FUE2ServerWorld::ServerMove(FRemotePlayer& P, float TimeStamp, const FVector& InAccel, const FVector& ClientLoc, bool bRun, bool bDuck, bool bNewJumpStatus,
	bool bDoubleJump, uint8 DoubleClickMove, int32 View, uint8 OldTimeDelta, int32 OldAccel)
{
	if (P.CurrentTimeStamp >= TimeStamp)
	{
		return;
	}
	++P.Moves;
	AUE2RemoteController* C = P.Controller.Get();
	AArenaCharacter* Ch = C ? Cast<AArenaCharacter>(C->GetPawn()) : nullptr;
	const bool bAlive = Ch && !Ch->IsDead();
	FVector Accel = InAccel * 0.1f;
	const int32 PawnActor = bAlive ? PawnActorOf(Ch) : 0;
	const double Now = FPlatformTime::Seconds();
	if (bAlive && P.AcknowledgedPawn != PawnActor)
	{
		OldTimeDelta = 0;
		Accel = FVector::ZeroVector;
		if (Now - P.LastGivePawn > 0.5)
		{
			P.LastGivePawn = Now;
			CallPC(P.ConnId, TEXT("GivePawn"), { UE2Codec::Actor(PawnActor) });
		}
	}
	UCharacterMovementComponent* const Move = bAlive ? Ch->GetCharacterMovement() : nullptr;
	if (!Move || P.MovedPawn != PawnActor)
	{
		P.MovedPawn = PawnActor;
		P.PushedAt = 0.0;
		P.Lead.Reset();
		P.Apart = FVector::ZeroVector;
	}
	else if (!Move->Velocity.Equals(P.EndVelocity, 1.0) || !Move->PendingLaunchVelocity.Equals(P.EndLaunch, 1.0))
	{
		P.PushedAt = Now;
		P.FollowsSince = TimeStamp;
		++P.Pushes;
	}
	ON_SCOPE_EXIT
	{
		P.EndVelocity = Move ? Move->Velocity : FVector::ZeroVector;
		P.EndLaunch = Move ? Move->PendingLaunchVelocity : FVector::ZeroVector;
	};
	// a lost move the client resent in compressed form
	if (OldTimeDelta != 0 && bAlive)
	{
		float OldTimeStamp = TimeStamp - float(OldTimeDelta) / 500.f - 0.001f;
		if (P.CurrentTimeStamp < OldTimeStamp - 0.001f)
		{
			auto Axis = [](int32 V) { V &= 255; return V > 127 ? -(V - 128) : V; };
			const FVector OldA = FVector(Axis(int32(uint32(OldAccel) >> 23)), Axis(int32(uint32(OldAccel) >> 15)), Axis(int32(uint32(OldAccel) >> 7))) * 20.f;
			const bool OldRun = (OldAccel & 64) != 0;
			const bool OldDoubleJump = (OldAccel & 32) != 0;
			const bool OldJump = (OldAccel & 16) != 0;
			if (OldJump)
			{
				P.bJumpStatus = bNewJumpStatus;
			}
			static const uint8 DClick[8] = { 0, 1, 2, 3, 4, 0, 0, 0 };
			OldTimeStamp = FMath::Min(OldTimeStamp, P.CurrentTimeStamp + MaxResponseTime);
			MoveAutonomous(P, OldTimeStamp - P.CurrentTimeStamp, OldRun, bDuck, OldJump, OldDoubleJump, DClick[OldAccel & 7], OldA);
			P.CurrentTimeStamp = OldTimeStamp;
		}
	}
	// view: pitch and yaw / 2, packed in 15 bits each
	int32 ViewPitch = View / 32768;
	const int32 ViewYaw = 2 * (View - 32768 * ViewPitch);
	ViewPitch *= 2;
	P.View = FRotator(RotDeg(ViewPitch), RotDeg(ViewYaw), 0.0);
	if (P.View.Pitch > 180.0)
	{
		P.View.Pitch -= 360.0;
	}
	const bool bPressedJump = P.bJumpStatus != bNewJumpStatus;
	P.bJumpStatus = bNewJumpStatus;
	const float DeltaTime = FMath::Min(MaxResponseTime, TimeStamp - P.CurrentTimeStamp);
	P.CurrentTimeStamp = TimeStamp;
	if (C)
	{
		C->SetControlRotation(P.View);
	}
	if (!Move)
	{
		// spectating / dead: the controller is where the client says
		if ((P.bSpectator || P.bWatching) && !ClientLoc.IsZero())
		{
			P.SpectatorLocation = Cm(ClientLoc);
		}
		if (!ClientLoc.IsZero() && Now - P.LastUpdateTime > 0.3)
		{
			P.bPendingAdjustment = true;
			P.AdjustTimeStamp = TimeStamp;
			P.LastUpdateTime = Now;
		}
		return;
	}
	if (P.AcknowledgedPawn != PawnActor)
	{
		return;
	}
	Ch->SetActorRotation(FRotator(0.0, P.View.Yaw, 0.0));
	if (DeltaTime > 0.f)
	{
		MoveAutonomous(P, DeltaTime, bRun, bDuck, bPressedJump, bDoubleJump, DoubleClickMove, Accel);
	}
	if (ClientLoc.IsZero())
	{
		return; // first part of a DualServerMove
	}
	// the client's position against ours
	const bool bWalking = Move->IsMovingOnGround();
	const FVector Ours = FVector(UU(Ch->GetPlace()));
	const FVector Diff = Ours - ClientLoc;
	const float Error = float(Diff.Size());
	P.ErrorSum += Error;
	P.MaxError = FMath::Max(P.MaxError, Error);
	// (sent at the end of our tick: more moves may come before that)
	const auto Adjust = [&](const FVector& Place, const TCHAR* What)
	{
		P.bPendingAdjustment = true;
		P.AdjustTimeStamp = TimeStamp;
		P.AdjustPlace = Place;
		P.AdjustVelocity = FVector(UU(Move->Velocity));
		P.AdjustPhysics = PhysicsOf(Ch);
		P.LastUpdateTime = Now;
		UE_CLOG(Server.bTrace, LogUE2Net, Log, TEXT("UE2ServerTrace: [%d] move %d %s at %.1f %.1f %.1f, velocity %.1f %.1f %.1f"), P.ConnId, FMath::RoundToInt(TimeStamp * 1000.f), What,
			Place.X, Place.Y, Place.Z, P.AdjustVelocity.X, P.AdjustVelocity.Y, P.AdjustVelocity.Z);
	};
	if (P.PushedAt > 0.0)
	{
		// They don't know yet that something has pushed them. We tell them with UE2's own rule (PlayerController.ServerMove), until they go where our pawn does.
		constexpr double LetBe = 3.0; // (UU^2)
		constexpr float Follows = 0.15f;
		if (Diff.SizeSquared() > LetBe)
		{
			P.FollowsSince = TimeStamp;
			const FUE2ServerConnection* const Conn = Server.FindConnection(P.ConnId);
			if (Now - P.LastUpdateTime > 180.0 / FMath::Max(1, Conn ? Conn->NetSpeed : 1))
			{
				Adjust(Ours, TEXT("pushed"));
			}
		}
		if (TimeStamp - P.FollowsSince >= Follows || Now - P.PushedAt > 2.0)
		{
			P.PushedAt = 0.0;
			P.Lead.Reset();
			P.Apart = Diff;
		}
		return;
	}
	if (Error > TrustDistance)
	{
		++P.Corrections;
		P.Lead.Reset();
		P.Apart = Diff;
		Adjust(Ours, TEXT("corrected"));
		return;
	}
	// Do they go as fast as our pawn? Our places tell it: it gets ahead of theirs or falls behind.
	constexpr float Short = 0.1f, Long = 0.4f;
	P.Lead.Emplace(TimeStamp, (P.Lead.Num() ? P.Lead.Last().Value : FVector::ZeroVector) + Diff - P.Apart);
	P.Apart = Diff;
	const auto Since = [&P, TimeStamp](float Span) { return P.Lead.IndexOfByPredicate([=](const TPair<float, FVector>& Row) { return TimeStamp - Row.Key <= Span; }); };
	P.Lead.RemoveAt(0, Since(Long), EAllowShrinking::No);
	const TConstArrayView<TPair<float, FVector>> All = P.Lead;
	const bool bLong = TimeStamp - All[0].Key > 0.8f * Long;
	double Doubt = 0.0, DoubtNow = 0.0;
	const TOptional<FVector> Faster = bLong ? GetFaster(All, Doubt) : TOptional<FVector>(), FasterNow = GetFaster(All.RightChop(Since(Short)), DoubtNow);
	const FVector TooFast = FasterNow && FasterNow->GetAbsMax() > DoubtNow ? *FasterNow : Faster && Faster->GetAbsMax() > Doubt ? *Faster : FVector::ZeroVector;
	if (!TooFast.IsZero())
	{
		// (not on a lift: theirs starts and stops at another time than ours)
		const UPrimitiveComponent* const Floor = Cast<UPrimitiveComponent>(Ch->GetMovementBaseObject());
		if (!(Floor && Floor->Mobility == EComponentMobility::Movable))
		{
			Move->Velocity -= Cm(FVector(TooFast.X, TooFast.Y, bWalking ? 0.0 : TooFast.Z));
		}
		P.Lead.Reset();
	}
	// Close enough: their place counts (UE2 itself corrects anything above sqrt(3) UU), as well as we know it: ours may be right within the
	// rounding. Walking with only a small height difference (floors that our collision puts a little lower or higher): ours stays on its floor.
	constexpr double Rounding = 0.5;
	AUE2ServerPawn* const Its = Cast<AUE2ServerPawn>(Ch);
	const bool bFloorOnly = bWalking && FVector(Diff.X, Diff.Y, 0.0).Size() < 1.0 && FMath::Abs(Diff.Z) < 12.0;
	if (Diff.GetAbsMax() > Rounding && !bFloorOnly)
	{
		const FVector Theirs = Cm(ClientLoc + Diff.BoundToCube(Rounding)) - FVector(0.0, 0.0, Ch->GetRise());
		if (Its)
		{
			Its->GoTo(Theirs);
		}
		else
		{
			Ch->SetActorLocation(Theirs, false, nullptr, ETeleportType::None);
		}
		P.Apart = FVector(UU(Ch->GetPlace())) - ClientLoc;
		++P.Trusted;
	}
	// They may have landed a move earlier than ours. Then it never would: they walk 5 units above where one lands (AUE2BoxPawn), a bit more
	// or less on some floors, and up there we put it again after every move.
	constexpr int32 Sure = 3;
	const TOptional<double> Height = Its && !bWalking && Move->IsFalling() ? Its->GetHeight() : TOptional<double>();
	const bool bStanding = Height && *Height > 2.0 && *Height < 10.0;
	P.Standing = !bStanding ? 0 : P.Standing > 0 && FMath::Abs(*Height - P.StandingAt) < 1.0 ? P.Standing + 1 : 1;
	P.StandingAt = P.Standing == 1 ? *Height : P.StandingAt;
	if (P.Standing >= Sure)
	{
		Its->LandHere();
		P.Standing = 0;
	}
	// UE2 confirms the place at least every 0.3 s. From that the client learns its ping (without it, it goes by an estimate of its own,
	// negative on a fast connection: "999"), and it corrects itself if our velocity differs by 3 UU/s or more. So we confirm a move when
	// both have gone alike for a while.
	if (Now - P.LastUpdateTime > 0.3 && Faster && Faster->Size() < 2.0)
	{
		++P.Confirmations;
		Adjust(ClientLoc, TEXT("confirmed"));
	}
	else if (Server.bTrace)
	{
		const FVector Speed = FVector(UU(Move->Velocity));
		UE_LOG(LogUE2Net, Log, TEXT("UE2ServerTrace: [%d] move %d kept at %.1f %.1f %.1f, velocity %.1f %.1f %.1f %s"), P.ConnId, FMath::RoundToInt(TimeStamp * 1000.f),
			ClientLoc.X, ClientLoc.Y, ClientLoc.Z, Speed.X, Speed.Y, Speed.Z, bWalking ? TEXT("walking") : TEXT("falling"));
	}
}

void FUE2ServerWorld::MoveAutonomous(FRemotePlayer& P, float DeltaTime, bool bRun, bool bDuck, bool bPressedJump, bool bDoubleJump, uint8 DoubleClickMove, const FVector& AccelUU)
{
	AUE2RemoteController* C = P.Controller.Get();
	AArenaCharacter* Ch = C ? Cast<AArenaCharacter>(C->GetPawn()) : nullptr;
	UArenaCharacterMovement* Move = Ch ? Cast<UArenaCharacterMovement>(Ch->GetCharacterMovement()) : nullptr;
	if (!Move || Ch->IsDead() || DeltaTime <= 0.f)
	{
		return;
	}
	AArenaCharacter::FUE2StepInput In;
	In.bRun = bRun;
	In.bDuck = bDuck;
	In.bPressedJump = bPressedJump;
	In.bDoubleJump = bDoubleJump;
	In.DoubleClickMove = DoubleClickMove;
	const float MaxAccel = FMath::Max(1.f, Move->GetMaxAcceleration());
	const FVector Input = (AccelUU * S / MaxAccel).GetClampedToMaxSize(1.5f);
	Ch->StepInputOverride = &In;
	if (AUE2ServerPawn* const Its = Cast<AUE2ServerPawn>(Ch))
	{
		Its->Step(DeltaTime, Input);
	}
	else
	{
		Move->SimulateNetStep(DeltaTime, Input);
	}
	Ch->StepInputOverride = nullptr;
	++P.Steps;
}

void FUE2ServerWorld::SendAdjustments()
{
	for (TPair<int32, FRemotePlayer>& KV : Players)
	{
		if (KV.Value.bPendingAdjustment)
		{
			SendAdjustment(KV.Value);
			KV.Value.bPendingAdjustment = false;
		}
	}
}

void FUE2ServerWorld::SendAdjustment(FRemotePlayer& P)
{
	AUE2RemoteController* C = P.Controller.Get();
	AArenaCharacter* Ch = C ? Cast<AArenaCharacter>(C->GetPawn()) : nullptr;
	++P.Adjustments;
	if (!Ch || Ch->IsDead())
	{
		const FVector3f Loc = UU(P.SpectatorLocation);
		CallPC(P.ConnId, TEXT("ShortClientAdjustPosition"), { UE2Codec::Float(P.AdjustTimeStamp), UE2Codec::Name(P.State), UE2Codec::Byte(P.bSpectator || P.bWatching ? 4 : 0),
			UE2Codec::Float(Loc.X), UE2Codec::Float(Loc.Y), UE2Codec::Float(Loc.Z), UE2Codec::None() }, true);
		return;
	}
	const FVector3f Loc = FVector3f(P.AdjustPlace);
	const FVector3f Vel = FVector3f(P.AdjustVelocity);
	const uint8 Physics = P.AdjustPhysics;
	if (Vel.IsNearlyZero(0.01f))
	{
		CallPC(P.ConnId, TEXT("ShortClientAdjustPosition"), { UE2Codec::Float(P.AdjustTimeStamp), UE2Codec::Name(P.State), UE2Codec::Byte(Physics),
			UE2Codec::Float(Loc.X), UE2Codec::Float(Loc.Y), UE2Codec::Float(Loc.Z), UE2Codec::None() }, true);
	}
	else
	{
		CallPC(P.ConnId, TEXT("ClientAdjustPosition"), { UE2Codec::Float(P.AdjustTimeStamp), UE2Codec::Name(P.State), UE2Codec::Byte(Physics),
			UE2Codec::Float(Loc.X), UE2Codec::Float(Loc.Y), UE2Codec::Float(Loc.Z), UE2Codec::Float(Vel.X), UE2Codec::Float(Vel.Y), UE2Codec::Float(Vel.Z),
			UE2Codec::None() }, true);
	}
}

// =================================================================================================
// Game events
// =================================================================================================

void FUE2ServerWorld::OnDied(AArenaCharacter& Victim)
{
	// the pawn is torn off now (ragdoll on the clients)
	if (FUE2SvActor* const A = Server.FindActor(PawnActorOf(&Victim)))
	{
		A->Set(TEXT("HitDamageType"), UE2Codec::Static(FindShared(Victim.LastDamageType)));
		// xPawn.PlayDyingSound
		PlayPawnSound(*A, &Victim, TEXT("DeathSounds"), -1, 1.f, 500.f, 0);
	}
	++KillMessages;
}

void FUE2ServerWorld::ShowEnd(const FArenaEndView& View)
{
	// the CheckEndGame of each game, ONSOnslaughtGame.MainCoreDestroyed, ASGameInfo.EndRound, ASCinematic_Camera.SetView
	const AArenaFlag* const Flag = Cast<AArenaFlag>(View.Focus);
	const FUE2ObjectRef Camera = View.Camera.IsEmpty() ? FUE2ObjectRef() : Server.FindStatic(MapName + TEXT(".") + View.Camera);
	EndGameFocusActor = Camera.IsStatic() ? 0 : Flag ? FlagBaseActors[FMath::Clamp(Flag->GetTeam(), 0, 1)] : PawnActorOf(View.Focus);
	for (TPair<int32, FRemotePlayer>& KV : Players)
	{
		FRemotePlayer& P = KV.Value;
		if (P.bSpectator && !View.bForSpectators)
		{
			continue;
		}
		P.bEndShown = true;
		CallPC(P.ConnId, Camera.IsStatic() ? TEXT("ClientSetFixedCamera") : TEXT("ClientSetBehindView"), { UE2Codec::Bool(true) });
		if (Camera.IsStatic() || EndGameFocusActor)
		{
			P.ViewTargetActor = EndGameFocusActor;
			CallPC(P.ConnId, TEXT("ClientSetViewTarget"), { Camera.IsStatic() ? UE2Codec::Static(Camera) : UE2Codec::Actor(EndGameFocusActor) });
		}
	}
}

bool FUE2ServerWorld::TravelToNextMap(AArenaGameMode* GM)
{
	if (!GM)
	{
		return false;
	}
	const FString Options = GM->GetMatchOptions();
	// the rotation: ?MapList=A,B,C (the Host Game map list), else every map of this game type, in name order
	TArray<FString> Rotation;
	UGameplayStatics::ParseOption(TEXT("?") + Options, TEXT("MapList")).ParseIntoArray(Rotation, TEXT(","));
	if (Rotation.Num() == 0)
	{
		FString Prefix;
		MapName.Split(TEXT("-"), &Prefix, nullptr);
		for (const FArenaLayoutInfo& L : AArenaLevelBuilder::GetLayouts())
		{
			// only maps the clients have: the install's (UT2004 clients load the map from their own install)
			if (!L.MapName.IsEmpty() && !L.bCustom && L.GameTypePrefix.Equals(Prefix, ESearchCase::IgnoreCase) && Server.HasPackageFile(L.MapName))
			{
				Rotation.AddUnique(L.MapName);
			}
		}
		Rotation.Sort();
	}
	if (Rotation.Num() == 0)
	{
		Rotation.Add(MapName);
	}
	const int32 Current = Rotation.IndexOfByPredicate([this](const FString& M) { return M.Equals(MapName, ESearchCase::IgnoreCase); });
	return TravelToMap(GM, Rotation[(Current + 1) % Rotation.Num()], Rotation.Num());
}

bool FUE2ServerWorld::TravelToMap(AArenaGameMode* GM, const FString& Next, int32 RotationSize)
{
	if (!GM || Next.IsEmpty())
	{
		return false;
	}
	const FString Options = GM->GetMatchOptions();
	const FString NextLayout = AArenaLevelBuilder::MakeLayoutId(Next);
	// the same options with the next map
	TArray<FString> Parts;
	Options.ParseIntoArray(Parts, TEXT("?"));
	bool bLayout = false;
	for (FString& Part : Parts)
	{
		if (Part.StartsWith(TEXT("Layout="), ESearchCase::IgnoreCase))
		{
			Part = TEXT("Layout=") + NextLayout;
			bLayout = true;
		}
	}
	if (!bLayout)
	{
		Parts.Add(TEXT("Layout=") + NextLayout);
	}
	const FString NextOptions = FString::Join(Parts, TEXT("?"));
	// as UE2's ServerTravel: every client is told to follow (ClientTravel(map, TRAVEL_Relative, false)) and reconnects
	for (const TPair<int32, FRemotePlayer>& P : Players)
	{
		CallPC(P.Key, TEXT("ClientTravel"), { UE2Codec::Str(Next.ToUpper()), UE2Codec::Byte(2), UE2Codec::Bool(false) });
	}
	for (const TUniquePtr<FUE2ServerConnection>& C : Server.GetConnections())
	{
		C->Flush(Server.GetTime());
	}
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server: next map %s (rotation of %d), %d clients told to follow"), *Next, RotationSize, Players.Num());
	const FString Level = AArenaLevelBuilder::GetLevelForLayout(NextLayout);
	UGameplayStatics::OpenLevel(GM, FName(*Level), true, NextOptions);
	return true;
}

AArenaONS_PowerNode* FUE2ServerWorld::FindNode(const FUE2ObjectRef& Ref)
{
	if (const FUE2SvActor* const A = Ref.IsDynamic() ? Server.FindActor(Ref.Channel) : nullptr)
	{
		return Cast<AArenaONS_PowerNode>(A->Native.Get());
	}
	const FString Path = Ref.IsStatic() ? Server.GetMasterMap().GetObjectPath(Ref) : FString();
	for (TActorIterator<AArenaONS_PowerNode> It(World.Get()); It && !Path.IsEmpty(); ++It)
	{
		if (!It->UE2SourceName.IsEmpty() && Path.EndsWith(TEXT(".") + It->UE2SourceName, ESearchCase::IgnoreCase))
		{
			return *It;
		}
	}
	return nullptr;
}

void FUE2ServerWorld::OnHorn(const AActor& Vehicle, const FString& Sound, float Volume, float Radius)
{
	if (const FUE2SvActor* const A = Server.FindActor(NativeActors.FindRef(const_cast<AActor*>(&Vehicle))))
	{
		UE_CLOG(Server.bTrace, LogUE2Net, Log, TEXT("UE2ServerTrace: horn %s of actor %d"), *Sound, A->Id);
		HearSound(FindShared(Sound), A->Location, Volume, Radius, 0, A->Id * 16 + int32(ArenaSounds::ESlot::Interact) * 2, true);
	}
}

void FUE2ServerWorld::OnWeaponThrown(const AArenaCharacter& Figure, const AArenaWeapon& Weapon)
{
	FRemotePlayer* const P = FindPlayerByController(Figure.GetController());
	if (const int32 Id = P ? NativeActors.FindRef(const_cast<AArenaWeapon*>(&Weapon)) : 0)
	{
		P->WeaponsSet.Remove(Id);
		CallActor(P->ConnId, Id, TEXT("ClientWeaponThrown"), {});
	}
}

void FUE2ServerWorld::OnChat(APlayerState* From, const FString& Text, bool bTeam)
{
	// PlayerController.ServerTeamSay: plain chat in a game without teams
	if (bTeam && World.IsValid())
	{
		const AArenaGameState* ChatGS = World->GetGameState<AArenaGameState>();
		bTeam = ChatGS && ChatGS->IsTeamGame();
	}
	if (Text.IsEmpty())
	{
		return;
	}
	const AArenaPlayerState* FromPS = Cast<AArenaPlayerState>(From);
	const int32 Team = FromPS ? FromPS->Team : -1;
	++ChatLines;
	UE_LOG(LogUE2Net, Log, TEXT("UE2Server chat: %s%s: %s"), From ? *From->GetPlayerName() : TEXT("?"), bTeam ? TEXT(" (team)") : TEXT(""), *Text);
	for (const TPair<int32, FRemotePlayer>& P : Players)
	{
		const AUE2RemoteController* C = P.Value.Controller.Get();
		const AArenaPlayerState* PS = C ? C->GetPlayerState<AArenaPlayerState>() : nullptr;
		if (bTeam && (!PS || PS->Team != Team))
		{
			continue;
		}
		CallPC(P.Key, TEXT("TeamMessage"), { UE2Codec::Actor(PRIActorOf(From)), UE2Codec::Str(Text), UE2Codec::Name(bTeam ? TEXT("TeamSay") : TEXT("Say")) });
	}
	// the listen server's own players see remote players' chat in their console
	if (UWorld* W = World.Get())
	{
		const bool bRemote = From && Cast<AUE2RemoteController>(From->GetOwningController()) != nullptr;
		if (bRemote)
		{
			for (FConstPlayerControllerIterator It = W->GetPlayerControllerIterator(); It; ++It)
			{
				AArenaPlayerController* LocalPC = Cast<AArenaPlayerController>(It->Get());
				const AArenaPlayerState* LocalPS = LocalPC ? LocalPC->GetPlayerState<AArenaPlayerState>() : nullptr;
				if (LocalPC && (!bTeam || (LocalPS && LocalPS->Team == Team)))
				{
					ArenaChat::ShowChat(LocalPC, From, Text, bTeam);
				}
			}
		}
	}
}

FString FUE2ServerWorld::DescribeSummary() const
{
	int32 Moves = 0, Corrections = 0, Trusted = 0, Adjust = 0;
	double Err = 0.0;
	for (const TPair<int32, FRemotePlayer>& P : Players)
	{
		Moves += P.Value.Moves;
		Corrections += P.Value.Corrections;
		Trusted += P.Value.Trusted;
		Adjust += P.Value.Adjustments;
		Err += P.Value.ErrorSum;
	}
	return FString::Printf(TEXT("%d remote players, moves %d, adjustments %d, corrections %d, client positions taken %d, average error %.2f UU, kill messages %d, chat %d, sounds %d"),
		Players.Num(), Moves, Adjust, Corrections, Trusted, Moves ? Err / Moves : 0.0, KillMessages, ChatLines, SoundsSent);
}

#endif // OPENUT2K4_UE2SERVER_BUILD

// =================================================================================================
// Hooks (always compiled)
// =================================================================================================

bool UE2ServerHooks::IsHosting()
{
#if OPENUT2K4_UE2SERVER_BUILD
	return FUE2Server::Get() != nullptr;
#else
	return false;
#endif
}

void UE2ServerHooks::Horn(const AActor& Vehicle, const FString& Sound, float Volume, float Radius)
{
#if OPENUT2K4_UE2SERVER_BUILD
	if (FUE2ServerWorld* const W = FUE2Server::Get() ? FUE2Server::Get()->GetServerWorld() : nullptr)
	{
		W->OnHorn(Vehicle, Sound, Volume, Radius);
	}
#endif
}

void UE2ServerHooks::WeaponThrown(const AArenaCharacter& Figure, const AArenaWeapon& Weapon)
{
#if OPENUT2K4_UE2SERVER_BUILD
	if (FUE2ServerWorld* const W = FUE2Server::Get() ? FUE2Server::Get()->GetServerWorld() : nullptr)
	{
		W->OnWeaponThrown(Figure, Weapon);
	}
#endif
}

void UE2ServerHooks::Died(AArenaCharacter* Victim)
{
#if OPENUT2K4_UE2SERVER_BUILD
	if (FUE2Server* Srv = FUE2Server::Get())
	{
		if (FUE2ServerWorld* W = Srv->GetServerWorld())
		{
			if (Victim)
			{
				W->OnDied(*Victim);
			}
		}
	}
#endif
}

void UE2ServerHooks::ShowEnd(const FArenaEndView& View)
{
#if OPENUT2K4_UE2SERVER_BUILD
	if (FUE2Server* Srv = FUE2Server::Get())
	{
		if (FUE2ServerWorld* W = Srv->GetServerWorld())
		{
			W->ShowEnd(View);
		}
	}
#endif
}

void UE2ServerHooks::Call(const AController& Player, const TCHAR* Function, const TArray<ArenaMessages::FValue>& Values)
{
#if OPENUT2K4_UE2SERVER_BUILD
	if (FUE2Server* Srv = FUE2Server::Get())
	{
		if (FUE2ServerWorld* W = Srv->GetServerWorld())
		{
			W->Call(Player, Function, Values);
		}
	}
#endif
}

bool UE2ServerHooks::TravelToNextMap(AArenaGameMode* GM)
{
#if OPENUT2K4_UE2SERVER_BUILD
	if (FUE2Server* Srv = FUE2Server::Get())
	{
		if (FUE2ServerWorld* W = Srv->GetServerWorld())
		{
			return W->TravelToNextMap(GM);
		}
	}
#endif
	return false;
}

bool UE2ServerHooks::TravelToMap(AArenaGameMode* GM, const FString& MapName)
{
#if OPENUT2K4_UE2SERVER_BUILD
	if (FUE2Server* Srv = FUE2Server::Get())
	{
		if (FUE2ServerWorld* W = Srv->GetServerWorld())
		{
			return W->TravelToMap(GM, MapName, 1);
		}
	}
#endif
	return false;
}

void UE2ServerHooks::Chat(APlayerState* From, const FString& Text, bool bTeam)
{
#if OPENUT2K4_UE2SERVER_BUILD
	if (FUE2Server* Srv = FUE2Server::Get())
	{
		if (FUE2ServerWorld* W = Srv->GetServerWorld())
		{
			W->OnChat(From, Text, bTeam);
		}
	}
#endif
}
