#include "audio/ObjectScene.h"
#include "audio/HeadphoneFrame.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <mutex>

namespace ObjectAudio
{
namespace
{
struct Motion
{
    SceneTimeline::Target target;
    Position from;
    int64_t activeSince;
};

struct Transition
{
    int64_t start;
    uint32_t ramp;
    std::vector<Motion> objects;

    const Motion* find (uint64_t id) const
    {
        const auto it = std::find_if (objects.begin(), objects.end(), [id] (const auto& m) { return m.target.id == id; });
        return it == objects.end() ? nullptr : &*it;
    }

    Position position (const Motion& m, int64_t sample) const
    {
        // Visualise the authored endpoints with the renderer's D+1 timing.
        // The first changed sample is start, and start + D reaches the target.
        const auto& to = m.target.position;
        if (sample >= start + ramp) return to;
        const auto t = static_cast<float> (sample - start + 1) / static_cast<float> (ramp + 1);
        return { std::lerp (m.from.x, to.x, t), std::lerp (m.from.y, to.y, t), std::lerp (m.from.z, to.z, t) };
    }
};

struct Slice
{
    int64_t end, source;
    uint64_t epoch;
    std::shared_ptr<const Transition> state;
    std::shared_ptr<const std::vector<ObjectSignal>> signals {};
    std::shared_ptr<const std::vector<BedSignal>> bed {};
};
}

struct SceneTimeline::Impl
{
    explicit Impl (double rate) : sampleRate (rate) {}

    const double sampleRate;
    // Only the decoder accesses the current interpolation. History is also read
    // by the UI, including blocks still cached by JUCE after a backward seek.
    uint64_t epoch = 0;
    int64_t next = 0;
    std::shared_ptr<const Transition> current;
    std::mutex mutex;
    std::map<int64_t, Slice> history;
    std::map<int64_t, std::shared_ptr<const HeadphoneFrame>> headphoneFrames;

    void activate (const Update& update)
    {
        auto state = std::make_shared<Transition>();
        state->start = update.sample;
        state->ramp = update.ramp;
        state->objects.reserve (update.active.size());
        for (const auto& target : update.active)
        {
            const auto* prior = current ? current->find (target.id) : nullptr;
            const auto from = prior ? current->position (*prior, update.sample - 1) : target.position;
            state->objects.push_back ({ target, from, prior ? prior->activeSince : update.sample });
        }
        current = std::move (state);
    }

    void keep (int64_t begin, int64_t end)
    {
        if (begin >= end) return;
        const auto start = next;
        next += end - begin;
        const std::lock_guard lock (mutex);
        history.insert_or_assign (start, Slice { next, begin, epoch, current });
        // Keep more than the 65,536 device-frame FIFO plus two 32,768-sample
        // source blocks, also at low playback rates. Bound fragmented edits too.
        const auto window = static_cast<int64_t> (16 * sampleRate);
        while (history.begin()->second.end <= next - window)
            history.erase (history.begin());
        while (history.rbegin()->first - next > window)
            history.erase (std::prev (history.end()));
        if (history.size() > 8192)
        {
            // A rewind can put the newly decoded range before every retained range.
            const auto first = history.begin();
            const auto last = std::prev (history.end());
            history.erase (next - first->first > last->first - next ? first : last);
        }
    }

