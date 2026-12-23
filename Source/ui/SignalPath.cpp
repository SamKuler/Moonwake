#include "SignalPath.h"

#include "NowPlayingFormatDisplay.h"
#include "OutputStageComponent.h"
#include "audio/AudioEngine.h"
#include "audio/DsdAudioFormat.h"

namespace SignalPath
{
namespace
{
const auto separator = juce::String::fromUTF8 ("  ·  ");
const auto arrow = juce::String::fromUTF8 (" → ");

juce::String rate (double hz)
{
    return hz > 0 ? juce::String (hz / 1000.0, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " kHz"
                  : juce::String ("Unknown rate");
}

juce::String gainText (double gain)
{
    return gain > 0.0 ? juce::String (juce::Decibels::gainToDecibels (gain), 2) + " dB" : juce::String ("Muted");
}

Impact processing (bool active)
{
    return active ? Impact::mayAlterSamples : Impact::neutral;
}

bool eqActive (const OutputEqualizer& eq)
{
    return ! eq.bypassed && std::any_of (eq.bands.begin(), eq.bands.end(), [] (const auto& band) { return band.isActive(); });
}

bool hasPlaybackFormat (const Inputs& input)
{
    return input.track && input.track->id == input.state.selectedTrackId && input.state.selectedTrackChannelCount > 0;
}

// The mixer and monitor meters bottom out at -60 dBFS. Their peaks decay
// independently, so a quiet meter describes this snapshot only.
bool meterActive (float peak)
{
    return peak > juce::Decibels::decibelsToGain (-60.0f);
}

struct Ports
{
    int connected = 0;
    bool remapped = false, routedSignal = false, unroutedSignal = false;
};

std::optional<Ports> inspectPorts (const Inputs& input)
{
    const auto& state = input.state;
    const auto* device = input.device;
    if (! device || state.availableOutputChannels <= 0
        || device->outputRouting.size() != static_cast<size_t> (getChannelCount (state.deviceOutputLayout)))
        return {};

    Ports ports;
    for (size_t i = 0; i < device->outputRouting.size(); ++i)
    {
        const auto physical = device->outputRouting[i];
        const auto connected = physical >= 0 && std::ranges::any_of (device->activeOutputChannels,
            [physical] (const auto& output) { return output.deviceChannelIndex == physical; });
        if (connected)
        {
            ++ports.connected;
            ports.remapped |= physical != static_cast<int> (i);
        }
        // A post-Master headphone renderer feeds the device from its own stereo pair.
        const auto peak = isPostMonitor (state.monitorMode) ? input.monitorPeaks[i] : state.outputPeakLevels[i];
        if (meterActive (peak))
        {
            ports.routedSignal |= connected;
            ports.unroutedSignal |= ! connected;
        }
    }
    return ports;
}

SoundCheck checkSound (const Inputs& input, const juce::AudioChannelSet& mix, const std::optional<Ports>& ports)
{
    const auto& state = input.state;
    if (input.testSignal.kind != CalibrationTestSignal::Kind::off) return SoundCheck::calibration;
    if (input.dop.carrierRate > 0) return input.dop.playing ? SoundCheck::dopActive : SoundCheck::dopPaused;
    if (! state.systemPlaybackActive)
    {
        if (state.availableOutputChannels <= 0) return SoundCheck::noDevice;
        if (ports && ports->connected == 0) return SoundCheck::disconnected;
    }
    if (state.liveInputSelected)
    {
        if (input.live.error.isNotEmpty()) return SoundCheck::inputError;
        if (input.live.waitingForInput) return SoundCheck::inputWaiting;
        if (! input.live.active) return SoundCheck::inputStopped;
    }
    else
    {
        if (state.loading) return SoundCheck::loading;
        if (! state.isPlaying)
        {
            if (! input.track) return SoundCheck::noTrack;
            if (! input.track->available) return SoundCheck::unavailableTrack;
            return SoundCheck::idle;
        }
    }

    if (state.volume <= 0.0) return SoundCheck::volumeOff;
    if (state.systemPlaybackActive) return SoundCheck::systemPlayback;
    if (const auto* master = input.console.findChannel ("master"))
    {
        if (master->muted) return SoundCheck::masterMuted;
        if (juce::exactlyEqual (master->faderDb, -60.0f)) return SoundCheck::masterFaderDown;
    }
    if (std::ranges::all_of (mix.getChannelTypes(), [&] (auto type)
    {
        const auto* strip = input.console.findChannel (consoleSpeakerId (type));
        return strip && strip->muted;
    }))
        return SoundCheck::channelsMuted;

    if (! ports) return SoundCheck::unverified;
    if (ports->routedSignal) return SoundCheck::routedSignal;
    if (ports->unroutedSignal) return SoundCheck::unroutedSignal;
    if (isPostMonitor (state.monitorMode) && std::ranges::any_of (state.outputPeakLevels, meterActive))
        return SoundCheck::quietMonitor;
    if (! input.sourceLevels.available) return SoundCheck::unverified;
    return std::ranges::any_of (input.sourceLevels.peaks, meterActive) ? SoundCheck::quietMix : SoundCheck::quietInput;
}

void addSource (Report& path, const Inputs& input)
{
    const auto& state = input.state;
    if (state.liveInputSelected)
    {
        const auto& live = input.live;
        path.title = live.name.isNotEmpty() ? live.name : state.selectedTrackTitle;
        if (input.systemPlayer.isNotEmpty()) path.title << separator << input.systemPlayer;
        if (! live.active || live.waitingForInput)
        {
            path.steps.push_back ({ Stage::source, live.error.isNotEmpty() ? live.error
                : live.waitingForInput ? "Waiting for input" : "Monitoring stopped", Impact::unverified });
            return;
        }
        path.steps.push_back ({ Stage::source, "Live input" + separator + rate (live.sampleRate)
            + separator + juce::String (live.channels) + " ch", Impact::unverified });
    }
    else if (input.track)
    {
        const auto& track = *input.track;
        path.status = input.dop.carrierRate > 0 ? (input.dop.playing ? "Playing" : "Paused")
                    : state.loading ? "Loading" : state.isPlaying ? "Playing"
                    : state.transportIntent == TransportIntent::paused ? "Paused" : "Selected";
        path.title = track.title.isNotEmpty() ? track.title : "Untitled track";
        const auto type = track.source.kind == TrackSource::Kind::webdav ? "WebDAV"
                        : track.source.kind == TrackSource::Kind::catalog ? "Online" : "Local";
        const auto format = buildTrackTechnicalPresentation (track, &state).text;
        path.steps.push_back ({ Stage::source, type + separator + (format.isEmpty() ? "Format unknown" : format),
            track.sampleRate <= 0 || track.channelCount <= 0 ? Impact::unverified : Impact::neutral });
    }
    else
    {
        path.title = "No track loaded";
        path.steps.push_back ({ Stage::source, {}, Impact::unverified });
    }
}

void addPlayback (Report& path, const Inputs& input)
{
    const auto& state = input.state;
    const auto live = state.liveInputSelected;
    const auto& track = input.track;
    auto hz = live ? input.live.sampleRate : hasPlaybackFormat (input) ? state.selectedTrackSampleRate : track->sampleRate;
    if (! live && ! state.loading && (hasPlaybackFormat (input) ? state.selectedTrackFormat : track->formatName) == "E-AC-3 JOC")
    {
        const auto scene = input.monitor.input == Spatial::Input::objects;
        path.steps.push_back ({ Stage::decoding, scene ? "JOC scene" : "Compatible channels", Impact::neutral });
    }
    if (! live && track->bitDepth == 1)
    {
        const auto pcmRate = Dsd::pcmSampleRate (juce::roundToInt (hz));
        path.steps.push_back ({ Stage::decoding, "DSD" + arrow + "PCM" + separator + rate (pcmRate),
                               pcmRate > 0 ? Impact::mayAlterSamples : Impact::unverified });
        hz = pcmRate;
    }
    const auto deviceRate = state.availableOutputChannels > 0 ? state.audioSampleRate : 0.0;
    if (hz <= 0 || deviceRate <= 0)
        path.steps.push_back ({ Stage::conversion, "Rate conversion unverified", Impact::unverified });
    else
    {
        const auto convert = ! juce::approximatelyEqual (hz, deviceRate);
        auto value = rate (hz) + arrow + rate (deviceRate) + separator;
        value += live ? "Clock correction" : ! convert ? "Matched" : state.highQualityResampling ? "High quality" : "Standard";
        path.steps.push_back ({ Stage::conversion, value, processing (live || convert) });
    }

    if (live) return;
    const auto& normalization = input.normalization;
    if (normalization.mode == LoudnessMode::off)
        path.steps.push_back ({ Stage::normalization, "Off" });
    else
    {
        const auto target = (normalization.mode == LoudnessMode::album ? "Album" : "Track")
            + separator + juce::String (normalization.targetLufs, 1) + " LUFS" + separator;
        const auto gain = input.normalizationGain;
        path.steps.push_back ({ Stage::normalization, target + (gain ? gainText (*gain) : "Gain unverified"),
            gain ? processing (! juce::exactlyEqual (*gain, 1.0f)) : Impact::unverified });
    }

}

void addTransform (Report& path, const Inputs& input, const juce::String& transform)
{
    if (input.state.liveInputSelected && input.monitor.input == Spatial::Input::none)
        path.steps.push_back ({ Stage::spatial, "Bypassed" + separator + "Hardware input" });
    else if (input.spatial.bypassed)
        path.steps.push_back ({ Stage::spatial, "Bypassed" });
    else if (! input.state.isPlaying || input.state.loading)
        path.steps.push_back ({ Stage::spatial, "Rendering unverified", Impact::unverified });
    else if (transform.isNotEmpty())
        path.steps.push_back ({ Stage::spatial, transform, Impact::mayAlterSamples });
    else if (input.monitor.input == Spatial::Input::objects)
    {
        const bool native = input.state.monitorMode == MonitorMode::before && ! input.spatial.monitorBypassed
                         && input.monitor.binaural && input.monitor.native;
        path.steps.push_back ({ Stage::spatial, native ? "Object positions" : "Speaker render",
                                native ? Impact::neutral : Impact::mayAlterSamples });
    }
    else
        path.steps.push_back ({ Stage::spatial, "Original" });
}

void addSpeed (Report& path, const Inputs& input)
{
    const auto& fx = input.sourceEffects;
    auto speed = playbackSpeedText (input.state.playbackRate);
    if (fx.enabled) speed = (fx.selected == SourceDeck::vinyl ? "Vinyl" : "Tape") + separator + speed;
    path.steps.push_back ({ Stage::speed, speed, processing (! juce::approximatelyEqual (input.state.playbackRate, 1.0)) });
    if (input.transition.isNotEmpty())
        path.steps.push_back ({ Stage::transition, input.transition, Impact::mayAlterSamples });
}

struct InsertCount
{
    int enabled = 0, bypassed = 0, unavailable = 0;

    void include (const ConsoleChannelState& strip, bool bypassAll, juce::StringArray* names = nullptr)
    {
        for (const auto& slot : strip.inserts.getSlots())
        {
            if (! slot.available) ++unavailable;
            else if (bypassAll || slot.bypassed) ++bypassed;
            else
            {
                ++enabled;
                if (names)
                    names->add (strip.kind == ConsoleChannelKind::master ? slot.pluginName
                                                                         : strip.name + " / " + slot.pluginName);
            }
        }
    }
};

struct ConsoleStages
{
    juce::StringArray pre, effects, mix;
    InsertCount inserts;

    void append (Report& path, Stage preStage, Stage insertStage, Stage mixStage) const
    {
        path.steps.push_back ({ preStage, pre.isEmpty() ? "Unity" : pre.joinIntoString (separator),
                                processing (! pre.isEmpty()) });
        juce::StringArray summary;
        if (inserts.enabled) summary.add (juce::String (inserts.enabled) + " enabled");
        if (inserts.bypassed) summary.add (juce::String (inserts.bypassed) + " bypassed");
        if (inserts.unavailable) summary.add (juce::String (inserts.unavailable) + " unavailable");
        if (! effects.isEmpty()) summary.add (effects.joinIntoString (", "));
        path.steps.push_back ({ insertStage, summary.isEmpty() ? "None" : summary.joinIntoString (separator),
                                processing (inserts.enabled > 0) });
        path.steps.push_back ({ mixStage, mix.isEmpty() ? "Unity" : mix.joinIntoString (separator),
                                processing (! mix.isEmpty()) });
    }
};

void addConsole (Report& path, const Inputs& input, const juce::AudioChannelSet& layout, bool renderedToStereo)
{
    const auto mix = input.state.outputLayout;
    const auto channels = input.state.liveInputSelected ? input.live.channels
        : hasPlaybackFormat (input) ? input.state.selectedTrackChannelCount : input.track ? input.track->channelCount : 0;
    auto mapping = outputLayoutDisplayName (mix) + " (" + juce::String (layout.size()) + " ch)";
    if (! renderedToStereo)
    {
        if (input.monitor.input == Spatial::Input::objects) mapping = "Objects" + arrow + mapping;
        else if (channels > 0) mapping = juce::String (channels) + " ch" + arrow + mapping;
    }
    path.steps.push_back ({ Stage::channels, mapping, renderedToStereo ? Impact::neutral : channels <= 0 ? Impact::unverified
        : processing (input.monitor.input == Spatial::Input::objects || channels != layout.size() || mix == OutputLayout::dualMono) });

    ConsoleStages channelsAndBuses, master;
    for (const auto& strip : input.console.channels)
    {
        if (strip.kind == ConsoleChannelKind::speaker && layout.getChannelIndexForType (strip.speaker) < 0) continue;
        const auto bus = strip.kind == ConsoleChannelKind::master;
        auto& stages = bus ? master : channelsAndBuses;
        if (! juce::exactlyEqual (strip.trimDb, 0.0f)) stages.pre.addIfNotAlreadyThere ("Trim");
        if (strip.polarityInverted) stages.pre.addIfNotAlreadyThere ("Polarity");
        stages.inserts.include (strip, input.state.allEffectsBypassed, &stages.effects);
        auto& details = stages.mix;
        if (eqActive (strip.equalizer)) details.addIfNotAlreadyThere ("EQ");
        if (! juce::exactlyEqual (strip.faderDb, 0.0f))
            details.addIfNotAlreadyThere (bus ? juce::String (strip.faderDb, 1) + " dB" : "Fader");
        if (strip.muted) details.addIfNotAlreadyThere ("Mute");
        if (strip.solo) details.addIfNotAlreadyThere ("Solo");
        if (! bus && (strip.outputRoute.targetChannelId != "master" || ! juce::exactlyEqual (strip.outputRoute.pan, 0.f)
                     || strip.outputRoute.targetSlot != -1
                     || strip.outputRoute.targetRightSlot != -1))
            details.addIfNotAlreadyThere ("Routing");
        for (const auto& send : strip.sends)
            if (send.enabled && send.gainDb > -60.0f) details.addIfNotAlreadyThere ("Sends");
    }
    channelsAndBuses.append (path, Stage::channelPre, Stage::inserts, Stage::strips);
    master.append (path, Stage::masterPre, Stage::masterInserts, Stage::master);

    const auto& match = input.comparison;
    if (match.enabled)
    {
        const auto db = input.state.allEffectsBypassed ? match.dryGainDb : match.wetGainDb;
        path.steps.push_back ({ Stage::comparison, match.matched ? juce::String (db, 2) + " dB"
            : match.interrupted ? "Interrupted" : "Measuring", processing (match.matched && ! juce::exactlyEqual (db, 0.0)) });
    }
}

void addVolume (Report& path, const Inputs& input)
{
    auto volume = gainText (input.state.volume);
    const auto engine = ! input.state.systemPlaybackActive;
    const auto mono = engine && input.mono && getChannelCount (input.state.deviceOutputLayout) > 1;
    if (engine && input.dim) volume += separator + "Dim -20 dB";
    if (mono) volume += separator + "Mono";
    path.steps.push_back ({ Stage::volume, volume,
        processing (! juce::exactlyEqual (input.state.volume, 1.0) || (engine && input.dim) || mono) });
}

Step correction (const Inputs& input, const juce::AudioChannelSet& layout)
{
    if (input.state.monitorMode != MonitorMode::speakers)
    {
        const auto& eq = input.headphoneEq;
        const auto active = std::ranges::count_if (eq.bands, &OutputEqBand::isActive);
        return { Stage::headphoneEq, eq.bypassed ? "Bypassed" : active == 0 ? "Flat"
            : juce::String (active) + (active == 1 ? " active band" : " active bands"), processing (! eq.bypassed && active > 0) };
    }
    juce::StringArray calibration;
    for (const auto& c : input.calibration)
    {
        if (layout.getChannelIndexForType (c.channel) < 0) continue;
        if (! juce::exactlyEqual (c.trimDb, 0.0f)) calibration.addIfNotAlreadyThere ("Trim");
        if (c.delayMs > 0.0) calibration.addIfNotAlreadyThere ("Delay");
        if (c.inverted) calibration.addIfNotAlreadyThere ("Polarity");
        if (eqActive (c.equalizer)) calibration.addIfNotAlreadyThere ("EQ");
    }
    return { Stage::calibration, calibration.isEmpty() ? "Flat" : calibration.joinIntoString (separator),
             processing (! calibration.isEmpty()) };
}
}

Overview overview (const Inputs& input, const SourceMonitorReadings& levels, int activeObjects)
{
    const auto& state = input.state;
    const auto& monitor = input.monitor;
    const bool live = state.liveInputSelected;
    const bool loaded = live || state.selectedTrackId.isNotEmpty();
    const bool scene = monitor.input == Spatial::Input::objects;
    const auto layout = toAudioChannelSet (state.outputLayout);
    const auto mix = outputLayoutDisplayName (state.outputLayout);
    const auto out = outputLayoutDisplayName (state.deviceOutputLayout);
    Overview path;
    path.listeningFormat = OutputStageComponent::deviceFormat (state);
    const auto hz = live ? input.live.sampleRate : state.selectedTrackSampleRate;
    if (loaded)
    {
        path.source.name = live ? state.selectedTrackTitle : scene ? "E-AC-3 JOC" : state.selectedTrackFormat;
        if (path.source.name.isEmpty()) path.source.name = live ? "Live input" : "Source";
        if (scene && ! live) path.source.compact = "JOC";
        path.source.detail = state.loading ? "Loading" : live && ! input.live.active ? "Stopped"
                           : live && input.live.waitingForInput ? "Waiting" : hz > 0 ? rate (hz) : "Source";
    }
    path.device.name = state.availableOutputChannels > 0 && state.audioDeviceName.isNotEmpty()
        ? state.audioDeviceName : juce::String ("No device");
    path.device.detail = state.availableOutputChannels > 0 ? rate (state.audioSampleRate) : "Offline";
    if (state.availableOutputChannels > 0 && state.monitorMode != MonitorMode::speakers)
        path.device.detail = out + separator + path.device.detail;
    if (input.dop.carrierRate > 0)
    {
        path.monitor = { "DoP", "DSD" };
        path.device = { input.dopDevice.isNotEmpty() ? input.dopDevice : "USB DAC", rate (input.dop.carrierRate) };
        return path;
    }
    if (state.systemPlaybackActive)
    {
        path.monitor = { "System playback", "App bypassed" };
        path.device = { "System output", "Unverified" };
        return path;
    }

    const auto eq = correction (input, layout);
    if (eq.impact == Impact::mayAlterSamples)
        path.correction = eq.stage == Stage::headphoneEq ? Caption { "Headphone EQ", "Active", "EQ" }
                                                        : Caption { "Calibration", "Active", "Cal." };
    if (input.testSignal.kind != CalibrationTestSignal::Kind::off)
    {
        path.source = { "Calibration test", juce::AudioChannelSet::getAbbreviatedChannelTypeName (input.testSignal.channel)
            + separator + (input.testSignal.kind == CalibrationTestSignal::Kind::sine ? "Sine" : "Pink noise") };
        return path;
    }

    const auto rendering = OutputStageComponent::rendering (state, monitor, input.spatial);
    auto transform = rendering.transform;
    if (loaded && ! state.loading)
    {
        const auto count = levels.available ? (levels.discreteChannels > 0 ? levels.discreteChannels : getChannelCount (levels.layout))
                                            : live ? input.live.channels : state.selectedTrackChannelCount;
        path.input.name = levels.available && ! levels.discreteChannels ? outputLayoutDisplayName (levels.layout)
                        : count > 0 ? juce::String (count) + " ch" : "Input";
        if (scene)
        {
            path.input.name += " base";
            path.input.detail = activeObjects < 0 ? "Object scene"
                              : juce::String (activeObjects) + (activeObjects == 1 ? " object" : " objects");
        }
        else
            path.input.detail = state.selectedTrackFormat == "E-AC-3 JOC" ? "Compatible" : "Input";
        const bool hardware = live && monitor.input == Spatial::Input::none;
        if (input.spatial.bypassed && ! hardware)
        {
            path.scene = { sceneBypassText, "Source positioning and upmix are off", std::nullopt, true };
            transform = path.scene.name;
        }
        else if (transform.isNotEmpty())
            path.scene = { transform, "Scene" };
        else if (! scene && ! hardware && state.isPlaying && !(state.monitorMode == MonitorMode::before && rendering.binaural))
        {
            if (count > layout.size())
            {
                path.scene = { "Downmix", "Scene" };
                transform = path.input.name;
            }
            else if (count > 0 && count < layout.size())
                path.scene = { "Original", "Scene", "" };
        }
    }

    InsertCount fx;
    for (const auto& strip : input.console.channels)
        if (strip.kind != ConsoleChannelKind::speaker || layout.getChannelIndexForType (strip.speaker) >= 0)
            fx.include (strip, state.allEffectsBypassed);
    const auto total = fx.enabled + fx.bypassed + fx.unavailable;
    path.mix = { mix + " mix", {}, mix };
    if (fx.enabled && fx.enabled < total)
        path.mix.detail = juce::String (fx.enabled) + "/" + juce::String (total) + " inserts";
    else if (fx.enabled)
        path.mix.detail = juce::String (fx.enabled) + (fx.enabled == 1 ? " insert" : " inserts");
    else
        path.mix.detail = fx.unavailable ? "FX unavailable" : fx.bypassed ? "FX bypassed" : "No inserts";
    path.beforeMix = state.monitorMode == MonitorMode::before;
    if (state.monitorMode == MonitorMode::speakers)
        path.monitor = { "Direct", out + " out" };
    else
    {
        path.monitor.bypassed = input.spatial.monitorBypassed;
        if (path.monitor.bypassed)
        {
            path.monitor.name = monitorBypassText;
            path.monitor.detail = layout.size() > 2 ? "Stereo downmix from Master" : "Headphone rendering is off";
        }
        else
        {
            path.monitor.name = rendering.monitor;
            path.monitor.detail = path.beforeMix ? "Feeds stereo mixer" : "From Master";
            if (! path.beforeMix)
                path.monitor.compact = state.monitorMode == MonitorMode::apple ? "Apple" : "HRTF";
        }
    }
    if (state.isPlaying && ! state.loading && path.listeningFormat.isNotEmpty())
    {
        juce::StringArray stages;
        if (transform.isNotEmpty()) stages.add (transform);
        if (path.beforeMix) stages.add (path.monitor.name);
        stages.add (path.mix.name);
        if (! path.beforeMix) stages.add (path.monitor.bypassed ? rendering.monitor : path.monitor.name);
        if (path.correction.name.isNotEmpty()) stages.add (path.correction.name);
        path.listeningFormat = rate (state.audioSampleRate) + separator + stages.joinIntoString (arrow);
    }
    return path;
}

bool canUseDop (const PlayerViewState& state, const TrackItem* track)
{
    return track && ! state.liveInputSelected && ! state.systemPlaybackActive && ! state.loading
        && track->id == state.selectedTrackId && track->available && ! track->source.isRemote()
        && ! track->cueRange && track->file.hasFileExtension ("dsf;dff") && track->channelCount == 2
        && track->bitDepth == 1 && Dsd::pcmSampleRate (juce::roundToInt (track->sampleRate)) == 88200;
}

Report describe (const Inputs& input)
{
    Report path;
    const auto& state = input.state;
    const auto mix = toAudioChannelSet (state.outputLayout);
    const auto testing = input.testSignal.kind != CalibrationTestSignal::Kind::off;
    const auto ports = inspectPorts (input);
    path.sound = checkSound (input, mix, ports);
    if (testing)
    {
        path.title = "Calibration test";
        path.steps.push_back ({ Stage::source, juce::AudioChannelSet::getAbbreviatedChannelTypeName (input.testSignal.channel)
            + separator + (input.testSignal.kind == CalibrationTestSignal::Kind::sine ? "Sine" : "Pink noise")
            + separator + juce::String (input.testSignal.levelDbFS, 1) + " dBFS", Impact::mayAlterSamples });
    }
    else
    {
        addSource (path, input);
        if (input.dop.carrierRate > 0)
        {
            path.steps.push_back ({ Stage::dop, rate (input.dop.carrierRate) + separator + "24-bit stereo carrier" });
            path.steps.push_back ({ Stage::master, "All Moonwake DSP bypassed" });
            path.steps.push_back ({ Stage::volume, "Hardware volume only", Impact::unverified });
            path.deviceName = input.dopDevice.isNotEmpty() ? input.dopDevice : "USB DAC";
            path.steps.push_back ({ Stage::device, input.dop.playing ? "Exclusive USB" : "Paused", Impact::unverified });
            return path;
        }
        if (state.systemPlaybackActive)
        {
            path.steps.push_back ({ Stage::systemPlayback, "Moonwake processing bypassed", Impact::unverified });
            addVolume (path, input);
            path.deviceName = state.audioDeviceName.isEmpty() ? "System output" : state.audioDeviceName;
            path.steps.push_back ({ Stage::device, "Format unverified", Impact::unverified });
            return path;
        }
        const auto rendering = OutputStageComponent::rendering (state, input.monitor, input.spatial);
        const bool source = state.liveInputSelected ? input.live.active && ! input.live.waitingForInput : input.track != nullptr;
        if (source)
        {
            addPlayback (path, input);
            addTransform (path, input, rendering.transform);
        }
        const bool before = state.monitorMode == MonitorMode::before;
        if (before)
        {
            const bool pending = ! input.spatial.monitorBypassed && (! source || ! state.isPlaying || state.loading);
            path.steps.push_back ({ Stage::monitoring, (pending ? juce::String ("Unverified") : rendering.monitor) + separator + "Into stereo mixer",
                                    pending ? Impact::unverified : processing (rendering.binaural) });
        }
        if (source && ! state.liveInputSelected) addSpeed (path, input);
        addConsole (path, input, mix, before && rendering.binaural);
        if (! before)
        {
            const auto after = isPostMonitor (state.monitorMode);
            path.steps.push_back ({ Stage::monitoring, after ? "From Master" + separator + rendering.monitor : rendering.monitor,
                                    processing (rendering.binaural || (after && mix.size() != 2)) });
        }
        addVolume (path, input);
    }

    if (input.state.monitorMode != MonitorMode::speakers) path.steps.push_back ({ Stage::calibration, "Bypassed" });
    path.steps.push_back (correction (input, mix));
    if (ports)
    {
        const auto count = getChannelCount (state.deviceOutputLayout);
        auto routes = juce::String (ports->connected) + " of " + juce::String (count) + " connected";
        if (ports->remapped) routes += separator + "Remapped";
        path.steps.push_back ({ Stage::routing, routes, processing (ports->remapped || ports->connected < count) });
    }
    if (state.sampleRatePolicyStatus.isNotEmpty())
        path.steps.push_back ({ Stage::ratePolicy, state.sampleRatePolicyStatus });
    if (state.availableOutputChannels <= 0 || state.audioDeviceName.isEmpty())
    {
        path.deviceName = "No output device";
        path.steps.push_back ({ Stage::device, {}, Impact::unverified });
    }
    else
    {
        path.deviceName = state.audioDeviceName;
        auto device = rate (state.audioSampleRate) + separator + outputLayoutDisplayName (state.deviceOutputLayout)
            + separator + (input.device && input.device->exclusiveOutputActive ? "Exclusive" : "Shared");
        if (state.audioBufferSize > 0) device += separator + juce::String (state.audioBufferSize) + " frames";
        path.steps.push_back ({ Stage::device, device, Impact::unverified });
    }
    return path;
}
}
