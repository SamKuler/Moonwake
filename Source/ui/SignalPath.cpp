#include "i18n/NumberFormat.h"
#include "SignalPath.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"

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
    return hz > 0 ? I18n::sampleRateText (hz)
                  : I18n::tr ("studio.unknownRate");
}

juce::String gainText (double gain)
{
    return gain > 0.0 ? I18n::decimal (juce::Decibels::gainToDecibels (gain), 2) + " dB" : I18n::tr ("studio.muted");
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
            path.steps.push_back ({ Stage::source, live.error.isNotEmpty() ? I18n::diagnostic (live.error)
                : live.waitingForInput ? I18n::tr ("studio.waitingForInput") : I18n::tr ("studio.monitoringStopped"), Impact::unverified });
            return;
        }
        path.steps.push_back ({ Stage::source, I18n::tr ("studio.liveInput") + separator + rate (live.sampleRate)
            + separator + juce::String (live.channels) + I18n::tr ("studio.channelAbbr"), Impact::unverified });
    }
    else if (input.track)
    {
        const auto& track = *input.track;
        path.status = input.dop.carrierRate > 0 ? (input.dop.playing ? I18n::tr ("studio.playing") : I18n::tr ("studio.paused"))
                    : state.loading ? I18n::tr ("studio.loadingStatus") : state.isPlaying ? I18n::tr ("studio.playing")
                    : state.transportIntent == TransportIntent::paused ? I18n::tr ("studio.paused") : I18n::tr ("studio.selected");
        path.title = track.title.isNotEmpty() ? track.title : I18n::tr ("studio.untitledTrack");
        const auto type = track.source.kind == TrackSource::Kind::webdav ? "WebDAV"
                        : track.source.kind == TrackSource::Kind::catalog ? I18n::tr ("studio.online") : I18n::tr ("studio.local");
        const auto format = buildTrackTechnicalPresentation (track, &state).text;
        path.steps.push_back ({ Stage::source, type + separator + (format.isEmpty() ? I18n::tr ("studio.formatUnknown") : format),
            track.sampleRate <= 0 || track.channelCount <= 0 ? Impact::unverified : Impact::neutral });
    }
    else
    {
        path.title = I18n::tr ("studio.noTrackLoaded");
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
        path.steps.push_back ({ Stage::decoding, scene ? I18n::tr ("studio.jocScene") : I18n::tr ("studio.compatibleChannels"), Impact::neutral });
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
        path.steps.push_back ({ Stage::conversion, I18n::tr ("studio.rateConversionUnverified"), Impact::unverified });
    else
    {
        const auto convert = ! juce::approximatelyEqual (hz, deviceRate);
        auto value = rate (hz) + arrow + rate (deviceRate) + separator;
        value += live ? I18n::tr ("studio.clockCorrection") : ! convert ? I18n::tr ("studio.matched") : state.highQualityResampling ? I18n::tr ("studio.highQuality") : I18n::tr ("studio.standard");
        path.steps.push_back ({ Stage::conversion, value, processing (live || convert) });
    }

    if (live) return;
    const auto& normalization = input.normalization;
    if (normalization.mode == LoudnessMode::off)
        path.steps.push_back ({ Stage::normalization, I18n::tr ("studio.off") });
    else
    {
        const auto target = (normalization.mode == LoudnessMode::album ? I18n::tr ("studio.album") : I18n::tr ("studio.track"))
            + separator + I18n::decimal (normalization.targetLufs, 1) + " LUFS" + separator;
        const auto gain = input.normalizationGain;
        path.steps.push_back ({ Stage::normalization, target + (gain ? gainText (*gain) : I18n::tr ("studio.gainUnverified")),
            gain ? processing (! juce::exactlyEqual (*gain, 1.0f)) : Impact::unverified });
    }

}

void addTransform (Report& path, const Inputs& input, const juce::String& transform)
{
    if (input.state.liveInputSelected && input.monitor.input == Spatial::Input::none)
        path.steps.push_back ({ Stage::spatial, I18n::tr ("studio.bypassed") + separator + I18n::tr ("studio.hardwareInput") });
    else if (input.spatial.bypassed)
        path.steps.push_back ({ Stage::spatial, I18n::tr ("studio.bypassed") });
    else if (! input.state.isPlaying || input.state.loading)
        path.steps.push_back ({ Stage::spatial, I18n::tr ("studio.renderingUnverified"), Impact::unverified });
    else if (transform.isNotEmpty())
        path.steps.push_back ({ Stage::spatial, transform, Impact::mayAlterSamples });
    else if (input.monitor.input == Spatial::Input::objects)
    {
        const bool native = input.state.monitorMode == MonitorMode::before && ! input.spatial.monitorBypassed
                         && input.monitor.binaural && input.monitor.native;
        path.steps.push_back ({ Stage::spatial, native ? I18n::tr ("studio.objectPositions") : I18n::tr ("studio.speakerRender"),
                                native ? Impact::neutral : Impact::mayAlterSamples });
    }
    else
        path.steps.push_back ({ Stage::spatial, I18n::tr ("studio.original") });
}

