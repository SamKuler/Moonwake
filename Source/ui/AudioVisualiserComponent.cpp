#include "AudioVisualiserComponent.h"
#include "SourcePanelActions.h"

namespace
{
constexpr auto target = SkinRenderTarget::visualizer;
constexpr std::array titles { "Spectrogram", "Spectrum", "Waveform", "Stereo image" };
constexpr int bands = VisualiserHistoryRow::bands;
auto peakDb (float power) { return juce::Decibels::gainToDecibels (std::sqrt (power), -120.0f); }
SkinRenderContext contextFor (juce::Rectangle<float> bounds)
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = bounds;
    return context;
}
}

AudioVisualiserComponent::AudioVisualiserComponent (AudioVisualiser& source, JuceSkinAdapter& skin)
    : analyser (source), adapter (skin)
{
    setName ("Output visualizer");
    int order = 1;
    for (auto* c : std::initializer_list<juce::Component*> { &freeze, &clear, &pairs, &display })
    {
        addAndMakeVisible (c);
        c->setExplicitFocusOrder (order++);
    }
    addAndMakeVisible (status);
    pairs.setTitle ("Output channel pair");
    pairs.setTooltip ("Choose an output pair to resume live analysis");
    pairs.setTextWhenNothingSelected ("Output pair");
    display.setTooltip ("History, frequency range, level range and peak hold");
    clear.setTooltip ("Clear analysis history");
    freeze.setTooltip ("Hold the displayed frame");
    clear.onClick = [this] { analyser.reset(); refreshSnapshot(); };
    freeze.onClick = [this] { if (! freeze.getToggleState()) refreshSnapshot(); };
    display.onClick = [this] { displayMenu(); };
    pairs.onChange = [this]
    {
        const auto index = pairs.getSelectedItemIndex();
        if (! juce::isPositiveAndBelow (index, static_cast<int> (choices.size()))) return;
        freeze.setToggleState (false, juce::dontSendNotification);
        analyser.configure (choices[static_cast<size_t> (index)], data.historySeconds);
        refreshSnapshot();
    };
    for (size_t i = 0; i < focus.size(); ++i)
    {
        addAndMakeVisible (focus[i]);
        focus[i].setButtonText ("Expand");
        focus[i].setTitle ("Expand " + juce::String (titles[i]));
        focus[i].setExplicitFocusOrder (order++);
        focus[i].onClick = [this, i] { focusPanel (focusedPanel == static_cast<int> (i) ? -1 : static_cast<int> (i)); };
    }
}

AudioVisualiserComponent::~AudioVisualiserComponent() { stopTimer(); analyser.setActive (false); }

void AudioVisualiserComponent::refreshVisibility()
{
    auto* peer = getPeer();
    const bool showing = isShowing() && peer != nullptr && peer->isShowing() && getWidth() > 0 && getHeight() > 0;
    if (active == showing) return;
    active = showing;
    analyser.setActive (active);
    if (active)
    {
        refreshSnapshot();
        startTimerHz (AudioVisualiserSnapshot::framesPerSecond);
    }
    else
    {
        stopTimer();
        data = {};
        spectrogram = {};
        lastSeconds = -1;
        freeze.setToggleState (false, juce::dontSendNotification);
    }
}

