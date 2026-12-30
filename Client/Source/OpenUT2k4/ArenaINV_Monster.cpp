#include "ArenaINV_Monster.h"
#include "OpenUT2k4.h"
#include "ArenaArt.h"
#include "ArenaAssets.h"
#include "ArenaCharacterMovement.h"
#include "ArenaDamage.h"
#include "ArenaEmitters.h"
#include "ArenaHitBoxes.h"
#include "ArenaINV_MonsterController.h"
#include "ArenaPawnAnim.h"
#include "ArenaProjectile.h"
#include "ArenaRagdoll.h"
#include "ArenaRuntimeContent.h"
#include "ArenaRuntimeSkeletal.h"
#include "ArenaScriptEffects.h"
#include "ArenaSounds.h"
#include "ArenaSPData.h"
#include "ArenaUE2World.h"
#include "UScript/UScriptBridge.h"
#include "UScript/UScriptRuntime.h"
#include "Algo/Find.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Sound/SoundBase.h"
#include "Engine/World.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "Misc/CommandLine.h"

// =============================================================================================
// Roster data
// =============================================================================================

namespace ArenaINV
{
	constexpr double UnitCm = ArenaUE2World::Scale;

	/** What the class of UT2004 says. */
	static void ReadClass(FArenaINVMonsterDef& D)
	{
		const auto Num = [&D](const TCHAR* Property, float& Out)
		{
			const FString Its = ArenaSP::GetStockValue(D.UE2Class, Property);
			Out = Its.IsEmpty() ? Out : FCString::Atof(*Its);
		};
		const auto Flag = [&D](const TCHAR* Property, bool& Out)
		{
			const FString Its = ArenaSP::GetStockValue(D.UE2Class, Property);
			Out = Its.IsEmpty() ? Out : Its.ToBool();
		};
		float Points = float(D.Points);
		Num(TEXT("Health"), D.Health);
		Num(TEXT("CollisionRadius"), D.Radius);
		Num(TEXT("CollisionHeight"), D.Height);
		Num(TEXT("GroundSpeed"), D.GroundSpeed);
		Num(TEXT("AirSpeed"), D.AirSpeed);
		Num(TEXT("AccelRate"), D.AccelRate);
		Num(TEXT("JumpZ"), D.JumpZ);
		Num(TEXT("Mass"), D.Mass);
		Num(TEXT("BaseEyeHeight"), D.EyeHeight);
		Num(TEXT("MeleeRange"), D.MeleeRange);
		Num(TEXT("ScoringValue"), Points);
		Num(TEXT("DodgeSkillAdjust"), D.DodgeSkillAdjust);
		Num(TEXT("TransientSoundVolume"), D.SoundVolume);
		Num(TEXT("TransientSoundRadius"), D.SoundRadius);
		Flag(TEXT("bCanFly"), D.bCanFly);
		Flag(TEXT("bTryToWalk"), D.bTryToWalk);
		Flag(TEXT("bBoss"), D.bBoss);
		Flag(TEXT("bMeleeFighter"), D.bMeleeFighter);
		Flag(TEXT("bCanStrafe"), D.bCanStrafe);
		Flag(TEXT("bAlwaysStrafe"), D.bAlwaysStrafe);
		Flag(TEXT("bCanDodge"), D.bCanDodge);
		D.Points = FMath::RoundToInt32(Points);
		D.bFlying = D.bCanFly && !D.bTryToWalk;
		// (what moves through the level is a capsule, which can't be flatter than it is wide, and is narrow enough for the ways of our bots)
		D.CapsuleRadius = float(FMath::Min(D.Radius * UnitCm, D.Height < D.Radius ? FMath::Max(D.Height * UnitCm, 38.0) : 64.0));
		D.CapsuleRadius = FMath::Min(D.CapsuleRadius, 64.f);
		D.CapsuleHalfHeight = FMath::Max(float(D.Height * UnitCm), D.CapsuleRadius);
	}

	static TArray<FArenaINVMonsterDef> BuildDefs()
	{
		using K = EArenaINVKind;
		struct FRow
		{
			const TCHAR* Name;
			const TCHAR* Class;
			K Kind;
			float Health, Radius, Height, Ground, Air, Range;
			int32 Points;
			const TCHAR* Mesh;
			const TCHAR* Skin;
			const TCHAR* Melee;
			FLinearColor Body, Glow;
		};
		const FLinearColor Ochre(0.55f, 0.42f, 0.10f), Amber(1.f, 0.75f, 0.05f), Soot(0.12f, 0.11f, 0.10f), Ember(1.f, 0.35f, 0.02f), Plum(0.22f, 0.10f, 0.30f), Pink(1.f, 0.15f, 0.8f);
		const FRow Rows[] = {
			{ TEXT("Gnashling"), TEXT("SkaarjPupae"), K::Pupae, 60, 28, 12, 300, 440, 25, 1, TEXT("Pupae1"), nullptr, TEXT("Gnash"), FLinearColor(0.32f, 0.40f, 0.16f), FLinearColor(0.55f, 1.f, 0.1f) },
			{ TEXT("Razorwing"), TEXT("Razorfly"), K::Razorfly, 35, 18, 11, 440, 300, 40, 1, TEXT("FlyM"), nullptr, TEXT("Razor Bite"), FLinearColor(0.20f, 0.23f, 0.27f), FLinearColor(0.1f, 0.9f, 1.f) },
			{ TEXT("Skyray"), TEXT("Manta"), K::Manta, 100, 25, 12, 440, 400, 200, 1, TEXT("Manta1"), nullptr, TEXT("Tail Sting"), FLinearColor(0.25f, 0.2f, 0.3f), FLinearColor(0.9f, 0.3f, 1.f) },
			{ TEXT("Sputterpod"), TEXT("Krall"), K::Krall, 100, 25, 44, 440, 440, 90, 2, TEXT("KrallM"), nullptr, TEXT("Krall Staff"), Ochre, Amber },
			{ TEXT("Elite Sputterpod"), TEXT("EliteKrall"), K::Krall, 100, 25, 44, 440, 440, 90, 3, TEXT("KrallM"), TEXT("ekrall"), TEXT("Krall Staff"), Ochre, Amber },
			{ TEXT("Whirrsting"), TEXT("Gasbag"), K::Gasbag, 150, 47, 36, 440, 330, 90, 4, TEXT("GasBagM"), nullptr, TEXT("Gas Punch"), FLinearColor(0.45f, 0.38f, 0.30f), FLinearColor(1.f, 0.45f, 0.1f) },
			{ TEXT("Slagbrute"), TEXT("Brute"), K::Brute, 220, 47, 52, 150, 440, 80, 5, TEXT("Brute1"), nullptr, TEXT("Brute Fist"), Soot, Ember },
			{ TEXT("Slagtitan"), TEXT("Behemoth"), K::Behemoth, 260, 47, 52, 150, 440, 80, 6, TEXT("Brute1"), TEXT("jBrute2"), TEXT("Brute Fist"), Soot, Ember },
			{ TEXT("Vaultfang"), TEXT("Skaarj"), K::Skaarj, 150, 25, 44, 440, 440, 60, 6, TEXT("Skaarjw"), nullptr, TEXT("Skaarj Claws"), Plum, Pink },
			{ TEXT("Frost Vaultfang"), TEXT("IceSkaarj"), K::Skaarj, 150, 25, 44, 440, 440, 60, 6, TEXT("Skaarjw"), TEXT("Skaarjw2"), TEXT("Skaarj Claws"), Plum, Pink },
			{ TEXT("Ember Vaultfang"), TEXT("FireSkaarj"), K::Skaarj, 150, 25, 44, 440, 440, 60, 7, TEXT("Skaarjw"), TEXT("Skaarjw3"), TEXT("Skaarj Claws"), Plum, Pink },
			{ TEXT("Cindermaw"), TEXT("WarLord"), K::WarLord, 500, 47, 78, 400, 500, 80, 10, TEXT("WarlordM"), nullptr, TEXT("Warlord Strike"), FLinearColor(0.07f, 0.03f, 0.03f), FLinearColor(1.f, 0.22f, 0.02f) } };
		static_assert(UE_ARRAY_COUNT(Rows) == int32(EArenaINVMonsterType::Count));

		// (the texts live as long as the game)
		static TArray<TUniquePtr<FString>> Texts;
		const auto Keep = [](FString&& Text) { return **Texts.Add_GetRef(MakeUnique<FString>(MoveTemp(Text))); };
		TArray<FArenaINVMonsterDef> L;
		for (const FRow& Row : Rows)
		{
			FArenaINVMonsterDef& D = L.AddDefaulted_GetRef();
			D.Name = Row.Name;
			D.UE2Class = Keep(FString(TEXT("SkaarjPack.")) + Row.Class);
			D.Kind = Row.Kind;
			D.Health = Row.Health;
			D.Radius = Row.Radius;
			D.Height = Row.Height;
			D.GroundSpeed = Row.Ground;
			D.AirSpeed = Row.Air;
			D.MeleeRange = Row.Range;
			D.Points = Row.Points;
			D.MeleeName = Row.Melee;
			D.BodyColor = Row.Body;
			D.GlowColor = Row.Glow;
			D.bCanFly = Row.Kind == K::Razorfly || Row.Kind == K::Manta || Row.Kind == K::Gasbag || Row.Kind == K::WarLord;
			D.bTryToWalk = D.bBoss = Row.Kind == K::WarLord;
			D.bMeleeFighter = Row.Kind != K::Gasbag && Row.Kind != K::WarLord;
			D.bCanStrafe = Row.Kind != K::Krall && Row.Kind != K::Brute && Row.Kind != K::Manta;
			D.bAlwaysStrafe = Row.Kind == K::Pupae || Row.Kind == K::Razorfly;
			D.bCanDodge = Row.Kind != K::Brute && Row.Kind != K::Behemoth && Row.Kind != K::Razorfly && Row.Kind != K::Manta;
			D.Visual.Mesh = Keep(FString(TEXT("SkeletalMeshes/SkaarjPack_rc/")) + Row.Mesh);
			D.Visual.AnimPrefix = Keep(FString(TEXT("Animations/SkaarjPack_rc/")) + Row.Mesh + TEXT("_"));
			D.Visual.Skins[0] = Row.Skin ? Keep(FString(TEXT("SkaarjPackSkins/Skins_")) + Row.Skin) : nullptr;
			D.Visual.Skins[1] = Row.Kind == K::Krall ? D.Visual.Skins[0] : nullptr;
			ReadClass(D);
		}

		// Monster.AmmunitionClass.ProjectileClass, GetFireStart (a Krall's is that close to its middle) and FireSound
		struct FShot { EArenaINVMonsterType Of; const TCHAR* Class; FVector From; float Speed, Damage, Radius, Size; const TCHAR* Style; const TCHAR* Name; const TCHAR* Sound; };
		using T = EArenaINVMonsterType;
		const auto Sized = [&L](T Of, const FVector& Ahead, double Up = 0.0) { const FArenaINVMonsterDef& D = L[int32(Of)]; return Ahead * D.Radius + FVector(0.0, 0.0, Up * D.Height); };
		const FVector Arm(1.0, 0.7, 0.4), Claw(0.9, 0.9, 0.0), Staff(0.9, -0.5, 0.0);
		const TCHAR* const Bolt = TEXT("WeaponSounds.ShockRifle.ShockRifleAltFire"), * const Rocket = TEXT("WeaponSounds.RocketLauncher.RocketLauncherFire");
		const FShot Shots[] = {
			{ T::Sputterpod, TEXT("SkaarjPack.KrallBolt"), Staff, 900, 20, 0, 10, TEXT("KrallBolt"), TEXT("Krall Bolt"), Bolt },
			{ T::SputterpodElite, TEXT("SkaarjPack.EliteKrallBolt"), Staff, 900, 25, 0, 10, TEXT("EliteKrallBolt"), TEXT("Krall Bolt"), Bolt },
			{ T::Whirrsting, TEXT("SkaarjPack.GasbagBelch"), FVector(0.5, 0.0, 0.0), 700, 30, 60, 22, TEXT("GasbagBelch"), TEXT("Belch"), TEXT("SkaarjPack_rc.Gasbag.yell3g") },
			{ T::Slagbrute, TEXT("SkaarjPack.BruteRocket"), Sized(T::Slagbrute, Arm), 750, 55, 180, 14, TEXT("Rocket"), TEXT("Brute Rocket"), Rocket },
			{ T::Slagtitan, TEXT("SkaarjPack.BruteRocket"), Sized(T::Slagtitan, Arm), 750, 55, 180, 14, TEXT("Rocket"), TEXT("Brute Rocket"), Rocket },
			{ T::Vaultfang, TEXT("SkaarjPack.SkaarjProjectile"), Sized(T::Vaultfang, Claw, 0.4), 1000, 30, 150, 12, TEXT("SkaarjBolt"), TEXT("Skaarj Bolt"), nullptr },
			{ T::FrostFang, TEXT("SkaarjPack.IceSkaarjProjectile"), Sized(T::FrostFang, Claw, 0.4), 1250, 25, 150, 12, TEXT("IceSkaarjBolt"), TEXT("Skaarj Bolt"), nullptr },
			{ T::EmberFang, TEXT("SkaarjPack.FireSkaarjProjectile"), Sized(T::EmberFang, Claw, 0.4), 900, 45, 200, 12, TEXT("FireSkaarjBolt"), TEXT("Skaarj Bolt"), nullptr },
			{ T::Cindermaw, TEXT("SkaarjPack.WarlordRocket"), Sized(T::Cindermaw, FVector(0.5, -0.5, 0.5)), 900, 70, 200, 18, TEXT("Rocket"), TEXT("Warlord Rocket"), Rocket } };
		for (const FShot& Its : Shots)
		{
			FArenaINVShot& S = L[int32(Its.Of)].Shot;
			S.UE2Class = Its.Class;
			S.From = Its.From;
			S.Speed = float(Its.Speed * UnitCm);
			S.Damage = Its.Damage;
			S.DamageRadius = float(Its.Radius * UnitCm);
			S.Size = Its.Size;
			S.Style = Its.Style;
			S.Name = Its.Name;
			S.Sound = Its.Sound;
			S.bSeeks = Its.Of == T::Cindermaw;
		}
		return L;
	}

