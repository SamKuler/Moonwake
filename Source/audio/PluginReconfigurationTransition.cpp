#include "audio/PluginReconfigurationTransition.h"

#include <array>
#include <atomic>
#include <cmath>
#include <optional>

namespace
{
constexpr size_t historyBudget = 128u * 1024u * 1024u;
using Mode = PluginReconfigurationMode;
using Ramp = juce::SmoothedValue<double, juce::ValueSmoothingTypes::Linear>;

struct History
{
    std::unique_ptr<float[]> pcm;
    size_t bytes = 0;
    int capacity = 0, valid = 0, cursor = 0;
    bool owned = false; // Control-thread allocation slot.

    static juce::Result checkBudget (int channels, int frames, size_t available)
    {
        if (static_cast<size_t> (frames) > available / sizeof (float) / static_cast<size_t> (channels))
            return juce::Result::fail ("Plug-in dry history exceeds the 128 MiB storage budget (channels: "
                                       + juce::String (channels) + ", frames: "
                                       + juce::String (frames) + ").");
        return juce::Result::ok();
    }

    juce::Result allocate (int channels, int frames, size_t available)
    {
        const auto budget = checkBudget (channels, frames, available);
        if (budget.failed()) return budget;
        const auto samples = static_cast<size_t> (frames) * static_cast<size_t> (channels);
        if (samples != 0)
        {
            try { pcm = std::make_unique_for_overwrite<float[]> (samples); }
            catch (const std::bad_alloc&)
            {
                return juce::Result::fail ("Could not allocate plug-in dry history ("
                                           + juce::String (static_cast<juce::int64> (samples * sizeof (float))) + " bytes).");
            }
            // Commit every backing page on the control thread, including a possibly
            // partial last page. Valid history begins with the first source frame.
            const auto stride = static_cast<size_t> (juce::jmax (1, juce::SystemStats::getPageSize()
                                                                    / static_cast<int> (sizeof (float))));
            volatile float* pages = pcm.get();
            for (size_t i = 0; i < samples; i += stride) pages[i] = 0.0f;
            pages[samples - 1] = 0.0f;
        }
        bytes = samples * sizeof (float);
        capacity = frames;
        owned = true;
        return juce::Result::ok();
    }

    int tap (int delay) const noexcept
    {
        return cursor >= delay ? cursor - delay : capacity - (delay - cursor);
    }

    float read (int channel, int index) const noexcept
    {
        return pcm[static_cast<size_t> (channel) * static_cast<size_t> (capacity) + static_cast<size_t> (index)];
    }

    void writeAt (int channel, int index, float value) noexcept
    {
        pcm[static_cast<size_t> (channel) * static_cast<size_t> (capacity) + static_cast<size_t> (index)] = value;
    }

    void write (int channel, float value) noexcept
    {
        if (capacity != 0) writeAt (channel, cursor, value);
    }

    void advance() noexcept
    {
        if (capacity == 0) return;
        if (++cursor == capacity) cursor = 0;
        if (valid < capacity) ++valid;
    }
};

struct Completion
{
    uint64_t serial = 0, version = 0, revision = 0, epoch = 0;
    int latency = 0;
    bool success = false;
    History* replacement = nullptr;
};
}

struct PluginReconfigurationTransition::Impl
{
    enum class Phase { normal, leaving, held, restoring };
    static_assert (std::atomic<uint64_t>::is_always_lock_free && std::atomic<History*>::is_always_lock_free
                   && std::atomic<bool>::is_always_lock_free && std::atomic<int>::is_always_lock_free);