void AudioVisualiserComponent::visibilityChanged() { triggerAsyncUpdate(); }
void AudioVisualiserComponent::parentHierarchyChanged() { triggerAsyncUpdate(); }
void AudioVisualiserComponent::timerCallback()
{
    refreshVisibility();
    if (active && ! freeze.getToggleState()) refreshSnapshot();
}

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
    adapter.applySlotStyle (clear, *this, target, "toolbar.clear");
    adapter.applySlotStyle (display, *this, target, "toolbar.clear");
    adapter.applySlotStyle (pairs, *this, target, "toolbar.selector");
    adapter.applySlotStyle (status, *this, target, "toolbar.status");
    for (size_t i = 0; i < focus.size(); ++i)
        adapter.applyActionIcon (focus[i], *this, target, "plot.icon", "plot.focus",
                                 focusedPanel == static_cast<int> (i) ? "restorePlot" : "expandPlot");
}
void AudioVisualiserComponent::lookAndFeelChanged()
{
    resized();
    repaint();
}
void AudioVisualiserComponent::refreshSnapshot()
{
    auto next = analyser.snapshot();
    if (data.epoch != next.epoch || next.droppedFrames != data.droppedFrames)
    {
        spectrogram = {};
        peaks.fill (0);
    }
    data = std::move (next);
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
        pairs.setEnabled (choices.size() > 1);
    }
    const auto selected = std::find (choices.begin(), choices.end(), data.pair);
    pairs.setSelectedItemIndex (selected != choices.end() ? static_cast<int> (selected - choices.begin()) : -1,
                                juce::dontSendNotification);
    if (peakHold)
        for (size_t i = 0; i < peaks.size(); ++i) peaks[i] = std::max (peaks[i], data.spectrumPower[i]);
    const auto loudest = *std::max_element (data.spectrumPower.begin(), data.spectrumPower.end());
    auto message = data.sampleRate <= 0 ? juce::String ("No output device")
                 : data.history.empty() ? juce::String ("Waiting for output")
                 : peakDb (loudest) < -100.0f ? juce::String ("Quiet output")
                 : juce::String (data.sampleRate / 1000.0, 1) + " kHz";
    if (labels.size() == 1) message += "  /  Mono";
    if (data.droppedFrames != 0) message += "  /  Interrupted";
    status.setText (message, juce::dontSendNotification);
    updateSpectrogram();
    repaint();
}

void AudioVisualiserComponent::updateSpectrogram()
{
    const int width = data.historySeconds * AudioVisualiserSnapshot::framesPerSecond;
    if (spectrogram.isNull() || spectrogram.getWidth() != width)
    {
        spectrogram = juce::Image (juce::Image::RGB, width, bands, true, juce::SoftwareImageType());
        columns = nextColumn = 0;
        lastSeconds = -1;
    }
    auto it = std::upper_bound (data.history.begin(), data.history.end(), lastSeconds,
        [] (double t, const VisualiserHistoryRow& row) { return t < row.seconds; });
    if (it == data.history.end()) return;
    const auto low = style.energyLow.value_or (juce::Colours::black);
    const auto mid = style.energyMid.value_or (juce::Colours::grey);
    const auto high = style.energyHigh.value_or (juce::Colours::white);
    std::array<juce::Colour, 256> palette;
    for (size_t i = 0; i < palette.size(); ++i)
    {
        const auto db = static_cast<float> (i) * 120.0f / 255.0f - 120.0f;
        const auto t = std::clamp (1.0f + db / static_cast<float> (dbRange), 0.0f, 1.0f);
        palette[i] = t < 0.5f ? low.interpolatedWith (mid, 2 * t) : mid.interpolatedWith (high, 2 * t - 1);
    }
    juce::Image::BitmapData pixels (spectrogram, juce::Image::BitmapData::readWrite);
    for (; it != data.history.end(); ++it)
    {
        for (int y = 0; y < bands; ++y)
            pixels.setPixelColour (nextColumn, bands - y - 1, palette[it->spectrum[static_cast<size_t> (y)]]);
        lastSeconds = it->seconds;
        nextColumn = (nextColumn + 1) % width;
        columns = std::min (columns + 1, width);
    }
}