	const FArenaINVMonsterDef& GetMonsterDef(EArenaINVMonsterType Type)
	{
		static const TArray<FArenaINVMonsterDef> Defs = BuildDefs();
		const int32 Index = FMath::Clamp(static_cast<int32>(Type), 0, Defs.Num() - 1);
		return Defs[Index];
	}

	void Preload(UWorld& World)
	{
		// (one that is made and goes at once has loaded all it needs)
		const FTransform Away(FVector(0.0, 0.0, -900000.0));
		for (int32 i = 0; i < int32(EArenaINVMonsterType::Count); ++i)
		{
			AArenaINV_Monster* const M = World.SpawnActorDeferred<AArenaINV_Monster>(AArenaINV_Monster::StaticClass(), Away, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
			if (!M)
			{
				return;
			}
			M->InitMonster(EArenaINVMonsterType(i));
			M->FinishSpawning(Away);
			if (UArenaScriptEffects* const Effects = IsValid(M) ? UArenaScriptEffects::Get(M) : nullptr)
			{
				Effects->GetPawn(*M);
			}
			M->Destroy();
		}
	}

	FWave GetWave(int32 Wave)
	{
		// Invasion.MonsterClass[16] and Invasion.Waves[16] (WaveMask: bits into MonsterClass, WaveMaxMonsters, WaveDuration, WaveDifficulty)
		using T = EArenaINVMonsterType;
		static const T MonsterClass[16] = { T::Gnashling, T::Razorwing, T::Skyray, T::Sputterpod, T::SputterpodElite, T::Whirrsting, T::Slagbrute,
			T::Vaultfang, T::Slagtitan, T::FrostFang, T::EmberFang, T::Cindermaw, T::Gnashling, T::Gnashling, T::Razorwing, T::Razorwing };
		struct FRow { int32 Mask, Most; float Seconds, Skill; };
		static const FRow Rows[NumWaves] = { { 20491, 16, 90, 0.f }, { 60, 12, 90, 0.f }, { 105, 12, 90, 0.f }, { 186, 12, 90, 0.5f }, { 225, 12, 90, 0.5f }, { 966, 12, 90, 0.5f },
			{ 4771, 12, 120, 1.f }, { 917, 12, 120, 1.f }, { 1689, 12, 120, 1.f }, { 18260, 12, 120, 1.f }, { 14340, 12, 180, 1.5f }, { 4021, 12, 180, 1.5f }, { 3729, 12, 180, 1.5f },
			{ 3972, 12, 180, 2.f }, { 3712, 12, 180, 2.f }, { 2048, 8, 255, 2.f } };
		const FRow Row = Wave > NumWaves ? FRow{ 2048 + FMath::RandHelper(2047), 15, 180, 3.f } : Rows[FMath::Max(Wave, 1) - 1];
		FWave Its;
		for (int32 Bit = 0; Bit < 16; ++Bit)
		{
			if (Row.Mask & (1 << Bit))
			{
				Its.Types.Add(MonsterClass[Bit]);
			}
		}
		Its.MaxMonsters = Row.Most;
		Its.Seconds = Row.Seconds;
		Its.Skill = Row.Skill;
		return Its;
	}
}

// =============================================================================================
// AArenaINV_Monster
// =============================================================================================

namespace ArenaINVLocal
{
	using ArenaINV::UnitCm;
	constexpr int32 BaseChannel = 0;

	/** What a sequence of theirs does on its way: its AnimNotify_Script. Only for when the animations themselves are not there. */
	struct FDeed { FName Sequence, Does, AndThen; };
	const FDeed* FindDeed(FName Sequence, EArenaINVKind Kind)
	{
		static const FDeed Deeds[] = {
			{ TEXT("PistolWhip"), TEXT("WhipDamageTarget") }, { TEXT("Punch"), TEXT("WhipDamageTarget") }, { TEXT("StillFire"), TEXT("SpawnRightShot"), TEXT("SpawnLeftShot") },
			{ TEXT("WalkFire"), TEXT("SpawnRightShot"), TEXT("SpawnLeftShot") }, { TEXT("Shoot1"), TEXT("SpawnShot") }, { TEXT("Shoot3"), TEXT("SpawnShot") },
			{ TEXT("Strike1"), TEXT("StrikeDamageTarget") }, { TEXT("Strike2"), TEXT("StrikeDamageTarget") }, { TEXT("Strike3"), TEXT("StrikeDamageTarget") },
			{ TEXT("Throw"), TEXT("ThrowDamageTarget"), TEXT("ThrowTarget") }, { TEXT("Claw"), TEXT("ClawDamageTarget"), TEXT("ClawDamageTarget") },
			{ TEXT("Spin"), TEXT("SpinDamageTarget"), TEXT("SpinDamageTarget") }, { TEXT("Firing"), TEXT("SpawnTwoShots") }, { TEXT("JogFire"), TEXT("SpawnTwoShots") },
			{ TEXT("StrafeLeftFr"), TEXT("SpawnTwoShots") }, { TEXT("StrafeRightFr"), TEXT("SpawnTwoShots") }, { TEXT("TwoPunch"), TEXT("PunchDamageTarget"), TEXT("PunchDamageTarget") },
			{ TEXT("Pound"), TEXT("PoundDamageTarget") }, { TEXT("Belch"), TEXT("SpawnBelch") }, { TEXT("Fire"), TEXT("FireProjectile") },
			{ TEXT("FlyFire"), TEXT("FireProjectile"), TEXT("FireProjectile") } };
		static const FDeed SwimFire[] = { { TEXT("SwimFire"), TEXT("SpawnShot") }, { TEXT("SwimFire"), TEXT("SpawnTwoShots") } };
		if (Sequence == SwimFire[0].Sequence)
		{
			return &SwimFire[Kind == EArenaINVKind::Skaarj ? 1 : 0];
		}
		const FDeed* const Its = Algo::FindBy(Deeds, Sequence, &FDeed::Sequence);
		return Its && !(Kind == EArenaINVKind::Razorfly) ? Its : nullptr;
	}
}

AArenaINV_Monster::AArenaINV_Monster()
{
	// Monsters are driven by AArenaINV_MonsterController, possessed explicitly by the Invasion rules.
	AutoPossessAI = EAutoPossessAI::Disabled;
}

const FArenaINVMonsterDef& AArenaINV_Monster::GetDef() const
{
	return ArenaINV::GetMonsterDef(MonsterType);
}

AArenaINV_MonsterController* AArenaINV_Monster::GetMind() const
{
	return Cast<AArenaINV_MonsterController>(GetController());
}

bool AArenaINV_Monster::IsInAir() const
{
	return GetCharacterMovement()->IsFlying();
}

void AArenaINV_Monster::InitMonster(EArenaINVMonsterType InType)
{
	MonsterType = InType;
}

FVector AArenaINV_Monster::GetFeetLocation() const
{
	return GetActorLocation() - FVector(0.f, 0.f, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
}

float AArenaINV_Monster::GetHalfHeight() const
{
	return float((bLegless ? 16.0 : GetDef().Height) * ArenaINV::UnitCm);
}

float AArenaINV_Monster::GetHalfWidth() const
{
	return float(GetDef().Radius * ArenaINV::UnitCm);
}

float AArenaINV_Monster::GetGroundSpeed() const
{
	return bLegless ? 100.f : GetDef().GroundSpeed;
}

float AArenaINV_Monster::GetUE2Mass() const
{
	return GetDef().Mass;
}

double AArenaINV_Monster::GetMeshHeight() const
{
	// (xPawn.PrePivot, and what Krall.SetAnimAction makes of it)
	return (bLegless ? GetDef().Height - 16.0 : -5.0) * ArenaINV::UnitCm;
}

FString AArenaINV_Monster::GetGibGroup() const
{
	const FString Its = ArenaSP::GetStockValue(GetDef().UE2Class, TEXT("GibGroupClass"));
	return Its.IsEmpty() ? Super::GetGibGroup() : Its;
}

bool AArenaINV_Monster::IsKinOf(const AArenaINV_Monster& Other) const
{
	using K = EArenaINVKind;
	const auto Kin = [](K Kind) { return Kind == K::WarLord ? K::Skaarj : Kind == K::Behemoth ? K::Brute : Kind; };
	return Kin(GetDef().Kind) == Kin(Other.GetDef().Kind);
}

void AArenaINV_Monster::SetSpeedShare(float Share)
{
	UCharacterMovementComponent* const Move = GetCharacterMovement();
	Move->MaxWalkSpeed = float(GetGroundSpeed() * ArenaINV::UnitCm * Share);
	Move->MaxFlySpeed = float(GetDef().AirSpeed * ArenaINV::UnitCm * Share);
}

void AArenaINV_Monster::BeginPlay()
{
	const FArenaINVMonsterDef& Def = GetDef();

	// Body size and movement for this type (before the base class looks at anything).
	GetCapsuleComponent()->SetCapsuleSize(Def.CapsuleRadius, Def.CapsuleHalfHeight);
	BodyRoot->SetRelativeLocation(FVector(0.f, 0.f, -Def.CapsuleHalfHeight));
	BaseEyeHeight = float(Def.EyeHeight * ArenaINV::UnitCm);
	// Shots meet the cylinder that UT2004 has there, whatever it moves with
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Projectile, ECR_Ignore);
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Weapon, ECR_Ignore);
	Shape = ArenaHitBoxes::AttachCylinder(*GetCapsuleComponent(), FVector2D(Def.Radius, Def.Height), *this);
	if (Def.bFlying)
	{
		bStandsLow = false;
		Rise = 0.0;
	}

