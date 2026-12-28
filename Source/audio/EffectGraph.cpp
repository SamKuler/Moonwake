#include "EffectGraph.h"
#include "plugins/IsolatedPluginInstance.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

class EffectGraph::ScopedEdit
{
public:
    explicit ScopedEdit (EffectGraph& graphToUse) : owner (graphToUse), ready (owner.beginStateCapture()) {}
    ~ScopedEdit() { if (ready) owner.endStateCapture(); }
    explicit operator bool() const noexcept { return ready; }
private:
    EffectGraph& owner;
    bool ready = false;
};

EffectGraph::EffectGraph (std::shared_ptr<StateChanges> changes) : stateChanges (std::move (changes))
{
    graph.setPlayHead (this);
    graph.setPlayConfigDetails (currentChannelLayout.size(),
                                currentChannelLayout.size(),
                                currentSampleRate,
                                currentBlockSize);
    inputNode = graph.addNode (
        std::make_unique<juce::AudioProcessorGraph::AudioGraphIOProcessor> (
            juce::AudioProcessorGraph::AudioGraphIOProcessor::audioInputNode),
        std::nullopt,
        juce::AudioProcessorGraph::UpdateKind::none);
    outputNode = graph.addNode (
        std::make_unique<juce::AudioProcessorGraph::AudioGraphIOProcessor> (
            juce::AudioProcessorGraph::AudioGraphIOProcessor::audioOutputNode),
        std::nullopt,
        juce::AudioProcessorGraph::UpdateKind::none);
    static_cast<void> (rebuildConnections());
    startTimerHz (30);
}

EffectGraph::~EffectGraph()
{
    destructionScope.emplace();
    const auto retired = retireRestartHandlers();
    jassert (retired);
    juce::ignoreUnused (retired);
    for (const auto& slot : slots) detachProcessor (*slot.node->getProcessor());
}

bool EffectGraph::retireRestartHandlers() noexcept
{
    stopTimer();
    setStateTracking (false);
    reconfiguration = {};
    reconfigurationHold.store (true);
    processingReady.store (false);
    bool retired = controlDepth == 0 && activeRestarts == 0 && ! controlPumpActive;
    const auto close = [&] (const auto& node)
    {
        if (auto* plugin = dynamic_cast<juce::AudioPluginInstance*> (node->getProcessor()))
            if (! juce::VST3PluginFormatHeadless::retireRestartHandler (*plugin)) retired = false;
    };
    for (const auto& slot : slots) close (slot.node);
    for (const auto& node : retiringNodes) close (node);
    return retired;
}

void EffectGraph::detachProcessor (juce::AudioProcessor& processor)
{
    // Editors and pending replacements may retain a processor beyond the graph.
    processor.removeListener (this);
    processor.setPlayHead (nullptr);
}

void EffectGraph::retireNode (juce::AudioProcessorGraph::Node::Ptr node)
{
    auto retired = true;
    if (auto* plugin = dynamic_cast<juce::AudioPluginInstance*> (node->getProcessor()))
        retired = juce::VST3PluginFormatHeadless::retireRestartHandler (*plugin);
    detachProcessor (*node->getProcessor());
    // The final native destructor belongs to this control owner, after JUCE's
    // retired render sequence has released its independent Node reference.
    if (! retired || node->getReferenceCount() > 1) retiringNodes.push_back (std::move (node));
}

void EffectGraph::collectRetiringNodes()
{
    if (controlDepth != 0 || activeRestarts != 0 || retiringNodes.empty()) return;
    const PluginControlScope control;
    for (;;)
    {
        const auto found = std::find_if (retiringNodes.begin(), retiringNodes.end(), [] (const auto& node)
        {
            if (node->getReferenceCount() != 1) return false;
            auto* plugin = dynamic_cast<juce::AudioPluginInstance*> (node->getProcessor());
            return plugin == nullptr || juce::VST3PluginFormatHeadless::retireRestartHandler (*plugin);
        });
        if (found == retiringNodes.end()) return;
        auto node = std::move (*found);
        retiringNodes.erase (found);
        // Native cleanup can dispatch messages. The container is stable before
        // destruction and the next iteration obtains fresh iterators.
        node = nullptr;
    }
}

void EffectGraph::audioProcessorChanged (
    juce::AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails& details)
{
    if (details.latencyChanged)
        latencyChanged.store (true, std::memory_order_release);
    if (trackState.load()) stateChanges->notify();
}

void EffectGraph::audioProcessorParameterChanged (juce::AudioProcessor*, int, float)
{
    parameterChanged.store (true, std::memory_order_release);
    if (trackState.load()) stateChanges->notify();
}

