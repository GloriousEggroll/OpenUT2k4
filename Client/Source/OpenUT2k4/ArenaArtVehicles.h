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
enum class EArenaONS_DriveMode : uint8;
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
	/** Chassis bone that follows a suspension point (wheel): moves with the spring, spins, optionally steers. */
	struct FWheel
	{
		const TCHAR* Bone = nullptr;
		int32 SuspensionIndex = 0;
		/** 1, -1: it turns with the steering, or against it. */
		int32 Steers = 0;
	};

	/** Chassis bone that only spins with the ground speed of its side (tank rollers). Side: +1 right, -1 left. */
	struct FSpinner
	{
		const TCHAR* Bone = nullptr;
		float Radius = 50.f;
		float Side = 1.f;
	};

	/** A gun on a bone of the chassis, as its class says (ArenaVehicleGuns; FitGuns). */
	struct FGun
	{
		FString Mesh;
		FName AttachBone;
		float Scale = 1.f;
		FName YawBone, PitchBone;
		/** Its Skins[0] by team as its own class says (RedSkin, BlueSkin), for a vehicle that is not in the table. */
		FString TeamSkins[2];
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
		/** One that has been read from its class (FindType): what it is called there. */
		FString Name;
		/** ... and how it moves. */
		EArenaONS_DriveMode Mode{};
		/** What builds it up at its bay, without the "Red" or "Blue" at the end (ONSVehicleFactory.RedBuildEffectClass). */
		const TCHAR* BuildEffect = nullptr;
		const TCHAR* Mesh = nullptr;
		/** Mesh placement relative to the vehicle's collision box centre (actor origin). */
		FVector MeshOffset = FVector::ZeroVector;
		/** DrawScale of the UE2 class. */
		float Scale = 1.f;
		TArray<FSkin> Skins;
		/** Of one that has been read from its class: its Skins (materials of UT2004), and Skins[0] by team. */
		TArray<FString> OwnSkins;
		FString TeamSkins[2];
		/** Chassis material slots that need another material (e.g. slots without one in the source). */
		TArray<TPair<int32, const TCHAR*>> SlotMaterials;
		TArray<FWheel> Wheels;
		TArray<FSpinner> Spinners;
		/** In the order of FArenaVehicleArms::Guns. */
		TArray<FGun> Guns;
		const TCHAR* Wreck = nullptr;

		// ---- sounds ("Sounds/<Pkg>/<Name>") ----
		const TCHAR* StartSound = nullptr;
		const TCHAR* StopSound = nullptr;
		const TCHAR* ExplodeSound = nullptr;

		// ---- tuning that fits the mesh (overrides the procedural spec) ----
		FVector HalfExtent = FVector(150.f, 85.f, 30.f);
		/** What it is for the world: the boxes of its mesh (Find). The first is the middle of the actor. */
		TArray<FBox> Hull;
		TArray<FVector> SuspensionPoints;
		float RestLength = 40.f;
		float RestCompression = 0.45f;
		float WheelRadius = 0.f;
	};

	/** Table entry for a vehicle type (whether or not its assets exist). */
	OPENUT2K4_API const FVehicleArt* Find(EArenaONS_VehicleType Type);

	/**
	 * Our type for a class of UT2004's vehicles ("OnslaughtBP.ONSArtillery"). One that is not in the table is read from its class and gets
	 * a type of its own, from EArenaONS_VehicleType::Num on. Not set: there is no such class or no mesh of it, or it moves by no rules that we know.
	 */
	OPENUT2K4_API TOptional<EArenaONS_VehicleType> FindType(const FString& UE2Class);

	/** True when art is enabled and the chassis mesh of this type loads. */
	OPENUT2K4_API bool IsAvailable(EArenaONS_VehicleType Type);

	/** Overwrite the size / suspension / camera tuning of a spec with the art's. */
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
	/** Whether whose view is that of what he sits in does not see him (Actor.bOwnerNoSee). */
	void HideFromHimself(bool bNow);
	/** Where his model is. Not set: nobody is to be seen. */
	TOptional<FTransform> GetPlace() const;
	/** Where he sits (his Location in UT2004), if he is to be seen. */
	TOptional<FVector> GetSeat() const;
	/** The middle of his head (Pawn.IsHeadShot), if he is to be seen. */
	TOptional<FVector> GetHead() const;

private:
	UPROPERTY() TObjectPtr<USkeletalMeshComponent> Body;
	TWeakObjectPtr<const AArenaCharacter> Sits;
};