	UCharacterMovementComponent* const Move = GetCharacterMovement();
	SetSpeedShare(1.f);
	Move->MaxStepHeight = FMath::Min(ArenaTuning::MaxStepHeight, FMath::Max(20.f, Def.CapsuleHalfHeight * 0.8f));
	Move->bOrientRotationToMovement = false;
	Move->GetNavAgentPropertiesRef().bCanCrouch = false;
	Move->MaxAcceleration = float(Def.AccelRate * ArenaINV::UnitCm);
	Move->JumpZVelocity = FMath::Max(float(Def.JumpZ * ArenaINV::UnitCm), 600.f); // (as high as the jumps in our bots' network of ways ask for)
	if (UArenaCharacterMovement* const Its = Cast<UArenaCharacterMovement>(Move))
	{
		Its->bUE2Flying = true;
		Its->WalkingPct = 0.3f; // (Monster.WalkingPct)
	}
	if (Def.bFlying)
	{
		Move->DefaultLandMovementMode = MOVE_Flying;
	}
	// PostBeginPlay of Krall and WarLord
	bSuperAggressive = Def.Kind == EArenaINVKind::Krall && FMath::FRand() < 0.5f;
	bMeleeFighter = Def.Kind == EArenaINVKind::WarLord ? FMath::FRand() < 0.5f : Def.bMeleeFighter;

	MaxHealth = Def.Health;
	Health = MaxHealth;
	// No spawn protection for monsters (AArenaCharacter::HasSpawnProtection checks this flag).
	bFiredSinceSpawn = true;

	// The UT2004 body, else our parts go into BodyParts first: AArenaCharacter::BuildBody then skips the humanoid.
	bCustomBody = SetupImportedBody();
	if (!bCustomBody)
	{
		BuildMonsterBody();
	}

	Super::BeginPlay();

	ApplyMonsterMaterials();
	if (Def.bFlying)
	{
		Move->SetMovementMode(MOVE_Flying);
	}
	// (what is heard of it all the time)
	ArenaSounds::FHum Heard;
	Heard.Sound = ArenaSP::GetStockValue(Def.UE2Class, TEXT("AmbientSound"));
	Heard.Sound = Heard.Sound == TEXT("None") ? FString() : Heard.Sound;
	if (!Heard.Sound.IsEmpty())
	{
		Heard.Radius = FCString::Atof(*ArenaSP::GetStockValue(Def.UE2Class, TEXT("SoundRadius")));
		Heard.Volume = uint8(FMath::Clamp(FCString::Atoi(*ArenaSP::GetStockValue(Def.UE2Class, TEXT("SoundVolume"))), 0, 255));
		Heard.Pitch = uint8(FMath::Clamp(FCString::Atoi(*ArenaSP::GetStockValue(Def.UE2Class, TEXT("SoundPitch"))), 1, 255));
		SetHum(Heard);
	}
	AnimTime = FMath::FRandRange(0.f, 10.f);
}

void AArenaINV_Monster::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	ApplyMonsterMaterials();
	for (UStaticMeshComponent* Part : BodyParts)
	{
		if (Part)
		{
			Part->SetOwnerNoSee(false);
		}
	}
	if (bUsingImportedMesh)
	{
		GetMesh()->SetOwnerNoSee(false);
	}
	if (GetDef().bFlying)
	{
		GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	}
}

// ---------------------------------------------------------------------------------------------
// What it does: its class in UT2004's SkaarjPack
// ---------------------------------------------------------------------------------------------

double AArenaINV_Monster::GetRadius(const AArenaCharacter& Its)
{
	return Its.GetHalfWidth() / ArenaINV::UnitCm;
}

double AArenaINV_Monster::GetHeight(const AArenaCharacter& Its)
{
	return Its.GetHalfHeight() / ArenaINV::UnitCm;
}

void AArenaINV_Monster::Say(const FString& Sound, ArenaSounds::ESlot Slot) const
{
	if (USoundBase* const Its = Sound.IsEmpty() ? nullptr : ArenaRuntimeContent::LoadSoundByObjectPath(Sound))
	{
		ArenaSounds::Play(GetWorld(), Its, GetPlace(), GetDef().SoundVolume, GetDef().SoundRadius, 1.f, false, { this, Slot, false });
	}
}

FString AArenaINV_Monster::Pick(const TCHAR* Property, int32 Count) const
{
	return ArenaSP::GetStockValue(GetDef().UE2Class, Property, FMath::RandRange(0, Count - 1));
}

void AArenaINV_Monster::Challenge() const
{
	if (UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this))
	{
		Effects->RunPawnAsGame(*this, TEXT("PlayChallengeSound"));
	}
}

void AArenaINV_Monster::Root()
{
	bRooted = true;
	Drive = FVector::ZeroVector;
}

void AArenaINV_Monster::SetShotAnim(bool bNow)
{
	bShotAnim = bNow;
	UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
	if (FUSObject* const Its = Effects ? Effects->GetPawn(*this) : nullptr)
	{
		USValues::Put<uint32>(Its, TEXT("bShotAnim"), bNow ? 1u : 0u); // (WarLord.PlayDirectionalHit)
	}
}

void AArenaINV_Monster::Act(FName Sequence)
{
	if (bUsingImportedMesh && BodyAnim)
	{
		BodyAnim->Act(*this, Sequence);
		return;
	}
	StandInAction = Sequence;
	StandInEnd = GetWorld()->GetTimeSeconds() + 1.0;
	StandInDeeds = 0;
}