void EffectGraph::setReconfigurationCallbacks (ReconfigurationCallbacks callbacks)
{
    reconfiguration = std::move (callbacks);
}

void EffectGraph::resumeReconfiguration()
{
    jassert (reconfigurationSuspensions > 0);
    if (--reconfigurationSuspensions == 0) publishConfiguration();
}

int EffectGraph::getLatencySamples() const noexcept { return juce::jmax (0, graph.getLatencySamples()); }
juce::String EffectGraph::takeReconfigurationError() { return std::exchange (reconfigurationError, {}); }

bool EffectGraph::batchIsQuiescent() const
{
    const auto serial = batchSerial.load();
    return serial != 0 && reconfiguration.isQuiescent
        && (! reconfiguration.isFinished || ! reconfiguration.isFinished (serial))
        && reconfiguration.isQuiescent (serial);
}

void EffectGraph::finishCompletedReconfiguration()
{
    const auto serial = batchSerial.load();
    if (serial != 0 && reconfiguration.isFinished && reconfiguration.isFinished (serial))
    {
        batchSerial.store (0);
        completionSent = false;
        reconfigurationHold.store (false);
    }
}

bool EffectGraph::hasUnadoptedLatency() const
{
    return std::any_of (slots.begin(), slots.end(), [] (const auto& slot)
    { return slot.node->getProcessor()->getLatencySamples() != slot.adoptedLatency; });
}

void EffectGraph::requestReconfiguration()
{
    finishCompletedReconfiguration();
    if (! reconfiguration.request) return;
    const auto serial = batchSerial.load();
    if (serial == 0 || completionSent)
    {
        batchSerial.store (reconfiguration.request());
        completionSent = false;
    }
}

bool EffectGraph::hasPendingRestarts() const
{
    for (const auto& slot : slots)
        if (auto* plugin = dynamic_cast<juce::AudioPluginInstance*> (slot.node->getProcessor()))
            if (juce::VST3PluginFormatHeadless::hasPendingRestart (*plugin)) return true;
    return false;
}

void EffectGraph::timerCallback()
{
    if (controlPumpActive || reconfigurationSuspensions != 0) return;
    const juce::ScopedValueSetter<bool> pumping (controlPumpActive, true);
    collectRetiringNodes();
    // Native cleanup can replace this graph and clear its callback storage.
    // The pump retains its owner and the callback until this stack returns.
    if (const auto service = reconfiguration.service)
        if (const auto result = service(); result.failed())
            reconfigurationError = result.getErrorMessage();
    if (! isTimerRunning()) return;

    finishCompletedReconfiguration();
    if (controlDepth != 0 || activeRestarts != 0) return;
    if (parameterChanged.exchange (false))
    {
        for (const auto& slot : slots)
            if (const auto bypass = slot.node->isBypassed(); bypass != slot.bypassed)
                if (! setBypassed (slot.slotId, bypass))
                    reconfigurationError = "The plug-in bypass change could not be applied to the effect path.";
    }
    // Ordinary edits retained during restoring become normal handoffs after completion.
    publishConfiguration();
    if (latencyChanged.exchange (false) && hasUnadoptedLatency()) latencyChanged.store (true);
    if ((deferredRestart || latencyChanged.load()) && reconfiguration.request)
        requestReconfiguration();
    const auto serial = batchSerial.load();
    if (serial != 0 && ! completionSent)
    {
        if (! batchIsQuiescent()) return;
        if (! beginStateCapture (0)) return;
        reconfigurationHold.store (true);
        deferredRestart = false;
        for (const auto& slot : slots)
            if (auto* plugin = dynamic_cast<juce::AudioPluginInstance*> (slot.node->getProcessor()))
                if (juce::VST3PluginFormatHeadless::hasPendingRestart (*plugin))
                    juce::VST3PluginFormatHeadless::resumePendingRestart (*plugin);
        if (! hasPendingRestarts())
        {
            latencyChanged.store (false);
            const bool failed = std::any_of (slots.begin(), slots.end(), [] (const auto& slot) { return slot.restartFailed; });
            const bool ready = ! failed && rebuildGraph();
            processingReady.store (prepared && ready);
            if (reconfiguration.complete)
            {
                const auto result = reconfiguration.complete (serial, getLatencySamples(),
                    graph.getPublishedRenderRevision(), wetEpoch.load(), ready, clearHistoryPending);
                if (result.failed()) reconfigurationError = result.getErrorMessage();
            }
            completionSent = true;
            configurationChanged = clearHistoryPending = false;
            if (ready) reconfigurationHold.store (false);
        }
        endStateCapture();
    }
    else if (! reconfiguration.request && latencyChanged.exchange (false) && ! rebuildGraph())
        latencyChanged.store (true);
}

