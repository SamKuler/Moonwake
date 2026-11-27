#include "AudioVisualiserComponent.h"
#include "SourcePanelActions.h"

namespace
{
constexpr auto target = SkinRenderTarget::visualizer;
constexpr std::array titles { "Spectrogram", "Spectrum", "Waveform", "Stereo image" };

auto peakDb (float power) { return juce::Decibels::gainToDecibels (std::sqrt (power), -120.0f); }
SkinRenderContext contextFor (juce::Rectangle<float> bounds)
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = bounds;
    return context;
}
}

AudioVisualiserComponent::AudioVisualiserComponent (AudioVisualiserDisplay& display, JuceSkinAdapter& skin, Host hostType)
    : host (hostType), shared (display), adapter (skin), data (display.snapshot()), opts (display.options())
{
    setName ("Output visualizer");
    int order = 1;
    for (auto* c : std::initializer_list<juce::Component*> { &freeze, &clear, &pairs, &window })
    {
        addAndMakeVisible (c);
        c->setExplicitFocusOrder (order++);
    }
    if (host == Host::embedded)
    {
        trackLabel.setTitle ("Current track");
        addAndMakeVisible (trackLabel);
    }
    addAndMakeVisible (status);
    addAndMakeVisible (pairLabel);
    pairs.setTitle ("Output channel pair");
    pairs.setTooltip ("Choose the output channels to analyse");
    clear.setTitle ("Clear analysis history");
    clear.setTooltip (clear.getTitle());
    freeze.setTooltip ("Hold the displayed frame");
    window.setTooltip ("Open the visualizer in a separate window");
    clear.onClick = [this] { shared.clear(); };
    freeze.onClick = [this] { shared.setFrozen (freeze.getToggleState()); };
    window.onClick = [this] { if (windowAction) windowAction(); };
    pairs.onChange = [this]
    {
        const int i = pairs.getSelectedItemIndex();
        if (juce::isPositiveAndBelow (i, static_cast<int> (choices.size())))
            shared.selectPair (choices[static_cast<size_t> (i)]);
    };
    for (size_t i = 0; i < focus.size(); ++i)
    {
        addAndMakeVisible (settings[i]);
        settings[i].setButtonText ("Options");
        settings[i].setTitle (juce::String (titles[i]) + " options");
        settings[i].setTooltip (settings[i].getTitle());
        settings[i].setExplicitFocusOrder (order++);
        settings[i].onClick = [this, i] { settingsMenu (i); };
        addAndMakeVisible (focus[i]);
        focus[i].setExplicitFocusOrder (order++);
        focus[i].onClick = [this, i] { focusPanel (focusedPanel == static_cast<int> (i) ? -1 : static_cast<int> (i)); };
    }
}

AudioVisualiserComponent::~AudioVisualiserComponent() { shared.setVisible (*this, false); }

void AudioVisualiserComponent::setWindowAction (juce::String name, juce::String tooltip, juce::String icon, std::function<void()> action)
{
    windowIcon = std::move (icon);
    window.setButtonText (name);
    window.setTitle (name);
    window.setTooltip (tooltip);
    windowAction = std::move (action);
    resized();
}

void AudioVisualiserComponent::refreshVisibility()
{
    auto* peer = getPeer();
    const bool showing = isShowing() && peer && peer->isShowing() && ! peer->isMinimised() && ! getLocalBounds().isEmpty();
    if (active == showing) return;
    active = showing;
    shared.setVisible (*this, showing);
    if (! showing) { spectrogram = {}; heights.clear(); }
}

void AudioVisualiserComponent::visibilityChanged() { triggerAsyncUpdate(); }
void AudioVisualiserComponent::parentHierarchyChanged() { triggerAsyncUpdate(); }

