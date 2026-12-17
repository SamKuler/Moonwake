#pragma once

#include "HeadphonePage.h"
#include "ObjectMix.h"
#include "SpatialHeadphones.h"
#include "SpatialSpeakers.h"
#include <utility>

namespace Spatial
{
// The decoder's original speaker render remains authoritative until an object
// is edited. The alternate path uses the time-aligned reconstructed voices.
class ObjectVoiceMixer
{
    static constexpr int block = HeadphonePage::stride;
    static constexpr int capacity = HeadphonePage::maximumVoices;
    static_assert (capacity == ObjectAudio::ObjectMix::capacity);
    using Frame = ObjectAudio::HeadphoneFrame;
    using Audio = juce::AudioBuffer<float>;
    using Set = juce::AudioChannelSet;
public:
    struct Bus
    {
        Speakers speakers;
        std::array<Set::ChannelType, maximumOutputChannels> roles {};
        int channels = 0, lfe = -1;

        void prepare (const Set& layout)
        {
            speakers.prepare (layout);
            channels = layout.size();
            lfe = layout.getChannelIndexForType (Set::LFE);
            for (int i = 0; i < channels; ++i) roles[static_cast<size_t> (i)] = layout.getTypeOfChannel (i);
        }
    };

    void prepare (const Set& layout, double rate)
    {
        primary.prepare (layout);
        blend.reset (rate, .005);
        for (auto& gain : gains) gain.reset (rate, .005);
        reset();
    }

    void reset() noexcept
    {
        primary.speakers.reset();
        blend.setCurrentAndTargetValue (0);
        for (auto& gain : gains) gain.setCurrentAndTargetValue (1.f);
        active = false;
        fresh = true;
        previousBus = nullptr;
    }

    void begin (const HeadphonePage& page, int offset, int n, const ObjectAudio::ObjectMix& mix,
                uint64_t generation, bool bypassPosition, const FieldTransform* transform = nullptr) noexcept
    {
        const auto& step = page.controls[static_cast<size_t> (offset / block)];
        const auto* f = step.frame.get();
        const bool starting = std::exchange (fresh, false);
        const bool matching = mix.matches (generation, page.token);
        moving = transform && ! transform->identity();
        if (! active && ! moving && ! mix.active()) return;
        if (! f || ! f->native.getNumChannels() || f->slots.empty() || (! matching && ! moving))
        {
            if (active) reset();
            return;
        }

        bool solo = false, edited = moving;
        for (const auto& slot : f->slots)
            if (matching && slot.dynamic)
                if (const auto* entry = mix.find (slot.id))
                {
                    solo |= entry->solo;
                    edited |= ! bypassPosition || entry->muted || entry->solo || entry->gainDb != 0.f;
                }
        if (! edited && ! active) return;
        if (! edited && ! blend.isSmoothing() && blend.getCurrentValue() == 0.f) { reset(); return; }
        if (starting) blend.setCurrentAndTargetValue (edited ? 1.f : 0.f);
        else blend.setTargetValue (edited ? 1.f : 0.f);
        active = true;
        frame = f;
        for (int i = 0; i < n; ++i) weight[static_cast<size_t> (i)] = blend.getNextValue();
        for (size_t i = 0; i < f->slots.size(); ++i)
        {
            const auto& slot = f->slots[i];
            const auto* edit = matching && slot.dynamic ? mix.find (slot.id) : nullptr;
            auto level = (solo && (! edit || ! edit->solo)) || (edit && edit->muted) ? 0.f
                             : edit ? juce::Decibels::decibelsToGain (edit->gainDb) : 1.f;
            auto direction = f->positions[i][static_cast<size_t> (step.index)];
            if (! bypassPosition && edit && edit->position)
            {
                const auto& p = *edit->position;
                direction = fromCartesian ({ 2 * p.x - 1, p.z, 2 * p.y - 1 });
            }
            if (moving && ! f->lfe[i])
            {
                const auto original = direction.distance;
                direction = transform->project (direction);
                level *= (1.f + original) / (1.f + direction.distance);
            }
            auto& gain = gains[i];
            if (starting) gain.setCurrentAndTargetValue (level);
            else gain.setTargetValue (level);
            const auto* pcm = page.pcm.getReadPointer (maximumOutputChannels + static_cast<int> (i), offset);
            auto* dest = scratch[i].data();
            for (int j = 0; j < n; ++j) dest[j] = pcm[j] * gain.getNextValue();
            voices[i] = { dest, direction.azimuth, direction.elevation, f->lfe[i] };
        }
    }

    void render (Bus& bus, Audio& buffer, int start, int count) noexcept
    {
        if (! active) return;
        if (previousBus != &bus)
        {
            bus.speakers.reset();
            previousBus = &bus;
        }
        std::array<float*, maximumOutputChannels> planes {};
        for (int c = 0; c < bus.channels; ++c)
        {
            auto* out = output[static_cast<size_t> (c)].data();
            planes[static_cast<size_t> (c)] = out;
            juce::FloatVectorOperations::clear (out, count);
        }
        for (size_t i = 0; i < frame->slots.size(); ++i)
        {
            const auto& v = voices[i];
            const auto& slot = frame->slots[i];
            if (v.lfe)
            {
                if (bus.lfe >= 0) juce::FloatVectorOperations::add (planes[static_cast<size_t> (bus.lfe)], v.samples, count);
                else for (int ear = 0; ear < std::min (2, bus.channels); ++ear)
                    juce::FloatVectorOperations::addWithMultiply (planes[static_cast<size_t> (ear)], v.samples, .5f, count);
                continue;
            }
            if (! slot.dynamic && ! moving)
            {
                const auto end = bus.roles.begin() + bus.channels;
                const auto destination = std::find (bus.roles.begin(), end, slot.speaker);
                if (destination != end)
                {
                    juce::FloatVectorOperations::add (planes[static_cast<size_t> (destination - bus.roles.begin())], v.samples, count);
                    continue;
                }
            }
            bus.speakers.render (static_cast<int> (i), v.samples, count, v.azimuth, v.elevation, planes.data());
        }
        for (int c = 0; c < bus.channels; ++c)
        {
            auto* out = buffer.getWritePointer (c, start);
            for (int j = 0; j < count; ++j)
                out[j] = std::lerp (out[j], planes[static_cast<size_t> (c)][j], weight[static_cast<size_t> (j)]);
        }
    }

    Bus primary;
    bool active = false;
    std::array<Voice, capacity> voices {};

private:
    bool fresh = true, moving = false;
    const Frame* frame = nullptr;
    Bus* previousBus = nullptr;
    juce::SmoothedValue<float> blend;
    std::array<juce::SmoothedValue<float>, capacity> gains;
    std::array<std::array<float, block>, capacity> scratch;
    std::array<std::array<float, block>, maximumOutputChannels> output;
    std::array<float, block> weight;
};
}
