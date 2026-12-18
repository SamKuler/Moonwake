#include "audio/AudioEngine.h"
#include "../dependency/NativeFixture.h"
#include <juce_events/juce_events.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <algorithm>
#include <cmath>
#include <vector>
#include <dlfcn.h>
#include <cstdlib>
#include <new>
#include <juce_audio_processors_headless/format_types/VST3_SDK/pluginterfaces/vst/ivsteditcontroller.h>

namespace allocationFault
{
thread_local int remaining = -1;
thread_local int failures = 0;
}

void* operator new (std::size_t size)
{
    if (allocationFault::remaining > 0 && --allocationFault::remaining == 0)
    {
        allocationFault::remaining = -1;
        ++allocationFault::failures;
        throw std::bad_alloc();
    }
    if (auto* memory = std::malloc (size == 0 ? 1 : size)) return memory;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t size) { return ::operator new (size); }
void operator delete (void* memory) noexcept { std::free (memory); }
void operator delete[] (void* memory) noexcept { std::free (memory); }
void operator delete (void* memory, std::size_t) noexcept { std::free (memory); }
void operator delete[] (void* memory, std::size_t) noexcept { std::free (memory); }

struct AudioEngineLifecycleAccess
{
    static void failFreshConstruction (AudioEngine& engine, bool enabled)
    {
        engine.effectProcessingSource.beforeReplacementAllocation = enabled ? +[] { allocationFault::remaining = 3; } : nullptr;
    }
    static EffectGraph::ReconfigurationCallbacks boundCallbacks (AudioEngine& engine)
    { return engine.effectProcessingSource.callbacksFor (engine.effectProcessingSource.effectGraph.get()); }

    static void hostPreparationHook (AudioEngine& engine, void (*callback)(void*), void* context)
    {
        engine.effectProcessingSource.hostOutputPreparation = callback;
        engine.effectProcessingSource.hostOutputPreparationContext = context;
    }
    static void lifecycleHooks (AudioEngine& engine, void (*willSubmit)(void*), void (*beforeCommit)(void*), void* context)
    {
        engine.sourcePlayer.willSubmitLifecycle = willSubmit;
        engine.sourcePlayer.beforeLifecycleCommit = beforeCommit;
        engine.sourcePlayer.lifecycleProbeContext = context;
    }
    static int graphLatency (const AudioEngine& engine)
    { return engine.effectProcessingSource.effectGraph->getLatencySamples(); }

    static void beforeCalibration (AudioEngine& engine, void (*callback)(void*), void* context)
    {
        engine.effectProcessingSource.beforeCalibration = callback;
        engine.effectProcessingSource.beforeCalibrationContext = context;
    }
    static uint64_t transitionSerial (const AudioEngine& engine)
    { return engine.effectProcessingSource.lastTransitionSerial; }
    static bool transitionFinished (const AudioEngine& engine, uint64_t serial)
    { return engine.effectProcessingSource.transition.isFinished (serial); }
    static size_t retiringGraphs (const AudioEngine& engine)
    { return engine.effectProcessingSource.retiringGraphs.size(); }
    static void afterDry (AudioEngine& engine, void (*callback)(void*), void* context)
    {
        engine.effectProcessingSource.afterDryReference = callback;
        engine.effectProcessingSource.afterDryContext = context;
    }
};

namespace
{
void require (bool value, const char* message)
{
    if (! value) throw std::runtime_error (message);
}
bool pumpUntil (const std::function<bool()>& condition, int milliseconds = 2000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (milliseconds);
    auto complete = condition();
    while (! complete && std::chrono::steady_clock::now() < deadline)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
        complete = condition();
    }
    return complete;
}
class MemoryBackend final : public IAudioDeviceBackend, private juce::AudioIODevice
{
public:
    MemoryBackend() : AudioIODevice ("Memory output", "Memory")
    {
        setup.outputDeviceName = getName(); setup.sampleRate = 48000; setup.bufferSize = 64;
        setup.useDefaultOutputChannels = false; setup.outputChannels.setRange (0, 2, true);
    }
    juce::String initialiseWithDefaultDevices (int, int channels) override
    { setup.outputChannels.clear(); setup.outputChannels.setRange (0, channels, true); return {}; }
    juce::StringArray getOutputDeviceNames() const override { return { getName() }; }
    AudioDeviceBackendState getCurrentDeviceState() const override
    { return { true, getName(), setup.sampleRate, { 48000, 96000 }, setup.bufferSize, { 64, 256 }, 16, {}, setup.outputChannels }; }
    juce::AudioDeviceManager::AudioDeviceSetup getAudioDeviceSetup() const override { return setup; }
    juce::String setAudioDeviceSetup (const juce::AudioDeviceManager::AudioDeviceSetup& next, bool) override
    {
        if (setupFailuresRemaining > 0) { --setupFailuresRemaining; return "Injected device rollback rejection"; }
        setup = next; ++setups; return {};
    }
    void addAudioCallback (juce::AudioIODeviceCallback* next) override
    {
        next->audioDeviceAboutToStart (this);
        const std::lock_guard lock (callbackMutex); callback = next; ++attaches;
    }
    void removeAudioCallback (juce::AudioIODeviceCallback* previous) override
    {
        { const std::lock_guard lock (callbackMutex); if (callback == previous) callback = nullptr; }
        previous->audioDeviceStopped(); ++detaches;
    }
    void render (juce::AudioBuffer<float>& output)
    {
        const std::lock_guard lock (callbackMutex);
        output.clear();
        if (callback) callback->audioDeviceIOCallbackWithContext (nullptr, 0,
            output.getArrayOfWritePointers(), output.getNumChannels(), output.getNumSamples(), {});
    }
    void externalRestart (double rate)
    {
        const std::lock_guard lock (callbackMutex);
        callback->audioDeviceStopped(); setup.sampleRate = rate; callback->audioDeviceAboutToStart (this);
    }
    void externalStop()
    {
        const std::lock_guard lock (callbackMutex);
        callback->audioDeviceStopped();
    }
    int setups = 0, attaches = 0, detaches = 0, setupFailuresRemaining = 0;
private:
    juce::StringArray getOutputChannelNames() override { juce::StringArray result; for (int i=0;i<16;++i) result.add(juce::String(i)); return result; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return { 48000, 96000 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 64, 256 }; }
    int getDefaultBufferSize() override { return 64; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start (juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return true; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return setup.bufferSize; }
    double getCurrentSampleRate() override { return setup.sampleRate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return setup.outputChannels; }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }
    std::recursive_mutex callbackMutex;
    juce::AudioIODeviceCallback* callback = nullptr;
    juce::AudioDeviceManager::AudioDeviceSetup setup;
};
class ProbePlugin : public juce::AudioPluginInstance
{
public:
    ProbePlugin() : AudioPluginInstance (BusesProperties()
        .withInput("Input",juce::AudioChannelSet::stereo(),true)
        .withOutput("Output",juce::AudioChannelSet::stereo(),true)) {}
    std::atomic<int> prepares {0}, offMessagePrepares {0}, processes {0};
    const juce::String getName() const override { return "Lifecycle probe"; }
    void fillInPluginDescription (juce::PluginDescription& p) const override { p.name = getName(); }
    void prepareToPlay (double, int) override
    { ++prepares; if (! juce::MessageManager::getInstance()->isThisTheMessageThread()) ++offMessagePrepares; }
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    { ++processes; for (int c=0;c<b.getNumChannels();++c) std::fill_n(b.getWritePointer(c),b.getNumSamples(),0.1f*(c+1)); }
    bool isBusesLayoutSupported (const BusesLayout& l) const override { return l.getMainInputChannelSet()==l.getMainOutputChannelSet(); }
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; } bool producesMidi() const override { return false; }
    bool hasEditor() const override { return false; } juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    int getNumPrograms() override { return 1; } int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {} const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int,const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {} void setStateInformation(const void*,int) override {}
};
class DelayPlugin final : public ProbePlugin
{
public:
    explicit DelayPlugin (int frames) : latency (frames) { setLatencySamples (frames); }
    void prepareToPlay (double rate, int block) override
    {
        ProbePlugin::prepareToPlay (rate, block);
        delay.setSize (getTotalNumOutputChannels(), std::max (1, latency));
        delay.clear(); position = 0;
    }
    void reset() override { delay.clear(); position = 0; }
    void changeLatency (int frames)
    {
        latency = frames; prepareToPlay (48000,64); setLatencySamples (frames);
    }
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        ++processes;
        if (latency == 0) return;
        for (int sample=0;sample<buffer.getNumSamples();++sample)
        {
            for (int channel=0;channel<buffer.getNumChannels();++channel)
            {
                const auto input=buffer.getSample(channel,sample);
                buffer.setSample(channel,sample,delay.getSample(channel,position));
                delay.setSample(channel,position,input);
            }
            if(++position==latency)position=0;
        }
    }
private:
    juce::AudioBuffer<float> delay;
    int latency, position=0;
};
class SineReader final : public PreparedAudioReader
{
public:
    explicit SineReader (juce::AudioChannelSet channels) : layout (std::move(channels)) {}
    static float at(int channel,juce::int64 frame)
    { return 0.02f*static_cast<float>(channel+1)*static_cast<float>(std::sin(juce::MathConstants<double>::twoPi*static_cast<double>(frame)/128.0)); }
    PreparedAudioFormat format() const override { return {layout,48000,48000*8,false,{},"Synthetic sine"}; }
    juce::String error() const override {return {};}
    PreparedRead read(juce::AudioBuffer<float>& buffer,juce::int64 frame,int count) override
    {
        for(int channel=0;channel<buffer.getNumChannels();++channel)
            for(int sample=0;sample<count;++sample)
                buffer.setSample(channel,sample,channel<layout.size()?at(channel,frame+sample):0.0f);
        return PreparedRead::ready;
    }
private:
    juce::AudioChannelSet layout;
};

