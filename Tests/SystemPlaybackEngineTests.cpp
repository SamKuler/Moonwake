#include "audio/AudioEngine.h"
#include "fixtures/LibraryAudioBackend.h"

namespace
{
struct OutputProbe
{
    bool pcmOpen = false, pcmAttached = false, nativeOpen = false, overlap = false;
    juce::String pcmError, nativeDeviceError;
    SystemPlaybackDevice nativeDevice, requestedDevice;
    bool deferDevice = false, devicePending = false;
    std::optional<juce::Result> deviceResult;
    SystemPlaybackStatus nativeStatus;
    bool nativePlaying = false;
    double nativeGain = 0.0;
};

class TestPcmDevice final : public IAudioDeviceBackend
{
public:
    explicit TestPcmDevice (OutputProbe& p) : probe (p) { memory.addOutput ("Alternate", 96000); }

    juce::String initialiseWithDefaultDevices (int, int) override { probe.pcmOpen = true; return {}; }
    void setWideDeviceAvailable (bool available)
    {
        wideAvailable = available;
        memory.changeSystemDefault (available ? "Offline 16ch" : "Alternate");
    }
    juce::StringArray getOutputDeviceNames() const override
    {
        return wideAvailable ? memory.getOutputDeviceNames() : juce::StringArray { "Alternate" };
    }
    juce::String getOutputDeviceIdentifier (const juce::String& name) const override { return name + "-uid"; }
    bool supportsSystemDefaultOutput() const override { return true; }
    juce::String getSystemDefaultOutputDevice() const override { return memory.getSystemDefaultOutputDevice(); }
    AudioDeviceBackendState getCurrentDeviceState() const override
    {
        if (! probe.pcmOpen) return {};
        auto state = memory.getCurrentDeviceState();
        state.identifier = getOutputDeviceIdentifier (state.name);
        if (! wideAvailable) state.availableOutputChannels = 2;
        return state;
    }
    juce::AudioDeviceManager::AudioDeviceSetup getAudioDeviceSetup() const override { return memory.getAudioDeviceSetup(); }
    juce::String setAudioDeviceSetup (const juce::AudioDeviceManager::AudioDeviceSetup& setup, bool chosen) override
    {
        probe.overlap |= probe.nativeOpen;
        if (probe.pcmError.isNotEmpty()) return probe.pcmError;
        if (! wideAvailable && (setup.outputDeviceName != "Alternate" || setup.outputChannels.getHighestBit() >= 2))
            return "The requested output ports are unavailable.";
        probe.pcmOpen = true;
        return memory.setAudioDeviceSetup (setup, chosen);
    }
    void addAudioCallback (juce::AudioIODeviceCallback* cb) override
    {
        probe.overlap |= probe.nativeOpen;
        memory.addAudioCallback (cb);
        probe.pcmAttached = true;
    }
    void removeAudioCallback (juce::AudioIODeviceCallback* cb) override
    {
        memory.removeAudioCallback (cb);
        probe.pcmAttached = false;
    }
    void closeAudioDevice() override
    {
        probe.overlap |= probe.pcmAttached;
        probe.pcmOpen = false;
    }
    void render()
    {
        if (probe.pcmOpen && probe.pcmAttached)
        {
            juce::AudioBuffer<float> output (2, 128);
            memory.render (output);
        }
    }

private:
    OutputProbe& probe;
    LibraryAudioBackend memory;
    bool wideAvailable = true;
};

class TestSystemPlayer final : public SystemPlaybackBackend
{
public:
    explicit TestSystemPlayer (OutputProbe& p) : probe (p) {}
    juce::Result open (const SystemPlaybackMedia&, const SystemPlaybackDevice& output, double position) override
    {
        probe.overlap |= probe.pcmOpen || probe.pcmAttached;
        probe.nativeOpen = true;
        probe.nativeDevice = output;
        probe.nativeStatus = { true, false, false, position, 100.0, {} };
        return juce::Result::ok();
    }
    void close() override { probe.nativeOpen = false; }
    void setPlaying (bool playing) override { probe.nativePlaying = playing; }
    bool seek (double position) override { probe.nativeStatus.positionSeconds = position; return true; }
    void setGain (double gain) override { probe.nativeGain = gain; }
    juce::Result setDevice (const SystemPlaybackDevice& output) override
    {
        if (probe.nativeDeviceError.isNotEmpty()) return juce::Result::fail (probe.nativeDeviceError);
        if (probe.deferDevice) { probe.requestedDevice = output; probe.devicePending = true; }
        else probe.nativeDevice = output;
        return juce::Result::ok();
    }
    bool isDeviceChangePending() const override { return probe.devicePending; }
    std::optional<juce::Result> pollDeviceChange() override
    {
        if (! probe.deviceResult) return {};
        auto result = std::exchange (probe.deviceResult, {});
        if (result->wasOk()) probe.nativeDevice = probe.requestedDevice;
        probe.devicePending = false;
        return result;
    }
    SystemPlaybackStatus poll() override { return probe.nativeStatus; }

private:
    OutputProbe& probe;
};

class CountingEffect final : public juce::AudioPluginInstance
{
public:
    CountingEffect() : AudioPluginInstance (BusesProperties()
        .withInput ("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)) {}
    int blocks = 0, processedChannels = 0;
    const juce::String getName() const override { return "Counting effect"; }
    void fillInPluginDescription (juce::PluginDescription& desc) const override { desc.name = getName(); }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& buses) const override
    {
        return buses.getMainInputChannelSet() == buses.getMainOutputChannelSet();
    }
    void processBlock (juce::AudioBuffer<float>& audio, juce::MidiBuffer&) override
    {
        ++blocks;
        processedChannels = audio.getNumChannels();
    }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
};

class SystemPlaybackEngineTests final : public juce::UnitTest
{
public:
    SystemPlaybackEngineTests() : UnitTest ("SystemPlaybackEngine", "audio") {}

