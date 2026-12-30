#pragma once

#include "CoreMinimal.h"
#include "ArenaEmitters.h"
#include "ArenaArtVehicles.generated.h"

class AActor;
class USceneComponent;
class UPoseableMeshComponent;
class USkeletalMeshComponent;
class USkeletalMesh;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USoundBase;
class UAnimSequence;
class AArenaCharacter;
enum class EArenaONS_VehicleType : uint8;
struct FArenaONS_VehicleSpec;

/**
 * Optional Onslaught vehicle art, loaded at runtime by soft path through ArenaArt (Replacements first, then the
 * local imported placeholders). Nothing is hard-referenced: when the chassis mesh of a vehicle type is missing (or
 * arena.ImportedArt is 0) the vehicle keeps its procedural model and its procedural tuning.
 *
 * The table in ArenaArtVehicles.cpp maps each of our vehicle types to a chassis skeletal mesh, team skins, wheel /
 * roller / turret bones, gun meshes attached to bones, hover-jet glow sprites, a wreck static mesh and sounds, plus
 * the collision box / suspension layout that fits that mesh. Paths only; every name players see comes from our code.
 */
namespace ArenaArtVehicles
{
	/** Which aim a gun mesh follows. */
	enum class EAim : uint8
	{
		None,    // fixed decoration
		Driver,  // driver turret (TurretYaw / TurretPitch)
		Rear     // passenger turret (RearTurretYaw / RearTurretPitch)
	};

	/** Chassis bone that follows a suspension point (wheel): moves with the spring, spins, optionally steers. */
	struct FWheel
	{
		const TCHAR* Bone = nullptr;
		int32 SuspensionIndex = 0;
		bool bSteer = false;
	};

	/** Chassis bone that only spins with the ground speed of its side (tank rollers). Side: +1 right, -1 left. */
	struct FSpinner
	{
		const TCHAR* Bone = nullptr;
		float Radius = 50.f;
		float Side = 1.f;
	};

	/** A separate skeletal mesh attached to a bone: turrets, gun pods. */
	struct FGun
	{
		const TCHAR* Mesh = nullptr;
		/** Bone on the chassis (ParentGun < 0) or on another gun mesh (ParentGun = its index). */
		const TCHAR* AttachBone = nullptr;
		int32 ParentGun = -1;
		FVector AttachOffset = FVector::ZeroVector;
		EAim Aim = EAim::None;
		const TCHAR* YawBone = nullptr;
		const TCHAR* PitchBone = nullptr;
		/** Muzzle: bone + offset in that bone's reference frame. Used for the vehicle guns listed in ServesGuns. */
		const TCHAR* MuzzleBone = nullptr;
		FVector MuzzleOffset = FVector::ZeroVector;
		/** Spread between alternating shots, along the muzzle bone's Y axis (0 = single muzzle). */
		float MuzzleSpread = 0.f;
		TArray<int32> ServesGuns;
		bool bTeamSkin = true;
	};

	/** Skins[0] of the chassis and its guns by team, where it shows one of these materials (RedSkin, BlueSkin). */
	struct FSkin
	{
		const TCHAR* Red = nullptr;
		const TCHAR* Blue = nullptr;
	};

	struct FVehicleArt
	{
		/** The class of UT2004 it looks and sounds like. */
		const TCHAR* UE2Class = nullptr;
		/** The class of its gunner's seat. */
		const TCHAR* SeatClass = nullptr;
		/** What builds it up at its bay, without the "Red" or "Blue" at the end (ONSVehicleFactory.RedBuildEffectClass). */
		const TCHAR* BuildEffect = nullptr;
		const TCHAR* Mesh = nullptr;
		/** Mesh placement relative to the vehicle's collision box centre (actor origin). */
		FVector MeshOffset = FVector::ZeroVector;
		/** DrawScale of the UE2 class. */
		float Scale = 1.f;
		TArray<FSkin> Skins;
		/** Chassis material slots that need another material (e.g. slots without one in the source). */
		TArray<TPair<int32, const TCHAR*>> SlotMaterials;
		TArray<FWheel> Wheels;
		TArray<FSpinner> Spinners;
		TArray<FGun> Guns;
		const TCHAR* Wreck = nullptr;

		// ---- sounds ("Sounds/<Pkg>/<Name>") ----
		const TCHAR* StartSound = nullptr;
		const TCHAR* StopSound = nullptr;
		const TCHAR* ExplodeSound = nullptr;
		const TCHAR* GunSound[4] = { nullptr, nullptr, nullptr, nullptr };
		/** Minimum seconds between two fire sounds per gun (long samples on rapid-fire guns). */
		float GunSoundInterval[4] = { 0.f, 0.f, 0.f, 0.f };

		// ---- tuning that fits the mesh (overrides the procedural spec) ----
		FVector HalfExtent = FVector(150.f, 85.f, 30.f);
		TArray<FVector> SuspensionPoints;
		float RestLength = 40.f;
		float RestCompression = 0.45f;
		float WheelRadius = 0.f;
		/** Turret pivots (actor space for the turret roots, turret-root space for the barrel roots). */
		FVector TurretPivot = FVector::ZeroVector;
		FVector BarrelPivot = FVector::ZeroVector;
		FVector RearTurretPivot = FVector::ZeroVector;
		FVector RearBarrelPivot = FVector::ZeroVector;
		/** Passenger seat pawn (camera anchor) relative to the rear turret root. */
		FVector RearSeatOffset = FVector(0.f, 0.f, 40.f);
		/** Fallback muzzles per gun index (same spaces as FArenaONS_GunSpec::Muzzles); empty = keep the spec's. */
		TArray<FVector> Muzzles[4];
	};

	/** Table entry for a vehicle type (whether or not its assets exist). */
	OPENUT2K4_API const FVehicleArt* Find(EArenaONS_VehicleType Type);

