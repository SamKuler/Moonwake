#include "ConsoleGraph.h"
#include "ConsoleStripProcessor.h"
#include "VuMeter.h"
#include <algorithm>
#include <cmath>
#include <limits>

struct ConsoleGraph::Impl
{
    struct Mapping { int from, to; unsigned gainIndex = 0; };
    struct Edge
    {
        using Gains = std::array<float, 2>;
        static_assert (std::atomic<Gains>::is_always_lock_free);

        size_t to = 0;
        int send = -1;
        bool pre = false, panned = false;
        std::vector<Mapping> mapping;
        std::atomic<Gains> gains {};
        juce::AudioBuffer<float> delay;
        int samples = 0, cursor = 0;

        void setGain (float level, float pan) noexcept
        {
            Gains values { level, level };
            if (panned)
            {
                const auto angle = (pan + 1.0f) * juce::MathConstants<float>::pi / 4.0f;
                values = { level * std::cos (angle), level * std::sin (angle) };
            }
            gains.store (values, std::memory_order_relaxed);
        }

        void mix (const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& dst, bool dry) noexcept
        {
            const auto levels = gains.load (std::memory_order_relaxed);
            const auto count = src.getNumSamples();
            if (dry || samples == 0)
            {
                if (levels[0] != 0.0f || levels[1] != 0.0f)
                    for (const auto& m : mapping)
                        dst.addFrom (m.to, 0, src, m.from, 0, count, levels[m.gainIndex]);
                return;
            }
            const auto size = delay.getNumSamples();
            for (int i = 0; i < count; ++i)
            {
                const auto read = cursor >= samples ? cursor - samples : size + cursor - samples;
                for (int ch = 0; ch < src.getNumChannels(); ++ch)
                    delay.setSample (ch, cursor, src.getSample (ch, i));
                for (const auto& m : mapping)
                    dst.addSample (m.to, i, levels[m.gainIndex] * delay.getSample (m.from, read));
                if (++cursor == size) cursor = 0;
            }
        }
    };

    struct Node
    {
        Node (const ConsoleChannelState& c, int width, double hz, int frames)
            : state (c), strip (width, hz, c), buffer (width, frames),
              movement (static_cast<size_t> (width), hz, static_cast<size_t> (frames),
                        VuMeter::Interpolator::filterHalfBandPolyphaseIIR) {}
        ConsoleChannelState state;
        ConsoleStripProcessor strip;
        juce::AudioBuffer<float> buffer;
        std::shared_ptr<EffectGraph> insertsOwner;
        EffectGraph* inserts = nullptr;
        int speaker = -1, arrival = 0;
        std::vector<std::unique_ptr<Edge>> edges;
        juce::MidiBuffer midi;
        std::atomic<float> peak { 0 }, rms { 0 }, hold { 0 };
        using VuPair = std::array<float, 2>;
        static_assert (std::atomic<VuPair>::is_always_lock_free);
        std::atomic<VuPair> vu {};
        VuMeter movement;
        std::optional<ConsoleVuTap> activeTap;
        void resetVu() noexcept
        {
            if (! activeTap) return;
            movement.reset();
            vu.store ({}, std::memory_order_relaxed);
            activeTap.reset();
        }
        void measureVu (const juce::AudioBuffer<float>& signal, int start, ConsoleVuTap tap) noexcept
        {
            if (activeTap != tap) resetVu();
            if (start == signal.getNumSamples()) return;
            activeTap = tap;
            const auto blockView = juce::dsp::AudioBlock<const float> (signal).getSubBlock (static_cast<size_t> (start));
            const bool stereoMaster = state.kind == ConsoleChannelKind::master && signal.getNumChannels() == 2;
            VuPair values {};
            movement.process (blockView, [&] (size_t channel, float amplitude)
            {
                if (stereoMaster) values[channel] = amplitude;
                else values[0] = std::max (values[0], amplitude);
            });
            vu.store (values, std::memory_order_relaxed);
        }
        std::atomic<bool> clipped { false }, clear { false }, soloSuppressed { false };
        int holdFrames = 0, clipFrames = 0;
        float held = 0;

        void consumeMeterReset() noexcept
        {
            if (! clear.load()) return;
            held = 0;
            resetVu();
            holdFrames = clipFrames = 0;
            peak.store (0); rms.store (0); hold.store (0); clipped.store (false);
            clear.store (false);
        }
    };

    double rate;
    int block, latency = 0, masterLatency = 0;
    OutputLayout layout;
    size_t master = 0;
    std::vector<std::unique_ptr<Node>> nodes;
    std::vector<size_t> order;
    std::map<ConsoleChannelId, size_t> index;

