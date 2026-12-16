#include "AudioTrackRange.h"
#include <juce_audio_formats/juce_audio_formats.h>

namespace
{
// AudioSubsectionReader copies the channel count but defaults to JUCE's canonical layout.
class TrackReader final : public juce::AudioSubsectionReader
{
public:
    TrackReader (std::unique_ptr<juce::AudioFormatReader> inputReader, const AudioTrackRange& range,
                 juce::AudioChannelSet channelLayout)
        : AudioSubsectionReader (inputReader.release(), range.startSample, range.endSample - range.startSample, true),
          layout (std::move (channelLayout)) {}

    juce::AudioChannelSet getChannelLayout() override { return layout; }

private:
    juce::AudioChannelSet layout;
};
}

bool AudioTrackRange::restrictReader (std::unique_ptr<juce::AudioFormatReader>& reader) const
{
    if (! valid() || ! reader || ! juce::approximatelyEqual (reader->sampleRate, sampleRate)
        || reader->lengthInSamples < endSample)
        return false;
    const auto layout = reader->getChannelLayout();
    reader = std::make_unique<TrackReader> (std::move (reader), *this, layout);
    return true;
}