void AArenaINV_Monster::Attack(AArenaCharacter& Its)
{
	using K = EArenaINVKind;
	using EMove = AArenaINV_MonsterController::EMove;
	using ESlot = ArenaSounds::ESlot;
	AArenaINV_MonsterController* const Mind = GetMind();
	if (!Mind || IsDead())
	{
		return;
	}
	Victim = &Its;
	const FArenaINVMonsterDef& Def = GetDef();
	if (bShotAnim && Def.Kind != K::Razorfly)
	{
		return;
	}
	UCharacterMovementComponent* const Move = GetCharacterMovement();
	const FVector To = (Its.GetPlace() - GetPlace()) / ArenaINV::UnitCm;
	const double Distance = To.Size(), Both = Def.Radius + GetRadius(Its);
	const bool bNear = Distance < Def.MeleeRange + Both;
	const bool bTo = Mind->GetMove() == EMove::To, bToward = Mind->GetMove() == EMove::Toward;

	switch (Def.Kind)
	{
	case K::Behemoth:
		if (bToward)
		{
			Act(TEXT("WalkFire"));
			SetShotAnim(true);
			return;
		}
		[[fallthrough]];
	case K::Brute:
		if (bNear)
		{
			Say(TEXT("SkaarjPack_rc.Brute.pwhip1br"), ESlot::Talk);
			Act(FName(Pick(TEXT("MeleeAttack"), 4)));
		}
		else if (bTo)
		{
			return;
		}
		else
		{
			Act(TEXT("StillFire"));
		}
		Root();
		break;

	case K::WarLord:
		if (Move->IsFlying())
		{
			Act(TEXT("FlyFire"));
		}
		else if (bNear)
		{
			Root();
			Act(TEXT("Strike"));
			if (Strike(45, 45000.0))
			{
				Say(TEXT("SkaarjPack_rc.WarLord.threat1WL"), ESlot::Talk);
			}
		}
		else if (!bRooted && bToward)
		{
			Move->SetMovementMode(MOVE_Flying);
			Act(TEXT("FlyFire"));
		}
		else
		{
			Act(TEXT("Fire"));
			Root();
		}
		break;

	case K::Skaarj:
		SetShotAnim(true);
		if (Move->IsSwimming())
		{
			Act(TEXT("SwimFire"));
		}
		else if (bNear && FMath::FRand() < 0.7f)
		{
			Act(TEXT("Spin"));
			Say(TEXT("SkaarjPack_rc.Skaarj.Spin1s"), ESlot::Interact);
			Drive = To.GetSafeNormal();
		}
		else if (bNear)
		{
			Act(TEXT("Claw"));
			Say(TEXT("SkaarjPack_rc.Skaarj.Claw2s"), ESlot::Interact);
			Root();
		}
		else if (GetVelocity().IsNearlyZero(1.0))
		{
			Act(TEXT("Firing"));
			Root();
		}
		else
		{
			const FName Now = BodyAnim ? BodyAnim->GetChannel(ArenaINVLocal::BaseChannel).Name : NAME_None;
			Act(Now == TEXT("RunL") ? TEXT("StrafeLeftFr") : Now == TEXT("RunR") ? TEXT("StrafeRightFr") : TEXT("JogFire"));
		}
		return;

	case K::Krall:
		if (bLegless)
		{
			Act(TEXT("Shoot3"));
		}
		else if (Move->IsSwimming())
		{
			Act(TEXT("SwimFire"));
		}
		else if (bNear)
		{
			Say(TEXT("SkaarjPack_rc.Krall.strike1k"), ESlot::Talk);
			Act(FName(Pick(TEXT("MeleeAttack"), 5)));
		}
		else if ((bSuperAggressive && !bRooted && bToward) || bTo)
		{
			return;
		}
		else
		{
			Act(TEXT("Shoot1"));
		}
		Root();
		break;

	case K::Gasbag:
		if (bNear)
		{
			Drive = (To + FVector(0.0, 0.0, GetHeight(Its))).GetSafeNormal();
			Say(TEXT("SkaarjPack_rc.Gasbag.twopunch1g"), ESlot::Talk);
			Act(FMath::FRand() < 0.5f ? TEXT("TwoPunch") : TEXT("Pound"));
		}
		else
		{
			Act(TEXT("Belch"));
		}
		break;

	case K::Pupae:
		if (Distance > 350.0)
		{
			return;
		}
		SetShotAnim(true);
		Say(Pick(TEXT("ChallengeSound"), 4), ESlot::Interact);
		if (bNear)
		{
			Act(FMath::FRand() < 0.5f ? TEXT("Bite") : TEXT("Stab"));
			Strike(8, 0.0);
			Root();
			return;
		}
		// (lunge at enemy)
		bLunging = true;
		Act(TEXT("Lunge"));
		{
			FVector Leap = 500.0 * (To + FVector(0.0, 0.0, 0.75 * GetHeight(Its))).GetSafeNormal();
			Leap.Z += Distance > Both + 35.0 ? 0.7 * Distance : 0.0;
			Move->SetMovementMode(MOVE_Falling);
			Move->Velocity = Leap * ArenaINV::UnitCm;
		}
		return;

	case K::Razorfly:
		if (bNear)
		{
			SetShotAnim(true);
			if (BodyAnim && bUsingImportedMesh)
			{
				BodyAnim->Play(ArenaINVLocal::BaseChannel, TEXT("Shoot1"), 1.f, 0.f, false);
			}
			else
			{
				Act(TEXT("Shoot1"));
			}
			if (Strike(10, 15000.0))
			{
				Say(TEXT("SkaarjPack_rc.Razorfly.injur1rf"), ESlot::Talk);
			}
			FVector Away = 110.0 * (FMath::VRand() - To.GetSafeNormal());
			Away.Z = 70.0;
			Move->Velocity = Away.GetSafeNormal() * Def.AirSpeed * ArenaINV::UnitCm;
			Mind->FlyOff(GetPlace() + Away * ArenaINV::UnitCm);
		}
		return;

	case K::Manta:
		if (To.Z >= GetHeight(Its) || Distance > Def.MeleeRange + Both - FMath::Max(0.0, 0.7 * FVector::DotProduct(Its.GetVelocity() / ArenaINV::UnitCm, To.GetSafeNormal())))
		{
			return;
		}
		SetShotAnim(true);
		Drive = (To + FVector(0.0, 0.0, 0.8 * GetHeight(Its))).GetSafeNormal();
		bStinging = true;
		if (FMath::FRand() < 0.5f)
		{
			Act(TEXT("Sting"));
			Say(TEXT("SkaarjPack_rc.Manta.whip1m"), ESlot::Interact);
		}
		else
		{
			Act(TEXT("Whip"));
			Say(TEXT("SkaarjPack_rc.Manta.sting1m"), ESlot::Interact);
		}
		return;
	}
	SetShotAnim(true);
}

void AArenaINV_Monster::Bump(AArenaCharacter& Other)
{
	const FName Now = bUsingImportedMesh && BodyAnim ? BodyAnim->GetChannel(ArenaINVLocal::BaseChannel).Name : StandInAction;
	if (GetDef().Kind == EArenaINVKind::Pupae && bShotAnim && bLunging)
	{
		bLunging = false;
		if (Now == TEXT("Lunge"))
		{
			Strike(12, 20000.0);
		}
	}
	else if (GetDef().Kind == EArenaINVKind::Manta && bShotAnim && bStinging)
	{
		bStinging = false;
		if (Now == TEXT("Whip") || Now == TEXT("Sting"))
		{
			Strike(18, 20000.0);
		}
		// (it means to turn back as well, but the move that is under way sets its speed anew: it stays where it is)
	}
}

bool AArenaINV_Monster::Strike(int32 Damage, double Push)
{
	AArenaCharacter* const Its = Victim.Get();
	if (!Its || Its->IsDead())
	{
		return false;
	}
	const FArenaINVMonsterDef& Def = GetDef();
	const UCharacterMovementComponent* const Move = GetCharacterMovement();
	const FVector Own = GetPlace(), To = (Its->GetPlace() - Own) / ArenaINV::UnitCm;
	const double High = GetHeight(*this), Other = GetHeight(*Its);
	// (still in melee range)
	if (To.Size() > Def.MeleeRange * 1.4 + Def.Radius + GetRadius(*Its)
		|| !(Move->IsFlying() || Move->IsSwimming() || FMath::Abs(To.Z) <= FMath::Max(High, Other) + 0.5 * FMath::Min(High, Other))
		|| !AArenaINV_MonsterController::IsFree(*GetWorld(), Own, Its->GetPlace()))
	{
		return false;
	}
	FArenaHitInfo Info;
	Info.WeaponName = Def.MeleeName;
	Info.DamageType = TEXT("SkaarjPack.MeleeDamage");
	Info.Momentum = To.GetSafeNormal() * (Push / 100.0 * ArenaINV::UnitCm);
	ArenaDamage::ApplyDamage(Its, float(Damage), GetController(), this, Info);
	if (AArenaINV_MonsterController* const Mind = GetMind())
	{
		Mind->NoteStrike();
	}
	return true;
}

void AArenaINV_Monster::Launch(const FVector& Start, const FRotator& Direction)
{
	const FArenaINVMonsterDef& Def = GetDef();
	const FArenaINVShot& Shot = Def.Shot;
	const AArenaINV_MonsterController* const Mind = GetMind();
	FArenaProjectileParams P;
	P.Speed = P.MaxSpeed = Shot.Speed;
	P.Damage = Shot.Damage;
	P.DamageRadius = Shot.DamageRadius;
	P.Momentum = Shot.DamageRadius > 0.f ? 400.f : 150.f;
	P.LifeSpan = 6.f;
	P.Size = Shot.Size;
	P.Color = Def.GlowColor;
	P.WeaponName = Shot.Name;
	P.Style = Shot.Style;
	P.ExplosionSound = TEXT("S_Explosion");
	if (Shot.UE2Class && AArenaProjectile::ReadClass(Shot.UE2Class, P))
	{
		// (a Krall's bolt has a DamageRadius like every Projectile, but its Explode doesn't blow up: it hurts only whom it hits)
		P.DamageRadius = Shot.DamageRadius > 0.f ? P.DamageRadius : 0.f;
		if (Shot.bSeeks)
		{
			P.Kind = EArenaProjKind::Rocket;
			P.SeekTarget = Mind ? Mind->GetEnemy() : nullptr;
		}
	}
	if (AArenaProjectile* const Its = AArenaProjectile::Launch(P, FTransform(Direction, Start), this, GetController(), GetWorld()))
	{
		OnLaunched.Broadcast(*Its);
	}
}

FVector AArenaINV_Monster::GetFireStart(double Side) const
{
	const FRotationMatrix Axes(GetBodyRotation());
	const FVector& From = GetDef().Shot.From;
	return GetPlace() + (Axes.GetUnitAxis(EAxis::X) * From.X + Axes.GetUnitAxis(EAxis::Y) * From.Y * Side + Axes.GetUnitAxis(EAxis::Z) * From.Z) * ArenaINV::UnitCm;
}

void AArenaINV_Monster::Shoot(double Side)
{
	if (AArenaINV_MonsterController* const Mind = GetMind())
	{
		const FVector Start = GetFireStart(Side);
		FRotator Direction = Mind->AdjustAim(Start, Victim.Get());
		if (GetDef().Kind == EArenaINVKind::WarLord)
		{
			Direction.Yaw += (bRocketDir ? 3072.0 : -3072.0) * 360.0 / 65536.0;
			bRocketDir = !bRocketDir;
		}
		Launch(Start, Direction);
		Say(GetDef().Shot.Sound, ArenaSounds::ESlot::Interact);
	}
}

