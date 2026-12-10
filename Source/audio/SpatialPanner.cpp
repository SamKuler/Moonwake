#include "SpatialPanner.h"
#include "SpatialHeadphones.h"
#include "HeadphonePage.h"
#include "VirtualSpeakers.h"
#include "SpatialSpeakers.h"

#include <cmath>

namespace Spatial
{
namespace
{
// Match the master sample-peak meter's 20 dB/s release.
float peakRelease (int frames, double rate) noexcept
{
    return static_cast<float> (std::pow (10., -frames / rate));
}
}

struct Panner::Renderer
{
    static constexpr int block = Binaural::blockSize;
    Speakers speakers;
    Headphones ears;
    juce::Reverb reflections;
    juce::SmoothedValue<float> wet, level, ambience;
    double rate = 0;
    int channels = 0, left = -1, right = -1, lfe = -1;
    bool initial = true, active = false;
    Parameters rendering;
    OutputLayout outputLayout = OutputLayout::stereo;
    std::array<std::array<float, block>, maximumOutputChannels> output;
    std::array<float*, maximumOutputChannels> bus {};
    std::array<float, block> a, b;

    void prepare (const juce::AudioChannelSet& layout, double sampleRate)
    {
        rate = sampleRate;
        channels = layout.size();
        left = layout.getChannelIndexForType (juce::AudioChannelSet::left);
        right = layout.getChannelIndexForType (juce::AudioChannelSet::right);
        lfe = layout.getChannelIndexForType (juce::AudioChannelSet::LFE);
        for (size_t ch = 0; ch < bus.size(); ++ch) bus[ch] = output[ch].data();
        speakers.prepare (layout);
        // Dual mono is a playback fold on a stereo device. It has no panning stage.
        for (const auto& item : outputLayouts())
            if (item.layout != OutputLayout::dualMono && item.channels == layout) { outputLayout = item.layout; break; }
        if (channels == 2) ears.prepare (rate, 2);
        juce::Reverb::Parameters room;
        room.roomSize = .42f;
        room.damping = .65f;
        room.dryLevel = 0;
        room.wetLevel = .33f;
        reflections.setParameters (room);
        reflections.setSampleRate (rate);
        for (auto* value : { &wet, &level, &ambience }) value->reset (rate, 0.005);
        reset();
    }

    void reset() noexcept
    {
        initial = true;
        if (! active) return;
        active = false;
        ears.reset();
        speakers.reset();
        reflections.reset();
    }

