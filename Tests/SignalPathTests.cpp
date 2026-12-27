#include "ui/SignalPath.h"
#include "ui/SignalPathMenu.h"
#include "audio/AudioEngine.h"
#include "i18n/TranslationManager.h"

#include <algorithm>

namespace
{
using namespace SignalPath;

std::optional<Impact> impact (const Report& report, Stage stage)
{
    for (const auto& step : report.steps)
        if (step.stage == stage) return step.impact;
    return {};
}

class SignalPathTests final : public juce::UnitTest
{
public:
    SignalPathTests() : UnitTest ("SignalPath", "ui") {}

    void runTest() override
    {
        testSoundCheck();

        TrackItem track;
        track.sampleRate = 44100;
        track.channelCount = 2;
        track.bitDepth = 24;
        track.formatName = "FLAC";
        PlayerViewState state;
        state.selectedTrackId = track.id;
        state.isPlaying = true;
        state.audioDeviceName = "Offline output";
        state.availableOutputChannels = 10;
        state.audioSampleRate = 44100;
        state.volume = 1.0;
        auto console = makeDefaultConsoleState();
        Inputs inputs (state, console);
        AudioDeviceSettingsView device;
        device.exclusiveOutputActive = true;
        inputs.device = &device;
        inputs.track = &track;
        inputs.monitor.input = Spatial::Input::stereo;
        beginTest ("Matching rates and exclusive output leave device transparency unverified");
        auto report = describe (inputs);
        expect (impact (report, Stage::conversion) == Impact::neutral);
        expect (impact (report, Stage::monitoring) == Impact::neutral);
        expect (impact (report, Stage::device) == Impact::unverified);
        const auto matched = report;
        beginTest ("A single routed output uses a complete localised channel count");
        {
            const auto initial = I18n::currentLanguage();
            juce::ScopeGuard restoreLanguage { [initial] { I18n::setLanguage (initial); } };
            auto single = state;
            single.outputLayout = single.deviceOutputLayout = OutputLayout::mono;
            single.availableOutputChannels = 1;
            AudioDeviceSettingsView hardware;
            hardware.activeOutputChannels = { { 0, {} } };
            hardware.outputRouting = { 0 };
            Inputs monoInput (single, console);
            monoInput.device = &hardware;
            monoInput.track = &track;
            for (const auto language : { I18n::Language::spanish, I18n::Language::french })
            {
                I18n::setLanguage (language);
                const auto translated = describe (monoInput);
                const auto routing = std::ranges::find (translated.steps, Stage::routing, &Step::stage);
                expect (routing != translated.steps.end() && routing->value == I18n::format (
                    "studio.connectedOutputs", {{ "connected", "1" }, { "total", "1" }}));
            }
        }
        beginTest ("Upmix processing requires a channel source and extra speaker roles");
        inputs.spatial.upmix = true;
        expect (impact (describe (inputs), Stage::spatial) == Impact::neutral);
        state.outputLayout = OutputLayout::nineOneSix;
        expect (impact (describe (inputs), Stage::spatial) == Impact::mayAlterSamples);
        inputs.spatial.upmixAmount = 0;
        expect (impact (describe (inputs), Stage::spatial) == Impact::neutral);
        inputs.spatial.upmixAmount = 1;
        inputs.monitor.input = Spatial::Input::surround;
        inputs.monitor.layout = state.outputLayout;
        expect (impact (describe (inputs), Stage::spatial) == Impact::neutral);
        inputs.monitor = {};
        inputs.monitor.input = Spatial::Input::stereo;
        inputs.spatial.upmix = false;
        state.outputLayout = OutputLayout::stereo;
        state.audioSampleRate = 48000;
        state.playbackRate = 1.1;
        inputs.spatial.pannerHeadphones = true;
        inputs.spatial.mode = Spatial::Mode::pair;
        inputs.normalization.mode = LoudnessMode::track;
        report = describe (inputs);
        for (const auto stage : { Stage::conversion, Stage::speed, Stage::spatial })
            expect (impact (report, stage) == Impact::mayAlterSamples);
        expect (impact (report, Stage::monitoring) == Impact::neutral);
        expect (impact (report, Stage::normalization) == Impact::unverified);
        inputs.normalizationGain = 0.75f;
        expect (impact (describe (inputs), Stage::normalization) == Impact::mayAlterSamples);

        beginTest ("Inactive processing collapses only in the overview and both routes stay actionable");
        Link anchor;
        const auto measure = [&] (const Report& snapshot)
        {
            const auto popup = menu (anchor, snapshot);
            int overviewHeight = 0, detailHeight = 0;
            bool audio = false, mixer = false;
            juce::PopupMenu::MenuItemIterator items (popup);
            while (items.next())
            {
                const auto& item = items.getItem();
                int width = 0;
                if (item.customComponent)
                    item.customComponent->getIdealSize (width, overviewHeight);
                if (item.subMenu && item.isEnabled)
                {
                    juce::PopupMenu::MenuItemIterator sub (*item.subMenu);
                    if (sub.next() && sub.getItem().customComponent)
                        sub.getItem().customComponent->getIdealSize (width, detailHeight);
                }
                if (item.isEnabled && item.itemID == audioSettings) audio = true;
                if (item.isEnabled && item.itemID == studio) mixer = true;
            }
            expect (audio && mixer && overviewHeight > 0 && detailHeight > 0);
            return std::pair { overviewHeight, detailHeight };
        };
        const auto direct = measure (matched);
        const auto processed = measure (report);
        expect (direct.first < processed.first);
        expectEquals (direct.second, processed.second);
        auto active = matched;
        for (auto& step : active.steps)
            if (step.stage == Stage::spatial || step.stage == Stage::channels
                || step.stage == Stage::master || step.stage == Stage::monitoring)
                step.impact = Impact::mayAlterSamples;
        expectEquals (direct.first, measure (active).first);

        beginTest ("Dormant speakers stay out of the path and global insert bypass leaves strip and Master DSP intact");
        auto* centre = console.findChannel (consoleSpeakerId (juce::AudioChannelSet::centre));
        const int limiter = centre->inserts.addSlot ("Limiter", "test");
        centre->equalizer.bands[0].gainDb = 4;
        console.findChannel ("master")->faderDb = -3;
        inputs.calibration.push_back ({ juce::AudioChannelSet::centre, 0, 15 });
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                   OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            state.deviceOutputLayout = state.outputLayout = layout;
            const auto expected = layout == OutputLayout::stereo ? Impact::neutral : Impact::mayAlterSamples;
            state.allEffectsBypassed = false;
            expect (impact (describe (inputs), Stage::inserts) == expected);
            const auto enabledPath = overview (inputs, {}, -1);
            expect (enabledPath.correction.name.isNotEmpty() == (expected == Impact::mayAlterSamples));
            state.allEffectsBypassed = true;
            const auto bypassed = overview (inputs, {}, -1);
            expect ((enabledPath.mix != bypassed.mix) == (expected == Impact::mayAlterSamples));
            expect (enabledPath.correction == bypassed.correction);
            report = describe (inputs);
            expect (impact (report, Stage::inserts) == Impact::neutral);
            for (auto stage : { Stage::channels, Stage::strips, Stage::calibration }) expect (impact (report, stage) == expected);
            expect (impact (report, Stage::master) == Impact::mayAlterSamples);
        }