bool AArenaINV_Monster::Notify(FName What)
{
	using ESlot = ArenaSounds::ESlot;
	struct FBlow { FName Event; int32 Damage; double Push; const TCHAR* Sound; };
	static const FBlow Blows[] = {
		{ TEXT("WhipDamageTarget"), 35, 40000.0, TEXT("SkaarjPack_rc.Brute.pwhip1br") }, { TEXT("StrikeDamageTarget"), 20, 21000.0, TEXT("SkaarjPack_rc.Krall.hit2k") },
		{ TEXT("ThrowDamageTarget"), 30, 0.0, TEXT("SkaarjPack_rc.Krall.hit2k") }, { TEXT("SpinDamageTarget"), 20, 30000.0, TEXT("SkaarjPack_rc.Skaarj.clawhit1s") },
		{ TEXT("ClawDamageTarget"), 25, 25000.0, TEXT("SkaarjPack_rc.Skaarj.clawhit1s") }, { TEXT("PunchDamageTarget"), 25, 39000.0, TEXT("SkaarjPack_rc.Gasbag.Hit1g") },
		{ TEXT("PoundDamageTarget"), 35, 24000.0, TEXT("SkaarjPack_rc.Gasbag.Hit1g") } };
	static const FName Shots[] = { TEXT("SpawnShot"), TEXT("SpawnBelch"), TEXT("FireProjectile"), TEXT("SpawnLeftShot") };
	static const FName Right(TEXT("SpawnRightShot")), Two(TEXT("SpawnTwoShots")), Throw(TEXT("ThrowTarget"));
	if (const FBlow* const Its = Algo::FindBy(Blows, What, &FBlow::Event))
	{
		bAttackSuccess = Strike(Its->Damage, Its->Push);
		if (bAttackSuccess)
		{
			Say(Its->Sound, ESlot::Interact);
		}
		return true;
	}
	if (Algo::Find(Shots, What))
	{
		Shoot();
		return true;
	}
	if (What == Right)
	{
		Shoot(-1.0);
		return true;
	}
	if (What == Two)
	{
		if (AArenaINV_MonsterController* const Mind = GetMind())
		{
			// (the second one from the other claw, and a little to the right; nothing is heard of it but the projectiles)
			const FVector Start = GetFireStart(1.0), Y = FRotationMatrix(GetBodyRotation()).GetUnitAxis(EAxis::Y);
			FRotator Direction = Mind->AdjustAim(Start, Victim.Get());
			Launch(Start, Direction);
			Direction.Yaw += 400.0 * 360.0 / 65536.0;
			Launch(Start - Y * (1.8 * GetDef().Radius * ArenaINV::UnitCm), Direction);
		}
		return true;
	}
	if (What == Throw)
	{
		AArenaCharacter* const Its = Victim.Get();
		const FVector To = Its ? (Its->GetPlace() - GetPlace()) / ArenaINV::UnitCm : FVector::ZeroVector;
		if (bAttackSuccess && Its && To.Size() < GetDef().Radius + GetRadius(*Its) + 1.5 * GetDef().MeleeRange)
		{
			Say(TEXT("SkaarjPack_rc.Krall.hit2k"), ESlot::Interact);
			Its->AddVelocityUE2(50000.0 * (To.GetSafeNormal() + FVector::UpVector) / Its->GetUE2Mass() * ArenaINV::UnitCm);
		}
		return true;
	}
	return false;
}

bool AArenaINV_Monster::OnBodyEvent(const FArenaAnimNotify& Event)
{
	static const FName Script(TEXT("AnimNotify_Script"));
	return !IsDead() && Event.Class == Script && Notify(Event.Props.Name(TEXT("NotifyName")));
}

void AArenaINV_Monster::OnBodyAnimEnd(int32 Channel)
{
	if (Channel != ArenaINVLocal::BaseChannel || IsDead())
	{
		return;
	}
	// Monster.AnimEnd (a razorfly's forgets that it has won)
	if (bVictoryNext && GetDef().Kind != EArenaINVKind::Razorfly && !GetCharacterMovement()->IsFalling())
	{
		bVictoryNext = false;
		PlayVictory();
	}
	else if (bShotAnim)
	{
		SetShotAnim(false);
		bRooted = false;
	}
	if (AArenaINV_MonsterController* const Mind = GetMind())
	{
		Mind->OnAnimEnd();
	}
}

void AArenaINV_Monster::PlayVictory()
{
	using K = EArenaINVKind;
	using ESlot = ArenaSounds::ESlot;
	const K Kind = GetDef().Kind;
	if (bLegless)
	{
		return;
	}
	if (Kind == K::Manta || Kind == K::Gasbag)
	{
		Say(Kind == K::Gasbag ? TEXT("SkaarjPack_rc.Gasbag.twopunch1g") : TEXT(""), ESlot::Interact);
		Act(Kind == K::Gasbag ? TEXT("Pound") : TEXT("Whip"));
		return;
	}
	if (Kind == K::WarLord)
	{
		Descend();
	}
	Root();
	SetShotAnim(true);
	Say(Kind == K::WarLord ? TEXT("SkaarjPack_rc.WarLord.laugh1WL") : Kind == K::Skaarj ? TEXT("SkaarjPack_rc.Skaarj.hairflp2sk") : Kind == K::Krall ? TEXT("SkaarjPack_rc.Krall.staflp4k") : TEXT(""),
		ESlot::Interact);
	if (Kind == K::Pupae && BodyAnim && bUsingImportedMesh)
	{
		BodyAnim->Play(ArenaINVLocal::BaseChannel, TEXT("Stab"), 1.f, 0.1f, false);
	}
	else
	{
		Act(Kind == K::WarLord ? TEXT("Laugh") : Kind == K::Skaarj ? TEXT("HairFlip") : Kind == K::Krall ? TEXT("Twirl") : Kind == K::Pupae ? TEXT("Stab") : TEXT("StillLook"));
	}
	if (AArenaINV_MonsterController* const Mind = GetMind())
	{
		Mind->StandStill();
	}
}

void AArenaINV_Monster::TurnOff()
{
	if (IsDead())
	{
		Super::TurnOff();
		return;
	}
	bVictoryNext = true;
	StopFire(0);
	StopFire(1);
}

void AArenaINV_Monster::OnHurt(AController* By, float Damage)
{
	if (GetDef().Kind == EArenaINVKind::Krall && !bLegless)
	{
		// (Krall.PlayTakeHit; its script has it)
		UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
		const FUSObject* const Its = Effects ? Effects->GetPawn(*this) : nullptr;
		if (Its && USValues::Read<uint32>(Its, TEXT("bLegless")) != 0)
		{
			LoseLegs();
		}
	}
	if (AArenaINV_MonsterController* const Mind = GetMind())
	{
		Mind->OnHurt(By ? By->GetPawn() : nullptr, Damage);
	}
}

void AArenaINV_Monster::LoseLegs()
{
	bLegless = bMeleeFighter = true;
	// (Krall.SetAnimAction; the feet stay where they are)
	UCapsuleComponent* const Capsule = GetCapsuleComponent();
	const double Feet = GetFeetLocation().Z;
	const float Half = GetHalfHeight();
	Capsule->SetCapsuleSize(FMath::Min(Capsule->GetUnscaledCapsuleRadius(), Half), Half);
	SetActorLocation(FVector(GetActorLocation().X, GetActorLocation().Y, Feet + Half), false, nullptr, ETeleportType::TeleportPhysics);
	if (Shape)
	{
		Shape->DestroyComponent();
	}
	Shape = ArenaHitBoxes::AttachCylinder(*Capsule, FVector2D(GetDef().Radius, 16.0), *this);
	if (AArenaINV_MonsterController* const Mind = GetMind())
	{
		Mind->SetSkill(Mind->GetSkill()); // (it is slower now)
	}
	if (BodyAnim)
	{
		BodyAnim->Relearn(*this);
	}
}

void AArenaINV_Monster::Descend()
{
	bLetsFall = true;
	GetCharacterMovement()->SetMovementMode(MOVE_Falling);
}

void AArenaINV_Monster::Evade(const FVector& Way)
{
	const EArenaINVKind Kind = GetDef().Kind;
	AArenaINV_MonsterController* const Mind = GetMind();
	if (Kind != EArenaINVKind::WarLord && Kind != EArenaINVKind::Gasbag)
	{
		DodgeWorld(Way);
		return;
	}
	UCharacterMovementComponent* const Move = GetCharacterMovement();
	if (Kind == EArenaINVKind::WarLord)
	{
		Move->SetMovementMode(MOVE_Flying);
		if (!bShotAnim && FMath::FRand() < 0.3f)
		{
			SetShotAnim(true);
			Act(TEXT("FDodgeUp"));
		}
	}
	Move->Velocity = Way * (GetDef().AirSpeed * ArenaINV::UnitCm);
	if (Mind)
	{
		Mind->FlyOff(GetPlace() + Way * (200.0 * ArenaINV::UnitCm));
	}
}

void AArenaINV_Monster::MoveBlockedBy(const FHitResult& Impact)
{
	Super::MoveBlockedBy(Impact);
	if (AArenaINV_MonsterController* const Mind = GetMind(); Mind && Impact.bBlockingHit && !IsDead())
	{
		Mind->OnHitWall(Impact.ImpactNormal);
	}
}

void AArenaINV_Monster::Landed(const FHitResult& Hit)
{
	bLetsFall = false;
	if (IsDead())
	{
		// Monster's state Dying
		GetCharacterMovement()->DisableMovement();
		UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
		if (FUSObject* const Its = Effects ? Effects->GetPawn(*this) : nullptr)
		{
			USProps().Physics.Set<uint8>(Its, 0);
			if (BodyAnim && !BodyAnim->IsPlaying(ArenaINVLocal::BaseChannel))
			{
				Effects->RunPawnAsGame(*this, TEXT("LandThump"));
			}
		}
		return;
	}
	Super::Landed(Hit);
	if (AArenaINV_MonsterController* const Mind = GetMind())
	{
		Mind->OnLanded();
	}
}

