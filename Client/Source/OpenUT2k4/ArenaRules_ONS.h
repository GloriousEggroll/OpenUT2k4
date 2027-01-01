#pragma once

#include "CoreMinimal.h"
#include "ArenaGameRules.h"
#include "ArenaONS_Vehicle.h"
#include "ArenaRules_ONS.generated.h"

class AArenaONS_PowerNode;
class AArenaONS_PowerLink;
class AArenaONS_VehicleFactory;
class AArenaONS_Vehicle;
class APlayerStart;

/**
 * Onslaught: two power cores joined by a network of power nodes. Build nodes linked to your network, destroy the
 * enemy's, and bring down the enemy core once one of its neighbours is yours. Vehicles spawn at team bays.
 * Team score = cores destroyed (goal 1 by default; higher goals play rounds).
 */
UCLASS()
class OPENUT2K4_API UArenaRules_ONS : public UArenaGameRules
{
	GENERATED_BODY()

public:
	// ---- identity ----
	virtual bool IsTeamGame() const override { return true; }
	virtual float GetKillAdrenaline() const override { return 2.f; }
	virtual bool HasAdrenaline() const override { return false; }
	virtual int32 GetDefaultGoalScore() const override { return 3; }
	virtual int32 GetDefaultNumBots() const override { return 9; }
	virtual int32 GetDefaultTimeLimit() const override { return 20; }
	virtual FString GetDefaultLayout() const override { return TEXT("Imported:ONS-Torlan"); }
	virtual bool SupportsLayout(const FArenaLayoutInfo& Layout) const override;
	virtual FString GetGoalLabel() const override { return TEXT("Points to Win"); }
	virtual void GetGoalRange(int32& OutMin, int32& OutMax, int32& OutStep) const override { OutMin = 1; OutMax = 10; OutStep = 1; }
	virtual FString GetGoalText(int32 Goal) const override;

	// ---- lifecycle ----
	virtual void InitRules(AArenaGameMode* InGameMode, const FString& Options) override;
	virtual bool OnLevelBuilt(AArenaLevelBuilder* Builder) override;
	virtual void GetNavHints(TArray<FVector>& OutPoints) const override;
	virtual void OnStartPlay() override;
	virtual void OnMatchStart() override;
	virtual void OnRoundEnd(int32 Round, int32 WinningTeam) override;
	virtual void OnRoundReset(int32 Round) override;
	virtual bool ShouldSwapSides(int32 Round) const override { return Round >= 2; }
	virtual void OnMatchEnd(const FString& WinnerText, int32 WinningTeam, APlayerState* WinningPlayer) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void OnPlayerLeft(AController* Controller) override;

	// ---- spawning / combat ----
	virtual AActor* ChoosePlayerStart(AController* Player, const TArray<APlayerStart*>& Candidates) override;
	/**
	 * ONSPlayerReplicationInfo.SetStartCore: the player wants to begin at that node, once or (bTemporary false) whenever it can be. Null: the game chooses.
	 * Nothing happens if nobody of their team can begin there now.
	 */
	void SetStartNode(AController* Player, AArenaONS_PowerNode* Node, bool bTemporary);
	/** Where they always want to begin; null: anywhere. */
	AArenaONS_PowerNode* GetStartNode(const AController* Player) const;
	/** ONSPlayerReplicationInfo.TeleportTo: who stands at a node of their team goes to another one. */
	bool Teleport(AController* Player, AArenaONS_PowerNode* To);
	virtual void ModifyDefaultInventory(AController* Controller, TArray<TSubclassOf<AArenaWeapon>>& Weapons) const override;
	virtual void CheckEndConditions() override;
	virtual void OnTimeLimitReached() override;
	virtual TOptional<FWayGoal> GetWayGoal(const AController& Player, int32 Team) const override;
	virtual bool OnPlayerUse(AController* Controller) override;
	virtual void OnKilled(AController* Killer, AController* Victim, AArenaCharacter* VictimPawn, const FString& WeaponName, bool bHeadshot) override;
	/** ONSPlayerReplicationInfo.GetCurrentNode: a node of the team is where they stand, or they are within its ONSPCTeleportTrigger. */
	bool IsAtNode(const AArenaCharacter& Its, int32 Team) const;