    Slice lookup (int64_t sample) const
    {
        auto i = history.upper_bound (sample);
        if (i == history.begin()) return {};
        --i;
        if (sample >= i->second.end) return {};
        auto result = i->second;
        result.source += sample - i->first;
        return result;
    }
};

SceneTimeline::SceneTimeline (double rate) : impl (std::make_unique<Impl> (rate)) {}
SceneTimeline::~SceneTimeline() = default;

void SceneTimeline::appendHeadphones (std::shared_ptr<const HeadphoneFrame> frame)
{
    // Cover the current JUCE buffering window on either side of a seek.
    // Pages in the playback FIFO retain any older frames they still use.
    const auto start = frame->start;
    // Keep source levels with the trajectory. The UI can be several seconds
    // behind the decoder, beyond the PCM cache used for constructing pages.
    std::shared_ptr<std::vector<ObjectSignal>> signals;
    if (frame->native.getNumChannels() > 0)
    {
        signals = std::make_shared<std::vector<ObjectSignal>>();
        signals->reserve (frame->slots.size());
        for (size_t i = 0; i < frame->slots.size(); ++i)
        {
            const auto& slot = frame->slots[i];
            if (! slot.dynamic) continue;
            const auto peak = frame->native.getMagnitude (static_cast<int> (i), 0, frame->native.getNumSamples());
            signals->push_back ({ slot.id, slot.ordinal, peak });
        }
        std::ranges::sort (*signals, {}, &ObjectSignal::ordinal);
    }
    const std::lock_guard lock (impl->mutex);
    const auto end = start + frame->speakers.getNumSamples();
    for (auto it = impl->history.lower_bound (start); it != impl->history.end() && it->first < end; ++it)
    {
        it->second.signals = signals;
        it->second.bed = frame->bed;
    }
    auto& frames = impl->headphoneFrames;
    frames.insert_or_assign (start, std::move (frame));
    constexpr int64_t window = 3 * 32768;
    while (frames.begin()->first < start - window) frames.erase (frames.begin());
    while (frames.rbegin()->first > start + window) frames.erase (std::prev (frames.end()));
}

std::shared_ptr<const HeadphoneFrame> SceneTimeline::headphonesAt (int64_t sample) const
{
    const std::lock_guard lock (impl->mutex);
    const auto& frames = impl->headphoneFrames;
    auto it = frames.upper_bound (sample);
    if (it == frames.begin()) return {};
    --it;
    return sample < it->first + it->second->speakers.getNumSamples() ? it->second : nullptr;
}

void SceneTimeline::append (int64_t readerStart, uint64_t epoch, std::span<const Update> changes,
                            std::span<const Interval> kept)
{
    if (impl->epoch != epoch || impl->next != readerStart)
    {
        impl->current.reset();
        impl->epoch = epoch;
        impl->next = readerStart;
    }

    auto update = changes.begin();
    for (auto [begin, end] : kept)
    {
        while (update != changes.end() && update->sample < end)
        {
            impl->keep (begin, update->sample);
            begin = std::max (begin, update->sample);
            impl->activate (*update++);
        }
        impl->keep (begin, end);
    }
    // A cut may omit an entire transition while its end state persists.
    while (update != changes.end()) impl->activate (*update++);
}

Scene SceneTimeline::at (double seconds, double sinceSeconds) const
{
    const auto sample = std::llround (seconds * impl->sampleRate);
    const auto first = std::llround (sinceSeconds * impl->sampleRate);
    const auto stride = std::llround (0.03 * impl->sampleRate);
    Slice now;
    std::array<Slice, 6> history {};
    size_t count = 0;
    {
        const std::lock_guard lock (impl->mutex);
        now = impl->lookup (sample);
        if (! now.state) return { now.end != 0, {}, seconds, false, now.signals, now.bed };
        for (auto t = sample - stride; t >= first && count < history.size(); t -= stride)
        {
            auto old = impl->lookup (t);
            if (! old.state || old.epoch != now.epoch) break;
            history[count++] = std::move (old);
        }
    }

    Scene result { true, {}, seconds, now.signals && ! now.signals->empty(), now.signals, now.bed };
    result.points.reserve (now.state->objects.size());
    for (const auto& object : now.state->objects)
    {
        const auto p = now.state->position (object, now.source);
        Point point { object.target.id, p.x, p.y, p.z, {}, object.target.ordinal };
        auto previous = p;
        for (size_t i = 0; i < count; ++i)
        {
            const auto& old = history[i];
            if (old.source < object.activeSince) break;
            const auto* motion = old.state->find (point.id);
            if (! motion) break;
            const auto earlier = old.state->position (*motion, old.source);
            if (std::hypot (earlier.x - previous.x, earlier.y - previous.y, earlier.z - previous.z) > 0.0f)
                point.trail.push_back (earlier);
            previous = earlier;
        }
        std::reverse (point.trail.begin(), point.trail.end());
        result.points.push_back (std::move (point));
    }
    return result;
}
}