        beginTest ("Channel and Master inserts follow their own preamps and precede EQ and gain");
        {
            auto* master = console.findChannel ("master");
            master->trimDb = -3;
            master->inserts.addSlot ("Master compressor", "compressor");
            state.allEffectsBypassed = false;
            centre->inserts.setBypassed (limiter, true);
            const auto graph = describe (inputs);
            const auto step = [&] (Stage stage) { return std::ranges::find (graph.steps, stage, &Step::stage); };
            expect (step (Stage::channelPre) < step (Stage::inserts) && step (Stage::inserts) < step (Stage::strips));
            expect (step (Stage::strips) < step (Stage::masterPre) && step (Stage::masterPre) < step (Stage::masterInserts)
                    && step (Stage::masterInserts) < step (Stage::master));
            expect (impact (graph, Stage::inserts) == Impact::neutral);
            expect (impact (graph, Stage::masterInserts) == Impact::mayAlterSamples);
            expect (impact (graph, Stage::masterPre) == Impact::mayAlterSamples);
            expect (impact (graph, Stage::channelPre) == Impact::neutral);
            const auto initial = I18n::currentLanguage();
            juce::ScopeGuard restoreLanguage { [initial] { I18n::setLanguage (initial); } };
            for (const auto language : { I18n::Language::spanish, I18n::Language::french })
            {
                I18n::setLanguage (language);
                const auto translated = describe (inputs);
                const auto inserts = std::ranges::find (translated.steps, Stage::masterInserts, &Step::stage);
                expect (inserts != translated.steps.end() && inserts->value.startsWith (
                    language == I18n::Language::spanish ? "Activas: 1" : "Actifs : 1"));
            }
            master->trimDb = 0;
            master->inserts = {};
            centre->inserts.setBypassed (limiter, false);
        }