    // Control owns both allocations. A published mailbox belongs to audio until it
    // acknowledges consumption. Only an audio retirement hands storage back to control.
    std::array<History, 2> storage;
    uint64_t nextSerial = 0, nextVersion = 0;
    double rate = 0.0;
    int channels = 0;
    std::optional<Completion> latest;
    bool needsDelivery = false;
    Completion mailbox;
    std::atomic<bool> occupied { false }, running { false };
    std::atomic<History*> retired { nullptr };
    std::atomic<uint64_t> requestWord { 0 }, acknowledged { 0 };
    // A retained batch may receive another configuration while both history slots are in use.
    // Publish the configuration version independently of the storage handoff.
    std::atomic<uint64_t> publishedVersion { 0 }, publishedSerial { 0 }, publishedRevision { 0 }, publishedEpoch { 0 };
    std::atomic<int> publishedLatency { 0 };
    std::atomic<uint64_t> clearVersion { 0 }, failedVersion { 0 }, batchVersion { 0 }, finishedVersion { 0 };

    // The callback owns all fields below while rendering is active.
    uint64_t serial = 0, renderVersion = 0, clearedVersion = 0;
    Mode mode = Mode::fadeToSilence;
    Phase phase = Phase::normal;
    Ramp wet { 1.0 }, dry { 0.0 }, tapMix { 0.0 }, referenceGain { 1.0 };
    History* active = &storage.front();
    History* replacement = nullptr;
    // During a post-clear growth the two slots form a continuous history: the
    // original slot holds the retained prefix, and the destination holds newer input.
    History* prefix = nullptr;
    int copiedPrefixFrames = 0;
    int latency = 0, targetLatency = 0, declaredLatency = 0, wetFrames = 0;
    bool normalHandoff = false;
    bool armed = false, wetSeen = false, migrating = false, blending = false;
    uint64_t revision = 0, epoch = 0;

    bool wetReady() const noexcept { return armed && wetSeen && wetFrames >= declaredLatency; }

    void retire (History* ring) noexcept
    {
        // Each replacement occupies the other slot until control consumes this acknowledgement.
        jassert (retired.load (std::memory_order_relaxed) == nullptr);
        retired.store (ring, std::memory_order_release);
    }

    void interruptWarmup() noexcept
    {
        armed = wetSeen = false;
        wetFrames = 0;
        if (blending) return;
        if (replacement != nullptr) retire (std::exchange (replacement, nullptr));
        migrating = false;
    }

    void enterHold() noexcept
    {
        phase = Phase::held;
        wet.setCurrentAndTargetValue (0.0);
        dry.setCurrentAndTargetValue (mode == Mode::temporaryDry ? 1.0 : 0.0);
        acknowledged.store (serial, std::memory_order_release);
    }

    void observeRequest() noexcept
    {
        const auto word = requestWord.load (std::memory_order_acquire);
        if ((word >> 1) == serial) return;
        serial = word >> 1;
        renderVersion = 0;
        mode = (word & 1) != 0 ? Mode::temporaryDry : Mode::fadeToSilence;
        interruptWarmup();
        phase = Phase::leaving;
        wet.setTargetValue (0.0);
        dry.setTargetValue (mode == Mode::temporaryDry ? 1.0 : 0.0);
        if (acknowledged.load (std::memory_order_acquire) == serial) enterHold();
    }

    bool takeClearedHistory (History* available) noexcept
    {
        if (available == nullptr || active->capacity >= latency || available->capacity <= active->capacity) return false;
        available->valid = available->cursor = active->valid;
        auto* retained = std::exchange (active, available);
        if (retained->valid == 0)
            retire (retained);
        else
        {
            prefix = retained;
            copiedPrefixFrames = 0;
        }
        return true;
    }

    // The current delay exceeds the prefix length. Moving one oldest frame for
    // each new frame puts every prefix sample in the destination before its tap
    // is due. Another storage handoff waits for the prefix slot to retire.
    void copyPrefixFrame() noexcept
    {
        if (prefix == nullptr) return;
        const auto source = prefix->tap (prefix->valid - copiedPrefixFrames);
        for (int ch = 0; ch < channels; ++ch)
            active->writeAt (ch, copiedPrefixFrames, prefix->read (ch, source));
        if (++copiedPrefixFrames == prefix->valid) retire (std::exchange (prefix, nullptr));
    }

