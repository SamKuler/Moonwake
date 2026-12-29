#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include "audio/AudioPresentation.h"
#include "audio/ChannelRouter.h"
#include "audio/ObjectScene.h"
#include "audio/OutputLayout.h"

struct PreparedAudioFormat
{
    juce::AudioChannelSet layout;
    double sampleRate = 0;
    juce::int64 frames = 0;
    bool targetSpecific = false;
    juce::String programme {}, sourceFormatName {};
    int sourceChannels = 0;
    std::shared_ptr<const ObjectAudio::Presentation> presentation {};
    int estimatedKbps = 0;
};
enum class PreparedRead { ready, pending, failed };

class PreparedAudioReader
{
public:
    virtual ~PreparedAudioReader() = default;
    virtual PreparedAudioFormat format() const = 0;
    virtual std::shared_ptr<const ObjectAudio::SceneTimeline> objectTimeline() const { return {}; }
    virtual juce::String error() const = 0;
    // A notice may outlive the reader and be displayed in another language.
    virtual std::function<juce::String()> errorDescription() const { return {}; }
    virtual PreparedRead read (juce::AudioBuffer<float>&, juce::int64 frame, int count) = 0;
};
using PreparedAudioFactory = std::function<std::shared_ptr<PreparedAudioReader>(juce::AudioChannelSet)>;

// File-backed decoding and routing for the read-ahead worker.
class ChannelMappedAudioSource final : public juce::PositionableAudioSource
{
public:
    ChannelMappedAudioSource (std::unique_ptr<juce::AudioFormatReader> reader,
                              juce::AudioChannelSet destinationLayout);

    ChannelMappedAudioSource (std::shared_ptr<PreparedAudioReader>, juce::AudioChannelSet);
    static juce::AudioChannelSet getUsableSourceLayout (juce::AudioFormatReader& reader);
    bool hasRenderedTarget() const { return prepared && prepared->format().targetSpecific; }
    std::shared_ptr<const ObjectAudio::SceneTimeline> objectTimeline() const
    {
        return prepared ? prepared->objectTimeline() : nullptr;
    }
    // Optionally append the decoded input in canonical order after the routed channels.
    PreparedRead readBlock (const juce::AudioSourceChannelInfo&, bool retainInput = false);
    int inputPlaneCount() const noexcept { return std::min (sourceLayout.size(), maximumOutputChannels); }
    juce::String error() const;
    std::function<juce::String()> errorDescription() const
    {
        return prepared ? prepared->errorDescription() : nullptr;
    }

    void prepareToPlay (int samplesPerBlockExpected, double sampleRate) override;
    void releaseResources() override;
    void getNextAudioBlock (const juce::AudioSourceChannelInfo& bufferToFill) override;
    void setNextReadPosition (juce::int64 newPosition) override;
    [[nodiscard]] juce::int64 getNextReadPosition() const override;
    [[nodiscard]] juce::int64 getTotalLength() const override;
    [[nodiscard]] bool isLooping() const override;
    void setLooping (bool shouldLoop) override;

    void setDestinationLayout (juce::AudioChannelSet layout);
    // Forks retain independent decode state. Read them sequentially while the
    // original source is idle; the shared file reader is not thread-safe.
    [[nodiscard]] std::unique_ptr<ChannelMappedAudioSource> forkForLayout (juce::AudioChannelSet) const;
    [[nodiscard]] const juce::AudioChannelSet& getSourceLayout() const;
    [[nodiscard]] bool hasReadError() const noexcept;

private:
    ChannelMappedAudioSource (const ChannelMappedAudioSource&, juce::AudioChannelSet);
    std::shared_ptr<PreparedAudioReader> prepared;
    juce::int64 length = 0;

    juce::AudioChannelSet sourceLayout;
    juce::AudioChannelSet destinationLayout;
    std::shared_ptr<juce::AudioFormatReader> reader;
    std::array<int, maximumOutputChannels> inputOrder {};
    juce::AudioBuffer<float> scratchBuffer;
    juce::int64 nextReadPosition = 0;
    bool readFailed = false;
    bool looping = false;
};
