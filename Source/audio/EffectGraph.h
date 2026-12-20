#pragma once

#include "EffectScope.h"
#include "plugins/PluginControlScope.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

class EffectGraph : private juce::AudioProcessorListener,
                    private juce::AudioPlayHead,
                    private juce::Timer,
                    private juce::VST3PluginFormatHeadless::RestartHandler
{
public:
    struct StateChanges
    {
        std::atomic<uint64_t> revision { 0 };

        // getStateInformation may send synchronous notifications while serialising.
        [[nodiscard]] auto suppressSynchronousNotifications() const
        {
            return juce::ScopedValueSetter<const StateChanges*> (capturing, this);
        }

        void notify() noexcept
        {
            if (capturing != this) revision.fetch_add (1, std::memory_order_release);
        }

    private:
        inline static thread_local const StateChanges* capturing = nullptr;
    };

    explicit EffectGraph (std::shared_ptr<StateChanges> = {});
    ~EffectGraph() override;

    void prepareToPlay (double sampleRate,
                        int blockSize,
                        const juce::AudioChannelSet& channelLayout);
    void releaseResources();
    struct RenderResult
    {
        bool processed = false;
        uint64_t sequenceRevision = 0, wetEpoch = 0;
    };
    RenderResult processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi,
                               uint64_t requiredRevision = 0);
    struct ReconfigurationCallbacks
    {
        std::function<uint64_t()> request;
        std::function<bool(uint64_t)> isQuiescent, isFinished;
        std::function<juce::Result(uint64_t, int, uint64_t, uint64_t, bool, bool)> complete;
        std::function<juce::Result(int, uint64_t, uint64_t, bool)> configure;
        std::function<juce::Result()> service;
    };
    void setReconfigurationCallbacks (ReconfigurationCallbacks callbacks);
    void setStateTracking (bool active) noexcept { trackState.store (active && stateChanges); }
    ReconfigurationCallbacks takeReconfigurationCallbacks() noexcept { return std::move (reconfiguration); }
    void suspendReconfiguration() noexcept { ++reconfigurationSuspensions; }
    void resumeReconfiguration();
    uint64_t getConfigurationEpoch() const noexcept { return wetEpoch.load(); }
    uint64_t getPublishedRevision() const noexcept { return graph.getPublishedRenderRevision(); }
    [[nodiscard]] int getLatencySamples() const noexcept;
    [[nodiscard]] juce::String takeReconfigurationError();
    [[nodiscard]] bool retireRestartHandlers() noexcept;
    // Audio thread only; position describes the start of the block.
    void setTransportPosition (double seconds, bool playing) noexcept;
    bool clearTails (juce::String& errorMessage);
    bool beginStateCapture (int timeoutMilliseconds = 1000);
    void endStateCapture() noexcept;

    bool addProcessor (int slotId,
                       std::unique_ptr<juce::AudioProcessor> processor,
                       juce::String& errorMessage,
                       EffectScope scope = {});
    bool replaceProcessor (int slotId, std::unique_ptr<juce::AudioProcessor>, juce::String& errorMessage);
    bool removeProcessor (int slotId);
    bool clearProcessors();
    bool moveProcessor (int fromIndex, int toIndex);
    bool setProcessorOrder (const std::vector<int>& orderedSlotIds);
    bool setBypassed (int slotId, bool shouldBypass);
    bool setProcessorScope (int slotId, const EffectScope&, juce::String& errorMessage);
    bool setChannelLayout (const juce::AudioChannelSet& channelLayout, juce::String& errorMessage);

    [[nodiscard]] int size() const;
    [[nodiscard]] int getSlotIdAtIndex (int index) const;
    [[nodiscard]] juce::AudioProcessor* getProcessor (int slotId) const;
    [[nodiscard]] juce::AudioProcessorGraph::Node::Ptr getProcessorNode (int slotId) const;
    [[nodiscard]] const EffectScope* getProcessorScope (int slotId) const;

private:
    juce::Optional<PositionInfo> getPosition() const override { return transportPosition; }
    PositionInfo transportPosition;
    class ScopedEdit;

    struct SlotNode
    {
        int slotId = 0;
        juce::AudioProcessorGraph::Node::Ptr node;
        EffectScope scope;
        bool restartFailed = false;
        int adoptedLatency = 0;
        bool bypassed = false;
        bool suspendedForBypass = false;
    };

    bool installProcessor (int slotId, std::unique_ptr<juce::AudioProcessor>, juce::String& errorMessage,
                           EffectScope scope, bool replacing);
    bool rebuildConnections();
    bool rebuildGraph();
    void recordConfiguration (bool clearHistory = false);
    void publishConfiguration();
    void collectRetiringNodes();
    void removeDisconnectedNodes (std::span<SlotNode>);
    void detachProcessor (juce::AudioProcessor&);
    void retireNode (juce::AudioProcessorGraph::Node::Ptr);
    void requestReconfiguration();
    void finishCompletedReconfiguration();
    bool hasUnadoptedLatency() const;
    bool batchIsQuiescent() const;
    bool hasPendingRestarts() const;
    Decision beforeRestart (juce::AudioPluginInstance&, juce::int32 flags) noexcept override;
    void afterRestart (juce::AudioPluginInstance&, juce::int32 flags,
                       const juce::VST3PluginFormatHeadless::RestartResult&) noexcept override;
    bool configureProcessor (juce::AudioProcessor& processor, const EffectScope&,
                             juce::String& errorMessage) const;
    bool createProcessorLayout (const juce::AudioProcessor& processor,
                                const juce::AudioChannelSet& channelLayout,
                                const EffectScope&,
                                juce::AudioProcessor::BusesLayout& busesLayout) const;
    [[nodiscard]] std::vector<SlotNode>::iterator findSlot (int slotId);
    [[nodiscard]] std::vector<SlotNode>::const_iterator findSlot (int slotId) const;
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override;
    void audioProcessorChanged (juce::AudioProcessor*,
                                const juce::AudioProcessorListener::ChangeDetails&) override;
    void timerCallback() override;

    std::optional<PluginControlScope> destructionScope;
    juce::AudioProcessorGraph graph;
    juce::AudioProcessorGraph::Node::Ptr inputNode;
    juce::AudioProcessorGraph::Node::Ptr outputNode;
    std::vector<SlotNode> slots;
    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;
    juce::AudioChannelSet currentChannelLayout = juce::AudioChannelSet::stereo();
    bool prepared = false;
    ReconfigurationCallbacks reconfiguration;
    std::recursive_timed_mutex controlMutex;
    std::optional<PluginControlScope> pluginControlScope;
    std::vector<juce::AudioProcessorGraph::Node::Ptr> retiringNodes;
    bool controlPumpActive = false;
    unsigned reconfigurationSuspensions = 0;
    unsigned controlDepth = 0;
    std::atomic<uint64_t> batchSerial { 0 };
    std::atomic_bool reconfigurationHold { false };
    std::atomic<uint64_t> wetEpoch { 1 };
    uint64_t publishedRevision = 0;
    std::atomic<uint64_t> adoptionRequiredRevision { 0 };
    unsigned activeRestarts = 0;
    bool completionSent = false, deferredRestart = false;
    bool configurationChanged = false, clearHistoryPending = false;
    juce::String reconfigurationError;
    std::atomic_bool processingReady { false };
    std::atomic_bool stateCaptureRequested { false };
    std::atomic<int> activeProcessCallbacks { 0 };
    std::atomic_bool latencyChanged { false };
    std::atomic_bool parameterChanged { false };
    const std::shared_ptr<StateChanges> stateChanges;
    std::atomic_bool trackState { false };
};
