#include "ui/SkinMenu.h"
#include "SignalPathMenu.h"
#include "SignalPath.h"
#include "JuceSkinAdapter.h"
#include "skin/PlayerComponentCatalog.h"

namespace SignalPath
{
Link::Link()
{
    setTitle ("Open Signal Path and sound check");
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
    return text + "Open Signal Path and sound check (Cmd+Shift+I)";
   #else
    return text + "Open Signal Path and sound check (Ctrl+Shift+I)";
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
const char* label (Stage stage)
{
    switch (stage)
    {
        case Stage::source:         return "Source";
        case Stage::decoding:       return "Decode";
        case Stage::conversion:     return "Sample rate";
        case Stage::ratePolicy:     return "Rate policy";
        case Stage::channels:       return "Mix layout";
        case Stage::normalization:  return "Normalization";
        case Stage::spatial:        return "Scene";
        case Stage::speed:          return "Playback speed";
        case Stage::transition:     return "Transitions";
        case Stage::channelPre:     return "Channel preamp";
        case Stage::inserts:        return "Channel inserts";
        case Stage::strips:         return "Channel EQ / mix";
        case Stage::masterPre:      return "Master preamp";
        case Stage::masterInserts:  return "Master inserts";
        case Stage::master:         return "Master";
        case Stage::comparison:     return "Level match";
        case Stage::volume:         return "Volume";
        case Stage::monitoring:     return "Monitoring";
        case Stage::calibration:    return "Calibration";
        case Stage::headphoneEq:    return "Headphone EQ";
        case Stage::routing:        return "Output ports";
        case Stage::device:         return "Device";
        case Stage::systemPlayback: return "System playback";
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
        case SoundCheck::noDevice:         return { "Output device offline", "Choose an output device in Audio settings." };
        case SoundCheck::disconnected:     return { "All output ports disconnected", "Assign ports in Audio settings under Output routing." };
        case SoundCheck::noTrack:          return { "Player idle", "Choose a track and press Play." };
        case SoundCheck::unavailableTrack: return { "Track unavailable", "Check the music source or try another track." };
        case SoundCheck::loading:          return { "Buffering audio", "Wait for the track to load, then check again." };
        case SoundCheck::idle:             return { "Playback stopped or paused", "Press Play to start or resume this track." };
        case SoundCheck::inputError:       return { "Live input error", "Check the audio source in Audio settings." };
        case SoundCheck::inputWaiting:     return { "Waiting for microphone access", "Review the microphone permission prompt." };
        case SoundCheck::inputStopped:     return { "Live input stopped", "Choose Start input in Audio settings." };
        case SoundCheck::volumeOff:        return { "Player volume at zero", "Raise the player volume gradually." };
        case SoundCheck::masterMuted:      return { "Master muted", "Turn off Mute on the Master in Studio B." };
        case SoundCheck::masterFaderDown:  return { "Master fader at minimum", "Raise the Master fader gradually in Studio B." };
        case SoundCheck::channelsMuted:    return { "All speaker channels muted", "Unmute a speaker in the Studio B mixer." };
        case SoundCheck::calibration:      return { "Calibration test active", "Stop the test to return to the music." };
        case SoundCheck::dopPaused:        return { "DoP paused", "Check the DAC volume, then choose Resume DoP." };
        case SoundCheck::dopActive:        return { "DoP uses hardware volume", "Check the DAC input and hardware volume." };
        case SoundCheck::systemPlayback:   return { "System playback controls output", "Check the system output device and volume." };
        case SoundCheck::unroutedSignal:   return { "Only disconnected channels show level", "Check Output routing in Audio settings." };
        case SoundCheck::routedSignal:     return { "Level on a connected output", "Check the selected device and hardware volume." };
        case SoundCheck::quietInput:       return { "Source meter at or below -60 dBFS", "Check the source or try another passage." };
        case SoundCheck::quietMix:         return { "Source meter active, output meter quiet", "Check Mute, Solo and routing in Studio B." };
        case SoundCheck::quietMonitor:     return { "Mix meter active, headphone meter quiet", "Check monitoring in Audio settings." };
        case SoundCheck::unverified:       return { "Signal level unverified", "Reopen Signal Path during playback." };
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
          title (details ? "All stages" : "Signal Path"), status (details ? timestamp : snapshot.status),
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
            if (step.impact == Impact::mayAlterSamples) spoken << ", may change samples";
            if (step.impact == Impact::unverified) spoken << ", unverified";
        }
        setTitle (spoken + "\nBit transparency unverified");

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
            text (g, left, "May change samples", caption, muted);
            marker (g, area.removeFromLeft (pad), Impact::unverified);
            text (g, area, "Bit transparency unverified", caption, muted);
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
    const auto time = "Snapshot " + juce::Time::getCurrentTime().formatted ("%H:%M:%S");
    result.addCustomItem (3, std::make_unique<Diagram> (anchor, report, View::overview, time), nullptr, "Signal Path");
    details.addCustomItem (3, std::make_unique<Diagram> (anchor, report, View::details, time), nullptr, "All stages");
    result.addSeparator();
    SkinMenu::subMenu (result, "routing", "All stages", std::move (details));
    SkinMenu::subMenu (result, "reset", "Reset stage", std::move (resets));
    SkinMenu::add (result, "settings", audioSettings, "Audio settings");
    SkinMenu::add (result, "effects", studio, "Open Studio B");
    return result;
}
}
