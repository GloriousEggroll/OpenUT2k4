#pragma once

#include "CoreMinimal.h"
#include "ArenaUE2Looks.h"
#include "Components/ActorComponent.h"
#include "ArenaWeaponEffects.generated.h"

class AArenaCharacter;
class AArenaEmitter;
class AArenaWeapon;
class USceneComponent;
class USkeletalMeshComponent;
class UMaterialInterface;
class UStaticMeshComponent;
struct FArenaAnimNotify;
struct FArenaUE2ActorDesc;

/**
 * What flashes, smokes, shines and flies about the muzzle of a UT2004 weapon, as the weapon's own scripts have it.
 *
 * In first person a fire mode keeps one emitter for its flash and one for its smoke (WeaponFire.InitEffects), and every shot starts
 * some more of their particles. Which classes these are, which bone of the gun carries them and how that bone is turned with a shot
 * is read from the scripts of the weapon (FRules), so that a mod's weapon follows its own. An animation of the gun can bring more of
 * them (AnimNotify_Effect), which last as long as their particles. They are drawn with the gun and like it
 * (UArenaViewEffects): with its field of view, before everything in the world, and not at all while the gun is not drawn.
 *
 * The others see the effects of its attachment (WeaponAttachment.ThirdPersonEffects) on the gun in the player's hand
 * (UArenaHeldEffects). Those of the stock attachments are here; a mod's own run as script (Net/UE2NetScriptVisuals.h).
 *
 * Without the player's packages there is none of this, and the weapons show flashes of ours (AArenaWeapon::SpawnViewMuzzleFlash).
 */
namespace ArenaWeaponEffects
{
	/** What a fire mode (a WeaponFire class) does about its effects. */
	struct FMode
	{
		/** The class and those it extends, without their packages. */
		TArray<FName> Chain;
		/** FlashEmitterClass, SmokeEmitterClass ("Pkg.Class"; empty: none). */
		FString Flash, Smoke;
		/** BeamEffectClass of a mode that shoots shock beams or holds a link gun's (ArenaBeams). */
		FString Beam;
		/** The kinds of damage it does, and does to heads (InstantFire.DamageType, SniperFire.DamageTypeHeadShot). */
		FString Damage, HeadDamage;
		/** The bone or tag of the gun that carries them (AttachToBone in InitEffects); none: they are at Weapon.GetEffectStart. */
		FName FlashBone, SmokeBone;
		/** SetBoneRotation in FlashMuzzleFlash: a shot turns this bone like that, or by chance about its X axis. */
		FName TurnBone;
		TOptional<FRotator> Turn;
		/** A flash that no bone carries stands like the gun (DrawMuzzleFlash sets its rotation). */
		bool bLikeGun = false;
		/** It has no flash of its own but starts the first mode's (BioChargedFire, FlakAltFire). */
		bool bFirstModes = false;
		/** FireSound, if a shot of it plays that (empty: it hums, or has none), and what a link gun plays instead while others are linked to it. */
		FString Sound, LinkedSound;
		/**
		 * What its owner hums meanwhile (Pawn.AmbientSound), and how loud (SoundVolume): a minigun that shoots, and while its barrels only turn; a link
		 * gun's beam with 0 to 3 others that feed it; a shield that charges, or is up.
		 */
		TArray<FString> Hums;
		FString Winding;
		uint8 HumVolume = 0;
		/** MinigunFire.WindUpTime: so long its barrels take to their full speed, and back. */
		float WindUp = 0.f;
		/** TransientSoundVolume, TransientSoundRadius: those of WeaponFire. */
		float SoundVolume = 0.5f, SoundRadius = 400.f;
		/** A shot is followed by the sound of the gun that charges again (SniperFire.PlayFiring). */
		bool bCharges = false;
		/** bFireOnRelease: the gun cannot be put down while its button is held. */
		bool bOnRelease = false;
		/** bModeExclusive: while it is firing the other mode doesn't start, and that shoots after this one's reload. */
		bool bExclusive = true;
		/** So long before the end of its reload it can be started, and so long after that it shoots (a minigun winds up). */
		float PreFireTime = 0.f;
		int32 AmmoPerFire = 1;

