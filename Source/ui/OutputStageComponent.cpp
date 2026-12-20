#include "OutputStageComponent.h"
#include "SignalPath.h"

#include "JuceSkinAdapter.h"
#include "app/PlayerViewState.h"
#include "audio/SpatialMonitor.h"
#include "audio/SpatialUpmixer.h"
#include <cmath>

juce::String OutputStageComponent::deviceFormat (const PlayerViewState& state)
{
    if (state.availableOutputChannels == 0 || state.audioDeviceName.isEmpty()) return {};
    juce::String result;
    if (state.audioSampleRate > 0.0)
        result << juce::String (state.audioSampleRate / 1000.0, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".")
               << juce::String::fromUTF8 (" kHz · ");
    return result + outputLayoutDisplayName (state.deviceOutputLayout);
}

OutputStageComponent::Rendering OutputStageComponent::rendering (
    const PlayerViewState& state, const Spatial::Monitor& monitor, const Spatial::Parameters& spatial)
{
    if (state.systemPlaybackActive) return {};
    return rendering (state.monitorMode, state.outputLayout, state.isPlaying && ! state.loading, monitor, spatial);
}

namespace
{
juce::String monitorName (MonitorMode mode, OutputLayout mix, bool monitorBypassed)
{
    if (! monitorBypassed || mode == MonitorMode::speakers)
        return mode == MonitorMode::before ? juce::String ("Moonwake HRTF") : monitorModeDisplayName (mode);
    juce::String result = SignalPath::monitorBypassText;
    if (getChannelCount (mix) > 2) result += juce::String::fromUTF8 (" · Stereo downmix");
    return result;
}
}

OutputStageComponent::Rendering OutputStageComponent::rendering (
    MonitorMode mode, OutputLayout mix, bool playing, const Spatial::Monitor& monitor, const Spatial::Parameters& spatial)
{
    Rendering result { {}, monitorName (mode, mix, spatial.monitorBypassed),
                       isPostMonitor (mode) && ! spatial.monitorBypassed };
    if (! playing) return result;

    const auto stereo = monitor.input == Spatial::Input::stereo;
    const auto panning = monitor.input != Spatial::Input::none
                       && Spatial::canPanSource (monitor.input, spatial.effectiveMode (mode))
                       && mix != OutputLayout::mono && mix != OutputLayout::dualMono;
    if (panning)
        result.transform = spatial.mode == Spatial::Mode::point ? "Point pan" : "Pair pan";
    else if (! spatial.bypassed && spatial.upmix && spatial.upmixAmount > 0
             && Spatial::canUpmix (monitor, mix))
        result.transform = "Upmix";

    if (spatial.fieldActive() && monitor.input != Spatial::Input::none && monitor.input != Spatial::Input::mono
        && mix != OutputLayout::mono && mix != OutputLayout::dualMono)
        result.transform = result.transform.isEmpty() ? "Soundfield" : "Upmix + Soundfield";

    if (mode != MonitorMode::before || spatial.monitorBypassed) return result;
    // Only the decoder-backed paths can fall back from native voices to a speaker bed.
    if (monitor.input == Spatial::Input::mono && panning)
        result.monitor = "Point HRTF";
    else if (stereo)
        result.monitor = panning ? "Panner HRTF" : "Virtual pair HRTF";
    else if (! monitor.binaural)
    {
        result.monitor = "Stereo fallback";
        return result;
    }
    else if (monitor.native)
        result.monitor = "Native HRTF";
    else
    {
        result.monitor = outputLayoutDisplayName (monitor.layout) + " HRTF";
        if (monitor.input == Spatial::Input::objects && spatial.renderer != Spatial::Renderer::speakers)
        {
            using Fallback = ObjectAudio::NativeFallback;
            if (monitor.fallback == Fallback::isf) result.monitor += " (ISF fallback)";
            if (monitor.fallback == Fallback::unsupportedControls) result.monitor += " (fallback)";
            if (monitor.fallback == Fallback::noDynamicObjects) result.monitor += " (bed)";
        }
    }
    result.binaural = true;
    return result;
}

juce::String OutputStageComponent::monitorDescription (const PlayerViewState& state, bool monitorBypassed)
{
    const auto mix = outputLayoutDisplayName (state.outputLayout) + " mix";
    const auto arrow = juce::String::fromUTF8 (" → ");
    const auto name = monitorName (state.monitorMode, state.outputLayout, monitorBypassed);
    if (state.monitorMode == MonitorMode::before) return name + arrow + mix;
    if (state.monitorMode == MonitorMode::speakers || monitorBypassed) return mix + arrow + name;
    return mix + arrow + name + arrow + outputLayoutDisplayName (state.deviceOutputLayout);
}

void OutputStageComponent::setState (
    OutputLayout layoutToUse,
    WorkspaceMode workspaceModeToUse,
    bool isPlaying,
    juce::String trackTitleToUse,
    juce::String deviceNameToUse,
    int availableChannelsToUse,
    std::array<float, maximumOutputChannels> outputPeakLevelsToUse,
    juce::String outputFormatToUse)
{
    const auto changed = layout != layoutToUse || workspaceMode != workspaceModeToUse
        || playing != isPlaying || trackTitle != trackTitleToUse
        || deviceName != deviceNameToUse || outputFormat != outputFormatToUse
        || availableChannels != availableChannelsToUse
        || outputPeakLevels != outputPeakLevelsToUse;

    if (layout != layoutToUse)
        speakers = SpeakerMeterLayout (toAudioChannelSet (layoutToUse).getChannelTypes());
    layout = layoutToUse;
    workspaceMode = workspaceModeToUse;
    playing = isPlaying;
    trackTitle = std::move (trackTitleToUse);
    deviceName = std::move (deviceNameToUse);
    outputFormat = std::move (outputFormatToUse);
    availableChannels = availableChannelsToUse;
    outputPeakLevels = std::move (outputPeakLevelsToUse);

    if (changed)
        repaint();
}

