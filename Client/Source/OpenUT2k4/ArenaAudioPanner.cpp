#include "ArenaAudioPanner.h"

#include "ArenaSounds.h"
#include "Features/IModularFeatures.h"
#include "IAudioExtensionPlugin.h"

namespace ArenaAudioPannerLocal
{
	/** Every 15 degrees from straight ahead to straight behind: the speaker on the sound's side, the other one. */
	constexpr float Table[][2] = {
		{ 0.593f, 0.593f }, { 0.779f, 0.398f }, { 0.926f, 0.218f }, { 0.998f, 0.073f }, { 1.f, 0.006f }, { 1.f, 0.f }, { 1.f, 0.f },
		{ 0.967f, 0.f }, { 0.878f, 0.016f }, { 0.785f, 0.078f }, { 0.659f, 0.168f }, { 0.531f, 0.272f }, { 0.403f, 0.403f } };
	constexpr int32 Last = UE_ARRAY_COUNT(Table) - 1;
	/** Straight above or below, in each speaker. */
	constexpr float Overhead = 0.4875f;

	class FPanner final : public IAudioSpatialization
	{
	public:
		using IAudioSpatialization::OnInitSource;

		virtual void Initialize(const FAudioPluginInitializationParams Params) override
		{
			Gains.Init(FVector2f(-1.f), Params.NumSources);
		}

		virtual bool IsSpatializationEffectInitialized() const override
		{
			return Gains.Num() > 0;
		}

		virtual void OnInitSource(const uint32 SourceId, const FName& AudioComponentUserId, const uint32 NumChannels, USpatializationPluginSourceSettingsBase* InSettings) override
		{
			if (Gains.IsValidIndex(SourceId))
			{
				Gains[SourceId] = FVector2f(-1.f);
			}
		}

		virtual void ProcessAudio(const FAudioPluginSourceInputData& In, FAudioPluginSourceOutputData& Out) override
		{
			const int32 Frames = In.AudioBuffer->Num();
			if (!Gains.IsValidIndex(In.SourceId) || In.NumChannels != 1 || Out.AudioBuffer.Num() < Frames * 2)
			{
				return;
			}
			// The engine gives the direction as up, right, behind (FAudioDevice::Update). The sounds are played by Level louder
			// for the engine's own ways (ArenaSounds).
			const FVector& Way = In.SpatializationParams->EmitterPosition;
			const FVector2f To = ArenaAudioPanner::GetGains(FVector(-Way.Z, Way.Y, Way.X)) / ArenaSounds::Level;
			FVector2f& From = Gains[In.SourceId];
			if (From.X < 0.f)
			{
				From = To;
			}
			const float* RESTRICT Source = In.AudioBuffer->GetData();
			float* RESTRICT Mix = Out.AudioBuffer.GetData();
			const FVector2f Step = (To - From) / float(FMath::Max(Frames, 1));
			for (int32 i = 0; i < Frames; ++i)
			{
				Mix[i * 2] = Source[i] * (From.X + Step.X * float(i));
				Mix[i * 2 + 1] = Source[i] * (From.Y + Step.Y * float(i));
			}
			From = To;
		}

	private:
		/** Of each voice, at the end of the last buffer; negative: it has just begun. */
		TArray<FVector2f> Gains;
	};

	class FFactory final : public IAudioSpatializationFactory
	{
	public:
		virtual FString GetDisplayName() override
		{
			return TEXT("OpenUT2k4");
		}

		virtual bool SupportsPlatform(const FString& PlatformName) override
		{
			return true;
		}

		virtual TAudioSpatializationPtr CreateNewSpatializationPlugin(FAudioDevice* OwningDevice) override
		{
			return MakeShared<FPanner, ESPMode::ThreadSafe>();
		}
	};

	FFactory Factory;
}

FVector2f ArenaAudioPanner::GetGains(const FVector& Direction)
{
	using namespace ArenaAudioPannerLocal;
	const double Flat = FMath::Min(FVector2D(Direction.X, Direction.Y).Size(), 1.0);
	const double Angle = Direction.IsNearlyZero() ? 0.0 : FMath::Abs(FMath::RadiansToDegrees(FMath::Atan2(Direction.Y, Direction.X)));
	const double At = FMath::Clamp(Angle / 15.0, 0.0, double(Last));
	const int32 Step = FMath::Min(FMath::FloorToInt32(At), Last - 1);
	const float Part = float(At - Step);
	const float Share = Direction.IsNearlyZero() ? 1.f : float(Flat);
	const float Near = FMath::Lerp(Overhead, FMath::Lerp(Table[Step][0], Table[Step + 1][0], Part), Share);
	const float Far = FMath::Lerp(Overhead, FMath::Lerp(Table[Step][1], Table[Step + 1][1], Part), Share);
	return Direction.Y >= 0.0 ? FVector2f(Far, Near) : FVector2f(Near, Far);
}

void ArenaAudioPanner::OnModuleStartup()
{
	IModularFeatures::Get().RegisterModularFeature(IAudioSpatializationFactory::GetModularFeatureName(), &ArenaAudioPannerLocal::Factory);
}

void ArenaAudioPanner::OnModuleShutdown()
{
	IModularFeatures::Get().UnregisterModularFeature(IAudioSpatializationFactory::GetModularFeatureName(), &ArenaAudioPannerLocal::Factory);
}