void EffectGraph::prepareToPlay (double sampleRate,
                                 int blockSize,
                                 const juce::AudioChannelSet& channelLayout)
{
    const ScopedEdit edit (*this);
    if (! edit) throw std::runtime_error ("Timed out while preparing the effect graph.");
    processingReady.store (false, std::memory_order_release);
    prepared = false;
    // JUCE records a node as prepared before calling the plug-in. Clear those
    // records even when an earlier prepare attempt failed part-way through.
    graph.releaseResources();

    currentSampleRate = sampleRate;
    currentBlockSize = blockSize;
    juce::String error;
    if (! setChannelLayout (channelLayout, error))
        throw std::runtime_error (error.toStdString());
    graph.setPlayConfigDetails (currentChannelLayout.size(), currentChannelLayout.size(),
                               currentSampleRate, currentBlockSize);
    for (auto& slot : slots)
        if (! configureProcessor (*slot.node->getProcessor(), slot.scope, error))
            throw std::runtime_error (error.toStdString());
    if (! rebuildConnections())
        throw std::runtime_error ("Could not rebuild the effect graph.");
    graph.prepareToPlay (currentSampleRate, currentBlockSize);
    recordConfiguration (true);
    prepared = true;
    processingReady.store (true, std::memory_order_release);
}

void EffectGraph::releaseResources()
{
    const PluginControlScope control;
    processingReady.store (false, std::memory_order_release);
    if (std::exchange (prepared, false))
        graph.releaseResources();
    ++wetEpoch;
}

EffectGraph::RenderResult EffectGraph::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi,
                                                      uint64_t requiredRevision)
{
    if (stateCaptureRequested.load() || reconfigurationHold.load() || ! processingReady.load()) return {};
    activeProcessCallbacks.fetch_add (1);
    if (stateCaptureRequested.load() || reconfigurationHold.load() || ! processingReady.load())
    {
        activeProcessCallbacks.fetch_sub (1);
        return {};
    }
    struct ActiveCallbackScope
    {
        std::atomic<int>& count;
        ~ActiveCallbackScope() { count.fetch_sub (1); }
    } active { activeProcessCallbacks };
    if (buffer.getNumChannels() != currentChannelLayout.size()) return {};
    // JUCE locks each plug-in recursively while rendering. Admit the whole
    // chain before touching PCM so a busy editor cannot stall the device.
    size_t locked = 0;
    const juce::ScopeGuard releasePluginLocks { [&]
    {
        while (locked > 0)
            slots[--locked].node->getProcessor()->getCallbackLock().exit();
    } };
    for (const auto& slot : slots)
    {
        if (! slot.node->getProcessor()->getCallbackLock().tryEnter())
            return {};
        ++locked;
    }
    const auto epoch = wetEpoch.load();
    auto adoption = adoptionRequiredRevision.load();
    const auto result = graph.processBlockIfCurrent (buffer, midi, std::max (requiredRevision, adoption));
    if (result.processed && result.sequenceRevision >= adoption)
        adoptionRequiredRevision.compare_exchange_strong (adoption, 0);
    return { result.processed, result.sequenceRevision, epoch };
}

void EffectGraph::setTransportPosition (double seconds, bool playing) noexcept
{
    transportPosition.setTimeInSeconds (seconds);
    transportPosition.setTimeInSamples (static_cast<juce::int64> (std::llround (seconds * currentSampleRate)));
    transportPosition.setIsPlaying (playing);
}

bool EffectGraph::beginStateCapture (int timeoutMilliseconds)
{
    finishCompletedReconfiguration();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (juce::jmax (0, timeoutMilliseconds));
    if (controlMutex.try_lock())
    {
        if (controlDepth != 0) { ++controlDepth; return true; }
        controlMutex.unlock();
    }
    while (batchSerial.load() != 0 && ! completionSent && ! batchIsQuiescent())
    {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        juce::Thread::sleep (1);
    }
    if (! controlMutex.try_lock_until (deadline)) return false;
    stateCaptureRequested.store (true);
    while (activeProcessCallbacks.load() != 0)
    {
        if (std::chrono::steady_clock::now() >= deadline)
        {
            stateCaptureRequested.store (false);
            controlMutex.unlock();
            return false;
        }
        juce::Thread::sleep (1);
    }
    ++controlDepth;
    pluginControlScope.emplace();
    return true;
}

void EffectGraph::endStateCapture() noexcept
{
    jassert (controlDepth > 0);
    if (controlDepth == 1)
    {
        try { publishConfiguration(); }
        catch (...) { processingReady.store (false); }
        stateCaptureRequested.store (false);
        pluginControlScope.reset();
    }
    --controlDepth;
    controlMutex.unlock();
}