		bool IsA(const TCHAR* Class) const { return Chain.Contains(FName(Class)); }
	};

	/** What an attachment class (what the others see of a weapon) does about its effects. */
	struct FHeldRules
	{
		FString Class;
		TArray<FName> Chain;
		/** Its own light, which xWeaponAttachment.WeaponLight turns on for a moment, and the modes that do so. */
		FArenaUE2Light Light;
		bool bLit[2] = { false, false };
		/** A mod's that has a ThirdPersonEffects of its own: that shows the rest where it runs (Net/UE2NetScriptHUD). */
		bool bOwnCode = false;
		/** It is held as a big gun, and which of its modes shoot so fast that the body shakes all the time (xWeaponAttachment.bHeavy, bRapidFire, bAltRapidFire). */
		bool bHeavy = false, bRapid[2] = { false, false };

		bool IsA(const TCHAR* Name) const { return Chain.Contains(FName(Name)); }
	};

	/** What a weapon class does about its effects. */
	struct FRules
	{
		FString Class;
		TArray<FName> Chain;
		FMode Modes[2];
		/** EffectOffset, SmallEffectOffset (units): Weapon.GetEffectStart. */
		FVector Offset = FVector::ZeroVector, SmallOffset = FVector::ZeroVector;
		/** A mod's GetEffectStart of its own, which we do not run: its shots start where its flash is. */
		bool bOwnStart = false;
		/** The gun's own light, which shines instead of the attachment's in first person. */
		FArenaUE2Light Light;
		/** AttachmentClass. */
		FString Attachment;
		/** What BringUp plays. */
		FString SelectSound;
		/** ShockRifle.EffectColor. */
		FColor Energy = FColor::Black;
		/** MinReloadPct: a gun that has just shot is put down when this share of its reload is over. */
		float MinReload = 0.5f;
		/** OutOfAmmo takes the best other weapon (not the AVRiL's, the grenade launcher's). */
		bool bChangesWhenEmpty = false;

		bool IsA(const TCHAR* Name) const { return Chain.Contains(FName(Name)); }
		FString Describe() const;
	};
	/** The rules of a weapon class ("XWeapons.ShockRifle"), read once; null without its package. */
	OPENUT2K4_API const FRules* FindRules(const FString& WeaponClass);
	/** Those of one of our weapons: of the UT2004 class it is, or of the mod's it stands in for. */
	OPENUT2K4_API const FRules* FindRules(const AArenaWeapon& Weapon);
	OPENUT2K4_API const FHeldRules* FindHeldRules(const FString& AttachmentClass);
	/** Projectile.MyDamageType of a class; empty without its package. */
	OPENUT2K4_API FString FindDamageType(const FString& ProjectileClass);
	/** LinkFire.LinkScale: how much more so many linked players make of a link gun's shots. */
	OPENUT2K4_API double LinkScale(int32 Links);
	/** What the flash of a link gun's beam looks like (LinkFire.UpdateLinkColor, LinkBeamEffect.Tick). Color: 1 red, 2 blue. */
	OPENUT2K4_API FString LinkBeamSkin(int32 Links, int32 Color);

