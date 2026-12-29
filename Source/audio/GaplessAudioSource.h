#pragma once

#include <juce_audio_utils/juce_audio_utils.h>

#include "audio/ChannelMappedAudioSource.h"
#include "audio/AudioTrackRange.h"
#include "audio/PlaybackInputTap.h"
#include "audio/SystemMediaSource.h"
#include "audio/SongTransition.h"
#include "audio/OutputLayout.h"
#include "audio/SpatialPanner.h"
#include "playlist/TrackFileIdentity.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

inline uint64_t nextAudioPlaybackGeneration() noexcept
{
    static std::atomic<uint64_t> serial { 0 };
    return serial.fetch_add (1, std::memory_order_relaxed) + 1;
}

struct AudioPlaybackItem
{
    AudioPlaybackItem() = default;
    AudioPlaybackItem (juce::File source, uint64_t identity,
                       std::shared_ptr<std::atomic<float>> gain = {})
        : file (std::move (source)), token (identity), normalizationGain (std::move (gain)) {}
    PreparedAudioFactory openRemote;
    SystemMediaFactory openSystemMedia;
    double knownDurationSeconds = 0.0;
    std::optional<AudioTrackRange> cueRange;
    juce::String programme;
    juce::String trackIdentity, albumIdentity, representationIdentity;
    int discNumber = 0, trackNumber = 0;
    // The prepared factory is dormant while this ordinary file version matches.
    std::optional<TrackFileStamp> ordinaryVersion;
    bool usesPreparedReader() const { return openRemote && ! ordinaryVersion; }
    bool discardChangedVersion();
    // The producer records local format metadata so an output edit can reopen its cursor lazily.
    double localSampleRate = 0;
    juce::int64 localFrames = 0;
    juce::File file;
    uint64_t token = 0;
    std::shared_ptr<std::atomic<float>> normalizationGain;
};

struct AudioPlaybackPlan
{
    std::vector<AudioPlaybackItem> items;
    int repeatFrom = -1;
    [[nodiscard]] int indexForSequence (uint64_t sequence) const noexcept;
};

struct AudioPlaybackProgress
{
    uint64_t generation = 0;
    uint64_t sequence = 0;
    uint64_t token = 0;
    double positionSeconds = 0.0;
    double lengthSeconds = 0.0;
    bool finished = false;
    bool readError = false;
    bool buffering = false;
    bool targetSpecific = false;
    bool stereoSource = false;
    OutputLayout sourceLayout = OutputLayout::stereo;
    enum class ErrorSource { transport, mediaPreparation };
    ErrorSource errorSource = ErrorSource::transport;
};

// The transport owns the outgoing occurrence until the mix finishes. The deck
// also needs the incoming source clock during the audible overlap.
struct PlaybackDisplayClock
{
    AudioPlaybackProgress current;
    uint64_t incomingToken = 0;
    double incomingPosition = 0, incomingLength = 0, overlap = 0;
};

struct AudioPreparationFailure
{
    uint64_t generation = 0;
    uint64_t sequence = 0;
    uint64_t token = 0;
    juce::String error;
    bool hadBufferedAudio = false;
    std::function<juce::String()> describeError {};
    [[nodiscard]] uint64_t firstUnplayedSequence() const noexcept
    {
        return sequence + (hadBufferedAudio ? 1u : 0u);
    }
};

