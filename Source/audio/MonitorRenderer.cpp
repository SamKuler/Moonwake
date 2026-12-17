#include "MonitorRenderer.h"
#include "AppleSpatialMixer.h"
#include "ChannelRouter.h"
#include "SpatialHeadphones.h"

#include <algorithm>
#include <cmath>

struct MonitorRenderer::BinauralBus
{
    BinauralBus (const OutputLayoutDescription& bus, double rate)
        : layout (bus.layout), channels (bus.channels.size()),
          lfe (bus.channels.getChannelIndexForType (juce::AudioChannelSet::LFE))
    {
        for (int slot = 0; slot < channels; ++slot)
            nominal[static_cast<size_t> (slot)] = Spatial::speakerPosition (bus.channels.getTypeOfChannel (slot));
        ears.prepare (rate, channels);
    }

    void render (const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>& stereo, int count,
                 const Spatial::Settings& snapshot, const Spatial::Parameters& listener,
                 float roll) noexcept
    {
        std::array<Spatial::Voice, maximumOutputChannels> sources {};
        const auto voices = std::span (sources).first (static_cast<size_t> (channels));
        const auto& room = snapshot.map (layout, true);
        for (int slot = 0; slot < channels; ++slot)
        {
            const auto index = static_cast<size_t> (slot);
            const auto& edit = room.slots[index];
            const int feed = edit.input (slot);
            if (feed < 0) continue;

            auto position = nominal[index];
            if (layout == OutputLayout::stereo)
                position.azimuth = slot == 0 ? -listener.speakerAngle : listener.speakerAngle;
            position = edit.position (position);
            // Keep the history with the input so a speaker swap crossfades its direction.
            voices[static_cast<size_t> (feed)] = { input.getReadPointer (feed), position.azimuth,
                                                   position.elevation, slot == lfe };
        }

        for (int offset = 0; offset < count;)
        {
            const int n = std::min (count - offset, Spatial::Binaural::blockSize);
            ears.render (voices, n, listener, stereo.getWritePointer (0, offset), stereo.getWritePointer (1, offset),
                         roll, snapshot.hrtf.get());
            offset += n;
            for (auto& voice : voices)
                if (voice.samples) voice.samples += n;
        }
    }

    const OutputLayout layout;
    const int channels, lfe;
    std::array<Spatial::Position, maximumOutputChannels> nominal {};
    Spatial::Headphones ears;
};

MonitorRenderer::MonitorRenderer() = default;
MonitorRenderer::~MonitorRenderer() = default;

juce::Result MonitorRenderer::prepare (MonitorMode mode, const juce::AudioChannelSet& layout, double rate, int maxBlock)
{
    apple.reset();
    binaural.reset();
    if (! std::isfinite (rate) || rate <= 0 || maxBlock <= 0)
        return juce::Result::fail ("Invalid headphone monitor rate or block size.");
    if (mode == MonitorMode::apple)
    {
        auto mixer = std::make_unique<AppleSpatialMixer>();
        // The Apple headphone bed measures +10 dB in the LFE passband.
        // Match the per-ear fold at the input to retain Apple's low-pass response.
        const auto lfeGain = Spatial::Headphones::lfeFold * juce::Decibels::decibelsToGain (-10.0f);
        if (auto result = mixer->prepare (layout, rate, maxBlock, lfeGain); result.failed()) return result;
        apple = std::move (mixer);
    }
    else if (mode == MonitorMode::binaural)
    {
        for (const auto& bus : outputLayouts())
            if (bus.layout != OutputLayout::dualMono && bus.channels == layout)
            {
                binaural = std::make_unique<BinauralBus> (bus, rate);
                break;
            }
        if (! binaural) return juce::Result::fail ("The headphone monitor requires a supported speaker layout.");
    }
    else return juce::Result::fail ("Select a headphone monitor mode.");

    sourceLayout = layout;
    dryStereo.setSize (2, maxBlock);
    wet.reset (rate, .005);
    fresh = true;
    return juce::Result::ok();
}

void MonitorRenderer::reset() noexcept
{
    if (apple) apple->reset();
    if (binaural) binaural->ears.reset();
    fresh = true;
}

bool MonitorRenderer::process (const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>& stereo, int count,
                               const Spatial::Settings& snapshot, Spatial::HeadPose pose) noexcept
{
    if ((! apple && ! binaural) || count <= 0 || count > dryStereo.getNumSamples()
        || input.getNumChannels() < sourceLayout.size() || input.getNumSamples() < count
        || stereo.getNumChannels() < 2 || stereo.getNumSamples() < count)
        return false;

    const float target = snapshot.monitorBypassed ? 0.f : 1.f;
    if (fresh) wet.setCurrentAndTargetValue (target);
    // The first block returning from a full bypass starts without the old room tail.
    else if (! snapshot.monitorBypassed && wet.getCurrentValue() <= 0.f) reset();
    fresh = false;
    wet.setTargetValue (target);
    if (snapshot.monitorBypassed && ! wet.isSmoothing())
    {
        ChannelRouter::route (input, sourceLayout, stereo, stereoLayout, 0, count);
        return true;
    }

    Spatial::Parameters listener = snapshot;
    listener.headphones = true;
    const float roll = pose.apply (listener);
    if (apple)
    {
        if (! apple->process (input, stereo, count, listener.yaw, listener.pitch, roll)) return false;
        for (int ear = 0; ear < 2; ++ear)
            stereo.applyGain (ear, 0, count, Spatial::Headphones::outputGain);
    }
    else binaural->render (input, stereo, count, snapshot, listener, roll);
    if (wet.isSmoothing())
    {
        ChannelRouter::route (input, sourceLayout, dryStereo, stereoLayout, 0, count);
        auto* left = stereo.getWritePointer (0);
        auto* right = stereo.getWritePointer (1);
        for (int i = 0; i < count; ++i)
        {
            const auto amount = wet.getNextValue();
            left[i] = std::lerp (dryStereo.getSample (0, i), left[i], amount);
            right[i] = std::lerp (dryStereo.getSample (1, i), right[i], amount);
        }
    }
    return true;
}

int MonitorRenderer::latencySamples() const noexcept
{
    // Direct convolution adds no buffering. Acoustic arrivals vary by ear and direction.
    return apple ? apple->latencySamples() : 0;
}
