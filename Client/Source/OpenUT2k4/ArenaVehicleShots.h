#pragma once

#include "CoreMinimal.h"
#include "ArenaProjectile.h"
#include "ArenaVehicleShots.generated.h"

class AArenaONS_Vehicle;
class UStaticMeshComponent;
struct FArenaVehicleGun;

/** What an SPMA's driver sees and aims by while its camera is out, whoever's game it is. Places in cm. */
namespace ArenaMortar
{
	struct FMark
	{
		FVector At = FVector::ZeroVector;
		/** The camera sees it, so it may be shot at. */
		bool bCanHit = false;
		/** How long a shell is on its way (s). */
		double Flight = 0.0;
	};
	/** Where a shell comes down that leaves the barrel there with that much power (0-1) (ONSArtilleryCannon.PredictTarget). */
	FMark Predict(const AActor& Vehicle, const FArenaVehicleGun& Gun, double Power, const FVector& Muzzle, const FVector& Way, const FVector& Eye);
	/** How much power it has at first, with its camera there (NotifyDeployed). */
	float FirstPower(const AActor& Vehicle, const FVector& Eye);
	/** Where one looks from (ONSMortarCamera.SpecialCalcView, as from behind). */
	FVector GetView(const AActor& Camera, const FRotator& Look);
	/** How far up one may look (ONSArtillery.LimitPitch). */
	FRotator LimitLook(const FRotator& Look);
}

/** A Cicada's rocket (ONSDualACRocket): it is thrown out to one side, then its motor starts, and it flies in a spiral to a place, or to one after the other. */
UCLASS()
class OPENUT2K4_API AArenaVolleyRocket : public AArenaProjectile
{
	GENERATED_BODY()

public:
	/** What its gun tells it (ONSDualACSideGun.SpawnProjectile): places in cm. */
	struct FWay
	{
		FVector Velocity = FVector::ZeroVector, Target = FVector::ZeroVector;
		/** Then it flies there, after so many seconds. */
		TOptional<FVector> Second;
		float SwitchTime = 0.5f;
		/** How far from its axis it starts to turn (0: as its class says), and how near it has to be to fly straight (cm). */
		float FromAxis = 0.f, KillRange = 0.f;
	};
	static AArenaVolleyRocket* Launch(AArenaONS_Vehicle& Vehicle, const FArenaProjectileParams& Params, const FTransform& From, AController* By, float DamageScale, const FWay& Way);

	virtual void Tick(float DeltaSeconds) override;

	const FWay& GetWay() const { return Its; }
	bool IsFinal() const { return bFinal; }
	/** The axis that it turns about, and whether that is clockwise. */
	const FVector& GetAxis() const { return Axis; }
	const FVector& GetAxisOrigin() const { return Origin; }
	bool IsClockwise() const { return bClockwise; }

private:
	enum class EState : uint8 { Thrown, Spirals, Homes };
	void StartMotor();
	void StartSpiral();
	void Spiral();
	void Home();

	FWay Its;
	EState State = EState::Thrown;
	bool bFinal = true, bClockwise = false;
	FVector Axis = FVector::ForwardVector, Origin = FVector::ZeroVector, First = FVector::ZeroVector;
	/** UE2's units. */
	FVector Accel = FVector::ZeroVector;
	float Inward = 0.f, Desired = 0.f;
	double Next = 0.0, Motor = 0.0;
	FCollisionResponseContainer Meets;
};

/** The ball of a Paladin (ONSShockTankProjectile): it always goes off as a shock combo, and at its own vehicle's shield it blasts all about that. */
UCLASS()
class OPENUT2K4_API AArenaTankBall : public AArenaProjectile
{
	GENERATED_BODY()

public:
	virtual void Explode(const FVector& HitLocation, const FVector& HitNormal, AActor* DirectHitActor, bool bWall = false) override;

protected:
	virtual void BeginPlay() override;
};

/** What the belly gun of a Cicada throws out for a missile to follow (ONSDecoy). It harms only a vehicle that it runs into. */
UCLASS()
class OPENUT2K4_API AArenaDecoy : public AArenaProjectile
{
	GENERATED_BODY()

public:
	virtual void Explode(const FVector& HitLocation, const FVector& HitNormal, AActor* DirectHitActor, bool bWall = false) override;
	/** The newest one of that vehicle that is near enough to that missile (ONSDualAttackCraft.VerifyLock, CheckRange). */
	static AArenaDecoy* Find(const AArenaONS_Vehicle& Vehicle, const AActor& Missile);

protected:
	virtual void OnCollisionHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit) override;
	virtual void OnCollisionOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult) override;
	virtual void LifeSpanExpired() override;
};