struct NativeFixture
{
    void* library = nullptr;
    int (*request)(void*, int) = nullptr;
    void (*mode)(void*, int) = nullptr;
    int (*read)(void*, int) = nullptr;
    void (*release)(void*) = nullptr;
    int (*destroyed)() = nullptr;
    void (*setCallback)(void*, int, moonwakeFixture::Callback, void*) = nullptr;
    NativeFixture()
    {
        const auto path = juce::String (MOONWAKE_LIFECYCLE_FIXTURE) + "/Contents/MacOS/MoonwakeRestartFixture";
        library = dlopen (path.toRawUTF8(), RTLD_NOW);
        if (! library) throw std::runtime_error (dlerror());
        request = reinterpret_cast<decltype(request)> (dlsym (library, "fixtureRequest"));
        mode = reinterpret_cast<decltype(mode)> (dlsym (library, "fixtureMode"));
        read = reinterpret_cast<decltype(read)> (dlsym (library, "fixtureRead"));
        release = reinterpret_cast<decltype(release)> (dlsym (library, "fixtureRelease"));
        destroyed = reinterpret_cast<decltype(destroyed)> (dlsym (library, "fixtureDestroyed"));
        setCallback = reinterpret_cast<decltype(setCallback)> (dlsym (library, "fixtureSetCallback"));
        require (request && mode && read && release && destroyed && setCallback, "native fixture exports");
    }
    ~NativeFixture() { dlclose (library); }
    static void* component (juce::AudioPluginInstance& plugin)
    {
        const auto* client = plugin.getVST3Client();
        return client != nullptr ? client->getIComponentPtr() : nullptr;
    }
};
class ConstantReader final : public PreparedAudioReader
{
public:
    explicit ConstantReader (juce::AudioChannelSet channels, juce::int64 frames = 48000 * 8)
        : layout (std::move (channels)), length (frames) {}
    PreparedAudioFormat format() const override { return { layout, 48000, length, false, {}, "Synthetic PCM" }; }
    juce::String error() const override { return {}; }
    PreparedRead read (juce::AudioBuffer<float>& buffer, juce::int64, int count) override
    {
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            std::fill_n (buffer.getWritePointer (channel), count, channel < layout.size() ? 0.2f : 0.0f);
        return PreparedRead::ready;
    }
private:
    juce::AudioChannelSet layout;
    juce::int64 length;
};
struct AudioRun
{
    MemoryBackend& device;
    int channels;
    std::atomic_bool running { true };
    std::vector<float> samples;
    std::atomic<size_t> renderedFrames { 0 };
    std::vector<double> durations;
    float maximumChannelDifference = 0.0f;
    std::function<void()> afterBlock;
    std::thread worker;
    AudioRun (MemoryBackend& d, int count, std::function<void()> block = {})
        : device (d), channels (count), afterBlock (std::move (block))
    {
        samples.reserve (256000); durations.reserve (4000);
        worker = std::thread ([this]
        {
            juce::AudioBuffer<float> output (channels, 64);
            while (running.load() && durations.size() < 4000)
            {
                const auto started = juce::Time::getMillisecondCounterHiRes();
                device.render (output);
                durations.push_back (juce::Time::getMillisecondCounterHiRes() - started);
                for (int channel=1;channel<channels;++channel)
                    for (int sample=0;sample<64;++sample)
                        maximumChannelDifference=std::max(maximumChannelDifference,std::abs(output.getSample(channel,sample)-output.getSample(0,sample)));
                samples.insert (samples.end(), output.getReadPointer (0), output.getReadPointer (0) + 64);
                renderedFrames.store (samples.size(), std::memory_order_release);
                if (afterBlock) afterBlock();
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
            }
        });
    }
    void stop() { running = false; if (worker.joinable()) worker.join(); }
    ~AudioRun() { stop(); }
};
std::unique_ptr<juce::AudioPluginInstance> nativePlugin()
{
    const auto xml = juce::XmlDocument::parse (juce::File (MOONWAKE_LIFECYCLE_DESCRIPTIONS));
    require (xml != nullptr, "independent scanner descriptions");
    juce::KnownPluginList known; known.recreateFromXml (*xml);
    require (! known.getTypes().isEmpty(), "scanner discovered native fixture");
    juce::AudioPluginFormatManager manager;
    manager.addFormat (std::make_unique<juce::VST3PluginFormat>());
    juce::String error;
    auto plugin = manager.createPluginInstance (known.getTypes()[0], 48000, 64, error);
    require (plugin != nullptr, "native fixture instance");
    return plugin;
}
void loadConstant (AudioEngine& engine, OutputLayout layout)
{
    AudioPlaybackItem item { juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("moonwake-synthetic-unused"), 91 };
    item.openRemote = [channels = toAudioChannelSet (layout)] (juce::AudioChannelSet)
    { return std::make_shared<ConstantReader> (channels); };
    require (engine.loadPlaybackPlan ({ { item }, -1 }), "synthetic programme load");
    engine.setGain (1.0);
    engine.play();
}
void restartEnvelope (NativeFixture& native, OutputLayout layout, PluginReconfigurationMode mode)
{
    auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get();
    AudioEngine engine (std::move (backend));
    require (engine.initialise().isEmpty(), "restart initialise");
    require (engine.setOutputLayout (layout).isEmpty(), "real output layout");
    auto plugin = nativePlugin(); auto* instance = plugin.get(); auto* component = native.component (*instance);
    juce::String error; require (engine.addEffectPlugin (1, std::move (plugin), error), "add real native fixture");
    loadConstant (engine, layout);
    const auto channels = getChannelCount (layout);
    juce::AudioBuffer<float> warm (channels, 64);
    for (int block = 0; block < 40; ++block) { device->render (warm); juce::Thread::sleep (1); }
    require (std::abs (warm.getSample (0, 63) - 0.1f) < 0.00001f, "wet is half of source before restart");
    engine.setPluginReconfigurationMode (mode);
    const auto cycles = channels == 2 && mode == PluginReconfigurationMode::fadeToSilence ? 2 : 1;
    for (int cycle=0;cycle<cycles;++cycle)
    {
        const auto activeMode = cycle == 0 ? mode : PluginReconfigurationMode::temporaryDry;
        const auto initialPosition = engine.getCurrentPositionSeconds();
        const auto initialSetups = native.read (component, 0);
        std::atomic<int> heldBlocks { 0 }, heldProcesses { -1 };
        std::atomic_bool processDuringPrepare { false };
        native.mode (component, 11);
        AudioRun audio (*device, channels, [&]
        {
            if (native.read (component, 10) == 1)
            {
                const auto processes = native.read (component, 7);
                if (heldBlocks.fetch_add (1) == 0) heldProcesses = processes;
                else if (heldProcesses != processes) processDuringPrepare = true;
                if (heldBlocks >= 64) native.release (component);
            }
        });
        require (native.request (component, Steinberg::Vst::kIoChanged) == 0, "real restart accepted");
        // The active envelope keeps its latched mode while the stored preference changes.
        if (cycle == 0) engine.setPluginReconfigurationMode (activeMode == PluginReconfigurationMode::fadeToSilence
            ? PluginReconfigurationMode::temporaryDry : PluginReconfigurationMode::fadeToSilence);
        require (pumpUntil ([&] { return native.read (component, 0) > initialSetups && native.read (component, 10) == 2; }), "backend restart completes");
        juce::MessageManager::getInstance()->runDispatchLoopUntil (160);
        audio.stop();
        require (heldBlocks >= 64 && ! processDuringPrepare, "real callback continues while backend prepare is isolated");
        require (audio.samples.size() > 2048, "captured actual envelope");
        require (audio.maximumChannelDifference < 0.00001f, "every real output channel follows the envelope");
        float maximumStep = 0, minimum = 1, maximum = -1;
        for (size_t i = 0; i < audio.samples.size(); ++i)
        {
            minimum = std::min (minimum, audio.samples[i]); maximum = std::max (maximum, audio.samples[i]);
            if (i) maximumStep = std::max (maximumStep, std::abs (audio.samples[i] - audio.samples[i-1]));
        }
        require (maximumStep <= 0.1f / 960.0f + 0.000003f, "20ms envelope has no sample discontinuity");
        if (activeMode == PluginReconfigurationMode::fadeToSilence) require (minimum < 0.000001f && maximum < 0.10001f, "default mode reaches silence");
        else require (minimum > 0.09999f && maximum > 0.19999f, "dry mode reaches full unprocessed source");
        require (std::abs (audio.samples.back() - 0.1f) < 0.00001f, "effects restored after restart");
        require (engine.getCurrentPositionSeconds() > initialPosition && engine.isPlaying(), "source time advances through restart");
        std::sort (audio.durations.begin(), audio.durations.end());
        std::printf ("restart channels=%d mode=%s held_blocks=%d samples=%zu min=%g max=%g step=%g callback_max_ms=%g\n",
            channels, activeMode == PluginReconfigurationMode::fadeToSilence ? "silence" : "dry", heldBlocks.load(),
            audio.samples.size(), minimum, maximum, maximumStep, audio.durations.back());
    }
}