    void render (juce::AudioBuffer<float>& buffer, int start, int count, double seconds,
                 const Parameters& requested, const SpeakerMap& stereoRoom, float roll) noexcept
    {
        const auto headphones = channels == 2 && requested.headphones;
        const bool bypass = requested.mode == Mode::direct;
        // Fade through the original stereo signal when replacing a renderer. A seek
        // starts a fresh voice at the requested position without an old room tail.
        const bool switching = active && (rendering.mode != requested.mode || rendering.headphones != headphones);
        if (! active && bypass) { initial = false; return; }
        if (! active)
        {
            wet.setCurrentAndTargetValue (initial ? 1.0f : 0.0f);
            ambience.setCurrentAndTargetValue (requested.room);
        }
        wet.setTargetValue (switching ? 0.0f : 1.0f);
        if (! switching)
        {
            rendering = requested;
            rendering.headphones = headphones;
        }
        const auto centre = at (rendering, seconds);
        auto positions = sources (rendering, centre);
        float width = rendering.width;
        if (rendering.mode == Mode::virtualStereo)
        {
            for (size_t i : { 0u, 1u }) positions[i] = stereoRoom.slots[i].position (positions[i]);
            const auto l = toCartesian (positions[0]);
            const auto r = toCartesian (positions[1]);
            width = juce::radiansToDegrees (std::acos (std::clamp (l.x * r.x + l.y * r.y + l.z * r.z, -1.f, 1.f)));
        }
        const bool pair = rendering.mode == Mode::pair || rendering.mode == Mode::virtualStereo;
        // At zero width both voices coincide, so each contributes half the sum.
        const float spread = pair ? std::min (1.0f, width / 60.0f) : 0.0f;
        // A reference distance of one metre gives unity gain. The soft
        // near-field limit keeps close passes finite as the source approaches.
        const auto gain = (1 + spread) / (1 + centre.distance);
        if (! active) level.setCurrentAndTargetValue (gain);
        level.setTargetValue (gain);
        ambience.setTargetValue (rendering.room);
        initial = false;
        active = true;

        const auto input = [&] (int channel) -> const float*
        {
            const auto feed = rendering.mode == Mode::virtualStereo ? stereoRoom.slots[static_cast<size_t> (channel)].input (channel) : channel;
            return feed < 0 ? nullptr : buffer.getReadPointer (feed == 0 ? left : right, start);
        };
        const auto* inL = input (0);
        const auto* inR = input (1);
        for (size_t i = 0; i < static_cast<size_t> (count); ++i)
        {
            const float scale = level.getNextValue();
            a[i] = scale * (pair ? (inL ? inL[i] : 0.f) : inL[i] + inR[i]);
            b[i] = pair && inR ? scale * inR[i] : 0;
        }
        if (rendering.headphones)
        {
            const std::array voices { Voice { a.data(), positions[0].azimuth, positions[0].elevation },
                                      Voice { b.data(), positions[1].azimuth, positions[1].elevation } };
            ears.render (std::span (voices).first (pair ? 2u : 1u), count, rendering, bus[0], bus[1], roll);
        }
        else
        {
            for (int ch = 0; ch < channels; ++ch) juce::FloatVectorOperations::clear (bus[static_cast<size_t> (ch)], count);
            speakers.render (0, a.data(), count, positions[0].azimuth, positions[0].elevation, bus.data());
            if (pair) speakers.render (1, b.data(), count, positions[1].azimuth, positions[1].elevation, bus.data());
        }

        if (! rendering.headphones && (ambience.isSmoothing() || ambience.getCurrentValue() > 0))
        {
            reflections.processStereo (a.data(), b.data(), count);
            const float trim = 1.0f / std::sqrt (static_cast<float> (channels - (lfe >= 0 ? 1 : 0)));
            for (size_t i = 0; i < static_cast<size_t> (count); ++i)
            {
                const float amount = ambience.getNextValue() * trim;
                for (int ch = 0; ch < channels; ++ch)
                {
                    const auto index = static_cast<size_t> (ch);
                    if (ch != lfe) output[index][i] += amount * (a[i] + speakers.roomRightMix (index) * (b[i] - a[i]));
                }
            }
            if (ambience.getCurrentValue() <= 0) reflections.reset();
        }

        const float from = wet.getCurrentValue(), to = wet.skip (count);
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto* result = bus[static_cast<size_t> (ch)];
            if (from >= 1 && to >= 1) buffer.copyFrom (ch, start, result, count);
            else
            {
                buffer.applyGainRamp (ch, start, count, 1 - from, 1 - to);
                buffer.addFromWithRamp (ch, start, result, count, from, to);
            }
        }
        if (switching && ! wet.isSmoothing())
        {
            reset();
            initial = false;
        }
    }
};

// All channel maps and filter state are prepared with the device stopped.
// The callback reads immutable pages and publishes only meter values.
struct Panner::Mixer
{
    struct Plan
    {
        std::array<Voice, maximumOutputChannels> channels {};
        int count = 0;
    };
    VirtualSpeakers matrix;
    std::vector<Plan> plans;
    Headphones filter;
    juce::AudioBuffer<float> routed;
    juce::SmoothedValue<float> mix;
    std::array<std::atomic<float>, maximumOutputChannels> peaks {};
    std::atomic<OutputLayout> layout { OutputLayout::stereo };
    std::atomic<ObjectAudio::NativeFallback> fallback { ObjectAudio::NativeFallback::none };
    std::atomic_bool native { false }, enabled { false };
    bool fresh = true;
    double rate = 0;
    int boundVoices = 0;
    float lastLeft = 0, lastRight = 0;

