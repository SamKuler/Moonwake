#include "AudioVisualiserComponent.h"
#include "i18n/TranslationManager.h"
#include "VisualiserPeakStroke.h"
#include "VisualiserEnvelope.h"
#include "VisualiserColourMaps.h"
#include "VisualiserTrace.h"
#include "VisualiserAxisTicks.h"
#include "SourcePanelActions.h"

namespace
{
constexpr auto target = SkinRenderTarget::visualizer;
constexpr float minimumAutoAmplitude = 0.01f;
auto peakDb (float power) { return juce::Decibels::gainToDecibels (std::sqrt (power), -120.0f); }
SkinRenderContext contextFor (juce::Rectangle<float> bounds)
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = bounds;
    return context;
}
}

AudioVisualiserComponent::AudioVisualiserComponent (AudioVisualiserDisplay& display, JuceSkinAdapter& skin, VisualiserPlot plot)
    : shared (display), adapter (skin), opts (display.options()), currentPlot (plot)
{
    shared.setSpatial (plot == VisualiserPlot::stereo);
    addAndMakeVisible (settings);
    addChildComponent (expand);
    I18n::bind (*this, [this]
    {
        setName (visualiserPlotTitle (currentPlot));
        settings.setButtonText (I18n::tr ("studio.plot.options"));
        widestMeterLabel.reset();
        if (getParentComponent() != nullptr) resized();
        if (onReadoutLayoutChanged) onReadoutLayoutChanged();
        repaint();
    });
    settings.setExplicitFocusOrder (1);
    settings.onClick = [this] { showSettingsMenu(); };
    expand.setExplicitFocusOrder (2);
    expand.onClick = [this] { if (expand.isEnabled() && onExpand) onExpand(); };
}

AudioVisualiserComponent::~AudioVisualiserComponent() { shared.setVisible (*this, false); }

void AudioVisualiserComponent::setPlot (VisualiserPlot next)
{
    if (currentPlot == next) return;
    contentTransition.replace (plotBounds(), [this, next]
    {
        currentPlot = next;
        shared.setSpatial (next == VisualiserPlot::stereo);
        setName (visualiserPlotTitle (next));
        releaseSpectrogram();
        sampleTraceImage = sampleClips = {};
        widestMeterLabel.reset();
        resized();
        repaint();
    });
    if (onReadoutLayoutChanged) onReadoutLayoutChanged();
}

void AudioVisualiserComponent::setExpanded (bool value)
{
    if (expanded == value) return;
    expanded = value;
    resized();
}

void AudioVisualiserComponent::refreshVisibility()
{
    auto* peer = getPeer();
    auto visibleArea = getLocalBounds();
    for (auto* ancestor = getParentComponent(); ancestor != nullptr && ! visibleArea.isEmpty(); ancestor = ancestor->getParentComponent())
        visibleArea = visibleArea.getIntersection (getLocalArea (ancestor, ancestor->getLocalBounds()));
    const bool showing = isShowing() && peer && peer->isShowing() && ! peer->isMinimised() && ! visibleArea.isEmpty();
    if (! active) opts = shared.options();
    if (active == showing) return;
    active = showing;
    if (showing) opts = shared.options();
    shared.setVisible (*this, showing);
    if (! showing)
    {
        releaseSpectrogram();
        sampleTraceImage = sampleClips = {};
    }
}

void AudioVisualiserComponent::visibilityChanged() { triggerAsyncUpdate(); }
void AudioVisualiserComponent::parentHierarchyChanged() { triggerAsyncUpdate(); }