	/** True when art is enabled and the chassis mesh of this type loads. */
	OPENUT2K4_API bool IsAvailable(EArenaONS_VehicleType Type);

	/** Overwrite the size / suspension / camera / muzzle tuning of a spec with the art's. */
	OPENUT2K4_API void ApplyToSpec(const FVehicleArt& Art, FArenaONS_VehicleSpec& Spec);

	/** Chassis mesh of a type (nullptr if unavailable). */
	OPENUT2K4_API USkeletalMesh* LoadChassis(EArenaONS_VehicleType Type);

	/** Material for a skin slot of the given team. */
	OPENUT2K4_API UMaterialInterface* LoadSkin(const FSkin& Skin, int32 Team);

	/** SoundPitch of a vehicle class at that speed (cm/s), as its Tick sets it. */
	OPENUT2K4_API uint8 GetEnginePitch(const FString& UE2Class, double Speed);

	/** One-shot sound by relative path (nullptr if missing). */
	OPENUT2K4_API USoundBase* LoadSound(const TCHAR* Path);

	/** How that character sits in a vehicle (Vehicle.DriveAnim). Null: its model has no animations at all. */
	OPENUT2K4_API UAnimSequence* FindDrivingAnim(const AArenaCharacter& Who);
}

/** The model of who sits in a vehicle or mans a gun of our own games, in UT2004's driving pose (Vehicle.AttachDriver, StartDriving). */
USTRUCT()
struct OPENUT2K4_API FArenaRider
{
	GENERATED_BODY()

	/** Seats him so far from At, or from that bone of it (cm along its axes). Null: nobody is to be seen. */
	void Show(const AArenaCharacter* Who, USceneComponent* At = nullptr, FName Bone = NAME_None, const FVector& Offset = FVector::ZeroVector, const FRotator& Turn = FRotator::ZeroRotator);
	/** Where his model is. Not set: nobody is to be seen. */
	TOptional<FTransform> GetPlace() const;
	/** Where he sits (his Location in UT2004), if he is to be seen. */
	TOptional<FVector> GetSeat() const;

private:
	UPROPERTY() TObjectPtr<USkeletalMeshComponent> Body;
	TWeakObjectPtr<const AArenaCharacter> Sits;
};

/** Per-frame inputs of the bone rig. */
struct FArenaVehicleArtPose
{
	/** Per suspension point: wheel centre offset along the hull's up axis from the reference pose (cm). */
	TArray<float> WheelOffsets;
	float SteerDegrees = 0.f;
	/** Accumulated wheel rotation (degrees). */
	float WheelSpin = 0.f;
	/** Forward speed (cm/s) and yaw rate (deg/s) of the hull, for rollers. */
	float ForwardSpeed = 0.f;
	float YawRate = 0.f;
	float TurretYaw = 0.f;
	float TurretPitch = 0.f;
	float RearTurretYaw = 180.f;
	float RearTurretPitch = 0.f;
	float DeltaSeconds = 0.f;
};

/**
 * Runtime model built from an FVehicleArt: a poseable chassis, gun meshes on its bones, the engine
 * sound and who is to be seen in it. Bones are posed directly (no animation blueprint needed).
 */
USTRUCT()
struct OPENUT2K4_API FArenaVehicleArtRig
{
	GENERATED_BODY()

	UPROPERTY() TObjectPtr<UPoseableMeshComponent> Chassis;
	UPROPERTY() TArray<TObjectPtr<UPoseableMeshComponent>> Guns;
	/** Its driver and its gunner. */
	UPROPERTY() FArenaRider Riders[2];

	const ArenaArtVehicles::FVehicleArt* Art = nullptr;

	bool IsValid() const { return Chassis != nullptr && Art != nullptr; }

	/** Builds the components under Parent (the vehicle's visual root). False (and nothing built) if the mesh is missing. */
	bool Build(AActor* Owner, USceneComponent* Parent, EArenaONS_VehicleType Type, int32 Team);
	void SetTeam(int32 Team);
	void UpdatePose(const FArenaVehicleArtPose& Pose);
	/** The engine's sound, at that speed (cm/s). */
	void UpdateEngine(bool bRunning, double Speed);
	/** Who sits there (0: its driver, 1: its gunner; null: nobody), to be seen where the class of the seat shows him (bDrawDriverInTP, DrivePos). */
	void SetRider(int32 Seat, const AArenaCharacter* Who);
	/** World muzzle of a vehicle gun from the gun meshes, if one serves it. Shot alternates between barrels. */
	bool GetMuzzle(int32 GunIndex, int32 Shot, FVector& OutLocation) const;
	/** The gun mesh that serves a vehicle gun, null without. */
	UPoseableMeshComponent* GetGun(int32 GunIndex) const;
	/** Current world transform of the chassis mesh (for the wreck). */
	FTransform GetChassisTransform() const;

private:
	void PoseBone(UPoseableMeshComponent* Mesh, int32 BoneIndex, const FTransform& ComponentSpace, TMap<int32, FTransform>& Posed) const;
	FTransform GetRefComponentSpace(const UPoseableMeshComponent* Mesh, int32 BoneIndex) const;

	int32 SkinTeam = -2;
	TWeakObjectPtr<AArenaAmbientSound> EngineHum;
	struct FPlace
	{
		bool bKnown = false, bShows = false;
		FVector Offset = FVector::ZeroVector;
		FRotator Turn = FRotator::ZeroRotator;
		FName Bone;
	};
	FPlace Places[2];
	TArray<int32> WheelBones;
	TArray<int32> SpinnerBones;
	TArray<int32> GunYawBones;
	TArray<int32> GunPitchBones;
	float RollerSpin[2] = { 0.f, 0.f };
};