    bool observeConfiguration (uint64_t version) noexcept
    {
        // Control publishes the revision, epoch and clear point before it waits for
        // storage. If a write overlaps this snapshot the callback skips graph admission.
        if ((version & 1) != 0) return false;
        if (version == 0 || renderVersion == version) return true;
        const auto owner = publishedSerial.load();
        const auto graphRevision = publishedRevision.load();
        const auto graphEpoch = publishedEpoch.load();
        const auto delay = publishedLatency.load();
        const auto clear = clearVersion.load();
        if (publishedVersion.load() != version || owner > serial) return false;

        if (clear != clearedVersion)
        {
            blending = false;
            latency = delay;
            if (prefix != nullptr) retire (std::exchange (prefix, nullptr));
            active->valid = active->cursor = 0;
            if (takeClearedHistory (replacement)) replacement = nullptr;
            referenceGain.setCurrentAndTargetValue (delay == 0 ? 1.0 : 0.0);
            clearedVersion = clear;
        }
        interruptWarmup();
        if (owner != 0 && owner == serial && (phase == Phase::restoring || phase == Phase::normal))
            enterHold();
        renderVersion = version;
        normalHandoff = owner == 0;
        revision = graphRevision;
        epoch = graphEpoch;
        declaredLatency = delay;
        return true;
    }

    void receive (uint64_t version) noexcept
    {
        if (blending || ! occupied.load (std::memory_order_acquire)) return;
        const auto command = mailbox;
        if (command.version > version) return;
        occupied.store (false, std::memory_order_release);
        const bool currentOwner = command.serial == 0 ? phase == Phase::normal : command.serial == serial;
        if (! currentOwner || command.version != version)
        {
            if (command.replacement != nullptr && ! takeClearedHistory (command.replacement))
                retire (command.replacement);
            return;
        }
        if (! command.success) return;
        armed = true;
        targetLatency = command.latency;
        replacement = command.replacement;
        // Following a clear the old capacity may be unable to represent the new
        // tap at all. Transfer immediately and fade in from the first valid frame.
        if (latency == targetLatency && takeClearedHistory (replacement)) replacement = nullptr;
        migrating = targetLatency != latency || replacement != nullptr;
    }

    void finishMigration() noexcept
    {
        if (replacement != nullptr)
        {
            auto* previous = active;
            active = std::exchange (replacement, nullptr);
            retire (previous);
        }
        latency = targetLatency;
        referenceGain.setCurrentAndTargetValue (1.0);
        blending = migrating = false;
    }

    void collectRetired()
    {
        if (auto* returned = retired.exchange (nullptr, std::memory_order_acquire))
            *returned = {};
    }

    juce::Result pump()
    {
        collectRetired();
        if (! needsDelivery || occupied.load (std::memory_order_acquire)) return juce::Result::ok();

        // Until a tap blend finishes, either ring may supply the next audible reference.
        auto& first = storage[0];
        auto& second = storage[1];
        if (first.owned && second.owned) return juce::Result::ok();
        auto& current = first.owned ? first : second;
        auto& spare = first.owned ? second : first;
        auto command = *latest;
        auto result = juce::Result::ok();
        if (command.success && command.latency > current.capacity)
        {
            result = spare.allocate (channels, command.latency, historyBudget - current.bytes);
            if (result.wasOk())
                command.replacement = &spare;
            else
            {
                latest->success = command.success = false;
                failedVersion.store (command.version);
            }
        }
        mailbox = command;
        needsDelivery = false;
        occupied.store (true, std::memory_order_release);
        return result;
    }