    void prepare (double deviceRate)
    {
        if (! juce::approximatelyEqual (rate, deviceRate))
        {
            rate = deviceRate;
            filter.prepare (rate, HeadphonePage::maximumVoices);
            mix.reset (rate, .005);
        }
        if (! plans.empty()) return;
        matrix.prepare();
        routed.setSize (maximumOutputChannels, Binaural::blockSize);
        plans.resize (outputLayouts().size());
        for (const auto& item : outputLayouts())
        {
            auto& plan = plans[static_cast<size_t> (item.layout)];
            for (const auto channel : item.channels.getChannelTypes())
            {
                const auto p = speakerPosition (channel);
                plan.channels[static_cast<size_t> (plan.count++)] =
                    { nullptr, p.azimuth, p.elevation, channel == juce::AudioChannelSet::LFE };
            }
        }
    }

    void reset() noexcept
    {
        if (boundVoices != 0) filter.reset();
        boundVoices = 0;
        fresh = true;
        enabled.store (false);
        native.store (false);
        fallback.store (ObjectAudio::NativeFallback::none);
        for (auto& peak : peaks) peak.store (0, std::memory_order_relaxed);
    }

    void process (juce::AudioBuffer<float>& buffer, int start, int n, const HeadphonePage& page,
                  int offset, const Parameters& request, const SpeakerBank& rooms, float roll) noexcept
    {
        if (fresh) mix.setCurrentAndTargetValue (request.headphones ? 1.f : 0.f);
        fresh = false;
        mix.setTargetValue (request.headphones ? 1.f : 0.f);
        if (! request.headphones && ! mix.isSmoothing())
        {
            if (boundVoices != 0) { reset(); fresh = false; }
            return;
        }
        const auto* step = page.controls.empty() ? nullptr : &page.controls[static_cast<size_t> (offset / HeadphonePage::stride)];
        const auto* frame = step ? step->frame.get() : nullptr;
        const bool useObjects = frame && frame->native.getNumChannels() > 0 && request.renderer != Spatial::Renderer::speakers;
        const auto choice = frame && request.renderer != Spatial::Renderer::speakers ? Layout::source : request.layout;
        const auto actual = virtualLayout (page.layout, choice);
        auto& plan = plans[static_cast<size_t> (actual)];
        const int numVoices = useObjects ? frame->native.getNumChannels() : plan.count;
        const bool changed = boundVoices != 0 && (boundVoices != numVoices || native.load() != useObjects || layout.load() != actual);
        if (changed) filter.reset();
        boundVoices = numVoices;
        native.store (useObjects);
        layout.store (actual);
        fallback.store (frame ? frame->fallback : ObjectAudio::NativeFallback::none);
        enabled.store (true);

        std::array<const float*, maximumOutputChannels> planes {};
        for (int i = 0; i < plans[static_cast<size_t> (page.layout)].count; ++i)
            planes[static_cast<size_t> (i)] = page.pcm.getReadPointer (i, offset);
        const auto* bass = matrix.route (page.layout, actual, planes.data(), routed.getArrayOfWritePointers(), n);
        const auto decay = peakRelease (n, rate);
        std::array<Voice, HeadphonePage::maximumVoices> voices {};
        const auto& room = rooms[static_cast<size_t> (actual)];
        for (int i = 0; i < plan.count; ++i)
        {
            const auto index = static_cast<size_t> (i);
            const auto& entry = room.slots[index];
            const int feed = useObjects ? i : entry.input (i);
            auto& peak = peaks[index];
            const auto p = feed < 0 ? 0.f : routed.getMagnitude (feed, 0, n);
            peak.store (changed ? p : std::max (p, decay * peak.load (std::memory_order_relaxed)), std::memory_order_relaxed);
            const auto& speaker = plan.channels[index];
            const auto direction = entry.position ({ speaker.azimuth, speaker.elevation });
            voices[index] = { feed < 0 ? nullptr : routed.getReadPointer (feed), direction.azimuth, direction.elevation, speaker.lfe };
        }
        if (useObjects)
            for (int v = 0; v < numVoices; ++v)
            {
                const auto i = static_cast<size_t> (v);
                const auto point = frame->positions[i][static_cast<size_t> (step->index)];
                voices[i] = { page.pcm.getReadPointer (maximumOutputChannels + v, offset),
                              point.azimuth, point.elevation, frame->lfe[i] };
            }
        auto* left = buffer.getWritePointer (0, start);
        auto* right = buffer.getWritePointer (1, start);
        float a[Binaural::blockSize], b[Binaural::blockSize];
        auto count = static_cast<size_t> (numVoices);
        if (bass) voices[count++] = { bass, 0, 0, true };
        filter.render ({ voices.data(), count }, n, request, a, b, roll);
        for (int i = 0; i < n; ++i)
        {
            const float w = mix.getNextValue();
            const float blend = changed ? static_cast<float> (i + 1) / static_cast<float> (n) : 1.f;
            left[i] = std::lerp (left[i], std::lerp (lastLeft, a[i], blend), w);
            right[i] = std::lerp (right[i], std::lerp (lastRight, b[i], blend), w);
        }
        lastLeft = a[n - 1];
        lastRight = b[n - 1];
    }
};