/** A shell of the SPMA (ONSMortarShell): it goes off in the air when somebody shoots it or its time is up, and one that a camera guides splits into five. */
UCLASS()
class OPENUT2K4_API AArenaMortarShell : public AArenaProjectile
{
	GENERATED_BODY()

public:
	/** It splits so many seconds from now (StartTimer). */
	void SplitIn(float Seconds);
	/** ExplodeInAir */
	virtual void AirBurst();
	virtual void TakeProjectileDamage(AController* DamageInstigator, bool bShockBeam) override;
	virtual bool IsHurtByBlasts() const override { return true; }
	virtual void Tick(float DeltaSeconds) override;

protected:
	virtual void BeginPlay() override;
	virtual void OnCollisionOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult) override;
	virtual void LifeSpanExpired() override;
	bool IsFoe(const AController* Who) const;

private:
	void Split();
	FTimerHandle SplitTimer;
};

/** The camera that an SPMA shoots up (ONSMortarCamera). Once it is told to it stays where it is, and its driver sees through it where the shells will come down. */
UCLASS()
class OPENUT2K4_API AArenaMortarCamera : public AArenaMortarShell
{
	GENERATED_BODY()

public:
	/** Whose it is. */
	void Belong(AArenaONS_Vehicle& Vehicle, int32 InGun);
	void Deploy();
	bool IsDeployed() const { return bDeployed; }
	bool IsShotDown() const { return bShotDown; }
	void ShotDown();
	/** Where it stays (RealLocation), and whose team's it is. */
	const FVector& GetStay() const { return Stay; }
	int32 GetCameraTeam() const { return Team; }
	/** A bot's camera: how high what he shoots at is (TargetZ). */
	double TargetZ = 0.0;

	virtual void AirBurst() override;
	virtual void Explode(const FVector& HitLocation, const FVector& HitNormal, AActor* DirectHitActor, bool bWall = false) override;
	virtual void TakeProjectileDamage(AController* DamageInstigator, bool bShockBeam) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void CalcCamera(float DeltaTime, struct FMinimalViewInfo& OutResult) override;

protected:
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void AddValues(UArenaScriptEffects::FActor& Its) const override;

private:
	void LetGo();
	/** A bot's camera stops where it sees what he shoots at (ONSMortarCamera.Tick). */
	void DeployForBot(AActor& Target);
	TWeakObjectPtr<AArenaONS_Vehicle> Vehicle;
	int32 Gun = 0, Team = 0;
	bool bDeployed = false, bShotDown = false;
	FVector Stay = FVector::ZeroVector;
	double Since = 0.0, NextWords = 0.0, NextCall = 0.0, Highest = -1.e30, Share = 1.0;
	/** What marks the place where the shells would come down, for its driver (ONSMortarTargetBeam). */
	int32 Marker = 0;
	TArray<TWeakObjectPtr<AActor>> Thrusters;
	TWeakObjectPtr<class AArenaAmbientSound> Hum;
};

/** The shield before a Paladin (ONSShockTankShield): shots and projectiles stop there, and take from what it can still hold. */
UCLASS()
class OPENUT2K4_API AArenaVehicleShield : public AActor
{
	GENERATED_BODY()

public:
	AArenaVehicleShield();
	static AArenaVehicleShield* Make(AArenaONS_Vehicle& Vehicle, int32 Gun, USceneComponent& On);
	void Raise(bool bUp);
	bool IsUp() const { return bUp; }
	int32 GetGun() const { return Gun; }
	AArenaONS_Vehicle* GetVehicle() const { return Vehicle.Get(); }
	/** Its CollisionRadius (cm), which counts for blasts. */
	float GetSize() const { return Size; }
	/** Something that goes from there to there meets it (TraceThisActor). */
	bool IsBetween(const FVector& From, const FVector& To) const;
	virtual float TakeDamage(float DamageAmount, struct FDamageEvent const& DamageEvent, AController* EventInstigator, AActor* DamageCauser) override;

	UPROPERTY(VisibleAnywhere) TObjectPtr<UStaticMeshComponent> Wall;

private:
	TWeakObjectPtr<AArenaONS_Vehicle> Vehicle;
	int32 Gun = 0;
	bool bUp = false;
	float Size = 0.f;
};
