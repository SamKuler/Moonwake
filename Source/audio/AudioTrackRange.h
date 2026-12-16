#pragma once

#include <juce_core/juce_core.h>
#include <cmath>
#include <optional>

namespace juce { class AudioFormatReader; }

// Half-open interval in the source decoder's clock, independent of the output device.
struct AudioTrackRange
{
    juce::int64 startSample = 0, endSample = 0;
    double sampleRate = 0;

    bool operator== (const AudioTrackRange& other) const
    {
        return startSample == other.startSample && endSample == other.endSample
            && juce::exactlyEqual (sampleRate, other.sampleRate);
    }
    [[nodiscard]] bool valid() const
    {
        return startSample >= 0 && endSample > startSample && std::isfinite (sampleRate) && sampleRate > 0;
    }
    [[nodiscard]] double durationSeconds() const { return static_cast<double> (endSample - startSample) / sampleRate; }
    [[nodiscard]] juce::String key() const { return juce::String (startSample) + ":" + juce::String (endSample); }
    [[nodiscard]] bool restrictReader (std::unique_ptr<juce::AudioFormatReader>&) const;
};

// A title or end-point edit keeps the library record for the same INDEX 01.
inline juce::String localTrackKey (const juce::String& physical, const std::optional<AudioTrackRange>& range)
{
    return range ? "cue:" + juce::String (range->startSample) + ":" + physical : physical;
}