bool OutputStageComponent::setMeterReadings (OutputMeterReadings next)
{
    const auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    const auto clockChanged = next.available && ! next.measurementInterrupted
        && std::round (readings.measuredSeconds * 10.0) != std::round (next.measuredSeconds * 10.0)
        && adapter != nullptr && adapter->usesContext (*this, SkinRenderTarget::outputStage, "meter.status");
    const auto changed = readings.samplePeak != next.samplePeak || readings.rms != next.rms
        || readings.vu != next.vu || readings.truePeak != next.truePeak || readings.maxTruePeak != next.maxTruePeak
        || ! juce::exactlyEqual (readings.momentaryLufs, next.momentaryLufs) || ! juce::exactlyEqual (readings.shortTermLufs, next.shortTermLufs)
        || ! juce::exactlyEqual (readings.integratedLufs, next.integratedLufs) || readings.available != next.available
        || readings.measurementInterrupted != next.measurementInterrupted || readings.channels != next.channels
        || clockChanged;
    readings = std::move (next);
    if (changed) repaint();
    return changed;
}

void OutputStageComponent::paint (juce::Graphics& graphics)
{
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (adapter == nullptr)
        return;

    SkinRenderContext context;
    context.primaryText = trackTitle;
    context.secondaryText = deviceName;
    context.displayValue = toString (layout);
    context.iconName = workspaceMode == WorkspaceMode::studio
                           ? "studio" : "listening";
    context.normalisedValue = playing ? 1.0 : 0.0;
    context.minimum = 0.0;
    context.maximum = static_cast<double> (availableChannels);
    context.meterPeaks = outputPeakLevels;
    if (readings.available) context.meterPeaks = readings.samplePeak;
    context.speakerLayout = &speakers;
    if (speakerView != SpeakerView::standard && mode == MeterMode::loudness)
        context.contentBounds = getLocalBounds().withTrimmedBottom (14).toFloat();
    context.meterRms = readings.rms;
    context.meterVu = readings.vu;
    context.meterVuGain = juce::Decibels::decibelsToGain (-static_cast<double> (vuReferenceDb));
    context.meterTruePeaks = readings.truePeak;
    int channelIndex = 0;
    for (const auto channel : toAudioChannelSet (layout).getChannelTypes())
    {
        const bool lfe = channel == juce::AudioChannelSet::LFE;
        context.meterLabels.add (lfe && speakerView != SpeakerView::standard
            ? "LFE" : juce::AudioChannelSet::getAbbreviatedChannelTypeName (channel));
        if (channelIndex < static_cast<int> (context.meterIsLfe.size()))
            context.meterIsLfe[static_cast<size_t> (channelIndex)] = lfe;
        ++channelIndex;
    }
    context.extraLookup = [this, layoutName = toString (layout)] (
                              std::string_view path)
        -> std::optional<SkinExpressionValue>
    {
        if (path == "output.layout") return SkinExpressionValue (layoutName);
        if (path == "output.formatText") return SkinExpressionValue (outputFormat);
        if (path == "meter.view") return SkinExpressionValue (juce::String (
            speakerView == SpeakerView::spatial ? "spatial" : speakerView == SpeakerView::grouped ? "grouped" : "standard"));
        if (path == "meter.mode") return SkinExpressionValue (juce::String (
            mode == MeterMode::peak ? "peak" : mode == MeterMode::rms ? "rms" : "loudness"));
        if (path == "meter.vuReferenceDb") return SkinExpressionValue (static_cast<double> (vuReferenceDb));
        if (path == "meter.available") return SkinExpressionValue (readings.available);
        if (path == "meter.interrupted") return SkinExpressionValue (readings.measurementInterrupted);
        if (path == "meter.status") return SkinExpressionValue (juce::String (
            readings.measurementInterrupted ? "Measurement restarted after a processing gap"
                                            : readings.available ? juce::String::fromUTF8 ("Master mix · ") + juce::String (readings.measuredSeconds, 1) + " s" : juce::String ("Waiting for audio")));
        const auto number = [] (double value) { return SkinExpressionValue (std::isfinite (value) ? value : -100.0); };
        const auto text = [] (double value) { return SkinExpressionValue (
            std::isfinite (value) ? juce::String (value, 1) : juce::String ("--")); };
        if (path == "meter.momentary") return number (readings.momentaryLufs);
        if (path == "meter.shortTerm") return number (readings.shortTermLufs);
        if (path == "meter.integrated") return number (readings.integratedLufs);
        if (path == "meter.momentaryText") return text (readings.momentaryLufs);
        if (path == "meter.shortTermText") return text (readings.shortTermLufs);
        if (path == "meter.integratedText") return text (readings.integratedLufs);
        if (path == "meter.truePeakText")
        {
            const auto maximum = *std::max_element (readings.maxTruePeak.begin(), readings.maxTruePeak.end());
            return text (maximum > 0.0f ? 20.0 * std::log10 (maximum) : -std::numeric_limits<double>::infinity());
        }
        return std::nullopt;
    };
    static_cast<void> (adapter->drawCustomComponent (
        graphics, *this, SkinRenderTarget::outputStage, std::move (context), "stage"));
}
