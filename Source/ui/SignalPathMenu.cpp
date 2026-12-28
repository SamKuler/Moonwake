#include "ui/SkinMenu.h"
#include "SignalPathMenu.h"
#include "i18n/TranslationManager.h"
#include "SignalPath.h"
#include "JuceSkinAdapter.h"
#include "skin/PlayerComponentCatalog.h"

namespace SignalPath
{
Link::Link()
{
    I18n::bind (*this, [this]
    {
        setTitle (I18n::tr ("studio.openSignalPathAndSoundCheck"));
    });
    setWantsKeyboardFocus (true);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setRepaintsOnMouseActivity (true);
}

bool Link::keyPressed (const juce::KeyPress& key)
{
    if (! isEnabled() || ! onOpen || (key != juce::KeyPress::returnKey && key != juce::KeyPress::spaceKey)) return false;
    onOpen (*this);
    return true;
}

void Link::mouseUp (const juce::MouseEvent& event)
{
    if (isEnabled() && onOpen && event.mods.isLeftButtonDown() && ! event.mods.isPopupMenu()
        && event.mouseWasClicked() && getLocalBounds().contains (event.getPosition()))
        onOpen (*this);
}

juce::String Link::getTooltip()
{
    auto text = juce::Label::getTooltip();
    if (text.isNotEmpty()) text << "\n";
   #if JUCE_MAC
    return text + I18n::tr ("studio.openSignalPathAndSoundCheckCmd");
   #else
    return text + I18n::tr ("studio.openSignalPathAndSoundCheckCtrl");
   #endif
}

void Link::paint (juce::Graphics& g)
{
    juce::Label::paint (g);
    if (! JuceSkinAdapter::hasVisibleKeyboardFocus (*this)) return;
    auto colour = findColour (juce::Label::textColourId);
    float radius = 4.f, stroke = 1.f;
    if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
    {
        constexpr auto target = SkinRenderTarget::label;
        if (adapter->usesContext (*this, target, "state.focused")) return;
        if (const auto style = adapter->textStyleFor (*this, target, {}))
            colour = style->colour;
        colour = adapter->colourTokenFor (*this, target, "colors.signalPath.focus", colour);
        radius = juce::jlimit (0.f, 24.f, adapter->metricTokenFor (*this, target, "metrics.signalPath.focusRadius", radius));
        stroke = juce::jlimit (1.f, 4.f, adapter->metricTokenFor (*this, target, "metrics.signalPath.focusWidth", stroke));
    }
    g.setColour (colour);
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (stroke), radius, stroke);
}

std::unique_ptr<juce::AccessibilityHandler> Link::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::button,
        juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press,
            [this] { if (isEnabled() && onOpen) onOpen (*this); }));
}