/** Per-frame inputs of the bone rig. */
struct FArenaVehicleArtPose
{
	/** Per suspension point: wheel centre offset along the hull's up axis from the reference pose (cm). */
	TArray<float> WheelOffsets;
	/** How far each has rolled (degrees); empty: all of them as WheelSpin says. */
	TArray<float> WheelSpins;
	float SteerDegrees = 0.f;
	/** Accumulated wheel rotation (degrees). */
	float WheelSpin = 0.f;
	/** Forward speed (cm/s) and yaw rate (deg/s) of the hull, for rollers. */
	float ForwardSpeed = 0.f;
	float YawRate = 0.f;
	/** Forwards, backwards or neither (-1..1), as its driver wants it. */
	int32 Thrust = 0;
	/** Where each of its guns points (yaw and pitch in degrees, in the gun's own frame). */
	TArray<FVector2D> Aims;
	/** The animation that each of them is in (null: none), since how long. */
	TArray<TPair<const TCHAR*, float>> GunAnims;
	/** The animation that its own bones are in (all but its wheels), since how long, and the bones that have broken off with what hangs on them. */
	const TCHAR* Anim = nullptr;
	float AnimTime = 0.f;
	TArray<FName, TInlineAllocator<2>> Lost;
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
	/** Who sits in each of its seats, the driver first. */
	UPROPERTY() TArray<FArenaRider> Riders;

	const ArenaArtVehicles::FVehicleArt* Art = nullptr;

	bool IsValid() const { return Chassis != nullptr && Art != nullptr; }

	/** Builds the components under Parent (the vehicle's visual root). False (and nothing built) if the mesh is missing. */
	bool Build(AActor* Owner, USceneComponent* Parent, EArenaONS_VehicleType Type, int32 Team);
	void SetTeam(int32 Team);
	void UpdatePose(const FArenaVehicleArtPose& Pose);
	/** The engine's sound, at that speed (cm/s). */
	void UpdateEngine(bool bRunning, double Speed);
	/** Who sits there (0: its driver; null: nobody), to be seen where the class of the seat shows him (bDrawDriverInTP, DrivePos). */
	void SetRider(int32 Seat, const AArenaCharacter* Who);
	/** What shows a gun, null without. */
	UPoseableMeshComponent* GetGun(int32 Gun) const { return Guns.IsValidIndex(Gun) ? Guns[Gun].Get() : nullptr; }
	/** Current world transform of the chassis mesh (for the wreck). */
	FTransform GetChassisTransform() const;
	/** Where a bone of the chassis is in the pose that it is stored in, before its scale (cm). */
	TOptional<FVector> GetBonePlace(FName Bone) const;
	/** SVehicleWheel.WheelPosition (UT2004 units, before DrawScale): so far from the wheel's bone (BoneOffset), along the bone's own axes and in the measure of its mesh. */
	FVector GetWheelPlace(FName Bone, const FVector& Offset) const;

private:
	void PoseBone(UPoseableMeshComponent* Mesh, int32 BoneIndex, const FTransform& ComponentSpace, TMap<int32, FTransform>& Posed, const TArray<FTransform>* Base = nullptr) const;
	void PoseMoving(const FArenaVehicleArtPose& Pose, TMap<int32, FTransform>& Posed);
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
	TArray<FPlace> Places;
	TArray<int32> WheelBones;
	/** What the wheels hang on (SVehicleWheel.SupportBoneName): the axis that it turns about and how far from it the wheel is (SupportPivotDistance), in its rest pose. */
	struct FStrut
	{
		int32 Bone = INDEX_NONE;
		FVector Axis = FVector::ZeroVector;
		double Arm = 0.0;
	};
	TArray<FStrut> Struts;
	/** ONSDualAttackCraft.Tick: its engines tilt, its fans turn, and its rudder shows where it turns to (degrees). */
	struct FMoving
	{
		int32 Engines = INDEX_NONE, Fans[2] = { INDEX_NONE, INDEX_NONE }, Rudder = INDEX_NONE;
		int32 Thrust = 0, LastYaw = 0;
		double Pitch = 0.0, WantPitch = 0.0, PitchTime = 0.0, Fan = 0.0, FanRate = 0.0, Tail = 0.0, WantTail = 0.0, TailTime = 0.0;
	};
	FMoving Moving;
	TArray<int32> SpinnerBones;
	TArray<int32> GunYawBones;
	TArray<int32> GunPitchBones;
	float RollerSpin[2] = { 0.f, 0.f };
};
