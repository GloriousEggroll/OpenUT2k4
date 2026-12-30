#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ArenaPickup.generated.h"

class USphereComponent;
class UStaticMeshComponent;
class UPointLightComponent;
class AArenaCharacter;
class AArenaWeapon;

UENUM(BlueprintType)
enum class EArenaPickupType : uint8
{
	HealthVial,      // +5 up to 199
	HealthPack,      // +25 up to 100
	SuperHealth,     // +100 up to 199
	ShieldSmall,     // +50 shield
	ShieldLarge,     // +100 shield
	DoubleDamage,
	Adrenaline,      // +2 adrenaline
	Weapon,          // WeaponClass, stays (weapon stay rules)
	Ammo             // ammo for WeaponClass
};

/**
 * What UT2004 shows at a pickup (map.json "pickups"[].item, Convert/ArenaConvLevel.cpp Item): the pickup class's own
 * mesh, where it is and how it turns. Items hover still over their base; only those with PHYS_Rotating spin, all in step.
 */
struct OPENUT2K4_API FArenaPickupItem
{
	FString Mesh;
	TArray<FString> Skins;
	/** DrawScale x DrawScale3D. */
	FVector Scale = FVector::OneVector;
	FVector PrePivot = FVector::ZeroVector;
	/** The item's Location and Rotation in the world. */
	FVector Place = FVector::ZeroVector;
	FRotator Rotation = FRotator::ZeroRotator;
	/** Degrees per second (RotationRate.Yaw). */
	float Spin = 0.f;
	uint8 Glow = 0;
	bool bUnlit = false;
	/** How far it is seen (cm, 0: from everywhere; ArenaUE2World::IsTooFar). */
	float CullDistance = 0.f;
	/** One of the weapons hanging at a weapon locker. */
	bool bLocker = false;
	/** The collision cylinder around Place. */
	float Radius = 0.f, HalfHeight = 0.f;

	bool IsSet() const { return !Mesh.IsEmpty(); }
	/** Gives a component its mesh and skins. False: the mesh isn't there. */
	bool Dress(class UStaticMeshComponent& Comp) const;
	/** From an entry of "pickups"; not set when the map was converted without items. */
	static FArenaPickupItem Read(const TSharedPtr<class FJsonObject>& Pickup);
};

/**
 * Generic floating pickup with a procedural model, respawn timer and bot desirability.
 * Spawn with SpawnActorDeferred, call Setup(), then FinishSpawning (or call Setup before BeginPlay).
 */
UCLASS()
class OPENUT2K4_API AArenaPickup : public AActor
{
	GENERATED_BODY()

public:
	AArenaPickup();

	void Setup(EArenaPickupType InType, TSubclassOf<AArenaWeapon> InWeaponClass = nullptr);
	/** UT2004's pickup class that it stands for ("XPickups.HealthPack"); empty: there is none. */
	const FString& GetUE2Class() const;
	/** Whether the item sits on a pickup base / charger (imported maps know this; otherwise it depends on the type). */
	void SetOnBase(bool bOnBase);

	/** Shows exactly what UT2004 has there instead of our own floating model (when its mesh can be loaded). */
	void SetItem(const FArenaPickupItem& InItem);
	/** An item of a base with bDelayedSpawn (shields, UDamage, super health, Redeemer): it only appears some time after the match has started. */
	void DelaySpawn();
	const FArenaPickupItem& GetItem() const { return Item; }
	/** Where the item is (the actor itself floats a fixed height above the floor). */
	FVector GetItemLocation() const { return Item.IsSet() ? Item.Place : GetActorLocation(); }

	EArenaPickupType GetPickupType() const { return PickupType; }
	TSubclassOf<AArenaWeapon> GetWeaponClass() const { return WeaponClass; }
	bool IsAvailable() const { return bAvailable; }
	/** Seconds until available again (0 if available). */
	float GetRespawnRemaining() const;
	/** 0..1+ how much this bot would like this item right now (0 = useless). */
	float GetBotDesire(const AArenaCharacter* Bot) const;
	FString GetDisplayName() const;
	/**
	 * Watching a UT2004 server (Net/UE2NetWorld.h): the server's state of this item. Shown / hidden only; no local
	 * respawn timer runs afterwards.
	 */
	void SetNetAvailable(bool bNewAvailable);
	/** Net play: a mod pickup's own StaticMesh in place of our item mesh, fitted to its size. */
	void SetNetItemMesh(class UStaticMesh* Mesh);
	/** Net play: a mod pickup's PrePivot (cm, unscaled): its item is drawn at -PrePivot in the item's own frame. */
	void SetNetItemOffset(const FVector& Offset);

	UPROPERTY(VisibleAnywhere) TObjectPtr<USphereComponent> Trigger;
	UPROPERTY(VisibleAnywhere) TObjectPtr<USceneComponent> ModelRoot;
	UPROPERTY(VisibleAnywhere) TObjectPtr<UPointLightComponent> Light;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	UFUNCTION() void OnOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	/** Whether that one may take it where it is now (Pickup.ValidTouch). */
	virtual bool CanBeTouchedBy(const AArenaCharacter& Character) const { return true; }
	/** A weapon goes to that character, or to the one it has already. False: it can't use it. */
	virtual bool GiveWeaponTo(AArenaCharacter& Character, bool bWeaponStay);
	/** Pickup.StartSleeping: what was dropped doesn't come again. */
	virtual bool IsGoneOnceTaken() const { return false; }
	/** Apply to character. Returns true if consumed. */
	bool GiveTo(AArenaCharacter* Character);
	void SetAvailable(bool bNewAvailable);
	void BuildModel();
	/** The mesh of Item at its place. */
	bool BuildItem();
	/** Turns Item to where it is by now. */
	void TurnItem();
	float GetRespawnTime() const;

	/** Re-test characters already standing in the trigger (after respawn). */
	void CheckOverlappingCharacters();
	/** Adds one shape to the procedural model under ModelRoot. */
	UStaticMeshComponent* AddModelPart(class UStaticMesh* Mesh, const FVector& Location, const FRotator& Rotation, const FVector& SizeCm, class UMaterialInterface* Material);

	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> ModelParts;
	/** Imported pickup base (stays when the item is taken). */
	UPROPERTY() TObjectPtr<UStaticMeshComponent> BaseMesh;
	bool bModelBuilt = false;
	/** SetNetItemOffset: what was added to the item's place. */
	FVector NetItemOffset = FVector::ZeroVector;
	/** The imported item mesh replaced the procedural parts (AddModelPart adds nothing). */
	bool bArtModel = false;
	/** -1 = by type, 0 = no base, 1 = base. */
	int8 BaseHint = -1;
	FArenaPickupItem Item;

	EArenaPickupType PickupType = EArenaPickupType::HealthPack;
	UPROPERTY() TSubclassOf<AArenaWeapon> WeaponClass;
	mutable FString UE2Class;
	bool bAvailable = true;
	float RespawnAt = 0.f;
	/** DelaySpawn, before the match (Pickup.uc state WaitingForMatch). */
	bool bWaitingForMatch = false;
	float BobPhase = 0.f;
};
