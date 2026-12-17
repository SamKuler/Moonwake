#include "SpatialPanner.h"
#include "ChannelRouter.h"
#include "SpatialHeadphones.h"
#include "ObjectVoiceMixer.h"
#include "HeadphonePage.h"
#include "VirtualSpeakers.h"
#include "SpatialSpeakers.h"
#include "SpatialUpmixer.h"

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
    Upmixer upmixer;
    struct Bed
    {
        int count = 0, lfe = -1;
        std::array<Position, maximumOutputChannels> positions {};
        juce::AudioBuffer<float> routes;
        bool canExpand = false;
    };
    std::array<Bed, static_cast<size_t> (OutputLayout::dualMono) + 1> beds {};
    Speakers fieldSpeakers;
    std::array<juce::SmoothedValue<float>, maximumOutputChannels> distances, fieldBlend;
    bool fieldFresh = true, fieldTail = false;
    Headphones ears;
    juce::Reverb reflections;
    juce::SmoothedValue<float> wet, level, ambience, earMix;
    double rate = 0;
    int channels = 0, left = -1, right = -1, lfe = -1;
    bool initial = true, active = false;
    Parameters rendering;
    std::array<int, 2> feeds { 0, 1 };
    OutputLayout outputLayout = OutputLayout::stereo;
    std::array<std::array<float, block>, maximumOutputChannels> output;
    std::array<float*, maximumOutputChannels> bus {};
    std::array<float, block> a, b, earL, earR;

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
        outputLayout = OutputLayout::stereo;
        for (const auto& item : outputLayouts())
            if (item.layout != OutputLayout::dualMono && item.channels == layout) { outputLayout = item.layout; break; }
        upmixer.prepare (outputLayout, rate);
        fieldSpeakers.prepare (layout);
        for (const auto& input : outputLayouts())
        {
            auto& bed = beds[static_cast<size_t> (input.layout)];
            bed.canExpand = canUpmix (input.layout, outputLayout);
            bed.count = input.channels.size();
            bed.lfe = input.channels.getChannelIndexForType (juce::AudioChannelSet::LFE);
            // One impulse per channel captures the router's exact fold and normalisation.
            juce::AudioBuffer<float> impulses (bed.count, bed.count);
            impulses.clear();
            for (int i = 0; i < bed.count; ++i)
            {
                bed.positions[static_cast<size_t> (i)] = speakerPosition (input.channels.getTypeOfChannel (i));
                impulses.setSample (i, i, 1.f);
            }
            bed.routes.setSize (channels, bed.count);
            ChannelRouter::route (impulses, input.channels, bed.routes, layout, 0, bed.count);
        }
        for (auto& blend : fieldBlend) blend.reset (rate, .005);
        for (auto& gain : distances) gain.reset (rate, .005);
        if (channels == 2) ears.prepare (rate, 2);
        juce::Reverb::Parameters room;
        room.roomSize = .42f;
        room.damping = .65f;
        room.dryLevel = 0;
        room.wetLevel = .33f;
        reflections.setParameters (room);
        reflections.setSampleRate (rate);
        for (auto* value : { &wet, &level, &ambience, &earMix }) value->reset (rate, 0.005);
        reset();
    }

    void reset() noexcept
    {
        initial = true;
        fieldSpeakers.reset();
        for (auto& blend : fieldBlend) blend.setCurrentAndTargetValue (0);
        fieldTail = false;
        fieldFresh = true;
        if (! active) return;
        active = false;
        ears.reset();
        speakers.reset();
        reflections.reset();
    }

    // Work on a separate block so a rotated channel never feeds the next channel's input.
    void renderField (juce::AudioBuffer<float>& buffer, int start, int count, double seconds,
                      const Settings& settings, OutputLayout source, const juce::AudioBuffer<float>* original,
                      int originalStart, bool directOut, bool objectBed = false) noexcept
    {
        const bool expanded = settings.upmix && settings.upmixAmount > 0 && beds[static_cast<size_t> (source)].canExpand;
        const bool raw = original && ! expanded;
        const auto layout = expanded ? outputLayout : source;
        const auto& bed = beds[static_cast<size_t> (layout)];
        // Object positions belong to the programme and never inherit PCM channel edits.
        const SourcePositions unedited;
        const auto& positions = objectBed ? unedited : settings.field (layout);
        const bool enabled = settings.fieldActive();
        const bool rotate = enabled && (settings.motion != Motion::still || ! FieldTransform (settings, seconds).identity());
        const bool activeField = rotate || (enabled && ! positions.empty());
        if (! activeField && ! fieldTail)
        {
            fieldFresh = false;
            return;
        }
        static constexpr SpeakerMap nominal {};
        fieldSpeakers.setPositions (directOut ? settings.map (outputLayout, false) : nominal);
        if (! fieldTail) fieldSpeakers.reset();
        const auto& input = raw ? *original : buffer;
        const int from = raw ? originalStart : start;
        for (int k = 0; k < count; k += block)
        {
            const int n = std::min (block, count - k);
            const FieldTransform transform (settings, seconds + k / rate);
            fieldTail = false;
            for (int ch = 0; ch < channels; ++ch) juce::FloatVectorOperations::clear (bus[static_cast<size_t> (ch)], n);
            for (int ch = 0; ch < bed.count && ch < input.getNumChannels(); ++ch)
            {
                if (ch == bed.lfe) continue;
                const auto index = static_cast<size_t> (ch);
                auto& blend = fieldBlend[index];
                const bool moved = enabled && (rotate || positions.find (index) != nullptr);
                if (fieldFresh) blend.setCurrentAndTargetValue (moved ? 1.f : 0.f);
                blend.setTargetValue (moved ? 1.f : 0.f);
                if (! moved && ! blend.isSmoothing()) continue;
                const auto p = transform.project (positions.resolve (index, bed.positions[index], transform.time()));
                auto& gain = distances[index];
                const auto next = FieldTransform::gain (p.distance);
                if (fieldFresh || blend.getCurrentValue() <= 0) gain.setCurrentAndTargetValue (next);
                else gain.setTargetValue (next);
                const auto* samples = input.getReadPointer (ch, from + k);
                for (int i = 0; i < n; ++i)
                {
                    const auto t = static_cast<size_t> (i);
                    b[t] = samples[i] * blend.getNextValue();
                    a[t] = b[t] * gain.getNextValue();
                }
                fieldTail |= moved || blend.isSmoothing();
                // Replace just this voice. Unedited routes, including folded LFE, stay on the dry bus.
                for (int out = 0; out < channels; ++out)
                    if (const auto dry = bed.routes.getSample (out, ch); dry > 0)
                        juce::FloatVectorOperations::addWithMultiply (bus[static_cast<size_t> (out)], b.data(), -dry, n);
                fieldSpeakers.render (ch, a.data(), n, p.azimuth, p.elevation, bus.data());
            }
            for (int ch = 0; ch < channels; ++ch)
                if (ch != lfe) buffer.addFrom (ch, start + k, bus[static_cast<size_t> (ch)], n);
            fieldFresh = false;
        }
    }

    void render (juce::AudioBuffer<float>& buffer, int start, int count, double seconds,
                 const Parameters& requested, const SpeakerMap& stereoRoom, float roll, const HrtfProfile* hrtf,
                 const Settings& snapshot, const float* mono) noexcept
    {
        const auto headphones = channels == 2 && requested.headphones;
        const bool bypass = requested.mode == Mode::direct;
        if (! active && bypass) { initial = false; return; }
        // Keep the renderer and its filter history when only the positions change.
        // Fade through the dry path only when adding, removing or rewiring voices.
        const auto voiceCount = [] (Mode mode) { return mode == Mode::direct ? 0 : mode == Mode::point ? 1 : 2; };
        const auto nextFeeds = requested.mode == Mode::virtualStereo
                             ? std::array { stereoRoom.slots[0].input (0), stereoRoom.slots[1].input (1) }
                             : std::array { 0, 1 };
        const bool switching = active && (voiceCount (rendering.mode) != voiceCount (requested.mode) || feeds != nextFeeds);
        if (! active)
        {
            wet.setCurrentAndTargetValue (initial ? 1.0f : 0.0f);
            ambience.setCurrentAndTargetValue (requested.room);
            earMix.setCurrentAndTargetValue (headphones ? 1.f : 0.f);
        }
        wet.setTargetValue (switching ? 0.0f : 1.0f);
        if (! switching)
        {
            feeds = nextFeeds;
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
            if (snapshot.fieldActive())
            {
                const FieldTransform transform (snapshot, seconds);
                for (size_t i : { 0u, 1u })
                {
                    const auto source = fieldSource (snapshot, OutputLayout::stereo, static_cast<int> (i), positions[i], true, seconds);
                    if (source.feed >= 0) positions[i] = transform.project (source.position);
                }
            }
        }
        const bool pair = voiceCount (rendering.mode) == 2;
        // At zero width both voices coincide, so each contributes half the sum.
        const float spread = pair ? std::min (1.0f, width / 60.0f) : 0.0f;
        // A reference distance of one metre gives unity gain. The soft
        // near-field limit keeps close passes finite as the source approaches.
        const bool fieldEars = snapshot.fieldActive() && rendering.mode == Mode::virtualStereo;
        const auto gain = (1 + spread) / (1 + centre.distance);
        if (! active) level.setCurrentAndTargetValue (gain);
        level.setTargetValue (gain);
        ambience.setTargetValue (rendering.room);
        initial = false;
        active = true;

        const auto input = [&] (int channel) -> const float*
        {
            const auto feed = feeds[static_cast<size_t> (channel)];
            return feed < 0 ? nullptr : buffer.getReadPointer (feed == 0 ? left : right, start);
        };
        const auto* inL = mono ? mono : input (0);
        const auto* inR = mono ? mono : input (1);
        for (size_t i = 0; i < static_cast<size_t> (count); ++i)
        {
            const float scale = level.getNextValue();
            a[i] = scale * (pair ? (inL ? inL[i] : 0.f) : inL[i] + inR[i]);
            b[i] = pair && inR ? scale * inR[i] : 0;
            if (fieldEars)
            {
                a[i] *= FieldTransform::gain (positions[0].distance);
                b[i] *= FieldTransform::gain (positions[1].distance);
            }
        }
        earMix.setTargetValue (rendering.headphones ? 1.f : 0.f);
        const bool blending = earMix.isSmoothing();
        if (rendering.headphones || blending)
        {
            const std::array voices { Voice { a.data(), positions[0].azimuth, positions[0].elevation },
                                      Voice { b.data(), positions[1].azimuth, positions[1].elevation } };
            ears.render (std::span (voices).first (pair ? 2u : 1u), count, rendering,
                         blending ? earL.data() : bus[0], blending ? earR.data() : bus[1], roll, hrtf);
        }
        if (! rendering.headphones || blending)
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

        if (blending)
        {
            for (size_t i = 0; i < static_cast<size_t> (count); ++i)
            {
                const auto amount = earMix.getNextValue();
                output[0][i] = std::lerp (output[0][i], earL[i], amount);
                output[1][i] = std::lerp (output[1][i], earR[i], amount);
            }
            if (! earMix.isSmoothing())
            {
                if (rendering.headphones) speakers.reset();
                else ears.reset();
            }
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
        ObjectVoiceMixer::Bus bus;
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
            plan.bus.prepare (item.channels);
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
                  int offset, const Parameters& request, const SpeakerBank& rooms, float roll,
                  const HrtfProfile* hrtf, ObjectVoiceMixer& objects, const Settings& snapshot,
                  const FieldTransform* transform) noexcept
    {
        if (fresh) mix.setCurrentAndTargetValue (request.headphones ? 1.f : 0.f);
        fresh = false;
        mix.setTargetValue (request.headphones ? 1.f : 0.f);
        // Both sides of a monitor crossfade must include the same object mutes and trims.
        if (! request.headphones || mix.isSmoothing())
            objects.render (objects.primary, buffer, start, n);
        if (! request.headphones && ! mix.isSmoothing())
        {
            if (boundVoices != 0) { reset(); fresh = false; }
            return;
        }
        const auto* step = page.controls.empty() ? nullptr : &page.controls[static_cast<size_t> (offset / HeadphonePage::stride)];
        const auto* frame = step ? step->frame.get() : nullptr;
        const bool useObjects = frame && frame->native.getNumChannels() > 0 && request.renderer != Spatial::Renderer::speakers;
        // A missing virtual reference only affects virtual-speaker playback.
        // Independent native voices can still feed the binaural renderer.
        if (frame && ! useObjects && frame->speakers.getNumChannels() == 0)
        {
            reset();
            return;
        }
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
        if (objects.active && ! useObjects)
        {
            objects.render (plan.bus, routed, 0, n);
            bass = nullptr; // The alternate speaker render already distributes the LFE.
        }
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
            auto direction = entry.position ({ speaker.azimuth, speaker.elevation });
            if (transform && ! objects.active && ! useObjects && ! speaker.lfe && feed >= 0)
            {
                if (! frame)
                    direction = fieldSource (snapshot, actual, i, { speaker.azimuth, speaker.elevation }, true, transform->time()).position;
                direction = transform->project (direction);
                routed.applyGain (feed, 0, n, FieldTransform::gain (direction.distance));
            }
            voices[index] = { feed < 0 ? nullptr : routed.getReadPointer (feed), direction.azimuth, direction.elevation, speaker.lfe };
        }
        if (useObjects)
            for (int v = 0; v < numVoices; ++v)
            {
                const auto i = static_cast<size_t> (v);
                if (objects.active)
                {
                    voices[i] = objects.voices[i];
                    continue;
                }
                const auto point = frame->positions[i][static_cast<size_t> (step->index)];
                voices[i] = { page.pcm.getReadPointer (maximumOutputChannels + v, offset),
                              point.azimuth, point.elevation, frame->lfe[i] };
            }
        auto* left = buffer.getWritePointer (0, start);
        auto* right = buffer.getWritePointer (1, start);
        float a[Binaural::blockSize], b[Binaural::blockSize];
        auto count = static_cast<size_t> (numVoices);
        if (bass) voices[count++] = { bass, 0, 0, true };
        filter.render ({ voices.data(), count }, n, request, a, b, roll, hrtf);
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

Panner::Panner() : mixer (std::make_unique<Mixer>()), renderer (std::make_unique<Renderer>()),
                   objectRender (std::make_unique<ObjectVoiceMixer>()) {}
Panner::~Panner() = default;

void Panner::prepare (const juce::AudioChannelSet& layout, double rate)
{
    renderer->prepare (layout, rate);
    objectRender->prepare (layout, rate);
    if (layout == juce::AudioChannelSet::stereo()) mixer->prepare (rate);
    mixer->reset();
}

void Panner::reset() noexcept
{
    renderer->reset();
    renderer->upmixer.reset();
    mixer->reset();
    objectRender->reset();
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

void Panner::monitor (juce::AudioBuffer<float>& buffer, int start, int count, const HeadphonePage& page, int offset, uint64_t generation, double seconds) noexcept
{
    const bool before = monitorMode == MonitorMode::before && renderer->channels == 2;
    if (page.controls.empty() && (! before || page.layout == OutputLayout::mono))
    {
        process (buffer, start, count, seconds, page.layout, &page.pcm, offset);
        return;
    }
    const auto& snapshot = consumeSettings();
    Parameters settings = snapshot;
    settings.headphones = before && ! settings.monitorBypassed;
    const float roll = tracking.read().apply (settings);
    for (int i = 0; i < count;)
    {
        const int untilUpdate = page.controls.empty() ? Binaural::blockSize
                             : HeadphonePage::stride - (offset + i) % HeadphonePage::stride;
        const int block = std::min (untilUpdate, count - i);
        std::optional<FieldTransform> field;
        if (settings.fieldActive()) field.emplace (settings, seconds + i / renderer->rate);
        if (! page.controls.empty())
        {
            objectRender->begin (page, offset + i, block, edits[reader].objects, generation, settings.bypassed,
                                 field ? &*field : nullptr);
            if (! before)
            {
                static constexpr SpeakerMap nominal {};
                const bool directOut = monitorMode == MonitorMode::speakers;
                objectRender->primary.speakers.setPositions (directOut ? snapshot.map (renderer->outputLayout, false) : nominal);
                objectRender->render (objectRender->primary, buffer, start + i, block);
                if (! objectRender->active && (field || renderer->fieldTail))
                    renderer->renderField (buffer, start + i, block, seconds + i / renderer->rate, snapshot,
                                           renderer->outputLayout, nullptr, 0, directOut, true);
            }
        }
        else if (objectRender->active) objectRender->reset();
        if (before)
        {
            // Monitor bypass leaves scene processing active on the dry speaker feed.
            if (page.controls.empty() && ! settings.headphones)
                renderer->renderField (buffer, start + i, block, seconds + i / renderer->rate, snapshot,
                                       page.layout, &page.pcm, offset + i, false);
            mixer->process (buffer, start + i, block, page, offset + i, settings, snapshot.virtualRooms, roll,
                            snapshot.hrtf.get(), *objectRender, snapshot, field ? &*field : nullptr);
        }
        i += block;
    }
}

void Panner::setMonitorMode (MonitorMode mode) noexcept
{
    if (monitorMode == mode) return;
    monitorMode = mode;
    reset();
}

void Panner::setSettings (Settings settings)
{
    // Each side owns one slot. Exchanging the third transfers the newest complete
    // path without making the audio thread wait for a drag or a state restore.
    // The reader borrows its profile only within this slot. Only the writer
    // replaces shared owners, including the last owner of a retired profile.
    published = sanitise (settings);
    publish();
}

void Panner::setObjectMix (const ObjectAudio::ObjectMix& mix)
{
    publishedObjects = mix;
    publish();
}

void Panner::publish()
{
    edits[writer] = { published, publishedObjects };
    writer = middle.exchange (writer | dirty, std::memory_order_acq_rel) & ~dirty;
}

const Settings& Panner::consumeSettings() noexcept
{
    if (middle.load (std::memory_order_acquire) & dirty)
        reader = middle.exchange (reader, std::memory_order_acq_rel) & ~dirty;
    return edits[reader].settings;
}

void Panner::process (juce::AudioBuffer<float>& buffer, int start, int count, double seconds, OutputLayout source, const juce::AudioBuffer<float>* original,
                      int originalStart) noexcept
{
    if (renderer->left < 0 || renderer->right < 0 || buffer.getNumChannels() < renderer->channels) return;
    const auto& snapshot = consumeSettings();
    Parameters settings = snapshot;
    if (settings.bypassed) settings.upmix = false;
    renderer->upmixer.process (buffer, start, count, source, settings);
    const bool directOut = monitorMode == MonitorMode::speakers;
    const bool before = monitorMode == MonitorMode::before && ! settings.monitorBypassed;
    if (! before && source != OutputLayout::mono)
        renderer->renderField (buffer, start, count, seconds, snapshot, source, original, originalStart, directOut);
    if (source != OutputLayout::stereo && source != OutputLayout::mono) return;
    const bool monoSource = source == OutputLayout::mono;
    if (monoSource && (settings.mode != Mode::point || settings.bypassed)) return;
    settings.mode = settings.effectiveMode (monitorMode);
    settings.headphones = before;
    if (! directOut && ! settings.headphones) settings.room = 0;
    if (movable (settings.mode) && ! settings.headphones)
    {
        // A hardware port swap or speaker correction must never move a virtual source.
        static constexpr SpeakerMap nominal {};
        renderer->speakers.setPositions (directOut ? snapshot.map (renderer->outputLayout, false) : nominal);
    }
    const float roll = tracking.read().apply (settings);
    for (int offset = 0; offset < count; offset += Renderer::block)
        renderer->render (buffer, start + offset, std::min (count - offset, Renderer::block),
                          seconds + offset / renderer->rate, settings, snapshot.map (OutputLayout::stereo, true), roll,
                          snapshot.hrtf.get(), snapshot,
                          monoSource && original ? original->getReadPointer (0, originalStart + offset) : nullptr);
}
}