Panner::Panner() : mixer (std::make_unique<Mixer>()), renderer (std::make_unique<Renderer>()) {}
Panner::~Panner() = default;

void Panner::prepare (const juce::AudioChannelSet& layout, double rate)
{
    renderer->prepare (layout, rate);
    if (layout == juce::AudioChannelSet::stereo()) mixer->prepare (rate);
    mixer->reset();
}

void Panner::reset() noexcept
{
    renderer->reset();
    mixer->reset();
}

Monitor Panner::status() const noexcept
{
    Monitor result;
    result.binaural = mixer->enabled.load();
    result.native = mixer->native.load();
    result.layout = mixer->layout.load();
    result.fallback = mixer->fallback.load();
    for (size_t ch = 0; ch < result.peaks.size(); ++ch)
        result.peaks[ch] = mixer->peaks[ch].load (std::memory_order_relaxed);
    return result;
}

void Panner::monitor (juce::AudioBuffer<float>& buffer, int start, int count, const HeadphonePage& page, int offset) noexcept
{
    const auto& snapshot = consumeSettings();
    Parameters settings = snapshot;
    const float roll = tracking.read().apply (settings);
    for (int i = 0; i < count;)
    {
        const int untilUpdate = page.controls.empty() ? Binaural::blockSize
                             : HeadphonePage::stride - (offset + i) % HeadphonePage::stride;
        const int block = std::min (untilUpdate, count - i);
        mixer->process (buffer, start + i, block, page, offset + i, settings, snapshot.virtualRooms, roll);
        i += block;
    }
}

void Panner::setSettings (Settings settings)
{
    // Each side owns one slot. Exchanging the third transfers the newest complete
    // path without making the audio thread wait for a drag or a state restore.
    if (! settings.headphones) tracking.stop();
    published = sanitise (settings);
    edits[writer] = published;
    writer = middle.exchange (writer | dirty, std::memory_order_acq_rel) & ~dirty;
}

const Settings& Panner::consumeSettings() noexcept
{
    if (middle.load (std::memory_order_acquire) & dirty)
        reader = middle.exchange (reader, std::memory_order_acq_rel) & ~dirty;
    return edits[reader];
}

void Panner::process (juce::AudioBuffer<float>& buffer, int start, int count, double seconds) noexcept
{
    if (renderer->left < 0 || renderer->right < 0 || buffer.getNumChannels() < renderer->channels) return;
    const auto& snapshot = consumeSettings();
    Parameters settings = snapshot;
    if (movable (settings.mode) && (renderer->channels != 2 || ! settings.headphones))
        renderer->speakers.setPositions (snapshot.map (renderer->outputLayout, false));
    if (settings.mode == Mode::virtualStereo && (renderer->channels != 2 || ! settings.headphones))
        settings.mode = Mode::direct;
    const float roll = tracking.read().apply (settings);
    for (int offset = 0; offset < count; offset += Renderer::block)
        renderer->render (buffer, start + offset, std::min (count - offset, Renderer::block),
                          seconds + offset / renderer->rate, settings, snapshot.map (OutputLayout::stereo, true), roll);
}
}