void removalDuringLeaving (NativeFixture& native)
{
    auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get();
    AudioEngine engine (std::move (backend)); require (engine.initialise().isEmpty(), "remove initialise");
    auto plugin = nativePlugin(); auto* component = native.component (*plugin);
    juce::String error; require (engine.addEffectPlugin (1, std::move (plugin), error), "remove add");
    loadConstant (engine, OutputLayout::stereo);
    juce::AudioBuffer<float> warm (2, 64);
    for (int block=0; block<40; ++block) { device->render(warm); juce::Thread::sleep(1); }
    const auto setups = native.read (component, 0);
    AudioRun audio (*device, 2);
    native.request (component, Steinberg::Vst::kIoChanged);
    require (engine.removeEffectPlugin (1), "remove joins leaving without message pump");
    require (native.read (component, 0) == setups, "removed pending plugin is never prepared");
    require (native.request (component, Steinberg::Vst::kIoChanged) != 0, "retained removed wrapper rejects ingress");
    juce::MessageManager::getInstance()->runDispatchLoopUntil (120);
    audio.stop();
    require (engine.getEffectPluginCount() == 0 && std::abs(audio.samples.back()-0.2f)<0.00001f, "remove finishes batch with remaining raw chain");
    std::puts ("remove: leaving -> synchronous lease -> ingress retired -> raw graph restored");
}
void synchronousEditsJoinLeaving (NativeFixture& native)
{
    for (int action = 0; action < 3; ++action)
    {
        auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
        require(engine.initialise().isEmpty(),"edit initialise");auto plugin=nativePlugin();auto* instance=plugin.get();auto* component=native.component(*plugin);juce::String error;
        require(engine.addEffectPlugin(1,std::move(plugin),error),"edit add");loadConstant(engine,OutputLayout::stereo);
        juce::AudioBuffer<float> warm(2,64);for(int n=0;n<40;++n){device->render(warm);juce::Thread::sleep(1);}
        AudioRun audio(*device,2);native.request(component,Steinberg::Vst::kIoChanged);
        if(action==0)require(engine.setEffectPluginOrder({1}),"ordering joins current leaving");
        if(action==1)
        {
            const auto changed=engine.setEffectScope(1,{juce::AudioChannelSet::left},error);
            if(!changed)std::fprintf(stderr,"scope error=%s rendered=%zu\n",error.toRawUTF8(),audio.renderedFrames.load());
            require(changed,"scope joins current leaving");
        }
        if(action==2)
        {
            require(engine.beginEffectStateCapture(),"forced capture joins current leaving");
            {const juce::ScopedLock lock(instance->getCallbackLock());juce::MemoryBlock state;instance->getStateInformation(state);}
            engine.endEffectStateCapture();
        }
        const auto renderedBeforePump=audio.renderedFrames.load();
        require(renderedBeforePump>=896,"synchronous edit waited for audio envelope without timer pump");
        juce::MessageManager::getInstance()->runDispatchLoopUntil(160);audio.stop();
        require(std::abs(audio.samples.back()-0.1f)<0.00001f,"edited chain recovers current wet output");
        std::printf("synchronous_edit=%d frames_before_message_pump=%zu\n",action,renderedBeforePump);
    }
}

