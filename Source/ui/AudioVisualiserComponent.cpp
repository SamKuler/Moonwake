#include "AudioVisualiserComponent.h"
#include "VisualiserPeakStroke.h"
#include "VisualiserEnvelope.h"
#include "VisualiserColourMaps.h"
#include "VisualiserTrace.h"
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

AudioVisualiserComponent::AudioVisualiserComponent (AudioVisualiserDisplay& display, JuceSkinAdapter& skin, std::optional<VisualiserPlot> plot, AudioVisualiserToolbar* navigation)
    : shared (display), adapter (skin), data (display.snapshot()), opts (display.options()),
      singlePlot (plot), navigationTools (navigation)
{
    setName ("Output visualizer");
    if (singlePlot)
    {
        focusedPanel = static_cast<int> (*singlePlot);
        setName (visualiserPlotTitles[static_cast<size_t> (*singlePlot)]);
    }
    else
    {
        localTools = std::make_unique<AudioVisualiserToolbar> (display, skin, this, true);
        addAndMakeVisible (*localTools);
        localTools->setExplicitFocusOrder (1);
    }
    for (size_t i = 0; i < focus.size(); ++i)
    {
        if (singlePlot && i != static_cast<size_t> (*singlePlot)) continue;
        addAndMakeVisible (settings[i]);
        settings[i].setButtonText ("Options");
        settings[i].setTitle (juce::String (visualiserPlotTitles[i]) + " options");
        settings[i].setTooltip (settings[i].getTitle());
        settings[i].setExplicitFocusOrder (5 + 2 * static_cast<int> (i));
        settings[i].onClick = [this, i] { settingsMenu (i); };
        if (singlePlot) continue;
        addAndMakeVisible (focus[i]);
        focus[i].setExplicitFocusOrder (6 + 2 * static_cast<int> (i));
        focus[i].onClick = [this, i] { focusPanel (focusedPanel == static_cast<int> (i) ? -1 : static_cast<int> (i)); };
    }
}

AudioVisualiserComponent::~AudioVisualiserComponent() { shared.setVisible (*this, false); }

void AudioVisualiserComponent::setWindowActions (std::function<void (VisualiserPlot)> open, std::function<bool (VisualiserPlot)> isOpen)
{
    openWindow = open;
    for (auto* tools : { navigationTools, localTools.get() })
        if (tools) tools->setWindowAction ("Open window", "Choose an analysis plot to open in a window", "openWindow",
            [tools, open, isOpen] { tools->showWindowsMenu (open, isOpen); });
}

AudioVisualiserToolbar* AudioVisualiserComponent::toolbar()
{
    return navigationTools && getProperties()[JuceSkinAdapter::presentationProperty].toString() == "plotsOnly"
        ? navigationTools : localTools.get();
}

void AudioVisualiserComponent::refreshVisibility()
{
    auto* peer = getPeer();
    const bool showing = isShowing() && peer && peer->isShowing() && ! peer->isMinimised() && ! getLocalBounds().isEmpty();
    if (active == showing) return;
    active = showing;
    shared.setVisible (*this, showing);
    if (! showing) releaseSpectrogram();
}

void AudioVisualiserComponent::visibilityChanged() { triggerAsyncUpdate(); }
void AudioVisualiserComponent::parentHierarchyChanged() { triggerAsyncUpdate(); }