	/** A shot of a mode, for whoever sees the weapon now. False when there are no effects of UT2004's to show. */
	OPENUT2K4_API bool Fire(AArenaWeapon& Weapon, uint8 Mode);
	/**
	 * What shows the way of an instant shot that ends at End: the tracers of a minigun, and nothing for the others. False when the
	 * caller has to draw it: the beams, and without UT2004's effects.
	 */
	OPENUT2K4_API bool Trace(const AArenaWeapon& Weapon, uint8 Mode, const FVector& End);
	/** A bolt of the lightning gun: NewLightningBolt, or ChildLightningBolt, which goes on from what that hit. False without them. */
	OPENUT2K4_API bool Bolt(UWorld* World, const FString& Class, const FVector& From, const FVector& To, const FRotator& Rotation);
	/** Where it starts for whoever sees the weapon now. */
	OPENUT2K4_API FVector GetBoltStart(const AArenaWeapon& Weapon);
	/** The same with the gun in a player's hand (NewLightningBolt.PostNetBeginPlay); false when nobody has seen that right now. */
	OPENUT2K4_API bool GetHeldBoltStart(const AArenaCharacter& Pawn, FVector& Start);
	/** xWeaponAttachment.WeaponLight: a component shines for 0.15 s. */
	OPENUT2K4_API void StartLight(const FArenaUE2Light& Light, USceneComponent& On);
	/** Loads the classes of the stock weapons' effects. */
	OPENUT2K4_API void Preload();
}

/** An emitter that a gun has, for as long as the gun exists. */
struct FArenaGunEmitter
{
	/**
	 * It, and the same once more: on the second of two guns (AssaultRifle.RenderDualOverlay), and in the world. UT2004 draws an
	 * emitter that no bone carries by itself (Canvas.DrawActor), and if it is not bHidden the world draws it too, with its own field
	 * of view.
	 */
	TWeakObjectPtr<AArenaEmitter> Emitter, Twin, InWorld;
	FString Class;
	/** The bone or socket of the gun that carries it; none: at Weapon.GetEffectStart. */
	FName Carrier;
	/** RelativeLocation (units of the gun, which its DrawScale changes) and RelativeRotation. */
	FVector Offset = FVector::ZeroVector;
	FRotator Own = FRotator::ZeroRotator;
	/** How the last shot turned the bone. */
	FRotator Turn = FRotator::ZeroRotator;
	/**
	 * What its Trigger does: starts particles (xEmitter classes with mNumPerFlash), lets rings flow for 0.2 s (ForceRing), smokes less
	 * and less (MuzzleSmoke), pauses or goes on (xEmitter's own), triggers its emitters (Emitter).
	 */
	enum class ETrigger : uint8 { Particles, Ring, Smoke, Pause, Emitters };
	ETrigger Trigger = ETrigger::Particles;
	int32 PerShot = 1;
	/** Particles per second, those of a ring, and when it ends (world seconds). */
	double Rate = 0.0, RingRate = 16.0, RingEnd = -1.0;
	bool bPaused = false;

	/** Reads what its class says. */
	void SetClass(const FString& InClass, const FArenaUE2ActorDesc& Desc);
	/** Where it is on a gun. */
	FTransform PlaceOn(const USkeletalMeshComponent& Gun) const;
	/** A bone of the gun turns: like that, or by chance about its X axis. */
	void TurnBone(const USkeletalMeshComponent& Gun, FName Bone, const TOptional<FRotator>& To = {});
	/** Its Trigger. */
	void Fire(double Now);
	/** What becomes less with time. */
	void Advance(double Now, double DeltaSeconds);
	void SetRate(double PerSecond);
	void Destroy();

	template <typename F>
	void ForEach(F&& Do) const
	{
		for (const TWeakObjectPtr<AArenaEmitter>* E : { &Emitter, &Twin, &InWorld })
		{
			if (AArenaEmitter* Valid = E->Get())
			{
				Do(*Valid);
			}
		}
	}
};

/** The bullets of a minigun that are seen flying (MinigunAttachment.UpdateTracer). */
struct FArenaTracers
{
	TWeakObjectPtr<AArenaEmitter> Emitter;
	double Last = -1.0;

	/** A shot of a mode, of a gun with that attachment class: now and then it shows. */
	void Shoot(UWorld* World, const FString& Attachment, uint8 Mode, const FVector& Start, const FVector& End);
	void Destroy();
};