EffectGraph::Decision EffectGraph::beforeRestart (juce::AudioPluginInstance&, juce::int32) noexcept
{
    try
    {
        if (reconfigurationSuspensions != 0) { deferredRestart = true; return Decision::defer; }
        // A capture only excludes graph processing. Its output may still be audible.
        if (controlDepth != 0 && reconfiguration.request && ! batchIsQuiescent())
        {
            deferredRestart = true;
            return Decision::defer;
        }
        requestReconfiguration();
        if (reconfiguration.request && ! batchIsQuiescent()) return Decision::defer;
        if (! beginStateCapture (0)) return Decision::defer;
        if (batchSerial.load() != 0) reconfigurationHold.store (true);
        ++activeRestarts;
        return Decision::proceed;
    }
    catch (...) { deferredRestart = true; return Decision::defer; }
}

void EffectGraph::afterRestart (juce::AudioPluginInstance& plugin, juce::int32 flags,
                                const juce::VST3PluginFormatHeadless::RestartResult& result) noexcept
{
    struct Finish
    {
        EffectGraph& graph;
        ~Finish() { --graph.activeRestarts; graph.endStateCapture(); }
    } finish { *this };
    if (result.cancelled) return;
    const auto position = std::find_if (slots.begin(), slots.end(), [&] (const auto& slot) { return slot.node->getProcessor() == &plugin; });
    if (position != slots.end()) position->restartFailed = ! result.completed;
    try
    {
        if (! result.completed)
        {
            processingReady.store (false);
            reconfigurationError = plugin.getName() + " could not reconfigure ("
                + juce::String (result.operation != nullptr ? result.operation : "restart") + ").";
            if (result.layoutMismatch)
            {
                const auto& mismatch = *result.layoutMismatch;
                reconfigurationError += " " + juce::String (mismatch.input ? "Input" : "Output")
                    + " bus " + juce::String (mismatch.busIndex + 1) + " requested 0x"
                    + juce::String::toHexString (static_cast<juce::int64> (mismatch.requested)) + ", received 0x"
                    + juce::String::toHexString (static_cast<juce::int64> (mismatch.actual)) + ".";
            }
            reconfigurationError += " Remove the effect, clear effects or replace the chain to restore processing.";
        }
        // The first two VST3 restart bits request reset and I/O re-preparation.
        if ((flags & 3) != 0) ++wetEpoch;
        configurationChanged = true;
    }
    catch (...) { processingReady.store (false); }
}

bool EffectGraph::clearTails (juce::String& errorMessage)
{
    errorMessage.clear();
    if (! prepared) return true;
    if (! beginStateCapture())
    {
        errorMessage = "Effects are busy. Try clearing tails again.";
        return false;
    }
    struct CaptureScope
    {
        EffectGraph& owner;
        ~CaptureScope() { owner.endStateCapture(); }
    } capture { *this };
    try
    {
        processingReady.store (false, std::memory_order_release);
        graph.reset();
        if (prepared)
        {
            // reset() leaves the graph's latency-compensation delays intact.
            // A fresh render sequence clears them without changing slot settings.
            graph.releaseResources();
            graph.prepareToPlay (currentSampleRate, currentBlockSize);
            recordConfiguration (true);
        }
        processingReady.store (prepared, std::memory_order_release);
        return true;
    }
    catch (...)
    {
        errorMessage = "A plug-in failed while clearing effect buffers.";
        return false;
    }
}

bool EffectGraph::addProcessor (int slotId,
                                std::unique_ptr<juce::AudioProcessor> processor,
                                juce::String& errorMessage,
                                EffectScope scope)
{
    return installProcessor (slotId, std::move (processor), errorMessage, std::move (scope), false);
}

bool EffectGraph::replaceProcessor (int slotId, std::unique_ptr<juce::AudioProcessor> processor,
                                    juce::String& errorMessage)
{
    return installProcessor (slotId, std::move (processor), errorMessage, {}, true);
}