void AudioVisualiserComponent::displayMenu()
{
    juce::PopupMenu menu, history, frequencies, levels;
    menu.setLookAndFeel (&adapter);
    for (const auto s : { 5, 15, 30, 60 }) history.addItem (s, juce::String (s) + " s", true, s == data.historySeconds);
    for (const auto hz : { 2000, 10000, 20000 }) frequencies.addItem (hz, "20 Hz - " + juce::String (hz / 1000) + " kHz", true, hz == bandLimit);
    for (const auto db : { 60, 90, 120 }) levels.addItem (100 + db, "-" + juce::String (db) + " to 0 dBFS", true, db == dbRange);
    menu.addSubMenu ("History", history);
    menu.addSubMenu ("Frequency range", frequencies);
    menu.addSubMenu ("Level range", levels);
    menu.addItem (500, "Spectrum peak hold", true, peakHold);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&display),
        [safe = juce::Component::SafePointer<AudioVisualiserComponent> (this)] (int id)
        {
            if (safe == nullptr || id == 0) return;
            if (id == 500) { safe->peakHold = ! safe->peakHold; safe->peaks = safe->data.spectrumPower; }
            else if (id >= 2000) safe->bandLimit = id;
            else if (id > 100) { safe->dbRange = id - 100; safe->spectrogram = {}; }
            else
            {
                safe->analyser.configure (safe->data.pair, id);
                safe->data.historySeconds = id;
            }
            if (! safe->freeze.getToggleState()) safe->refreshSnapshot();
            else { safe->updateSpectrogram(); safe->repaint(); }
        });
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
    if (active && spectrogram.isNull()) updateSpectrogram();
    const int gap = juce::roundToInt (style.itemGap.value_or (8));
    auto area = getLocalBounds();
    auto tool = area.removeFromTop (32);
    for (const auto& [c, width] : std::initializer_list<std::pair<juce::Component*, int>>
         { { &freeze, 78 }, { &clear, 60 }, { &pairs, 114 }, { &display, 78 } })
    {
        c->setBounds (tool.removeFromLeft (width));
        tool.removeFromLeft (gap);
    }
    status.setBounds (tool);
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
        if (! focus[i].isVisible()) continue;
        auto h = panels[i].reduced (juce::roundToInt (style.padding.value_or (10))).removeFromTop (32);
        focus[i].setButtonText (focused ? "Restore" : "Expand");
        focus[i].setTitle (focus[i].getButtonText() + " " + titles[i]);
        focus[i].setTooltip (focus[i].getTitle());
        focus[i].setBounds (h.removeFromRight (sourceActionWidth (adapter, focus[i], 32)));
    }
}

double AudioVisualiserComponent::maximumHz() const
{
    return std::max (21.0, std::min (data.sampleRate > 0 ? data.sampleRate / 2 : 20000.0, static_cast<double> (bandLimit)));
}