void AudioVisualiserComponent::refreshStyles()
{
    if (getParentComponent() == nullptr) return;
    if (const auto resolved = adapter.controlStyleFor (*this, target))
    {
        if (resolved->energyLow != style.energyLow || resolved->energyMid != style.energyMid || resolved->energyHigh != style.energyHigh)
            spectrogram = {};
        style = *resolved;
    }
    adapter.applySlotStyle (freeze, *this, target, "toolbar.freeze");
    adapter.applyActionIcon (clear, *this, target, "toolbar.actionIcon", "toolbar.clear", "reload");
    adapter.applyActionIcon (window, *this, target, "toolbar.actionIcon",
        adapter.hasSlotStyle (*this, target, "toolbar.window") ? "toolbar.window" : "toolbar.clear", windowIcon);
    adapter.applySlotStyle (pairLabel, *this, target, "toolbar.status");
    trackLabel.setVisible (host == Host::embedded && adapter.hasSlotStyle (*this, target, "toolbar.track"));
    if (trackLabel.isVisible()) adapter.applySlotStyle (trackLabel, *this, target, "toolbar.track");
    adapter.applySlotStyle (pairs, *this, target, "toolbar.selector");
    adapter.applySlotStyle (status, *this, target, "toolbar.status");
    for (size_t i = 0; i < focus.size(); ++i)
    {
        adapter.applyActionIcon (settings[i], *this, target, "plot.options", "plot.focus", "more");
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
    cachedRate = data.sampleRate;
    cachedOptions = opts;
    epoch = data.epoch;
    dropped = data.droppedFrames;
    freeze.setToggleState (shared.isFrozen(), juce::dontSendNotification);
    if (host == Host::embedded && trackLabel.getText() != shared.trackCaption())
    {
        trackLabel.setText (shared.trackCaption(), juce::dontSendNotification);
        trackLabel.setTooltip (shared.trackCaption());
    }
    if (labels != data.channelLabels)
    {
        labels = data.channelLabels;
        choices.clear();
        pairs.clear (juce::dontSendNotification);
        for (int l = 0; l < labels.size(); ++l)
            for (int r = labels.size() == 1 ? l : l + 1; r < labels.size(); ++r)
            {
                choices.push_back ({ l, r });
                pairs.addItem (labels[l] + (l == r ? "" : " / " + labels[r]), static_cast<int> (choices.size()));
            }
        pairLabel.setText (choices.empty() ? juce::String {} : pairs.getItemText (0), juce::dontSendNotification);
        resized();
    }
    const auto selected = std::find (choices.begin(), choices.end(), data.pair);
    pairs.setSelectedItemIndex (selected == choices.end() ? -1 : static_cast<int> (selected - choices.begin()), juce::dontSendNotification);
    auto message = data.sampleRate > 0 ? juce::String (data.sampleRate / 1000.0, 1) + " kHz" : juce::String ("No output device");
    if (data.sampleRate > 0 && data.history.empty()) message = "Waiting for output  /  " + message;
    else if (! data.history.empty() && *std::max_element (data.spectrumPower.begin(), data.spectrumPower.end()) < 1e-10f)
        message = "Quiet output  /  " + message;
    if (data.droppedFrames) message = "Interrupted  /  " + message;
    if (status.getText() != message)
    {
        status.setText (message, juce::dontSendNotification);
        resized();
    }
    if (focusedPanel <= 0) updateSpectrogram();
    repaint();
}

void AudioVisualiserComponent::focusPanel (int panel)
{
    focusedPanel = panel;
    resized();
    const auto reduce = adapter.reduceMotionFor (*this, target);
    fade.start (reduce ? 1.0f : 0.5f, 1.0f, reduce ? 0 : 125, [this] (float opacity) { setAlpha (opacity); });
}
bool AudioVisualiserComponent::restoreGrid()
{
    if (focusedPanel < 0) return false;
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
    auto tool = area.removeFromTop (32);
    const bool multiple = choices.size() > 1;
    const int pairWidth = multiple ? 110 : 52;
    const int statusWidth = juce::jmin (tool.getWidth(), juce::jmax (70, 7 * status.getText().length() + 16));
    status.setBounds (tool.removeFromRight (statusWidth));
    const int actionWidth = sourceActionWidth (adapter, freeze, 32) + sourceActionWidth (adapter, clear, 32)
        + pairWidth + sourceActionWidth (adapter, window, 32) + 4 * gap;
    if (trackLabel.isVisible())
    {
        trackLabel.setBounds (tool.removeFromLeft (juce::jmax (0, tool.getWidth() - actionWidth)));
        tool.removeFromLeft (gap);
    }
    placeSourceActions (adapter, tool, gap, { &freeze, &clear });
    tool.removeFromLeft (gap);
    pairs.setVisible (multiple);
    pairLabel.setVisible (! multiple);
    auto pairBounds = tool.removeFromLeft (pairWidth);
    (multiple ? static_cast<juce::Component&> (pairs) : static_cast<juce::Component&> (pairLabel)).setBounds (pairBounds);
    tool.removeFromLeft (gap);
    placeSourceActions (adapter, tool, gap, { &window });
    area.removeFromTop (gap);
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
    if (focusedPanel >= 0) panels[static_cast<size_t> (focusedPanel)] = getLocalBounds().withTrimmedTop (32 + gap);
    for (size_t i = 0; i < focus.size(); ++i)
    {
        const bool focused = focusedPanel == static_cast<int> (i);
        focus[i].setVisible (focusedPanel < 0 || focused);
        settings[i].setVisible (focus[i].isVisible());
        if (! focus[i].isVisible()) continue;
        auto h = panels[i].reduced (juce::roundToInt (style.padding.value_or (10))).removeFromTop (32);
        focus[i].setButtonText (focused ? "Restore" : "Expand");
        focus[i].setTitle (focus[i].getButtonText() + " " + titles[i]);
        focus[i].setTooltip (focus[i].getTitle());
        placeSourceActions (adapter, h, 2, { &settings[i], &focus[i] }, true);
    }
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
        case SignalPalette::ice: middle = juce::Colour (0xff4695af); high = juce::Colour (dark ? 0xffbdf5fd : 0xff005470); break;
        case SignalPalette::ember: middle = juce::Colour (0xffca7042); high = juce::Colour (dark ? 0xffffd5a3 : 0xff862d10); break;
        case SignalPalette::violet: middle = juce::Colour (0xff9474bd); high = juce::Colour (dark ? 0xffe8ccff : 0xff602c88); break;
    }
    return { floor, middle, high };
}