void failureRecovery (NativeFixture& native)
{
    for (int recovery = 0; recovery < 3; ++recovery)
    {
        auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get();
        AudioEngine engine (std::move (backend)); require (engine.initialise().isEmpty(), "failure initialise");
        auto plugin = nativePlugin(); auto* component = native.component (*plugin); juce::String error;
        require (engine.addEffectPlugin (1, std::move (plugin), error), "failure add"); loadConstant (engine, OutputLayout::stereo);
        juce::AudioBuffer<float> warm (2, 64);
        for (int n = 0; n < 40; ++n) { device->render (warm); juce::Thread::sleep (1); }
        AudioRun audio (*device, 2); native.mode (component, 1); native.request (component, Steinberg::Vst::kIoChanged);
        juce::String failure;
        require (pumpUntil ([&] { failure = engine.takeOutputError(); return failure.isNotEmpty(); }), "mandatory failure reaches existing status consumer");
        require (failure.contains ("setupProcessing"), "native failing operation retained");
        require (engine.takeOutputError().isEmpty(), "failure consumed once");
        if (recovery == 0) require (engine.removeEffectPlugin (1), "failed effect remains removable");
        else if (recovery == 1) require (engine.clearEffectPlugins(), "failed chain remains clearable");
        else
        {
            std::vector<AudioEngine::PreparedEffect> replacement;
            replacement.push_back ({ 2, std::make_unique<ProbePlugin>(), {}, false });
            require (engine.replaceEffectPlugins (std::move (replacement)).isEmpty(), "failed chain accepts a new graph");
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil (140); audio.stop();
        require (std::abs (audio.samples.back() - (recovery == 2 ? 0.1f : 0.2f)) < 0.00001f && engine.isPlaying(),
                 "recovery clears batch failure and restores expected programme");
        require (engine.takeOutputError().isEmpty(), "recovery leaves no stale error");
        std::printf ("failure: setupProcessing -> one status -> %s -> recovered\n", recovery == 0 ? "remove" : recovery == 1 ? "clear" : "new chain");
    }
}
void captureRestart (NativeFixture& native, bool restart)
{
    auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
    require(engine.initialise().isEmpty(),"capture initialise");auto plugin=nativePlugin();auto* instance=plugin.get();auto* component=native.component(*instance);juce::String error;
    require(engine.addEffectPlugin(1,std::move(plugin),error),"capture add");loadConstant(engine,OutputLayout::stereo);
    juce::AudioBuffer<float> warm(2,64);for(int n=0;n<40;++n){device->render(warm);juce::Thread::sleep(1);}
    const auto setups=native.read(component,0);std::atomic<int> stateBlocks{0};
    AudioRun audio(*device,2,[&]{if(!restart&&native.read(component,10)==1&&++stateBlocks>=64)native.release(component);});
    const auto captureStart=audio.renderedFrames.load();
    require(engine.beginEffectStateCapture(),"capture acquires parent lease");
    {
        const juce::ScopedLock lock(instance->getCallbackLock());
        juce::MemoryBlock state;
        native.mode(component, restart ? moonwakeFixture::restartDuringState : moonwakeFixture::blockDuringState);
        instance->getStateInformation(state);
        if(restart)juce::Thread::sleep(80);
    }
    require(native.read(component,0)==setups,"nested restart is deferred while capture owns graph");
    engine.endEffectStateCapture();const auto captureEnd=audio.renderedFrames.load();
    if(restart)require(pumpUntil([&]{return native.read(component,0)>setups;}),"nested pending restart progresses after capture");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(160);audio.stop();
    float allStep=0,outsideStep=0;
    for(size_t i=1;i<audio.samples.size();++i)
    {
        const auto step=std::abs(audio.samples[i]-audio.samples[i-1]);allStep=std::max(allStep,step);
        // The baseline capture already switches to dry. Classify its two block boundaries separately.
        if(i>captureEnd+128||(i+64<captureStart))outsideStep=std::max(outsideStep,step);
    }
    require(outsideStep<=0.1f/960.0f+0.000003f,"restart adds no discontinuity outside existing capture boundaries");
    require(std::abs(audio.samples.back()-0.1f)<0.00001f,"capture resumes original wet programme");
    std::printf("capture restart=%d parent_frames=%zu max_step=%g outside_parent_step=%g state_blocks=%d\n",restart,captureEnd-captureStart,allStep,outsideStep,stateBlocks.load());
}

void routePendingRestart (NativeFixture& native, bool calibrating)
{
    auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
    require(engine.initialise().isEmpty(),"route initialise");auto plugin=nativePlugin();auto* component=native.component(*plugin);juce::String error;
    require(engine.addEffectPlugin(1,std::move(plugin),error),"route add");engine.selectLiveInput("fixture-input");
    if(calibrating)require(engine.setCalibrationTestSignal({CalibrationTestSignal::Kind::sine,juce::AudioChannelSet::left,-30.0f,1000.0}).isEmpty(),"offline calibration starts");
    const auto setups=native.read(component,0),processes=native.read(component,7);
    AudioRun audio(*device,2);native.request(component,Steinberg::Vst::kIoChanged);
    require(pumpUntil([&]{return native.read(component,0)>setups;}),"route-pending block acknowledges restart without programme render");
    require(native.read(component,7)==processes,"unapproved Live route never enters effect graph");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(40);
    engine.stopCalibrationTestSignal();engine.selectLiveInput({});
    require(pumpUntil([&]{return native.read(component,7)>processes;}),"route approval resumes real graph warmup");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(80);audio.stop();
    require(!engine.isPlaying(),"route recovery preserves paused intent");
    if(calibrating)require(*std::max_element(audio.samples.begin(),audio.samples.end())>0.01f,"plugin transition preserves calibration signal owner");
    else require(*std::max_element(audio.samples.begin(),audio.samples.end())<0.000001f,"pending route remains silent");
    std::printf("route_pending calibration=%d callbacks=%zu\n",calibrating,audio.durations.size());
}
void calibrationStopBoundary (NativeFixture& native)
{
    auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
    require(engine.initialise().isEmpty(),"calibration boundary initialise");auto plugin=nativePlugin();auto* component=native.component(*plugin);juce::String error;
    require(engine.addEffectPlugin(1,std::move(plugin),error),"calibration boundary add");engine.selectLiveInput("fixture-input");
    require(engine.setCalibrationTestSignal({CalibrationTestSignal::Kind::sine,juce::AudioChannelSet::left,-30.0f,1000.0}).isEmpty(),"calibration boundary starts signal");
    struct Boundary {std::atomic_bool arrived{false},resume{false};} boundary;
    AudioEngineLifecycleAccess::beforeCalibration(engine,[](void* raw)
    {
        auto& point=*static_cast<Boundary*>(raw);point.arrived=true;
        while(!point.resume.load())std::this_thread::yield();
    },&boundary);
    const auto setups=native.read(component,0),processes=native.read(component,7);
    native.request(component,Steinberg::Vst::kIoChanged);
    juce::AudioBuffer<float> output(2,64);std::thread audio([&]{device->render(output);});
    const auto arrived=pumpUntil([&]{return boundary.arrived.load();});
    engine.stopCalibrationTestSignal();boundary.resume=true;audio.join();
    AudioEngineLifecycleAccess::beforeCalibration(engine,nullptr,nullptr);
    require(arrived,"pending route passed its first return while calibration was active");
    require(output.getMagnitude(0,64)==0.0f,"calibration stop takes the second silent early return");
    require(pumpUntil([&]{return native.read(component,0)>setups;}),"second early return publishes quiescent acknowledgement");
    require(native.read(component,7)==processes,"pending Live route stays outside graph");
    std::puts("calibration stop: first guard passed -> signal stopped -> second return -> restart acknowledged");
}

void stoppedDeviceRestart (NativeFixture& native)
{
    auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
    require(engine.initialise().isEmpty(),"stop initialise");auto plugin=nativePlugin();auto* component=native.component(*plugin);juce::String error;
    require(engine.addEffectPlugin(1,std::move(plugin),error),"stop add");
    const auto setups=native.read(component,0);native.request(component,Steinberg::Vst::kIoChanged);
    engine.shutdown();
    require(pumpUntil([&]{return native.read(component,0)>setups;}),"reliable detach lets pending restart proceed without another callback");
    require(device->detaches==1&&!engine.isPlaying(),"stopped device is not reopened by restart");
    std::puts("device: pending restart -> reliable stop/join -> backend completion without reopen");
}


void inactiveProgrammeRestart (NativeFixture& native)
{
    for (const auto mode : { PluginReconfigurationMode::fadeToSilence, PluginReconfigurationMode::temporaryDry })
        for (const auto atEnd : { false, true })
        {
            auto backend = std::make_unique<MemoryBackend>();
            auto* device = backend.get();
            AudioEngine engine (std::move (backend));
            require (engine.initialise().isEmpty(), "inactive programme initialise");
            auto plugin = nativePlugin();
            auto* instance = plugin.get();
            auto* component = native.component (*instance);
            juce::String error;
            require (engine.addEffectPlugin (1, std::move (plugin), error), "inactive programme native plugin");
            AudioPlaybackItem item { juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile ("moonwake-short-synthetic-unused"), 93 };
            item.openRemote = [] (juce::AudioChannelSet)
            { return std::make_shared<ConstantReader> (juce::AudioChannelSet::stereo(), 4800); };
            require (engine.loadPlaybackPlan ({ { item }, -1 }), "short synthetic programme load");
            engine.setGain (1.0);
            engine.setPluginReconfigurationMode (mode);
            engine.play();
            AudioRun audio (*device, 2);
            if (atEnd)
                require (pumpUntil ([&] { return engine.hasStreamFinished() && ! engine.isPlaying(); }),
                         "short programme naturally reaches EOF");
            else
            {
                require (pumpUntil ([&] { return engine.getCurrentPositionSeconds() >= 0.02; }),
                         "programme advances before pause");
                engine.pause();
                require (! engine.isPlaying() && ! engine.hasStreamFinished(), "programme pauses before EOF");
            }
            const auto settled = audio.renderedFrames.load();
            require (pumpUntil ([&] { return audio.renderedFrames.load() >= settled + 128; }),
                     "inactive programme produces settled silent callbacks");
            const auto before = engine.getPlaybackProgress();
            const auto previousSerial = AudioEngineLifecycleAccess::transitionSerial (engine);
            const auto setups = native.read (component, 0);
            const auto deviceSetups = device->setups, attaches = device->attaches;
            const auto silentStart = audio.renderedFrames.load();
            require (before.positionSeconds > 0 && before.finished == atEnd && ! engine.isPlaying(),
                     "inactive restart starts at a stable nonzero programme position");
            require (native.request (component, Steinberg::Vst::kIoChanged) == 0,
                     "inactive programme sends a real native restart");
            require (pumpUntil ([&]
            {
                const auto serial = AudioEngineLifecycleAccess::transitionSerial (engine);
                return serial > previousSerial && native.read (component, 0) > setups
                    && ! juce::VST3PluginFormatHeadless::hasPendingRestart (*instance)
                    && AudioEngineLifecycleAccess::transitionFinished (engine, serial);
            }), "inactive native backend finishes and audio closes its transition acknowledgement");
            const auto completedSerial = AudioEngineLifecycleAccess::transitionSerial (engine);
            const auto processes = native.read (component, 7);
            require (pumpUntil ([&] { return native.read (component, 7) >= processes + 16; }),
                     "graph continues processing after the inactive restart completes");
            audio.stop();
            const auto after = engine.getPlaybackProgress();
            require (! engine.isPlaying() && after.finished == before.finished
                && after.generation == before.generation && after.sequence == before.sequence
                && after.token == before.token && after.positionSeconds == before.positionSeconds
                && after.lengthSeconds == before.lengthSeconds,
                "inactive restart preserves transport, source identity and exact cursor without replay or seek");
            require (AudioEngineLifecycleAccess::transitionFinished (engine, completedSerial)
                && device->setups == deviceSetups && device->attaches == attaches
                && engine.takeOutputError().isEmpty(), "inactive restart stays complete without reopening output");
            float maximum = 0.0f;
            for (size_t sample = silentStart; sample < audio.samples.size(); ++sample)
                maximum = std::max (maximum, std::abs (audio.samples[sample]));
            require (maximum == 0.0f && audio.maximumChannelDifference == 0.0f,
                     "paused and EOF programme remain silent in both channels throughout restart");
            std::printf ("inactive restart state=%s mode=%s serial=%llu position=%.9f->%.9f frames=%zu backend_prepares=%d ack_finished=1\n",
                atEnd ? "EOF" : "paused", mode == PluginReconfigurationMode::fadeToSilence ? "silence" : "dry",
                static_cast<unsigned long long> (completedSerial), before.positionSeconds, after.positionSeconds,
                audio.samples.size() - silentStart, native.read (component, 0) - setups);
        }
}




void freshReplacementAllocationFailure()
{
    for (const auto listening : { false, true })
    {
        auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get(); AudioEngine engine (std::move (backend));
        require (engine.initialise().isEmpty(), "fresh allocation initialise");
        auto original = std::make_unique<ProbePlugin>(); auto* originalPointer = original.get(); juce::String error;
        require (engine.addEffectPlugin (1, std::move (original), error), "fresh allocation original graph");
        juce::AudioBuffer<float> baseline (2, 64); device->render (baseline);
        const auto baselineProcesses = originalPointer->processes.load();
        const auto baselineSample = baseline.getSample (0, 63);
        require (baselineProcesses > 0 && baselineSample > 0.01f, "original graph renders an audible baseline before allocation fault");
        const auto setups = device->setups, attaches = device->attaches, detaches = device->detaches;
        const auto failures = allocationFault::failures;
        std::vector<AudioEngine::PreparedEffect> candidate;
        candidate.push_back ({ 2, std::make_unique<ProbePlugin>(), {}, false });
        ListeningOutputConfiguration configuration;
        configuration.sampleRate = 96000; configuration.bufferSize = 64;
        configuration.routing = { 0, 1 }; configuration.deviceName = "Memory output";
        AudioEngineLifecycleAccess::failFreshConstruction (engine, true);
        const auto result = listening ? engine.applyListeningConfiguration (configuration, std::move (candidate))
                                      : engine.replaceEffectPlugins (std::move (candidate));
        AudioEngineLifecycleAccess::failFreshConstruction (engine, false);
        require (allocationFault::failures == failures + 1 && result.contains ("allocate"),
                 "actual fresh Impl allocation failure returns through the Engine error contract");
        require (device->setups == setups && device->attaches == attaches && device->detaches == detaches
            && engine.getCurrentAudioSampleRate() == 48000 && engine.getEffectPlugin (1) == originalPointer,
            "fresh construction fails before device mutation or graph ownership change");
        require (! PluginControlScope::isActive(), "failed constructor leaves no control scope");
        juce::AudioBuffer<float> output (2, 64); device->render (output);
        std::fprintf (stderr, "allocation fixture baseline_sample=%g baseline_processes=%d after_sample=%g after_processes=%d gain=%g\n",
            baselineSample, baselineProcesses, output.getSample (0, 63), originalPointer->processes.load(), engine.getGain());
        require (originalPointer->processes.load() == baselineProcesses + 1
            && std::abs (output.getSample (0, 63) - baselineSample) < 0.000001f,
            "same original graph processes the next block with unchanged audible output after allocation failure");
        std::printf ("fresh Impl allocation failure listening=%d caught=1 device_untouched=1 old_graph_preserved=1\n", listening);
    }
}

void replacementBudgetRollback()
{
    for (const auto listening : { false, true })
    {
        auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get(); AudioEngine engine (std::move (backend));
        require (engine.initialise().isEmpty(), "budget initialise");
        auto plugin = nativePlugin(); auto* original = plugin.get(); juce::String error;
        require (engine.addEffectPlugin (1, std::move (plugin), error), "budget original native plugin");
        loadConstant (engine, OutputLayout::stereo); juce::AudioBuffer<float> output (2, 64);
        for (int n = 0; n < 40; ++n) { device->render (output); juce::Thread::sleep (1); }
        const auto before = engine.getPlaybackProgress(); const auto beforeRate = device->getCurrentDeviceState().sampleRate;
        auto huge = std::make_unique<ProbePlugin>(); huge->setLatencySamples (20000000);
        std::vector<AudioEngine::PreparedEffect> candidate;
        candidate.push_back ({ 2, std::move (huge), {}, false });
        ListeningOutputConfiguration configuration;
        configuration.sampleRate = 96000; configuration.bufferSize = 64;
        configuration.routing = { 0, 1 }; configuration.deviceName = "Memory output";
        const auto result = listening ? engine.applyListeningConfiguration (configuration, std::move (candidate))
                                      : engine.replaceEffectPlugins (std::move (candidate));
        require (result.contains ("128 MiB"), "expected history budget error returns through Engine result");
        const auto after = engine.getPlaybackProgress();
        require (device->getCurrentDeviceState().sampleRate == beforeRate && engine.getCurrentAudioSampleRate() == beforeRate,
                 "failed history candidate rolls back requested device sample rate");
        require (engine.getEffectPlugin (1) == original && engine.getEffectPluginCount() == 1,
                 "failed history candidate preserves original graph owner");
        require (engine.isPlaying() && before.generation == after.generation && before.sequence == after.sequence
            && before.token == after.token && before.positionSeconds == after.positionSeconds,
            "failed history candidate preserves source identity, cursor and playing intent");
        device->render (output);
        require (std::abs (output.getSample (0, 63) - 0.1f) < 0.00001f, "original wet programme remains available after budget rollback");
        std::printf ("history budget listening=%d requested=20000000 device=%g old_graph_preserved=1\n", listening, beforeRate);
    }
}


void lateReplacementRollback()
{
    for (const auto rejectRollback : { false, true })
    {
        auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get(); AudioEngine engine (std::move (backend));
        require (engine.initialise().isEmpty(), "late rollback initialise"); juce::String error;
        auto original = std::make_unique<DelayPlugin> (64); auto* originalPointer = original.get();
        require (engine.addEffectPlugin (1, std::move (original), error), "late rollback original delay");
        AudioPlaybackItem item { juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("moonwake-rollback-sine-unused"), 95 };
        item.openRemote = [] (juce::AudioChannelSet) { return std::make_shared<SineReader> (juce::AudioChannelSet::stereo()); };
        require (engine.loadPlaybackPlan ({ { item }, -1 }), "late rollback sine load");
        engine.setLoudnessComparisonEnabled (true);
        engine.setGain (1.0); engine.setAllEffectsBypassed (true); engine.play();
        juce::AudioBuffer<float> output (2, 64); int rendered = 0;
        for (int n = 0; n < 40; ++n)
        {
            juce::Thread::sleep (2); device->render (output); rendered += 64;
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        }
        struct Failure { AudioEngine& engine; MemoryBackend& device; bool rejectRollback, reached = false; } failure { engine, *device, rejectRollback };
        AudioEngineLifecycleAccess::hostPreparationHook (engine, [] (void* raw)
        {
            auto& f = *static_cast<Failure*> (raw);
            if (f.reached || f.engine.getEffectPlugin (2) == nullptr) return;
            f.reached = true;
            if (f.rejectRollback) f.device.setupFailuresRemaining = 1;
            throw std::runtime_error ("Injected host output preparation failure");
        }, &failure);
        const auto before = engine.getPlaybackProgress();
        std::vector<AudioEngine::PreparedEffect> candidate;
        candidate.push_back ({ 2, std::make_unique<DelayPlugin> (191), {}, false });
        ListeningOutputConfiguration configuration;
        configuration.sampleRate = 96000; configuration.bufferSize = 64;
        configuration.routing = { 1, 0 }; configuration.deviceName = "Memory output";
        const auto result = engine.applyListeningConfiguration (configuration, std::move (candidate));
        AudioEngineLifecycleAccess::hostPreparationHook (engine, nullptr, nullptr);
        require (failure.reached && result.isNotEmpty(), "host output fails after candidate graph and PCM are temporarily active");
        const auto after = engine.getPlaybackProgress();
        require (engine.getEffectPlugin (1) == originalPointer && engine.getEffectPluginCount() == 1,
                 "late output failure restores exact original graph owner");
        require (before.generation == after.generation && before.sequence == after.sequence && before.token == after.token
            && before.positionSeconds == after.positionSeconds && engine.isPlaying(), "late rollback preserves exact programme cursor and intent");
        device->render (output);
        if (rejectRollback)
        {
            require (result.contains ("Injected device rollback rejection") && output.getMagnitude (0, 64) == 0.0f,
                     "failed device rollback reports its cause and isolates output");
            require (engine.getCurrentPositionSeconds() == before.positionSeconds, "isolated rollback consumes no source frames");
        }
        else
        {
            require (engine.getCurrentAudioSampleRate() == 48000 && engine.getDeviceSettings().outputRouting == std::vector<int> ({ 0, 1 }),
                     "late rollback restores original device format and routing");
            float maximum = 0;
            for (int channel = 0; channel < 2; ++channel)
                for (int sample = 0; sample < 64; ++sample)
                    maximum = std::max (maximum, std::abs (output.getSample (channel, sample) - SineReader::at (channel, rendered + sample - 64)));
            require (maximum < 0.00001f, "late rollback preserves next dry-history samples without clearing the old PCM");
        }
        std::printf ("late replacement rollback device_rejected=%d old_graph_preserved=1 cursor_preserved=1\n", rejectRollback);
    }
}

void replacementHistoryGrowth()
{
    auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get(); AudioEngine engine (std::move (backend));
    require (engine.initialise().isEmpty(), "history replacement initialise"); juce::String error;
    AudioPlaybackItem item { juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("moonwake-history-sine-unused"), 94 };
    item.openRemote = [] (juce::AudioChannelSet) { return std::make_shared<SineReader> (juce::AudioChannelSet::stereo()); };
    require (engine.loadPlaybackPlan ({ { item }, -1 }), "history replacement sine load");
    engine.setLoudnessComparisonEnabled (true);
    engine.setGain (1.0); engine.setAllEffectsBypassed (true); engine.play();
    juce::AudioBuffer<float> output (2, 64); int rendered = 0;
    const auto render = [&] { juce::Thread::sleep (2); device->render (output); rendered += 64; };
    for (int n = 0; n < 40; ++n) render();
    require (engine.addEffectPlugin (1, std::make_unique<DelayPlugin> (64), error), "queued history occupies second storage slot");
    std::vector<AudioEngine::PreparedEffect> candidate;
    candidate.push_back ({ 2, std::make_unique<DelayPlugin> (191), {}, false });
    require (engine.replaceEffectPlugins (std::move (candidate)).isEmpty(), "larger history candidate commits while old slot delivery awaits audio");
    for (int n = 0; n < 70; ++n) { render(); juce::MessageManager::getInstance()->runDispatchLoopUntil (1); }
    float maximum = 0;
    for (int channel = 0; channel < 2; ++channel)
        for (int sample = 0; sample < 64; ++sample)
            maximum = std::max (maximum, std::abs (output.getSample (channel, sample)
                - SineReader::at (channel, rendered - 64 + sample - 191)));
    require (maximum < 0.00001f, "replacement dry reference adopts its full 191-frame history");
    std::printf ("history replacement: pending64 -> new191 reference_error=%g\n", maximum);
}

void captureReplacementLease (NativeFixture& native)
{
    auto backend = std::make_unique<MemoryBackend>();
    auto* device = backend.get();
    AudioEngine engine (std::move (backend));
    require (engine.initialise().isEmpty(), "capture replacement initialise");
    auto plugin = nativePlugin(); auto* instance = plugin.get(); auto* component = native.component (*instance);
    juce::String error;
    require (engine.addEffectPlugin (1, std::move (plugin), error), "capture replacement native plugin");
    loadConstant (engine, OutputLayout::stereo);
    juce::AudioBuffer<float> output (2, 64);
    for (int n = 0; n < 40; ++n) { device->render (output); juce::Thread::sleep (1); }
    struct Context { AudioEngine& engine; bool replaced = false, nested = false; } context { engine };
    native.setCallback (component, moonwakeFixture::stateOperation, [] (void* raw)
    {
        auto& value = *static_cast<Context*> (raw);
        value.replaced = value.engine.replaceEffectPlugins ({}).isEmpty();
        value.nested = value.engine.beginEffectStateCapture();
        if (value.nested) value.engine.endEffectStateCapture();
    }, &context);
    const auto destroyed = native.destroyed();
    require (engine.beginEffectStateCapture() && engine.beginEffectStateCapture(), "two original graph leases");
    {
        const juce::ScopedLock lock (instance->getCallbackLock());
        juce::MemoryBlock state;
        instance->getStateInformation (state);
    }
    require (context.replaced && context.nested && AudioEngineLifecycleAccess::retiringGraphs (engine) == 1,
             "native state reentry replaces graph while original leases retain it");
    engine.endEffectStateCapture();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    require (PluginControlScope::isActive() && AudioEngineLifecycleAccess::retiringGraphs (engine) == 1,
             "inner original lease releases only its own nesting depth");
    engine.endEffectStateCapture();
    require (! PluginControlScope::isActive(), "outer original lease closes application control scope");
    require (pumpUntil ([&] { return AudioEngineLifecycleAccess::retiringGraphs (engine) == 0; }),
             "original capture graph retires after its matching end");
    require (native.destroyed() == destroyed + 1, "captured native is destroyed exactly once");
    require (engine.beginEffectStateCapture (100), "current graph remains capturable");
    engine.endEffectStateCapture();
    device->render (output);
    require (std::abs (output.getSample (0, 63) - 0.2f) < 0.00001f, "replacement graph remains audible");
    std::puts ("capture replacement: original depth2 -> new depth1 closed -> original depth1 -> all closed/reclaimed");
}

void editAfterFinishedRestart (NativeFixture& native)
{
    auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get(); AudioEngine engine (std::move (backend));
    require (engine.initialise().isEmpty(), "finished edit initialise");
    auto plugin = nativePlugin(); auto* component = native.component (*plugin); juce::String error;
    require (engine.addEffectPlugin (1, std::move (plugin), error), "finished edit native plugin");
    loadConstant (engine, OutputLayout::stereo);
    juce::AudioBuffer<float> output (2, 64);
    for (int n = 0; n < 40; ++n) { device->render (output); juce::Thread::sleep (1); }
    native.request (component, Steinberg::Vst::kIoChanged);
    const auto serial = AudioEngineLifecycleAccess::transitionSerial (engine);
    bool finished = false;
    for (int tick = 0; tick < 30 && ! finished; ++tick)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
        for (int n = 0; n < 100 && ! finished; ++n)
        {
            device->render (output);
            finished = AudioEngineLifecycleAccess::transitionFinished (engine, serial);
        }
    }
    require (finished, "audio finishes between control ticks");
    require (engine.removeEffectPlugin (1), "normal remove immediately follows finished audio serial");
    for (int n = 0; n < 12; ++n) { juce::MessageManager::getInstance()->runDispatchLoopUntil (10); device->render (output); }
    const auto captured = engine.beginEffectStateCapture (100);
    if (captured) engine.endEffectStateCapture();
    require (captured, "finished serial is retired before ordinary edit and next capture");
    require (std::abs (output.getSample (0, 63) - 0.2f) < 0.00001f, "normal edit publishes current dry reference");
    std::puts ("finished serial: audio finishes -> immediate remove -> normal handoff -> next capture succeeds");
}