void AudioVisualiserComponent::refreshStyles()
{
    if (getParentComponent() == nullptr) return;
    auto nextAxis = adapter.slotTextStyleFor (*this, target, "plot.axis", contextFor ({ 0, 0, 256, 32 }));
    if (! nextAxis || ! axisStyle || axisStyle->font != nextAxis->font || axisStyle->horizontalInset != nextAxis->horizontalInset)
        widestMeterLabel.reset();
    axisStyle = std::move (nextAxis);
    if (const auto resolved = adapter.controlStyleFor (*this, target))
    {
        if (resolved->energyLow != style.energyLow || resolved->energyMid != style.energyMid || resolved->energyHigh != style.energyHigh)
            spectrogram = {};
        style = *resolved;
    }
    for (size_t i = 0; i < focus.size(); ++i)
    {
        if (singlePlot && i != static_cast<size_t> (*singlePlot)) continue;
        adapter.applyActionIcon (settings[i], *this, target, "plot.options", "plot.focus", "more");
        if (singlePlot) continue;
        adapter.applyActionIcon (focus[i], *this, target, "plot.icon", "plot.focus",
                                 focusedPanel == static_cast<int> (i) ? "restorePlot" : "expandPlot");
    }
}
void AudioVisualiserComponent::lookAndFeelChanged()
{
    resized();
    repaint();
}
void AudioVisualiserComponent::displayChanged()
{
    if (cachedRate != data.sampleRate || epoch != data.epoch || dropped != data.droppedFrames
        || cachedOptions.historyFrequency != opts.historyFrequency || cachedOptions.palettes[0] != opts.palettes[0]
        || cachedOptions.historySeconds != opts.historySeconds)
        spectrogram = {};
    const auto geometry = [] (const VisualiserOptions& o)
    {
        return std::tie (o.spectrogram, o.historyFrequency, o.spectrumFrequency, o.historySeconds, o.waveform,
                         o.overviewSeconds, o.scopeMs, o.amplitude, o.stereo);
    };
    const bool newLayout = onReadoutLayoutChanged && (epoch != data.epoch || cachedRate != data.sampleRate
                                                       || geometry (cachedOptions) != geometry (opts));
    cachedRate = data.sampleRate;
    cachedOptions = opts;
    epoch = data.epoch;
    dropped = data.droppedFrames;
    if (newLayout) onReadoutLayoutChanged();
    if (focusedPanel <= 0) updateSpectrogram();
    repaint();
}

void AudioVisualiserComponent::focusPanel (int panel)
{
    focusedPanel = panel;
    if (focusedPanel > 0) releaseSpectrogram();
    resized();
    const auto reduce = adapter.reduceMotionFor (*this, target);
    fade.start (reduce ? 1.0f : 0.5f, 1.0f, reduce ? 0 : 125, [this] (float opacity) { setAlpha (opacity); });
}
bool AudioVisualiserComponent::restoreGrid()
{
    if (singlePlot || focusedPanel < 0) return false;
    focusPanel (-1);
    return true;
}
void AudioVisualiserComponent::resized()
{
    // The layout host installs the renderer and scale before requesting layout.
    refreshStyles();
    if (active && focusedPanel <= 0) updateSpectrogram();
    const int gap = juce::roundToInt (style.itemGap.value_or (8));
    auto area = getLocalBounds();
    if (auto* tools = toolbar())
    {
        localTools->setVisible (tools == localTools.get());
        if (localTools->isVisible())
        {
            localTools->setBounds (area.removeFromTop (32));
            localTools->resized();
            area.removeFromTop (gap);
        }
        tools->refresh();
    }
    if (singlePlot)
    {
        const auto i = static_cast<size_t> (*singlePlot);
        panels[i] = area;
        auto h = plotHeader (i);
        placeSourceActions (adapter, h, 0, { &settings[i] }, true);
        return;
    }
    const auto allPlots = area;
    const int rowsHeight = std::max (0, area.getHeight() - gap);
    const int minimumRow = 2 * juce::roundToInt (style.padding.value_or (10)) + 32 + 6 + 20 + 80;
    const int preferredTop = juce::roundToInt (static_cast<float> (rowsHeight) * 0.58f);
    auto top = area.removeFromTop (std::min (preferredTop, std::max (rowsHeight / 2, rowsHeight - minimumRow)));
    area.removeFromTop (gap);
    auto divide = [gap] (juce::Rectangle<int>& row)
    {
        auto wide = row.removeFromLeft ((row.getWidth() - gap) * 2 / 3);
        row.removeFromLeft (gap);
        return wide;
    };
    const auto upper = divide (top), lower = divide (area);
    panels = { upper, top, lower, area };
    if (focusedPanel >= 0) panels[static_cast<size_t> (focusedPanel)] = allPlots;
    for (size_t i = 0; i < focus.size(); ++i)
    {
        const bool focused = focusedPanel == static_cast<int> (i);
        focus[i].setVisible (focusedPanel < 0 || focused);
        settings[i].setVisible (focus[i].isVisible());
        if (! focus[i].isVisible()) continue;
        auto h = plotHeader (i);
        focus[i].setButtonText (focused ? "Restore" : "Expand");
        focus[i].setTitle (focus[i].getButtonText() + " " + visualiserPlotTitles[i]);
        focus[i].setTooltip (focus[i].getTitle());
        placeSourceActions (adapter, h, 2, { &settings[i], &focus[i] }, true);
    }
}


