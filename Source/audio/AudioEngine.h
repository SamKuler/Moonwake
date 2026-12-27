#pragma once

#include "SourceEffects.h"
#include "DopOutput.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include "audio/ChannelMappedAudioSource.h"
#include "audio/ConsoleGraph.h"
#include "audio/ExclusiveOutput.h"
#include "audio/SystemPlaybackTransport.h"
#include "audio/OutputLayout.h"
#include "audio/MonitorRenderer.h"
#include "audio/OutputChannelMix.h"
#include "audio/OutputMeter.h"
#include "audio/AudioVisualiser.h"
#include "audio/SourceMonitor.h"
#include "audio/LoudnessComparison.h"
#include "audio/OutputCalibrationProcessor.h"
#include "audio/ListeningOutputConfiguration.h"
#include "audio/AudioOutputRoute.h"
#include "audio/LiveAudioInput.h"
#include "audio/PluginReconfigurationTransition.h"
#include "plugins/PluginReconfigurationMode.h"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

struct AudioDeviceOutputChannel
{
    int deviceChannelIndex = -1; // Zero-based index in the device's physical output list.
    juce::String name;
};

struct AudioDeviceSettingsView
{
    bool followsSystemDefault = false;
    bool supportsSystemDefault = false;
    juce::String currentDevice;
    juce::String currentDeviceIdentifier;
    juce::StringArray devices;
    double currentSampleRate = 0.0;
    juce::Array<double> sampleRates;
    int currentBufferSize = 0;
    juce::Array<int> bufferSizes;
    int availableOutputChannels = 0;
    // Ordered exactly like the packed output buffers supplied to the audio callback.
    std::vector<AudioDeviceOutputChannel> activeOutputChannels;
    std::vector<AudioDeviceOutputChannel> outputChannels;
    // Logical speaker order -> zero-based physical output, or -1 when disconnected.
    std::vector<int> outputRouting;
    bool exclusiveOutputActive = false;
};

struct AudioDeviceBackendState
{
    bool open = false;
    juce::String name;
    double sampleRate = 0.0;
    juce::Array<double> sampleRates;
    int bufferSize = 0;
    juce::Array<int> bufferSizes;
    int availableOutputChannels = 0;
    juce::StringArray outputChannelNames {};
    juce::BigInteger activeOutputChannels {};
    juce::String identifier {};
};

class IAudioDeviceBackend
{
public:
    virtual ~IAudioDeviceBackend() = default;
    virtual juce::String initialiseWithDefaultDevices (int inputChannels,
                                                        int outputChannels) = 0;
    [[nodiscard]] virtual juce::StringArray getOutputDeviceNames() const = 0;
    [[nodiscard]] virtual bool supportsSystemDefaultOutput() const { return false; }
    [[nodiscard]] virtual juce::String getSystemDefaultOutputDevice() const { return {}; }
    virtual bool takeSystemDefaultOutputChange() { return false; }
    [[nodiscard]] virtual AudioDeviceBackendState getCurrentDeviceState() const = 0;
    [[nodiscard]] virtual int getXRunCount() const noexcept { return -1; }
    [[nodiscard]] virtual juce::AudioDeviceManager::AudioDeviceSetup
        getAudioDeviceSetup() const = 0;
    virtual juce::String setAudioDeviceSetup (
        const juce::AudioDeviceManager::AudioDeviceSetup&, bool chosen) = 0;
    [[nodiscard]] virtual juce::String validateLiveInputOutput (const juce::String&) const { return {}; }
    // Device-owning backends release their platform handle after the callback has detached.
    virtual void closeAudioDevice() {}
    virtual std::unique_ptr<ExclusiveOutput::HAL> createExclusiveOutputHAL() { return {}; }
    [[nodiscard]] virtual juce::String getOutputDeviceIdentifier (const juce::String&) const { return {}; }
    virtual void addAudioCallback (juce::AudioIODeviceCallback*) = 0;
    virtual void removeAudioCallback (juce::AudioIODeviceCallback*) = 0;
    virtual juce::String openDeviceConfiguration()
    {
        return "Device configuration is unavailable for this audio backend.";
    }
};

class AudioEngine
{
    enum class InputRoute { library, hardware, systemAudio };

public:
    AudioEngine();
    explicit AudioEngine (std::unique_ptr<IAudioDeviceBackend>);
    AudioEngine (std::unique_ptr<IAudioDeviceBackend>,
                 std::function<std::unique_ptr<SystemPlaybackBackend>()>);
    ~AudioEngine();