	// ---- bots ----
	virtual void GetBotObjectives(AArenaBotController* Bot, TArray<FArenaBotObjective>& OutGoals) override;
	virtual bool UpdateBotObjective(AArenaBotController* Bot, FArenaBotObjective& Objective) override;
	virtual float GetBotEnemyWeight(AArenaBotController* Bot, AArenaCharacter* Candidate) const override;
	// how the bots of a team work together (ArenaSquads.h)
	virtual void GetSquadGoals(TArray<FArenaSquadGoal>& Out) const override;
	virtual EArenaBotOrder GetSquadOrder(int32 Team, int32 Index, int32 Size) const override;
	virtual int32 GetSquadSize() const override { return 3; }
	virtual float ModifyBotThreat(const AArenaBotController& Bot, AArenaCharacter& Its, bool bVisible, float Threat) const override;
	virtual bool KeepsBotEnemy(const AArenaBotController& Bot, AArenaCharacter& Its) const override;
	virtual AActor* PickSquadGoal(const UArenaSquads& Squads, int32 Team, const FArenaSquad* For, EArenaSquadPick Pick) override;
	virtual EArenaSquadOrders GetOrdersOfSquad(const UArenaSquads& Squads, const FArenaSquad& Squad) const override;
	virtual void ReviseSquads(UArenaSquads& Squads) override;
	virtual void ReassessSquad(UArenaSquads& Squads, FArenaSquad& Free) override;
	virtual bool KeepsDefending() const override { return true; }
	virtual bool CanLeaveSquadGoal(const AActor* Goal) const override;

	// ---- HUD ----
	virtual bool DrawScoreInfo(AArenaHUD* HUD, UCanvas* Canvas) override;
	virtual void DrawHUD(AArenaHUD* HUD, UCanvas* Canvas) override;
	/** Health meters over the power nodes / cores in view (HUD art; the art nodes have no world-space bar). */
	void DrawNodeHealth(AArenaHUD* HUD, UCanvas* Canvas);
	virtual FString GetScoreboardExtra(const AArenaPlayerState* Player) const override;
	virtual FString GetDeadScreenMessage(const AArenaPlayerState* Player) const override;

	// ---- network events (from the node actors, server) ----
	void NotifyConstructionStarted(AArenaONS_PowerNode* Node, AController* By);
	void NotifyNodeBuilt(AArenaONS_PowerNode* Node, AController* By);
	/** bCounts: it was more than touched. */
	void NotifyNodeDestroyed(AArenaONS_PowerNode* Node, int32 OldTeam, AController* By, bool bCounts);
	/** Someone has mended a node by that share of all its health (ONSPlayerReplicationInfo.AddHealBonus). */
	void NotifyHealed(AController* By, float Share);
	void NotifyCoreDamaged(AArenaONS_PowerNode* Core, float Damage, AController* By);
	/** ONSOnslaughtMessage: about a node (a second one follows for the blue team), or to a single player. */
	void Tell(int32 Switch, const AArenaONS_PowerNode* Node = nullptr, const AController* By = nullptr) const;
	void TellOne(int32 Switch, const AController* Player) const;
	/** A node or core that has lost health: what the message says goes by how much is left. */
	void TellAttacked(const AArenaONS_PowerNode& Node) const;
	virtual void AnnounceNextRound(int32 Seconds) const override;
	void NotifyCoreDestroyed(AArenaONS_PowerNode* Core, AController* By);
	/** Recompute attackable / buildable flags of every node. */
	void RefreshNetwork();
	/**
	 * A UT2004 server's link setup (Net/UE2NetWorld.cpp): it sends its links when the client asks
	 * (ONSPlayerReplicationInfo.ServerSendPowerLinks -> ClientReceivePowerLink, ClientRemovePowerLink,
	 * ClientPrepareToReceivePowerLinks), as the stock HUD does. They replace the links of ours (the map's "Default"
	 * setup), which the server may not use. Node links and the link beams only: the server's node state says who can
	 * attack or build what.
	 */
	void NetClearLinks();
	void NetAddLink(AArenaONS_PowerNode* A, AArenaONS_PowerNode* B);
	void NetRemoveLink(AArenaONS_PowerNode* A, AArenaONS_PowerNode* B);