    static void mapChannels (Edge& edge, const Node& src, const Node& dst, int slot, int right,
                             const juce::AudioChannelSet& speakers)
    {
        auto& result = edge.mapping;
        const auto from = src.buffer.getNumChannels(), to = dst.buffer.getNumChannels();
        if (from == to && (from != 2 || (slot < 0 && right < 0)))
        {
            for (int i = 0; i < from; ++i) result.push_back ({ i, i });
        }
        else if (from == 2)
        {
            const auto first = slot < 0 ? 0 : slot;
            result.push_back ({ 0, first });
            result.push_back ({ 1, right >= 0 ? right : first + 1 });
        }
        else
        {
            const auto stereo = dst.state.busFormat == ConsoleBusFormat::stereo;
            auto selected = slot;
            if (selected < 0 && src.speaker >= 0)
                selected = ! stereo ? src.speaker : src.state.speaker == juce::AudioChannelSet::left ? 0
                    : src.state.speaker == juce::AudioChannelSet::right ? 1 : -1;
            else if (selected < 0 && ! stereo)
                selected = speakers.getChannelIndexForType (juce::AudioChannelSet::centre);
            if (right >= 0 || selected < 0 || (to == 2 && selected == 2))
            {
                edge.panned = true;
                result.push_back ({ 0, right >= 0 ? slot : 0, 0 });
                result.push_back ({ 0, right >= 0 ? right : 1, 1 });
            }
            else result.push_back ({ 0, selected });
        }
        for (const auto& m : result)
            if (m.to < 0 || m.to >= to) throw std::invalid_argument ("The selected output pair exceeds the destination width.");
    }

    Impl (const ConsoleState& state, OutputLayout format, double hz, int frames,
          const Inserts& chains, EffectGraph* masterGraph) : rate (hz), block (frames), layout (format)
    {
        const auto valid = validateConsoleState (state, layout);
        if (valid.failed()) throw std::invalid_argument (valid.getErrorMessage().toStdString());
        const auto speakers = toAudioChannelSet (layout);
        for (const auto& c : state.channels)
        {
            const int slot = speakers.getChannelIndexForType (c.speaker);
            if (c.kind == ConsoleChannelKind::speaker && slot < 0) continue;
            index.emplace (c.id, nodes.size());
            auto node = std::make_unique<Node> (c, consoleChannelWidth (c, layout), rate, block);
            node->speaker = c.kind == ConsoleChannelKind::speaker ? slot : -1;
            if (c.kind == ConsoleChannelKind::master)
            {
                master = nodes.size();
                node->inserts = masterGraph;
            }
            if (const auto it = chains.find (c.id); it != chains.end())
            {
                node->insertsOwner = it->second;
                node->inserts = it->second.get();
            }
            nodes.push_back (std::move (node));
        }
        std::vector<size_t> indegrees (nodes.size());
        for (auto& n : nodes)
        {
            const auto connect = [&] (const auto& route, int send, bool pre)
            {
                if (route.targetChannelId == "none") return;
                auto edge = std::make_unique<Edge>();
                edge->to = index.at (route.targetChannelId);
                edge->send = send;
                edge->pre = pre;
                const auto& dst = *nodes[edge->to];
                const auto resolve = [&] (int slot) { return dst.state.busFormat == ConsoleBusFormat::outputLayout
                    ? resolveConsoleSlot (slot, layout) : slot; };
                mapChannels (*edge, *n, dst, resolve (route.targetSlot), resolve (route.targetRightSlot), speakers);
                ++indegrees[edge->to];
                n->edges.push_back (std::move (edge));
            };
            if (n->state.kind != ConsoleChannelKind::master) connect (n->state.outputRoute, -1, false);
            for (size_t i = 0; i < n->state.sends.size(); ++i)
                connect (n->state.sends[i], static_cast<int> (i), n->state.sends[i].tap == ConsoleSendTap::preFader);
        }
        for (size_t i = 0; i < nodes.size(); ++i) if (indegrees[i] == 0) order.push_back (i);
        for (size_t i = 0; i < order.size(); ++i)
        {
            auto& n = *nodes[order[i]];
            const auto ownLatency = n.inserts ? n.inserts->getLatencySamples() : 0;
            if (ownLatency > std::numeric_limits<int>::max() - n.arrival)
                throw std::length_error ("The total console latency exceeds the supported delay length.");
            n.arrival += ownLatency;
            for (auto& e : n.edges)
            {
                auto& dst = *nodes[e->to];
                dst.arrival = std::max (dst.arrival, n.arrival);
                if (--indegrees[e->to] == 0) order.push_back (e->to);
            }
        }
        latency = nodes[master]->arrival;
        masterLatency = nodes[master]->inserts ? nodes[master]->inserts->getLatencySamples() : 0;
        for (auto& n : nodes)
            for (auto& e : n->edges)
            {
                auto& dst = *nodes[e->to];
                e->samples = dst.arrival - (dst.inserts ? dst.inserts->getLatencySamples() : 0) - n->arrival;
                if (e->samples > 0)
                {
                    e->delay.setSize (n->buffer.getNumChannels(), std::max ({e->samples, 48000, static_cast<int> (rate * 0.5)}) + 1);
                    e->delay.clear();
                }
            }
        setLevels (state);
    }