void AudioVisualiserComponent::refreshStyles()
{
    if (getParentComponent() == nullptr) return;
    auto nextAxis = adapter.slotTextStyleFor (*this, target, "plot.axis", contextFor ({ 0, 0, 256, 32 }));
    if (! nextAxis || ! axisStyle || axisStyle->font != nextAxis->font || ! juce::exactlyEqual (axisStyle->horizontalInset, nextAxis->horizontalInset))
        widestMeterLabel.reset();
    axisStyle = std::move (nextAxis);
    const auto resolved = adapter.controlStyleFor (*this, target).value_or (SkinResolvedControlStyle {});
    VisualiserPlotStyle nextAppearance (VisualiserSkin (adapter, *this), resolved);
    if (resolved.energyLow != style.energyLow || (opts.palettes[0] == SignalPalette::theme
        && (resolved.energyMid != style.energyMid || resolved.energyHigh != style.energyHigh
            || nextAppearance.energyRamp != appearance.energyRamp)))
        paletteDirty = true;
    style = resolved;
    appearance = std::move (nextAppearance);
    settings.setTitle (I18n::format ("studio.plot.optionsTitle", {{ "plot", getName() }}));
    auto tooltip = settings.getTitle() + "\n" + shared.sources().tapName (shared.tap()) + "  " + shared.inputCaption();
    const auto mode = shared.snapshot().inputMode;
    if (mode == VisualiserChannelMode::midSide || mode == VisualiserChannelMode::mid || mode == VisualiserChannelMode::side)
        tooltip += I18n::tr ("studio.sourcePair") + shared.pairCaption();
    if (currentPlot == VisualiserPlot::stereo && shared.signalCount() == 2)
    {
        if (opts.stereo == StereoMode::midSide || opts.stereo == StereoMode::polarSample)
        {
            tooltip += opts.stereo == StereoMode::midSide
                ? "\n" + I18n::tr ("studio.plot.midSideHint")
                : "\n" + I18n::tr ("studio.plot.polarSampleHint");
            tooltip += opts.autoTraceScale()
                ? "\n" + I18n::tr ("studio.plot.autoScaleHint")
                : "\n" + I18n::tr ("studio.plot.absoluteScaleHint");
            tooltip += "\n" + I18n::tr ("studio.plot.edgeHint");
        }
        else if (opts.stereo == StereoMode::lissajous || opts.stereo == StereoMode::trail)
        {
            tooltip += "\nX: " + shared.signalLabel (0) + ". Y: " + shared.signalLabel (1) + ".";
            tooltip += opts.stereo == StereoMode::lissajous
                ? I18n::tr ("studio.equalSignalsRisingDiagonalOppositePolarityFalling")
                : I18n::tr ("studio.depthSampleAge");
            if (opts.stereo == StereoMode::lissajous)
                tooltip += opts.autoTraceScale() ? "\n" + I18n::tr ("studio.plot.xyAutoHint")
                                                 : "\n" + I18n::tr ("studio.plot.xyAbsoluteHint");
        }
        else if (opts.stereo == StereoMode::polarLevel)
        {
            tooltip += opts.polarScale == PolarScale::relative
                ? "\n" + I18n::tr ("studio.plot.relativeRadiusHint")
                : "\n" + I18n::tr ("studio.plot.linearRadiusHint");
            tooltip += "\n" + I18n::tr ("studio.plot.rimHint");
        }
        else
            tooltip += opts.fanMeasure == FanMeasure::energy
                ? "\n" + I18n::tr ("studio.plot.sectorEnergyHint")
                : "\n" + I18n::tr ("studio.plot.sectorLevelHint");
        if (opts.stereo == StereoMode::polarLevel)
            tooltip += "\n" + I18n::tr ("studio.plot.historyHint");
        tooltip += "\n" + I18n::format ("studio.plot.correlationDuration", {{ "duration", juce::String (shared.observationMs()) }});
    }
    settings.setTooltip (tooltip);
    adapter.applyActionIcon (settings, *this, target, "plot.options", "plot.focus", "more");
    expand.setButtonText (expanded ? I18n::tr ("studio.restore") : I18n::tr ("studio.expand"));
    expand.setTitle (I18n::format (expanded ? "studio.plot.restoreTitle" : "studio.plot.expandTitle", {{ "plot", getName() }}));
    expand.setTooltip (expand.getTitle());
    adapter.applyActionIcon (expand, *this, target, "plot.icon", "plot.focus", expanded ? "restorePlot" : "expandPlot");
}
void AudioVisualiserComponent::lookAndFeelChanged()
{
    resized();
    repaint();
}
void AudioVisualiserComponent::displayChanged()
{
    const auto& data = shared.snapshot();
    const auto& next = shared.options();
    const auto modes = [] (const VisualiserOptions& o) { return std::tie (o.spectrogram, o.spectrum, o.waveform, o.stereo); };
    const bool modeChanged = modes (opts) != modes (next);
    const auto update = [&]
    {
        opts = next;
        // A new input or a recreated polar history can reuse the previous revision number.
        const bool streamChanged = cachedTap != shared.tap() || epoch != data.epoch;
        const bool traceScaleChanged = cachedOptions.autoTraceScale() != opts.autoTraceScale();
        if (streamChanged || cachedOptions.input != opts.input || cachedOptions.stereo != opts.stereo
            || traceScaleChanged || cachedOptions.observationMs != opts.observationMs
            || cachedOptions.fanMeasure != opts.fanMeasure || cachedOptions.polarScale != opts.polarScale
            || ! juce::exactlyEqual (cachedRate, data.sampleRate))
            refreshStyles();
        if (streamChanged || traceScaleChanged || cachedOptions.stereo != opts.stereo || cachedOptions.input != opts.input)
            sampleTraceImage = sampleClips = {};
        if (cachedOptions.palettes[0] != opts.palettes[0]) paletteDirty = true;
        if (! juce::exactlyEqual (cachedRate, data.sampleRate) || streamChanged || dropped != data.droppedFrames
            || cachedOptions.historyFrequency != opts.historyFrequency
            || cachedOptions.historySeconds != opts.historySeconds || cachedOptions.input != opts.input
            || cachedOptions.separateSpectrogramChannels != opts.separateSpectrogramChannels)
            spectrogram = {};
        const auto geometry = [] (const VisualiserOptions& o)
        {
            return std::tie (o.spectrogram, o.historyFrequency, o.spectrumFrequency, o.historySeconds, o.waveform,
                             o.overviewSeconds, o.scopeMs, o.waveformRms, o.polarDetection, o.fanMeasure, o.amplitude, o.stereo, o.input, o.overlay,
                             o.separateSpectrogramChannels, o.separateSpectrumChannels);
        };
        const bool newLayout = onReadoutLayoutChanged && (streamChanged || traceScaleChanged || ! juce::exactlyEqual (cachedRate, data.sampleRate)
                                                           || geometry (cachedOptions) != geometry (opts));
        cachedRate = data.sampleRate;
        cachedOptions = opts;
        cachedTap = shared.tap();
        epoch = data.epoch;
        dropped = data.droppedFrames;
        if (newLayout) onReadoutLayoutChanged();
        if (currentPlot == VisualiserPlot::spectrogram && active) updateSpectrogram();
        repaint();
    };
    if (modeChanged) contentTransition.replace (plotBounds(), update);
    else update();
}

void AudioVisualiserComponent::resized()
{
    if (! active) opts = shared.options();
    refreshStyles();
    expand.setVisible (onExpand != nullptr);
    auto header = plotHeader();
    if (expand.isVisible()) placeSourceActions (adapter, header, appearance.actionGap, { &settings, &expand }, true);
    else placeSourceActions (adapter, header, 0, { &settings }, true);
    if (active && currentPlot == VisualiserPlot::spectrogram) updateSpectrogram();
}

juce::Rectangle<int> AudioVisualiserComponent::plotHeader() const
{
    const auto padding = juce::roundToInt (style.padding.value_or (10));
    return getLocalBounds().reduced (padding, 0).removeFromTop (appearance.headerHeight)
        .withTrimmedLeft (std::max (0, titleLeadingInset - padding));
}

juce::ScaledImage AudioVisualiserComponent::createPanelDragImage (const juce::Array<juce::Displays::Display>& displays)
{
    // One bitmap travels between displays. Whole pixels per point keep JUCE's drag bounds exact.
    double scale = 1.0;
    for (const auto& display : displays)
        scale = std::max (scale, std::ceil (display.scale));

    const auto header = getLocalBounds().withHeight (plotHeader().getHeight());
    return { createComponentSnapshot (header, true, static_cast<float> (scale)), scale };
}

void AudioVisualiserComponent::setTitleLeadingInset (int inset)
{
    if (titleLeadingInset == inset) return;
    titleLeadingInset = inset;
    resized();
}

int AudioVisualiserComponent::minimumPlotHeight() const
{
    const auto spacing = std::max (6.f, appearance.legendGap + appearance.footerGap);
    return appearance.headerHeight + juce::roundToInt (style.padding.value_or (10))
        + juce::roundToInt (3 * axisLineHeight() + spacing) + 74;
}

juce::Point<int> AudioVisualiserComponent::minimumPlotSize()
{
    const auto i = static_cast<size_t> (currentPlot);
    const int padding = juce::roundToInt (style.padding.value_or (10));
    const auto header = plotHeader().toFloat().withSizeKeepingCentre (512, static_cast<float> (appearance.headerHeight));
    const auto title = adapter.slotTextStyleFor (*this, target, "plot.title", contextFor (header));
    const auto font = title ? title->font : getLookAndFeel().getPopupMenuFont();
    const auto plotName = visualiserPlotTitle (currentPlot);
    int titleWidth = juce::GlyphArrangement::getStringWidthInt (font, plotName);
    if (shared.sources().canSelectTap())
        for (auto tap : visualiserTaps)
            if (shared.sources().hasTap (tap))
                titleWidth = std::max (titleWidth, juce::GlyphArrangement::getStringWidthInt (
                    font, plotName + " / " + shared.sources().tapName (tap)));
    titleWidth += juce::roundToInt (title ? title->horizontalInset : 0.f);
    const auto action = sourceActionWidth (adapter, settings, appearance.headerHeight)
        + (onExpand ? appearance.actionGap + sourceActionWidth (adapter, expand, appearance.headerHeight) : 0);
    // Measure every candidate tick so the minimum stays independent of the previous layout height.
    const int axes = static_cast<int> (std::ceil (axisGutter (i, std::nullopt)
                                                + axisSpacing() + minimumFooterWidth (i)));
    const auto titleAndControls = std::max (padding, titleLeadingInset) + titleWidth
        + std::max (8, appearance.titleGap) + action + padding;
    return { std::max (titleAndControls, 2 * padding + axes), minimumPlotHeight() };
}

