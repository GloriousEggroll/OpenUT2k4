#include "ArenaCommands.h"
#include "ArenaBotController.h"
#include "ArenaCharacter.h"
#include "ArenaChatBans.h"
#include "ArenaDamage.h"
#include "ArenaGameMode.h"
#include "ArenaGameRules.h"
#include "ArenaGameState.h"
#include "ArenaMessages.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPlayerState.h"
#include "ArenaNavGraph.h"
#include "ArenaRoads.h"
#include "ArenaRuntimeContent.h"
#include "ArenaScriptEffects.h"
#include "ArenaSounds.h"
#include "ArenaSPData.h"
#include "ArenaUE2World.h"
#include "Net/UE2ServerWorld.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "OpenUT2k4.h"

namespace ArenaCommandsLocal
{
	AArenaCharacter* GetFigure(const AController& Player)
	{
		AArenaCharacter* const Figure = Cast<AArenaCharacter>(Player.GetPawn());
		return Figure && !Figure->IsDead() ? Figure : nullptr;
	}

	/** Vehicle.HornSounds: the path of one of them. */
	FString GetHorn(const FString& Vehicle, int32 Index)
	{
		return ArenaSP::GetStockValue(Vehicle, TEXT("HornSounds"), Index);
	}

	/** UnrealPlayer.LastTauntAnimTime: a horn or a gesture every 0.3 s. */
	bool MayTaunt(AController& Player)
	{
		AArenaPlayerState* const Its = Player.GetPlayerState<AArenaPlayerState>();
		const float Now = Player.GetWorld()->GetTimeSeconds();
		if (!Its || Now - Its->LastTauntTime <= 0.3f)
		{
			return false;
		}
		Its->LastTauntTime = Now;
		return true;
	}

	/** xPawn.FindValidTaunt: the gestures of its species, or the one in the place of a human's of that name. */
	FName FindTaunt(const AArenaCharacter& Figure, FName Gesture)
	{
		const AArenaPlayerState* const Its = Figure.GetPlayerState<AArenaPlayerState>();
		const ArenaSP::FPlayerRecord* const Record = ArenaSP::FindPlayer(Its && !Its->CharacterName.IsEmpty() ? Its->CharacterName : FString(TEXT("Jakob")));
		const FString Human = TEXT("XGame.SpeciesType"), Species = Record && !Record->Species.IsEmpty() ? Record->Species : Human;
		TArray<FString> Own;
		int32 Place = INDEX_NONE;
		for (int32 i = 0; i < 16; ++i)
		{
			if (const FString Name = ArenaSP::GetStockValue(Species, TEXT("TauntAnims"), i); !Name.IsEmpty() && Name != TEXT("None"))
			{
				Own.Add(Name);
			}
			if (Place == INDEX_NONE && ArenaSP::GetStockValue(Human, TEXT("TauntAnims"), i).Equals(Gesture.ToString(), ESearchCase::IgnoreCase))
			{
				Place = i;
			}
		}
		const bool bOwn = Own.ContainsByPredicate([&Gesture](const FString& Name) { return Name.Equals(Gesture.ToString(), ESearchCase::IgnoreCase); });
		return bOwn ? Gesture : Own.IsValidIndex(Place) ? FName(*Own[Place]) : NAME_None;
	}
}

bool ArenaCommands::ThrowWeapon(AController& Player)
{
	AArenaCharacter* const Figure = ArenaCommandsLocal::GetFigure(Player);
	return Figure && Figure->ThrowWeapon();
}

void ArenaCommands::DropFlag(AController& Player)
{
	if (AArenaCharacter* const Figure = ArenaCommandsLocal::GetFigure(Player))
	{
		Figure->DropCarried();
	}
}

void ArenaCommands::PlayHorn(AController& Player, int32 Horn)
{
	if (AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(Player.GetPawn()); Vehicle && ArenaCommandsLocal::MayTaunt(Player))
	{
		SoundHorn(*Vehicle, Horn);
	}
}