juce::Rectangle<int> AudioVisualiserComponent::plotHeader (size_t i) const
{
    const auto padding = juce::roundToInt (style.padding.value_or (10));
    auto area = panels[i].reduced (padding, singlePlot ? 0 : padding);
    return area.removeFromTop (32).withTrimmedLeft (singlePlot ? std::max (0, titleLeadingInset - padding) : 0);
}

void AudioVisualiserComponent::setTitleLeadingInset (int inset)
{
    if (titleLeadingInset == inset) return;
    titleLeadingInset = inset;
    resized();
}

juce::Point<int> AudioVisualiserComponent::minimumPlotSize()
{
    jassert (singlePlot);
    const auto i = static_cast<size_t> (*singlePlot);
    const int padding = juce::roundToInt (style.padding.value_or (10));
    const auto header = plotHeader (i).toFloat().withSizeKeepingCentre (512, 32);
    const auto title = adapter.slotTextStyleFor (*this, target, "plot.title", contextFor (header));
    const auto font = title ? title->font : getLookAndFeel().getPopupMenuFont();
    const int titleWidth = juce::GlyphArrangement::getStringWidthInt (font, visualiserPlotTitles[i])
        + juce::roundToInt (title ? title->horizontalInset : 0.f);
    const auto action = sourceActionWidth (adapter, settings[i], 32);
    const int axes = static_cast<int> (std::ceil (axisGutter (i) + axisSpacing() + minimumFooterWidth (i)));
    return { std::max (std::max (padding, titleLeadingInset) + titleWidth + 8 + action + padding, 2 * padding + axes),
             32 + padding + juce::roundToInt (3 * axisLineHeight()) + 80 };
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
    const auto tones = colours (plot);
    const auto palette = opts.palettes[plot];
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
    return std::min (data.sampleRate > 0 ? data.sampleRate / 2 : 20000.0, static_cast<double> (f.maximumHz));
}

void AudioVisualiserComponent::releaseSpectrogram()
{
    spectrogram = {};
    std::vector<uint8_t>().swap (heights);
    historyBank = {};
}

void AudioVisualiserComponent::updateSpectrogram()
{
    const auto& f = opts.historyFrequency;
    const int width = opts.historySeconds * AudioVisualiserSnapshot::framesPerSecond;
    if (spectrogram.isNull())
    {
        spectrogram = juce::Image (juce::Image::RGB, width, textureBands, true, juce::SoftwareImageType());
        heights.assign (static_cast<size_t> (width * textureBands), 0);
        historyBank.prepare (data.sampleRate, maximumHz (f), f.scale, textureBands);
        columns = nextColumn = 0;
        lastSeconds = -1;
    }
    if (data.history.empty()) return;
    const auto first = data.history.end() - std::min<size_t> (data.history.size(), static_cast<size_t> (width));
    auto it = std::upper_bound (first, data.history.end(), lastSeconds,
        [] (double t, const VisualiserHistoryRow& row) { return t < row.seconds; });
    if (it == data.history.end()) return;
    std::array<juce::Colour, 256> palette;
    for (size_t i = 0; i < palette.size(); ++i)
    {
        float t = static_cast<float> (i) / 255;
        palette[i] = energyColour (0, t);
    }
    juce::Image::BitmapData pixels (spectrogram, juce::Image::BitmapData::readWrite);
    std::array<float, textureBands> power;
    for (; it != data.history.end(); ++it)
    {
        historyBank.project (*it, power);
        for (size_t b = 0; b < power.size(); ++b)
        {
            const auto level = static_cast<uint8_t> (juce::roundToInt (255 * std::clamp (1 + peakDb (power[b]) / static_cast<float> (f.levelRange), 0.f, 1.f)));
            pixels.setPixelColour (nextColumn, textureBands - 1 - static_cast<int> (b), palette[level]);
            heights[static_cast<size_t> (nextColumn * textureBands) + b] = level;
        }
        lastSeconds = it->seconds;
        nextColumn = (nextColumn + 1) % width;
        columns = std::min (columns + 1, width);
    }
}