std::array<juce::Colour, 3> AudioVisualiserComponent::colours (size_t plot) const
{
    const auto floor = style.energyLow.value_or (juce::Colours::black);
    const bool dark = floor.getPerceivedBrightness() < 0.5f;
    const auto ink = dark ? juce::Colours::white : juce::Colours::black;
    juce::Colour middle, high;
    switch (opts.palettes[plot])
    {
        case SignalPalette::theme: return { floor, style.energyMid.value_or (juce::Colours::grey), style.energyHigh.value_or (ink) };
        case SignalPalette::monochrome: middle = floor.interpolatedWith (ink, 0.55f); high = ink; break;
        case SignalPalette::ice: middle = juce::Colour (dark ? 0xff4eabc4 : 0xff28778f); high = juce::Colour (dark ? 0xffbdf5fd : 0xff005470); break;
        case SignalPalette::ember: middle = juce::Colour (dark ? 0xffed9358 : 0xffb4562a); high = juce::Colour (dark ? 0xffffd5a3 : 0xff862d10); break;
        case SignalPalette::violet: middle = juce::Colour (dark ? 0xffb08cda : 0xff8750ae); high = juce::Colour (dark ? 0xffe8ccff : 0xff602c88); break;
        case SignalPalette::inferno:
            middle = juce::Colour (VisualiserColourMaps::inferno[dark ? 160 : 120]);
            high = juce::Colour (VisualiserColourMaps::inferno[dark ? 220 : 150]); break;
        case SignalPalette::viridis:
            middle = juce::Colour (VisualiserColourMaps::viridis[dark ? 128 : 80]);
            high = juce::Colour (VisualiserColourMaps::viridis[dark ? 224 : 120]); break;
        case SignalPalette::phosphor:
            middle = juce::Colour (dark ? 0xff3dbe68 : 0xff267b3e);
            high = juce::Colour (dark ? 0xffa9f879 : 0xff176734); break;
    }
    return { floor, middle, high };
}

juce::Colour AudioVisualiserComponent::traceColour (size_t plot, bool secondary) const
{
    if (opts.palettes[plot] == SignalPalette::theme)
        return (secondary ? style.rightColour : style.leftColour).value_or (juce::Colours::grey);
    return colours (plot)[secondary ? 1 : 2];
}

juce::Colour AudioVisualiserComponent::energyColour (size_t plot, float level) const
{
    const auto palette = opts.palettes[plot];
    const auto tones = colours (plot);
    if (palette == SignalPalette::theme && appearance.energyRamp)
        return tones[0].overlaidWith (appearance.energyRamp->getColourAtPosition (level));
    if (palette == SignalPalette::inferno || palette == SignalPalette::viridis)
    {
        const auto& map = palette == SignalPalette::inferno ? VisualiserColourMaps::inferno : VisualiserColourMaps::viridis;
        const auto colour = juce::Colour (map[static_cast<size_t> (juce::roundToInt (255 * level))]);
        // Blend the lowest 8% of the displayed range into the canvas; retain the map above it.
        return level < 0.08f ? tones[0].interpolatedWith (colour, level / 0.08f) : colour;
    }
    return level < 0.5f ? tones[0].interpolatedWith (tones[1], 2 * level) : tones[1].interpolatedWith (tones[2], 2 * level - 1);
}

double AudioVisualiserComponent::maximumHz (const FrequencyOptions& f) const
{
    const auto& data = shared.snapshot();
    return visualiserMaximumFrequency (data.sampleRate, f.maximumHz);
}

void AudioVisualiserComponent::releaseSpectrogram()
{
    spectrogram = {};
    std::vector<uint8_t>().swap (heights);
    historyBank = {};
}

void AudioVisualiserComponent::updateSpectrogram()
{
    const auto& data = shared.snapshot();
    const auto history = shared.history();
    if (history.empty()) { releaseSpectrogram(); return; }
    const auto& f = opts.historyFrequency;
    const int width = opts.historySeconds * AudioVisualiserSnapshot::framesPerSecond;
    if (spectrogram.isNull())
    {
        // Mirror the ring so wrapped history is resampled as one continuous image.
        spectrogram = juce::Image (juce::Image::RGB, width * 2, textureBands * plottedSignalCount(), true, juce::SoftwareImageType());
        heights.assign (static_cast<size_t> (width * textureBands * plottedSignalCount()), 0);
        historyBank.prepare (data.sampleRate, maximumHz (f), f.scale, textureBands, f.measure);
        columns = nextColumn = 0;
        lastSeconds = -1;
    }
    const auto visibleHistory = history.last (std::min (history.size(), static_cast<size_t> (width)));
    auto it = std::upper_bound (visibleHistory.begin(), visibleHistory.end(), lastSeconds,
        [] (double t, const VisualiserHistoryRow& row) { return t < row.seconds; });
    if (it == visibleHistory.end() && ! paletteDirty) return;
    juce::Image::BitmapData pixels (spectrogram, juce::Image::BitmapData::readWrite);
    const auto writePixel = [&] (int x, int channel, int band, uint8_t level)
    {
        const auto y = (channel + 1) * textureBands - 1 - band;
        pixels.setPixelColour (x, y, historyPalette[level]);
        pixels.setPixelColour (x + width, y, historyPalette[level]);
    };
    if (paletteDirty)
    {
        for (size_t i = 0; i < historyPalette.size(); ++i)
            historyPalette[i] = energyColour (0, static_cast<float> (i) / 255.f);
        // The waterfall and flat view share the same measured levels. Recolour even frozen columns in place.
        for (int channel = 0; channel < plottedSignalCount(); ++channel)
            for (int x = 0; x < columns; ++x)
                for (int band = 0; band < textureBands; ++band)
                    writePixel (x, channel, band, heights[static_cast<size_t> ((channel * width + x) * textureBands + band)]);
        paletteDirty = false;
    }
    std::array<float, textureBands> power;
    for (; it != visibleHistory.end(); ++it)
    {
        const auto missing = lastSeconds < 0 ? 0 : std::clamp (juce::roundToInt ((it->seconds - lastSeconds)
            * AudioVisualiserSnapshot::framesPerSecond) - 1, 0, width);
        for (int column = 0; column < missing; ++column)
        {
            for (int channel = 0; channel < plottedSignalCount(); ++channel)
                for (int band = 0; band < textureBands; ++band)
                {
                    writePixel (nextColumn, channel, band, 0);
                    heights[static_cast<size_t> ((channel * width + nextColumn) * textureBands + band)] = 0;
                }
            nextColumn = (nextColumn + 1) % width;
            columns = std::min (columns + 1, width);
        }
        for (int channel = 0; channel < plottedSignalCount(); ++channel)
        {
            if (opts.separateSpectrogramChannels) historyBank.project (*it, power, channel != 0);
            else historyBank.projectCombined (*it, power, data.inputMode);
            for (size_t b = 0; b < power.size(); ++b)
            {
                const auto level = static_cast<uint8_t> (juce::roundToInt (255 * std::clamp (1 + peakDb (power[b]) / static_cast<float> (f.levelRange), 0.f, 1.f)));
                writePixel (nextColumn, channel, static_cast<int> (b), level);
                heights[static_cast<size_t> ((channel * width + nextColumn) * textureBands) + b] = level;
            }
        }
        lastSeconds = it->seconds;
        nextColumn = (nextColumn + 1) % width;
        columns = std::min (columns + 1, width);
    }

    // Extend the newest colour through the partial interval at the right edge.
    // Once full, the spare pixel is the mirror of the next column to be replaced.
    const int edge = nextColumn + (columns == width ? width : 0);
    for (int y = 0; y < pixels.height; ++y)
        pixels.setPixelColour (edge, y, pixels.getPixelColour (edge - 1, y));
}