bool AArenaINV_Monster::HandleDeathBody(bool bGib, const FVector& Velocity)
{
	const FArenaINVMonsterDef& Def = GetDef();
	UArenaScriptEffects* const Effects = UArenaScriptEffects::Get(this);
	UCharacterMovementComponent* const Move = GetCharacterMovement();
	if (Shape)
	{
		Shape->DestroyComponent();
		Shape = nullptr;
	}
	if (!bUsingImportedMesh)
	{
		return false; // procedural stand-in: break apart like any procedural body
	}
	// (ProcessHitFX may have torn it to pieces already)
	if ((Effects && Effects->IsHidden(*this)) || (bGib && ((Effects && Effects->Burst(*this, LastDamageType, GetGibGroup()))
		|| ArenaRagdoll::SpawnGibs(GetWorld(), GetActorLocation(), Velocity, ArenaRagdoll::EGibKind::Organic, Def.Radius * Def.Height / 1100.f)))) // (Monster.SpawnGiblet)
	{
		Move->DisableMovement();
		Move->StopMovementImmediately();
		GetMesh()->SetVisibility(false);
		return true;
	}
	// These meshes have no bones for a ragdoll: an animation of its class, whose last frame it keeps. It falls until it lies on something.
	const bool bOwnWay = Def.Kind == EArenaINVKind::Skaarj || Def.Kind == EArenaINVKind::Krall;
	if (Effects && BodyAnim)
	{
		if (FUSObject* const Its = Effects->GetPawn(*this))
		{
			USProps().Physics.Set<uint8>(Its, Move->IsFlying() ? 4 : 2);
			USProps().Velocity.Set<FUSVector>(Its, USUnits::ToUE2(Velocity));
		}
		if (bOwnWay)
		{
			FUSClass* const Kind = FUSRuntime::Get().FindClass(LastDamageType);
			Effects->RunPawnAsGame(*this, TEXT("PlayDying"), [&](FUSParms& Parms) { Parms.Object(Kind).Vector(USUnits::ToUE2(LastHitPlace.IsZero() ? GetPlace() : LastHitPlace)); });
		}
		else
		{
			Effects->RunPawnAsGame(*this, TEXT("PlayDirectionalDeath"), [&](FUSParms& Parms) { Parms.Vector(USUnits::ToUE2(LastHitPlace.IsZero() ? GetPlace() : LastHitPlace)); });
		}
		BodyAnim->End();
	}
	Move->bRunPhysicsWithNoController = true;
	Move->SetMovementMode(MOVE_Falling);
	GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPose;
	return true;
}

// ---------------------------------------------------------------------------------------------
// UT2004 body
// ---------------------------------------------------------------------------------------------

bool AArenaINV_Monster::SetupImportedBody()
{
	const FArenaINVMonsterDef& Def = GetDef();
	const FArenaINVVisual& V = Def.Visual;
	USkeletalMesh* BodyMesh = V.Mesh ? ArenaArt::Load<USkeletalMesh>(V.Mesh) : nullptr;
	if (!BodyMesh)
	{
		UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: no art for %s (%s), using the procedural stand-in"), Def.Name, V.Mesh ? V.Mesh : TEXT("-"));
		return false;
	}
	USkeletalMeshComponent* Skel = GetMesh();
	Skel->SetSkeletalMeshAsset(BodyMesh);
	if (!Animate(V.AnimPrefix, Def.UE2Class))
	{
		UE_LOG(LogOpenUT2k4, Warning, TEXT("Invasion: no animations for %s (%s), using the procedural stand-in"), Def.Name, V.AnimPrefix);
		Skel->SetSkeletalMeshAsset(nullptr);
		return false;
	}
	// UE2: the mesh origin is the collision cylinder's centre (the converted mesh has MeshOrigin / RotOrigin baked in).
	Skel->SetRelativeLocation(FVector(0.0, 0.0, GetMeshHeight() + Rise));
	Skel->SetRelativeRotation(FRotator::ZeroRotator);
	Skel->SetRelativeScale3D(FVector::OneVector);
	Skel->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Skel->SetCanEverAffectNavigation(false);
	Skel->SetGenerateOverlapEvents(false);
	Skel->SetOwnerNoSee(false);
	Skel->SetCastShadow(true);
	Skel->SetVisibility(true);
	// vertex meshes: bounds of the reference pose do not cover every frame
	Skel->SetBoundsScale(1.5f);
	Skel->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;

	// Skins (UT2004 Skins[]): a converted material, else the slot's material with the skin texture as its Base.
	for (int32 Slot = 0; Slot < 2; ++Slot)
	{
		const TCHAR* Skin = V.Skins[Slot];
		if (!Skin || Slot >= BodyMesh->GetMaterials().Num())
		{
			continue;
		}
		if (UMaterialInterface* Mat = ArenaArt::Load<UMaterialInterface>(FString(TEXT("Materials/")) + Skin))
		{
			Skel->SetMaterial(Slot, Mat);
		}
		else if (UTexture2D* Tex = ArenaArt::Load<UTexture2D>(FString(TEXT("Textures/")) + Skin))
		{
			if (UMaterialInstanceDynamic* MID = ArenaRuntimeContent::CreateMaterialInstance(Skel->GetMaterial(Slot), Skel))
			{
				ArenaRuntimeContent::SetMaterialTexture(*MID, TEXT("Base"), Tex);
				Skel->SetMaterial(Slot, MID);
			}
		}
		else
		{
			UE_LOG(LogOpenUT2k4, Warning, TEXT("Invasion: skin %s for %s not found"), Skin, Def.Name);
		}
	}
	bUsingImportedMesh = true;
	static TSet<EArenaINVMonsterType> Logged;
	if (!Logged.Contains(MonsterType))
	{
		Logged.Add(MonsterType);
		FString Mats;
		for (int32 i = 0; i < Skel->GetNumMaterials(); ++i)
		{
			const UMaterialInterface* M = Skel->GetMaterial(i);
			Mats += FString::Printf(TEXT(" [%d] %s"), i, M ? *M->GetName() : TEXT("none"));
		}
		UE_LOG(LogOpenUT2k4, Log, TEXT("Invasion: %s uses %s, materials%s"), Def.Name, *BodyMesh->GetName(), *Mats);
	}
	return true;
}

// ---------------------------------------------------------------------------------------------
// Procedural stand-in (no UT2004 art)
// ---------------------------------------------------------------------------------------------

UStaticMeshComponent* AArenaINV_Monster::AddPart(UStaticMesh* PartMesh, const FVector& Loc, const FVector& SizeCm, int32 MatIndex, const FRotator& Rot)
{
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
	C->SetStaticMesh(PartMesh);
	C->SetupAttachment(BodyRoot);
	C->SetRelativeLocation(Loc);
	C->SetRelativeRotation(Rot);
	C->SetRelativeScale3D(SizeCm / 100.f);
	C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetCanEverAffectNavigation(false);
	C->SetCastShadow(MatIndex != 2);
	C->RegisterComponent();
	BodyParts.Add(C);
	PartMaterials.Add(MonsterMats.IsValidIndex(MatIndex) ? MonsterMats[MatIndex] : nullptr);
	return C;
}