void ArenaCommands::SoundHorn(AArenaONS_Vehicle& Vehicle, int32 Horn)
{
	UWorld* const World = Vehicle.GetWorld();
	AController* const Driver = Vehicle.GetController();
	if (!Vehicle.HasAuthority() || Vehicle.IsDestroyedVehicle() || !Driver || Horn < 0)
	{
		return;
	}
	const FString Class = UArenaScriptEffects::GetClassOf(Vehicle);
	const float Now = World->GetTimeSeconds();
	// Vehicle.ServerPlayHorn
	if (const FString Sound = ArenaCommandsLocal::GetHorn(Class, Horn); !Sound.IsEmpty() && Now - Vehicle.LastHornTime > 3.f)
	{
		Vehicle.LastHornTime = Now;
		const FString Own = ArenaSP::GetStockValue(Class, TEXT("TransientSoundVolume"));
		const float Volume = 3.5f * (Own.IsEmpty() ? ArenaSounds::DefaultVolume : FCString::Atof(*Own));
		constexpr float Radius = 800.f;
		UE2ServerHooks::Horn(Vehicle, Sound, Volume, Radius);
		ArenaSounds::Play(World, ArenaRuntimeContent::LoadSoundByObjectPath(Sound), Vehicle.GetActorLocation(), Volume, Radius, 1.f, false, { &Vehicle, ArenaSounds::ESlot::Interact, false });
		UE_LOG(LogOpenUT2k4, Verbose, TEXT("Horn: %s of %s"), *Sound, *Vehicle.GetVehicleName());
	}
	// ONSVehicle.ServerPlayHorn: one bot that sees the vehicle comes along
	if (Horn > 0 || Driver->IsA<AArenaBotController>() || Vehicle.GetFreeSeat() < 1)
	{
		return;
	}
	FVector Place;
	FRotator Turn;
	UArenaScriptEffects::GetPlaceOf(Vehicle, Place, Turn);
	const FString Reach = ArenaSP::GetStockValue(Class, TEXT("TransientSoundRadius"));
	const double Radius = (Reach.IsEmpty() ? 600.0 : FCString::Atod(*Reach)) * ArenaUE2World::Scale;
	const AArenaPlayerState* const Its = Driver->GetPlayerState<AArenaPlayerState>();
	FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaHorn), false, &Vehicle);
	for (TActorIterator<AArenaCharacter> It(World); It; ++It)
	{
		AArenaBotController* const Bot = Cast<AArenaBotController>(It->GetController());
		if (!Bot || It->IsDead() || It->IsRiding() || FVector::Dist(It->GetPlace(), Place) > Radius
			|| World->LineTraceTestByObjectType(Place, It->GetPlace(), FCollisionObjectQueryParams(ECC_WorldStatic), Query))
		{
			continue;
		}
		// (one of the other team doesn't listen, but the horn was for it: the first that is found is the only one)
		const AArenaPlayerState* const Other = Bot->GetPlayerState<AArenaPlayerState>();
		if (Its && Other && Its->Team == Other->Team)
		{
			Bot->SetTemporaryOrders(AArenaBotController::EOrder::Follow, Driver);
			SendVoice(*Other, Its, TEXT("ACK"), 0, false);
			UE_LOG(LogOpenUT2k4, Log, TEXT("Horn: %s calls %s to %s"), *Its->GetPlayerName(), *Other->GetPlayerName(), *Vehicle.GetVehicleName());
		}
		break;
	}
}

void ArenaCommands::Taunt(AController& Player, FName Gesture)
{
	if (Player.GetPawn() && Player.GetPawn()->IsA<AArenaONS_Vehicle>())
	{
		if (Gesture == TEXT("gesture_point"))
		{
			PlayHorn(Player, 0);
		}
		return;
	}
	AArenaCharacter* const Figure = ArenaCommandsLocal::GetFigure(Player);
	const FName Found = Figure ? ArenaCommandsLocal::FindTaunt(*Figure, Gesture) : NAME_None;
	if (!Found.IsNone() && ArenaCommandsLocal::MayTaunt(Player))
	{
		Figure->PlayTaunt(Found);
	}
}

void ArenaCommands::SendVoice(const APlayerState& Sender, const APlayerState* Recipient, FName Type, int32 Index, bool bToAll)
{
	using ArenaMessages::FValue;
	const AArenaPlayerState* const From = Cast<AArenaPlayerState>(&Sender);
	const UWorld* const World = Sender.GetWorld();
	ArenaMessages::ForEachPlayer(World, [&](const AController& Player)
	{
		const AArenaPlayerState* const Its = Player.GetPlayerState<AArenaPlayerState>();
		if (Its && (Its == &Sender || Its == Recipient || (!Recipient && (bToAll || (From && From->Team == Its->Team))))
			&& ArenaChatBans::Hears(Its, &Sender, ArenaChatBans::Speech))
		{
			ArenaMessages::Call(World, ArenaMessages::FTo::One(&Player), TEXT("ClientVoiceMessage"),
				{ FValue::Actor(&Sender), FValue::Actor(Recipient), FValue::Name(Type), FValue::Byte(Index) });
		}
	});
}