void AudioVisualiserComponent::drawCaption (juce::Graphics& g, juce::StringRef slot, const juce::String& text, juce::Rectangle<float> bounds)
{
    auto ctx = contextFor (bounds);
    ctx.primaryText = text;
    adapter.drawCustomSlot (g, *this, target, slot, SkinRenderTarget::label, ctx);
}

void AudioVisualiserComponent::paint (juce::Graphics& g)
{
    drawPanel (g, static_cast<int> (currentPlot));
}

int AudioVisualiserComponent::scopeDuration() const
{
    const auto& data = shared.snapshot();
    for (int ms : { 100, 50, 20, 10, 5 })
        if (ms <= opts.scopeMs && data.sampleRate * ms / 1000 <= AudioVisualiserSnapshot::rawCapacity) return ms;
    return std::max (1, static_cast<int> (1000 * AudioVisualiserSnapshot::rawCapacity / data.sampleRate));
}

float AudioVisualiserComponent::waveformRange() const
{
    const auto& data = shared.snapshot();
    const auto raw = shared.raw();
    if (opts.amplitude > 0) return opts.amplitude;
    float max = minimumAutoAmplitude;
    if (opts.waveform == WaveformMode::scope)
    {
        const auto count = std::min (raw.size(), static_cast<size_t> (std::ceil (scopeDuration() * data.sampleRate / 1000)));
        for (const auto& sample : raw.last (count))
            max = std::max ({ max, std::abs (sample[0]), std::abs (sample[1]) });
    }
    else max = std::max (max, shared.waveform().peak (opts.waveformRms));
    return std::exp2 (std::ceil (std::log2 (max)));
}

float AudioVisualiserComponent::axisTextWidth (const juce::String& text) const
{
    const auto font = axisStyle ? axisStyle->font : getLookAndFeel().getPopupMenuFont();
    return std::ceil (juce::GlyphArrangement::getStringWidth (font, text) + (axisStyle ? axisStyle->horizontalInset : 0.f)) + 2;
}

float AudioVisualiserComponent::axisLineHeight() const
{
    return axisStyle ? std::ceil (axisStyle->font.getHeight() + axisStyle->verticalInset) + 2.f : 17.f;
}

float AudioVisualiserComponent::axisSpacing() const
{
    return appearance.axisGap;
}

juce::String AudioVisualiserComponent::stereoTick (double value) const
{
    return opts.autoTraceScale() ? visualiserNumberText (value * 100) + "%" : visualiserNumberText (value) + " FS";
}

float AudioVisualiserComponent::axisGutter (size_t plot, std::optional<float> height) const
{
    const float line = axisLineHeight();
    const float padding = style.padding.value_or (10);
    const auto minimumHeight = static_cast<float> (minimumPlotHeight());
    // Match the content height below the header, legend and footer in drawPanel.
    const float contentHeight = std::max (height.value_or (minimumHeight), minimumHeight) - padding
        - static_cast<float> (appearance.headerHeight) - appearance.legendGap - appearance.footerGap - 2.5f * line;
    const auto widest = [this] (const std::vector<double>& values, const auto& format)
    {
        float width = 0;
        for (const auto value : values) width = std::max (width, axisTextWidth (format (value)));
        return width;
    };
    if (plot == 0)
    {
        const float laneHeight = signalBounds ({ 0, 0, 1, contentHeight }, 0).getHeight();
        const auto& frequency = opts.historyFrequency;
        if (! height) return widest (visualiserFrequencyTickValues (maximumHz (frequency), frequency.scale), visualiserFrequencyText);
        const auto ticks = visualiserFrequencyTicks (maximumHz (frequency), frequency.scale, laneHeight, axisSpacing(), true,
            [line] (const juce::String&) { return line; });
        float width = 0;
        for (const auto& tick : ticks) width = std::max (width, axisTextWidth (visualiserFrequencyText (tick.value)));
        return width;
    }
    if (plot == 2 || (plot == 3 && (opts.stereo == StereoMode::midSide || opts.stereo == StereoMode::lissajous)))
    {
        const double limit = plot == 2 ? waveformRange() : 1.0;
        const float laneHeight = plot == 2 && ! opts.overlay ? signalBounds ({ 0, 0, 1, contentHeight }, 0).getHeight() : contentHeight;
        const float amplitudeHeight = laneHeight * (plot == 2 ? 0.96f : 0.9f);
        const auto format = [this, plot] (double value) { return plot == 3 ? stereoTick (value) : visualiserNumberText (value) + " FS"; };
        if (! height) return widest (visualiserLinearTickCandidates (-limit, limit), format);
        const auto ticks = visualiserLinearTicks (-limit, limit, amplitudeHeight, axisSpacing(), true, format,
            [line] (const juce::String&) { return line; });
        float width = 0;
        for (const auto& tick : ticks) width = std::max (width, axisTextWidth (format (tick.value)));
        return width;
    }
    return std::max (axisTextWidth (juce::String (-opts.spectrumFrequency.levelRange)), axisTextWidth ("0 dBFS"));
}