bool EffectGraph::installProcessor (int slotId, std::unique_ptr<juce::AudioProcessor> processor,
                                    juce::String& errorMessage, EffectScope scope, bool replacing)
{
    errorMessage.clear();
    const ScopedEdit edit (*this);
    if (! edit)
    {
        errorMessage = "Timed out while preparing the effect graph.";
        return false;
    }
    const auto position = findSlot (slotId);
    if (slotId <= 0 || processor == nullptr || replacing != (position != slots.end()))
    {
        errorMessage = replacing ? "The effect slot is no longer available." : "Invalid or duplicate effect slot.";
        return false;
    }
    const auto index = static_cast<size_t> (std::distance (slots.begin(), position));
    std::optional<SlotNode> previous;
    if (replacing)
    {
        previous = *position;
        scope = previous->scope;
    }
    try
    {
        if (! configureProcessor (*processor, scope, errorMessage)) return false;
    }
    catch (...)
    {
        errorMessage = "The plug-in failed while configuring its audio channels.";
        return false;
    }

    auto node = graph.addNode (std::move (processor),
                               std::nullopt,
                               juce::AudioProcessorGraph::UpdateKind::none);
    if (node == nullptr)
    {
        errorMessage = "Could not add the effect processor to the audio graph.";
        return false;
    }

    if (previous && node->isBypassed() != previous->bypassed)
        node->setBypassed (previous->bypassed);
    const bool bypassed = node->isBypassed();
    const bool suspend = bypassed && ! node->getProcessor()->isSuspended();
    if (suspend) node->getProcessor()->suspendProcessing (true);
    SlotNode candidate { slotId, node, std::move (scope), false, 0, bypassed, suspend };
    if (previous) slots[index] = std::move (candidate);
    else slots.push_back (std::move (candidate));
    if (auto* plugin = dynamic_cast<juce::AudioPluginInstance*> (node->getProcessor()))
        static_cast<void> (juce::VST3PluginFormatHeadless::setRestartHandler (*plugin, this));
    if (rebuildConnections())
    {
        // Preparation can notify the host even if the candidate ultimately fails.
        node->getProcessor()->addListener (this);
        if (node->isBypassed() != bypassed) parameterChanged.store (true, std::memory_order_release);
        if (previous) removeDisconnectedNodes ({ &*previous, 1 });
        return true;
    }

    if (previous) slots[index] = std::move (*previous);
    else slots.pop_back();
    retireNode (node);
    graph.removeNode (node->nodeID, juce::AudioProcessorGraph::UpdateKind::none);
    const auto restored = rebuildConnections();
    if (! restored) processingReady.store (false, std::memory_order_release);
    errorMessage = "The plug-in failed while preparing its " + juce::String (currentChannelLayout.size())
        + "-channel audio path.";
    if (! restored) errorMessage += " The previous effect chain could not be restored; effects are suspended.";
    return false;
}

void EffectGraph::removeDisconnectedNodes (std::span<SlotNode> removed)
{
    // JUCE still renders disconnected nodes. Publish their removal before audio resumes.
    for (const auto& slot : removed)
        graph.removeNode (slot.node->nodeID, juce::AudioProcessorGraph::UpdateKind::none);
    if (! rebuildGraph())
    {
        processingReady.store (false);
        reconfigurationError = "The updated effect chain could not be prepared. Replace the chain to restore processing.";
    }
    for (auto& slot : removed) retireNode (std::move (slot.node));
}

bool EffectGraph::removeProcessor (int slotId)
{
    const ScopedEdit edit (*this);
    if (! edit) return false;
    const auto position = findSlot (slotId);
    if (position == slots.end())
        return false;

    const auto index = std::distance (slots.begin(), position);
    auto removedSlot = *position;
    slots.erase (position);
    if (! rebuildConnections())
    {
        slots.insert (slots.begin() + index,
                      std::move (removedSlot));
        if (! rebuildConnections()) processingReady.store (false, std::memory_order_release);
        return false;
    }

    removeDisconnectedNodes ({ &removedSlot, 1 });
    return true;
}

bool EffectGraph::clearProcessors()
{
    const ScopedEdit edit (*this);
    if (! edit) return false;
    if (slots.empty())
        return true;

    auto removedSlots = slots;
    slots.clear();
    if (! rebuildConnections())
    {
        slots = std::move (removedSlots);
        if (! rebuildConnections()) processingReady.store (false, std::memory_order_release);
        return false;
    }

    removeDisconnectedNodes (removedSlots);
    return true;
}

bool EffectGraph::moveProcessor (int fromIndex, int toIndex)
{
    const ScopedEdit edit (*this);
    if (! edit) return false;
    if (! juce::isPositiveAndBelow (fromIndex, size())
        || ! juce::isPositiveAndBelow (toIndex, size()))
        return false;

    if (fromIndex == toIndex)
        return true;

    auto previousSlots = slots;
    auto slot = slots[static_cast<size_t> (fromIndex)];
    slots.erase (slots.begin() + fromIndex);
    slots.insert (slots.begin() + toIndex, std::move (slot));
    if (rebuildConnections())
        return true;

    slots = std::move (previousSlots);
    if (! rebuildConnections()) processingReady.store (false, std::memory_order_release);
    return false;
}