void AudioVisualiserComponent::drawCaption (juce::Graphics& g, juce::StringRef slot, const juce::String& text, juce::Rectangle<float> bounds)
{
    auto ctx = contextFor (bounds);
    ctx.primaryText = text;
    adapter.drawCustomSlot (g, *this, target, slot, SkinRenderTarget::label, ctx, slot);
}
void AudioVisualiserComponent::paint (juce::Graphics& g)
{
    for (int i = 0; i < 4; ++i)
        if (focusedPanel < 0 || focusedPanel == i) drawPanel (g, i);
}
void AudioVisualiserComponent::drawPanel (juce::Graphics& g, int i)
{
    const auto index = static_cast<size_t> (i);
    auto area = panels[index].toFloat();
    adapter.drawCustomSlot (g, *this, target, "plot.surface", SkinRenderTarget::surface, contextFor (area), titles[index]);
    area.reduce (style.padding.value_or (10), style.padding.value_or (10));
    auto header = area.removeFromTop (32);
    drawCaption (g, "plot.title", titles[index], header.withTrimmedRight (static_cast<float> (focus[index].getWidth() + 4)));
    area.removeFromTop (6);
    auto footer = area.removeFromBottom (20);
    auto axis = area.removeFromLeft (36);
    const auto frequencyPosition = [this] (double hz)
    {
        return static_cast<float> (std::log (hz / 20.0) / std::log (maximumHz() / 20.0));
    };
    const auto labelY = [&] (const juce::String& text, float position)
    {
        auto label = axis.withHeight (15);
        label.setY (std::clamp (axis.getY() + position * axis.getHeight() - 7.5f,
                               axis.getY(), std::max (axis.getY(), axis.getBottom() - 15.0f)));
        drawCaption (g, "plot.axis", text, label);
    };
    if (i == 0)
    {
        labelY (juce::String (maximumHz() / 1000.0, 0) + "k Hz", 0);
        for (const int hz : { 100, 1000 })
            if (hz < maximumHz() / 1.5) labelY (hz == 100 ? "100" : "1k", 1.0f - frequencyPosition (hz));
        labelY ("20", 1);
    }
    if (i == 1)
        for (int tick = 0; tick <= 3; ++tick) labelY (juce::String (-dbRange * tick / 3), static_cast<float> (tick) / 3);
    if (i == 2)
    {
        drawCaption (g, "plot.axis", labels[data.pair.left], axis.withHeight (18).withCentre ({ axis.getCentreX(), area.getY() + area.getHeight() * 0.25f }));
        drawCaption (g, "plot.axis", labels[data.pair.right], axis.withHeight (18).withCentre ({ axis.getCentreX(), area.getY() + area.getHeight() * 0.75f }));
    }
    auto foot = footer.withTrimmedLeft (36);
    const auto end = i == 1 ? juce::String (maximumHz() / 1000.0, 0) + " kHz" : i == 3 ? "R" : "0 s";
    drawCaption (g, "plot.axis", end, foot.removeFromRight (end.length() > 3 ? 48 : 24));
    if (i == 0 || i == 2) drawCaption (g, "plot.axis", "-" + juce::String (data.historySeconds) + " s", foot.removeFromLeft (44));
    if (i == 1) drawCaption (g, "plot.axis", "20 Hz", foot.removeFromLeft (44));
    if (i == 3) drawCaption (g, "plot.axis", "L", foot.removeFromLeft (18));
    if (i == 0)
    {
        drawCaption (g, "plot.axis", "-" + juce::String (dbRange), foot.removeFromLeft (40));
        auto scale = foot.removeFromLeft (std::min (70.0f, foot.getWidth() / 2)).withSizeKeepingCentre (std::min (70.0f, foot.getWidth()), 4);
        juce::ColourGradient gradient (style.energyLow.value_or (juce::Colours::black), scale.getX(), 0,
                                        style.energyHigh.value_or (juce::Colours::white), scale.getRight(), 0, false);
        gradient.addColour (0.5, style.energyMid.value_or (juce::Colours::grey));
        g.setGradientFill (gradient);
        g.fillRect (scale);
        drawCaption (g, "plot.axis", "0 dBFS", foot);
    }
    if (i == 1)
    {
        drawCaption (g, "plot.axis", "dBFS", header.withTrimmedLeft (96).withTrimmedRight (94));
        for (const int hz : { 100, 1000 })
            if (hz < maximumHz() / 1.5)
            {
                const auto x = area.getX() + area.getWidth() * frequencyPosition (hz);
                drawCaption (g, "plot.axis", hz == 100 ? "100" : "1k", { x - 9, footer.getY(), 40, footer.getHeight() });
            }
    }
    if (i == 3) drawCaption (g, "plot.axis", labels.size() == 1 ? "Mono" : "Correlation  " + juce::String (data.correlation, 2), foot);
    juce::Graphics::ScopedSaveState saved (g);
    if (! g.reduceClipRegion (area.toNearestInt())) return;
    g.setColour (style.gridColour.value_or (juce::Colours::grey));
    if (i == 3)
        area = area.withSizeKeepingCentre (std::min (area.getWidth(), area.getHeight()), std::min (area.getWidth(), area.getHeight()));
    for (int j = 0; j <= 4; ++j)
    {
        const auto fraction = static_cast<float> (j) / 4.0f;
        if (i != 1) g.drawHorizontalLine (juce::roundToInt (area.getY() + fraction * area.getHeight()), area.getX(), area.getRight());
        if (i != 1) g.drawVerticalLine (juce::roundToInt (area.getX() + fraction * area.getWidth()), area.getY(), area.getBottom());
    }
    if (i == 1)
    {
        for (int j = 0; j <= 3; ++j)
            g.drawHorizontalLine (juce::roundToInt (area.getY() + area.getHeight() * static_cast<float> (j) / 3), area.getX(), area.getRight());
        for (const int hz : { 20, 100, 1000, 10000 })
            if (hz < maximumHz()) g.drawVerticalLine (juce::roundToInt (area.getX() + area.getWidth() * frequencyPosition (hz)), area.getY(), area.getBottom());
    }
    if (i == 0) drawHistory (g, area);
    if (i == 1) drawSpectrum (g, area);
    if (i == 2) drawWaveform (g, area);
    if (i == 3) drawStereo (g, area);
}