AudioVisualiserComponent::Footer AudioVisualiserComponent::plotFooter (size_t plot) const
{
    const auto& data = shared.snapshot();
    if (plot < 2)
    {
        const auto& f = plot == 0 ? opts.historyFrequency : opts.spectrumFrequency;
        const double high = maximumHz (f);
        const auto lowText = visualiserFrequencyText (visualiserFrequency (0, high, f.scale));
        if (plot == 1)
        {
            const double tick = f.scale != VisualiserScale::linear && high >= 2000 ? 1000.0 : high * 0.5;
            return { lowText, visualiserFrequencyText (tick), visualiserFrequencyText (high), visualiserPosition (tick, high, f.scale) };
        }
        const auto duration = juce::String (opts.historySeconds) + " s";
        const auto range = juce::String (-f.levelRange) + I18n::tr ("studio.to0Dbfs");
        if (opts.spectrogram == SpectrogramMode::waterfall)
            return { {}, lowText + I18n::tr ("studio.to") + visualiserFrequencyText (high) + "    /    " + duration + "    /    " + range, {}, {} };
        return { "-" + duration, range, "0 s", {} };
    }
    if (plot == 2)
    {
        const bool scope = opts.waveform == WaveformMode::scope;
        return { "-" + juce::String (scope ? scopeDuration() : opts.overviewSeconds) + (scope ? " ms" : " s"),
                 visualiserAmplitudeLabel (waveformRange()) + " FS", scope ? "0 ms" : "0 s", {} };
    }
    static constexpr std::array fanLabels { "studio.plot.relativeEnergy", "studio.plot.relativePeak", "studio.plot.relativeRms" };
    static constexpr std::array polarLabels { "studio.plot.polarPeakLevel", "studio.plot.polarRmsLevel", "studio.plot.polarEnvelopeLevel" };
    const std::array descriptions { "studio.mSVectorscope", "studio.plot.xy", fanLabels[static_cast<size_t> (opts.fanMeasure)],
                                    "studio.xyTime", "studio.polarSample", polarLabels[static_cast<size_t> (opts.polarDetection)] };
    return { I18n::tr (descriptions[static_cast<size_t> (opts.stereo)]), {},
             data.channelLabels.size() == 1 ? I18n::tr ("studio.mono") : I18n::tr ("studio.correlation") + juce::String (shared.correlation(), 2), {} };
}

float AudioVisualiserComponent::minimumFooterWidth (size_t plot)
{
    const auto& data = shared.snapshot();
    const auto text = plotFooter (plot);
    const auto gap = axisSpacing();
    float middle = axisTextWidth (text.middle);
    if (text.left.isEmpty()) return middle;
    const auto left = axisTextWidth (text.left);
    float right = axisTextWidth (text.right);
    // Meter readings can change every frame. Reserve their full display range at the current font.
    if (plot == 3 && data.channelLabels.size() != 1)
    {
        if (! widestMeterLabel)
        {
            float width = axisTextWidth (I18n::tr ("studio.plot.correlationWidth"));
            for (int hundredths = -100; hundredths <= 100; ++hundredths)
                width = std::max (width, axisTextWidth (I18n::tr ("studio.correlation") + juce::String (hundredths / 100.0, 2)));
            widestMeterLabel = width;
        }
        right = *widestMeterLabel;
    }
    if (text.middle.isEmpty()) return left + gap + right;
    if (plot == 2 && juce::exactlyEqual (opts.amplitude, 0.0f))
    {
        if (! widestMeterLabel)
        {
            const int lowest = static_cast<int> (std::ceil (std::log2 (minimumAutoAmplitude)));
            const int highest = static_cast<int> (std::ceil (std::log2 (AudioVisualiserSnapshot::maximumSampleMagnitude())));
            float width = 0;
            for (int exponent = lowest; exponent <= highest; ++exponent)
                width = std::max (width, axisTextWidth (visualiserAmplitudeLabel (std::exp2 (static_cast<float> (exponent))) + " FS"));
            widestMeterLabel = width;
        }
        middle = *widestMeterLabel;
    }
    if (const auto pos = text.middlePosition; pos && *pos > 0 && *pos < 1)
        return static_cast<float> (std::max ((left + gap + middle * 0.5f) / *pos, (right + gap + middle * 0.5f) / (1.0 - *pos)));
    return left + gap + middle + gap + right;
}