class GaplessAudioSource final : public juce::PositionableAudioSource,
                                 private juce::TimeSliceClient
{
public:
    GaplessAudioSource (juce::AudioFormatManager&, juce::TimeSliceThread&);
    ~GaplessAudioSource() override;

    // Load, seek, clear and layout edits require the transport callback to be suspended.
    // Upcoming edits prepare and publish while the current audio continues.
    void setInputTap (PlaybackInputTap* tap) noexcept { inputTap = tap; }
    bool loadPlan (AudioPlaybackPlan, double startSeconds = 0.0);
    bool setUpcoming (std::vector<AudioPlaybackItem>, int repeatFrom,
                      std::optional<AudioPlaybackProgress> expected = {});
    bool seekToSeconds (double);
    Spatial::HeadTracking& headTracking() { return panner.tracking; }
    void resetSourceRender() noexcept { panner.reset(); }
    void renderSystemAudio (const juce::AudioSourceChannelInfo& block, double seconds) noexcept
    {
        if (! dualMono.load (std::memory_order_relaxed))
            panner.process (*block.buffer, block.startSample, block.numSamples, seconds, OutputLayout::stereo);
    }
    void setMonitorMode (MonitorMode mode) noexcept { panner.setMonitorMode (mode); }
    const Spatial::Settings& monitorSettingsForAudio() noexcept { return panner.consumeSettings(); }
    void setSpatialSettings (Spatial::Settings settings) { panner.setSettings (settings); }
    Spatial::Settings getSpatialSettings() const { return panner.getSettings(); }
    Spatial::Monitor spatialMonitor() const noexcept;
    const ObjectAudio::ObjectMix& objectMix() const noexcept { return panner.objectMix(); }
    void setObjectMix (const ObjectAudio::ObjectMix& mix) { panner.setObjectMix (mix); }
    void setDualMono (bool enabled) { dualMono.store (enabled); }
    void setPlaybackRate (double rate) noexcept;
    double getPlaybackRate() const noexcept { return requestedRate.load (std::memory_order_relaxed); }
    void setHighQualityResampling (bool enabled) noexcept { highQualityResampling.store (enabled, std::memory_order_relaxed); }
    bool getHighQualityResampling() const noexcept { return highQualityResampling.load (std::memory_order_relaxed); }
    void setSongTransitionSettings (SongTransitionSettings);
    SongTransitionReport getSongTransitionStatus() const;
    bool transitionsEnabled() const { return transitionSettings.mode != SongTransitionMode::gapless; }
    void clear();
    void setDestinationLayout (juce::AudioChannelSet);
    // Changes output format once, restoring the previous renderable source on failure.
    // The optional output preparation runs before publishing the replacement PCM.
    juce::Result reconfigureOutput (juce::AudioChannelSet, double sampleRate,
                                   const std::function<juce::Result()>& prepareOutput = {},
                                   std::shared_ptr<PreparedAudioReader> replacement = {});
    double outputSampleRate() const { return deviceSampleRate; }
    [[nodiscard]] bool isLoaded() const noexcept;
    [[nodiscard]] AudioPlaybackProgress progress() const noexcept;
    [[nodiscard]] PlaybackDisplayClock displayClock() const;
    // Presentation thread, using the same consumed PCM snapshot as progress().
    [[nodiscard]] ObjectAudio::Scene objectScene() const;
    // Audio thread, immediately after rendering and inside the playback edit gate.
    [[nodiscard]] double getLastBlockStartPositionSeconds() const noexcept { return lastBlockStartPositionSeconds; }
    // Offset of the final track boundary in the block, or -1 when the same track continues.
    [[nodiscard]] int getLastBlockTrackStart() const noexcept { return lastBlockTrackStart; }
    std::vector<AudioPreparationFailure> drainPreparationFailures();

    void prepareToPlay (int samplesPerBlockExpected, double sampleRate) override;
    void releaseResources() override;
    void getNextAudioBlock (const juce::AudioSourceChannelInfo&) override;
    void setNextReadPosition (juce::int64) override;
    [[nodiscard]] juce::int64 getNextReadPosition() const override;
    [[nodiscard]] juce::int64 getTotalLength() const override;
    [[nodiscard]] bool isLooping() const override { return false; }

private:
    struct PlaybackBuffer;
    struct RenderState;
    struct Decoder;
    struct CachedTrack;
    struct NativeStream;
    struct Varispeed;
    int renderFrames (const juce::AudioSourceChannelInfo&);
    std::unique_ptr<Varispeed> speed;
    std::atomic<double> requestedRate { 1.0 };
    std::atomic_bool highQualityResampling { false };
    struct Boundary
    {
        juce::int64 streamOffset = 0;
        double startFrame = 0.0;
        uint64_t sequence = 0;
        uint64_t token = 0;
        double lengthSeconds = 0.0;
        long double renderedEnd = 0.0L;
        const std::atomic<float>* normalizationGain = nullptr;
        bool targetSpecific = false;
        bool stereoSource = false;
        uint8_t inputPlanes = 0;
        OutputLayout sourceLayout = OutputLayout::stereo;

        bool hasHeadphoneBed() const noexcept
        {
            return targetSpecific || (sourceLayout != OutputLayout::stereo && sourceLayout != OutputLayout::mono);
        }
    };

    int useTimeSlice() override;
    void prepareFutureRenderer (long double firstFrame);
    [[nodiscard]] PlaybackBuffer* playbackBuffer() const noexcept;
    bool prepareDecoder (uint64_t sequence, double startSeconds, bool deferLocal = false);
    void prepareCurrentResampler();
    bool openLocal (Decoder&, AudioPlaybackItem&);
    bool produceChunk (bool preparedOnly = false);
    void requestTransition (uint64_t sequence);
    void activateTransition (Decoder&, int count);
    bool resetAt (uint64_t sequence, double startSeconds, PlaybackBuffer* target = nullptr);
    void stopPreparing();
    void recordFailure (uint64_t sequence, const juce::String&, bool hadBufferedAudio = false,
                        std::function<juce::String()> describeError = {});
    [[nodiscard]] int indexForSequence (uint64_t sequence) const noexcept;

    juce::AudioFormatManager& formats;
    juce::TimeSliceThread& readAheadThread;
    std::unique_ptr<RenderState> rendering;
    juce::AudioChannelSet destinationLayout = juce::AudioChannelSet::stereo();
    SongTransitionSettings transitionSettings;
    double deviceSampleRate = 44100.0;
    double lastBlockStartPositionSeconds = 0.0;
    int lastBlockTrackStart = -1;
    static constexpr int bufferFrames = 65536;
    static constexpr int chunkFrames = 1024;
    std::array<std::unique_ptr<PlaybackBuffer>, 2> buffers;
    // Bit 0: callback active, bit 1: buffer index, upper bits: publication/callback serial.
    std::atomic<uint64_t> bufferState { 0 };
    juce::AudioBuffer<float> renderBuffer { maximumOutputChannels, chunkFrames };

    Spatial::Panner panner;
    PlaybackInputTap* inputTap = nullptr;
    std::atomic_bool dualMono { false };
    juce::SmoothedValue<float> normalizationRamp, incomingNormalizationRamp;
    std::optional<const std::atomic<float>*> incomingGainOwner;
    uint64_t normalizationToken = 0, normalizationGeneration = 0;
    std::atomic<juce::int64> consumedFrames { 0 };
    std::atomic_bool loaded { false };
    std::mutex failureMutex;
    std::vector<AudioPreparationFailure> failures;
};