namespace
{
juce::String label (Stage stage)
{
    switch (stage)
    {
        case Stage::source:         return I18n::tr ("studio.source");
        case Stage::decoding:       return I18n::tr ("studio.decode");
        case Stage::conversion:     return I18n::tr ("studio.sampleRate");
        case Stage::ratePolicy:     return I18n::tr ("studio.ratePolicy");
        case Stage::channels:       return I18n::tr ("studio.mixLayout");
        case Stage::normalization:  return I18n::tr ("studio.normalization");
        case Stage::spatial:        return I18n::tr ("studio.scene");
        case Stage::speed:          return I18n::tr ("studio.playbackSpeed");
        case Stage::transition:     return I18n::tr ("studio.transitions");
        case Stage::channelPre:     return I18n::tr ("studio.channelPreamp");
        case Stage::inserts:        return I18n::tr ("studio.channelInserts");
        case Stage::strips:         return I18n::tr ("studio.channelEqMix");
        case Stage::masterPre:      return I18n::tr ("studio.masterPreamp");
        case Stage::masterInserts:  return I18n::tr ("studio.masterInserts");
        case Stage::master:         return I18n::tr ("studio.master");
        case Stage::comparison:     return I18n::tr ("studio.levelMatch");
        case Stage::volume:         return I18n::tr ("studio.volume");
        case Stage::monitoring:     return I18n::tr ("studio.monitoring");
        case Stage::calibration:    return I18n::tr ("studio.calibration");
        case Stage::headphoneEq:    return I18n::tr ("studio.headphoneEq");
        case Stage::routing:        return I18n::tr ("studio.outputPorts");
        case Stage::device:         return I18n::tr ("studio.device");
        case Stage::systemPlayback: return I18n::tr ("studio.systemPlayback");
        case Stage::dop:            return "DSD over PCM";
    }
    return "";
}

bool mainStage (Stage stage)
{
    return stage == Stage::spatial || stage == Stage::channels || stage == Stage::master || stage == Stage::monitoring;
}

struct Guidance
{
    juce::String finding, nextStep;
};

Guidance guidance (SoundCheck sound)
{
    switch (sound)
    {
        case SoundCheck::noDevice:         return { I18n::tr ("studio.outputDeviceOffline"), I18n::tr ("studio.chooseAnOutputDeviceInAudioSettings") };
        case SoundCheck::disconnected:     return { I18n::tr ("studio.allOutputPortsDisconnected"), I18n::tr ("studio.assignPortsInAudioSettingsUnderOutput") };
        case SoundCheck::noTrack:          return { I18n::tr ("studio.playerIdle"), I18n::tr ("studio.chooseATrackAndPressPlay") };
        case SoundCheck::unavailableTrack: return { I18n::tr ("studio.trackUnavailable"), I18n::tr ("studio.checkTheMusicSourceOrTryAnother") };
        case SoundCheck::loading:          return { I18n::tr ("studio.bufferingAudio"), I18n::tr ("studio.waitForTheTrackToLoadThen") };
        case SoundCheck::idle:             return { I18n::tr ("studio.playbackStoppedOrPaused"), I18n::tr ("studio.pressPlayToStartOrResumeThis") };
        case SoundCheck::inputError:       return { I18n::tr ("studio.liveInputError"), I18n::tr ("studio.checkTheAudioSourceInAudioSettings") };
        case SoundCheck::inputWaiting:     return { I18n::tr ("studio.waitingForMicrophoneAccess"), I18n::tr ("studio.reviewTheMicrophonePermissionPrompt") };
        case SoundCheck::inputStopped:     return { I18n::tr ("studio.liveInputStopped"), I18n::tr ("studio.chooseStartInputInAudioSettings") };
        case SoundCheck::volumeOff:        return { I18n::tr ("studio.playerVolumeAtZero"), I18n::tr ("studio.raiseThePlayerVolumeGradually") };
        case SoundCheck::masterMuted:      return { I18n::tr ("studio.masterMuted"), I18n::tr ("studio.turnOffMuteOnTheMasterIn") };
        case SoundCheck::masterFaderDown:  return { I18n::tr ("studio.masterFaderAtMinimum"), I18n::tr ("studio.raiseTheMasterFaderGraduallyInStudio") };
        case SoundCheck::channelsMuted:    return { I18n::tr ("studio.allSpeakerChannelsMuted"), I18n::tr ("studio.unmuteASpeakerInTheStudioB") };
        case SoundCheck::calibration:      return { I18n::tr ("studio.calibrationTestActive"), I18n::tr ("studio.stopTheTestToReturnToThe") };
        case SoundCheck::dopPaused:        return { I18n::tr ("studio.dopPaused"), I18n::tr ("studio.checkTheDacVolumeThenChooseResume") };
        case SoundCheck::dopActive:        return { I18n::tr ("studio.dopUsesHardwareVolume"), I18n::tr ("studio.checkTheDacInputAndHardwareVolume") };
        case SoundCheck::systemPlayback:   return { I18n::tr ("studio.systemPlaybackControlsOutput"), I18n::tr ("studio.checkTheSystemOutputDeviceAndVolume") };
        case SoundCheck::unroutedSignal:   return { I18n::tr ("studio.onlyDisconnectedChannelsShowLevel"), I18n::tr ("studio.checkOutputRoutingInAudioSettings") };
        case SoundCheck::routedSignal:     return { I18n::tr ("studio.levelOnAConnectedOutput"), I18n::tr ("studio.checkTheSelectedDeviceAndHardwareVolume") };
        case SoundCheck::quietInput:       return { I18n::tr ("studio.sourceMeterAtOrBelow60Dbfs"), I18n::tr ("studio.checkTheSourceOrTryAnotherPassage") };
        case SoundCheck::quietMix:         return { I18n::tr ("studio.sourceMeterActiveOutputMeterQuiet"), I18n::tr ("studio.checkMuteSoloAndRoutingInStudio") };
        case SoundCheck::quietMonitor:     return { I18n::tr ("studio.mixMeterActiveHeadphoneMeterQuiet"), I18n::tr ("studio.checkMonitoringInAudioSettings") };
        case SoundCheck::unverified:       return { I18n::tr ("studio.signalLevelUnverified"), I18n::tr ("studio.reopenSignalPathDuringPlayback") };
    }
    return {};
}

enum class View { overview, details };

class Diagram final : public juce::PopupMenu::CustomComponent
{
public:
    Diagram (juce::Component& anchor, const Report& snapshot, View view, const juce::String& timestamp)
        : CustomComponent (false), details (view == View::details),
          font (anchor.getLookAndFeel().getPopupMenuFont()),
          title (details ? I18n::tr ("studio.allStages") : I18n::tr ("studio.signalPath")), status (details ? timestamp : snapshot.status),
          source (snapshot.title), device (snapshot.deviceName), check (guidance (snapshot.sound))
    {
        auto& look = anchor.getLookAndFeel();
        ink = look.findColour (juce::PopupMenu::textColourId);
        auto* adapter = dynamic_cast<JuceSkinAdapter*> (&look);
        constexpr auto target = SkinRenderTarget::popupMenu;
        const auto metric = [&] (const char* name, float fallback, float low, float high)
        {
            const auto value = adapter ? adapter->metricTokenFor (*this, target, "metrics.signalPath." + juce::String (name), fallback) : fallback;
            return juce::jlimit (low, high, value);
        };
        const auto colour = [&] (const char* name, juce::Colour fallback)
        {
            return adapter ? adapter->colourTokenFor (*this, target, "colors.signalPath." + juce::String (name), fallback) : fallback;
        };
        if (adapter)
        {
            SkinRenderContext context;
            context.menuPart = "item";
            if (const auto style = adapter->textStyleFor (*this, target, context))
                ink = style->colour;
            font = adapter->fontForTokens (*this, target, "fonts.signalPath", "metrics.signalPath.textSize", font);
        }
        font = font.withHeight (metric ("textSize", font.getHeight(), 10, 22));
        ink = colour ("text", ink);
        accent = colour ("accent", adapter ? adapter->colourTokenFor (*this, target,
            ink.getPerceivedBrightness() > 0.5f ? "colors.studio.signal" : "colors.listening.signal", ink) : ink);
        muted = colour ("muted", ink.withMultipliedAlpha (0.72f));
        connector = colour ("connector", ink.withMultipliedAlpha (0.18f));
        neutral = colour ("neutral", ink.withMultipliedAlpha (0.36f));
        const auto bypass = std::any_of (snapshot.steps.begin(), snapshot.steps.end(), [] (const auto& step)
        {
            return step.stage == Stage::dop || step.stage == Stage::systemPlayback;
        });
        juce::String spoken = title + "  " + status;
        if (! details) spoken << "\n" << check.finding << ". " << check.nextStep;
        spoken << "\n" << source;
        for (const auto& step : snapshot.steps)
        {
            if (details)
            {
                rows.push_back (step);
                if (step.stage == Stage::source && step.value.isEmpty()) rows.back().value = source;
                if (step.stage == Stage::device && step.value.isEmpty()) rows.back().value = device;
            }
            else if (step.stage == Stage::source) sourceFormat = step.value;
            else if (step.stage == Stage::device) outputFormat = step.value;
            else if (bypass || mainStage (step.stage) || step.impact != Impact::neutral
                     || step.stage == Stage::volume || step.stage == Stage::speed)
                rows.push_back (step);
            spoken << "\n" << label (step.stage) << "  ";
            if (step.stage == Stage::device) spoken << device << "  ";
            spoken << step.value;
            if (step.impact == Impact::mayAlterSamples) spoken << I18n::tr ("studio.mayChangeSamplesSuffix");
            if (step.impact == Impact::unverified) spoken << I18n::tr ("studio.unverifiedSuffix");
        }
        setTitle (spoken + I18n::tr ("studio.bitTransparencyBreak"));

        const auto em = font.getHeight();
        pad = juce::roundToInt (metric ("padding", em * 0.85f, 8, 20));
        iconSize = metric ("iconSize", em * 1.32f, 6, 2.f * static_cast<float> (pad));
        markerSize = metric ("markerSize", em * 0.37f, 2, static_cast<float> (pad));
        gutter = pad * 2;
        header = juce::jmax (pad * 2, juce::roundToInt (em * 1.2f));
        endpoint = juce::jmax (pad * 3 + pad / 2, juce::roundToInt (em * 2.4f) + pad / 2);
        const auto fixed = header + pad * 2 + (details ? pad * 2 : endpoint * 3);
        // JUCE caps a custom menu item at 600 logical pixels.
        row = juce::jmin (juce::roundToInt (metric ("rowHeight", em * (details ? 1.35f : 1.45f), em, 48)),
                         (600 - fixed) / juce::jmax (1, static_cast<int> (rows.size())));
        height = fixed + row * static_cast<int> (rows.size());
        auto desired = juce::roundToInt (em * (details ? 26.0f : 21.0f));
        if (! details)
            desired = juce::jmax (desired, pad * 2 + juce::GlyphArrangement::getStringWidthInt (font.boldened(), check.finding),
                                          pad * 2 + juce::GlyphArrangement::getStringWidthInt (font, check.nextStep));
        for (const auto& step : rows)
            if (mainStage (step.stage))
                desired = juce::jmax (desired, pad * 3 + gutter
                    + juce::GlyphArrangement::getStringWidthInt (font.boldened(), label (step.stage))
                    + juce::GlyphArrangement::getStringWidthInt (font, step.value));
        width = juce::jlimit (380, 540, desired);
    }