void AudioVisualiserComponent::drawHistory (juce::Graphics& g, juce::Rectangle<float> r)
{
    if (spectrogram.isNull() || columns == 0 || data.sampleRate <= 40) return;
    const auto w = spectrogram.getWidth();
    const auto start = (nextColumn - columns + w) % w;
    const auto height = std::clamp (juce::roundToInt (bands * std::log (maximumHz() / 20.0) / std::log (data.sampleRate / 40.0)), 1, bands);
    int x = w - columns;
    const auto segment = [&] (int offset, int length)
    {
        if (length == 0) return;
        const auto left = r.getX() + r.getWidth() * static_cast<float> (x) / static_cast<float> (w);
        x += length;
        const auto right = r.getX() + r.getWidth() * static_cast<float> (x) / static_cast<float> (w);
        g.drawImage (spectrogram, juce::roundToInt (left), juce::roundToInt (r.getY()),
                     juce::roundToInt (right) - juce::roundToInt (left), juce::roundToInt (r.getHeight()), offset, bands - height, length, height);
    };
    const auto first = std::min (w - start, columns);
    segment (start, first);
    segment (0, columns - first);
}

void AudioVisualiserComponent::drawSpectrum (juce::Graphics& g, juce::Rectangle<float> r)
{
    if (data.history.empty()) return;
    const auto draw = [&] (const auto& power, juce::Colour colour)
    {
        juce::Path path;
        bool started = false;
        for (size_t k = 1; k < power.size(); ++k)
        {
            const auto hz = static_cast<double> (k) * data.sampleRate / AudioVisualiserSnapshot::fftSize;
            if (hz < 20) continue;
            if (hz > maximumHz()) break;
            const float x = r.getX() + r.getWidth() * static_cast<float> (std::log (hz / 20.0) / std::log (maximumHz() / 20.0));
            const float y = r.getY() + r.getHeight() * std::clamp (-peakDb (power[k]) / static_cast<float> (dbRange), 0.0f, 1.0f);
            if (started) path.lineTo (x, y);
            else { path.startNewSubPath (x, y); started = true; }
        }
        g.setColour (colour);
        g.strokePath (path, juce::PathStrokeType (style.traceWidth.value_or (1.5f)));
    };
    if (peakHold) draw (peaks, style.rightColour.value_or (juce::Colours::grey));
    draw (data.spectrumPower, style.leftColour.value_or (juce::Colours::white));
}

void AudioVisualiserComponent::drawWaveform (juce::Graphics& g, juce::Rectangle<float> r)
{
    if (data.history.empty()) return;
    const auto last = data.history.back().seconds;
    for (size_t c = 0; c < 2; ++c)
    {
        const auto centre = r.getY() + r.getHeight() * (c == 0 ? 0.25f : 0.75f);
        g.setColour ((c == 0 ? style.leftColour : style.rightColour).value_or (juce::Colours::grey));
        for (const auto& row : data.history)
        {
            const auto x = r.getRight() - r.getWidth() * static_cast<float> ((last - row.seconds) / data.historySeconds);
            const auto top = centre - row.maximum[c] * r.getHeight() * 0.23f;
            const auto bottom = centre - row.minimum[c] * r.getHeight() * 0.23f;
            g.fillRect (x - 1, top, std::max (1.0f, r.getWidth() / static_cast<float> (30 * data.historySeconds)),
                        std::max (1.0f, bottom - top));
        }
    }
}

void AudioVisualiserComponent::drawStereo (juce::Graphics& g, juce::Rectangle<float> r)
{
    if (data.history.empty() || labels.size() < 2) return;
    const auto h = 0.48f * std::min (r.getWidth(), r.getHeight());
    const auto origin = r.getCentre();
    g.setColour (style.gridColour.value_or (juce::Colours::grey));
    for (const float sign : { -1.0f, 1.0f })
        g.drawLine (origin.x - h, origin.y - h * sign, origin.x + h, origin.y + h * sign);
    juce::Path points;
    for (const auto& xy : data.xy)
    {
        const auto x = origin.x + h * (xy[1] - xy[0]) * 0.5f;
        const auto y = origin.y - h * (xy[0] + xy[1]) * 0.5f;
        points.addEllipse (x - 1, y - 1, 2, 2);
    }
    g.setColour (style.leftColour.value_or (juce::Colours::white).withMultipliedAlpha (0.8f));
    g.fillPath (points);
}
