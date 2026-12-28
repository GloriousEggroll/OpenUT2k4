#pragma once

#include "CoreMinimal.h"
#include "Sound/SoundWave.h"
#include "ArenaRuntimeAudio.generated.h"

namespace ArenaRuntimeAudio
{
	/** Measure the original samples without decoding or starting playback. */
	float WaveDuration(TConstArrayView<uint8> Bytes);
}

/** Sample data shared by every playing instance of a runtime sound. */
struct FArenaRuntimeAudioData
{
	/** Decoded interleaved PCM (wav sounds), or empty for streamed ogg. */
	TArray<int16> Pcm;
	/** Whole ogg file (music): every playing instance decodes it on the audio render thread. */
	TArray<uint8> Ogg;
	int32 NumChannels = 1;
	int32 SampleRate = 22050;
	/** Loop region in frames (wav loop points from the cache json; whole sound otherwise). */
	int32 LoopStart = 0;
	int32 LoopEnd = 0;
};

/**
 * Sound wave built at runtime from the content cache (ArenaRuntimeContent::LoadSound / LoadMusic).
 *
 * Cooked builds cannot compress audio, so instead of compressed platform data the wave is procedural and
 * hands every playing instance its own sound generator reading the shared samples (any number of
 * overlapping plays, looping by the wave's loop region). Game code treats it as any USoundWave.
 */
UCLASS(Transient)
class UArenaRuntimeSoundWave : public USoundWave
{
	GENERATED_BODY()

public:
	UArenaRuntimeSoundWave(const FObjectInitializer& ObjectInitializer);

	void SetData(TSharedPtr<const FArenaRuntimeAudioData, ESPMode::ThreadSafe> InData, float InDuration, bool bInLooping);
	TSharedPtr<const FArenaRuntimeAudioData, ESPMode::ThreadSafe> GetData() const { return Data; }

	/**
	 * UT2004 ProceduralSound (percent, as in the cache json "properties"): every play renders the base sound at pitch
	 * 100 + PitchModification + PitchVariance x (a random number from 0 to 1): a variance of -5 gives 95 to 100 %. What the
	 * sound says about its volume (VolumeModification, VolumeVariance) UT2004 leaves alone. Measured.
	 */
	void SetProcedural(float InPitchModification, float InPitchVariance);

	virtual ISoundGeneratorPtr CreateSoundGenerator(const FSoundGeneratorInitParams& InParams) override;
	virtual bool IsPlayable() const override { return Data.IsValid(); }

private:
	TSharedPtr<const FArenaRuntimeAudioData, ESPMode::ThreadSafe> Data;
	float PitchModification = 0.f;
	float PitchVariance = 0.f;
	bool bProceduralSound = false;
};

/** A SoundGroup of UT2004: every play is any one of its sounds, each as likely as the others, also twice in a row (measured). */
UCLASS(Transient)
class UArenaRuntimeSoundGroup : public USoundBase
{
	GENERATED_BODY()

public:
	void SetSounds(const TArray<USoundBase*>& InSounds);

	virtual bool IsPlayable() const override { return Sounds.Num() > 0; }
	virtual void Parse(FAudioDevice* AudioDevice, const UPTRINT NodeWaveInstanceHash, FActiveSound& ActiveSound, const FSoundParseParameters& ParseParams, TArray<FWaveInstance*>& WaveInstances) override;

private:
	UPROPERTY(Transient)
	TArray<TObjectPtr<USoundBase>> Sounds;
	/** Another order of choices in every session. */
	uint32 Salt = 0;
};