void AudioVisualiserComponent::drawCaption (juce::Graphics& g, juce::StringRef slot, const juce::String& text, juce::Rectangle<float> bounds)
{
    auto ctx = contextFor (bounds);
    ctx.primaryText = text;
    adapter.drawCustomSlot (g, *this, target, slot, SkinRenderTarget::label, ctx, slot);
}

void AudioVisualiserComponent::paint (juce::Graphics& g)
{
    for (int i = 0; i < 4; ++i) if (focusedPanel < 0 || focusedPanel == i) drawPanel (g, i);
}

int AudioVisualiserComponent::scopeDuration() const
{
    for (int ms : { 100, 50, 20, 10, 5 })
        if (ms <= opts.scopeMs && data.sampleRate * ms / 1000 <= AudioVisualiserSnapshot::rawCapacity) return ms;
    return std::max (1, static_cast<int> (1000 * AudioVisualiserSnapshot::rawCapacity / data.sampleRate));
}

float AudioVisualiserComponent::waveformRange() const
{
    if (opts.amplitude > 0) return opts.amplitude;
    float max = minimumAutoAmplitude;
    if (opts.waveform == WaveformMode::scope)
    {
        const auto count = std::min (data.raw.size(), static_cast<size_t> (std::ceil (scopeDuration() * data.sampleRate / 1000)));
        for (auto it = data.raw.end() - count; it != data.raw.end(); ++it)
            max = std::max ({ max, std::abs ((*it)[0]), std::abs ((*it)[1]) });
    }
    else max = std::max (max, VisualiserEnvelope::visible (data, opts.overviewSeconds).peak());
    return std::exp2 (std::ceil (std::log2 (max)));
}

namespace
{
juce::String frequencyText (double hz)
{
    if (hz < 1000) return juce::String (juce::roundToInt (hz)) + " Hz";
    const auto khz = hz / 1000;
    return juce::String (khz, std::abs (khz - std::round (khz)) < 0.0001 ? 0 : 2) + " kHz";
}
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
    return std::max (4.f, style.itemGap.value_or (8.f) * 0.6f);
}

float AudioVisualiserComponent::axisGutter (size_t plot) const
{
    // Paired plots in the overview share the same left axis width.
    if (plot % 2 == 0)
        return std::max ({ axisTextWidth (frequencyText (maximumHz (opts.historyFrequency))), axisTextWidth ("100 Hz"),
                           axisTextWidth (data.channelLabels[data.pair.left]), axisTextWidth (data.channelLabels[data.pair.right]) });
    return std::max (axisTextWidth (juce::String (-opts.spectrumFrequency.levelRange)), axisTextWidth ("0 dBFS"));
}