    static bool sameTarget (const auto& a, const auto& b)
    {
        return a.targetChannelId == b.targetChannelId && a.targetSlot == b.targetSlot
            && a.targetRightSlot == b.targetRightSlot;
    }

    bool sameTopology (const ConsoleState& state) const
    {
        size_t active = 0;
        const auto speakers = toAudioChannelSet (layout);
        for (const auto& c : state.channels)
        {
            if (c.kind == ConsoleChannelKind::speaker && speakers.getChannelIndexForType (c.speaker) < 0) continue;
            ++active;
            const auto it = index.find (c.id);
            if (it == index.end()) return false;
            const auto& previous = nodes[it->second]->state;
            if (previous.busFormat != c.busFormat || ! sameTarget (previous.outputRoute, c.outputRoute)
                || previous.sends.size() != c.sends.size()) return false;
            for (size_t i = 0; i < c.sends.size(); ++i)
                if (! sameTarget (previous.sends[i], c.sends[i]) || previous.sends[i].tap != c.sends[i].tap) return false;
        }
        return active == nodes.size();
    }

    void setLevels (const ConsoleState& state)
    {
        std::vector<bool> upstream (nodes.size()), downstream (nodes.size());
        bool anySolo = false, speakerSolo = false;
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            const auto& c = *state.findChannel (nodes[i]->state.id);
            nodes[i]->strip.setParameters (c, rate);
            if (c.solo && c.kind != ConsoleChannelKind::master)
            {
                downstream[i] = true;
                upstream[i] = c.kind == ConsoleChannelKind::virtualBus;
                speakerSolo |= c.kind == ConsoleChannelKind::speaker;
                anySolo = true;
            }
        }
        const auto active = [&] (size_t i, const Edge& e)
        {
            const auto& c = *state.findChannel (nodes[i]->state.id);
            return e.send < 0 || c.sends[static_cast<size_t> (e.send)].enabled;
        };
        for (const auto i : order)
        {
            // Speaker solo keeps safe returns. A bus audition only admits paths through the soloed bus.
            if (speakerSolo && nodes[i]->state.kind == ConsoleChannelKind::virtualBus
                && state.findChannel (nodes[i]->state.id)->soloSafe)
                downstream[i] = true;
            if (downstream[i])
                for (const auto& e : nodes[i]->edges)
                    if (active (i, *e)) downstream[e->to] = true;
        }
        for (auto it = order.rbegin(); it != order.rend(); ++it)
            for (auto& e : nodes[*it]->edges)
                if (active (*it, *e) && upstream[e->to]) upstream[*it] = true;
        for (const auto i : order)
        {
            const auto& c = *state.findChannel (nodes[i]->state.id);
            const auto audible = ! speakerSolo || c.kind != ConsoleChannelKind::speaker || c.solo;
            bool hasEnabledRoute = false, hasOpenRoute = false;
            for (auto& e : nodes[i]->edges)
            {
                const auto pass = ! anySolo || downstream[i] || upstream[e->to];
                const auto enabled = active (i, *e);
                const auto open = enabled && audible && pass;
                hasEnabledRoute |= enabled;
                hasOpenRoute |= open;
                float gain = open ? 1.0f : 0.0f;
                if (e->send >= 0)
                {
                    gain *= juce::Decibels::decibelsToGain (c.sends[static_cast<size_t> (e->send)].gainDb, -60.0f);
                    if (e->pre && c.muted) gain = 0.0f;
                }
                e->setGain (gain, e->send < 0 ? c.outputRoute.pan : c.sends[static_cast<size_t> (e->send)].pan);
            }
            nodes[i]->soloSuppressed.store (hasEnabledRoute && ! hasOpenRoute);
        }
    }

    void measure (Node& n, const juce::AudioBuffer<float>& buffer, int start) noexcept
    {
        const auto frames = buffer.getNumSamples() - start;
        float peak = 0, power = 0;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            peak = std::max (peak, buffer.getMagnitude (ch, start, frames));
            const auto rms = buffer.getRMSLevel (ch, start, frames);
            power += rms * rms;
        }
        if (peak >= n.held) { n.held = peak; n.holdFrames = static_cast<int> (1.5 * rate); }
        else if (n.holdFrames > 0) n.holdFrames -= frames;
        else n.held = std::max (peak, n.held * static_cast<float> (std::pow (10., -frames / rate)));
        // A full-scale sample is representable. Hold an actual over for 500 ms from the latest event.
        n.clipFrames = peak > 1.0f ? juce::roundToInt (0.5 * rate) : std::max (0, n.clipFrames - frames);
        n.clipped.store (n.clipFrames > 0);
        n.peak.store (peak); n.rms.store (std::sqrt (power / static_cast<float> (buffer.getNumChannels()))); n.hold.store (n.held);
    }
};