void editDuringRestartRestore (NativeFixture& native)
{
    for (const auto clearHistory : { false, true })
    {
        auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get(); AudioEngine engine (std::move (backend));
        require (engine.initialise().isEmpty(), "restoring edit initialise");
        auto plugin = nativePlugin(); auto* component = native.component (*plugin); juce::String error;
        require (engine.addEffectPlugin (1, std::move (plugin), error), "restoring edit native plugin");
        AudioPlaybackItem item { juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("moonwake-restoring-sine-unused"), 96 };
        item.openRemote = [] (juce::AudioChannelSet) { return std::make_shared<SineReader> (juce::AudioChannelSet::stereo()); };
        require (engine.loadPlaybackPlan ({ { item }, -1 }), "restoring edit sine load");
        engine.setLoudnessComparisonEnabled (true);
        engine.setGain (1.0); engine.setAllEffectsBypassed (true); engine.play();
        juce::AudioBuffer<float> output (2, 64); int rendered = 0;
        const auto render = [&] { juce::Thread::sleep (2); device->render (output); rendered += 64; };
        for (int n = 0; n < 40; ++n) render();
        native.request (component, Steinberg::Vst::kIoChanged);
        const auto serial = AudioEngineLifecycleAccess::transitionSerial (engine);
        bool quiet = false, restoring = false;
        for (int n = 0; n < 140 && ! restoring; ++n)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1); render();
            const auto peak = output.getMagnitude (0, 0, 64);
            if (peak < 0.000001f) quiet = true;
            if (quiet && peak > 0.001f && peak < 0.015f) restoring = true;
        }
        require (restoring && ! AudioEngineLifecycleAccess::transitionFinished (engine, serial),
                 "ordinary edit starts after restore becomes audible and before serial finishes");
        require (engine.addEffectPlugin (2, std::make_unique<DelayPlugin> (clearHistory ? 64 : 191), error),
                 "ordinary edit changes graph latency during restore");
        if (clearHistory)
        {
            require (engine.clearEffectTails (error), "clear joins the held ordinary configuration");
            require (engine.addEffectPlugin (3, std::make_unique<DelayPlugin> (127), error),
                     "latest ordinary configuration keeps the earlier clear with final total latency191");
        }
        for (int n = 0; n < 40; ++n) render();
        require (AudioEngineLifecycleAccess::transitionFinished (engine, serial), "old serial finishes before the next control tick");
        require (AudioEngineLifecycleAccess::graphLatency (engine) == 191, "committed graph declares the new191-frame latency");
        // The timer must deliver the retained configuration without another capture or edit.
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
        render();
        if (clearHistory) require (output.getMagnitude (0, 64) == 0.0f, "retained clear is consumed before reading any old dry history");
        for (int n = 0; n < 80; ++n) { render(); juce::MessageManager::getInstance()->runDispatchLoopUntil (1); }
        float maximum = 0.0f;
        for (int channel = 0; channel < 2; ++channel)
            for (int sample = 0; sample < 64; ++sample)
                maximum = std::max (maximum, std::abs (output.getSample (channel, sample)
                    - SineReader::at (channel, rendered - 64 + sample - 191)));
        require (maximum < 0.00001f, "timer automatically publishes the latest ordinary dry-reference configuration after restore");
        std::printf ("restoring edit clear=%d old_serial_finished=1 graph_latency=191 reference_error=%g extra_capture=0\n", clearHistory, maximum);
    }
}