AudioVisualiserComponent::Footer AudioVisualiserComponent::plotFooter (size_t plot) const
{
    if (plot < 2)
    {
        const auto& f = plot == 0 ? opts.historyFrequency : opts.spectrumFrequency;
        const double high = maximumHz (f);
        const auto lowText = frequencyText (visualiserFrequency (0, high, f.scale));
        if (plot == 1)
        {
            const double tick = f.scale != VisualiserScale::linear && high >= 2000 ? 1000.0 : high * 0.5;
            return { lowText, frequencyText (tick), frequencyText (high), visualiserPosition (tick, high, f.scale) };
        }
        const auto duration = juce::String (opts.historySeconds) + " s";
        const auto range = juce::String (-f.levelRange) + " to 0 dBFS";
        if (opts.spectrogram == SpectrogramMode::waterfall)
            return { {}, lowText + " to " + frequencyText (high) + "    /    " + duration + "    /    " + range, {}, {} };
        return { "-" + duration, range, "0 s", {} };
    }
    if (plot == 2)
    {
        const bool scope = opts.waveform == WaveformMode::scope;
        return { "-" + juce::String (scope ? scopeDuration() : opts.overviewSeconds) + (scope ? " ms" : " s"),
                 visualiserAmplitudeLabel (waveformRange()) + " FS", scope ? "0 ms" : "0 s", {} };
    }
    static constexpr std::array descriptions { "M / S", "L / R", "Relative energy", "L / R / time" };
    return { descriptions[static_cast<size_t> (opts.stereo)], {},
             data.channelLabels.size() == 1 ? juce::String ("Mono") : "Correlation  " + juce::String (data.correlation, 2), {} };
}

float AudioVisualiserComponent::minimumFooterWidth (size_t plot)
{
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
            float width = axisTextWidth ("Correlation  -0.00");
            for (int hundredths = -100; hundredths <= 100; ++hundredths)
                width = std::max (width, axisTextWidth ("Correlation  " + juce::String (hundredths / 100.0, 2)));
            widestMeterLabel = width;
        }
        right = *widestMeterLabel;
    }
    if (text.middle.isEmpty()) return left + gap + right;
    if (plot == 2 && opts.amplitude == 0)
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
    auto area = panels[i].toFloat();
    adapter.drawCustomSlot (g, *this, target, "plot.surface", SkinRenderTarget::surface, contextFor (area), visualiserPlotTitles[i]);
    const auto header = plotHeader (i).toFloat();
    const auto padding = style.padding.value_or (10);
    area = area.reduced (padding, 0).withTrimmedTop (singlePlot ? 0.f : padding).withTrimmedBottom (padding);
    area.removeFromTop (32);
    drawCaption (g, "plot.title", visualiserPlotTitles[i], header.withRight (static_cast<float> (settings[i].getX()) - 2));
    const float lineHeight = axisLineHeight();
    auto footer = area.removeFromBottom (lineHeight + 4).withTrimmedTop (4);
    area.removeFromBottom (lineHeight * 0.5f);
    area.removeFromTop (lineHeight * 0.5f + 1);
    const bool threeD = (i == 0 && opts.spectrogram == SpectrogramMode::waterfall) || (i == 3 && opts.stereo == StereoMode::trail);
    const auto& f = i == 0 ? opts.historyFrequency : opts.spectrumFrequency;
    const double high = maximumHz (f);
    const float axisGap = axisSpacing();
    const float gutter = axisGutter (i);
    const auto axis = area.removeFromLeft (gutter + axisGap).withTrimmedRight (axisGap);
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
        yTick (frequencyText (high), 0);
        float lastY = area.getY();
        for (const int hz : { 10000, 1000, 100 })
        {
            const auto frac = 1.f - static_cast<float> (visualiserPosition (hz, high, f.scale));
            const float y = area.getY() + frac * area.getHeight();
            if (y - lastY >= lineHeight && area.getBottom() - y >= lineHeight)
            {
                yTick (frequencyText (hz), frac);
                lastY = y;
            }
        }
        yTick (frequencyText (visualiserFrequency (0, high, f.scale)), 1);
    }
    else if (i == 1)
    {
        for (int tick = 0; tick <= 3; ++tick)
        {
            const float fraction = static_cast<float> (tick) / 3;
            yTick (tick == 0 ? juce::String ("0 dBFS") : juce::String (-f.levelRange * tick / 3), fraction);
            const auto y = area.getY() + area.getHeight() * fraction;
            g.setColour (style.gridColour.value_or (juce::Colours::grey));
            g.drawLine (area.getX(), y, area.getRight(), y, 0.65f);
        }
    }
    else if (i == 2 && ! opts.overlay)
    {
        yTick (data.channelLabels[data.pair.left], 0.25f);
        yTick (data.channelLabels[data.pair.right], 0.75f);
    }

    const auto text = plotFooter (i);
    if (text.left.isEmpty())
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
    if (i == 0 && threeD) drawWaterfall (g, area);
    else if (i == 0) drawHistory (g, area);
    if (i == 1) drawSpectrum (g, area);
    if (i == 2) drawWaveform (g, area);
    if (i == 3) drawStereo (g, area);
}

