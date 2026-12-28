#include "AudioVisualiserWindow.h"
#include "i18n/TranslationManager.h"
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
    const auto modes = [&] (auto member, std::initializer_list<juce::String> names, const juce::String& groupName = {})
    {
        using Mode = std::remove_cvref_t<decltype (opts.*member)>;
        juce::PopupMenu group;
        int index = 0;
        for (auto label : names)
        {
            const auto value = static_cast<Mode> (index++);
            choice (groupName.isNotEmpty() ? group : menu, label, opts.*member == value, [=] (auto& next) { next.*member = value; });
        }
        if (groupName.isNotEmpty()) menu.addSubMenu (groupName, group);
    };
    const auto range = [&] (const juce::String& name, int VisualiserOptions::* member, std::initializer_list<int> values, juce::String suffix)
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
        menu.addSubMenu (I18n::tr ("studio.signalSource"), sources);
    }
    const auto& labels = shared.availableChannels();
    const auto pair = shared.availablePair();
    const auto labelFor = [&] (int channel)
    {
        const auto label = labels[channel];
        return label.isNotEmpty() ? label : I18n::tr ("studio.channel") + juce::String (channel + 1) + I18n::tr ("studio.unavailable");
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
    input.addSubMenu (I18n::tr ("studio.firstChannel"), firstChannel, ! labels.isEmpty());
    input.addSubMenu (I18n::tr ("studio.secondChannel"), secondChannel, labels.size() > 1);
    if (panel != 3)
    {
        input.addSeparator();
        const std::array names {
            labelFor (pair.left) + " / " + labelFor (pair.right),
            I18n::tr ("studio.midSide"),
            I18n::format ("studio.plot.onlyChannel", {{ "channel", labelFor (pair.left) }}),
            I18n::format ("studio.plot.onlyChannel", {{ "channel", labelFor (pair.right) }}),
            I18n::tr ("studio.midOnly"), I18n::tr ("studio.sideOnly") };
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
        input.addSubMenu (I18n::tr ("studio.singleChannel"), singles, ! labels.isEmpty());
    }
    menu.addSubMenu (I18n::tr ("studio.plot.channels"), input);
    menu.addSeparator();
    if (panel == 0)
    {
        modes (&VisualiserOptions::spectrogram, { I18n::tr ("studio.spectrogram"), I18n::tr ("studio.3dWaterfall") });
        range (I18n::tr ("studio.history"), &VisualiserOptions::historySeconds, { 5, 8, 15, 30, 60 }, " s");
    }
    if (panel == 1)
    {
        modes (&VisualiserOptions::spectrum, { I18n::tr ("studio.continuousCurve"), I18n::tr ("studio.discreteBands") });
        if (opts.spectrum == SpectrumMode::bars)
            range (I18n::tr ("studio.frequencyBands"), &VisualiserOptions::bands, { 32, 64, 128 }, "");
        choice (menu, I18n::tr ("studio.peakHold"), opts.peakHold, [] (auto& next) { next.peakHold = ! next.peakHold; });
    }
    if (panel <= 1)
    {
        juce::PopupMenu channels;
        const auto arrangement = panel == 0 ? &VisualiserOptions::separateSpectrogramChannels : &VisualiserOptions::separateSpectrumChannels;
        choice (channels, I18n::tr ("studio.combinedEnergy"), ! (opts.*arrangement), [=] (auto& next) { next.*arrangement = false; });
        choice (channels, I18n::tr ("studio.separateChannels"), opts.*arrangement, [=] (auto& next) { next.*arrangement = true; });
        menu.addSubMenu (I18n::tr ("studio.channelArrangement"), channels, shared.signalCount() == 2);
        auto member = panel == 0 ? &VisualiserOptions::historyFrequency : &VisualiserOptions::spectrumFrequency;
        const auto& f = opts.*member;
        juce::PopupMenu scales, limits, levels, measures;
        int i = 0;
        for (auto label : { I18n::tr ("studio.plot.linearScale"), I18n::tr ("studio.logarithmic"), I18n::tr ("studio.mel") })
        {
            auto val = static_cast<VisualiserScale> (i++);
            choice (scales, label, val == f.scale, [=] (auto& next) { (next.*member).scale = val; });
        }
        choice (limits, I18n::tr ("studio.fullRangeNyquist"), f.maximumHz == 0, [=] (auto& next) { (next.*member).maximumHz = 0; });
        for (int hz : { 2000, 10000, 20000 })
            choice (limits, juce::String (hz / 1000) + " kHz", hz == f.maximumHz, [=] (auto& next) { (next.*member).maximumHz = hz; });
        for (int db : { 60, 90, 120 })
            choice (levels, juce::String (-db) + I18n::tr ("studio.to0Dbfs"), db == f.levelRange, [=] (auto& next) { (next.*member).levelRange = db; });
        menu.addSubMenu (I18n::tr ("studio.frequencyScale"), scales);
        int measureIndex = 0;
        const auto scaleDefault = f.scale == VisualiserScale::mel ? I18n::tr ("studio.plot.defaultEnergy")
                                                                  : I18n::tr ("studio.plot.defaultPeak");
        for (auto label : { scaleDefault, I18n::tr ("studio.peak"), I18n::tr ("studio.plot.rms"), I18n::tr ("studio.plot.energy") })
        {
            const auto measure = static_cast<BandMeasure> (measureIndex++);
            choice (measures, label, f.measure == measure, [=] (auto& next) { (next.*member).measure = measure; });
        }
        menu.addSubMenu (I18n::tr ("studio.plot.bandMeasure"), measures);
        menu.addSubMenu (I18n::tr ("studio.frequencyLimit"), limits);
        menu.addSubMenu (I18n::tr ("studio.levelRange"), levels);
    }
    if (panel == 2)
    {
        modes (&VisualiserOptions::waveform, { I18n::tr ("studio.plot.overview"), I18n::tr ("studio.sampleScope") });
        if (opts.waveform == WaveformMode::overview)
        {
            modes (&VisualiserOptions::waveformRms, { I18n::tr ("studio.peak"), I18n::tr ("studio.plot.rms") },
                   I18n::tr ("studio.plot.detectionMethod"));
            range (I18n::tr ("studio.timeRange"), &VisualiserOptions::overviewSeconds, { 1, 5, 15, 30, 60 }, " s");
        }
        else
            range (I18n::tr ("studio.timeRange"), &VisualiserOptions::scopeMs, { 5, 10, 20, 50, 100 }, " ms");
        juce::PopupMenu amplitude, channels;
        for (float v : { 0.f, 1.f, 0.5f, 0.25f })
            choice (amplitude, juce::exactlyEqual (v, 0.0f) ? I18n::tr ("studio.auto") : visualiserAmplitudeLabel (v),
                    juce::exactlyEqual (opts.amplitude, v), [=] (auto& next) { next.amplitude = v; });
        choice (channels, I18n::tr ("studio.separateChannels"), ! opts.overlay, [] (auto& n) { n.overlay = false; });
        choice (channels, I18n::tr ("studio.overlayChannels"), opts.overlay, [] (auto& n) { n.overlay = true; });
        menu.addSubMenu (I18n::tr ("studio.amplitude"), amplitude);
        menu.addSubMenu (I18n::tr ("studio.channelArrangement"), channels, shared.signalCount() == 2);
    }
    if (panel == 3)
    {
        modes (&VisualiserOptions::stereo, { I18n::tr ("studio.vectorscopeMS"), I18n::tr ("studio.xyLR"), I18n::tr ("studio.plot.relativeLevelFan"),
                                           I18n::tr ("studio.3dTimeTrail"), I18n::tr ("studio.polarSampleLabel"), I18n::tr ("studio.plot.polarLevel") });
        if (opts.stereo == StereoMode::polarLevel)
        {
            modes (&VisualiserOptions::polarDetection, { I18n::tr ("studio.peak"), I18n::tr ("studio.plot.rms"), I18n::tr ("studio.plot.envelope") },
                   I18n::tr ("studio.plot.detectionMethod"));
            modes (&VisualiserOptions::polarScale, { I18n::tr ("studio.plot.relative"), I18n::tr ("studio.plot.linearDbfs") },
                   I18n::tr ("studio.plot.radiusScale"));
        }
        if (opts.stereo == StereoMode::fan)
            modes (&VisualiserOptions::fanMeasure, { I18n::tr ("studio.plot.energy"), I18n::tr ("studio.peak"), I18n::tr ("studio.plot.rms") },
                   I18n::tr ("studio.plot.detectionMethod"));
        if (opts.stereo == StereoMode::lissajous)
            modes (&VisualiserOptions::xyScale, { I18n::tr ("studio.auto"), I18n::tr ("studio.plot.absolute") }, I18n::tr ("studio.plot.traceScale"));
        range (opts.stereo == StereoMode::lissajous || opts.stereo == StereoMode::fan
                   ? I18n::tr ("studio.plot.observationWindow") : I18n::tr ("studio.plot.correlationWindow"),
               &VisualiserOptions::observationMs, { 50, 80, 100, 200 }, " ms");
        if (opts.stereo == StereoMode::midSide || opts.stereo == StereoMode::polarSample)
        {
            const bool midSide = opts.stereo == StereoMode::midSide;
            modes (midSide ? &VisualiserOptions::midSideScale : &VisualiserOptions::polarSampleScale,
                   { I18n::tr ("studio.auto"), I18n::tr ("studio.plot.absolute") }, I18n::tr ("studio.plot.traceScale"));
            range (I18n::tr ("studio.plot.persistence"), midSide ? &VisualiserOptions::midSidePersistenceMs : &VisualiserOptions::persistenceMs,
                   { 100, 250, 450, 900 }, " ms");
        }
        if (opts.stereo == StereoMode::trail)
            range (I18n::tr ("studio.trailLength"), &VisualiserOptions::trailMs, { 100, 500, 1000, 2000 }, " ms");
    }
    if ((panel == 0 && opts.spectrogram == SpectrogramMode::waterfall) || (panel == 3 && opts.stereo == StereoMode::trail))
    {
        auto member = panel == 0 ? &VisualiserOptions::waterfallCamera : &VisualiserOptions::stereoCamera;
        juce::PopupMenu camera;
        for (auto [name, preset] : std::initializer_list<std::pair<juce::String, PlotCamera>> {
                { I18n::tr ("studio.resetView"), {} }, { I18n::tr ("studio.front"), { 0, 0, 1 } }, { I18n::tr ("studio.top"), { 0, 1.45f, 1 } },
                { I18n::tr ("studio.side"), { 1.55f, 0.1f, 1 } } })
            choice (camera, name, opts.*member == preset, [=] (auto& n) { n.*member = preset; });
        if (panel == 0)
        {
            constexpr PlotCamera timeAcross { -1.55f, 0.68f, 1.f };
            choice (camera, I18n::tr ("studio.plot.timeAcross"), opts.waterfallCamera == timeAcross,
                    [=] (auto& n) { n.waterfallCamera = timeAcross; });
        }
        menu.addSubMenu (I18n::tr ("studio.viewAngle"), camera);
    }
    juce::PopupMenu palette;
    int colour = 0;
    for (auto name : { I18n::tr ("studio.theme"), I18n::tr ("studio.monochrome"), I18n::tr ("studio.ice"), I18n::tr ("studio.ember"), I18n::tr ("studio.violet"), I18n::tr ("studio.inferno"), I18n::tr ("studio.viridis"), I18n::tr ("studio.phosphor") })
    {
        const auto val = static_cast<SignalPalette> (colour++);
        choice (palette, name, opts.palettes[panel] == val, [=] (auto& n) { n.palettes[panel] = val; });
    }
    menu.addSubMenu (I18n::tr ("studio.signalColours"), palette);
    menu.addSeparator();
    juce::PopupMenu plots;
    for (auto plot : visualiserPlots)
        plots.addItem (visualiserPlotTitle (plot), true, plot == currentPlot, [safe, plot]
        {
            if (! safe || ! safe->isEnabled()) return;
            safe->setPlot (plot);
            if (safe->onPlotChanged) safe->onPlotChanged (plot);
        });
    menu.addSubMenu (I18n::tr ("studio.chartType"), plots);
    if (onOpenWindow) SkinMenu::add (menu, "openWindow", I18n::tr ("studio.openInWindow"), [safe] { if (safe && safe->isEnabled() && safe->onOpenWindow) safe->onOpenWindow(); });
    if (onDuplicate) SkinMenu::add (menu, "copy", I18n::tr ("studio.duplicatePanel"), [safe] { if (safe && safe->isEnabled() && safe->onDuplicate) safe->onDuplicate(); });
    if (auto* host = findParentComponentOfClass<AudioVisualiserWindow>())
        menu.addItem (I18n::tr ("studio.keepWindowOnTop"), true, host->isAlwaysOnTop(), [safe]
        {
            if (safe && safe->isEnabled())
                if (auto* window = safe->findParentComponentOfClass<AudioVisualiserWindow>()) window->togglePin();
        });
    menu.addSeparator();
    menu.addItem (I18n::tr ("studio.freezeThisPanel"), true, shared.isFrozen(), [safe]
    {
        if (safe && safe->isEnabled()) safe->shared.setFrozen (! safe->shared.isFrozen());
    });
    SkinMenu::add (menu, "reset", I18n::tr ("studio.clearThisPanel"), [safe] { if (safe && safe->isEnabled()) safe->shared.clear(); });
    if (onRemove)
    {
        menu.addSeparator();
        SkinMenu::add (menu, "remove", I18n::tr ("studio.removePanel"), [safe] { if (safe && safe->isEnabled() && safe->onRemove) safe->onRemove(); });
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