juce::Colour AudioVisualiserComponent::traceColour (size_t plot, bool secondary) const
{
    if (opts.palettes[plot] == SignalPalette::theme)
        return (secondary ? style.rightColour : style.leftColour).value_or (juce::Colours::grey);
    return colours (plot)[secondary ? 1 : 2];
}

double AudioVisualiserComponent::maximumHz (const FrequencyOptions& f) const
{
    return std::min (data.sampleRate > 0 ? data.sampleRate / 2 : 20000.0, static_cast<double> (f.maximumHz));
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
    const auto tones = colours (0);
    std::array<juce::Colour, 256> palette;
    for (size_t i = 0; i < palette.size(); ++i)
    {
        float t = static_cast<float> (i) / 255;
        palette[i] = t < 0.5f ? tones[0].interpolatedWith (tones[1], 2 * t) : tones[1].interpolatedWith (tones[2], 2 * t - 1);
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
    float max = 0.01f;
    if (opts.waveform == WaveformMode::scope)
    {
        const auto count = std::min (data.raw.size(), static_cast<size_t> (std::ceil (scopeDuration() * data.sampleRate / 1000)));
        for (auto it = data.raw.end() - count; it != data.raw.end(); ++it)
            max = std::max ({ max, std::abs ((*it)[0]), std::abs ((*it)[1]) });
    }
    else if (! data.history.empty())
        for (auto it = data.history.rbegin(); it != data.history.rend() && data.history.back().seconds - it->seconds <= opts.overviewSeconds; ++it)
            for (int c = 0; c < 2; ++c) max = std::max ({ max, std::abs (it->minimum[c]), std::abs (it->maximum[c]) });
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

void AudioVisualiserComponent::drawPanel (juce::Graphics& g, int id)
{
    const size_t i = static_cast<size_t> (id);
    auto area = panels[i].toFloat();
    adapter.drawCustomSlot (g, *this, target, "plot.surface", SkinRenderTarget::surface, contextFor (area), titles[i]);
    area.reduce (style.padding.value_or (10), style.padding.value_or (10));
    auto header = area.removeFromTop (32);
    drawCaption (g, "plot.title", titles[i], header.withRight (static_cast<float> (settings[i].getX()) - 2));
    area.removeFromTop (5);
    auto footer = area.removeFromBottom (20);
    const bool threeD = (i == 0 && opts.spectrogram == SpectrogramMode::waterfall) || (i == 3 && opts.stereo == StereoMode::trail);
    const auto& f = i == 0 ? opts.historyFrequency : opts.spectrumFrequency;
    const double high = maximumHz (f);
    auto axis = area.removeFromLeft (threeD || i == 3 ? 0 : i == 0 ? 66 : 42);
    auto foot = footer.withLeft (area.getX());
    const auto caption = [&] (const juce::String& s, juce::Rectangle<float> b) { drawCaption (g, "plot.axis", s, b); };
    const auto left = [&] (juce::String s) { caption (s, foot.removeFromLeft (std::min (76.f, foot.getWidth() / 2))); };
    const auto right = [&] (juce::String s) { caption (s, foot.removeFromRight (std::min (76.f, foot.getWidth() / 2))); };
    const auto yTick = [&] (juce::String s, float frac)
    {
        auto label = axis.withHeight (16).withY (axis.getY() + (axis.getHeight() - 16) * frac);
        caption (s, label);
    };
    g.setColour (style.gridColour.value_or (juce::Colours::grey));
    if (id == 0 && ! threeD)
    {
        yTick (frequencyText (high), 0);
        yTick (frequencyText (visualiserFrequency (0, high, f.scale)), 1);
        for (int hz : { 100, 1000, 10000 })
        {
            auto pos = static_cast<float> (visualiserPosition (hz, high, f.scale));
            if (pos > 0.12f && pos < 0.86f) yTick (frequencyText (hz), 1 - pos);
        }
    }
    if (id == 0)
    {
        if (threeD)
            caption (frequencyText (visualiserFrequency (0, high, f.scale)) + " to " + frequencyText (high)
                     + "    /    " + juce::String (opts.historySeconds) + " s history    /    "
                     + juce::String (-f.levelRange) + " to 0 dBFS", foot);
        else
        {
            left ("-" + juce::String (opts.historySeconds) + " s");
            right ("0 s");
            caption (juce::String (-f.levelRange) + " to 0 dBFS", foot);
        }
    }
    if (id == 1)
    {
        left (frequencyText (visualiserFrequency (0, high, f.scale)));
        right (frequencyText (high));
        for (int j = 0; j < 4; ++j)
        {
            const auto frac = j / 3.f;
            yTick (juce::String (-f.levelRange * j / 3), frac);
            g.setColour (style.gridColour.value_or (juce::Colours::grey));
            g.drawHorizontalLine (juce::roundToInt (area.getY() + frac * area.getHeight()), area.getX(), area.getRight());
        }
        if (foot.getWidth() > 80)
        {
            const auto centreHz = visualiserFrequency (0.5, high, f.scale);
            caption (frequencyText (centreHz), foot.withX (area.getCentreX() - 20).withWidth (64));
        }
        caption ("dBFS", axis.withHeight (16).withY (footer.getY()));
    }
    if (id == 2)
    {
        const auto limit = waveformRange();
        const auto scale = visualiserAmplitudeLabel (limit);
        if (opts.overlay) yTick (scale, 0.5f);
        else { yTick (labels[data.pair.left], 0.25f); yTick (labels[data.pair.right], 0.75f); }
        left ("-" + (opts.waveform == WaveformMode::scope ? juce::String (scopeDuration()) + " ms" : juce::String (opts.overviewSeconds) + " s"));
        right (opts.waveform == WaveformMode::scope ? "0 ms" : "0 s");
        caption (scale + " FS", foot);
    }
    if (id == 3)
    {
        juce::String description;
        switch (opts.stereo)
        {
            case StereoMode::midSide: description = "M / S"; break;
            case StereoMode::lissajous: description = "L / R"; break;
            case StereoMode::fan: description = "L   /   M   /   R"; break;
            case StereoMode::trail: description = "L / R / time"; break;
        }
        caption (description, foot.removeFromLeft (std::min (105.f, foot.getWidth() * 0.45f)));
        caption (labels.size() == 1 ? "Mono" : "Correlation  " + juce::String (data.correlation, 2), foot);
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
        g.setColour (traceColour (1, peak));
        for (int i = 0; i < count; ++i)
        {
            const float x = r.getX() + r.getWidth() * static_cast<float> (axis.centre (i));
            const float y = r.getY() + r.getHeight() * std::clamp (-peakDb (levels[i]) / opts.spectrumFrequency.levelRange, 0.f, 1.f);
            if (bars) g.fillRect (x - width * 0.44f, y, std::max (0.75f, width * 0.88f), peak ? 1.f : r.getBottom() - y);
            else if (i == 0) path.startNewSubPath (x, y);
            else path.lineTo (x, y);
        }
        if (! bars) g.strokePath (path, juce::PathStrokeType (style.traceWidth.value_or (1.5f)));
    };
    if (opts.peakHold) draw (shared.peakSpectrum(), true);
    draw (shared.spectrum(), false);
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
            const auto end = data.history.back().seconds;
            for (auto it = data.history.rbegin(); it != data.history.rend() && end - it->seconds <= opts.overviewSeconds; ++it)
            {
                float x = r.getRight() - r.getWidth() * static_cast<float> ((end - it->seconds) / opts.overviewSeconds);
                const auto width = std::max (1.f, r.getWidth() / (30 * opts.overviewSeconds));
                g.fillRect (x - width, amplitudeY (it->maximum[c]), width, std::max (1.f, amplitudeY (it->minimum[c]) - amplitudeY (it->maximum[c])));
            }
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
            path.startNewSubPath (point (0));
            // At most two extrema per visible pixel. Both points retain their original sample time and order.
            const auto pixelCount = static_cast<size_t> (std::clamp (juce::roundToInt (r.getWidth()), 1, 4096));
            const auto step = std::max<size_t> (1, (count + pixelCount - 1) / pixelCount);
            for (size_t i = 1; i < count; i += step)
            {
                const auto end = std::min (count, i + step);
                size_t lo = i, hi = i;
                for (size_t j = i + 1; j < end; ++j)
                {
                    if (data.raw[first + j][c] < data.raw[first + lo][c]) lo = j;
                    if (data.raw[first + j][c] > data.raw[first + hi][c]) hi = j;
                }
                path.lineTo (point (std::min (lo, hi)));
                if (hi != lo) path.lineTo (point (std::max (lo, hi)));
            }
            path.lineTo (point (count - 1));
            g.strokePath (path, juce::PathStrokeType (style.traceWidth.value_or (1.5f)));
        }
    }
}