void AudioVisualiserComponent::drawHistory (juce::Graphics& g, juce::Rectangle<float> r)
{
    if (spectrogram.isNull() || columns == 0) return;
    const auto width = spectrogram.getWidth();
    const int first = (nextColumn - columns + width) % width;
    const VisualiserBandAxis axis { opts.historyFrequency.scale, textureBands };
    const float inset = r.getHeight() * static_cast<float> (axis.centre (0) - axis.spacing() / 2);
    r = r.reduced (0.f, inset);
    juce::Graphics::ScopedSaveState saved (g);
    g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
    g.addTransform (juce::AffineTransform::scale (r.getWidth() / static_cast<float> (width), r.getHeight() / textureBands)
                        .translated (r.getX(), r.getY()));
    int cursor = width - columns;
    const auto draw = [&] (int start, int count)
    {
        if (count <= 0) return;
        g.drawImage (spectrogram, cursor, 0, count, textureBands, start, 0, count, textureBands);
        cursor += count;
    };
    const auto count = std::min (width - first, columns);
    draw (first, count);
    draw (0, columns - count);
}

void AudioVisualiserComponent::drawSpectrum (juce::Graphics& g, juce::Rectangle<float> r)
{
    if (data.history.empty()) return;
    const bool bars = opts.spectrum == SpectrumMode::bars;
    const auto draw = [&] (std::span<const float> levels, bool peak)
    {
        const auto count = static_cast<int> (levels.size());
        juce::Path path;
        const VisualiserBandAxis axis { opts.spectrumFrequency.scale, count };
        const auto width = r.getWidth() * static_cast<float> (axis.spacing());
        const auto ink = traceColour (1, peak);
        g.setColour (ink.withMultipliedAlpha (peak ? 0.9f : 0.78f));
        const auto point = [&] (size_t i)
        {
            return juce::Point<float> (r.getX() + r.getWidth() * static_cast<float> (axis.centre (static_cast<int> (i))),
                r.getY() + r.getHeight() * std::clamp (-peakDb (levels[i]) / opts.spectrumFrequency.levelRange, 0.f, 1.f));
        };
        if (bars)
        {
            for (size_t i = 0; i < levels.size(); ++i)
            {
                const auto p = point (i);
                const float bar = std::max (0.75f, width - std::min (2.0f, width * 0.27f));
                if (! peak)
                    g.setGradientFill (juce::ColourGradient (ink.withMultipliedAlpha (0.86f), 0, p.y,
                                                            ink.withMultipliedAlpha (0.28f), 0, r.getBottom(), false));
                g.fillRect (p.x - bar * 0.5f, p.y, bar, peak ? 1.0f : r.getBottom() - p.y);
            }
        }
        else
        {
            const auto pixels = static_cast<size_t> (std::clamp (std::ceil (r.getWidth() * g.getInternalContext().getPhysicalPixelScaleFactor()), 1.f, 4096.f));
            VisualiserTrace::forEachExtremum (levels.size(), pixels, [&] (size_t i) { return levels[i]; },
                [&] (size_t i) { if (i == 0) path.startNewSubPath (point (i)); else path.lineTo (point (i)); });
        }
        if (bars) return;
        const float stroke = style.traceWidth.value_or (1.05f);
        if (peak)
        {
            g.fillPath (VisualiserPeakStroke::create (path, std::max (0.8f, stroke * 0.8f)));
        }
        else
        {
            juce::Path fill (path);
            fill.lineTo (r.getX() + r.getWidth() * static_cast<float> (axis.centre (count - 1)), r.getBottom());
            fill.lineTo (r.getX() + r.getWidth() * static_cast<float> (axis.centre (0)), r.getBottom());
            fill.closeSubPath();
            g.setGradientFill (juce::ColourGradient (ink.withMultipliedAlpha (0.13f), 0, r.getY(),
                                                     ink.withMultipliedAlpha (0.015f), 0, r.getBottom(), false));
            g.fillPath (fill);
            g.setColour (ink);
            g.strokePath (path, juce::PathStrokeType (stroke, juce::PathStrokeType::curved));
        }
    };
    draw (shared.spectrum(), false);
    if (opts.peakHold) draw (shared.peakSpectrum(), true);
}