void AudioVisualiserComponent::drawPanel (juce::Graphics& g, int id)
{
    const size_t i = static_cast<size_t> (id);
    auto area = getLocalBounds().toFloat();
    auto title = visualiserPlotTitle (currentPlot);
    adapter.drawCustomSlot (g, *this, target, "plot.surface", SkinRenderTarget::surface, contextFor (area), title);
    const auto header = plotHeader().toFloat();
    const auto padding = style.padding.value_or (10);
    area = area.reduced (padding, 0).withTrimmedBottom (padding);
    area.removeFromTop (header.getHeight());
    if (shared.sources().canSelectTap())
        title << " / " << shared.sources().tapName (shared.tap());
    drawCaption (g, "plot.title", title, header.withRight (static_cast<float> (settings.getX() - appearance.titleGap)));
    const float lineHeight = axisLineHeight();
    auto footer = area.removeFromBottom (lineHeight + appearance.footerGap).withTrimmedTop (appearance.footerGap);
    area.removeFromBottom (lineHeight * 0.5f);
    const auto legend = area.removeFromTop (lineHeight + appearance.legendGap);
    const bool threeD = (i == 0 && opts.spectrogram == SpectrogramMode::waterfall) || (i == 3 && opts.stereo == StereoMode::trail);
    const auto& f = i == 0 ? opts.historyFrequency : opts.spectrumFrequency;
    const double high = maximumHz (f);
    const float axisGap = axisSpacing();
    const float gutter = axisGutter (i, static_cast<float> (getHeight()));
    const auto axis = i == 0 && threeD ? juce::Rectangle<float> {}
                                      : area.removeFromLeft (gutter + axisGap).withTrimmedRight (axisGap);
    const auto caption = [&] (const juce::String& text, juce::Rectangle<float> rect) { drawCaption (g, "plot.axis", text, rect); };
    const auto yTick = [&] (const juce::String& text, float fraction)
    {
        const float y = area.getY() + fraction * area.getHeight();
        caption (text, axis.withHeight (lineHeight).withCentre ({ axis.getCentreX(), y }));
    };
    const auto edge = [&] (const juce::String& text, bool end)
    {
        const auto w = axisTextWidth (text);
        const auto x = end ? area.getRight() - w : area.getX();
        caption (text, { x, footer.getY(), w, footer.getHeight() });
        return end ? x : x + w;
    };
    const auto middle = [&] (const juce::String& text, float left, float right)
    {
        const float w = axisTextWidth (text);
        if (right - left >= w + 2 * axisGap)
            caption (text, { std::clamp (area.getCentreX() - w / 2, left + axisGap, right - axisGap - w),
                             footer.getY(), w, footer.getHeight() });
    };

    if (i == 0 && ! threeD)
    {
        for (int channel = 0; channel < plottedSignalCount(); ++channel)
        {
            const auto lane = signalBounds (area, channel);
            const auto ticks = visualiserFrequencyTicks (high, f.scale, lane.getHeight(), axisGap, true,
                [lineHeight] (const juce::String&) { return lineHeight; });
            for (const auto& tick : ticks)
            {
                caption (visualiserFrequencyText (tick.value), axis.withY (lane.getY() + tick.labelStart).withHeight (tick.labelSize));
                const float y = lane.getBottom() - static_cast<float> (tick.position) * lane.getHeight();
                g.setColour (appearance.grid);
                g.drawLine (lane.getX() - axisGap * 0.5f, y, lane.getX(), y, appearance.gridWidth);
            }
        }
    }
    else if (i == 1)
    {
        const auto ticks = visualiserLinearTicks (-f.levelRange, 0, area.getHeight(), axisGap, true,
            [] (double value) { return visualiserNumberText (value); }, [lineHeight] (const juce::String&) { return lineHeight; });
        for (const auto& tick : ticks)
        {
            const float fraction = 1.f - static_cast<float> (tick.position);
            yTick (juce::exactlyEqual (tick.value, 0.0) ? juce::String ("0 dBFS") : visualiserNumberText (tick.value), fraction);
            const auto y = area.getY() + area.getHeight() * fraction;
            g.setColour (appearance.grid);
            g.drawLine (area.getX(), y, area.getRight(), y, appearance.gridWidth);
        }
    }
    else if (i == 2)
    {
        const int lanes = opts.overlay ? 1 : shared.signalCount();
        const auto limit = waveformRange();
        for (int channel = 0; channel < lanes; ++channel)
        {
            const auto lane = lanes == 1 ? area : signalBounds (area, channel);
            const float amplitudeHeight = lane.getHeight() * 0.96f;
            const auto format = [] (double value) { return visualiserNumberText (value) + " FS"; };
            const auto ticks = visualiserLinearTicks (-limit, limit, amplitudeHeight, axisGap, true, format,
                [lineHeight] (const juce::String&) { return lineHeight; });
            for (const auto& tick : ticks)
            {
                const float y = lane.getCentreY() + (0.5f - static_cast<float> (tick.position)) * amplitudeHeight;
                caption (format (tick.value), axis.withHeight (lineHeight).withCentre ({ axis.getCentreX(), y }));
                g.setColour (appearance.grid);
                g.drawLine (lane.getX(), y, lane.getRight(), y, appearance.gridWidth);
            }
        }
    }

    if (i == 3 && (opts.stereo == StereoMode::midSide || opts.stereo == StereoMode::lissajous))
    {
        const float halfHeight = std::min (area.getWidth(), area.getHeight()) * 0.45f;
        const auto ticks = visualiserLinearTicks (-1, 1, 2 * halfHeight, axisGap, true, visualiserNumberText,
            [lineHeight] (const juce::String&) { return lineHeight; });
        for (const auto& tick : ticks)
            caption (stereoTick (tick.value), axis.withHeight (lineHeight).withCentre (
                { axis.getCentreX(), area.getCentreY() + (1.f - 2.f * static_cast<float> (tick.position)) * halfHeight }));
    }

    if (i == 3 && (isPolarStereoMode (opts.stereo) || opts.stereo == StereoMode::fan))
    {
        const auto polar = polarPlotBounds (area);
        const auto levelTick = [&] (const juce::String& label, float amplitude)
        {
            caption (label, axis.withHeight (lineHeight).withCentre ({ axis.getCentreX(), polar.getBottom() - amplitude * polar.getHeight() }));
        };
        const bool fan = opts.stereo == StereoMode::fan;
        const bool energy = fan && opts.fanMeasure == FanMeasure::energy;
        const bool relative = fan || opts.autoTraceScale() || (opts.stereo == StereoMode::polarLevel && opts.polarScale == PolarScale::relative);
        levelTick (relative ? "100%" : "0 dBFS", 1.f);
        if (relative) levelTick ("0%", 0.f);
        if (polar.getHeight() * (energy ? std::sqrt (0.5f) - 0.5f : 0.25f) >= lineHeight + axisGap)
        {
            levelTick (relative ? "50%" : "-6", energy ? std::sqrt (0.5f) : 0.5f);
            levelTick (relative ? "25%" : "-12", energy ? 0.5f : 0.25f);
        }
    }

    if (i == 0)
    {
        for (int channel = 0; channel < plottedSignalCount(); ++channel)
        {
            const auto lane = signalBounds (area, channel);
            const auto gap = channel == 0 ? appearance.legendGap : std::min (axisGap, appearance.legendGap);
            auto labelBounds = juce::Rectangle<float> (lane.getX(), lane.getY() - lineHeight - gap * 0.5f,
                                                       lane.getWidth(), lineHeight);
            const auto labelWidth = axisTextWidth (plottedSignalLabel (channel)) + 24;
            drawSignalLegend (g, labelBounds.removeFromLeft (labelWidth), channel);
            const auto range = juce::String (-f.levelRange) + I18n::tr ("studio.to0Dbfs");
            if (labelBounds.getWidth() >= axisTextWidth (range)) caption (range, labelBounds);
        }
    }
    else if (i == 1 || i == 2)
    {
        auto remaining = legend.withLeft (area.getX());
        for (int channel = 0; channel < plottedSignalCount(); ++channel)
            drawSignalLegend (g, remaining.removeFromLeft (axisTextWidth (plottedSignalLabel (channel)) + 24), channel);
    }
    else if (i == 3)
        caption (opts.stereo == StereoMode::midSide ? "M / S" : shared.inputCaption(), legend.withLeft (area.getX()));

    const auto text = plotFooter (i);
    if (i == 1)
    {
        const auto ticks = visualiserFrequencyTicks (high, f.scale, area.getWidth(), axisGap, false,
            [this] (const juce::String& label) { return axisTextWidth (label); });
        for (const auto& tick : ticks)
        {
            caption (visualiserFrequencyText (tick.value), { area.getX() + tick.labelStart, footer.getY(), tick.labelSize, footer.getHeight() });
            const float x = area.getX() + static_cast<float> (tick.position) * area.getWidth();
            g.setColour (appearance.grid);
            g.drawLine (x, area.getBottom(), x, area.getBottom() + 3.f, appearance.gridWidth);
        }
    }
    else if ((i == 0 && ! threeD) || i == 2)
    {
        const bool milliseconds = i == 2 && opts.waveform == WaveformMode::scope;
        const double duration = i == 0 ? opts.historySeconds : milliseconds ? scopeDuration() : opts.overviewSeconds;
        const auto format = [milliseconds] (double value) { return visualiserNumberText (value) + (milliseconds ? " ms" : " s"); };
        const auto ticks = visualiserLinearTicks (-duration, 0, area.getWidth(), axisGap, false, format,
            [this] (const juce::String& label) { return axisTextWidth (label); });
        for (const auto& tick : ticks)
        {
            caption (format (tick.value), { area.getX() + tick.labelStart, footer.getY(), tick.labelSize, footer.getHeight() });
            const float x = area.getX() + static_cast<float> (tick.position) * area.getWidth();
            g.setColour (appearance.grid);
            g.drawLine (x, area.getBottom(), x, area.getBottom() + 3.f, appearance.gridWidth);
        }
    }
    else if (text.left.isEmpty())
        caption (text.middle, footer.withLeft (area.getX()));
    else
    {
        const auto left = edge (text.left, false);
        if (text.middle.isEmpty())
        {
            const auto w = std::min (axisTextWidth (text.right), std::max (0.f, area.getRight() - left - axisGap));
            caption (text.right, { area.getRight() - w, footer.getY(), w, footer.getHeight() });
        }
        else
        {
            const auto right = edge (text.right, true);
            if (text.middlePosition)
            {
                const float w = axisTextWidth (text.middle);
                const float x = area.getX() + area.getWidth() * static_cast<float> (*text.middlePosition);
                if (x - w * 0.5f >= left + axisGap && x + w * 0.5f <= right - axisGap)
                    caption (text.middle, { x - w * 0.5f, footer.getY(), w, footer.getHeight() });
            }
            else middle (text.middle, left, right);
        }
    }
    juce::Graphics::ScopedSaveState saved (g);
    if (! g.reduceClipRegion (area.toNearestInt())) return;
    if (! shared.snapshot().inputAvailable)
    {
        caption (shared.snapshot().channelLabels.isEmpty()
                     ? I18n::format ("studio.plot.waitingTap", {{ "source", shared.sources().tapName (shared.tap()).toLowerCase() }})
                     : I18n::tr ("studio.channelUnavailable"), area.withHeight (lineHeight).withCentre (area.getCentre()));
        return;
    }
    if (currentPlot == VisualiserPlot::stereo && shared.signalCount() != 2)
    {
        caption (I18n::tr ("studio.twoChannelsRequired"), area.withHeight (lineHeight).withCentre (area.getCentre()));
        return;
    }
    const bool usesSamples = currentPlot == VisualiserPlot::stereo
                          || (currentPlot == VisualiserPlot::waveform && opts.waveform == WaveformMode::scope);
    const bool empty = usesSamples ? shared.raw().empty()
                     : currentPlot == VisualiserPlot::waveform ? shared.waveform().rows.empty() : shared.history().empty();
    if (empty)
    {
        caption (shared.isFrozen() ? I18n::tr ("studio.resumeToCollectAudio") : I18n::tr ("studio.waitingForAudio"), area.withHeight (lineHeight).withCentre (area.getCentre()));
        return;
    }
    if (i == 0 && threeD)
        for (int channel = 0; channel < plottedSignalCount(); ++channel) drawWaterfall (g, signalBounds (area, channel), channel);
    else if (i == 0) drawHistory (g, area);
    if (i == 1) drawSpectrum (g, area);
    if (i == 2) drawWaveform (g, area);
    if (i == 3) drawStereo (g, area);
}