    void getIdealSize (int& w, int& h) override { w = width; h = height; }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::label);
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().reduced (pad, pad / 2);
        auto heading = area.removeFromTop (header);
        const auto bold = font.boldened();
        const auto caption = font.withHeight (font.getHeight() * 0.93f);
        text (g, heading.removeFromLeft (heading.getWidth() / 2), title,
              bold.withHeight (font.getHeight() * 1.12f), ink);
        text (g, heading, status, caption, muted, juce::Justification::centredRight);
        area.removeFromTop (pad / 2);

        if (! details)
        {
            auto hint = area.removeFromTop (endpoint);
            hint.removeFromBottom (pad / 2);
            text (g, hint.removeFromTop (hint.getHeight() / 2), check.finding, bold, ink);
            text (g, hint, check.nextStep, font, muted);

            const auto top = area.removeFromTop (endpoint);
            const auto bottom = area.removeFromBottom (endpoint);
            const auto x = area.getX() + pad / 2;
            g.setColour (connector);
            auto from = top.getCentreY() + pad;
            for (size_t i = 0; i < rows.size(); ++i)
            {
                const auto y = area.getY() + static_cast<int> (i) * row + row / 2;
                g.drawVerticalLine (x, static_cast<float> (from), static_cast<float> (y - pad / 3));
                from = y + pad / 3 + 1;
            }
            g.drawVerticalLine (x, static_cast<float> (from), static_cast<float> (bottom.getCentreY() - pad));
            drawEndpoint (g, top, source, sourceFormat, "song");
            drawEndpoint (g, bottom, device, outputFormat, "speaker");
        }