	// ---- link setups (ONSOnslaughtGame) ----
	struct FLinkSetup
	{
		FString Name;
		/** The map has it: nobody can change it. */
		bool bOfficial = false;
		TArray<TPair<FString, FString>> Links;
	};
	const TArray<FLinkSetup>& GetLinkSetups() const { return LinkSetups; }
	/** The one that is used. */
	const FString& GetLinkSetup() const { return LinkSetup; }
	/** SetPowerLinkSetup, SavePowerLinkSetup, DeletePowerLinkSetup; the player is told what came of it (ONSLinkDesignMessage). Save: true only for a new name. */
	bool UseLinkSetup(const FString& Name, const AController* Caller);
	bool SaveLinkSetup(const FString& Name, const AController& Caller);
	bool DeleteLinkSetup(const FString& Name, const AController& Caller);
	void ChangeLink(AArenaONS_PowerNode& A, AArenaONS_PowerNode& B, bool bLinked);
	void ClearLinks();

	// ---- queries ----
	const TArray<TObjectPtr<AArenaONS_PowerNode>>& GetNodes() const { return Nodes; }
	AArenaONS_PowerNode* GetCore(int32 Team) const;
	virtual const AActor* GetEndFocus(int32 WinTeam, const APlayerState* WinPlayer) const override;
	bool IsNodeAttackableBy(const AArenaONS_PowerNode* Node, int32 Team) const;
	bool IsNodeBuildableBy(const AArenaONS_PowerNode* Node, int32 Team) const;
	/** Whether a node or core beside it gives the team its power: a finished one that isn't cut off from its core. */
	static bool IsPoweredBy(const AArenaONS_PowerNode& Node, int32 Team);
	/** Hops from the node to the nearest node not owned by Team (0 = the node itself is not owned). */
	int32 GetFrontDistance(const AArenaONS_PowerNode* Node, int32 Team) const;

	/** Destination for a vehicle driver (bots): the node objective of its team. Returns false if none. */
	bool GetDriveDestination(AController* Driver, const FVector& From, FVector& OutDest, AArenaONS_PowerNode*& OutNode, bool& bOutAttack);
	/** Queue a character to enter a vehicle on the next rules tick (bots). */
	void QueueVehicleEntry(AArenaCharacter* Char, AArenaONS_Vehicle* Vehicle, bool bClaims = false);
	/** A bot left a vehicle: don't send it back to one for a while. */
	void NotifyLeftVehicle(AController* C, AArenaONS_Vehicle* Vehicle, bool bGaveUp);
	/** Vehicle registry (factories and vehicles call these). */
	void RegisterVehicle(AArenaONS_Vehicle* Vehicle);
	const TArray<TWeakObjectPtr<AArenaONS_Vehicle>>& GetVehicles() const { return Vehicles; }
	float GetKillZ() const;

protected:
	/** One parsed objective (core / node) before actors exist. */
	struct FONSNodeDef
	{
		FString Name;
		FVector Location = FVector::ZeroVector;
		float Yaw = 0.f;
		/** Where the map has the actor (only of a UT2004 map). */
		TOptional<FTransform> MapPlace;
		/** Its own SoundVolume and SoundRadius, if it has any. */
		float HumVolume = -1.f, HumRadius = -1.f;
		/** Its own DamageCapacity and ConstructionTime, if it has any. */
		float Capacity = 0.f, Seconds = 0.f;
		bool bCore = false;
		int32 Team = -1;
	};
	struct FONSFactoryDef
	{
		EArenaONS_VehicleType Type = EArenaONS_VehicleType::Dustrunner;
		FVector Location = FVector::ZeroVector;
		float Yaw = 0.f;
		float RespawnTime = 15.f;
		/** Explicit owner node name (from the importer) or empty. */
		FString OwnerName;
		FString SourceClass;
		/** AArenaONS_VehicleFactory::Class, bTurnsForBlue. */
		FString Factory;
		bool bTurnsForBlue = false;
	};