juce::Rectangle<float> AudioVisualiserComponent::signalBounds (juce::Rectangle<float> area, int channel) const
{
    if (plottedSignalCount() == 1) return area;
    const auto gap = axisLineHeight() + axisSpacing();
    const auto height = std::max (0.f, (area.getHeight() - gap) * 0.5f);
    return { area.getX(), area.getY() + static_cast<float> (channel) * (height + gap), area.getWidth(), height };
}

int AudioVisualiserComponent::plottedSignalCount() const
{
    if (currentPlot == VisualiserPlot::spectrogram && ! opts.separateSpectrogramChannels) return 1;
    if (currentPlot == VisualiserPlot::spectrum && ! opts.separateSpectrumChannels) return 1;
    return shared.signalCount();
}

juce::String AudioVisualiserComponent::plottedSignalLabel (int channel) const
{
    if (plottedSignalCount() == 1 && shared.signalCount() == 2)
        return I18n::format ("studio.plot.energyCaption", {{ "pair", shared.inputCaption() }});
    return shared.signalLabel (channel);
}

void AudioVisualiserComponent::drawSignalLegend (juce::Graphics& g, juce::Rectangle<float> bounds, int channel)
{
    g.setColour (traceColour (static_cast<size_t> (currentPlot), channel != 0));
    g.drawLine (bounds.getX(), bounds.getCentreY(), bounds.getX() + 12, bounds.getCentreY(), 2.f);
    drawCaption (g, "plot.axis", plottedSignalLabel (channel), bounds.withTrimmedLeft (17));
}

void AudioVisualiserComponent::drawHistory (juce::Graphics& g, juce::Rectangle<float> area)
{
    if (spectrogram.isNull() || columns == 0) return;
    const auto width = spectrogram.getWidth() / 2;
    const int first = (nextColumn - columns + width) % width;
    // Polls and FFT hops run independently. Position the raster at the last
    // processed sample, including polls that land between two completed rows.
    const auto& data = shared.snapshot();
    const double samples = static_cast<double> (data.rawEndPosition() - data.streamStartSample);
    const double partial = samples - std::round (lastSeconds * data.sampleRate);
    const float phase = static_cast<float> (std::clamp (partial * AudioVisualiserSnapshot::framesPerSecond / data.sampleRate, 0.0, 1.0));
    const VisualiserBandAxis axis { opts.historyFrequency.scale, textureBands };
    for (int channel = 0; channel < plottedSignalCount(); ++channel)
    {
        auto r = signalBounds (area, channel);
        const float inset = r.getHeight() * static_cast<float> (axis.centre (0) - axis.spacing() / 2);
        r = r.reduced (0.f, inset);
        juce::Graphics::ScopedSaveState saved (g);
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        const float columnWidth = r.getWidth() / static_cast<float> (width);
        g.addTransform (juce::AffineTransform::scale (columnWidth, r.getHeight() / textureBands)
                            .translated (r.getX() - phase * columnWidth, r.getY()));
        g.drawImage (spectrogram, width - columns, 0, columns + 1, textureBands,
                     first, channel * textureBands, columns + 1, textureBands);
    }
}