void AArenaINV_Monster::BuildMonsterBody()
{
	if (BodyParts.Num() > 0)
	{
		return;
	}
	const FArenaINVMonsterDef& Def = GetDef();
	// The stand-in shapes were drawn for these heights; fit them to the capsule.
	{
		float RefHalfHeight = 60.f;
		switch (Def.Kind)
		{
		case EArenaINVKind::Pupae:    RefHalfHeight = 42.f; break;
		case EArenaINVKind::Skaarj:   RefHalfHeight = 60.f; break;
		case EArenaINVKind::Krall:    RefHalfHeight = 70.f; break;
		case EArenaINVKind::Brute:
		case EArenaINVKind::Behemoth: RefHalfHeight = 115.f; break;
		case EArenaINVKind::Razorfly:
		case EArenaINVKind::Manta:
		case EArenaINVKind::Gasbag:   RefHalfHeight = 34.f; break;
		case EArenaINVKind::WarLord:  RefHalfHeight = 170.f; break;
		}
		BodyRoot->SetRelativeScale3D(FVector(Def.CapsuleHalfHeight / RefHalfHeight));
	}
	MonsterMats.Reset();
	MonsterMats.Add(ArenaAssets::MakeSurface(this, Def.BodyColor, 0.55f, 0.15f));                                   // 0 body
	MonsterMats.Add(ArenaAssets::MakeSurface(this, Def.BodyColor * 0.35f, 0.7f, 0.05f));                              // 1 dark
	MonsterMats.Add(ArenaAssets::MakeSurface(this, Def.GlowColor, 0.2f, 0.f, Def.GlowColor * 8.f));                   // 2 glow
	MonsterMats.Add(ArenaAssets::MakeSurface(this, FMath::Lerp(Def.BodyColor, Def.GlowColor, 0.35f), 0.35f, 0.5f));  // 3 accent

	UStaticMesh* Cube = ArenaAssets::Cube();
	UStaticMesh* Sphere = ArenaAssets::Sphere();
	UStaticMesh* Cyl = ArenaAssets::Cylinder();
	UStaticMesh* Cone = ArenaAssets::Cone();

	auto AddAnim = [this](UStaticMeshComponent* C, int32 Kind)
	{
		AnimParts.Add(C);
		AnimBaseLoc.Add(C->GetRelativeLocation());
		AnimBaseRot.Add(C->GetRelativeRotation());
		AnimBaseScale.Add(C->GetRelativeScale3D());
		AnimKind.Add(Kind);
	};

	switch (Def.Kind)
	{
	case EArenaINVKind::Pupae:
	{
		// Low, many-legged scuttler with an oversized split jaw.
		AddPart(Sphere, FVector(-6, 0, 40), FVector(95, 56, 42), 0);                             // body
		AddPart(Sphere, FVector(-40, 0, 46), FVector(50, 40, 34), 1);                            // abdomen
		AddPart(Cone, FVector(34, 0, 48), FVector(40, 46, 46), 3, FRotator(-80, 0, 0));          // upper jaw
		AddPart(Cone, FVector(32, 0, 34), FVector(30, 38, 34), 1, FRotator(-100, 0, 0));         // lower jaw
		AddPart(Sphere, FVector(26, -14, 58), FVector(11, 11, 11), 2);                           // eyes
		AddPart(Sphere, FVector(26, 14, 58), FVector(11, 11, 11), 2);
		AddPart(Sphere, FVector(16, 0, 64), FVector(8, 8, 8), 2);
		for (int32 i = 0; i < 3; ++i)
		{
			const float X = 18.f - i * 22.f;
			for (int32 Side = -1; Side <= 1; Side += 2)
			{
				UStaticMeshComponent* Leg = AddPart(Cyl, FVector(X, Side * 34.f, 20), FVector(7, 7, 46), 1, FRotator(0, 0, Side * 50.f));
				AddAnim(Leg, 0);
			}
		}
		AddPart(Cone, FVector(-60, 0, 52), FVector(14, 14, 30), 2, FRotator(80, 0, 0));          // glowing tail barb
		break;
	}
	case EArenaINVKind::Skaarj:
	{
		// Lean, forward-tilted leaper with long spring legs and a crest of fins.
		AddPart(Cube, FVector(4, 0, 74), FVector(86, 40, 34), 0, FRotator(18, 0, 0));            // torso
		AddPart(Sphere, FVector(46, 0, 92), FVector(36, 30, 28), 0);                            // head
		AddPart(Cone, FVector(70, 0, 88), FVector(18, 22, 34), 3, FRotator(-90, 0, 0));          // snout
		AddPart(Cube, FVector(56, -10, 100), FVector(8, 6, 4), 2);                               // eye slits
		AddPart(Cube, FVector(56, 10, 100), FVector(8, 6, 4), 2);
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			// hind spring leg: thigh + shin
			UStaticMeshComponent* Thigh = AddPart(Cyl, FVector(-26, Side * 22.f, 54), FVector(14, 14, 50), 0, FRotator(-35, 0, 0));
			UStaticMeshComponent* Shin = AddPart(Cyl, FVector(-30, Side * 22.f, 20), FVector(9, 9, 46), 1, FRotator(30, 0, 0));
			AddAnim(Thigh, 0);
			AddAnim(Shin, 0);
			// short claw arm
			UStaticMeshComponent* Arm = AddPart(Cyl, FVector(34, Side * 20.f, 52), FVector(8, 8, 40), 1, FRotator(-25, 0, 0));
			AddAnim(Arm, 0);
			AddPart(Cone, FVector(42, Side * 20.f, 30), FVector(10, 10, 18), 2, FRotator(180, 0, 0));
		}
		for (int32 i = 0; i < 4; ++i)
		{
			AddPart(Cone, FVector(16.f - i * 18.f, 0, 98.f - i * 6.f), FVector(6, 18, 30.f - i * 4.f), 2, FRotator(-15, 0, 0)); // fins
		}
		AddPart(Cone, FVector(-62, 0, 70), FVector(14, 14, 60), 1, FRotator(100, 0, 0));        // tail
		break;
	}
	case EArenaINVKind::Krall:
	{
		// Bloated sac on stubby legs with glowing pustules and a forward spout.
		UStaticMeshComponent* Sac = AddPart(Sphere, FVector(0, 0, 76), FVector(110, 100, 92), 0);
		AddAnim(Sac, 2);
		AddPart(Sphere, FVector(-8, 0, 118), FVector(70, 64, 40), 3);                            // crown
		AddPart(Cyl, FVector(52, 0, 104), FVector(22, 22, 52), 1, FRotator(-55, 0, 0));          // spout
		AddPart(Sphere, FVector(72, 0, 120), FVector(20, 20, 20), 2);                            // spout glow
		const FVector Pustules[] = { FVector(30, -42, 84), FVector(-20, -48, 70), FVector(30, 42, 84), FVector(-20, 48, 70), FVector(-46, 0, 96), FVector(10, -30, 120) };
		for (const FVector& P : Pustules)
		{
			UStaticMeshComponent* Pu = AddPart(Sphere, P, FVector(22, 22, 22), 2);
			AddAnim(Pu, 2);
		}
		for (int32 i = 0; i < 3; ++i)
		{
			const float A = FMath::DegreesToRadians(i * 120.f + 60.f);
			AddPart(Cyl, FVector(FMath::Cos(A) * 34.f, FMath::Sin(A) * 34.f, 18), FVector(16, 16, 40), 1);
		}
		break;
	}
	case EArenaINVKind::Brute:
	case EArenaINVKind::Behemoth:
	{
		// Hulking slab of cooled slag with glowing seams and knuckle-dragging fists.
		AddPart(Cube, FVector(0, 0, 150), FVector(80, 120, 90), 0, FRotator(10, 0, 0));          // chest
		AddPart(Cube, FVector(-4, 0, 96), FVector(64, 86, 50), 1);                               // belly
		AddPart(Sphere, FVector(0, -70, 178), FVector(70, 66, 62), 0);                           // shoulder boulders
		AddPart(Sphere, FVector(0, 70, 178), FVector(70, 66, 62), 0);
		AddPart(Sphere, FVector(30, 0, 196), FVector(40, 40, 34), 3);                            // sunken head
		AddPart(Cube, FVector(50, 0, 198), FVector(6, 26, 6), 2);                                // brow glow
		AddPart(Cube, FVector(40, 0, 150), FVector(4, 90, 8), 2, FRotator(0, 0, 12));            // seams
		AddPart(Cube, FVector(40, 0, 120), FVector(4, 70, 6), 2, FRotator(0, 0, -15));
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			UStaticMeshComponent* Arm = AddPart(Cyl, FVector(10, Side * 86.f, 120), FVector(34, 34, 90), 1, FRotator(-10, 0, 0));
			AddAnim(Arm, 0);
			UStaticMeshComponent* Fist = AddPart(Cube, FVector(18, Side * 88.f, 56), FVector(58, 52, 50), 0);
			AddAnim(Fist, 0);
			AddPart(Cube, FVector(46, Side * 88.f, 56), FVector(6, 40, 8), 2);                    // knuckle glow
			UStaticMeshComponent* Leg = AddPart(Cyl, FVector(-10, Side * 34.f, 34), FVector(40, 40, 70), 1);
			AddAnim(Leg, 0);
		}
		AddPart(Cone, FVector(-30, -40, 222), FVector(24, 24, 40), 2, FRotator(-20, 0, 0));      // vents
		AddPart(Cone, FVector(-30, 40, 222), FVector(24, 24, 40), 2, FRotator(-20, 0, 0));
		break;
	}
	case EArenaINVKind::Razorfly:
	case EArenaINVKind::Manta:
	case EArenaINVKind::Gasbag:
	{
		// Hovering disc drone: central eye, three spinning rotor pods and a hanging stinger.
		AddPart(Cyl, FVector(0, 0, 36), FVector(84, 84, 16), 0);                                 // disc
		AddPart(Cyl, FVector(0, 0, 36), FVector(96, 96, 4), 2);                                  // rim glow
		AddPart(Sphere, FVector(0, 0, 50), FVector(46, 46, 30), 3);                              // dome
		AddPart(Sphere, FVector(22, 0, 42), FVector(20, 20, 20), 2);                             // eye
		for (int32 i = 0; i < 3; ++i)
		{
			const float A = FMath::DegreesToRadians(i * 120.f + 60.f);
			const FVector P(FMath::Cos(A) * 56.f, FMath::Sin(A) * 56.f, 44.f);
			AddPart(Cyl, P - FVector(0, 0, 6), FVector(20, 20, 18), 1);
			UStaticMeshComponent* Rotor = AddPart(Cube, P + FVector(0, 0, 6), FVector(52, 6, 2), 3);
			AddAnim(Rotor, 1);
		}
		AddPart(Cone, FVector(10, 0, 12), FVector(14, 14, 34), 2, FRotator(155, 0, 0));          // stinger
		break;
	}
	case EArenaINVKind::WarLord:
	default:
	{
		// Towering obsidian titan: pillar legs, furnace maw in the chest, horn crown and arm cannons.
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			UStaticMeshComponent* Leg = AddPart(Cyl, FVector(0, Side * 50.f, 70), FVector(62, 62, 140), 1);
			AddAnim(Leg, 0);
			AddPart(Cube, FVector(16, Side * 50.f, 10), FVector(90, 70, 20), 0);                  // feet
		}
		AddPart(Sphere, FVector(0, 0, 220), FVector(170, 180, 170), 0);                         // torso
		AddPart(Sphere, FVector(70, 0, 210), FVector(60, 90, 70), 2);                            // furnace maw
		AddPart(Cube, FVector(84, 0, 238), FVector(20, 110, 14), 1);                             // upper teeth bar
		AddPart(Cube, FVector(84, 0, 182), FVector(20, 100, 14), 1);                             // lower teeth bar
		AddPart(Sphere, FVector(30, 0, 312), FVector(70, 70, 56), 3);                            // head
		AddPart(Cube, FVector(62, -16, 318), FVector(8, 14, 6), 2);                              // eyes
		AddPart(Cube, FVector(62, 16, 318), FVector(8, 14, 6), 2);
		for (int32 i = 0; i < 5; ++i)
		{
			const float Y = -40.f + i * 20.f;
			AddPart(Cone, FVector(20, Y, 352.f + (i == 2 ? 10.f : 0.f)), FVector(16, 16, 50.f + (i == 2 ? 20.f : 0.f)), 0, FRotator(0, 0, Y * -0.6f)); // horn crown
		}
		for (int32 Side = -1; Side <= 1; Side += 2)
		{
			AddPart(Sphere, FVector(0, Side * 100.f, 270), FVector(80, 70, 70), 1);              // shoulders
			UStaticMeshComponent* Cannon = AddPart(Cyl, FVector(40, Side * 118.f, 220), FVector(48, 48, 120), 0, FRotator(-75, 0, 0));
			AddAnim(Cannon, 0);
			AddPart(Cyl, FVector(100, Side * 118.f, 236), FVector(36, 36, 10), 2, FRotator(-75, 0, 0)); // muzzle glow
			AddPart(Cone, FVector(-60, Side * 60.f, 300), FVector(30, 30, 70), 2, FRotator(-30, 0, 0)); // back vents
		}
		break;
	}
	}
}

void AArenaINV_Monster::ApplyMonsterMaterials()
{
	for (int32 i = 0; i < BodyParts.Num(); ++i)
	{
		if (BodyParts[i] && PartMaterials.IsValidIndex(i) && PartMaterials[i])
		{
			BodyParts[i]->SetMaterial(0, PartMaterials[i]);
		}
	}
}

void AArenaINV_Monster::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (IsDead())
	{
		return;
	}
	const FArenaINVMonsterDef& Def = GetDef();
	UCharacterMovementComponent* const Move = GetCharacterMovement();
	// Falling: who can fly does when the ground ends, unless he has been thrown off it
	if (Def.bCanFly && Move->IsFalling() && (Def.bFlying || (bWalked && !bLetsFall && GetVelocity().Z < 1.0)))
	{
		Move->SetMovementMode(MOVE_Flying);
	}
	bWalked = Move->IsMovingOnGround();
	if (Shape && !FMath::IsNearlyEqual(Shape->GetRelativeLocation().Z, Rise, 0.05))
	{
		Shape->SetRelativeLocation(FVector(0.0, 0.0, Rise));
	}
	if (!bUsingImportedMesh)
	{
		TickStandIn(DeltaSeconds);
		return;
	}
	// (whatever happens to its animation: it doesn't wait for the end of one that doesn't go on)
	const double Now = GetWorld()->GetTimeSeconds();
	IdleSince = bShotAnim && BodyAnim && !BodyAnim->IsPlaying(ArenaINVLocal::BaseChannel) ? IdleSince : Now;
	if (Now > IdleSince + 0.5)
	{
		IdleSince = Now;
		OnBodyAnimEnd(ArenaINVLocal::BaseChannel);
	}
}