void ArenaCommands::Speak(AController& Player, FName Type, int32 Index, const FString& CallSign)
{
	const UWorld* const World = Player.GetWorld();
	AArenaPlayerState* const From = Player.GetPlayerState<AArenaPlayerState>();
	const AArenaGameState* const GS = World ? World->GetGameState<AArenaGameState>() : nullptr;
	AArenaGameMode* const GM = World ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
	if (!From || !GS || !GM || Type.IsNone() || Index < 0 || Index > 255)
	{
		return;
	}
	const FName Order(TEXT("ORDER"));
	const bool bTeams = GS->IsTeamGame();
	const bool bToAll = !bTeams || !(Type == Order || Type == TEXT("ACK") || Type == TEXT("FRIENDLYFIRE") || Type == TEXT("OTHER"));
	const AArenaPlayerState* Recipient = nullptr;
	if (Type == Order)
	{
		// OrderToIndex of the game: "attack" and "defend" in its own words
		static const TMap<FString, TPair<int32, int32>> Own = { { TEXT("CTF"), { 11, 10 } }, { TEXT("DOM"), { 12, 13 } }, { TEXT("BR"), { 0, 14 } } };
		if (const TPair<int32, int32>* const Its = Own.Find(GS->ModeId.ToUpper()); Its && (Index == 0 || Index == 2))
		{
			Index = Index == 0 ? Its->Key : Its->Value;
		}
		for (const APlayerState* const Other : GS->PlayerArray)
		{
			const AArenaPlayerState* const Its = Cast<AArenaPlayerState>(Other);
			if (bTeams && !CallSign.IsEmpty() && Its && Its->Team == From->Team && Its->GetPlayerName().Equals(CallSign, ESearchCase::CaseSensitive))
			{
				Recipient = Its;
				break;
			}
		}
	}

	// PlayerController.AllowVoiceMessage (who plays alone may talk as much as they like)
	if (UE2ServerHooks::IsHosting())
	{
		const float Now = World->GetTimeSeconds(), Since = Now - From->LastVoiceTime;
		if (Since < 1.f || (Since < 3.f && (Type == TEXT("TAUNT") || Type == TEXT("AUTOTAUNT"))))
		{
			return;
		}
		From->LastVoiceTime = Since < 6.f ? Now + 3.f : Now;
	}
	UE_LOG(LogOpenUT2k4, Verbose, TEXT("Voice: %s says %s %d to '%s'"), *From->GetPlayerName(), *Type.ToString(), Index, *CallSign);
	SendVoice(*From, Recipient, Type, Index, bToAll);

	// Bot.BotVoiceMessage
	if (Type != Order || !bTeams)
	{
		return;
	}
	using EOrder = AArenaBotController::EOrder;
	static const TMap<int32, EOrder> Orders = { { 0, EOrder::Defend }, { 1, EOrder::Hold }, { 2, EOrder::Attack }, { 3, EOrder::Follow }, { 4, EOrder::Freelance },
		{ 10, EOrder::Attack }, { 11, EOrder::Defend }, { 12, EOrder::Defend }, { 13, EOrder::Attack }, { 14, EOrder::Attack } };
	const EOrder* const Told = Orders.Find(Index);
	for (AController* const Other : GM->GetBots())
	{
		AArenaBotController* const Bot = Cast<AArenaBotController>(Other);
		const AArenaPlayerState* const Its = Bot ? Bot->GetPlayerState<AArenaPlayerState>() : nullptr;
		if (Told && Its && Its->Team == From->Team && (!Recipient || Recipient == Its))
		{
			Bot->SetOrders(*Told, &Player);
			SendVoice(*Its, From, TEXT("ACK"), 0, false);
		}
	}
}