void addSpeed (Report& path, const Inputs& input)
{
    const auto& fx = input.sourceEffects;
    auto speed = playbackSpeedText (input.state.playbackRate);
    if (fx.enabled) speed = (fx.selected == SourceDeck::vinyl ? I18n::tr ("studio.vinyl") : I18n::tr ("studio.tape")) + separator + speed;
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
        path.steps.push_back ({ preStage, pre.isEmpty() ? I18n::tr ("studio.unity") : pre.joinIntoString (separator),
                                processing (! pre.isEmpty()) });
        juce::StringArray summary;
        if (inserts.enabled) summary.add (I18n::format ("studio.enabledCount", {{ "count", juce::String (inserts.enabled) }}));
        if (inserts.bypassed) summary.add (I18n::format ("studio.bypassedCount", {{ "count", juce::String (inserts.bypassed) }}));
        if (inserts.unavailable) summary.add (I18n::format ("studio.unavailableCount", {{ "count", juce::String (inserts.unavailable) }}));
        if (! effects.isEmpty()) summary.add (effects.joinIntoString (", "));
        path.steps.push_back ({ insertStage, summary.isEmpty() ? I18n::tr ("studio.none") : summary.joinIntoString (separator),
                                processing (inserts.enabled > 0) });
        path.steps.push_back ({ mixStage, mix.isEmpty() ? I18n::tr ("studio.unity") : mix.joinIntoString (separator),
                                processing (! mix.isEmpty()) });
    }
};

void addConsole (Report& path, const Inputs& input, const juce::AudioChannelSet& layout, bool renderedToStereo)
{
    const auto mix = input.state.outputLayout;
    const auto channels = input.state.liveInputSelected ? input.live.channels
        : hasPlaybackFormat (input) ? input.state.selectedTrackChannelCount : input.track ? input.track->channelCount : 0;
    auto mapping = localisedOutputLayoutName (mix) + " (" + juce::String (layout.size()) + I18n::tr ("studio.chSuffix");
    if (! renderedToStereo)
    {
        if (input.monitor.input == Spatial::Input::objects) mapping = I18n::tr ("studio.objects") + arrow + mapping;
        else if (channels > 0) mapping = juce::String (channels) + I18n::tr ("studio.channelAbbr") + arrow + mapping;
    }
    path.steps.push_back ({ Stage::channels, mapping, renderedToStereo ? Impact::neutral : channels <= 0 ? Impact::unverified
        : processing (input.monitor.input == Spatial::Input::objects || channels != layout.size() || mix == OutputLayout::dualMono) });

    ConsoleStages channelsAndBuses, master;
    for (const auto& strip : input.console.channels)
    {
        if (strip.kind == ConsoleChannelKind::speaker && layout.getChannelIndexForType (strip.speaker) < 0) continue;
        const auto bus = strip.kind == ConsoleChannelKind::master;
        auto& stages = bus ? master : channelsAndBuses;
        if (! juce::exactlyEqual (strip.trimDb, 0.0f)) stages.pre.addIfNotAlreadyThere (I18n::tr ("studio.trim"));
        if (strip.polarityInverted) stages.pre.addIfNotAlreadyThere (I18n::tr ("studio.polarity"));
        stages.inserts.include (strip, input.state.allEffectsBypassed, &stages.effects);
        auto& details = stages.mix;
        if (eqActive (strip.equalizer)) details.addIfNotAlreadyThere ("EQ");
        if (! juce::exactlyEqual (strip.faderDb, 0.0f))
            details.addIfNotAlreadyThere (bus ? I18n::decimal (strip.faderDb, 1) + " dB" : I18n::tr ("studio.fader"));
        if (strip.muted) details.addIfNotAlreadyThere (I18n::tr ("studio.muteLabel"));
        if (strip.solo) details.addIfNotAlreadyThere (I18n::tr ("studio.soloLabel"));
        if (! bus && (strip.outputRoute.targetChannelId != "master" || ! juce::exactlyEqual (strip.outputRoute.pan, 0.f)
                     || strip.outputRoute.targetSlot != -1
                     || strip.outputRoute.targetRightSlot != -1))
            details.addIfNotAlreadyThere (I18n::tr ("studio.routing"));
        for (const auto& send : strip.sends)
            if (send.enabled && send.gainDb > -60.0f) details.addIfNotAlreadyThere (I18n::tr ("studio.sends"));
    }
    channelsAndBuses.append (path, Stage::channelPre, Stage::inserts, Stage::strips);
    master.append (path, Stage::masterPre, Stage::masterInserts, Stage::master);

    const auto& match = input.comparison;
    if (match.enabled)
    {
        const auto db = input.state.allEffectsBypassed ? match.dryGainDb : match.wetGainDb;
        path.steps.push_back ({ Stage::comparison, match.matched ? I18n::decimal (db, 2) + " dB"
            : match.interrupted ? I18n::tr ("studio.interruptedLabel") : I18n::tr ("studio.measuringLabel"), processing (match.matched && ! juce::exactlyEqual (db, 0.0)) });
    }
}