/** The shield of a shield gun: XWeapons.ShieldEffect in the own view, ShieldEffect3rd and its kin around the others. */
USTRUCT()
struct FArenaShield
{
	GENERATED_BODY()

	UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> Mesh;

	/** Makes what a class shows, hidden at first. */
	void Make(AActor& Owner, const FString& Class);
	void Destroy();
	/** It took a hit: for a moment it shows its other skin (Flash). */
	void Hit(double Now) { HitEnd = Now + 0.2; }
	/** In UT2004's size, times Size. */
	void Show(const FVector& Location, const FRotator& Rotation, double Size = 1.0);
	void Hide();
	/** AimedAttachment: around a player at a place, by where the body and the view point to (UE2 units). */
	FTransform PlaceAround(const FVector& Center, float Yaw, uint8 ViewPitch) const;

private:
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> Skins;
	FVector Scale = FVector::OneVector, BaseOffset = FVector::ZeroVector, AimedOffset = FVector::ZeroVector;
	double DownwardBias = 0.0;
	double HitEnd = -1.0;
	int32 Shown = INDEX_NONE;
};

/** The effects on a weapon seen in first person. They run after everything has moved, the camera too. */
UCLASS()
class OPENUT2K4_API UArenaViewEffects : public UActorComponent
{
	GENERATED_BODY()

public:
	UArenaViewEffects();

	/** A shot of a mode (WeaponFire.FlashMuzzleFlash, StartMuzzleSmoke). */
	void Fire(uint8 Mode);
	/** The shield took a hit (ShieldEffect.Flash). */
	void HitShield();
	/** Another animation of the gun starts, or the same once more. */
	void AnimationStarts(bool bLastEnded);
	FArenaTracers Tracers;
	/** Weapon.GetEffectStart in the world. */
	FVector GetEffectStart() const;
	/** Where a bolt of the lightning gun starts (SniperFire.DoTrace). */
	FVector GetBoltStart() const;
	/** How far from the eye (cm) its effects reach, as far as they belong to the gun. */
	double GetReach() const { return Reach; }
	/** arena.UE2ViewEffects. */
	FString Describe() const;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void OnRegister() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	struct FItem : FArenaGunEmitter
	{
		/** It stands like the gun, or as it stood when it was made, and turns by itself (degrees per second, PHYS_Rotating). */
		bool bLikeGun = true;
		FRotator Stand = FRotator::ZeroRotator, Turning = FRotator::ZeroRotator;
		/** Of one that an animation brought: the name by which another notify ends it. */
		FName Tag;
	};
	FItem Flash[2], Smoke[2];
	/** ShieldCharge of the shield gun, LightningCharge of the lightning gun. */
	FItem Charge;
	/** ShellSpewer of the minigun. */
	FItem Shells;
	/** What animations brought (AnimNotify_Effect). */
	TArray<FItem> Brought;
	/** How the shots turned the bones of the gun. */
	TMap<FName, FRotator> Turns;
	/** How far the animation of the gun has been followed (seconds). */
	float Followed = -1.f;
	UPROPERTY() FArenaShield Shield;

	const ArenaWeaponEffects::FRules* Rules = nullptr;
	bool bMade = false;
	double Reach = 0.0;
	/** Of two assault rifles, the second one threw the last grenade (AssaultRifle.bFireLeft). */
	bool bSecondThrew = false;