    juce::Result publish (uint64_t owner, int delay, uint64_t graphRevision, uint64_t graphEpoch,
                          bool success, bool clear)
    {
        jassert (delay >= 0);
        // Sequence revisions and wet epochs both advance monotonically for this graph.
        // A late result cannot acquire a fresh completion version by arriving last.
        if (publishedVersion.load() != 0
            && (graphRevision < publishedRevision.load() || graphEpoch < publishedEpoch.load()))
            return juce::Result::ok();
        nextVersion += 2;
        latest = Completion { owner, nextVersion, graphRevision, graphEpoch, delay, success };
        publishedVersion.store (nextVersion - 1);
        publishedSerial.store (owner);
        publishedRevision.store (graphRevision);
        publishedEpoch.store (graphEpoch);
        publishedLatency.store (delay);
        if (clear) clearVersion.store (nextVersion);
        if (! success) failedVersion.store (nextVersion);
        if (owner != 0) batchVersion.store (nextVersion);
        publishedVersion.store (nextVersion);
        needsDelivery = true;
        return channels > 0 ? pump() : juce::Result::ok();
    }
};

PluginReconfigurationTransition::PluginReconfigurationTransition() : impl (std::make_unique<Impl>()) {}
PluginReconfigurationTransition::~PluginReconfigurationTransition() = default;

juce::Result PluginReconfigurationTransition::prepare (double sampleRate, int channels, int graphLatency,
                                                       uint64_t requiredRevision, uint64_t wetEpoch)
{
    auto& s = *impl;
    jassert (channels > 0 && graphLatency >= 0 && sampleRate > 0.0);
    const auto word = s.requestWord.load();
    const auto serial = word >> 1;
    const auto pending = serial != 0 && ! isFinished (serial);
    const auto compatible = juce::exactlyEqual (s.rate, sampleRate) && s.channels == channels;
    s.collectRetired();
    if (! compatible)
    {
        s.storage = {};
        s.active = &s.storage.front();
    }
    auto* spare = s.active == &s.storage.front() ? &s.storage.back() : &s.storage.front();
    const bool needsStorage = graphLatency > std::max (s.active->capacity, spare->capacity);
    const bool waitForRetirement = needsStorage && spare->owned;
    auto result = juce::Result::ok();
    if (waitForRetirement)
    {
        // An audible blend commits to its destination. An unplayed replacement
        // retires at the next block boundary, leaving the current reference active.
        const auto* retained = s.blending && s.replacement != nullptr ? s.replacement : s.active;
        result = History::checkBudget (channels, graphLatency, historyBudget - retained->bytes);
    }
    else if (needsStorage)
        result = spare->allocate (channels, graphLatency, historyBudget - s.active->bytes);

    if (compatible && (result.failed() || waitForRetirement))
    {
        // The old reference, cursors and tap ramp remain audio-owned. A fresh
        // configuration version closes wet admission and uses the usual control pump.
        if ((pending || (s.latest && s.latest->serial == 0)) && (s.latest || result.failed()))
            s.publish (pending ? serial : 0, graphLatency, requiredRevision, wetEpoch,
                       result.wasOk() && s.latest->success, false);
        return result;
    }

    s.rate = sampleRate;
    s.channels = channels;
    s.occupied.store (false);
    s.prefix = s.replacement = nullptr;
    if (result.wasOk() && graphLatency > s.active->capacity) std::swap (s.active, spare);
    *spare = {};
    s.active->owned = true;
    const auto samples = static_cast<int> (std::ceil (sampleRate * 0.020));
    for (auto* ramp : { &s.wet, &s.dry, &s.tapMix }) ramp->reset (samples);
    s.wet.setCurrentAndTargetValue (1.0);
    s.dry.setCurrentAndTargetValue (0.0);
    s.latency = graphLatency;
    s.active->cursor = s.active->valid = 0;
    s.referenceGain.reset (samples);
    s.referenceGain.setCurrentAndTargetValue (graphLatency == 0 ? 1.0 : 0.0);
    s.tapMix.setCurrentAndTargetValue (0.0);
    s.phase = Impl::Phase::normal;
    s.serial = serial;
    s.renderVersion = 0;
    s.armed = s.wetSeen = s.migrating = s.blending = false;
    s.wetFrames = 0;
    s.revision = s.epoch = 0;
    s.normalHandoff = s.needsDelivery = false;
    s.clearedVersion = s.clearVersion.load();
    if (pending)
    {
        s.mode = (word & 1) ? Mode::temporaryDry : Mode::fadeToSilence;
        s.enterHold();
        // A joined prepare can change the graph epoch while the previous fade is still in flight.
        if (s.latest)
            s.publish (serial, graphLatency, requiredRevision, wetEpoch,
                       result.wasOk() && s.latest->success, false);
    }
    else
    {
        s.latest.reset();
        s.publishedVersion.store (0);
    }
    return result;
}