bool EffectGraph::setProcessorOrder (const std::vector<int>& orderedSlotIds)
{
    const ScopedEdit edit (*this);
    if (! edit) return false;
    if (orderedSlotIds.size() != slots.size())
        return false;

    std::vector<SlotNode> reordered;
    reordered.reserve (slots.size());
    for (const auto slotId : orderedSlotIds)
    {
        const auto position = findSlot (slotId);
        if (position == slots.end()
            || std::find_if (reordered.begin(), reordered.end(), [slotId] (const auto& slot)
            {
                return slot.slotId == slotId;
            }) != reordered.end())
            return false;

        reordered.push_back (*position);
    }

    auto previousSlots = slots;
    slots = std::move (reordered);
    if (rebuildConnections())
        return true;

    slots = std::move (previousSlots);
    if (! rebuildConnections()) processingReady.store (false, std::memory_order_release);
    return false;
}

bool EffectGraph::setBypassed (int slotId, bool shouldBypass)
{
    const ScopedEdit edit (*this);
    if (! edit) return false;
    const auto position = findSlot (slotId);
    if (position == slots.end())
        return false;

    if (position->node->isBypassed() != shouldBypass)
        position->node->setBypassed (shouldBypass);
    if (position->bypassed == shouldBypass) return true;
    const bool previous = std::exchange (position->bypassed, shouldBypass);
    if (rebuildConnections())
    {
        // JUCE also schedules disconnected nodes. Stop a bypassed processor
        // while retaining its native instance and editor.
        auto& processor = *position->node->getProcessor();
        if (shouldBypass && ! processor.isSuspended())
        {
            processor.suspendProcessing (true);
           #if JUCE_MAC
            if (auto* isolated = dynamic_cast<IsolatedPluginInstance*> (&processor))
                isolated->discardBufferedAudio();
           #endif
            position->suspendedForBypass = true;
        }
        else if (! shouldBypass && position->suspendedForBypass)
        {
            processor.suspendProcessing (false);
            position->suspendedForBypass = false;
        }
        return true;
    }
    position->bypassed = previous;
    position->node->setBypassed (previous);
    if (! rebuildConnections())
        processingReady.store (false, std::memory_order_release);
    return false;
}

bool EffectGraph::setChannelLayout (const juce::AudioChannelSet& channelLayout,
                                    juce::String& errorMessage)
{
    errorMessage.clear();
    if (channelLayout.isDisabled() || channelLayout.size() <= 0)
    {
        errorMessage = "The requested output layout is empty.";
        return false;
    }

    if (channelLayout == currentChannelLayout) return true;
    const ScopedEdit edit (*this);
    if (! edit)
    {
        errorMessage = "Timed out while preparing the effect graph for a layout change.";
        return false;
    }
    std::vector<juce::AudioProcessor::BusesLayout> requestedLayouts, previousLayouts;
    requestedLayouts.reserve (slots.size());
    previousLayouts.reserve (slots.size());
    try
    {
        for (const auto& slot : slots)
        {
            auto& processor = *slot.node->getProcessor();
            if (! validateEffectScope (slot.scope, channelLayout, errorMessage)) return false;
            juce::AudioProcessor::BusesLayout requested;
            if (! createProcessorLayout (processor, channelLayout, slot.scope, requested)
                || ! processor.checkBusesLayoutSupported (requested))
            {
                errorMessage = processor.getName() + " does not support "
                    + channelLayout.getDescription() + " (" + juce::String (channelLayout.size())
                    + "-channel) processing.";
                return false;
            }
            requestedLayouts.push_back (std::move (requested));
            previousLayouts.push_back (processor.getBusesLayout());
        }
    }
    catch (...)
    {
        errorMessage = "A plug-in failed while checking the requested output layout.";
        return false;
    }

    const auto previousLayout = currentChannelLayout;
    const auto configureGraph = [&] (const juce::AudioChannelSet& layout)
    {
        currentChannelLayout = layout;
        graph.setPlayConfigDetails (layout.size(), layout.size(), currentSampleRate, currentBlockSize);
        static_cast<juce::AudioProcessorGraph::AudioGraphIOProcessor*> (inputNode->getProcessor())
            ->setParentGraph (&graph);
        static_cast<juce::AudioProcessorGraph::AudioGraphIOProcessor*> (outputNode->getProcessor())
            ->setParentGraph (&graph);
        if (! rebuildConnections()) throw std::runtime_error ("Could not rebuild the effect graph.");
        if (prepared) graph.prepareToPlay (currentSampleRate, currentBlockSize);
        recordConfiguration (true);
        processingReady.store (prepared, std::memory_order_release);
    };
    try
    {
        processingReady.store (false, std::memory_order_release);
        if (prepared) graph.releaseResources();
        for (size_t i = 0; i < slots.size(); ++i)
            if (! slots[i].node->getProcessor()->setBusesLayout (requestedLayouts[i]))
                throw std::runtime_error ("A plug-in rejected the requested output layout.");
        configureGraph (channelLayout);
        return true;
    }
    catch (...)
    {
        errorMessage = "A plug-in failed while applying the requested output layout.";
    }
    try
    {
        if (prepared) graph.releaseResources();
        for (size_t i = 0; i < slots.size(); ++i)
            if (! slots[i].node->getProcessor()->setBusesLayout (previousLayouts[i]))
                throw std::runtime_error ("Could not restore plug-in layout.");
        configureGraph (previousLayout);
    }
    catch (...)
    {
        currentChannelLayout = previousLayout;
        processingReady.store (false, std::memory_order_release);
        errorMessage += " The previous effect configuration could not be prepared; effects are suspended.";
    }
    return false;
}