void adoptedLatencyNotification (NativeFixture& native)
{
    {
        auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get(); AudioEngine engine (std::move (backend));
        require (engine.initialise().isEmpty(), "same latency initialise");
        auto plugin = nativePlugin(); auto* instance = plugin.get(); juce::String error;
        require (engine.addEffectPlugin (1, std::move (plugin), error), "same latency native plugin");
        loadConstant (engine, OutputLayout::stereo); juce::AudioBuffer<float> output (2, 64);
        for (int n = 0; n < 40; ++n) { device->render (output); juce::Thread::sleep (1); }
        const auto serial = AudioEngineLifecycleAccess::transitionSerial (engine);
        instance->updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withLatencyChanged (true));
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        for (int n = 0; n < 20; ++n)
        {
            device->render (output);
            require (std::abs (output.getSample (0, 63) - 0.1f) < 0.00001f, "same node latency preserves audible wet output");
        }
        require (AudioEngineLifecycleAccess::transitionSerial (engine) == serial, "same actual node latency starts no batch");
    }
    auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get(); AudioEngine engine (std::move (backend));
    require (engine.initialise().isEmpty(), "scoped latency initialise"); juce::String error;
    require (engine.addEffectPlugin (1, std::make_unique<DelayPlugin> (128), error, { juce::AudioChannelSet::left }), "left scoped delay");
    auto right = std::make_unique<DelayPlugin> (64); auto* changed = right.get();
    require (engine.addEffectPlugin (2, std::move (right), error, { juce::AudioChannelSet::right }), "right scoped delay");
    loadConstant (engine, OutputLayout::stereo); juce::AudioBuffer<float> output (2, 64);
    for (int n = 0; n < 40; ++n) { device->render (output); juce::Thread::sleep (1); juce::MessageManager::getInstance()->runDispatchLoopUntil (1); }
    const auto latency = AudioEngineLifecycleAccess::graphLatency (engine);
    const auto previous = AudioEngineLifecycleAccess::transitionSerial (engine);
    changed->changeLatency (96);
    require (pumpUntil ([&]
    {
        device->render (output);
        const auto serial = AudioEngineLifecycleAccess::transitionSerial (engine);
        return serial > previous && AudioEngineLifecycleAccess::transitionFinished (engine, serial);
    }), "changed node latency completes a transition when aggregate latency stays constant");
    require (latency == 128 && AudioEngineLifecycleAccess::graphLatency (engine) == latency,
             "parallel scoped paths retain the same total graph latency");
    require (std::abs (output.getSample (0, 63) - 0.2f) < 0.00001f && std::abs (output.getSample (1, 63) - 0.2f) < 0.00001f,
             "both scoped paths restore programme after compensation rebuild");
    std::puts ("latency: repeated native 0->0 preserves M; right scope64->96 with total128 triggers rebuild");
}