    // Freezes source consumption while the control thread edits playback state.
    // Effect processing remains active, including tails from previous input.
    class ScopedPlaybackEdit final
    {
    public:
        explicit ScopedPlaybackEdit (AudioEngine&);
        ~ScopedPlaybackEdit();
        void release() noexcept;
        void releaseWhenDeviceDetaches() noexcept;
        ScopedPlaybackEdit (const ScopedPlaybackEdit&) = delete;
        ScopedPlaybackEdit& operator= (const ScopedPlaybackEdit&) = delete;

    private:
        AudioEngine* engine;
    };

    juce::String initialise();
    void shutdown();

    juce::String setSystemPlaybackEnabled (bool);
    [[nodiscard]] bool isSystemPlaybackEnabled() const noexcept { return systemPlaybackEnabled; }
    [[nodiscard]] bool isSystemPlaybackActive() const noexcept { return systemPlaybackEnabled && ! isLiveInputSelected(); }
    [[nodiscard]] static bool supportsSystemPlayback() noexcept;
    void pollPlayback();
    DopOutput& singleTrackDop() noexcept { return dopOutput; }
    [[nodiscard]] bool isSystemPlaybackDeviceChangePending() const noexcept { return pendingSystemDevice.has_value(); }
    std::optional<juce::Result> takeSystemPlaybackDeviceChangeResult() { return std::exchange (systemDeviceChangeResult, {}); }
    [[nodiscard]] juce::String getPlaybackReadError() const;

    juce::String selectLiveInput (const juce::String& deviceId);
    juce::String startLiveInput();
    void stopLiveInput();
    void pollLiveInput();
    [[nodiscard]] bool isLiveInputSelected() const noexcept { return inputRoute.load() != InputRoute::library; }
    [[nodiscard]] LiveInputStatus getLiveInputStatus() const;

    bool loadFile (const juce::File& file);
    SongTransitionReport getSongTransitionStatus() const { return playbackSource.getSongTransitionStatus(); }
    void setSongTransitionSettings (SongTransitionSettings);
    void setHighQualityResampling (bool enabled) noexcept { playbackSource.setHighQualityResampling (enabled); }
    bool getHighQualityResampling() const noexcept { return playbackSource.getHighQualityResampling(); }
    void setSourceEffects (SourceEffects value) noexcept
    {
        sourceEffects = value;
        playbackSource.setPlaybackRate (sourceEffects.playbackRate());
    }
    SourceEffects getSourceEffects() const noexcept { return sourceEffects; }
    bool supportsSourceEffects() const noexcept { return ! isSystemPlaybackActive() && ! isLiveInputSelected(); }
    double getPlaybackRate() const noexcept { return supportsSourceEffects() ? playbackSource.getPlaybackRate() : 1.; }
    bool loadPlaybackPlan (AudioPlaybackPlan plan, double startSeconds = 0.0);
    bool setUpcomingPlayback (std::vector<AudioPlaybackItem> items, int repeatFrom = -1,
                              std::optional<AudioPlaybackProgress> expected = {});
    [[nodiscard]] AudioPlaybackProgress getPlaybackProgress() const;
    [[nodiscard]] PlaybackDisplayClock displayClock() const
    {
        return isSystemPlaybackActive() ? PlaybackDisplayClock { systemPlayback.progress() } : playbackSource.displayClock();
    }
    [[nodiscard]] ObjectAudio::Scene getObjectScene() const;
    Spatial::HeadTracking& headTracking() { return playbackSource.headTracking(); }
    [[nodiscard]] bool supportsHeadTracking() const;
    void setHeadTrackingEnabled (bool);
    [[nodiscard]] juce::String audioDiagnostics();
    void setSpatialSettings (Spatial::Settings);
    Spatial::Monitor spatialMonitor() const;
    double livePosition() const noexcept { return effectProcessingSource.livePositionSeconds.load (std::memory_order_relaxed); }
    ObjectAudio::ObjectMix getObjectMix() const;
    bool setObjectMix (const ObjectAudio::ObjectMix&);
    Spatial::Settings getSpatialSettings() const { return playbackSource.getSpatialSettings(); }
    std::vector<AudioPreparationFailure> drainPreparationFailures();
    void unload();
    void play();
    void pause();
    void stop();
    bool seekToSeconds (double seconds);
    void setGain (double gain);
    [[nodiscard]] std::vector<OutputChannelMix> getOutputChannelMix() const;
    bool setOutputChannelMix (juce::AudioChannelSet::ChannelType, float gain, bool muted, bool solo);
    void resetOutputChannelMix();
    [[nodiscard]] std::vector<OutputChannelCalibration> getOutputCalibration() const;
    juce::String setOutputCalibration (const OutputChannelCalibration&);
    juce::String setOutputCalibration (juce::AudioChannelSet::ChannelType, float trimDb,
                                       double delayMs, bool inverted);
    void resetOutputCalibration();
    [[nodiscard]] OutputEqualizer getHeadphoneEqualizer() const;
    juce::Result setHeadphoneEqualizer (const OutputEqualizer&);
    [[nodiscard]] const HeadphoneEqualizers& getHeadphoneEqualizers() const noexcept { return headphoneEqualizers; }
    void restoreHeadphoneEqualizers (HeadphoneEqualizers);
    [[nodiscard]] juce::String validateCalibrationTestSignal (const CalibrationTestSignal&) const;
    juce::String setCalibrationTestSignal (CalibrationTestSignal);
    void stopCalibrationTestSignal() noexcept;
    [[nodiscard]] CalibrationTestSignal getCalibrationTestSignal() const;

