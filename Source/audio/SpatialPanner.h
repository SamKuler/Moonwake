#pragma once

#include "SpatialMonitor.h"
#include "ObjectMix.h"
#include "HeadTracking.h"
#include "OutputLayout.h"

#include <atomic>
#include <memory>

namespace Spatial
{
// The message thread publishes whole edits. Only consumed PCM advances the renderer.
struct HeadphonePage;
class ObjectVoiceMixer;
class Panner
{
public:
    HeadTracking tracking;
    Panner();
    ~Panner();
    void prepare (const juce::AudioChannelSet&, double sampleRate);
    void reset() noexcept;
    void setSettings (Settings);
    void setObjectMix (const ObjectAudio::ObjectMix&);
    const ObjectAudio::ObjectMix& objectMix() const noexcept { return publishedObjects; }
    void setMonitorMode (MonitorMode) noexcept;
    const Settings& consumeSettings() noexcept;
    Settings getSettings() const { return published; }
    void process (juce::AudioBuffer<float>&, int start, int count, double seconds,
                  OutputLayout source = OutputLayout::stereo,
                  const juce::AudioBuffer<float>* original = nullptr, int originalStart = 0) noexcept;
    void monitor (juce::AudioBuffer<float>&, int start, int count, const HeadphonePage&, int offset, uint64_t generation = 0,
                  double seconds = 0.) noexcept;
    Monitor status() const noexcept;

private:
    MonitorMode monitorMode = MonitorMode::speakers;
    struct Mixer;
    std::unique_ptr<Mixer> mixer;
    struct Renderer;
    std::unique_ptr<Renderer> renderer;
    void publish();
    Settings published;
    ObjectAudio::ObjectMix publishedObjects;
    struct Snapshot { Settings settings; ObjectAudio::ObjectMix objects; };
    std::array<Snapshot, 3> edits {};
    std::unique_ptr<ObjectVoiceMixer> objectRender;
    static constexpr unsigned dirty = 4;
    unsigned writer = 0, reader = 1;
    std::atomic<unsigned> middle { 2 };
};
}