	bool ParseImported(AArenaLevelBuilder* Builder, TArray<FONSNodeDef>& OutNodes, TArray<TPair<FString, FString>>& OutLinks, TArray<FONSFactoryDef>& OutFactories);
	void BuildLinksByProximity(TArray<TPair<int32, int32>>& OutLinks) const;
	void ComputeNodePoints();
	void SpawnFactories();
	void ResetNetwork();
	/** Everybody who took some of its health gets that share of the points (GameObjective.ShareScore). */
	static void SharePoints(const AArenaONS_PowerNode& Node, float Points);
	/** PendingHealBonus. */
	TMap<TWeakObjectPtr<class AArenaPlayerState>, float> HealBonus;
	/** Each second of the overtime. */
	void DrainCores();
	void UpdateStatus();
	void ProcessVehicleEntries();
	void TickBotSiege();
	void TickDebugView();
	/** What that bot has to do at the node that its squad goes for, if it has one. */
	bool ChooseNodeObjective(const AController* Its, int32 Team, const FVector& Location, FArenaBotObjective& Out) const;
	/** ONSPowerCore.PoweredBy */
	static bool IsPowered(const AArenaONS_PowerNode& Node, int32 Team);
	/** ONSPowerCore.LinkedToCoreConstructingFor */
	static bool IsNextToBuilt(const AArenaONS_PowerNode& Node, int32 Team);
	/** GameObjective.DefensePriority: cores 10, nodes 1, those next to a core 5. */
	static int32 GetNodePriority(const AArenaONS_PowerNode& Node);
	/** ONSPowerCore.RateCore: how good the vehicles are that stand there. */
	float RateNode(const AArenaONS_PowerNode& Node) const;
	/** ONSTeamAI.FindFastFreelanceObjective: a node that nobody has yet, the one that is hardest for the others first. */
	AArenaONS_PowerNode* PickFreeNode(const UArenaSquads& Squads, int32 Team);
	bool bAllNodesTaken[2] = {};
	/** What the nodes were like when the squads last looked. */
	uint32 SeenNodes = 0;
	/**
	 * SquadAI.CheckVehicle, ONSVehicle.OpenPositionFor: a vehicle that a mate from its squad drives and that has a gun free comes before one of its own.
	 */
	AArenaONS_Vehicle* FindRideForBot(const AArenaBotController& Bot, double Reach, const AActor* Goal);
	/** SquadAI.CheckVehicle: one of its team that is damaged is mended first, if it has a link gun for that and no enemy is in sight. */
	bool MendsFirst(AArenaBotController& Bot, AArenaONS_Vehicle& Vehicle) const;
	/**
	 * SquadAI.CheckVehicle: an empty, damaged one of the other team becomes its team's first, by getting in and out, so that it can be mended. As there,
	 * that happens as soon as the bot goes straight to it and could shoot at it, whether it has a link gun or not.
	 */
	bool ClaimsFirst(const AArenaBotController& Bot, const AArenaONS_Vehicle& Vehicle) const;
	/** ONSSquadAI.CheckVehicle: no vehicle is near, so it goes to another node that has one. OutWay: the node of its team to go there by, if it isn't at one yet. */
	bool GoesByNode(AArenaBotController& Bot, const AArenaONS_PowerNode& Goal, AArenaONS_PowerNode*& OutWay);
	/** The best (ONSPowerCore.TeleportRating) of what the vehicles of that node are to it; 0: none. */
	float RateVehiclesAt(const AArenaONS_PowerNode& Node, const AArenaBotController& Bot) const;
	/** ONSPowerCore.FinalCoreDistance: how many links from the core of that team. */
	int32 GetCoreDistance(const AArenaONS_PowerNode& Node, int32 Team) const;
	AArenaONS_PowerNode* GetClosestNode(const FVector& Location) const;
	/** LastFailedNodeTeleportTime, of each team (its bots are one squad here) */
	float NoNodeTime[2] = { -100.f, -100.f };
	/** Where a bot went from node to node last, and when: not there again for 20 s (that is ours: theirs walks to the node in between). */
	TMap<TWeakObjectPtr<const AController>, TPair<TWeakObjectPtr<AArenaONS_PowerNode>, float>> NodeTrips;
	AArenaONS_Vehicle* FindVehicleForBot(AArenaBotController* Bot, const FVector& Location, float MaxDist, bool bDefends, const AArenaONS_PowerNode* Defended) const;
	AArenaONS_Vehicle* FindUsableVehicle(AArenaCharacter* Char, float MaxDist) const;
	void EndWithCoreDestroyed(int32 WinnerTeam, AArenaONS_PowerNode* Core);
	/** Core team after side swaps: the team that plays on the core's side. */
	int32 GetCoreTeamForSide(int32 Side) const;
	void LogNetwork() const;