	AArenaWeapon* GetWeapon() const;
	void Make();
	/** The energy that a shock rifle shows (ShockRifle.RenderOverlays, SuperShockRifle.RenderOverlays). */
	void ShowEnergy() const;
	void MakeItem(FItem& Item, const FString& Class, FName Bone, bool bLikeGun);
	AArenaEmitter* Spawn(const FString& Class, bool bInView, const AArenaEmitter* Like = nullptr, float MaxLife = 0.f, TOptional<float> DrawScale = {});
	/** Does what the animation of the gun has come by since. */
	void FollowAnimation(bool bToEnd = false);
	void Notify(const FArenaAnimNotify& Its);
	template <typename F>
	void ForEachItem(F&& Do)
	{
		for (FItem* Item : { &Flash[0], &Flash[1], &Smoke[0], &Smoke[1], &Charge, &Shells })
		{
			Do(*Item);
		}
		for (FItem& Item : Brought)
		{
			Do(Item);
		}
	}
	enum class EGuns : uint8 { First, Second, Both };
	/** Puts an item where it belongs, and shows it with the gun or not. */
	void Place(FItem& Item, bool bWithGun, bool bInWorld, EGuns Guns = EGuns::First);
	/** ShieldFire's charge, in first person while it is held. */
	bool UpdateShieldCharge();
	void PlaceShield(bool bSeen);
	/** How many times farther from the eye something at a place is drawn so that the gun covers it. */
	double GetDepth(const FVector& Place) const;
};

/** The effects on the weapon in the hands of a player, as the others see them. */
UCLASS()
class OPENUT2K4_API UArenaHeldEffects : public UActorComponent
{
	GENERATED_BODY()

public:
	UArenaHeldEffects();

	/**
	 * WeaponAttachment.ThirdPersonEffects of a stock attachment class, or of the stock class that a mod's extends. Links:
	 * LinkAttachment.Links. bOnlyLight: the rest runs as the mod's own script.
	 */
	void Fire(const FString& Attachment, uint8 Mode, int32 Links = 0, bool bOnlyLight = false);
	/** A minigun's bullet flies there. */
	void Tracer(const FString& Attachment, uint8 Mode, const FVector& End);
	/** The link gun's beam starts there in this frame (LinkBeamEffect.Tick). Color: LinkColor (1 red, 2 blue, else by the links). */
	void HoldBeam(const FVector& Start, int32 Links, int32 Color);
	/** The shield of a shield gun is up or not. Its: XWeapons.ShieldEffect3rd or what a team has of it, or a mod's. */
	void HoldShield(const FString& Its, bool bUp);
	/** The class of the shield of a team. */
	static FString ShieldOf(int32 Team);
	/** The shield took a hit (ShieldEffect3rd.Flash): sparks, which its owner sees too. */
	void HitShield();
	/** The effects of this pawn's gun, made when they are needed first. */
	static UArenaHeldEffects* Of(AArenaCharacter* Pawn);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	struct FItem : FArenaGunEmitter
	{
		bool bOnSecond = false;
		/** ClassicSniperAttachment: it is no part of the gun but stays where the shot has put it. */
		bool bStays = false;
		/** mSizeRange of its class (cm). */
		FVector SizeMin = FVector::ZeroVector, SizeMax = FVector::ZeroVector;
	};
	TArray<FItem> Items;
	FArenaTracers Tracers;
	/** The attachment class they belong to. */
	FString Class;
	/** LinkBeamEffect.MuzFlash, and the frame in which the beam was held last. */
	TWeakObjectPtr<AArenaEmitter> BeamFlash;
	FVector BeamSizeMin = FVector::ZeroVector, BeamSizeMax = FVector::ZeroVector;
	uint64 BeamFrame = 0;
	UPROPERTY() FArenaShield Shield;
	FString ShieldClass;
	bool bShieldUp = false;
	/** ShieldEffect3rd.Sparks. */
	TWeakObjectPtr<AArenaEmitter> ShieldSparks;

	AArenaCharacter* GetPawn() const;
	FTransform PlaceShield() const;
	void Clear();
	/** The emitter of a class on a bone of the gun, made when it is needed first. */
	FItem* Find(const FString& EmitterClass, FName Bone, bool bOnSecond = false, TOptional<float> DrawScale = {});
	/** Starts one more of its particles, with the bone that carries it turned by chance. */
	FItem* Flash(const FString& EmitterClass, FName Bone, FName TurnBone = NAME_None, bool bOnSecond = false);
	void Place(FItem& Item);
};