    void runTest() override
    {
        OutputProbe probe;
        auto pcm = std::make_unique<TestPcmDevice> (probe);
        auto* device = pcm.get();
        AudioEngine engine (std::move (pcm), [&] { return std::make_unique<TestSystemPlayer> (probe); });
        const auto file = juce::File::getCurrentWorkingDirectory().getChildFile ("source.m4a");
        AudioPlaybackItem item { file, 17 };

        beginTest ("System output releases the PCM device and retains the effect instance");
        expect (engine.initialise().isEmpty());
        auto effect = std::make_unique<CountingEffect>();
        auto* counter = effect.get();
        juce::String pluginError;
        const bool installed = engine.addEffectPlugin (31, std::move (effect), pluginError);
        expect (installed, pluginError);
        if (! installed) return;
        device->render();
        const auto processed = counter->blocks;
        expectGreaterThan (processed, 0);
        expect (engine.setSystemPlaybackEnabled (true).isEmpty());
        expect (engine.isSystemPlaybackEnabled() && engine.isSystemPlaybackActive());
        expect (! probe.pcmOpen && ! probe.pcmAttached);
        expect (! engine.areAllEffectsBypassed());
        const bool captured = engine.beginEffectStateCapture (0);
        expect (captured);
        if (captured)
        {
            auto node = engine.getCapturedEffectNode (31);
            expect (node != nullptr && node->getProcessor() != nullptr);
            engine.endEffectStateCapture();
        }
        expect (engine.getEffectPlugin (31) == counter);
        expect (engine.setSampleRate (96000).isNotEmpty());
        expect (engine.setBufferSize (256).isNotEmpty());
        expect (engine.setOutputRouting ({ 1, 0 }).isNotEmpty());

        beginTest ("Native playback follows transport commands and reports the chosen output");
        expect (engine.loadPlaybackPlan ({ { item }, -1 }, 4.0));
        expect (probe.nativeOpen && probe.nativeDevice.followsSystemDefault);
        expectWithinAbsoluteError (probe.nativeStatus.positionSeconds, 4.0, 1e-6);
        engine.setGain (0.37);
        engine.play();
        expect (engine.isPlaying() && probe.nativePlaying);
        engine.pause();
        expect (! engine.isPlaying() && ! probe.nativePlaying);
        expect (engine.seekToSeconds (15.0));
        engine.pollPlayback();
        expectWithinAbsoluteError (engine.getCurrentPositionSeconds(), 15.0, 1e-6);
        expectWithinAbsoluteError (engine.getLengthInSeconds(), 100.0, 1e-6);
        expectWithinAbsoluteError (probe.nativeGain, 0.37, 1e-6);
        expect (engine.selectOutputDevice ("Alternate").isEmpty());
        const auto settings = engine.getDeviceSettings();
        expect (settings.currentDevice == "Alternate" && settings.devices.contains ("Alternate"));
        expect (settings.currentDeviceIdentifier == "Alternate-uid" && ! settings.followsSystemDefault);
        expect (probe.nativeDevice.identifier == "Alternate-uid" && ! probe.nativeDevice.followsSystemDefault);
        expect (settings.activeOutputChannels.empty() && engine.getAvailableOutputChannelCount() == 0);
        engine.play();
        const auto current = engine.getPlaybackProgress();
        probe.nativeDeviceError = "Endpoint selection rejected";
        expect (engine.selectSystemDefaultOutput() == probe.nativeDeviceError);
        engine.pollPlayback();
        expect (engine.isPlaying() && probe.nativePlaying && ! engine.hasReadError());
        expect (engine.getPlaybackProgress().generation == current.generation);
        expect (engine.getPlaybackProgress().token == current.token);
        expectWithinAbsoluteError (engine.getCurrentPositionSeconds(), 15.0, 1e-6);
        expect (! engine.followsSystemDefaultOutput() && engine.getCurrentAudioDeviceName() == "Alternate");
        expect (probe.nativeDevice.identifier == "Alternate-uid" && ! probe.nativeDevice.followsSystemDefault);
        probe.nativeDeviceError.clear();
        expect (engine.selectSystemDefaultOutput().isEmpty());
        expect (probe.nativeDevice.followsSystemDefault);
        expect (engine.selectOutputDevice ("Alternate", { { "Alternate-uid", OutputLayout::stereo, { 3, 2 } } }).isEmpty());
        device->render();
        expectEquals (counter->blocks, processed);
        expect (! engine.getOutputMeterReadings().available);
        expect (! probe.pcmOpen);

        beginTest ("Asynchronous output selection commits only after confirmation and rejection retains playback");
        expect (engine.selectSystemDefaultOutput().isEmpty());
        probe.deferDevice = true;
        const auto oldOutput = engine.getCurrentAudioDeviceName();
        expect (engine.selectOutputDevice ("Alternate").isEmpty());
        expect (engine.isSystemPlaybackDeviceChangePending());
        expectEquals (engine.getCurrentAudioDeviceName(), oldOutput);
        probe.deviceResult = juce::Result::fail ("Asynchronous endpoint unavailable");
        engine.pollPlayback();
        const auto rejected = engine.takeSystemPlaybackDeviceChangeResult();
        expect (rejected && rejected->failed());
        expectEquals (engine.getCurrentAudioDeviceName(), oldOutput);
        expect (! engine.hasReadError() && probe.nativeOpen);
        expect (engine.selectOutputDevice ("Alternate").isEmpty());
        probe.deviceResult = juce::Result::ok();
        engine.pollPlayback();
        const auto accepted = engine.takeSystemPlaybackDeviceChangeResult();
        expect (accepted && accepted->wasOk());
        expectEquals (engine.getCurrentAudioDeviceName(), juce::String ("Alternate"));
        probe.deferDevice = false;
        expect (engine.selectOutputDevice ("Alternate", { { "Alternate-uid", OutputLayout::stereo, { 3, 2 } } }).isEmpty());

        beginTest ("Leaving native playback retires pending endpoint selection immediately");
        probe.deferDevice = true;
        expect (engine.selectSystemDefaultOutput().isEmpty());
        expect (engine.isSystemPlaybackDeviceChangePending());
        expect (engine.setSystemPlaybackEnabled (false).isEmpty());
        expect (! engine.isSystemPlaybackDeviceChangePending());
        expect (! engine.takeSystemPlaybackDeviceChangeResult());
        probe.devicePending = false;
        probe.deferDevice = false;
        expect (engine.setSystemPlaybackEnabled (true).isEmpty());
        expect (engine.loadFile (file));
        engine.pollPlayback();
        expect (! engine.takeSystemPlaybackDeviceChangeResult());
        expect (engine.selectOutputDevice ("Alternate", { { "Alternate-uid", OutputLayout::stereo, { 3, 2 } } }).isEmpty());

        beginTest ("Native failures surface on the current item and the PCM output can be retried");
        probe.nativeStatus.error = "Unsupported source";
        engine.pollPlayback();
        expect (engine.hasReadError() && engine.getPlaybackReadError() == "Unsupported source");
        expect (engine.drainPreparationFailures().empty());
        expect (engine.loadFile (file));
        probe.pcmError = "Output is busy";
        expect (engine.setSystemPlaybackEnabled (false) == probe.pcmError);
        expect (engine.isSystemPlaybackActive() && ! probe.nativeOpen && ! probe.pcmOpen);
        probe.pcmError.clear();
        expect (engine.setSystemPlaybackEnabled (false).isEmpty());
        expect (! engine.isSystemPlaybackActive() && probe.pcmOpen && probe.pcmAttached);
        expect (engine.getCurrentAudioDeviceName() == "Alternate");
        expect (engine.getDeviceSettings().outputRouting == std::vector<int> { 3, 2 });
        expectWithinAbsoluteError (engine.getCurrentAudioSampleRate(), 96000.0, 1e-6);
        device->render();
        expectGreaterThan (counter->blocks, processed);
        expect (engine.getEffectPlugin (31) == counter);

        beginTest ("Live input owns the PCM route while the file playback preference is enabled");
        expect (engine.setSystemPlaybackEnabled (true).isEmpty());
        expect (engine.loadFile (file));
        engine.play();
        expect (engine.selectLiveInput ("fixture-input").isEmpty());
        expect (engine.isLiveInputSelected() && engine.isSystemPlaybackEnabled() && ! engine.isSystemPlaybackActive());
        expect (probe.pcmOpen && probe.pcmAttached && ! probe.nativeOpen);
        expect (! engine.supportsHeadTracking());
        expect (engine.setMonitorMode (MonitorMode::binaural).isEmpty());
        expect (engine.supportsHeadTracking());
        expect (engine.setSystemPlaybackEnabled (false).isEmpty());
        expect (engine.supportsHeadTracking());
        expect (engine.setSystemPlaybackEnabled (true).isEmpty());
        expect (engine.supportsHeadTracking());
        expect (probe.pcmOpen && probe.pcmAttached);
        expect (engine.selectLiveInput ({}).isEmpty());
        expect (engine.isSystemPlaybackActive() && ! probe.pcmOpen && ! probe.pcmAttached);
        expect (! engine.supportsHeadTracking());
        expect (engine.loadFile (file));
        engine.shutdown();
        expect (! probe.nativeOpen && ! probe.pcmOpen && ! probe.pcmAttached);
        expect (! probe.overlap);

        for (const bool savedStereoRoute : { false, true })
            recoverWideLayout (savedStereoRoute);
    }

private:
    void recoverWideLayout (bool savedStereoRoute)
    {
        beginTest (savedStereoRoute ? "Restore saved speaker assignments on the remaining physical ports"
                                    : "Recover a wide plugin layout when only the stereo device remains");
        OutputProbe probe;
        auto pcm = std::make_unique<TestPcmDevice> (probe);
        auto* device = pcm.get();
        AudioEngine engine (std::move (pcm), [&] { return std::make_unique<TestSystemPlayer> (probe); });
        const auto layout = OutputLayout::sevenOne;
        const std::vector<int> wideRoutes { 3, 2, 1, 0, 7, 5, -1, 6 };
        const std::vector<int> stereoRoutes { 1, -1, 0, -1, 7, 5, -1, 6 };
        std::vector<AudioOutputRoute> saved { { "Offline 16ch-uid", layout, wideRoutes } };
        if (savedStereoRoute) saved.push_back ({ "Alternate-uid", layout, stereoRoutes });

        expect (engine.initialise().isEmpty());
        expect (engine.setOutputLayout (layout).isEmpty());
        expect (engine.setOutputRouting (wideRoutes).isEmpty());
        auto effect = std::make_unique<CountingEffect>();
        auto* counter = effect.get();
        juce::String pluginError;
        const bool installed = engine.addEffectPlugin (21, std::move (effect), pluginError);
        expect (installed, pluginError);
        if (! installed) return;
        expect (engine.setSystemPlaybackEnabled (true).isEmpty());
        expect (engine.loadFile (juce::File::getCurrentWorkingDirectory().getChildFile ("programme.m4a")));
        engine.play();
        device->setWideDeviceAvailable (false);
        expect (engine.selectSystemDefaultOutput (saved).isEmpty());
        expect (engine.setSystemPlaybackEnabled (false).isEmpty());
        auto settings = engine.getDeviceSettings();
        expect (settings.currentDevice == "Alternate" && settings.devices.size() == 1);
        expectEquals (settings.availableOutputChannels, 2);
        expectEquals (static_cast<int> (settings.activeOutputChannels.size()), 2);
        const auto expected = savedStereoRoute ? std::vector<int> { 1, -1, 0, -1, -1, -1, -1, -1 }
                                              : std::vector<int> { 0, 1, -1, -1, -1, -1, -1, -1 };
        expect (settings.outputRouting == expected);
        expect (engine.getOutputLayout() == layout && engine.getEffectPlugin (21) == counter);
        device->render();
        expectEquals (counter->processedChannels, getChannelCount (layout));
        expect (probe.pcmOpen && probe.pcmAttached && ! probe.nativeOpen && ! probe.overlap);

        expect (engine.setSystemPlaybackEnabled (true).isEmpty());
        device->setWideDeviceAvailable (true);
        expect (engine.selectSystemDefaultOutput (saved).isEmpty());
        expect (engine.setSystemPlaybackEnabled (false).isEmpty());
        expect (engine.getDeviceSettings().outputRouting == wideRoutes);
        expect (probe.pcmOpen && probe.pcmAttached && ! probe.nativeOpen && ! probe.overlap);
    }
};

static SystemPlaybackEngineTests systemPlaybackEngineTests;
}
