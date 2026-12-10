#pragma once

#include "SpatialMonitor.h"
#include "HeadTracking.h"
#include "OutputLayout.h"

#include <atomic>
#include <memory>

namespace Spatial
{
// The message thread publishes whole edits. Only consumed PCM advances the renderer.
struct HeadphonePage;
class Panner
{
public:
    HeadTracking tracking;
    Panner();
    ~Panner();
    void prepare (const juce::AudioChannelSet&, double sampleRate);
    void reset() noexcept;
    void setSettings (Settings);
    Settings getSettings() const { return published; }
    void process (juce::AudioBuffer<float>&, int start, int count, double seconds) noexcept;
    void monitor (juce::AudioBuffer<float>&, int start, int count, const HeadphonePage&, int offset) noexcept;
    Monitor status() const noexcept;

private:
    const Settings& consumeSettings() noexcept;
    struct Mixer;
    std::unique_ptr<Mixer> mixer;
    struct Renderer;
    std::unique_ptr<Renderer> renderer;
    Settings published;
    std::array<Settings, 3> edits {};
    static constexpr unsigned dirty = 4;
    unsigned writer = 0, reader = 1;
    std::atomic<unsigned> middle { 2 };
};
}