void AudioVisualiserComponent::drawSpectrum (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto history = shared.history();
    if (history.empty()) return;
    const bool bars = opts.spectrum == SpectrumMode::bars;
    const auto draw = [&] (std::span<const float> levels, bool peak, int channel)
    {
        const auto count = static_cast<int> (levels.size());
        juce::Path path;
        const VisualiserBandAxis axis { opts.spectrumFrequency.scale, count };
        const auto width = r.getWidth() * static_cast<float> (axis.spacing());
        const auto ink = traceColour (1, channel != 0);
        if (peak) g.setColour (ink.withMultipliedAlpha (appearance.peakOpacity));
        const auto point = [&] (size_t i)
        {
            return juce::Point<float> (r.getX() + r.getWidth() * static_cast<float> (axis.centre (static_cast<int> (i))),
                r.getY() + r.getHeight() * std::clamp (-peakDb (levels[i]) / static_cast<float> (opts.spectrumFrequency.levelRange), 0.f, 1.f));
        };
        if (bars)
        {
            for (size_t i = 0; i < levels.size(); ++i)
            {
                const auto p = point (i);
                const auto channelWidth = width / static_cast<float> (plottedSignalCount());
                const float bar = std::max (0.75f, channelWidth - std::min (2.0f, channelWidth * 0.27f));
                const auto x = p.x + (plottedSignalCount() == 2 ? (channel == 0 ? -0.25f : 0.25f) * width : 0.f);
                if (! peak)
                    g.setGradientFill (juce::ColourGradient (ink.withMultipliedAlpha (appearance.barTop), 0, p.y,
                                                            ink.withMultipliedAlpha (appearance.barBottom), 0, r.getBottom(), false));
                g.fillRect (x - bar * 0.5f, p.y, bar, peak ? appearance.barPeakHeight : r.getBottom() - p.y);
            }
        }
        else
        {
            const auto pixels = static_cast<size_t> (std::clamp (std::ceil (r.getWidth() * g.getInternalContext().getPhysicalPixelScaleFactor()), 1.f, 4096.f));
            VisualiserTrace::forEachExtremum (levels.size(), pixels, [&] (size_t i) { return levels[i]; },
                [&] (size_t i) { if (i == 0) path.startNewSubPath (point (i)); else path.lineTo (point (i)); });
        }
        if (bars) return;
        if (peak)
        {
            g.fillPath (VisualiserPeakStroke::create (path, appearance.peakWidth, appearance.peakDash));
        }
        else
        {
            juce::Path fill (path);
            fill.lineTo (r.getX() + r.getWidth() * static_cast<float> (axis.centre (count - 1)), r.getBottom());
            fill.lineTo (r.getX() + r.getWidth() * static_cast<float> (axis.centre (0)), r.getBottom());
            fill.closeSubPath();
            g.setGradientFill (juce::ColourGradient (ink.withMultipliedAlpha (appearance.curveFillTop), 0, r.getY(),
                                                     ink.withMultipliedAlpha (appearance.curveFillBottom), 0, r.getBottom(), false));
            g.fillPath (fill);
            g.setColour (ink);
            g.strokePath (path, juce::PathStrokeType (appearance.traceWidth, juce::PathStrokeType::curved));
        }
    };
    for (int channel = 0; channel < plottedSignalCount(); ++channel)
    {
        draw (shared.spectrum (static_cast<size_t> (channel)), false, channel);
        if (opts.peakHold) draw (shared.peakSpectrum (static_cast<size_t> (channel)), true, channel);
    }
}

void AudioVisualiserComponent::drawWaveform (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto& data = shared.snapshot();
    const auto raw = shared.raw();
    const auto limit = waveformRange();
    for (size_t c = 0; c < static_cast<size_t> (shared.signalCount()); ++c)
    {
        auto channel = r;
        if (! opts.overlay && shared.signalCount() == 2) channel = signalBounds (r, static_cast<int> (c));
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (channel.toNearestInt());
        const auto zero = channel.getCentreY();
        const auto amplitudeY = [&] (float value) { return zero - std::clamp (value / limit, -1.f, 1.f) * channel.getHeight() * 0.48f; };
        if (! opts.overlay || c == 0)
        {
            g.setColour (appearance.reference);
            g.fillRect (r.getX(), static_cast<float> (juce::roundToInt (zero)) + (1.f - appearance.referenceWidth) * 0.5f,
                        r.getWidth(), appearance.referenceWidth);
        }
        g.setColour (traceColour (2, c != 0));
        if (opts.waveform == WaveformMode::overview)
        {
            const auto visible = shared.waveform();
            if (visible.rows.empty()) continue;
            const auto beginning = visible.beginning;
            const auto xAt = [&] (double t)
            {
                return r.getX() + r.getWidth() * static_cast<float> ((std::max (beginning, t) - beginning) / opts.overviewSeconds);
            };
            juce::Path envelope;
            envelope.preallocateSpace (static_cast<int> (visible.rows.size()) * 12 + 8);
            // A missing capture interval has no measured extrema to interpolate.
            for (size_t first = 0; first < visible.rows.size();)
            {
                auto end = first;
                do
                {
                    const auto& row = visible[end];
                    const auto x = xAt (row.seconds - row.sampleCount / data.sampleRate);
                    const auto y = amplitudeY (opts.waveformRms ? row.rms[c] : row.maximum[c]);
                    if (end == first) envelope.startNewSubPath (x, y); else envelope.lineTo (x, y);
                    envelope.lineTo (xAt (row.seconds), y);
                    ++end;
                }
                while (end < visible.rows.size()
                       && std::llround ((visible[end].seconds - visible[end - 1].seconds) * data.sampleRate) == visible[end].sampleCount);
                for (auto it = end; it != first;)
                {
                    const auto& row = visible[--it];
                    const auto y = amplitudeY (opts.waveformRms ? -row.rms[c] : row.minimum[c]);
                    envelope.lineTo (xAt (row.seconds), y);
                    envelope.lineTo (xAt (row.seconds - row.sampleCount / data.sampleRate), y);
                }
                envelope.closeSubPath();
                first = end;
            }
            const auto ink = traceColour (2, c != 0);
            g.setColour (ink.withMultipliedAlpha (opts.overlay ? appearance.overlayFill : appearance.envelopeFill));
            g.fillPath (envelope);
            g.setColour (ink.withMultipliedAlpha (appearance.envelopeStroke));
            g.strokePath (envelope, juce::PathStrokeType (appearance.envelopeWidth));
        }
        else if (opts.waveform == WaveformMode::scope && data.sampleRate > 0)
        {
            const auto samples = std::max (1, juce::roundToInt (data.sampleRate * scopeDuration() / 1000));
            const auto count = std::min (raw.size(), static_cast<size_t> (samples));
            juce::Path path;
            const auto first = raw.size() - count;
            const auto point = [&] (size_t i)
            {
                return juce::Point<float> (r.getRight() - r.getWidth() * static_cast<float> (count - i - 1) / static_cast<float> (samples),
                                           amplitudeY (raw[first + i][c]));
            };
            if (count == 0) continue;
            const auto pixels = static_cast<size_t> (std::clamp (std::ceil (r.getWidth() * g.getInternalContext().getPhysicalPixelScaleFactor()), 1.f, 4096.f));
            VisualiserTrace::forEachExtremum (count, pixels, [&] (size_t i) { return raw[first + i][c]; },
                [&] (size_t i) { if (i == 0) path.startNewSubPath (point (i)); else path.lineTo (point (i)); });
            g.strokePath (path, juce::PathStrokeType (appearance.traceWidth));
        }
    }
}