juce::Result PluginReconfigurationTransition::prepareReplacementAfterJoin (
    PluginReconfigurationTransition& fresh, double sampleRate, int channels, int graphLatency)
{
    jassert (this != &fresh && fresh.impl->channels == 0);
    jassert (sampleRate > 0.0 && channels > 0 && graphLatency >= 0);
    impl->collectRetired();
    const auto retained = impl->storage[0].bytes + impl->storage[1].bytes;
    const auto budget = History::checkBudget (channels, graphLatency, historyBudget - retained);
    if (budget.failed())
    {
        const auto wanted = static_cast<juce::uint64> (channels) * static_cast<juce::uint64> (graphLatency)
                          * sizeof (float);
        return juce::Result::fail (budget.getErrorMessage() + " Retained " + juce::String (static_cast<juce::uint64> (retained))
                                   + " bytes; replacement requires " + juce::String (wanted) + " bytes.");
    }
    return fresh.prepare (sampleRate, channels, graphLatency, 0, 0);
}

void PluginReconfigurationTransition::swapAfterJoin (PluginReconfigurationTransition& other) noexcept
{
    const auto high = std::max (impl->nextSerial, other.impl->nextSerial);
    impl->nextSerial = other.impl->nextSerial = high;
    impl.swap (other.impl);
}

void PluginReconfigurationTransition::cancelAfterDetach() noexcept
{
    auto& s = *impl;
    renderingStoppedAfterJoin();
    s.requestWord.store (0);
    s.acknowledged.store (0);
    s.publishedVersion.store (0);
    s.finishedVersion.store (0);
    s.batchVersion.store (0);
    s.normalHandoff = false;
    s.clearedVersion = s.clearVersion.load();
    s.occupied.store (false);
    s.retired.store (nullptr);
    s.latest.reset();
    s.needsDelivery = false;
    for (auto& ring : s.storage)
        if (&ring != s.active) ring = {};
    s.active->cursor = s.active->valid = 0;
    s.prefix = s.replacement = nullptr;
    s.phase = Impl::Phase::normal;
    s.serial = s.renderVersion = s.revision = s.epoch = 0;
    s.armed = s.wetSeen = s.migrating = s.blending = false;
    s.wet.setCurrentAndTargetValue (1.0);
    s.dry.setCurrentAndTargetValue (0.0);
    s.referenceGain.setCurrentAndTargetValue (s.latency == 0 ? 1.0 : 0.0);
}

void PluginReconfigurationTransition::renderingStoppedAfterJoin() noexcept
{
    auto& s = *impl;
    s.running.store (false);
    s.acknowledged.store (s.requestWord.load() >> 1);
}

void PluginReconfigurationTransition::renderingStarted() noexcept
{
    auto& s = *impl;
    s.running.store (true);
    s.acknowledged.store (s.requestWord.load() >> 1);
}

uint64_t PluginReconfigurationTransition::request (Mode mode) noexcept
{
    auto& s = *impl;
    const auto serial = ++s.nextSerial;
    s.latest.reset();
    s.needsDelivery = false;
    s.batchVersion.store (0);
    s.requestWord.store ((serial << 1) | static_cast<uint64_t> (mode == Mode::temporaryDry));
    return serial;
}