    struct PreparedEffect
    {
        int slotId = 0;
        std::unique_ptr<juce::AudioPluginInstance> plugin;
        EffectScope scope;
        bool bypassed = false;
        ConsoleChannelId channelId = "master";
    };
    juce::Result setConsoleState (const ConsoleState&);
    bool addChannelEffectPlugin (const ConsoleChannelId&, int, std::unique_ptr<juce::AudioPluginInstance>,
                                 juce::String& error, EffectScope = {});
    bool replaceChannelEffectPlugin (const ConsoleChannelId&, int, std::unique_ptr<juce::AudioPluginInstance>,
                                     juce::String& error);
    bool removeChannelEffectPlugin (const ConsoleChannelId&, int);
    EffectGraph::StateChanges& effectStateChanges() noexcept { return *effectProcessingSource.stateChanges; }
    bool setChannelEffectBypassed (const ConsoleChannelId&, int, bool);
    bool setChannelEffectOrder (const ConsoleChannelId&, const std::vector<int>&);
    bool setChannelEffectScope (const ConsoleChannelId&, int, const EffectScope&, juce::String&);
    juce::AudioPluginInstance* getChannelEffectPlugin (const ConsoleChannelId&, int) const;
    juce::AudioProcessorGraph::Node::Ptr getChannelEffectNode (const ConsoleChannelId&, int) const;
    juce::AudioProcessorGraph::Node::Ptr getCapturedChannelEffectNode (const ConsoleChannelId&, int) const;
    juce::String replaceChannelEffectPlugins (const ConsoleChannelId&, std::vector<PreparedEffect>);
    void setMasterDim (bool value) noexcept { effectProcessingSource.monitorDim.store (value); }
    void setMasterMonoCheck (bool value) noexcept { effectProcessingSource.monitorMono.store (value); }
    bool isMasterDim() const noexcept { return effectProcessingSource.monitorDim.load(); }
    bool isMasterMonoCheck() const noexcept { return effectProcessingSource.monitorMono.load(); }
    ConsoleMeterReading getConsoleMeter (const ConsoleChannelId&) const;
    void setStripVuEnabled (bool enabled) { effectProcessingSource.stripVuEnabled.store (enabled, std::memory_order_relaxed); }
    void setConsoleVuTap (ConsoleVuTap tap) { effectProcessingSource.vuTap.store (tap, std::memory_order_relaxed); }
    ConsoleVuTap getConsoleVuTap() const noexcept { return effectProcessingSource.vuTap.load (std::memory_order_relaxed); }
    void clearConsoleMeter (const ConsoleChannelId&);
    // Non-reentrant message-thread transactions, serialised by the controller.
    juce::String replaceEffectPlugins (std::vector<PreparedEffect>);
    [[nodiscard]] bool matchesListeningOutput (const ListeningOutputConfiguration&) const;
    juce::String applyListeningConfiguration (const ListeningOutputConfiguration&,
                                              std::vector<PreparedEffect>, std::shared_ptr<PreparedAudioReader> replacement = {},
                                              const ConsoleState* console = nullptr, bool keepOutput = false,
                                              std::optional<AudioPlaybackProgress> expected = {});
    juce::String setOutputLayout (OutputLayout layout,
                                 const std::vector<AudioOutputRoute>& savedRoutes = {},
                                 juce::String* routingWarning = nullptr,
                                 std::shared_ptr<PreparedAudioReader> replacement = {},
                                 std::optional<MonitorMode> nextMonitor = {});
    [[nodiscard]] AudioDeviceSettingsView getDeviceSettings() const;
    [[nodiscard]] juce::String outputIdentifierFor (const juce::String& name) const { return deviceBackend->getOutputDeviceIdentifier (name); }
    [[nodiscard]] juce::String systemDefaultDeviceName() const { return deviceBackend->getSystemDefaultOutputDevice(); }
    juce::String setExclusiveOutputEnabled (bool);
    [[nodiscard]] bool isExclusiveOutputActive() const;
    [[nodiscard]] juce::String automaticRateChangeError() const;
    [[nodiscard]] uint64_t getDeviceConfigurationRevision() const noexcept;
    juce::String takeOutputError();
    juce::String selectOutputDevice (const juce::String& deviceName,
                                    const std::vector<AudioOutputRoute>& savedRoutes = {},
                                    juce::String* routingWarning = nullptr, std::shared_ptr<PreparedAudioReader> replacement = {});
    juce::String selectSystemDefaultOutput (const std::vector<AudioOutputRoute>& savedRoutes = {},
                                           juce::String* routingWarning = nullptr, std::shared_ptr<PreparedAudioReader> replacement = {});
    std::optional<juce::String> takeSystemDefaultOutputChange();
    bool synchronizeSystemDefaultOutput (const std::vector<AudioOutputRoute>&, juce::String& error,
                                         juce::String* routingWarning = nullptr);
    [[nodiscard]] bool followsSystemDefaultOutput() const noexcept { return followSystemDefault; }
    void restoreOutputDevicePreference (bool follows)
    {
        followSystemDefault = follows && deviceBackend->supportsSystemDefaultOutput();
    }
    juce::String setSampleRate (double sampleRate, std::shared_ptr<PreparedAudioReader> replacement = {});
    juce::String setBufferSize (int bufferSize);
    juce::String setOutputRouting (const std::vector<int>& physicalOutputs);
    [[nodiscard]] std::vector<int> defaultOutputRouting() const;
    juce::String openDeviceConfiguration();
    bool addEffectPlugin (int slotId,
                          std::unique_ptr<juce::AudioPluginInstance> plugin,
                          juce::String& errorMessage,
                          EffectScope scope = {});
    bool removeEffectPlugin (int slotId);
    bool clearEffectPlugins();
    bool moveEffectPlugin (int fromIndex, int toIndex);
    bool setEffectPluginOrder (const std::vector<int>& orderedSlotIds);
    bool setEffectBypassed (int slotId, bool shouldBypass);
    void setAllEffectsBypassed (bool) noexcept;
    void setLoudnessComparisonEnabled (bool);
    void resetLoudnessComparison() noexcept;
    [[nodiscard]] LoudnessComparisonStatus getLoudnessComparisonStatus();
    [[nodiscard]] bool areAllEffectsBypassed() const noexcept;
    bool clearEffectTails (juce::String& errorMessage);
    bool setEffectScope (int slotId, const EffectScope&, juce::String& errorMessage);
    [[nodiscard]] int getEffectPluginCount() const;
    [[nodiscard]] juce::AudioPluginInstance* getEffectPlugin (int slotId) const;
    [[nodiscard]] PluginReconfigurationMode getPluginReconfigurationMode() const noexcept;
    void setPluginReconfigurationMode (PluginReconfigurationMode) noexcept;
    bool beginEffectStateCapture (int timeoutMilliseconds = 1000);
    [[nodiscard]] juce::AudioProcessorGraph::Node::Ptr getCapturedEffectNode (int slotId) const;
    void endEffectStateCapture() noexcept;

