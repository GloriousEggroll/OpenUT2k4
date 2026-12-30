#include "ArenaCommands.h"
#include "ArenaBotController.h"
#include "ArenaCharacter.h"
#include "ArenaGameMode.h"
#include "ArenaGameState.h"
#include "ArenaMessages.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaPlayerState.h"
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

	/** Vehicle.HornSounds, a list ("(Sound'A.B',Sound'A.C')"): the path of one of them. */
	FString GetHorn(const FString& Vehicle, int32 Index)
	{
		TArray<FString> Parts;
		ArenaSP::GetStockValue(Vehicle, TEXT("HornSounds")).ParseIntoArray(Parts, TEXT("'"), false);
		return Parts.IsValidIndex(Index * 2 + 1) ? Parts[Index * 2 + 1] : FString();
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
	const AArenaONS_VehicleSeat* const Seat = Vehicle.GetSeatPawn();
	if (Horn > 0 || Driver->IsA<AArenaBotController>() || Vehicle.GetNumSeats() < 2 || !Seat || Vehicle.GetSeatCharacter(1))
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
		if (Its && (Its == &Sender || Its == Recipient || (!Recipient && (bToAll || (From && From->Team == Its->Team)))))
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