ConsoleGraph::ConsoleGraph (const ConsoleState& s, OutputLayout layout, double rate, int block, const Inserts& inserts, EffectGraph* master)
    : impl (std::make_unique<Impl> (s, layout, rate, block, inserts, master)) {}
ConsoleGraph::~ConsoleGraph() = default;
int ConsoleGraph::getLatencySamples() const noexcept { return impl->latency; }

int ConsoleGraph::getMasterLatencySamples() const noexcept { return impl->masterLatency; }

bool ConsoleGraph::updateParameters (const ConsoleState& state)
{
    if (! impl->sameTopology (state)) return false;
    impl->setLevels (state);
    return true;
}

EffectGraph::RenderResult ConsoleGraph::render (const juce::AudioBuffer<float>& input, juce::AudioBuffer<float>& output,
                                                 bool dry, double seconds, bool playing, uint64_t revision,
                                                 Metering meters, int meterStart, ConsoleVuTap tap) noexcept
{
    const int count = input.getNumSamples();
    const bool meter = meters != Metering::disabled;
    jassert (count <= impl->block);
    for (auto& n : impl->nodes)
    {
        if (meter) n->consumeMeterReset();
        n->buffer.clear (0, count);
        if (n->speaker >= 0)
            n->buffer.copyFrom (0, 0, input, n->speaker, 0, count);
    }
    EffectGraph::RenderResult result { true, 0, 0 };
    bool processed = true;
    for (const auto i : impl->order)
    {
        auto& n = *impl->nodes[i];
        juce::AudioBuffer<float> view (n.buffer.getArrayOfWritePointers(), n.buffer.getNumChannels(), count);
        // The output worker measures the post-fader Master after bypass transitions.
        const bool vu = meters == Metering::stripsWithVu && (i != impl->master || tap != ConsoleVuTap::postFader);
        if (meter && ! vu) n.resetVu();
        n.strip.processPre (view, dry);
        if (vu && tap == ConsoleVuTap::preFx) n.measureVu (view, meterStart, tap);
        if (! dry && n.inserts)
        {
            n.midi.clear();
            n.inserts->setTransportPosition (seconds, playing);
            const auto status = n.inserts->processBlock (view, n.midi, i == impl->master ? revision : 0);
            processed &= status.processed;
            if (i == impl->master) result = status;
        }
        n.strip.processEq (view, dry);
        if (vu && tap == ConsoleVuTap::preFader) n.measureVu (view, meterStart, tap);
        for (auto& e : n.edges)
            if (e->pre) e->mix (view, impl->nodes[e->to]->buffer, dry);
        n.strip.processFader (view, dry);
        if (vu && tap == ConsoleVuTap::postFader) n.measureVu (view, meterStart, tap);
        if (meter && (i != impl->master || meters == Metering::all))
            impl->measure (n, view, meterStart);
        for (auto& e : n.edges)
            if (! e->pre) e->mix (view, impl->nodes[e->to]->buffer, dry);
    }
    auto& master = impl->nodes[impl->master]->buffer;
    for (int ch = 0; ch < master.getNumChannels(); ++ch) output.copyFrom (ch, 0, master, ch, 0, count);
    result.processed &= processed;
    return result;
}

void ConsoleGraph::measureMaster (const juce::AudioBuffer<float>& signal, int meterStart) noexcept
{
    impl->measure (*impl->nodes[impl->master], signal, meterStart);
}

ConsoleMeterReading ConsoleGraph::getMeter (const ConsoleChannelId& id) const noexcept
{
    const auto it = impl->index.find (id);
    if (it == impl->index.end()) return {};
    const auto& n = *impl->nodes[it->second];
    if (n.clear.load()) return { 0, 0, 0, false, n.soloSuppressed.load() };
    const auto values = n.vu.load (std::memory_order_relaxed);
    return { n.peak.load(), n.rms.load(), n.hold.load(), n.clipped.load(), n.soloSuppressed.load(), values[0], values[1] };
}
void ConsoleGraph::clearMeter (const ConsoleChannelId& id) noexcept
{
    if (const auto it = impl->index.find (id); it != impl->index.end()) impl->nodes[it->second]->clear.store (true);
}
void ConsoleGraph::clearMeters() noexcept
{
    for (const auto& node : impl->nodes) node->clear.store (true);
}
