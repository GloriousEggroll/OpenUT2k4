#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Actor.h"
#include "ArenaTypes.h"
#include "ArenaONS_PowerNode.generated.h"

class USceneComponent;
class UStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UCapsuleComponent;
class UPointLightComponent;
class UArenaRules_ONS;
class AArenaMapPart;
class AArenaCharacter;

UENUM()
enum class EArenaONS_NodeState : uint8
{
	Neutral,
	Constructing,
	Active
};

/** What is seen and heard of a node: ONSPowerCore.CoreStage, with the numbers that a UT2004 server sends. */
enum class EArenaONS_Stage : uint8
{
	Active = 0,
	Destroyed = 1,
	Building = 2,
	Neutral = 4,
	/** The two seconds between the touch and Building. */
	Starts = 5,
	/** Nobody has said yet. */
	None = 250
};

/**
 * Onslaught power node or power core ("conduit" / "heart" in the HUD text). A pawn subclass only so every
 * weapon's direct hits count as damage (projectiles only damage pawns on direct impact); it is never possessed.
 *
 * Nodes start neutral; a player whose team owns a linked node or core touches the pad to start construction, which goes on second by
 * second (ConstructionTime) unless somebody has just shot at it. Link beams of its team mend it (FArenaLinkFire). Active and constructing
 * nodes take damage only from a team that owns a linked node (the rules keep AttackableMask up to date). Cores take damage when an
 * adjacent node is owned by the attacker, and nothing mends them. Health is in UT2004's points: 2000 and 4500, or what the map says.
 */
UCLASS()
class OPENUT2K4_API AArenaONS_PowerNode : public APawn
{
	GENERATED_BODY()

public:
	AArenaONS_PowerNode();

	/** The map's own DamageCapacity and ConstructionTime, before InitNode; 0: that of the class. */
	void SetStrength(float Capacity, float Seconds) { OwnCapacity = Capacity; OwnSeconds = Seconds; }
	/** Setup before / right after spawning. */
	void InitNode(UArenaRules_ONS* InRules, int32 InIndex, bool bInCore, int32 InCoreTeam, const FString& InName);

	bool IsCore() const { return bIsCore; }
	int32 GetNodeIndex() const { return NodeIndex; }
	const FString& GetNodeName() const { return NodeName; }
	int32 GetTeam() const { return Team; }
	EArenaONS_NodeState GetState() const { return State; }
	bool IsActive() const { return State == EArenaONS_NodeState::Active; }
	bool IsNeutral() const { return State == EArenaONS_NodeState::Neutral; }
	bool IsConstructing() const { return State == EArenaONS_NodeState::Constructing; }
	/** Owned (active) by Team. */
	bool IsOwnedBy(int32 InTeam) const { return State == EArenaONS_NodeState::Active && Team == InTeam; }
	float GetHealth() const { return Health; }
	float GetMaxHealth() const { return MaxHealth; }
	float GetHealthFraction() const { return MaxHealth > 0.f ? FMath::Clamp(Health / MaxHealth, 0.f, 1.f) : 0.f; }
	float GetBuildProgress() const { return IsActive() ? 1.f : IsConstructing() ? GetHealthFraction() : 0.f; }
	bool IsAttackableBy(int32 InTeam) const { return (InTeam == 0 || InTeam == 1) && (AttackableMask & (1 << InTeam)) != 0; }
	bool IsBuildableBy(int32 InTeam) const { return (InTeam == 0 || InTeam == 1) && (BuildableMask & (1 << InTeam)) != 0; }
	void SetNetworkFlags(bool bAttackableByRed, bool bAttackableByBlue, bool bBuildableByRed, bool bBuildableByBlue);
	/** Cut off from its team's core: it gives no power, isn't built any further and loses its health. True: it has just become so. */
	bool SetSevered(bool bNow);
	bool IsSevered() const { return bSevered; }
	/** Server: health that it loses by nobody's hand. */
	void Drain(float Amount);
	/** Last time damage was taken (HUD flashing). */
	float GetLastDamageTime() const { return LastDamageTime; }
	/** Floor location of the node (actor location). */
	FVector GetFloorLocation() const { return GetActorLocation(); }
	/** Point bots and turrets aim at. */
	FVector GetAimPoint() const;
	/** Radius of the touch pad / solid part. */
	float GetPadRadius() const { return bIsCore ? 380.f : bMapPlace ? 330.f : 230.f; }
	float GetSolidRadius() const { return bIsCore ? (bMapPlace ? 390.f : 190.f) : bMapPlace ? 180.f : 85.f; }
	/** Where the beams of its links end, and the place of its health meter. */
	FVector GetLinkPoint() const;
	FVector GetMeterPoint() const;