        for (const auto& step : rows)
        {
            auto line = area.removeFromTop (row);
            marker (g, line.removeFromLeft (pad), step.impact);
            line.removeFromLeft (gutter - pad);
            const auto key = label (step.stage);
            const auto primary = mainStage (step.stage);
            const auto& face = primary ? bold : font;
            const auto keyWidth = juce::GlyphArrangement::getStringWidthInt (face, key) + pad;
            text (g, line.removeFromLeft (keyWidth), key, face, primary ? ink : muted);
            text (g, line, step.value, font, ink, juce::Justification::centredRight);
        }

        if (details)
        {
            area.removeFromTop (pad / 2);
            auto left = area.removeFromLeft (area.getWidth() / 2);
            marker (g, left.removeFromLeft (pad), Impact::mayAlterSamples);
            text (g, left, I18n::tr ("studio.mayChangeSamples"), caption, muted);
            marker (g, area.removeFromLeft (pad), Impact::unverified);
            text (g, area, I18n::tr ("studio.bitTransparencyUnverified"), caption, muted);
        }
    }

private:
    static void text (juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& value,
                      const juce::Font& face, juce::Colour colour,
                      juce::Justification align = juce::Justification::centredLeft)
    {
        g.setFont (face);
        g.setColour (colour);
        g.drawText (value, bounds, align);
    }

    bool drawSymbol (juce::Graphics& g, const char* slot, juce::Rectangle<float> bounds) const
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
        constexpr auto target = SkinRenderTarget::popupMenu;
        if (! skin || ! skin->hasSlotStyle (*this, target, slot)) return false;
        SkinRenderContext context;
        context.bounds = context.contentBounds = bounds;
        return skin->drawCustomSlot (g, *this, target, slot, SkinRenderTarget::surface,
                                     std::move (context), juce::String (bounds.getY()));
    }

    void drawEndpoint (juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& name,
                       const juce::String& format, const char* glyph) const
    {
        const auto centre = bounds.removeFromLeft (pad).getCentre().toFloat();
        const auto size = iconSize;
        const auto* slot = std::string_view (glyph) == "song" ? "signal.source" : "signal.output";
        if (const auto icon = PlayerComponentCatalog::fallbackIconPath (glyph);
            icon && ! drawSymbol (g, slot, juce::Rectangle<float> (size, size).withCentre (centre)))
        {
            g.setColour (accent);
            g.strokePath (*icon, juce::PathStrokeType (size / 13, juce::PathStrokeType::curved,
                                                       juce::PathStrokeType::rounded),
                          juce::AffineTransform::scale (size / 24).translated (centre.x - size / 2, centre.y - size / 2));
        }
        bounds.removeFromLeft (gutter - pad);
        if (format.isNotEmpty())
        {
            const auto line = juce::roundToInt (font.getHeight() * 1.16f);
            bounds = bounds.withSizeKeepingCentre (bounds.getWidth(), line * 2);
            text (g, bounds.removeFromBottom (line), format, font, muted);
        }
        text (g, bounds, name, font.boldened(), ink);
    }

    void marker (juce::Graphics& g, juce::Rectangle<int> bounds, Impact impact) const
    {
        const auto centre = bounds.getCentre().toFloat().translated (0.5f, 0.5f);
        const auto dot = juce::Rectangle<float> (markerSize, markerSize).withCentre (centre);
        const auto* slot = impact == Impact::neutral ? "signal.neutral"
                         : impact == Impact::unverified ? "signal.unverified" : "signal.change";
        if (drawSymbol (g, slot, dot)) return;
        if (impact == Impact::unverified)
        {
            g.setColour (muted);
            g.drawEllipse (dot, 1.2f);
        }
        else
        {
            g.setColour (impact == Impact::neutral ? neutral : accent);
            g.fillEllipse (dot);
        }
    }

    const bool details;
    juce::Font font;
    juce::Colour ink, accent, muted, connector, neutral;
    float markerSize, iconSize;
    juce::String title, status, source, device, sourceFormat, outputFormat;
    const Guidance check;
    std::vector<Step> rows;
    int pad, gutter, header, endpoint, row, width, height;
};
}

juce::PopupMenu menu (juce::Component& anchor, Report report, juce::PopupMenu resets)
{
    juce::PopupMenu result, details;
    result.setLookAndFeel (&anchor.getLookAndFeel());
    details.setLookAndFeel (&anchor.getLookAndFeel());
    const auto time = I18n::tr ("studio.snapshot") + juce::Time::getCurrentTime().formatted ("%H:%M:%S");
    result.addCustomItem (3, std::make_unique<Diagram> (anchor, report, View::overview, time), nullptr, I18n::tr ("studio.signalPath"));
    details.addCustomItem (3, std::make_unique<Diagram> (anchor, report, View::details, time), nullptr, I18n::tr ("studio.allStages"));
    result.addSeparator();
    SkinMenu::subMenu (result, "routing", I18n::tr ("studio.allStages"), std::move (details));
    SkinMenu::subMenu (result, "reset", I18n::tr ("studio.resetStage"), std::move (resets));
    SkinMenu::add (result, "settings", audioSettings, I18n::tr ("studio.audioSettings"));
    SkinMenu::add (result, "effects", studio, I18n::tr ("studio.openStudioB"));
    return result;
}
}
