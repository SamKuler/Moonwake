#pragma once

#include "ConsoleState.h"
#include "EffectGraph.h"
#include <map>

struct ConsoleMeterReading
{
    float peak = 0.0f, rms = 0.0f, hold = 0.0f;
    bool clipped = false;
    bool soloSuppressed = false; // Solo blocks every enabled route from this strip, independently of Mute.
    float vu = 0.0f, vuRight = 0.0f; // Stereo Master publishes L/R. Other strips publish their maximum in vu.
};

// A control-thread compiled render plan. Audio storage is allocated during construction.
class ConsoleGraph
{
public:
    using Inserts = std::map<ConsoleChannelId, std::shared_ptr<EffectGraph>>;
    ConsoleGraph (const ConsoleState&, OutputLayout, double sampleRate, int maxBlock,
                  const Inserts&, EffectGraph* master = nullptr);
    ~ConsoleGraph();
    [[nodiscard]] int getLatencySamples() const noexcept;
    int getMasterLatencySamples() const noexcept;
    bool updateParameters (const ConsoleState&); // False when a new routing plan is required.
    enum class Metering { disabled, strips, stripsWithVu, all };
    EffectGraph::RenderResult render (const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>& output,
                                      bool dry, double transportSeconds, bool playing, uint64_t masterRevision = 0,
                                      Metering = Metering::all, int meterStart = 0,
                                      ConsoleVuTap = ConsoleVuTap::postFader) noexcept;
    void measureMaster (const juce::AudioBuffer<float>&, int meterStart) noexcept;
    [[nodiscard]] ConsoleMeterReading getMeter (const ConsoleChannelId&) const noexcept;
    void clearMeter (const ConsoleChannelId&) noexcept;
    void clearMeters() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