	UPROPERTY() TArray<TObjectPtr<AArenaONS_PowerNode>> Nodes;
	UPROPERTY() TArray<TObjectPtr<AArenaONS_PowerLink>> LinkActors;
	UPROPERTY() TArray<TObjectPtr<AArenaONS_VehicleFactory>> Factories;
	UPROPERTY() TArray<TObjectPtr<APlayerStart>> SpawnStarts;
	TArray<TWeakObjectPtr<AArenaONS_Vehicle>> Vehicles;
	TArray<FONSFactoryDef> FactoryDefs;
	/** Side (0 / 1) of each core node index. */
	TMap<int32, int32> CoreSide;
	TMap<TObjectKey<APlayerStart>, int32> StartNode;
	/** StartCore and TemporaryStartCore of a player. */
	struct FStartChoice
	{
		TWeakObjectPtr<AArenaONS_PowerNode> Always, Once;
	};
	TMap<TWeakObjectPtr<const AController>, FStartChoice> StartChoices;
	mutable bool bPointsComputed = false;
	FString LinkSource;
	TArray<FLinkSetup> LinkSetups;
	FString LinkSetup, WantedSetup;
	void LoadLinkSetups(const AArenaLevelBuilder& Builder);
	void WriteLinkSetups() const;
	FString GetLinkSetupFile() const;
	/** ExistsLinkPathTo, from core to core. */
	bool AreCoresJoined() const;

	struct FPendingEntry
	{
		TWeakObjectPtr<AArenaCharacter> Char;
		TWeakObjectPtr<AArenaONS_Vehicle> Vehicle;
		/** In and out again at once, so that it is its team's. */
		bool bClaims = false;
	};
	TArray<FPendingEntry> PendingEntries;
	/** Vehicle -> reserving bot and expiry time. */
	TMap<TWeakObjectPtr<AArenaONS_Vehicle>, TPair<TWeakObjectPtr<AController>, float>> Reservations;
	/** Bots currently firing at a node: last siege tick. */
	TMap<TWeakObjectPtr<AArenaBotController>, float> SiegeBots;
	float NextStatusTime = 0.f;
	float NextNetworkLog = 0.f;
	float NextDrainTime = 0.f;
	float NextDebugViewTime = 0.f;
	TWeakObjectPtr<AActor> DebugViewTarget;
	bool bCoreDestroyedThisRound = false;
	/** Stats for the test log */
	int32 NumNodesBuilt = 0;
	int32 NumNodesDestroyed = 0;
	int32 NumVehicleEntries = 0;
};
