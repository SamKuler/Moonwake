#include "audio/ExclusiveOutput.h"
#include "fixtures/LibraryAudioBackend.h"

#include <map>

namespace
{
using Owner = ExclusiveOutput::Owner;
using Usage = ExclusiveOutput::Usage;

struct DeviceAccess
{
    std::map<juce::String, Owner> owners;
    juce::StringArray writes;
    Usage usage = Usage::alone;
    bool reject = false, ignoreWrite = false;
};

class FakeHAL final : public ExclusiveOutput::HAL
{
public:
    explicit FakeHAL (DeviceAccess& s) : state (s) {}
    Owner owner (const juce::String& uid) const override { return state.owners[uid]; }
    Usage usage (const juce::String&) const override { return state.usage; }
    bool toggle (const juce::String& uid, Owner expected) override
    {
        if (owner (uid) != expected) return false;
        state.writes.add (uid);
        if (state.reject) return false;
        auto& current = state.owners[uid];
        if (! state.ignoreWrite)
        {
            if (current == Owner::thisProcess) current = Owner::shared;
            else if (current == Owner::shared) current = Owner::thisProcess;
        }
        return true;
    }
private:
    DeviceAccess& state;
};

class OfflineDevice final : public IAudioDeviceBackend
{
public:
    explicit OfflineDevice (DeviceAccess& s) : state (s) { memory.addOutput ("DAC", 48000); }
    std::unique_ptr<ExclusiveOutput::HAL> createExclusiveOutputHAL() override { return std::make_unique<FakeHAL> (state); }
    juce::String initialiseWithDefaultDevices (int, int) override { return {}; }
    juce::StringArray getOutputDeviceNames() const override { return memory.getOutputDeviceNames(); }
    AudioDeviceBackendState getCurrentDeviceState() const override
    {
        auto device = memory.getCurrentDeviceState();
        device.identifier = "uid-" + device.name;
        return device;
    }
    juce::AudioDeviceManager::AudioDeviceSetup getAudioDeviceSetup() const override { return memory.getAudioDeviceSetup(); }
    juce::String setAudioDeviceSetup (const juce::AudioDeviceManager::AudioDeviceSetup& setup, bool chosen) override
    {
        if (std::exchange (failSetup, false)) return "Device unavailable";
        return memory.setAudioDeviceSetup (setup, chosen);
    }
    void addAudioCallback (juce::AudioIODeviceCallback* callback) override { memory.addAudioCallback (callback); }
    void removeAudioCallback (juce::AudioIODeviceCallback* callback) override { memory.removeAudioCallback (callback); }