void ArenaCommands::ShowPath(AController& Player, int32 Team)
{
	constexpr double Scale = ArenaUE2World::Scale;
	UWorld* const World = Player.GetWorld();
	const AArenaGameMode* const Game = World ? World->GetAuthGameMode<AArenaGameMode>() : nullptr;
	const UArenaGameRules* const Rules = Game ? Game->GetRules() : nullptr;
	if (!Rules || !Rules->IsTeamGame() || UArenaGameRules::GetTeamOf(&Player) < 0)
	{
		return;
	}
	if (UE2ServerHooks::IsHosting())
	{
		// (LastWhispTime)
		static TMap<TWeakObjectPtr<const AController>, double> Last;
		const double Now = World->GetTimeSeconds();
		if (const double* const Before = Last.Find(&Player); Before && Now >= *Before && Now - *Before < 0.5)
		{
			return;
		}
		for (auto It = Last.CreateIterator(); It; ++It)
		{
			if (!It.Key().IsValid())
			{
				It.RemoveCurrent();
			}
		}
		Last.Add(&Player, Now);
	}
	const APawn* const Pawn = Player.GetPawn();
	const AArenaCharacter* const Figure = Cast<AArenaCharacter>(Pawn);
	const AArenaONS_Vehicle* const Vehicle = Cast<AArenaONS_Vehicle>(Pawn);
	if (!Pawn || (Figure && Figure->IsDead()))
	{
		return;
	}
	if (const TOptional<UArenaGameRules::FWayGoal> Goal = Rules->GetWayGoal(Player, Team))
	{
		// Controller.FindPathToward
		FArenaRoads::FBody Body;
		Body.bWalks = !Vehicle;
		Body.Radius = Vehicle ? Vehicle->GetBotData().Body.Radius : 25.f;
		Body.Height = Vehicle ? Vehicle->GetBotData().Body.Height : 44.f;
		const FVector Here = Pawn->GetActorLocation(), Up(0.0, 0.0, Body.Height * Scale);
		TArray<FVector> Way;
		const FArenaRoads* const Roads = FArenaRoads::Get(World);
		if (!Roads || !Roads->FindWay(*Pawn, Body, Roads->FindAt(Goal->Place, 100.0 * Scale), Goal->Place, nullptr, Way))
		{
			TArray<EArenaNavLinkType> Links;
			const AArenaNavGraph* const Graph = Game->GetNavGraph(); // (a map without roads of its own)
			if (!Graph || !Graph->FindPath(Here, Goal->Place, Way, Links))
			{
				Way.Reset();
			}
		}
		if (Way.Num())
		{
			// WillowWhisp.PostBeginPlay
			constexpr int32 Most = 10;
			FCollisionQueryParams Query(SCENE_QUERY_STAT(ArenaWisp), false, Pawn);
			TArray<FVector> Places = { Here + Up + 200.0 * Scale * Player.GetControlRotation().Vector() };
			if (FHitResult Hit; World->LineTraceSingleByChannel(Hit, Here, Places[0], ECC_WorldStatic, Query))
			{
				Places[0] = Hit.Location;
			}
			const int32 Start = Way.Num() > 1 && FVector::Dist(Here, Way[1]) < 1200.0 * Scale && ArenaDamage::IsFree(World, Here, Way[1], Query) ? 1 : 0;
			for (int32 i = Start; i < FMath::Min(Way.Num(), Start + Most); ++i)
			{
				Places.Add(Way[i] + Up);
			}
			const FVector Velocity = 500.0 * Scale * (Places[0] - Here).GetSafeNormal() + Pawn->GetVelocity();
			const FString Named = ArenaMessages::GetGameValue(World, TEXT("PathWhisps"), Goal->Team);
			const FString Class = Named.IsEmpty() ? FString(Goal->Team == 0 ? TEXT("XEffects.RedWhisp") : TEXT("XEffects.BlueWhisp")) : Named;
			UE_LOG(LogOpenUT2k4, Verbose, TEXT("Wisp: %s over %d places to %s (team %d)"), *Class, Places.Num(), *(Goal->Place / Scale).ToCompactString(), Team);
			if (const APlayerController* const Local = Cast<APlayerController>(&Player); Local && Local->IsLocalController())
			{
				if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(World))
				{
					UArenaScriptEffects::FActor Wisp;
					Wisp.Class = Class;
					Wisp.Location = Here;
					Wisp.Velocity = Velocity;
					Wisp.bFromServer = true; // (its way is told to it, as to a client)
					Wisp.Values.Emplace(TEXT("NumPoints"), FString::FromInt(Places.Num()));
					for (int32 i = 0; i < Places.Num(); ++i)
					{
						const FVector P = Places[i] / Scale;
						Wisp.Values.Emplace(*FString::Printf(TEXT("WayPoints[%d]"), i), FString::Printf(TEXT("(X=%.2f,Y=%.2f,Z=%.2f)"), P.X, P.Y, P.Z));
					}
					Effects->Spawn(Wisp);
				}
			}
			else
			{
				UE2ServerHooks::ShowWay(Player, Class, Here, Velocity, Places);
			}
		}
		else
		{
			UE_LOG(LogOpenUT2k4, Verbose, TEXT("Wisp: no way to %s (team %d)"), *(Goal->Place / Scale).ToCompactString(), Team);
		}
	}
	Rules->TellWay(Player, Team);
}
