#include "AudioVisualiserWindow.h"
#include "ui/SkinMenu.h"

juce::PopupMenu AudioVisualiserComponent::createSettingsMenu()
{
    const auto panel = static_cast<size_t> (currentPlot);
    const auto& data = shared.snapshot();
    juce::PopupMenu menu;
    auto safe = juce::Component::SafePointer<AudioVisualiserComponent> (this);
    const auto choice = [safe] (juce::PopupMenu& group, juce::String label, bool checked, auto edit, bool enabled = true)
    {
        group.addItem (std::move (label), enabled, checked, [safe, edit]
        {
            if (safe == nullptr || ! safe->isEnabled()) return;
            auto next = safe->opts;
            edit (next);
            safe->shared.setOptions (next);
        });
    };
    const auto modes = [&] (auto member, std::initializer_list<const char*> names, const char* groupName = nullptr)
    {
        using Mode = std::remove_cvref_t<decltype (opts.*member)>;
        juce::PopupMenu group;
        int index = 0;
        for (auto label : names)
        {
            const auto value = static_cast<Mode> (index++);
            choice (groupName ? group : menu, label, opts.*member == value, [=] (auto& next) { next.*member = value; });
        }
        if (groupName) menu.addSubMenu (groupName, group);
    };
    const auto range = [&] (const char* name, int VisualiserOptions::* member, std::initializer_list<int> values, juce::String suffix)
    {
        juce::PopupMenu group;
        for (int n : values)
        {
            const bool observation = member == &VisualiserOptions::observationMs;
            const bool available = (! observation && member != &VisualiserOptions::scopeMs) || data.sampleRate <= 0
                || data.sampleRate * n / 1000 <= AudioVisualiserSnapshot::rawCapacity;
            const auto selected = observation ? shared.observationMs() : member == &VisualiserOptions::scopeMs ? scopeDuration() : opts.*member;
            choice (group, juce::String (n) + suffix, selected == n, [=] (auto& next) { next.*member = n; }, available);
        }
        menu.addSubMenu (name, group);
    };
    if (shared.sources().canSelectTap())
    {
        juce::PopupMenu sources;
        for (auto tap : visualiserTaps)
        {
            if (! shared.sources().hasTap (tap)) continue;
            sources.addItem (shared.sources().tapDescription (tap), true, shared.tap() == tap, [safe, tap]
            {
                if (safe && safe->isEnabled()) safe->shared.selectTap (tap);
            });
        }
        menu.addSubMenu ("Signal source", sources);
    }
    const auto& labels = shared.availableChannels();
    const auto pair = shared.availablePair();
    const auto labelFor = [&] (int channel)
    {
        const auto label = labels[channel];
        return label.isNotEmpty() ? label : "Channel " + juce::String (channel + 1) + " (unavailable)";
    };
    juce::PopupMenu input, firstChannel, secondChannel;
    for (int channel = 0; channel < labels.size(); ++channel)
    {
        firstChannel.addItem (labels[channel], true, pair.left == channel, [safe, channel]
        {
            if (safe && safe->isEnabled()) safe->shared.selectFirstChannel (channel);
        });
        secondChannel.addItem (labels[channel], true, pair.right == channel, [safe, channel]
        {
            if (safe && safe->isEnabled()) safe->shared.selectSecondChannel (channel);
        });
    }
    input.addSubMenu ("First channel", firstChannel, ! labels.isEmpty());
    input.addSubMenu ("Second channel", secondChannel, labels.size() > 1);
    if (panel != 3)
    {
        input.addSeparator();
        const std::array names {
            labelFor (pair.left) + " / " + labelFor (pair.right),
            juce::String ("Mid / Side"),
            labelFor (pair.left) + " only", labelFor (pair.right) + " only",
            juce::String ("Mid only"), juce::String ("Side only") };
        for (size_t i = 0; i < names.size(); ++i)
        {
            const auto mode = static_cast<VisualiserChannelMode> (i);
            choice (input, names[i], data.inputMode == mode, [=] (auto& next) { next.input.pair = pair; next.input.mode = mode; },
                    ! labels.isEmpty() && (labels.size() > 1 || mode == VisualiserChannelMode::left));
        }
        juce::PopupMenu singles;
        for (int channel = 0; channel < labels.size(); ++channel)
            choice (singles, labels[channel], data.inputMode == VisualiserChannelMode::left && pair.left == channel,
                [=] (auto& next)
                {
                    next.input.mode = VisualiserChannelMode::left;
                    next.input.pair = pair;
                    if (next.input.pair.right == channel) std::swap (next.input.pair.left, next.input.pair.right);
                    else next.input.pair.left = channel;
                });
        input.addSubMenu ("Single channel", singles, ! labels.isEmpty());
    }
    menu.addSubMenu ("Panel channels", input);
    menu.addSeparator();
    if (panel == 0)
    {
        modes (&VisualiserOptions::spectrogram, { "Spectrogram", "3D waterfall" });
        range ("History", &VisualiserOptions::historySeconds, { 5, 8, 15, 30, 60 }, " s");
    }
    if (panel == 1)
    {
        modes (&VisualiserOptions::spectrum, { "Continuous curve", "Discrete bands" });
        if (opts.spectrum == SpectrumMode::bars)
            range ("Frequency bands", &VisualiserOptions::bands, { 32, 64, 128 }, "");
        choice (menu, "Peak hold", opts.peakHold, [] (auto& next) { next.peakHold = ! next.peakHold; });
    }
    if (panel <= 1)
    {
        juce::PopupMenu channels;
        const auto arrangement = panel == 0 ? &VisualiserOptions::separateSpectrogramChannels : &VisualiserOptions::separateSpectrumChannels;
        choice (channels, "Combined energy", ! (opts.*arrangement), [=] (auto& next) { next.*arrangement = false; });
        choice (channels, "Separate channels", opts.*arrangement, [=] (auto& next) { next.*arrangement = true; });
        menu.addSubMenu ("Channel arrangement", channels, shared.signalCount() == 2);
        auto member = panel == 0 ? &VisualiserOptions::historyFrequency : &VisualiserOptions::spectrumFrequency;
        const auto& f = opts.*member;
        juce::PopupMenu scales, limits, levels, measures;
        int i = 0;
        for (auto label : { "Linear", "Logarithmic", "Mel" })
        {
            auto val = static_cast<VisualiserScale> (i++);
            choice (scales, label, val == f.scale, [=] (auto& next) { (next.*member).scale = val; });
        }
        choice (limits, "Full range (Nyquist)", f.maximumHz == 0, [=] (auto& next) { (next.*member).maximumHz = 0; });
        for (int hz : { 2000, 10000, 20000 })
            choice (limits, juce::String (hz / 1000) + " kHz", hz == f.maximumHz, [=] (auto& next) { (next.*member).maximumHz = hz; });
        for (int db : { 60, 90, 120 })
            choice (levels, juce::String (-db) + " to 0 dBFS", db == f.levelRange, [=] (auto& next) { (next.*member).levelRange = db; });
        menu.addSubMenu ("Frequency scale", scales);
        int measureIndex = 0;
        const auto scaleDefault = f.scale == VisualiserScale::mel ? "Scale default (Energy)" : "Scale default (Peak)";
        for (auto label : { scaleDefault, "Peak", "RMS", "Energy" })
        {
            const auto measure = static_cast<BandMeasure> (measureIndex++);
            choice (measures, label, f.measure == measure, [=] (auto& next) { (next.*member).measure = measure; });
        }
        menu.addSubMenu ("Band measurement", measures);
        menu.addSubMenu ("Frequency limit", limits);
        menu.addSubMenu ("Level range", levels);
    }
    if (panel == 2)
    {
        modes (&VisualiserOptions::waveform, { "Overview", "Sample scope" });
        if (opts.waveform == WaveformMode::overview)
        {
            modes (&VisualiserOptions::waveformRms, { "Peak", "RMS" }, "Detection method");
            range ("Time range", &VisualiserOptions::overviewSeconds, { 1, 5, 15, 30, 60 }, " s");
        }
        else
            range ("Time range", &VisualiserOptions::scopeMs, { 5, 10, 20, 50, 100 }, " ms");
        juce::PopupMenu amplitude, channels;
        for (float v : { 0.f, 1.f, 0.5f, 0.25f })
            choice (amplitude, juce::exactlyEqual (v, 0.0f) ? juce::String ("Auto") : visualiserAmplitudeLabel (v),
                    juce::exactlyEqual (opts.amplitude, v), [=] (auto& next) { next.amplitude = v; });
        choice (channels, "Separate channels", ! opts.overlay, [] (auto& n) { n.overlay = false; });
        choice (channels, "Overlay channels", opts.overlay, [] (auto& n) { n.overlay = true; });
        menu.addSubMenu ("Amplitude", amplitude);
        menu.addSubMenu ("Channel arrangement", channels, shared.signalCount() == 2);
    }
    if (panel == 3)
    {
        modes (&VisualiserOptions::stereo, { "Vectorscope (M / S)", "XY (L / R)", "Relative level fan", "3D time trail", "Polar Sample", "Polar Level" });
        if (opts.stereo == StereoMode::polarLevel)
        {
            modes (&VisualiserOptions::polarDetection, { "Peak", "RMS", "Envelope" }, "Detection method");
            modes (&VisualiserOptions::polarScale, { "Relative", "Linear (dBFS)" }, "Radius scale");
        }
        if (opts.stereo == StereoMode::fan)
            modes (&VisualiserOptions::fanMeasure, { "Energy", "Peak", "RMS" }, "Detection method");
        if (opts.stereo == StereoMode::lissajous)
            modes (&VisualiserOptions::xyScale, { "Auto", "Absolute" }, "Scale");
        range (opts.stereo == StereoMode::lissajous || opts.stereo == StereoMode::fan ? "Observation window" : "Correlation window",
               &VisualiserOptions::observationMs, { 50, 80, 100, 200 }, " ms");
        if (opts.stereo == StereoMode::midSide || opts.stereo == StereoMode::polarSample)
        {
            const bool midSide = opts.stereo == StereoMode::midSide;
            modes (midSide ? &VisualiserOptions::midSideScale : &VisualiserOptions::polarSampleScale, { "Auto", "Absolute" }, "Scale");
            range ("Persistence (half-life)", midSide ? &VisualiserOptions::midSidePersistenceMs : &VisualiserOptions::persistenceMs,
                   { 100, 250, 450, 900 }, " ms");
        }
        if (opts.stereo == StereoMode::trail)
            range ("Trail length", &VisualiserOptions::trailMs, { 100, 500, 1000, 2000 }, " ms");
    }
    if ((panel == 0 && opts.spectrogram == SpectrogramMode::waterfall) || (panel == 3 && opts.stereo == StereoMode::trail))
    {
        auto member = panel == 0 ? &VisualiserOptions::waterfallCamera : &VisualiserOptions::stereoCamera;
        juce::PopupMenu camera;
        for (auto [name, preset] : std::initializer_list<std::pair<const char*, PlotCamera>> {
                { "Reset view", {} }, { "Front", { 0, 0, 1 } }, { "Top", { 0, 1.45f, 1 } },
                { "Side", { 1.55f, 0.1f, 1 } } })
            choice (camera, name, opts.*member == preset, [=] (auto& n) { n.*member = preset; });
        if (panel == 0)
        {
            constexpr PlotCamera timeAcross { -1.55f, 0.68f, 1.f };
            choice (camera, "Time across", opts.waterfallCamera == timeAcross,
                    [=] (auto& n) { n.waterfallCamera = timeAcross; });
        }
        menu.addSubMenu ("View angle", camera);
    }
    juce::PopupMenu palette;
    int colour = 0;
    for (auto name : { "Theme", "Monochrome", "Ice", "Ember", "Violet", "Inferno", "Viridis", "Phosphor" })
    {
        const auto val = static_cast<SignalPalette> (colour++);
        choice (palette, name, opts.palettes[panel] == val, [=] (auto& n) { n.palettes[panel] = val; });
    }
    menu.addSubMenu ("Signal colours", palette);
    menu.addSeparator();
    juce::PopupMenu plots;
    for (auto plot : visualiserPlots)
        plots.addItem (visualiserPlotTitles[static_cast<size_t> (plot)], true, plot == currentPlot, [safe, plot]
        {
            if (! safe || ! safe->isEnabled()) return;
            safe->setPlot (plot);
            if (safe->onPlotChanged) safe->onPlotChanged (plot);
        });
    menu.addSubMenu ("Chart type", plots);
    if (onOpenWindow) SkinMenu::add (menu, "openWindow", "Open in window", [safe] { if (safe && safe->isEnabled() && safe->onOpenWindow) safe->onOpenWindow(); });
    if (onDuplicate) SkinMenu::add (menu, "copy", "Duplicate panel", [safe] { if (safe && safe->isEnabled() && safe->onDuplicate) safe->onDuplicate(); });
    if (auto* host = findParentComponentOfClass<AudioVisualiserWindow>())
        menu.addItem ("Keep window on top", true, host->isAlwaysOnTop(), [safe]
        {
            if (safe && safe->isEnabled())
                if (auto* window = safe->findParentComponentOfClass<AudioVisualiserWindow>()) window->togglePin();
        });
    menu.addSeparator();
    menu.addItem ("Freeze this panel", true, shared.isFrozen(), [safe]
    {
        if (safe && safe->isEnabled()) safe->shared.setFrozen (! safe->shared.isFrozen());
    });
    SkinMenu::add (menu, "reset", "Clear this panel", [safe] { if (safe && safe->isEnabled()) safe->shared.clear(); });
    if (onRemove)
    {
        menu.addSeparator();
        SkinMenu::add (menu, "remove", "Remove panel", [safe] { if (safe && safe->isEnabled() && safe->onRemove) safe->onRemove(); });
    }
    return menu;
}

void AudioVisualiserComponent::showSettingsMenu (std::optional<juce::Point<int>> screenPoint)
{
    if (! isEnabled()) return;
    auto anchor = juce::PopupMenu::Options().withTargetComponent (&settings);
    if (screenPoint) anchor = anchor.withTargetScreenArea ({ screenPoint->x, screenPoint->y, 1, 1 });
    SkinMenu::show (createSettingsMenu(), anchor);
}