void addVolume (Report& path, const Inputs& input)
{
    auto volume = gainText (input.state.volume);
    const auto engine = ! input.state.systemPlaybackActive;
    const auto mono = engine && input.mono && getChannelCount (input.state.deviceOutputLayout) > 1;
    if (engine && input.dim) volume += separator + I18n::tr ("studio.dim20Db");
    if (mono) volume += separator + I18n::tr ("studio.mono");
    path.steps.push_back ({ Stage::volume, volume,
        processing (! juce::exactlyEqual (input.state.volume, 1.0) || (engine && input.dim) || mono) });
}

Step correction (const Inputs& input, const juce::AudioChannelSet& layout)
{
    if (input.state.monitorMode != MonitorMode::speakers)
    {
        const auto& eq = input.headphoneEq;
        const auto active = std::ranges::count_if (eq.bands, &OutputEqBand::isActive);
        return { Stage::headphoneEq, eq.bypassed ? I18n::tr ("studio.bypassed") : active == 0 ? I18n::tr ("studio.flat")
            : juce::String (active) + (active == 1 ? I18n::tr ("studio.activeBand") : I18n::tr ("studio.activeBandsCount")), processing (! eq.bypassed && active > 0) };
    }
    juce::StringArray calibration;
    for (const auto& c : input.calibration)
    {
        if (layout.getChannelIndexForType (c.channel) < 0) continue;
        if (! juce::exactlyEqual (c.trimDb, 0.0f)) calibration.addIfNotAlreadyThere (I18n::tr ("studio.trim"));
        if (c.delayMs > 0.0) calibration.addIfNotAlreadyThere (I18n::tr ("studio.delay"));
        if (c.inverted) calibration.addIfNotAlreadyThere (I18n::tr ("studio.polarity"));
        if (eqActive (c.equalizer)) calibration.addIfNotAlreadyThere ("EQ");
    }
    return { Stage::calibration, calibration.isEmpty() ? I18n::tr ("studio.flat") : calibration.joinIntoString (separator),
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
    const auto mix = localisedOutputLayoutName (state.outputLayout);
    const auto out = localisedOutputLayoutName (state.deviceOutputLayout);
    Overview path;
    path.listeningFormat = OutputStageComponent::deviceFormat (state);
    const auto hz = live ? input.live.sampleRate : state.selectedTrackSampleRate;
    if (loaded)
    {
        path.source.name = live ? state.selectedTrackTitle : scene ? "E-AC-3 JOC" : state.selectedTrackFormat;
        if (path.source.name.isEmpty()) path.source.name = live ? I18n::tr ("studio.liveInput") : I18n::tr ("studio.source");
        if (scene && ! live) path.source.compact = "JOC";
        path.source.detail = state.loading ? I18n::tr ("studio.loadingStatus") : live && ! input.live.active ? I18n::tr ("studio.stopped")
                           : live && input.live.waitingForInput ? I18n::tr ("studio.waiting") : hz > 0 ? rate (hz) : I18n::tr ("studio.source");
    }
    path.device.name = state.availableOutputChannels > 0 && state.audioDeviceName.isNotEmpty()
        ? state.audioDeviceName : I18n::tr ("studio.noDevice");
    path.device.detail = state.availableOutputChannels > 0 ? rate (state.audioSampleRate) : I18n::tr ("studio.offline");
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
        path.monitor = { I18n::tr ("studio.systemPlayback"), I18n::tr ("studio.appBypassed") };
        path.device = { I18n::tr ("studio.systemOutput"), I18n::tr ("studio.unverified") };
        return path;
    }

    const auto eq = correction (input, layout);
    if (eq.impact == Impact::mayAlterSamples)
        path.correction = eq.stage == Stage::headphoneEq ? Caption { I18n::tr ("studio.headphoneEq"), I18n::tr ("studio.active"), "EQ" }
                                                        : Caption { I18n::tr ("studio.calibration"), I18n::tr ("studio.active"), I18n::tr ("studio.cal") };
    if (input.testSignal.kind != CalibrationTestSignal::Kind::off)
    {
        path.source = { I18n::tr ("studio.calibrationTest"), juce::AudioChannelSet::getAbbreviatedChannelTypeName (input.testSignal.channel)
            + separator + (input.testSignal.kind == CalibrationTestSignal::Kind::sine ? I18n::tr ("studio.sine") : I18n::tr ("studio.pinkNoise")) };
        return path;
    }

    const auto rendering = OutputStageComponent::rendering (state, monitor, input.spatial);
    auto transform = rendering.transform;
    if (loaded && ! state.loading)
    {
        const auto count = levels.available ? (levels.discreteChannels > 0 ? levels.discreteChannels : getChannelCount (levels.layout))
                                            : live ? input.live.channels : state.selectedTrackChannelCount;
        path.input.name = levels.available && ! levels.discreteChannels ? localisedOutputLayoutName (levels.layout)
                        : count > 0 ? juce::String (count) + I18n::tr ("studio.channelAbbr") : I18n::tr ("studio.input");
        if (scene)
        {
            path.input.name += I18n::tr ("studio.base");
            path.input.detail = activeObjects < 0 ? I18n::tr ("studio.objectScene")
                              : juce::String (activeObjects) + (activeObjects == 1 ? I18n::tr ("studio.objectUnit") : I18n::tr ("studio.objectsUnit"));
        }
        else
            path.input.detail = state.selectedTrackFormat == "E-AC-3 JOC" ? I18n::tr ("studio.compatible") : I18n::tr ("studio.input");
        const bool hardware = live && monitor.input == Spatial::Input::none;
        if (input.spatial.bypassed && ! hardware)
        {
            path.scene = { sceneBypassText(), I18n::tr ("studio.sourcePositioningAndUpmixAreOff"), std::nullopt, true };
            transform = path.scene.name;
        }
        else if (transform.isNotEmpty())
            path.scene = { transform, I18n::tr ("studio.scene") };
        else if (! scene && ! hardware && state.isPlaying && !(state.monitorMode == MonitorMode::before && rendering.binaural))
        {
            if (count > layout.size())
            {
                path.scene = { I18n::tr ("studio.downmix"), I18n::tr ("studio.scene") };
                transform = path.input.name;
            }
            else if (count > 0 && count < layout.size())
                path.scene = { I18n::tr ("studio.original"), I18n::tr ("studio.scene"), "" };
        }
    }

    InsertCount fx;
    for (const auto& strip : input.console.channels)
        if (strip.kind != ConsoleChannelKind::speaker || layout.getChannelIndexForType (strip.speaker) >= 0)
            fx.include (strip, state.allEffectsBypassed);
    const auto total = fx.enabled + fx.bypassed + fx.unavailable;
    path.mix = { mix + I18n::tr ("studio.mixSuffix"), {}, mix };
    if (fx.enabled && fx.enabled < total)
        path.mix.detail = juce::String (fx.enabled) + "/" + juce::String (total) + I18n::tr ("studio.insertsUnit");
    else if (fx.enabled)
        path.mix.detail = juce::String (fx.enabled) + (fx.enabled == 1 ? I18n::tr ("studio.insertUnit") : I18n::tr ("studio.insertsUnit"));
    else
        path.mix.detail = fx.unavailable ? I18n::tr ("studio.fxUnavailable") : fx.bypassed ? I18n::tr ("studio.fxBypassed") : I18n::tr ("studio.noInserts");
    path.beforeMix = state.monitorMode == MonitorMode::before;
    if (state.monitorMode == MonitorMode::speakers)
        path.monitor = { I18n::tr ("studio.direct"), out + I18n::tr ("studio.outUnit") };
    else
    {
        path.monitor.bypassed = input.spatial.monitorBypassed;
        if (path.monitor.bypassed)
        {
            path.monitor.name = monitorBypassText();
            path.monitor.detail = layout.size() > 2 ? I18n::tr ("studio.stereoDownmixFromMaster") : I18n::tr ("studio.headphoneRenderingIsOff");
        }
        else
        {
            path.monitor.name = rendering.monitor;
            path.monitor.detail = path.beforeMix ? I18n::tr ("studio.feedsStereoMixer") : I18n::tr ("studio.fromMaster");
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
        path.title = I18n::tr ("studio.calibrationTest");
        path.steps.push_back ({ Stage::source, juce::AudioChannelSet::getAbbreviatedChannelTypeName (input.testSignal.channel)
            + separator + (input.testSignal.kind == CalibrationTestSignal::Kind::sine ? I18n::tr ("studio.sine") : I18n::tr ("studio.pinkNoise"))
            + separator + I18n::decimal (input.testSignal.levelDbFS, 1) + " dBFS", Impact::mayAlterSamples });
    }
    else
    {
        addSource (path, input);
        if (input.dop.carrierRate > 0)
        {
            path.steps.push_back ({ Stage::dop, rate (input.dop.carrierRate) + separator + I18n::tr ("studio.24BitStereoCarrier") });
            path.steps.push_back ({ Stage::master, I18n::tr ("studio.allMoonwakeDspBypassed") });
            path.steps.push_back ({ Stage::volume, I18n::tr ("studio.hardwareVolumeOnly"), Impact::unverified });
            path.deviceName = input.dopDevice.isNotEmpty() ? input.dopDevice : "USB DAC";
            path.steps.push_back ({ Stage::device, input.dop.playing ? I18n::tr ("studio.exclusiveUsb") : I18n::tr ("studio.paused"), Impact::unverified });
            return path;
        }
        if (state.systemPlaybackActive)
        {
            path.steps.push_back ({ Stage::systemPlayback, I18n::tr ("studio.moonwakeProcessingBypassed"), Impact::unverified });
            addVolume (path, input);
            path.deviceName = state.audioDeviceName.isEmpty() ? I18n::tr ("studio.systemOutput") : state.audioDeviceName;
            path.steps.push_back ({ Stage::device, I18n::tr ("studio.formatUnverified"), Impact::unverified });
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
            path.steps.push_back ({ Stage::monitoring, (pending ? I18n::tr ("studio.unverified") : rendering.monitor) + separator + I18n::tr ("studio.intoStereoMixer"),
                                    pending ? Impact::unverified : processing (rendering.binaural) });
        }
        if (source && ! state.liveInputSelected) addSpeed (path, input);
        addConsole (path, input, mix, before && rendering.binaural);
        if (! before)
        {
            const auto after = isPostMonitor (state.monitorMode);
            path.steps.push_back ({ Stage::monitoring, after ? I18n::tr ("studio.fromMaster") + separator + rendering.monitor : rendering.monitor,
                                    processing (rendering.binaural || (after && mix.size() != 2)) });
        }
        addVolume (path, input);
    }

    if (input.state.monitorMode != MonitorMode::speakers) path.steps.push_back ({ Stage::calibration, I18n::tr ("studio.bypassed") });
    path.steps.push_back (correction (input, mix));
    if (ports)
    {
        const auto count = getChannelCount (state.deviceOutputLayout);
        auto routes = I18n::format ("studio.connectedOutputs",
                                   {{ "connected", juce::String (ports->connected) }, { "total", juce::String (count) }});
        if (ports->remapped) routes += separator + I18n::tr ("studio.remapped");
        path.steps.push_back ({ Stage::routing, routes, processing (ports->remapped || ports->connected < count) });
    }
    if (state.sampleRatePolicyStatus.isNotEmpty())
        path.steps.push_back ({ Stage::ratePolicy, state.sampleRatePolicyStatus });
    if (state.availableOutputChannels <= 0 || state.audioDeviceName.isEmpty())
    {
        path.deviceName = I18n::tr ("studio.noOutputDevice");
        path.steps.push_back ({ Stage::device, {}, Impact::unverified });
    }
    else
    {
        path.deviceName = state.audioDeviceName;
        auto device = rate (state.audioSampleRate) + separator + localisedOutputLayoutName (state.deviceOutputLayout)
            + separator + (input.device && input.device->exclusiveOutputActive ? I18n::tr ("studio.exclusive") : I18n::tr ("studio.shared"));
        if (state.audioBufferSize > 0) device += separator + juce::String (state.audioBufferSize) + I18n::tr ("studio.framesSuffix");
        path.steps.push_back ({ Stage::device, device, Impact::unverified });
    }
    return path;
}
}