	const TArray<TObjectPtr<AArenaONS_PowerNode>>& GetLinks() const { return Links; }
	void AddLink(AArenaONS_PowerNode* Other);
	void RemoveLink(AArenaONS_PowerNode* Other) { Links.Remove(Other); }
	/** Where a shot or a projectile meets the energy sphere or the shield on its way (0 .. 1), as ArenaHitBoxes::Find. */
	bool FindShot(const FVector& From, const FVector& To, const FVector& Extent, double& OutTime, FVector& OutNormal) const;
	void ClearLinks() { Links.Reset(); }
	bool IsLinkedTo(const AArenaONS_PowerNode* Other) const { return Links.Contains(Other); }
	/** ONSPowerCore.PowerCoreDisabled: no link leads to it, so it isn't there. */
	bool IsUnused() const { return bUnused; }
	void UpdateUse();

	/** Server: start construction for a team (touch). */
	bool StartConstruction(int32 InTeam, AController* By);
	/** Server: reset to the round start state (neutral node / full core of CoreTeam). */
	void ResetNode(int32 InCoreTeam);
	/** Server, test harness only (-ONSTestCore): make the node active for a team at once. */
	void ForceOwner(int32 InTeam);
	/** A link beam of that team mends it; Mend: by so much, false: there is nothing to mend (ONSPowerCore.HealDamage). */
	bool CanMend(int32 ByTeam) const { return !bIsCore && (ByTeam == 0 || ByTeam == 1) && State != EArenaONS_NodeState::Neutral && Team == ByTeam; }
	bool Mend(int32 Amount, AController* Healer);
	/** What each attacker has taken of its health, as shares of all of it: they are paid by that when it is lost (GameObjective.Scorers). */
	const TArray<TPair<TWeakObjectPtr<AController>, float>>& GetShares() const { return Shares; }

	/**
	 * Watching a UT2004 server (Net/UE2NetWorld.h): the server's ONSPowerCore state. No local construction, touch or
	 * damage from then on. bDamaged: the server's health went down (HUD flashing). NewStage: what it shows and plays of it, as
	 * ONSPowerCore.PostNetReceive does.
	 */
	void SetNetState(EArenaONS_NodeState NewState, int32 NewTeam, float NewHealth, float NewMaxHealth, bool bDamaged, EArenaONS_Stage NewStage);
	EArenaONS_Stage GetStage() const { return Stage; }
	/** ONSPowerCore.bUnderAttack: for five seconds after the last damage. */
	bool IsUnderAttack() const;
	AController* GetLastAttacker() const { return LastAttacker.Get(); }
	/** The server's word on it. */
	void SetUnderAttack(bool bNow) { bNetUnderAttack = bNow; }
	bool IsNetDriven() const { return bNetDriven; }
	/** (for tests) */
	void SetHealth(float NewHealth) { Health = FMath::Clamp(NewHealth, 1.f, MaxHealth); }
	/** A script of the map hurts it (Action_DamageActor): that goes by no rule of the links. */
	void HurtByMap(float Amount);
	/** It looks as it does on a map of UT2004. */
	bool ShowsMapModel() const { return bMapModel; }
	/** The UT2004 map actor this node was made from ("ONSPowerNodeNeutral12"; empty for generated nodes). */
	FString UE2SourceName;
	/** Where a UT2004 map has the actor (its Location, which is above the floor), before the node is spawned: its model
	 *  is then built like UT2004's classes do it, in the meshes' own size. */
	void SetMapPlace(const FVector& Location, const FRotator& Rotation);
	/** Actor.SoundVolume and SoundRadius that the map gives it; below zero: those of its class. */
	void SetHum(float Volume, float Radius) { HumVolume = Volume; HumRadius = Radius; }
	bool HasMapPlace() const { return bMapPlace; }
	const FVector& GetMapPlace() const { return MapPlace; }