        beginTest ("Headphone monitoring follows the full Master and routes only the stereo device pair");
        state.availableOutputChannels = 2;
        state.deviceOutputLayout = OutputLayout::stereo;
        state.allEffectsBypassed = false;
        inputs.spatial.mode = Spatial::Mode::virtualStereo;
        device.outputRouting = { 0, 1 };
        device.activeOutputChannels = { { 0, {} }, { 1, {} } };
        state.outputPeakLevels[0] = 0.5f;
        for (const auto mode : { MonitorMode::apple, MonitorMode::binaural })
        {
            state.monitorMode = mode;
            for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                       OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo, OutputLayout::nineOneSix })
            {
                state.outputLayout = layout;
                track.channelCount = getChannelCount (layout);
                inputs.monitor.input = layout == OutputLayout::stereo ? Spatial::Input::stereo : Spatial::Input::surround;
                report = describe (inputs);
                expect (report.sound == SoundCheck::quietMonitor);
                inputs.monitorPeaks[1] = 0.2f;
                expect (describe (inputs).sound == SoundCheck::routedSignal);
                inputs.monitorPeaks[1] = 0.f;
                const auto centreActive = layout == OutputLayout::stereo ? Impact::neutral : Impact::mayAlterSamples;
                expect (impact (report, Stage::strips) == centreActive);
                expect (impact (report, Stage::inserts) == centreActive);
                for (const auto stage : { Stage::channels, Stage::spatial, Stage::calibration, Stage::routing })
                    expect (impact (report, stage) == Impact::neutral);
                expect (impact (report, Stage::master) == Impact::mayAlterSamples);
                expect (impact (report, Stage::monitoring) == Impact::mayAlterSamples);
                expect (impact (report, Stage::device) == Impact::unverified);
                const auto position = [&] (Stage stage) { return std::ranges::find (report.steps, stage, &Step::stage); };
                expect (position (Stage::master) < position (Stage::monitoring)
                        && position (Stage::monitoring) < position (Stage::volume)
                        && position (Stage::volume) < position (Stage::routing));
            }
        }
        std::swap (device.outputRouting[0], device.outputRouting[1]);
        expect (impact (describe (inputs), Stage::routing) == Impact::mayAlterSamples);
        track.channelCount = 2;

        beginTest ("Scene and monitor bypass change only their own stage of a JOC headphone route");
        {
            auto movie = state;
            movie.selectedTrackId = "joc";
            movie.selectedTrackFormat = "E-AC-3 JOC";
            movie.monitorMode = MonitorMode::before;
            movie.outputLayout = OutputLayout::stereo;
            Inputs playback (movie, console);
            playback.track = &track;
            playback.monitor.input = Spatial::Input::objects;
            playback.monitor.layout = OutputLayout::sevenOne;
            playback.monitor.binaural = true;
            playback.spatial.mode = Spatial::Mode::soundfield;
            SourceMonitorReadings base;
            base.available = true;
            base.layout = OutputLayout::fiveOne;
            const auto enabled = overview (playback, base, 3);
            playback.spatial.bypassed = true;
            const auto sceneOff = overview (playback, base, 3);
            expect (sceneOff.beforeMix && enabled.input == sceneOff.input && enabled.mix == sceneOff.mix);
            expect (enabled.scene != sceneOff.scene && enabled.monitor == sceneOff.monitor);
            expect (sceneOff.scene.bypassed && ! sceneOff.monitor.bypassed);
            expect (sceneOff.listeningFormat.endsWith (sceneOff.scene.name + juce::String::fromUTF8 (" → ")
                + sceneOff.monitor.name + juce::String::fromUTF8 (" → ") + sceneOff.mix.name));
            expect (impact (describe (playback), Stage::monitoring) == Impact::mayAlterSamples);
            playback.spatial.monitorBypassed = true;
            const auto bothOff = overview (playback, base, 3);
            expect (bothOff.scene == sceneOff.scene && bothOff.monitor != sceneOff.monitor);
            expect (bothOff.scene.bypassed && bothOff.monitor.bypassed && bothOff.monitor.name != bothOff.scene.name);
            expect (impact (describe (playback), Stage::monitoring) == Impact::neutral);
            playback.spatial.bypassed = false;
            const auto monitorOff = overview (playback, base, 3);
            expect (monitorOff.scene == enabled.scene && monitorOff.monitor == bothOff.monitor);
        }

        beginTest ("Live input follows the capture clock even at the nominal output rate");
        state.liveInputSelected = true;
        inputs.live.active = true;
        inputs.live.sampleRate = 48000;
        inputs.live.channels = 2;
        report = describe (inputs);
        expect (impact (report, Stage::conversion) == Impact::mayAlterSamples);
        expect (impact (report, Stage::monitoring) == Impact::mayAlterSamples);
        expect (! impact (report, Stage::speed));
        expect (! impact (report, Stage::normalization));
        inputs.monitor.input = Spatial::Input::stereo;
        inputs.spatial.mode = Spatial::Mode::point;
        expect (impact (describe (inputs), Stage::spatial) == Impact::mayAlterSamples);
        inputs.spatial.bypassed = true;
        expect (impact (describe (inputs), Stage::spatial) == Impact::neutral);
        expect (impact (describe (inputs), Stage::monitoring) == Impact::mayAlterSamples);
        state.outputLayout = OutputLayout::stereo;
        expect (impact (describe (inputs), Stage::monitoring) == Impact::mayAlterSamples);
        inputs.spatial.monitorBypassed = true;
        expect (impact (describe (inputs), Stage::monitoring) == Impact::neutral);
        inputs.spatial.bypassed = false;
        expect (impact (describe (inputs), Stage::spatial) == Impact::mayAlterSamples);
        inputs.spatial.monitorBypassed = false;
        inputs.spatial.mode = Spatial::Mode::direct;
        expect (impact (describe (inputs), Stage::spatial) == Impact::neutral);
        inputs.monitor.input = Spatial::Input::none;
        inputs.spatial.mode = Spatial::Mode::point;
        expect (impact (describe (inputs), Stage::spatial) == Impact::neutral);
        inputs.live.waitingForInput = true;
        expect (! impact (describe (inputs), Stage::conversion));
        state.liveInputSelected = false;
        state.systemPlaybackActive = true;
        report = describe (inputs);
        expect (impact (report, Stage::systemPlayback) == Impact::unverified);
        expect (! impact (report, Stage::monitoring));
        expect (! impact (report, Stage::master));
        expect (! impact (report, Stage::calibration));

        beginTest ("DoP selection is limited to whole local stereo DSD files on the selected ordinary transport");
        track.file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stereo.dsf");
        track.sampleRate = 2822400;
        track.bitDepth = 1;
        track.formatName = "DSF";
        expect (! canUseDop (state, &track));
        state.systemPlaybackActive = false;
        state.audioSampleRate = 88200;
        expect (canUseDop (state, &track));
        report = describe (inputs);
        expect (impact (report, Stage::decoding) == Impact::mayAlterSamples);
        expect (impact (report, Stage::conversion) == Impact::neutral);
        inputs.dop = { true, false, 3, 90, 176400 };
        report = describe (inputs);
        expect (impact (report, Stage::dop) == Impact::neutral);
        expect (! impact (report, Stage::monitoring));
        expect (! impact (report, Stage::decoding));
        expect (! impact (report, Stage::inserts));
        expect (impact (report, Stage::volume) == Impact::unverified);
        track.cueRange = AudioTrackRange { 0, 88200, 88200 };
        expect (! canUseDop (state, &track));
        track.cueRange.reset();
        track.source.kind = TrackSource::Kind::webdav;
        expect (! canUseDop (state, &track));
        track.source.kind = TrackSource::Kind::local;
        track.channelCount = 6;
        expect (! canUseDop (state, &track));
        track.channelCount = 2;
        state.selectedTrackId = "new track";
        expect (! canUseDop (state, &track));

        beginTest ("Keyboard activation opens the correct link without consuming unrelated player keys");
        Link link;
        int opens = 0;
        link.onOpen = [&] (auto& target) { expect (&target == &link); ++opens; };
        expect (link.getWantsKeyboardFocus());
        expect (link.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expect (link.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
        expect (! link.keyPressed (juce::KeyPress (juce::KeyPress::leftKey)));
        link.setEnabled (false);
        expect (! link.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
        expectEquals (opens, 2);
    }

private:
    void testSoundCheck()
    {
        PlayerViewState state;
        TrackItem track;
        auto console = makeDefaultConsoleState();
        AudioDeviceSettingsView device;
        Inputs input (state, console);
        input.device = &device;
        const auto check = [&] { return describe (input).sound; };

        beginTest ("Sound check separates device, transport and live input states");
        expect (check() == SoundCheck::noDevice);
        state.audioDeviceName = "Test output";
        state.availableOutputChannels = 10;
        device.outputRouting = { 0, 1 };
        device.activeOutputChannels = { { 0, {} }, { 1, {} } };
        expect (check() == SoundCheck::noTrack);
        input.track = &track;
        state.selectedTrackId = track.id;
        track.available = false;
        expect (check() == SoundCheck::unavailableTrack);
        track.available = true;
        expect (check() == SoundCheck::idle);
        state.loading = true;
        expect (check() == SoundCheck::loading);
        state.loading = false;
        state.liveInputSelected = true;
        expect (check() == SoundCheck::inputStopped);
        input.live.active = true;
        input.live.waitingForInput = true;
        expect (check() == SoundCheck::inputWaiting);
        input.live = {};
        input.live.error = "Capture failed";
        expect (check() == SoundCheck::inputError);
        state.liveInputSelected = false;
        state.isPlaying = true;

        beginTest ("Only meter readings on active physical destinations count as routed signal");
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne,
                                   OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            state.outputLayout = state.deviceOutputLayout = layout;
            const auto count = static_cast<size_t> (getChannelCount (layout));
            device.outputRouting.assign (count, -1);
            device.activeOutputChannels = { { 0, {} } };
            state.outputPeakLevels.fill (0.f);
            state.outputPeakLevels[0] = 0.2f;
            expect (check() == SoundCheck::disconnected);
            device.outputRouting.back() = 7;
            expect (check() == SoundCheck::disconnected);
            device.activeOutputChannels = { { 7, {} } };
            expect (check() == SoundCheck::unroutedSignal);
            state.outputPeakLevels[count - 1] = 0.1f;
            expect (check() == SoundCheck::routedSignal);
        }

        beginTest ("Snapshot separates quiet passages from gain controls and ignores dormant speakers");
        state.outputLayout = state.deviceOutputLayout = OutputLayout::stereo;
        device.outputRouting = { 0, 1 };
        device.activeOutputChannels = { { 0, {} }, { 1, {} } };
        state.outputPeakLevels.fill (0.f);
        expect (check() == SoundCheck::unverified);
        input.sourceLevels.available = true;
        expect (check() == SoundCheck::quietInput);
        input.sourceLevels.peaks[0] = 0.5f;
        state.outputPeakLevels[0] = 0.0005f;
        expect (check() == SoundCheck::quietMix);
        {
            const auto initial = I18n::currentLanguage();
            juce::ScopeGuard restore { [initial] { I18n::setLanguage (initial); } };
            Link anchor;
            const auto checkMeter = [&] (SoundCheck expected, const char* message)
            {
                const auto snapshot = describe (input);
                expect (snapshot.sound == expected);
                const auto popup = menu (anchor, snapshot);
                juce::PopupMenu::MenuItemIterator items (popup);
                const bool found = items.next() && items.getItem().customComponent != nullptr;
                expect (found);
                if (! found) return;
                const auto spoken = items.getItem().customComponent->getTitle();
                expect (spoken.contains (I18n::tr (message)) && spoken.contains ("60 dBFS"), spoken);
            };
            for (const auto& option : I18n::languageOptions)
            {
                if (option.id == I18n::Language::system) continue;
                I18n::setLanguage (option.id);
                state.outputPeakLevels[0] = juce::Decibels::decibelsToGain (-60.0f);
                checkMeter (SoundCheck::quietMix, "studio.sourceMeterActiveOutputMeterQuiet");
                state.monitorMode = MonitorMode::binaural;
                state.outputPeakLevels[0] = 0.5f;
                input.monitorPeaks[0] = 0.0005f;
                checkMeter (SoundCheck::quietMonitor, "studio.mixMeterActiveHeadphoneMeterQuiet");
                state.monitorMode = MonitorMode::speakers;
            }
            input.monitorPeaks[0] = 0.0f;
            state.outputPeakLevels[0] = 0.0005f;
        }
        state.allEffectsBypassed = true;
        console.findChannel (consoleSpeakerId (juce::AudioChannelSet::left))->muted = true;
        expect (check() == SoundCheck::quietMix);
        console.findChannel (consoleSpeakerId (juce::AudioChannelSet::right))->muted = true;
        expect (check() == SoundCheck::channelsMuted);
        auto* master = console.findChannel ("master");
        master->faderDb = -60.f;
        expect (check() == SoundCheck::masterFaderDown);
        master->muted = true;
        expect (check() == SoundCheck::masterMuted);
        state.volume = 0.0;
        expect (check() == SoundCheck::volumeOff);

        beginTest ("Calibration, system playback and DoP bypass different parts of the playback chain");
        input.testSignal.kind = CalibrationTestSignal::Kind::sine;
        expect (check() == SoundCheck::calibration);
        input.testSignal = {};
        state.systemPlaybackActive = true;
        state.availableOutputChannels = 0;
        expect (check() == SoundCheck::volumeOff);
        state.volume = 0.75;
        expect (check() == SoundCheck::systemPlayback);
        state.systemPlaybackActive = false;
        state.volume = 0.0;
        state.isPlaying = false;
        input.dop.carrierRate = 176400;
        expect (check() == SoundCheck::dopPaused);
        input.dop.playing = true;
        expect (check() == SoundCheck::dopActive);
    }
};

static SignalPathTests tests;
}