void AudioVisualiserComponent::drawWaveform (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto limit = waveformRange();
    for (size_t c = 0; c < 2; ++c)
    {
        auto channel = r;
        if (! opts.overlay) channel = c == 0 ? r.withHeight (r.getHeight() / 2) : r.withTrimmedTop (r.getHeight() / 2);
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (channel.toNearestInt());
        const auto zero = channel.getCentreY();
        const auto amplitudeY = [&] (float value) { return zero - std::clamp (value / limit, -1.f, 1.f) * channel.getHeight() * 0.48f; };
        g.setColour (style.gridColour.value_or (juce::Colours::grey));
        g.drawHorizontalLine (juce::roundToInt (zero), r.getX(), r.getRight());
        g.setColour (traceColour (2, c != 0));
        if (opts.waveform == WaveformMode::overview && ! data.history.empty())
        {
            const auto visible = VisualiserEnvelope::visible (data, opts.overviewSeconds);
            if (visible.rows.empty()) continue;
            const auto beginning = visible.beginning;
            const auto first = visible.rows.begin();
            const auto xAt = [&] (double t)
            {
                return r.getX() + r.getWidth() * static_cast<float> ((std::max (beginning, t) - beginning) / opts.overviewSeconds);
            };
            juce::Path envelope;
            envelope.preallocateSpace (static_cast<int> (visible.rows.end() - first) * 12 + 8);
            for (auto it = first; it != visible.rows.end(); ++it)
            {
                const auto x = xAt (it->seconds - it->sampleCount / data.sampleRate);
                const auto y = amplitudeY (it->maximum[c]);
                if (it == first) envelope.startNewSubPath (x, y); else envelope.lineTo (x, y);
                envelope.lineTo (xAt (it->seconds), y);
            }
            for (auto it = visible.rows.end(); it != first;)
            {
                --it;
                const auto y = amplitudeY (it->minimum[c]);
                envelope.lineTo (xAt (it->seconds), y);
                envelope.lineTo (xAt (it->seconds - it->sampleCount / data.sampleRate), y);
            }
            envelope.closeSubPath();
            const auto ink = traceColour (2, c != 0);
            g.setColour (ink.withMultipliedAlpha (opts.overlay ? 0.16f : 0.25f));
            g.fillPath (envelope);
            g.setColour (ink.withMultipliedAlpha (0.84f));
            g.strokePath (envelope, juce::PathStrokeType (std::max (0.8f, style.traceWidth.value_or (1.05f) * 0.73f)));
        }
        else if (opts.waveform == WaveformMode::scope && data.sampleRate > 0)
        {
            const auto samples = std::max (1, juce::roundToInt (data.sampleRate * scopeDuration() / 1000));
            const auto count = std::min (data.raw.size(), static_cast<size_t> (samples));
            juce::Path path;
            const auto first = data.raw.size() - count;
            const auto point = [&] (size_t i)
            {
                return juce::Point<float> (r.getRight() - r.getWidth() * static_cast<float> (count - i - 1) / samples,
                                           amplitudeY (data.raw[first + i][c]));
            };
            if (count == 0) continue;
            const auto pixels = static_cast<size_t> (std::clamp (std::ceil (r.getWidth() * g.getInternalContext().getPhysicalPixelScaleFactor()), 1.f, 4096.f));
            VisualiserTrace::forEachExtremum (count, pixels, [&] (size_t i) { return data.raw[first + i][c]; },
                [&] (size_t i) { if (i == 0) path.startNewSubPath (point (i)); else path.lineTo (point (i)); });
            g.strokePath (path, juce::PathStrokeType (style.traceWidth.value_or (1.05f)));
        }
    }
}