    [[nodiscard]] bool isPlaying() const;
    [[nodiscard]] bool hasStreamFinished() const;
    [[nodiscard]] bool hasReadError() const;
    [[nodiscard]] double getCurrentPositionSeconds() const;
    [[nodiscard]] double outputLatencySeconds() const;
    [[nodiscard]] double getLengthInSeconds() const;
    [[nodiscard]] double getGain() const;
    [[nodiscard]] OutputLayout getOutputLayout() const;
    [[nodiscard]] MonitorMode getMonitorMode() const noexcept { return effectProcessingSource.monitorMode; }
    [[nodiscard]] OutputLayout getDeviceOutputLayout() const noexcept { return deviceLayoutFor (outputLayout, getMonitorMode()); }
    juce::String setMonitorMode (MonitorMode, const std::vector<AudioOutputRoute>& savedRoutes = {});
    [[nodiscard]] std::array<float, 2> getMonitorPeaks() const noexcept;
    [[nodiscard]] AudioVisualiser& getMonitorVisualiser() noexcept { return effectProcessingSource.monitorVisualiser; }
    [[nodiscard]] int getAvailableOutputChannelCount() const;
    [[nodiscard]] juce::String getCurrentAudioDeviceName() const;
    [[nodiscard]] double getCurrentAudioSampleRate() const;
    [[nodiscard]] int getCurrentAudioBufferSize() const;
    [[nodiscard]] std::array<float, maximumOutputChannels> getOutputPeakLevels() const;
    [[nodiscard]] OutputMeterReadings getOutputMeterReadings() const;
    void resetOutputMeter() noexcept;
    [[nodiscard]] AudioVisualiser& getVisualiser() noexcept { return visualiser; }
    [[nodiscard]] AudioVisualiser& getInputVisualiser() noexcept { return effectProcessingSource.sourceMonitor.visualiser(); }
    [[nodiscard]] SourceMonitorReadings getSourceMonitor() const noexcept;

private:
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
    friend struct AudioEngineLifecycleAccess;
#endif
    class EffectProcessingSource;
    class DeviceOutputSource final
    {
    public:
        explicit DeviceOutputSource (EffectProcessingSource& source) : logicalSource (source) {}
        void setRouting (const std::vector<int>&);
        void setActiveOutputs (const juce::BigInteger&);
        [[nodiscard]] int getLogicalChannelCount() const noexcept;
        void prepareToPlay (int, double);
        void releaseResources();
        void render (float* const* outputs, int channels, int samples);
        void renderingStoppedAfterJoin() noexcept;
        void renderingStarted() noexcept;