bool PluginReconfigurationTransition::isQuiescent (uint64_t serial) const noexcept
{
    const auto& s = *impl;
    return serial != 0 && s.requestWord.load() >> 1 == serial
           && (! s.running.load() || s.acknowledged.load() == serial);
}

bool PluginReconfigurationTransition::isFinished (uint64_t serial) const noexcept
{
    const auto finished = impl->finishedVersion.load();
    return finished != 0 && serial != 0 && impl->requestWord.load() >> 1 == serial
           && impl->batchVersion.load() == finished;
}

juce::Result PluginReconfigurationTransition::complete (uint64_t serial, int latency, uint64_t revision,
                                                       uint64_t epoch, bool success, bool clear)
{
    auto& s = *impl;
    if (serial == 0 || s.requestWord.load() >> 1 != serial || (s.latest && s.latest->serial == 0))
        return juce::Result::ok();
    return s.publish (serial, latency, revision, epoch, success, clear);
}

juce::Result PluginReconfigurationTransition::configureGraph (int latency, uint64_t revision,
                                                             uint64_t epoch, bool clear)
{
    auto& s = *impl;
    const auto batch = s.requestWord.load() >> 1;
    if (batch != 0 && ! isFinished (batch)) return juce::Result::ok();
    if (! clear && s.latest && s.latest->serial == 0 && s.latest->success
        && s.latest->latency == latency && s.latest->revision == revision && s.latest->epoch == epoch)
        return juce::Result::ok();
    return s.publish (0, latency, revision, epoch, true, clear);
}

juce::Result PluginReconfigurationTransition::service()
{
    return impl->channels > 0 ? impl->pump() : juce::Result::ok();
}

bool PluginReconfigurationTransition::beginBlock() noexcept
{
    auto& s = *impl;
    s.observeRequest();
    const auto version = s.publishedVersion.load();
    if (! s.observeConfiguration (version)) return false;
    s.receive (version);
    if (s.normalHandoff && s.failedVersion.load() == version) return false;
    if (s.normalHandoff && s.phase == Impl::Phase::normal && s.wetReady() && ! s.migrating
        && s.active->valid >= s.latency && s.referenceGain.getCurrentValue() == 1.0)
        s.normalHandoff = false;
    if (s.phase == Impl::Phase::leaving && (s.acknowledged.load() == s.serial
        || (! s.wet.isSmoothing() && ! s.dry.isSmoothing() && ! s.blending)))
        s.enterHold();
    if (s.phase == Impl::Phase::held && s.wetReady() && ! s.migrating && s.active->valid >= s.latency)
    {
        s.phase = Impl::Phase::restoring;
        s.wet.setTargetValue (1.0);
        s.dry.setTargetValue (0.0);
    }
    return s.phase == Impl::Phase::leaving ? s.wet.getCurrentValue() > 0.0
                                          : s.phase != Impl::Phase::held || s.armed;
}

uint64_t PluginReconfigurationTransition::requiredRevision() const noexcept
{
    return impl->normalHandoff || (impl->phase == Impl::Phase::held && impl->armed) ? impl->revision : 0;
}

uint64_t PluginReconfigurationTransition::wetEpoch() const noexcept { return impl->epoch; }
bool PluginReconfigurationTransition::isTransitioning() const noexcept
{
    const auto& s = *impl;
    return s.phase != Impl::Phase::normal || s.normalHandoff || s.publishedVersion.load() != s.renderVersion
           || (s.requestWord.load() >> 1) != s.serial;
}

