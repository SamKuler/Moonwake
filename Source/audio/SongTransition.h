#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include <functional>
#include <memory>
#include <vector>

struct AudioPlaybackItem;
class ChannelMappedAudioSource;

enum class SongTransitionMode { gapless, crossfade, intelligent };

struct SongTransitionSettings
{
    SongTransitionMode mode = SongTransitionMode::gapless;
    double overlapSeconds = 5.0, maximumTempoChangePercent = 6.0;
    SongTransitionSettings sanitised() const noexcept;
    bool operator== (const SongTransitionSettings& other) const
    {
        return mode == other.mode && juce::exactlyEqual (overlapSeconds, other.overlapSeconds)
            && juce::exactlyEqual (maximumTempoChangePercent, other.maximumTempoChangePercent);
    }
};

struct TransitionFeatures
{
    double duration = 0, audibleStart = 0, audibleEnd = 0, rms = 0;
    double bpm = 0, beatPhase = 0, beatConfidence = 0, tempoVariation = 0;
    double keyConfidence = 0, onsetDensity = 0, accentPeriod = 0, accentPhase = 0, accentConfidence = 0;
    int key = -1;
    double phraseConfidence = 0;
    std::vector<double> phraseBoundaries;
    std::vector<float> envelope;
    std::vector<double> onsets;
};

// Keep the render decision, duration and preparation phase separate. The UI
// formats them in the active language after releasing the audio status lock.
struct SongTransitionStatus
{
    juce::String decision;
    double seconds = 0;
    bool gapless = false, prepared = false;
};

struct SongTransitionReport
{
    SongTransitionStatus previous, next;
};

struct SongTransitionPlan
{
    double seconds = 0, incomingSpeed = 1, restoreStart = 0, restoreEnd = 0;
    double outgoingAlignedBeat = 0, incomingAlignedBeat = 0;
    juce::String decision;
    // Incoming time from its first source sample, measured in seconds.
    double sourceTime (double renderedSeconds) const noexcept;
};

TransitionFeatures analyseSongTransition (const juce::AudioBuffer<float>& mono, double sampleRate,
                                         const std::function<bool()>& cancelled = {});
SongTransitionPlan planSongTransition (SongTransitionSettings, const TransitionFeatures& outgoingTail,
                                      const TransitionFeatures& incomingHead);

struct RenderedSongTransition
{
    SongTransitionPlan plan;
    juce::AudioBuffer<float> incoming, continuation;
    juce::int64 outgoingStart = 0;
    double incomingResumeSeconds = 0, incomingRate = 0;
    juce::int64 incomingFrames = 0;
    std::shared_ptr<ChannelMappedAudioSource> incomingCursor;
    std::function<bool()> stillCurrent;
};

// Workers own their independent cursors. A superseded request cannot publish a new result.
class SongTransitionPreparation
{
public:
    SongTransitionPreparation();
    ~SongTransitionPreparation();
    void request (const AudioPlaybackItem&, const AudioPlaybackItem&, juce::AudioChannelSet,
                  SongTransitionSettings, double outputRate, bool highQualityResampling = false);
    void cancel();
    SongTransitionStatus status() const;
    std::shared_ptr<const RenderedSongTransition> ready() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