void stoppedGenerationWins (NativeFixture& native)
{
    auto backend = std::make_unique<MemoryBackend>(); auto* device = backend.get(); AudioEngine engine (std::move (backend));
    require (engine.initialise().isEmpty(), "device ordering initialise");
    auto plugin = nativePlugin(); auto* component = native.component (*plugin); juce::String error;
    require (engine.addEffectPlugin (1, std::move (plugin), error), "device ordering native plugin");
    struct Boundary
    {
        MemoryBackend& device;
        std::atomic_bool armed { false }, workerStopping { false }, atSubmit { false };
        std::thread worker;
    } boundary { *device };
    AudioEngineLifecycleAccess::lifecycleHooks (engine, [] (void* raw)
    {
        auto& b = *static_cast<Boundary*> (raw);
        if (b.workerStopping && ! juce::MessageManager::getInstance()->isThisTheMessageThread()) b.atSubmit = true;
    }, [] (void* raw)
    {
        auto& b = *static_cast<Boundary*> (raw);
        if (! b.armed.exchange (false)) return;
        b.worker = std::thread ([&b] { b.workerStopping = true; b.device.externalStop(); });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds (1);
        while (! b.atSubmit.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    }, &boundary);
    std::thread start ([&] { device->externalRestart (96000); }); start.join();
    boundary.armed = true;
    const auto reached = pumpUntil ([&] { return boundary.atSubmit.load(); });
    if (boundary.worker.joinable()) boundary.worker.join();
    AudioEngineLifecycleAccess::lifecycleHooks (engine, nullptr, nullptr, nullptr);
    require (reached, "new stop overlaps old start inside its final commit boundary");
    juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
    const auto setups = native.read (component, 0);
    native.request (component, Steinberg::Vst::kIoChanged);
    require (pumpUntil ([&] { return native.read (component, 0) > setups; }, 300),
             "latest stopped fact permits backend restart with no further audio callback");
    const auto capture = engine.beginEffectStateCapture (80);
    if (capture) engine.endEffectStateCapture();
    require (capture, "latest stopped acknowledgement also releases synchronous capture");
    std::puts ("device ordering: old start commit overlaps new stop -> stopped wins -> restart and capture complete");
}

void reentrantRetirement (NativeFixture& native, bool replace)
{
    auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
    require(engine.initialise().isEmpty(),"retirement initialise");auto plugin=nativePlugin();auto* instance=plugin.get();auto* component=native.component(*plugin);juce::String error;
    require(engine.addEffectPlugin(1,std::move(plugin),error),"retirement add");loadConstant(engine,OutputLayout::stereo);
    juce::AudioBuffer<float> warm(2,64);for(int n=0;n<40;++n){device->render(warm);juce::Thread::sleep(1);}
    const auto destroyed=native.destroyed();
    bool actionDone=false,closedButBorrowed=false,scopeActive=false,lateRejected=false;
    struct Context { std::function<void()> action; } context;
    context.action=[&]
    {
        scopeActive=PluginControlScope::isActive();
        if(replace)
        {
            std::vector<AudioEngine::PreparedEffect> replacement;
            replacement.push_back({2,std::make_unique<ProbePlugin>(),{},false});
            actionDone=engine.replaceEffectPlugins(std::move(replacement)).isEmpty();
        }
        else actionDone=engine.removeEffectPlugin(1);
        closedButBorrowed=!juce::VST3PluginFormatHeadless::retireRestartHandler(*instance);
        lateRejected=native.request(component,Steinberg::Vst::kIoChanged)!=0;
    };
    native.setCallback(component,moonwakeFixture::setupOperation,[](void* raw){static_cast<Context*>(raw)->action();},&context);
    AudioRun audio(*device,2);native.request(component,Steinberg::Vst::kIoChanged);
    require(pumpUntil([&]{return actionDone;}),"reentrant removal/replacement completes");
    require(closedButBorrowed&&scopeActive&&lateRejected,"inflight owner is retained after ingress closes");
    require(pumpUntil([&]{return native.destroyed()==destroyed+1;}),"retired native destroyed exactly once after outer stack");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(80);audio.stop();
    require(native.destroyed()==destroyed+1,"retirement remains single destruction");
    require(engine.takeOutputError().isEmpty(),"cancelled restart is not a backend failure");
    require(std::abs(audio.samples.back()-(replace?0.1f:0.2f))<0.00001f,"remaining graph is audible after retirement");
    std::printf("retirement replace=%d false_in_callback=1 scope_active=1 late_rejected=1 destructions=1\n",replace);
}

void monitoringAlignment()
{
    for(const auto layout:{OutputLayout::stereo,OutputLayout::fiveOne,OutputLayout::fiveOneTwo,OutputLayout::sevenOneTwo,OutputLayout::nineOneSix})
    {
        auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
        require(engine.initialise().isEmpty(),"alignment initialise");require(engine.setOutputLayout(layout).isEmpty(),"alignment layout");
        auto plugin=std::make_unique<DelayPlugin>(64);auto* delay=plugin.get();juce::String error;
        require(engine.addEffectPlugin(1,std::move(plugin),error,{juce::AudioChannelSet::left}),"alignment scoped delay");
        engine.setLoudnessComparisonEnabled (true);
        AudioPlaybackItem item { juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("moonwake-sine-unused"), 92 };
        item.openRemote=[channels=toAudioChannelSet(layout)](juce::AudioChannelSet){return std::make_shared<SineReader>(channels);};
        require(engine.loadPlaybackPlan({{item},-1}),"sine programme load");engine.setGain(1.0);engine.play();
        const auto channels=getChannelCount(layout);juce::AudioBuffer<float> output(channels,256);juce::int64 rendered=0;
        const auto render=[&]
        {
            juce::Thread::sleep(6);device->render(output);rendered+=256;
            juce::MessageManager::getInstance()->runDispatchLoopUntil(1);
        };
        const auto alignedError=[&](int latency)
        {
            float maximum=0;
            for(int channel=0;channel<channels;++channel)
                for(int sample=0;sample<256;++sample)
                    maximum=std::max(maximum,std::abs(output.getSample(channel,sample)-SineReader::at(channel,rendered-256+sample-latency)));
            return maximum;
        };
        for(int block=0;block<12;++block)render();
        require(alignedError(64)<0.00001f,"initial real graph and dry delay align");
        for(const auto bypassed:{true,false})
        {
            engine.setAllEffectsBypassed(bypassed);
            for(int block=0;block<5;++block){render();require(alignedError(64)<0.00001f,"monitoring transition preserves aligned programme");}
        }
        delay->changeLatency(160);
        bool aligned=false;
        for(int block=0;block<64&&!aligned;++block){render();aligned=alignedError(160)<0.00001f;}
        require(aligned,"actual latency transition converges to new graph and reference");
        engine.setAllEffectsBypassed(true);
        for(int block=0;block<5;++block){render();require(alignedError(160)<0.00001f,"new latency stays aligned through bypass");}
        require(engine.clearEffectTails(error),"clear tails publishes reference reset");
        int afterClear=0;
        for(int block=0;block<5;++block)
        {
            render();
            for(int channel=0;channel<channels;++channel)
                for(int sample=0;sample<256;++sample)
                {
                    const auto age=afterClear+sample;
                    const auto gain=age<160?0.0f:std::min(1.0f,static_cast<float>(age-160+1)/960.0f);
                    const auto expected=SineReader::at(channel,rendered-256+sample-160)*gain;
                    require(std::abs(output.getSample(channel,sample)-expected)<0.00001f,"clear history contains no pre-clear samples and fades valid reference");
                }
            afterClear+=256;
        }
        engine.setAllEffectsBypassed(false);
        for(int block=0;block<5;++block){render();require(alignedError(160)<0.00001f,"wet restoration retains new alignment");}
        std::printf("alignment channels=%d latency=64->160 clear_history=160_zero+960_fade\n",channels);
    }
}

void comparisonGenerationBoundary()
{
    auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
    require(engine.initialise().isEmpty(),"comparison initialise");juce::String error;
    require(engine.addEffectPlugin(1,std::make_unique<DelayPlugin>(64),error),"comparison delay");
    loadConstant(engine,OutputLayout::stereo);juce::AudioBuffer<float> output(2,64);
    for(int n=0;n<48;++n){device->render(output);juce::Thread::sleep(1);juce::MessageManager::getInstance()->runDispatchLoopUntil(1);}
    engine.setLoudnessComparisonEnabled(true);device->render(output);
    require(pumpUntil([&]{return engine.getLoudnessComparisonStatus().measuredSeconds>0;}),"paired baseline reaches actual comparison meters");
    const auto before=engine.getLoudnessComparisonStatus().measuredSeconds;
    struct Boundary {std::atomic_bool arrived{false},resume{false};} boundary;
    AudioEngineLifecycleAccess::afterDry(engine,[](void* raw)
    {
        auto& point=*static_cast<Boundary*>(raw);point.arrived=true;
        while(!point.resume.load())std::this_thread::yield();
    },&boundary);
    std::thread audio([&]{device->render(output);});
    require(pumpUntil([&]{return boundary.arrived.load();}),"real EPS has computed old D before graph entry");
    const auto cleared=engine.setEffectScope(1,{juce::AudioChannelSet::left},error);
    boundary.resume=true;audio.join();AudioEngineLifecycleAccess::afterDry(engine,nullptr,nullptr);
    require(cleared,"control committed new epoch between D and W");
    const auto resetWetFirst=output.getSample(0,0);
    require(std::abs(resetWetFirst)<0.000001f,"new wet block is reset while old dry reference was nonzero");
    juce::Thread::sleep(40);
    const auto after=engine.getLoudnessComparisonStatus().measuredSeconds;
    require(after==before,"comparison never consumed old D with new reset W");
    for(int n=0;n<40;++n){device->render(output);juce::Thread::sleep(1);juce::MessageManager::getInstance()->runDispatchLoopUntil(1);}
    require(pumpUntil([&]{return engine.getLoudnessComparisonStatus().measuredSeconds>after;}),"comparison resumes after matching configuration is ready");
    std::printf("comparison late_config before_seconds=%g after_seconds=%g new_W_first=%g\n",before,after,resetWetFirst);
}
void releaseControlScopes(NativeFixture& native)
{
    for(int action=0;action<4;++action)
    {
        auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
        require(engine.initialise().isEmpty(),"release initialise");auto plugin=nativePlugin();auto* component=native.component(*plugin);juce::String error;
        require(engine.addEffectPlugin(1,std::move(plugin),error),"release add");loadConstant(engine,OutputLayout::stereo);
        juce::AudioBuffer<float> output(2,64);for(int n=0;n<32;++n){device->render(output);juce::Thread::sleep(1);}
        struct CallbackState {bool called=false,active=false,heldDuringNestedPump=false;std::function<void()> nested;} state;
        if(action==3)state.nested=[&]
        {
            const auto changed=engine.replaceEffectPlugins({}).isEmpty();
            const auto held=AudioEngineLifecycleAccess::retiringGraphs(engine)>0;
            juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
            state.heldDuringNestedPump=changed&&held&&AudioEngineLifecycleAccess::retiringGraphs(engine)>0;
        };
        native.setCallback(component,moonwakeFixture::activeOffOperation,[](void* raw)
        {
            auto& value=*static_cast<CallbackState*>(raw);value.active=PluginControlScope::isActive();
            if(value.nested)value.nested();value.called=true;
        },&state);
        if(action==0)engine.shutdown();
        else if(action==1||action==3)require(engine.removeEffectPlugin(1),"normal removal");
        else require(engine.replaceEffectPlugins({}).isEmpty(),"normal graph replacement");
        if(action!=0)device->render(output);
        require(pumpUntil([&]{return state.called;}),"native deactivation reached actual release/deletion path");
        std::printf("release action=%d control_scope=%d\n",action,state.active);
        require(state.active,"native release/deletion keeps its application caller alive");
        if(action==3)
        {
            require(state.heldDuringNestedPump,"replacement retains the graph whose collector is on the native cleanup stack");
            require(pumpUntil([&]{return AudioEngineLifecycleAccess::retiringGraphs(engine)==0;}),"nested cleanup owner is reclaimed after the outer collector exits");
        }
    }
}



void controlPumpRetirement(NativeFixture& native)
{
    auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
    require(engine.initialise().isEmpty(),"pump retirement initialise");auto plugin=nativePlugin();auto* component=native.component(*plugin);juce::String error;
    require(engine.addEffectPlugin(1,std::move(plugin),error),"pump retirement add");loadConstant(engine,OutputLayout::stereo);
    juce::AudioBuffer<float> output(2,64);for(int n=0;n<40;++n){device->render(output);juce::Thread::sleep(1);}
    const auto destroyed=native.destroyed();
    struct Context {std::function<void()> action;} prepare,cleanup;
    bool replaced=false,cleaned=false,scopeActive=false,removedBeforeDestruction=false,heldDuringPump=false;
    cleanup.action=[&]
    {
        scopeActive=PluginControlScope::isActive();
        removedBeforeDestruction=AudioEngineLifecycleAccess::retiringGraphs(engine)==0;
        const auto previousCallbacks = AudioEngineLifecycleAccess::boundCallbacks (engine);
        const auto changed=engine.replaceEffectPlugins({}).isEmpty();
        const auto currentSerial = AudioEngineLifecycleAccess::transitionSerial (engine);
        const auto staleRequest = previousCallbacks.request();
        previousCallbacks.configure (191, 999, 999, true);
        previousCallbacks.service();
        const auto oldBindingIgnored = staleRequest == 0 && AudioEngineLifecycleAccess::transitionSerial (engine) == currentSerial;
        const auto held=AudioEngineLifecycleAccess::retiringGraphs(engine)==1;
        std::fprintf(stderr,"pump retirement: old owner removed=%d current pump retained=%d old_binding_ignored=%d\n",removedBeforeDestruction,held,oldBindingIgnored);
        if (! oldBindingIgnored) std::_Exit (3);
        if(!changed||!held)std::_Exit(2);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(80);
        heldDuringPump=AudioEngineLifecycleAccess::retiringGraphs(engine)==1;
        cleaned=true;
    };
    prepare.action=[&]
    {
        native.setCallback(component,moonwakeFixture::activeOffOperation,[](void* raw){static_cast<Context*>(raw)->action();},&cleanup);
        std::vector<AudioEngine::PreparedEffect> replacement;
        replacement.push_back({2,std::make_unique<ProbePlugin>(),{},false});
        replaced=engine.replaceEffectPlugins(std::move(replacement)).isEmpty();
    };
    native.setCallback(component,moonwakeFixture::setupOperation,[](void* raw){static_cast<Context*>(raw)->action();},&prepare);
    AudioRun audio(*device,2);native.request(component,Steinberg::Vst::kIoChanged);
    require(pumpUntil([&]{return cleaned;}),"retired native cleanup reaches current graph control pump");
    require(replaced&&scopeActive&&removedBeforeDestruction&&heldDuringPump,"native cleanup retains the active pump and mutates a stable retirement container");
    require(pumpUntil([&]{return AudioEngineLifecycleAccess::retiringGraphs(engine)==0;}),"control pump owner reclaimed after its service callback returns");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(80);audio.stop();
    require(native.destroyed()==destroyed+1,"two replacements destroy the native instance exactly once");
    require(engine.takeOutputError().isEmpty()&&std::abs(audio.samples.back()-0.2f)<0.00001f,"final empty graph resumes programme");
    std::puts("pump retirement: service callback -> nested replacement -> retained through pump -> single reclamation");
}

void nestedDeviceLifecycle(NativeFixture& native)
{
    auto backend=std::make_unique<MemoryBackend>();auto* device=backend.get();AudioEngine engine(std::move(backend));
    require(engine.initialise().isEmpty(),"nested device initialise");auto plugin=nativePlugin();auto* instance=plugin.get();auto* component=native.component(*plugin);juce::String error;
    require(engine.addEffectPlugin(1,std::move(plugin),error),"nested device add");loadConstant(engine,OutputLayout::stereo);
    juce::AudioBuffer<float> output(2,64);for(int n=0;n<40;++n){device->render(output);juce::Thread::sleep(1);}
    bool nestedReturned=false;
    struct Context {std::function<void()> action;} context;
    context.action=[&]
    {
        std::thread worker([&]{device->externalRestart(96000);});worker.join();
        std::fputs("nested device: worker returned; dispatching while native setup owns processMutex\n",stderr);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(40);
        nestedReturned=true;
    };
    native.setCallback(component,moonwakeFixture::setupOperation,[](void* raw){static_cast<Context*>(raw)->action();},&context);
    AudioRun audio(*device,2);native.request(component,Steinberg::Vst::kIoChanged);
    require(pumpUntil([&]{return nestedReturned&&instance->getSampleRate()==96000.0;}),"nested device lifecycle waits for native stack then prepares latest rate");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(160);audio.stop();
    require(engine.isPlaying()&&engine.getPlaybackProgress().token==91,"nested device handoff preserves programme and intent");
    require(native.read(component,9)==1&&std::abs(audio.samples.back()-0.1f)<0.00001f,"latest device format resumes on message thread");
    std::puts("nested device: native stack returned -> latest 96k prepared -> programme resumed");
}

void baselineLifecycle()
{
    auto backend=std::make_unique<MemoryBackend>(); auto* device=backend.get();
    AudioEngine engine(std::move(backend)); require(engine.initialise().isEmpty(), "initialise");
    auto plugin=std::make_unique<ProbePlugin>(); auto* probe=plugin.get(); juce::String error;
    require(engine.addEffectPlugin(1,std::move(plugin),error), "add plugin");
    juce::AudioBuffer<float> output(2,64); device->render(output);
    require(probe->processes>0, "headless device reaches real graph");
    const auto setups=device->setups, attaches=device->attaches;
    engine.setPluginReconfigurationMode(PluginReconfigurationMode::temporaryDry);
    require(engine.getPluginReconfigurationMode()==PluginReconfigurationMode::temporaryDry,"mode roundtrip");
    require(device->setups==setups && device->attaches==attaches,"preference preserves device");
    std::atomic_bool returned{false};
    std::thread worker([&]{device->externalRestart(96000);returned=true;});
    const auto completed=pumpUntil([&]{return returned.load();});
    worker.join(); require(completed,"external callback returns");
    pumpUntil([&]{return probe->prepares.load()>=2;});
    std::printf("device_worker_returned=%d prepares=%d off_message_prepares=%d\n",completed,probe->prepares.load(),probe->offMessagePrepares.load());
    require(probe->offMessagePrepares==0,"device thread must not prepare plug-ins");
    device->render(output); require(probe->processes>1,"render after device restart");
}
}
int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juce;
    if (argc == 4 && juce::String (argv[1]) == "--scan")
    {
        juce::VST3PluginFormat format;
        juce::OwnedArray<juce::PluginDescription> found;
        format.findAllTypesForFile (found, argv[2]);
        juce::KnownPluginList known;
        for (auto* description : found) known.addType (*description);
        return found.isEmpty() || ! known.createXml()->writeTo (juce::File (argv[3]));
    }
    try
    {
        const auto selected = argc == 3 && juce::String(argv[1]) == "--case" ? juce::String(argv[2]) : juce::String{};
        if(selected.isNotEmpty())
        {
            NativeFixture native;
            if(selected=="edits")synchronousEditsJoinLeaving(native);
            else if(selected=="failure")failureRecovery(native);
            else if(selected=="capture"){captureRestart(native,false);captureRestart(native,true);}
            else if(selected=="pump-retirement")controlPumpRetirement(native);
            else if(selected=="nested-device")nestedDeviceLifecycle(native);
            else if(selected=="comparison")comparisonGenerationBoundary();
            else if(selected=="release")releaseControlScopes(native);
            else if(selected=="alignment")monitoringAlignment();
            else if(selected=="retirement"){reentrantRetirement(native,false);reentrantRetirement(native,true);}
            else if(selected=="replacement-allocation")freshReplacementAllocationFailure();
            else if(selected=="replacement-budget")replacementBudgetRollback();
            else if(selected=="replacement-late")lateReplacementRollback();
            else if(selected=="replacement-history")replacementHistoryGrowth();
            else if(selected=="capture-replacement")captureReplacementLease(native);
            else if(selected=="restoring-edit")editDuringRestartRestore(native);
            else if(selected=="finished-edit")editAfterFinishedRestart(native);
            else if(selected=="latency-notification")adoptedLatencyNotification(native);
            else if(selected=="device-order")stoppedGenerationWins(native);
            else if(selected=="inactive")inactiveProgrammeRestart(native);
            else if(selected=="route"){routePendingRestart(native,false);routePendingRestart(native,true);calibrationStopBoundary(native);stoppedDeviceRestart(native);}
            else throw std::runtime_error("unknown lifecycle case");
            return 0;
        }
        baselineLifecycle();
        NativeFixture native;
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
            for (const auto mode : { PluginReconfigurationMode::fadeToSilence, PluginReconfigurationMode::temporaryDry })
                restartEnvelope (native, layout, mode);
        removalDuringLeaving (native);
        synchronousEditsJoinLeaving (native);
        failureRecovery (native);
        captureRestart (native, false);
        captureRestart (native, true);
        routePendingRestart (native, false);
        routePendingRestart (native, true);
        calibrationStopBoundary (native);
        stoppedDeviceRestart (native);
        inactiveProgrammeRestart (native);
        reentrantRetirement (native, false);
        reentrantRetirement (native, true);
        monitoringAlignment();
        comparisonGenerationBoundary();
        releaseControlScopes (native);
        nestedDeviceLifecycle (native);
        controlPumpRetirement (native);
        freshReplacementAllocationFailure();
        replacementBudgetRollback();
        replacementHistoryGrowth();
        lateReplacementRollback();
        captureReplacementLease (native);
        editAfterFinishedRestart (native);
        editDuringRestartRestore (native);
        adoptedLatencyNotification (native);
        stoppedGenerationWins (native);
        std::puts ("Lifecycle contracts passed"); return 0;
    }
    catch(const std::exception& e) { std::fprintf(stderr,"FAIL: %s\n",e.what()); return 1; }
}