void PluginReconfigurationTransition::pushDry (const juce::AudioBuffer<float>& raw,
                                              juce::AudioBuffer<float>& aligned) noexcept
{
    auto& s = *impl;
    const auto channels = raw.getNumChannels();
    const auto frames = raw.getNumSamples();
    jassert (channels == s.channels && aligned.getNumChannels() >= channels && aligned.getNumSamples() >= frames);
    if (! s.migrating && s.latency == 0 && s.active->capacity == 0)
    {
        for (int ch = 0; ch < channels; ++ch) aligned.copyFrom (ch, 0, raw, ch, 0, frames);
        return;
    }
    const auto* const* input = raw.getArrayOfReadPointers();
    auto* const* output = aligned.getArrayOfWritePointers();
    for (int frame = 0; frame < frames; ++frame)
    {
        s.copyPrefixFrame();
        auto& oldRing = *s.active;
        auto& newRing = s.replacement != nullptr ? *s.replacement : oldRing;
        const auto oldValid = oldRing.valid >= s.latency;
        if (oldValid) s.referenceGain.setTargetValue (1.0);
        const auto reference = static_cast<float> (s.referenceGain.getNextValue());
        if (s.migrating && ! s.blending && s.wetReady() && newRing.valid >= s.targetLatency)
        {
            s.blending = true;
            s.tapMix.setCurrentAndTargetValue (0.0);
            s.tapMix.setTargetValue (1.0);
        }
        const auto fade = s.blending ? static_cast<float> (s.tapMix.getNextValue()) : 0.0f;
        const auto oldIndex = oldRing.tap (s.latency);
        const auto newIndex = s.blending ? newRing.tap (s.targetLatency) : 0;
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto in = input[ch][frame];
            const auto previous = ! oldValid ? 0.0f : s.latency == 0 ? in : oldRing.read (ch, oldIndex);
            auto out = previous * reference;
            if (s.blending)
            {
                const auto next = s.targetLatency == 0 ? in : newRing.read (ch, newIndex);
                out += fade * (next - out);
            }
            output[ch][frame] = out;
            oldRing.write (ch, in);
            if (s.replacement != nullptr) newRing.write (ch, in);
        }
        oldRing.advance();
        if (s.replacement != nullptr) newRing.advance();
        if (s.blending && ! s.tapMix.isSmoothing()) s.finishMigration();
    }
}

void PluginReconfigurationTransition::mix (juce::AudioBuffer<float>& audible,
                                          const juce::AudioBuffer<float>& dry) noexcept
{
    auto& s = *impl;
    if (s.phase == Impl::Phase::normal) return;
    auto* const* output = audible.getArrayOfWritePointers();
    const auto* const* reference = dry.getArrayOfReadPointers();
    for (int i = 0; i < audible.getNumSamples(); ++i)
    {
        const auto m = static_cast<float> (s.wet.getNextValue());
        const auto d = static_cast<float> (s.dry.getNextValue());
        for (int ch = 0; ch < audible.getNumChannels(); ++ch)
        {
            const auto wetPart = m == 0.0f ? 0.0f : m * output[ch][i];
            const auto dryPart = d == 0.0f ? 0.0f : d * reference[ch][i];
            output[ch][i] = wetPart + dryPart;
        }
    }
}

void PluginReconfigurationTransition::endBlock (int frames, bool processed, uint64_t revision,
                                               uint64_t epoch, bool programmeAlreadySilent) noexcept
{
    auto& s = *impl;
    if (s.phase == Impl::Phase::leaving
        && ((programmeAlreadySilent && ! processed)
            || (! s.wet.isSmoothing() && ! s.dry.isSmoothing() && ! s.blending)))
        s.enterHold();
    else if (((s.phase == Impl::Phase::held && s.armed) || (s.phase == Impl::Phase::normal && s.normalHandoff))
             && processed && frames > 0 && revision >= s.revision && epoch == s.epoch)
    {
        s.wetSeen = true;
        s.wetFrames += std::min (frames, s.declaredLatency - s.wetFrames);
    }
    else if (s.phase == Impl::Phase::restoring && ! s.wet.isSmoothing() && ! s.dry.isSmoothing())
    {
        s.phase = Impl::Phase::normal;
        s.finishedVersion.store (s.renderVersion, std::memory_order_release);
    }
}