void AArenaINV_Monster::TickStandIn(float DeltaSeconds)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (!StandInAction.IsNone())
	{
		const ArenaINVLocal::FDeed* const Deed = ArenaINVLocal::FindDeed(StandInAction, GetDef().Kind);
		for (; StandInDeeds < 2 && Now >= StandInEnd - 0.6 + 0.3 * StandInDeeds; ++StandInDeeds)
		{
			const FName Does = !Deed ? NAME_None : StandInDeeds == 0 ? Deed->Does : Deed->AndThen;
			if (!Does.IsNone())
			{
				Notify(Does);
			}
		}
		if (Now >= StandInEnd)
		{
			StandInAction = NAME_None;
			OnBodyAnimEnd(ArenaINVLocal::BaseChannel);
		}
	}
	else if (bVictoryNext)
	{
		OnBodyAnimEnd(ArenaINVLocal::BaseChannel);
	}

	// Procedural stand-in animation: legs swing with speed, rotors spin, sacs pulse.
	const float Speed = GetVelocity().Size2D();
	const float SpeedAlpha = FMath::Clamp(Speed / FMath::Max(100.f, GetGroundSpeed() * ArenaINV::UnitCm), 0.f, 1.f);
	AnimTime += DeltaSeconds * (2.f + 10.f * SpeedAlpha);
	for (int32 i = 0; i < AnimParts.Num(); ++i)
	{
		UStaticMeshComponent* C = AnimParts[i];
		if (!C || C->GetAttachParent() != BodyRoot)
		{
			continue;
		}
		switch (AnimKind[i])
		{
		case 0: // swing
		{
			const float Phase = (i % 2 == 0) ? 0.f : PI;
			FRotator R = AnimBaseRot[i];
			R.Pitch += FMath::Sin(AnimTime + Phase) * 22.f * SpeedAlpha;
			C->SetRelativeRotation(R);
			break;
		}
		case 1: // spin
		{
			FRotator R = AnimBaseRot[i];
			R.Yaw += FMath::Fmod(GetWorld()->GetTimeSeconds() * 1440.f + i * 40.f, 360.f);
			C->SetRelativeRotation(R);
			break;
		}
		case 2: // pulse
		{
			const float Wave = FMath::Sin(GetWorld()->GetTimeSeconds() * 4.f + i);
			C->SetRelativeLocation(AnimBaseLoc[i] + FVector(0.f, 0.f, 2.f * Wave));
			C->SetRelativeScale3D(AnimBaseScale[i] * (1.f + 0.06f * Wave));
			break;
		}
		default:
			break;
		}
	}

	// Flyers bob gently.
	if (IsInAir())
	{
		BodyRoot->SetRelativeLocation(FVector(0.f, 0.f, -GetDef().CapsuleHalfHeight + 6.f * FMath::Sin(GetWorld()->GetTimeSeconds() * 2.5f)));
	}
}

// ---------------------------------------------------------------------------------------------
// Showcase (test hook)
// ---------------------------------------------------------------------------------------------

void AArenaINV_Monster::DebugShow(int32 Step)
{
	using K = EArenaINVKind;
	struct FRole { K Kind; const TCHAR* Names[5]; };
	static const FRole Roles[] = {
		{ K::Pupae, { TEXT("Bite"), TEXT("Lunge"), TEXT("Crawl"), TEXT("Stab"), TEXT("TakeHit") } }, { K::Razorfly, { TEXT("Fly"), TEXT("Shoot1"), TEXT("Fly"), TEXT("Shoot1"), TEXT("TakeHit") } },
		{ K::Manta, { TEXT("Sting"), TEXT("Fly"), TEXT("Whip"), TEXT("Fly"), TEXT("TakeHit") } }, { K::Krall, { TEXT("Strike1"), TEXT("Shoot1"), TEXT("Throw"), TEXT("Twirl"), TEXT("HitF") } },
		{ K::Gasbag, { TEXT("TwoPunch"), TEXT("Belch"), TEXT("Pound"), TEXT("Float"), TEXT("TakeHit") } }, { K::Brute, { TEXT("Punch"), TEXT("StillFire"), TEXT("PistolWhip"), TEXT("StillLook"), TEXT("HitF") } },
		{ K::Behemoth, { TEXT("Punch"), TEXT("WalkFire"), TEXT("PistolWhip"), TEXT("StillLook"), TEXT("HitF") } }, { K::Skaarj, { TEXT("Claw"), TEXT("Firing"), TEXT("Spin"), TEXT("HairFlip"), TEXT("HitF") } },
		{ K::WarLord, { TEXT("Strike"), TEXT("Fire"), TEXT("FlyFire"), TEXT("Laugh"), TEXT("TakeHit") } } };
	const FRole* const Its = Algo::FindBy(Roles, GetDef().Kind, &FRole::Kind);
	if (Its && !IsDead())
	{
		Act(Its->Names[Step % UE_ARRAY_COUNT(Its->Names)]);
	}
}

bool ArenaINV::IsShowcase()
{
#if UE_BUILD_SHIPPING
	return false;
#else
	static const bool bEnabled = FParse::Param(FCommandLine::Get(), TEXT("INVShowcase"));
	return bEnabled;
#endif
}

void ArenaINV::TickDebugShowcase(UWorld* World)
{
#if !UE_BUILD_SHIPPING
	if (!IsShowcase() || !World)
	{
		return;
	}
	static TArray<TWeakObjectPtr<AArenaINV_Monster>> Shown;
	static TWeakObjectPtr<ACameraActor> Cam;
	static float StartTime = -1.f;
	static int32 LastRoleStep = -1;
	static FVector Fwd = FVector::ForwardVector;
	const float Now = World->GetTimeSeconds();
	if (StartTime < 0.f)
	{
		if (Now < 3.f)
		{
			return;
		}
		StartTime = Now;
		TActorIterator<APlayerStart> It(World);
		APlayerStart* Start = It ? *It : nullptr;
		if (!Start)
		{
			return;
		}
		Fwd = FRotator(0.f, Start->GetActorRotation().Yaw, 0.f).Vector();
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Fwd);
		const FVector Base = Start->GetActorLocation();
		const int32 Num = int32(EArenaINVMonsterType::Count);
		for (int32 i = 0; i < Num; ++i)
		{
			const FArenaINVMonsterDef& Def = GetMonsterDef(EArenaINVMonsterType(i));
			FVector Spot = Base + Fwd * 500.f + Right * (i - Num / 2) * 260.f;
			FHitResult Hit;
			FCollisionQueryParams Q(SCENE_QUERY_STAT(INVShowcase), false);
			if (World->LineTraceSingleByChannel(Hit, Spot + FVector(0.f, 0.f, 400.f), Spot - FVector(0.f, 0.f, 1500.f), ECC_WorldStatic, Q))
			{
				Spot = Hit.Location;
			}
			const FTransform TM(FRotator(0.f, (-Fwd).Rotation().Yaw, 0.f), Spot + FVector(0.f, 0.f, Def.CapsuleHalfHeight + 4.f + (Def.bFlying ? 80.f : 0.f)));
			AArenaINV_Monster* M = World->SpawnActorDeferred<AArenaINV_Monster>(AArenaINV_Monster::StaticClass(), TM, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
			if (M)
			{
				M->InitMonster(EArenaINVMonsterType(i));
				M->FinishSpawning(TM);
				Shown.Add(M);
				UE_LOG(LogOpenUT2k4, Log, TEXT("INVShowcase: %s (%s) at %s, capsule %.0f x %.0f, art %d"), Def.Name, Def.Visual.Mesh ? Def.Visual.Mesh : TEXT("-"),
					*Spot.ToCompactString(), Def.CapsuleRadius, Def.CapsuleHalfHeight, M->HasImportedBody() ? 1 : 0);
			}
		}
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Cam = World->SpawnActor<ACameraActor>(Base, Fwd.Rotation(), P);
		if (Cam.IsValid())
		{
			Cam->GetCameraComponent()->SetFieldOfView(70.f);
			Cam->GetCameraComponent()->bConstrainAspectRatio = false;
		}
	}
	// Camera on monster k (2.5 s each, then the whole row), roles cycling every 0.8 s, deaths after one round.
	const float T = Now - StartTime;
	const int32 Num = Shown.Num();
	if (Num == 0 || !Cam.IsValid())
	{
		return;
	}
	const int32 K = int32(T / 2.5f);
	if (APlayerController* PC = World->GetFirstPlayerController())
	{
		if (PC->GetViewTarget() != Cam.Get())
		{
			PC->SetViewTarget(Cam.Get());
		}
	}
	AArenaINV_Monster* Focus = Shown[K % Num].Get();
	if (K >= Num && K < Num + 2)
	{
		// whole row
		const FVector Mid = (Shown[0].IsValid() && Shown[Num - 1].IsValid()) ? (Shown[0]->GetActorLocation() + Shown[Num - 1]->GetActorLocation()) * 0.5f : Cam->GetActorLocation();
		Cam->SetActorLocationAndRotation(Mid - Fwd * 1500.f + FVector(0.f, 0.f, 350.f), (Fwd * 1500.f - FVector(0.f, 0.f, 350.f)).Rotation());
	}
	else if (Focus)
	{
		const float Size = FMath::Max(60.f, Focus->GetDef().CapsuleHalfHeight * 2.f);
		const FVector Target = Focus->GetActorLocation();
		// camera between the row and the start, slightly to the side
		const FVector From = Target + (Fwd * -1.f).RotateAngleAxis(30.f, FVector::UpVector) * (Size * 1.6f + 110.f) + FVector(0.f, 0.f, Size * 0.25f);
		Cam->SetActorLocationAndRotation(From, (Target - From).Rotation());
	}
	const int32 RoleStep = int32(T / 0.8f);
	if (RoleStep != LastRoleStep)
	{
		LastRoleStep = RoleStep;
		const bool bDeaths = K >= Num + 2;
		for (int32 i = 0; i < Num; ++i)
		{
			if (AArenaINV_Monster* M = Shown[i].Get(); M && !M->IsDead())
			{
				if (bDeaths)
				{
					FArenaHitInfo Info;
					Info.WeaponName = TEXT("Showcase");
					Info.DamageType = TEXT("XWeapons.DamTypeShockBeam");
					ArenaDamage::ApplyDamage(M, 9999.f / 12.f, nullptr, nullptr, Info);
				}
				else
				{
					M->DebugShow(RoleStep + i);
				}
			}
		}
	}
#endif
}