int EffectGraph::size() const
{
    return static_cast<int> (slots.size());
}

int EffectGraph::getSlotIdAtIndex (int index) const
{
    return juce::isPositiveAndBelow (index, size()) ? slots[static_cast<size_t> (index)].slotId : 0;
}

juce::AudioProcessor* EffectGraph::getProcessor (int slotId) const
{
    const auto node = getProcessorNode (slotId);
    return node != nullptr ? node->getProcessor() : nullptr;
}

juce::AudioProcessorGraph::Node::Ptr EffectGraph::getProcessorNode (int slotId) const
{
    const auto position = findSlot (slotId);
    return position == slots.end() ? nullptr : position->node;
}

const EffectScope* EffectGraph::getProcessorScope (int slotId) const
{
    const auto position = findSlot (slotId);
    return position == slots.end() ? nullptr : &position->scope;
}

bool EffectGraph::setProcessorScope (int slotId, const EffectScope& scope, juce::String& errorMessage)
{
    errorMessage.clear();
    const auto position = findSlot (slotId);
    if (position == slots.end())
    {
        errorMessage = "The effect slot no longer exists.";
        return false;
    }
    if (! validateEffectScope (scope, currentChannelLayout, errorMessage))
        return false;
    if (position->scope == scope)
        return true;

    const ScopedEdit edit (*this);
    if (! edit)
    {
        errorMessage = "Timed out while preparing the effect for a channel scope change.";
        return false;
    }
    auto& processor = *position->node->getProcessor();
    const auto previousLayout = processor.getBusesLayout();
    const auto previousScope = position->scope;
    juce::AudioProcessor::BusesLayout requested;
    try
    {
        if (! createProcessorLayout (processor, currentChannelLayout, scope, requested)
            || ! processor.checkBusesLayoutSupported (requested))
        {
            errorMessage = processor.getName() + " does not support the selected effect channel scope.";
            return false;
        }
    }
    catch (...)
    {
        errorMessage = "The plug-in failed while checking the selected effect channel scope.";
        return false;
    }
    const auto layoutChanged = previousLayout != requested;
    const auto applyLayout = [&] (const juce::AudioProcessor::BusesLayout& layout)
    {
        if (prepared && layoutChanged) processor.releaseResources();
        if (! processor.setBusesLayout (layout))
            throw std::runtime_error ("The plug-in rejected the effect channel scope.");
        if (prepared && layoutChanged) processor.prepareToPlay (currentSampleRate, currentBlockSize);
    };
    try
    {
        applyLayout (requested);
        position->scope = scope;
        if (rebuildConnections()) return true;
    }
    catch (...) {}
    errorMessage = "The plug-in failed while applying the selected effect channel scope.";
    position->scope = previousScope;
    try
    {
        applyLayout (previousLayout);
        if (! rebuildConnections()) throw std::runtime_error ("Could not restore effect connections.");
    }
    catch (...)
    {
        processingReady.store (false, std::memory_order_release);
        errorMessage += " The previous effect configuration could not be prepared; effects are suspended.";
    }
    return false;
}

bool EffectGraph::rebuildConnections()
{
    for (const auto& connection : graph.getConnections())
        graph.removeConnection (connection, juce::AudioProcessorGraph::UpdateKind::none);

    std::vector<juce::AudioProcessorGraph::NodeAndChannel> sources;
    for (int channel = 0; channel < currentChannelLayout.size(); ++channel)
        sources.push_back ({ inputNode->nodeID, channel });
    for (const auto& slot : slots)
    {
        if (slot.bypassed) continue;
        const auto count = slot.scope.empty() ? currentChannelLayout.size()
                                              : static_cast<int> (slot.scope.size());
        for (int channel = 0; channel < count; ++channel)
        {
            const auto outputChannel = slot.scope.empty() ? channel
                : currentChannelLayout.getChannelIndexForType (slot.scope[static_cast<size_t> (channel)]);
            if (! graph.addConnection ({ sources[static_cast<size_t> (outputChannel)],
                                        { slot.node->nodeID, channel } },
                                       juce::AudioProcessorGraph::UpdateKind::none))
                return false;
            sources[static_cast<size_t> (outputChannel)] = { slot.node->nodeID, channel };
        }
    }

    for (int channel = 0; channel < currentChannelLayout.size(); ++channel)
        if (! graph.addConnection ({ sources[static_cast<size_t> (channel)], { outputNode->nodeID, channel } },
                                   juce::AudioProcessorGraph::UpdateKind::none))
            return false;

    return rebuildGraph();
}

