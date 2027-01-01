#include "ArenaPlayerState.h"
#include "GameFramework/Controller.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "Net/UnrealNetwork.h"

void AArenaPlayerState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AArenaPlayerState, Team);
	DOREPLIFETIME(AArenaPlayerState, Kills);
	DOREPLIFETIME(AArenaPlayerState, Deaths);
	DOREPLIFETIME(AArenaPlayerState, Suicides);
	DOREPLIFETIME(AArenaPlayerState, Captures);
	DOREPLIFETIME(AArenaPlayerState, Returns);
	DOREPLIFETIME(AArenaPlayerState, Spree);
	DOREPLIFETIME(AArenaPlayerState, BotSkill);
	DOREPLIFETIME(AArenaPlayerState, Lives);
	DOREPLIFETIME(AArenaPlayerState, bEliminated);
	DOREPLIFETIME(AArenaPlayerState, ObjectiveScore);
	DOREPLIFETIME(AArenaPlayerState, ModeFlags);
	DOREPLIFETIME(AArenaPlayerState, CharacterName);
}

AArenaPlayerState* AArenaPlayerState::OfPlayer(const AController* Controller)
{
	AArenaPlayerState* const Its = Controller ? Controller->GetPlayerState<AArenaPlayerState>() : nullptr;
	return Its && !Its->IsInactive() ? Its : nullptr;
}

void AArenaPlayerState::SetTeam(int32 InTeam)
{
	Team = InTeam;
	TeamSlot = IsABot() ? 1 : 0;
	const AGameStateBase* const GS = GetWorld() ? GetWorld()->GetGameState() : nullptr;
	const auto IsTaken = [this](const APlayerState* Other)
	{
		const AArenaPlayerState* const Its = Cast<AArenaPlayerState>(Other);
		return Its && Its != this && Its->Team == Team && Its->TeamSlot == TeamSlot;
	};
	while (GS && GS->PlayerArray.ContainsByPredicate(IsTaken))
	{
		++TeamSlot;
	}
}

void AArenaPlayerState::Reset()
{
	Super::Reset();
	Kills = Deaths = Suicides = Captures = Returns = Spree = 0;
	MultiKillCount = NumMultiKills = NumSprees = 0;
	HeadShots = FlakKills = ComboKills = RunOver = 0;
	VehiclesDestroyed = LastObjectives = 0;
	TeleportClock = INDEX_NONE;
	Lives = -1;
	bEliminated = false;
	ObjectiveScore = 0;
	ModeFlags = 0;
	SetScore(0.f);
}
