#pragma once

#include "audio/AudioVisualiser.h"
#include "audio/PlaybackInputTap.h"

#include <array>
#include <atomic>

struct SourceMonitorReadings
{
    bool available = false;
    OutputLayout layout = OutputLayout::stereo;
    int discreteChannels = 0; // Numbered channels in place of named speakers.
    std::array<float, maximumOutputChannels> peaks {};
};

class SourceMonitor final : public PlaybackInputTap
{
public:
    // The producer is detached or suspended by the transport edit gate.
    void prepare (double sampleRate);
    void clear() noexcept;
    void silence() noexcept;

    // One device block can span several decoder pages, songs or live input slices.
    void beginBlock() noexcept;
    void inputTrackChanged() noexcept override { newTrack = true; }
    void pushInput (const juce::AudioBuffer<float>&, int start, int count, OutputLayout) noexcept override;
    void pushDiscreteInput (const juce::AudioBuffer<float>&, int start, int count, int channels) noexcept override;
    void endBlock() noexcept;

    [[nodiscard]] SourceMonitorReadings readings() const noexcept;
    [[nodiscard]] AudioVisualiser& visualiser() noexcept { return analyser; }

private:
    void accept (const juce::AudioBuffer<float>&, int start, int count, OutputLayout, int discrete) noexcept;
    void publish() noexcept;

    AudioVisualiser analyser;
    const std::span<const OutputLayoutDescription> layouts = outputLayouts();
    SourceMonitorReadings current;
    int channels = 0;
    double releasePerSample = 0.0;
    uint64_t epoch = 0;
    bool newTrack = false, received = false, sounding = false;

    std::atomic<uint64_t> version { 0 };
    std::atomic<bool> available { false };
    std::atomic<OutputLayout> layout { OutputLayout::stereo };
    std::atomic<int> discreteChannels { 0 };
    std::array<std::atomic<float>, maximumOutputChannels> peaks {};
};