bool EffectGraph::rebuildGraph()
{
    const ScopedEdit edit (*this);
    if (! edit) return false;
    try
    {
        graph.rebuild();
        recordConfiguration();
        return true;
    }
    catch (...)
    {
        return false;
    }
}

void EffectGraph::recordConfiguration (bool clearHistory)
{
    finishCompletedReconfiguration();
    for (auto& slot : slots) slot.adoptedLatency = slot.node->getProcessor()->getLatencySamples();
    const auto revision = graph.getPublishedRenderRevision();
    if (revision != publishedRevision || clearHistory)
    {
        publishedRevision = revision;
        adoptionRequiredRevision.store (revision);
        ++wetEpoch;
        configurationChanged = true;
        if (batchSerial.load() != 0) completionSent = false;
    }
    clearHistoryPending = clearHistoryPending || clearHistory;
}

void EffectGraph::publishConfiguration()
{
    if (reconfigurationSuspensions != 0) return;
    finishCompletedReconfiguration();
    if (! configurationChanged || batchSerial.load() != 0) return;
    if (reconfiguration.configure)
    {
        const auto result = reconfiguration.configure (getLatencySamples(), publishedRevision,
                                                       wetEpoch.load(), clearHistoryPending);
        if (result.failed()) reconfigurationError = result.getErrorMessage();
    }
    configurationChanged = clearHistoryPending = false;
}

bool EffectGraph::configureProcessor (juce::AudioProcessor& processor, const EffectScope& scope,
                                      juce::String& errorMessage) const
{
    if (! validateEffectScope (scope, currentChannelLayout, errorMessage))
        return false;
    juce::AudioProcessor::BusesLayout layout;
    if (! createProcessorLayout (processor, currentChannelLayout, scope, layout)
        || ! processor.checkBusesLayoutSupported (layout)
        || ! processor.setBusesLayout (layout))
    {
        const auto requested = scope.empty() ? currentChannelLayout.getDescription()
            : scope.size() == 1 ? juce::String ("mono") : juce::String ("stereo");
        errorMessage = processor.getName() + " cannot process the requested " + requested
            + " effect scope.";
        if ((scope.empty() ? static_cast<size_t> (currentChannelLayout.size()) : scope.size()) == 1)
            errorMessage += " Choose a mono-compatible plug-in or insert this effect on a stereo bus.";
        else
            errorMessage += " Choose a plug-in supporting this channel width, or use a compatible bus.";
        return false;
    }

    processor.setRateAndBufferSizeDetails (currentSampleRate, currentBlockSize);
    return true;
}

bool EffectGraph::createProcessorLayout (const juce::AudioProcessor& processor,
                                         const juce::AudioChannelSet& channelLayout,
                                         const EffectScope& scope,
                                         juce::AudioProcessor::BusesLayout& busesLayout) const
{
    busesLayout = processor.getBusesLayout();
    if (busesLayout.inputBuses.isEmpty() || busesLayout.outputBuses.isEmpty())
        return false;

    for (auto& bus : busesLayout.inputBuses)
        bus = juce::AudioChannelSet::disabled();
    for (auto& bus : busesLayout.outputBuses)
        bus = juce::AudioChannelSet::disabled();

    const auto processingLayout = scope.empty() ? channelLayout
        : scope.size() == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    busesLayout.inputBuses.getReference (0) = processingLayout;
    busesLayout.outputBuses.getReference (0) = processingLayout;
    return true;
}

std::vector<EffectGraph::SlotNode>::iterator EffectGraph::findSlot (int slotId)
{
    return std::find_if (slots.begin(), slots.end(), [slotId] (const auto& slot)
    {
        return slot.slotId == slotId;
    });
}

std::vector<EffectGraph::SlotNode>::const_iterator EffectGraph::findSlot (int slotId) const
{
    return std::find_if (slots.cbegin(), slots.cend(), [slotId] (const auto& slot)
    {
        return slot.slotId == slotId;
    });
}