    bool failSetup = false;
    LibraryAudioBackend memory;
private:
    DeviceAccess& state;
};

class ExclusiveOutputTests final : public juce::UnitTest
{
public:
    ExclusiveOutputTests() : UnitTest ("ExclusiveOutput", "audio") {}
    void runTest() override
    {
        beginTest ("Automatic sample rate changes require sole use and never toggle device ownership");
        {
            DeviceAccess state;
            ExclusiveOutput output (std::make_unique<FakeHAL> (state));
            expect (output.automaticRateChangeError ("A").isEmpty());
            for (const auto usage : { Usage::unknown, Usage::busy, Usage::idle })
            {
                state.usage = usage;
                expect (output.automaticRateChangeError ("A").isNotEmpty());
            }
            state.usage = Usage::alone;
            state.owners["A"] = Owner::otherProcess;
            expect (output.automaticRateChangeError ("A").isNotEmpty());
            expect (state.writes.isEmpty());
            expect (ExclusiveOutput (nullptr).automaticRateChangeError ({}).isEmpty());
            expect (output.acquire ("B").isEmpty());
            expect (output.automaticRateChangeError ("B").isEmpty());
            expectEquals (state.writes.size(), 1);
        }

        beginTest ("Existing leases, shared clients and unverified devices are left untouched");
        {
            DeviceAccess state;
            ExclusiveOutput output (std::make_unique<FakeHAL> (state));
            for (const auto owner : { Owner::otherProcess, Owner::thisProcess, Owner::unknown, Owner::disconnected })
            {
                state.owners["A"] = owner;
                expect (output.acquire ("A").isNotEmpty());
                expect (output.release().isEmpty());
                expect (state.owners["A"] == owner);
            }
            state.owners["A"] = Owner::shared;
            for (const auto use : { Usage::busy, Usage::unknown })
            {
                state.usage = use;
                expect (output.acquire ("A").isNotEmpty());
            }
            expect (state.writes.isEmpty());
        }

        beginTest ("The reported owner confirms a successful write and protects a later owner");
        {
            DeviceAccess state;
            ExclusiveOutput output (std::make_unique<FakeHAL> (state));
            state.ignoreWrite = true;
            expect (output.acquire ("A").isNotEmpty());
            expect (! output.activeFor ("A"));
            state.ignoreWrite = false;
            expect (output.acquire ("A").isEmpty());
            expect (output.activeFor ("A"));
            state.owners["A"] = Owner::otherProcess;
            expect (! output.activeFor ("A"));
            expect (output.release().isEmpty());
            expectEquals (state.writes.size(), 2);
            expect (state.owners["A"] == Owner::otherProcess);
        }

        beginTest ("A dedicated output can claim only an idle device and a shared client only its active endpoint");
        {
            DeviceAccess state;
            ExclusiveOutput output (std::make_unique<FakeHAL> (state));
            expect (output.acquire ("DAC", true).isNotEmpty());
            state.usage = Usage::idle;
            expect (output.acquire ("DAC").isNotEmpty());
            expect (state.writes.isEmpty());
            expect (output.acquire ("DAC", true).isEmpty());
            expect (output.activeFor ("DAC"));
            expect (output.release().isEmpty());
            expect (state.owners["DAC"] == Owner::shared);
        }

        beginTest ("A failed release blocks a second lease and cleanup retries only the owned device");
        {
            DeviceAccess state;
            {
                ExclusiveOutput output (std::make_unique<FakeHAL> (state));
                expect (output.acquire ("A").isEmpty());
                state.reject = true;
                expect (output.acquire ("B").isNotEmpty());
                expect (output.activeFor ("A") && ! output.activeFor ("B"));
                state.reject = false;
            }
            expect (state.owners["A"] == Owner::shared);
            expect (state.writes == juce::StringArray { "A", "A", "A" });
        }

        beginTest ("Playback owns only the committed output and falls back to shared rendering while busy");
        juce::TemporaryFile file (".wav");
        auto stream = std::unique_ptr<juce::OutputStream> (file.getFile().createOutputStream());
        auto writer = juce::WavAudioFormat{}.createWriterFor (stream, juce::AudioFormatWriterOptions {}
            .withSampleRate (48000).withChannelLayout (juce::AudioChannelSet::stereo()).withBitsPerSample (16));
        expect (writer != nullptr);
        if (! writer) return;
        juce::AudioBuffer<float> samples (2, 4096);
        samples.clear();
        expect (writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples()));
        writer.reset();

        DeviceAccess state;
        auto backend = std::make_unique<OfflineDevice> (state);
        auto* device = backend.get();
        AudioEngine engine (std::move (backend));
        expect (engine.initialise().isEmpty());
        expect (engine.loadFile (file.getFile()));
        expect (engine.setExclusiveOutputEnabled (true).isEmpty());
        expect (state.writes.isEmpty());
        engine.play();
        expect (engine.isExclusiveOutputActive());
        expect (engine.getDeviceSettings().exclusiveOutputActive);
        device->failSetup = true;
        expect (engine.selectOutputDevice ("DAC").isNotEmpty());
        expect (engine.isExclusiveOutputActive());
        expectEquals (state.writes.size(), 1);
        expect (engine.selectOutputDevice ("DAC").isEmpty());
        expect (state.writes == juce::StringArray { "uid-Offline 16ch", "uid-Offline 16ch", "uid-DAC" });
        expect (state.owners["uid-DAC"] == Owner::thisProcess);
        {
            AudioEngine::ScopedPlaybackEdit edit (engine);
            engine.pause();
        }
        expect (state.owners["uid-DAC"] == Owner::shared);
        state.usage = Usage::busy;
        engine.play();
        expect (! engine.isExclusiveOutputActive());
        expect (engine.takeOutputError().isNotEmpty());
        engine.pollPlayback();
        expect (engine.takeOutputError().isEmpty());
        juce::AudioBuffer<float> block (2, 256);
        device->memory.render (block);
        expect (engine.getCurrentPositionSeconds() > 0.0);
        state.usage = Usage::alone;
        expect (engine.setExclusiveOutputEnabled (true).isEmpty());
        expect (engine.isExclusiveOutputActive());
        expect (engine.setExclusiveOutputEnabled (false).isEmpty());
        expect (state.owners["uid-DAC"] == Owner::shared);
        expect (engine.setExclusiveOutputEnabled (true).isEmpty());
        for (int i = 0; i < 32 && engine.isPlaying(); ++i) device->memory.render (block);
        expect (! engine.isPlaying());
        engine.pollPlayback();
        expect (state.owners["uid-DAC"] == Owner::shared);
        expect (engine.seekToSeconds (0.0));
        engine.play();
        expect (engine.isExclusiveOutputActive());
        engine.shutdown();
        expect (state.owners["uid-DAC"] == Owner::shared);
    }
} exclusiveOutputTests;
}