	virtual float TakeDamage(float DamageAmount, struct FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Spawn spots around the node (filled by the rules, server). */
	TArray<FTransform> SpawnSpots;
	/** Ring points for bots: inner (on the pad, for building) and outer (attack / defend standoff). */
	TArray<FVector> InnerPoints;
	TArray<FVector> OuterPoints;

	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> Root;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UCapsuleComponent> Solid;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> CrystalRoot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> HealthBarRoot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UPointLightComponent> Light;

protected:
	virtual void BeginPlay() override;

	void BuildModel();
	UStaticMeshComponent* AddPart(USceneComponent* Parent, UStaticMesh* Mesh, const FVector& Loc, const FRotator& Rot, const FVector& SizeCm, UMaterialInterface* Material, bool bShadow = true);
	void UpdateLook();
	void UpdateCollision();
	void SetState(EArenaONS_NodeState NewState, int32 NewTeam);
	void TickTouch();
	/** Server: its health has gone. By may be null. */
	void BreakDown(AController* By);

	/** ONSPowerCore and ONSPowerNode: PowerCoreActive, PowerCoreDestroyed and so on, each when its CoreStage is new. */
	void SetStage(EArenaONS_Stage New);
	void TickStage();
	void SyncHum();
	/** Where UT2004 has the actor: a map's Location, or about the same above our floor. */
	FVector GetPlace() const;
	/** One of the sounds of its UE2 class, by the name of the property. False: there is none, the caller plays its own. */
	bool PlayStageSound(const TCHAR* Property, float Volume, bool bCentred = false) const;
	/** ONSPowerCoreShield is there: the other team can't hurt it now. */
	bool IsShielded() const { return (Stage == EArenaONS_Stage::Active || Stage == EArenaONS_Stage::Building) && (Team == 0 || Team == 1) && !IsAttackableBy(1 - Team); }
	/** ONSPowerCoreShield.TakeDamage: somebody shoots at what can't be hurt now. */
	void HitShield(float Damage, const AController* By);
	EArenaONS_Stage Stage = EArenaONS_Stage::None;
	float StageStart = 0.f;
	/** What is left of a core (ONSPowerCore.DeadStaticMesh) is seen now. */
	bool bDead = false;
	bool bResetting = false;
	bool bNetUnderAttack = false;
	float HumVolume = -1.f;
	float HumRadius = -1.f;
	/** Whose it is, or was last. */
	int32 LookTeam = ArenaTeam::None;
	float LastHealTime = -100.f;
	float ShieldStart = -100.f;
	float ShieldDamage = 0.f;

	UFUNCTION() void OnRep_Look();

	UPROPERTY(ReplicatedUsing = OnRep_Look) int32 Team = ArenaTeam::None;
	UPROPERTY(ReplicatedUsing = OnRep_Look) EArenaONS_NodeState State = EArenaONS_NodeState::Neutral;
	UPROPERTY(Replicated) float Health = 0.f;
	UPROPERTY(Replicated) float MaxHealth = 2000.f;
	/** ConstructionTime. */
	float BuildSeconds = 30.f;
	float OwnCapacity = 0.f, OwnSeconds = 0.f;
	TArray<TPair<TWeakObjectPtr<AController>, float>> Shares;
	UPROPERTY(ReplicatedUsing = OnRep_Look) uint8 AttackableMask = 0;
	UPROPERTY(Replicated) uint8 BuildableMask = 0;
	UPROPERTY(Replicated) bool bSevered = false;
	/** When the next second of building it, or of losing health, is over. */
	float NextWorkTime = 0.f;
	UPROPERTY(Replicated) bool bIsCore = false;
	UPROPERTY(Replicated) int32 NodeIndex = 0;
	UPROPERTY(Replicated) FString NodeName;
	UPROPERTY(Replicated) TArray<TObjectPtr<AArenaONS_PowerNode>> Links;
	bool bUnused = false;
	UPROPERTY(Replicated) float LastDamageTime = -100.f;
	/** When everybody was told of an attack on it (LastAttackMessageTime). */
	float LastToldTime = -100.f;
	/** Who stands at it and can't build it: told once each time. */
	TSet<TWeakObjectPtr<const AArenaCharacter>> Refused;

	TWeakObjectPtr<UArenaRules_ONS> Rules;
	/** Driven by a UT2004 server's state (SetNetState). */
	bool bNetDriven = false;
	TWeakObjectPtr<AController> Builder;
	float NextTouchCheck = 0.f;
	float NextCoreDamageLog = 0.f;
	float AccumulatedLogDamage = 0.f;
	TWeakObjectPtr<AController> LastAttacker;

	// ---- visuals ----
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> Parts;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> TeamGlow;
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> ActiveOnly;
	UPROPERTY() TArray<TObjectPtr<USceneComponent>> Pylons;
	UPROPERTY() TArray<TObjectPtr<USceneComponent>> Rings;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> ShieldPart;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> HealthFill;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> HealthBack;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> CrystalPart;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> HealthFillMat;
	bool bModelBuilt = false;
	float VisualTime = 0.f;

	// ---- imported art (ArenaArtItems::GetOnslaughtArt); procedural parts are skipped when it is built ----
	/** Builds the imported node / core model. False = keep the procedural one. */
	bool BuildArtModel();
	void UpdateArtLook();
	bool bArtModel = false;
	/** The model of a node or core of a UT2004 map. False = its meshes are missing. */
	bool BuildMapModel();
	void UpdateMapLook();
	void TickMapModel(float DeltaSeconds);
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	bool bMapModel = false;
	UPROPERTY(Replicated) bool bMapPlace = false;
	UPROPERTY(Replicated) FVector MapPlace = FVector::ZeroVector;
	UPROPERTY(Replicated) FRotator MapTurn = FRotator::ZeroRotator;
	/** At GetPlace. */
	UPROPERTY() TObjectPtr<USceneComponent> Middle;
	/** What shots meet of the energy sphere (ONSPowerNodeEnergySphere) and of the shield, while these are there. */
	UPROPERTY() TObjectPtr<UStaticMeshComponent> SphereHit;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> ShieldHit;
	/** Actor.AmbientSound of it and of its ONSNodeHealEffect. */
	TWeakObjectPtr<class AArenaAmbientSound> Hum;
	TWeakObjectPtr<class AArenaAmbientSound> HealHum;
	/** ONSNodeHealEffect while it is healed, ONSPowerCoreBreachEffect of a core that has been destroyed. */
	TWeakObjectPtr<class AArenaEmitter> MapHeal;
	TWeakObjectPtr<class AArenaEmitter> MapBreach;
	/** The mesh of ONSPowerCore, or the base of ONSPowerNode, and its UE2 collision model. */
	UPROPERTY() TObjectPtr<UStaticMeshComponent> MapBody;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> MapBodyModel;
	UPROPERTY() TObjectPtr<AArenaMapPart> MapShield;
	/** ONSPowerCoreEnergy or ONSPowerNodeEnergySphere. */
	UPROPERTY() TObjectPtr<AArenaMapPart> MapEnergy;
	/** ONSNodeBeamRed/BlueEffect of a node or core that can be attacked, and the team it was made for. */
	UPROPERTY() TObjectPtr<class AArenaEmitter> MapBeams;
	int32 MapBeamsTeam = -1;
	/** ONSFreeRoamingEnergyEffect of a free node the viewer's team can build. */
	UPROPERTY() TObjectPtr<class AArenaEmitter> MapRoaming;
	float InducerYaw = 0.f;
	UPROPERTY() TObjectPtr<class USkeletalMeshComponent> ArtFrame;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> ArtEnergy;
	UPROPERTY() TArray<TObjectPtr<class UArenaSpriteComponent>> ArtFlares;
	FVector ArtFrameScale = FVector::OneVector;
	FVector ArtFrameLocation = FVector::ZeroVector;
	/** Frame bounds bottom below its origin (cm, at full scale). */
	float ArtFrameBottom = 0.f;
};

/** Glowing beam between two linked nodes (team coloured when both ends belong to one team). */
UCLASS()
class OPENUT2K4_API AArenaONS_PowerLink : public AActor
{
	GENERATED_BODY()

public:
	AArenaONS_PowerLink();
	void InitLink(AArenaONS_PowerNode* InA, AArenaONS_PowerNode* InB);
	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	AArenaONS_PowerNode* GetA() const { return A; }
	AArenaONS_PowerNode* GetB() const { return B; }

protected:
	UPROPERTY(Replicated) TObjectPtr<AArenaONS_PowerNode> A;
	UPROPERTY(Replicated) TObjectPtr<AArenaONS_PowerNode> B;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Beam;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> Core;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> BeamMat;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> CoreMat;
	float Time = 0.f;
	int32 LastColorKey = -100;
	/** Imported-art beam (textured quads turned to the viewer) instead of the glow cylinders. */
	UPROPERTY() TArray<TObjectPtr<class UArenaSpriteComponent>> ArtBeams;
	bool bArtTried = false;
};