    private:
        EffectProcessingSource& logicalSource;
        juce::AudioBuffer<float> logicalBuffer;
        std::vector<int> routes { 0, 1 }; // Changed only with the device callback detached.
        std::array<int, maximumOutputChannels> packedDestinations {};
    };

    class RoutedSourcePlayer final : public juce::AudioIODeviceCallback,
                                     private juce::AsyncUpdater,
                                     private juce::Timer
    {
    public:
        RoutedSourcePlayer (DeviceOutputSource& source, std::atomic<uint64_t>& revision)
            : outputSource (source), deviceRevision (revision) {}
        void audioDeviceAboutToStart (juce::AudioIODevice*) override;
        void audioDeviceStopped() override;
        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                               const juce::AudioIODeviceCallbackContext&) override;
        // Control-thread gate handed off to the detached device before the first new callback.
        ScopedPlaybackEdit* occurrenceGate = nullptr;
        void beginConfiguration() noexcept { retainingResources = true; }
        void deviceDetached() noexcept { outputSource.renderingStoppedAfterJoin(); if (occurrenceGate) occurrenceGate->release(); }
        void endConfiguration() noexcept { retainingResources = false; }
        juce::String prepareOutput (double sampleRate, int blockSize, bool force = false);
        void isolateOutput() noexcept;
        void invalidatePreparedOutput() noexcept { prepared = false; isolateOutput(); }
        void resetDeviceState();
        [[nodiscard]] bool isOutputIsolated() const noexcept { return isolated; }
        [[nodiscard]] bool isRendering() const noexcept { return renderingEnabled.load(); }
        bool takePreparationFailure() noexcept { return preparationFailurePending.exchange (false); }
        int outputLatencySamples = 0;
    private:
        struct LifecycleChange
        {
            uint64_t revision = 0;
            bool started = false, release = false;
            double sampleRate = 0.0;
            int blockSize = 0;
            int outputLatency = 0;
            juce::BigInteger activeOutputs;
        };
        void submitLifecycle (LifecycleChange);
        void applyLifecycle (const LifecycleChange&);
        void handleAsyncUpdate() override;
        void timerCallback() override { handleAsyncUpdate(); }
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
        friend struct AudioEngineLifecycleAccess;
        void (*willSubmitLifecycle) (void*) = nullptr;
        void (*beforeLifecycleCommit) (void*) = nullptr;
        void* lifecycleProbeContext = nullptr;
#endif
        std::mutex lifecycleMutex;
        std::optional<LifecycleChange> pendingLifecycle;
        DeviceOutputSource& outputSource;
        std::atomic<uint64_t>& deviceRevision;
        std::atomic_bool renderingEnabled { false };
        std::atomic_bool preparationFailurePending { false };
        std::atomic_bool retainingResources { false }, isolated { false };
        bool prepared = false;
        double preparedSampleRate = 0.0;
        int preparedBlockSize = 0, preparedChannels = 0;
        [[nodiscard]] bool matchesPreparedOutput (double sampleRate, int blockSize) const noexcept;
    };

    class EffectProcessingSource final : public juce::AudioSource
    {
    public:
        ~EffectProcessingSource() override;
        EffectProcessingSource (GaplessAudioSource& playbackToUse,
                                LiveAudioInput& liveInputToUse, std::atomic<InputRoute>& inputRouteToUse,
                                std::atomic<uint64_t>& liveOutputRevisionToUse, std::atomic<uint64_t>& deviceRevisionToUse,
                                std::array<std::atomic<float>, maximumOutputChannels>& outputPeakLevelsToUse,
                                std::atomic<float>& outputGainToUse,
                                OutputMeter& outputMeterToUse, AudioVisualiser&);

        void prepareToPlay (int samplesPerBlockExpected, double sampleRate) override;
        void releaseResources() override;
        void getNextAudioBlock (const juce::AudioSourceChannelInfo& bufferToFill) override;
        void renderingStoppedAfterJoin() noexcept { transition.renderingStoppedAfterJoin(); }
        void renderingStarted() noexcept { transition.renderingStarted(); }
        juce::String takeReconfigurationError() { return effectGraph->takeReconfigurationError(); }

        bool addPlugin (int slotId,
                        std::unique_ptr<juce::AudioPluginInstance> plugin,
                        juce::String& errorMessage,
                        EffectScope scope);
        bool removePlugin (int slotId);
        bool clearPlugins();
        bool movePlugin (int fromIndex, int toIndex);
        bool setPluginOrder (const std::vector<int>& orderedSlotIds);
        bool setBypassed (int slotId, bool shouldBypass);
        void setDualMono (bool value) noexcept { dualMono.store (value, std::memory_order_relaxed); }
        void setAllBypassed (bool value) noexcept { allBypassed.store (value, std::memory_order_relaxed); }
        [[nodiscard]] bool areAllBypassed() const noexcept { return allBypassed.load (std::memory_order_relaxed); }
        bool clearTails (juce::String& errorMessage) { return effectGraph->clearTails (errorMessage); }
        bool setScope (int slotId, const EffectScope&, juce::String& errorMessage);
        bool setChannelLayout (const juce::AudioChannelSet& layout, juce::String& errorMessage);
        class GraphReplacement;
        std::unique_ptr<GraphReplacement> makeGraphReplacement (std::unique_ptr<EffectGraph>&,
            const juce::AudioChannelSet&, double previousRate, int previousBlock, juce::String& error);
        void retireGraph (std::unique_ptr<EffectGraph>);
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
        void (*beforeReplacementAllocation)() = nullptr;
        void (*hostOutputPreparation) (void*) = nullptr;
        void* hostOutputPreparationContext = nullptr;
        void (*afterDryReference) (void*) = nullptr;
        void* afterDryContext = nullptr;
        void (*beforeCalibration) (void*) = nullptr;
        void* beforeCalibrationContext = nullptr;
#endif
        friend class AudioEngine;
        friend class DeviceOutputSource;
        MonitorMode monitorMode = MonitorMode::speakers;
        std::unique_ptr<MonitorRenderer> monitorRenderer;
        juce::AudioBuffer<float> headphoneBuffer;
        AudioVisualiser monitorVisualiser;
        std::array<std::atomic<float>, 2> monitorPeaks {};
        std::atomic<bool> monitorFailed { false }, resetMonitor { false };
        bool monitorMuted = false;
        void installMonitor (MonitorMode, std::unique_ptr<MonitorRenderer>, double);
        ConsoleState consoleState = makeDefaultConsoleState();
        ConsoleGraph::Inserts stripInserts;
        OutputLayout consoleLayout = OutputLayout::stereo;
        int consoleBlock = 512;
        double consoleRate = 48000;
        std::atomic_bool monitorDim { false }, monitorMono { false };
        std::atomic_bool stripVuEnabled { false };
        std::atomic<ConsoleVuTap> vuTap { ConsoleVuTap::postFader };
        juce::SmoothedValue<float> dimGain, monoAmount, uncompensatedDry;
        juce::AudioBuffer<float> rawDry, monitorStereo;
        const juce::AudioChannelSet stereoMonitorLayout = juce::AudioChannelSet::stereo();
        std::unique_ptr<ConsoleGraph> consolePlan;
        std::atomic<ConsoleGraph*> publishedPlan { nullptr };
        std::atomic<int> renderReaders { 0 };
        std::vector<std::unique_ptr<ConsoleGraph>> retiredPlans;
        void publishPlan (std::unique_ptr<ConsoleGraph>);
        void clearConsoleMeters() noexcept { if (consolePlan) consolePlan->clearMeters(); }
        juce::Result rebuildConsole (bool transitionTopology = false);
        juce::Result serviceConsoleEdit();
        std::unique_ptr<ConsoleGraph> pendingPlan;
        uint64_t topologySerial = 0;
        std::set<EffectGraph*> restartingChains;
        bool restartSucceeded = true, restartClearHistory = false;
        EffectGraph* chainFor (const ConsoleChannelId&) const;
        std::shared_ptr<EffectGraph> ownStripGraph (std::unique_ptr<EffectGraph>);
        std::vector<std::vector<std::pair<ConsoleChannelId, EffectGraph*>>> captures;
        std::atomic<PluginReconfigurationMode> reconfigurationMode { PluginReconfigurationMode::fadeToSilence };
        LoudnessComparison comparison;
        OutputCalibrationProcessor calibration;
        [[nodiscard]] int getPluginCount() const;
        [[nodiscard]] juce::AudioPluginInstance* getPlugin (int slotId) const;
        bool beginStateCapture (int timeoutMilliseconds);
        [[nodiscard]] juce::AudioProcessorGraph::Node::Ptr getCapturedNode (int slotId) const;
        void endStateCapture() noexcept;
        void beginPlaybackEdit();
        void startPlayback() noexcept;
        void stopPlayback (bool waitForFade);
        void discardPendingFade() noexcept;
        bool isPlaying() const noexcept;
        void endPlaybackEdit();

    private:
#if defined(MOONWAKE_AUDIO_TEST_HOOKS)
        friend struct AudioEngineLifecycleAccess;
#endif
        enum PlaybackMode : uint64_t { stopped, playing, fading };
        static constexpr uint64_t modeMask = 3;
        std::atomic<uint64_t> transportCommand { stopped };
        bool renderPlayback (const juce::AudioSourceChannelInfo&);

        GaplessAudioSource& playback;
        LiveAudioInput& liveInput;
        std::atomic<InputRoute>& inputRoute;
        std::atomic<uint64_t>& liveOutputRevision;
        std::atomic<uint64_t>& deviceRevision;
        double lastTransportPositionSeconds = 0.0; // Audio thread only.
        bool consoleWasPlaying = false;
        std::atomic<double> livePositionSeconds { 0.0 };
        double renderSampleRate = 0.0;
        PluginReconfigurationTransition transition;
        const std::shared_ptr<EffectGraph::StateChanges> stateChanges = std::make_shared<EffectGraph::StateChanges>();
        EffectGraph::ReconfigurationCallbacks callbacksFor (EffectGraph*);
        void bindGraph (EffectGraph&);
        void collectRetiringGraphs();
        std::vector<std::unique_ptr<EffectGraph>> retiringGraphs;
        bool collectingRetiringGraphs = false;
        uint64_t lastTransitionSerial = 0;
        PluginReconfigurationMode latchedMode = PluginReconfigurationMode::fadeToSilence;
        bool preparingOutput = false;
        std::unique_ptr<EffectGraph> effectGraph = std::make_unique<EffectGraph> (stateChanges);

        struct StagedOutput
        {
            EffectGraph* graph = nullptr;
            uint64_t epoch = 0;
            double sampleRate = 0.0;
            int channels = 0, blockSize = 0, latency = 0;
        };
        std::optional<StagedOutput> stagedOutput;
        bool replacingGraph = false;
        juce::AudioChannelSet channelLayout = juce::AudioChannelSet::stereo();
        std::array<std::atomic<float>, maximumOutputChannels>& outputPeakLevels;
        std::atomic<float>& outputGain;
        OutputMeter& outputMeter;
        AudioVisualiser& visualiser;
        SourceMonitor sourceMonitor;
        juce::SmoothedValue<float> smoothedGain;
        std::atomic_bool allBypassed { false };
        std::atomic_bool dualMono { false };
        juce::SmoothedValue<float> dualMonoMix { 0.0f };
        juce::SmoothedValue<float> dryMatchGain { 1.0f }, wetMatchGain { 1.0f };
        juce::SmoothedValue<float> effectWetMix { 1.0f };
        juce::AudioBuffer<float> dryBuffer;
        std::atomic_bool playbackEditRequested { false };
        std::atomic<int> activeTransportCallbacks { 0 };
        unsigned playbackEditDepth = 0; // Control thread only.
    };

    std::unique_ptr<IAudioDeviceBackend> deviceBackend;
    DopOutput dopOutput;
    juce::String dopStopError;
    void stopDop();
    ExclusiveOutput exclusiveOutput;
    bool exclusiveOutputEnabled = false, exclusivePlayback = false;
    uint64_t exclusiveDeviceRevision = 0;
    juce::String exclusiveOutputError;
    void updateExclusiveOutput (bool playing);
    const bool systemPlaybackAvailable;
    SystemPlaybackTransport systemPlayback;
    SystemPlaybackDevice systemPlaybackDevice;
    std::optional<SystemPlaybackDevice> pendingSystemDevice;
    std::vector<AudioOutputRoute> pendingSystemRoutes;
    std::optional<juce::Result> systemDeviceChangeResult;
    juce::AudioDeviceManager::AudioDeviceSetup suspendedDeviceSetup;
    std::vector<AudioOutputRoute> systemDeviceRoutes;
    bool systemPlaybackEnabled = false;
    void suspendPcmOutput (bool callbackAttached = true);
    void clearSystemPlayback();
    juce::String restorePcmOutput();
    juce::String selectSystemPlaybackDevice (const juce::String&, bool followsDefault,
                                             const std::vector<AudioOutputRoute>&);
    juce::AudioFormatManager formatManager;
    juce::TimeSliceThread readAheadThread { "Audio file read-ahead" };
    SourceEffects sourceEffects;
    GaplessAudioSource playbackSource { formatManager, readAheadThread };
    std::array<std::atomic<float>, maximumOutputChannels> outputPeakLevels {};
    std::atomic<float> outputGain { 0.8f };
    OutputMeter outputMeter;
    AudioVisualiser visualiser;
    LiveAudioInput liveInput;
    std::atomic<InputRoute> inputRoute { InputRoute::library };
    juce::String liveInputOutputError, selectedLiveInputId;
    std::atomic<uint64_t> liveInputOutputRevision { 0 };
    std::atomic<uint64_t> deviceConfigurationRevision { 0 };
    uint64_t trackingStartRevision = 0;
    int trackingStartXRuns = -1;
    EffectProcessingSource effectProcessingSource;
    DeviceOutputSource deviceOutputSource;
    RoutedSourcePlayer sourcePlayer;

    OutputLayout outputLayout = OutputLayout::stereo;
    std::vector<OutputChannelMix> outputChannelMix = defaultOutputChannelMix();
    std::vector<OutputChannelCalibration> outputCalibration = defaultOutputCalibration();
    HeadphoneEqualizers headphoneEqualizers;
    juce::String headphoneDeviceId;
    void selectHeadphoneEqualizer (const AudioDeviceBackendState&);
    CalibrationTestSignal calibrationTestSignal;
    std::vector<int> outputRouting { 0, 1 };
    bool initialised = false;
    bool followSystemDefault = true;
    juce::String observedSystemDefaultOutput;
    juce::String applyOutputDevice (const juce::String&, const std::vector<AudioOutputRoute>&,
                                    juce::String* routingWarning, std::shared_ptr<PreparedAudioReader> replacement = {});
    void resetPlaybackMeasurements() noexcept;
    void updateOutputChannelMixTargets();
    void updateOutputCalibrationTargets();
    std::unique_ptr<EffectGraph> prepareEffectGraph (std::vector<PreparedEffect>,
        const juce::AudioChannelSet&, double sampleRate, int bufferSize, juce::String& error);
    // These configuration steps require the device callback to be detached.
    juce::String applyOutputRouting (const std::vector<int>&, const juce::BigInteger&);
    juce::String restoreOutputRouting (const std::vector<AudioOutputRoute>&);
};
