#include "ConsoleMixerComponent.h"
#include "ConsoleLayout.h"
#include "ConsoleKnob.h"
#include "EqControls.h"
#include "ConsoleStripComponent.h"
#include "SpeakerRoomComponent.h"
#include "JuceSkinAdapter.h"

namespace
{
constexpr auto mixerTarget = SkinRenderTarget::channelMixer;
}

class ConsoleMixerComponent::InputBank final : public juce::Component
{
public:
    explicit InputBank (ConsoleMixerComponent& mixer) : owner (mixer)
    {
        setComponentID ("console.inputs");
        setTitle ("Read-only input levels");
        caption.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (caption);
    }

    void applySkin (JuceSkinAdapter& skin)
    {
        skin.applySlotStyle (caption, owner, mixerTarget, "strip.peak");
        for (const auto& ch : channels)
        {
            skin.applySlotStyle (ch->name, owner, mixerTarget, "strip.name");
            skin.applySlotStyle (ch->peak, owner, mixerTarget, "strip.gain");
        }
    }

    void update (const SourceMonitorReadings& next, bool reference)
    {
        if (next.available != readings.available || next.layout != readings.layout
            || next.discreteChannels != readings.discreteChannels || reference != isReference)
        {
            isReference = reference;
            channels.clear();
            const auto description = next.discreteChannels > 0 ? juce::String (next.discreteChannels) + " ch"
                : next.layout == OutputLayout::mono ? juce::String ("Mono") : outputLayoutDisplayName (next.layout);
            caption.setText (next.available ? description + (reference ? " JOC reference" : " peaks")
                                                            + juce::String::fromUTF8 (" · dBFS · Read only")
                                            : "Waiting for input", juce::dontSendNotification);
            caption.setTooltip (reference ? "Read-only peaks of the JOC speaker reference mix"
                                          : "Read-only source peaks before output mixing");
            if (next.available)
            {
                using Set = juce::AudioChannelSet;
                const auto set = next.discreteChannels > 0 ? Set::discreteChannels (next.discreteChannels)
                                                           : toAudioChannelSet (next.layout);
                for (const auto type : set.getChannelTypes())
                {
                    auto& ch = *channels.emplace_back (std::make_unique<Channel>());
                    const auto full = Set::getChannelTypeName (type);
                    const auto shortName = type == Set::LFE ? juce::String ("LFE") : Set::getAbbreviatedChannelTypeName (type);
                    ch.key = "source." + shortName;
                    ch.name.setText (next.discreteChannels > 0 ? "CH " + shortName : shortName, juce::dontSendNotification);
                    ch.name.setTitle (full);
                    ch.name.setTooltip (full);
                    ch.peak.setComponentID (ch.key);
                    ch.peak.setTitle (full + " input peak in dBFS");
                    for (auto* label : { &ch.name, &ch.peak })
                    {
                        label->setJustificationType (juce::Justification::centred);
                        addAndMakeVisible (label);
                    }
                }
            }
            if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel())) applySkin (*skin);
            owner.resized();
            resized();
            repaint();
        }
        readings = next;
        for (size_t i = 0; i < channels.size(); ++i)
        {
            auto& ch = *channels[i];
            const auto db = juce::Decibels::gainToDecibels (readings.peaks[i], -60.0f);
            if (juce::exactlyEqual (ch.db, db)) continue;
            ch.db = db;
            ch.peak.setText (db <= -60.0f ? juce::String::fromUTF8 ("−∞") : juce::String (db, 1),
                             juce::dontSendNotification);
            repaint (ch.meter);
        }
    }

    int requiredWidth (int height) const
    {
        const int count = static_cast<int> (channels.size());
        const auto maxRows = juce::jmax (1, (height - captionHeight) / 96);
        return ((count + maxRows - 1) / maxRows) * minRail;
    }

    void resized() override
    {
        auto body = getLocalBounds();
        caption.setBounds (channels.empty() ? body : body.removeFromTop (captionHeight));
        if (channels.empty()) return;
        const int count = static_cast<int> (channels.size());
        const int capacity = juce::jmax (1, getWidth() / minRail);
        const int rows = (count + capacity - 1) / capacity;
        const int columns = (count + rows - 1) / rows;
        for (int i = 0; i < count; ++i)
        {
            auto& ch = *channels[static_cast<size_t> (i)];
            const int row = i / columns, col = i % columns;
            const int x = col * body.getWidth() / columns, y = row * body.getHeight() / rows;
            ch.rail = { x, body.getY() + y, (col + 1) * body.getWidth() / columns - x - 1,
                        (row + 1) * body.getHeight() / rows - y - 1 };
            auto area = ch.rail;
            ch.name.setBounds (area.removeFromTop (26));
            ch.peak.setBounds (area.removeFromBottom (24));
            const auto width = juce::jlimit (8, 22, area.getWidth() / 6);
            const auto content = area.withSizeKeepingCentre (juce::jmin (width + 44, area.getWidth() - 6),
                                                              juce::jmax (0, area.getHeight() - 14));
            ch.meter = content.withWidth (width);
            ch.ticks = content.withLeft (ch.meter.getRight());
        }
    }

    void paint (juce::Graphics& g) override
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
        if (! skin) return;
        const auto style = skin->slotTextStyleFor (owner, mixerTarget, "strip.name", {});
        for (const auto& ch : channels)
        {
            if (! g.clipRegionIntersects (ch->rail)) continue;
            SkinRenderContext ctx;
            ctx.bounds = ctx.contentBounds = ch->rail.toFloat();
            skin->drawCustomSlot (g, owner, mixerTarget, "strip.surface", SkinRenderTarget::surface, ctx, ch->key);
            if (ch->meter.isEmpty()) continue;
            ConsoleStripComponent::drawMeterScale (g, ch->meter, ch->ticks, style ? style->font : ch->name.getFont(),
                style ? style->colour : findColour (juce::Label::textColourId), ch->rail.getWidth() < 90, false);
            juce::Graphics::ScopedSaveState local (g);
            g.reduceClipRegion (ch->meter);
            g.setOrigin (ch->meter.getPosition());
            ctx.bounds = ctx.contentBounds = ch->meter.withZeroOrigin().toFloat();
            ctx.normalisedValue = ConsoleStripComponent::meterRange().convertTo0to1 (ch->db);
            skin->drawCustomSlot (g, owner, mixerTarget, "strip.meter", SkinRenderTarget::progressBar, ctx, ch->key);
        }
    }

private:
    struct Channel
    {
        juce::String key;
        juce::Label name, peak;
        juce::Rectangle<int> rail, meter, ticks;
        float db = -61.0f;
    };
    static constexpr int captionHeight = 24, minRail = 52;
    ConsoleMixerComponent& owner;
    juce::Label caption { {}, "Waiting for input" };
    std::vector<std::unique_ptr<Channel>> channels;
    SourceMonitorReadings readings;
    bool isReference = false;
};

namespace
{
// A fixed coordinate system keeps the strokes and the two silhouettes at the same optical size.
void drawSourceDeck (juce::Graphics& g, juce::Rectangle<float> area, bool vinyl, juce::Colour ink, juce::Colour accent)
{
    const auto scale = juce::jmin (area.getWidth() / 300.f, area.getHeight() / 220.f);
    if (scale <= 0) return;
    juce::Graphics::ScopedSaveState local (g);
    g.addTransform (juce::AffineTransform::scale (scale).translated (area.getCentreX() - 150 * scale,
                                                                    area.getCentreY() - 110 * scale));
    const auto ring = [&] (float x, float y, float radius, juce::Colour c, float weight = 1.25f)
    {
        g.setColour (c);
        g.drawEllipse (x - radius, y - radius, radius * 2, radius * 2, weight);
    };
    const auto disc = [&] (float x, float y, float radius, juce::Colour c)
    {
        g.setColour (c);
        g.fillEllipse (x - radius, y - radius, radius * 2, radius * 2);
    };
    const auto secondary = ink.withMultipliedAlpha (.32f);
    const auto faint = ink.withMultipliedAlpha (.11f);
    if (vinyl)
    {
        disc (124, 110, 102, faint);
        ring (124, 110, 102, ink, 1.6f);
        for (int i = 0; i < 96; ++i)
        {
            const auto angle = juce::MathConstants<float>::twoPi * static_cast<float> (i) / 96.f;
            const juce::Point<float> centre { 124, 110 };
            g.setColour (i % 8 == 0 ? ink : secondary);
            g.drawLine ({ centre.getPointOnCircumference (i % 8 == 0 ? 95.f : 98.f, angle),
                          centre.getPointOnCircumference (100.f, angle) }, 1.f);
        }
        for (int r = 38; r < 93; r += 3)
            ring (124, 110, static_cast<float> (r), r == 92 || r == 65 || r == 47 ? secondary : faint, 1.f);
        disc (124, 110, 32, accent.withMultipliedAlpha (.16f));
        ring (124, 110, 32, accent);
        ring (124, 110, 27, accent.withMultipliedAlpha (.5f));
        disc (124, 110, 3, accent);
        ring (255, 54, 19, secondary);
        ring (255, 54, 14, ink, 1.8f);
        disc (255, 54, 4, accent);
        juce::Path arm;
        arm.startNewSubPath (255, 69);
        arm.cubicTo (255, 129, 229, 122, 223, 151);
        arm.quadraticTo (219, 171, 195, 179);
        g.setColour (ink);
        g.strokePath (arm, juce::PathStrokeType (3, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.fillRoundedRectangle (247, 21, 16, 13, 2);
        juce::Path head;
        head.addRoundedRectangle (172, 178, 26, 10, 2);
        g.setColour (accent);
        g.fillPath (head, juce::AffineTransform::rotation (-.4f, 185, 183));
        return;
    }
    for (const auto x : { 77.f, 223.f })
    {
        disc (x, 87, 68, faint);
        ring (x, 87, 68, ink, 1.6f);
        ring (x, 87, 63, secondary);
        ring (x, 87, x < 150 ? 54.f : 43.f, secondary, 4.f);
        ring (x, 87, 17, accent, 1.5f);
        disc (x, 87, 5, accent);
        for (int i = 0; i < 3; ++i)
        {
            juce::Path cutout;
            cutout.addPieSegment (x - 56, 31, 112, 112, -.65f, .65f, .45f);
            const auto turn = juce::AffineTransform::rotation (static_cast<float> (i) * juce::MathConstants<float>::twoPi / 3
                                                              + (x < 150 ? -.3f : .3f), x, 87);
            g.setColour (secondary);
            g.strokePath (cutout.createPathWithRoundedCorners (7.f), juce::PathStrokeType (1.75f), turn);
        }
    }
    juce::Path tape;
    tape.startNewSubPath (25, 102);
    tape.lineTo (48, 179);
    tape.quadraticTo (50, 185, 58, 186);
    tape.lineTo (114, 198);
    tape.lineTo (186, 198);
    tape.lineTo (242, 186);
    tape.quadraticTo (250, 185, 252, 179);
    tape.lineTo (265, 96);
    g.setColour (accent);
    g.strokePath (tape, juce::PathStrokeType (1.8f));
    for (auto x : { 59.f, 241.f })
    {
        ring (x, 175, 11, ink);
        disc (x, 175, 4, secondary);
    }
    g.setColour (ink);
    g.drawRoundedRectangle (111, 165, 78, 28, 4, 1.5f);
    g.setColour (secondary);
    g.drawHorizontalLine (179, 124, 176);
}
}

class ConsoleMixerComponent::SourcePanel final : public juce::Component
{
public:
    explicit SourcePanel (ConsoleMixerComponent& mixer) : owner (mixer)
    {
        setComponentID ("console.source");
        setTitle ("Playback source");
        int order = 0;
        const auto add = [&] (juce::Component& item, const char* id, const char* description)
        {
            item.setComponentID (id);
            item.setTitle (description);
            item.setExplicitFocusOrder (++order);
            addAndMakeVisible (item);
        };
        add (power, "source.power", "Enable source effects");
        add (vinyl, "source.vinyl", "Select Vinyl");
        add (tape, "source.tape", "Select Tape");
        add (normal, "source.normal", "33 1/3 RPM");
        add (fast, "source.rpm", "45 RPM");
        add (lock, "source.lock", "Lock to the selected RPM");
        add (trim, "source.trim", "Adjust speed");
        add (reset, "source.reset", "Restore normal speed");
        for (auto* item : { &state, &speed, &caption })
        {
            item->setJustificationType (juce::Justification::centred);
            addAndMakeVisible (item);
        }
        reset.setTooltip ("Reset this deck to normal playback speed");
        lock.setTooltip ("Lock to the selected RPM. Unlock to restore the saved trim.");
        power.onClick = [this] { change ([] (auto& fx) { fx.toggle (fx.selected); }); };
        vinyl.onClick = [this] { change ([] (auto& fx) { fx.selected = SourceDeck::vinyl; }); };
        tape.onClick = [this] { change ([] (auto& fx) { fx.selected = SourceDeck::tape; }); };
        normal.onClick = [this] { change ([] (auto& fx) { fx.vinyl.fast = false; }); };
        fast.onClick = [this] { change ([] (auto& fx) { fx.vinyl.fast = true; }); };
        lock.onClick = [this] { change ([] (auto& fx) { fx.vinyl.locked = ! fx.vinyl.locked; }); };
        trim.onChange = [this] (double value)
        {
            change ([value] (auto& fx) { fx.setTrim (fx.selected, static_cast<float> (value)); });
        };
        reset.onClick = [this] { change ([] (auto& fx) { fx.reset (fx.selected); }); };
        refresh();
    }

    void applySkin (JuceSkinAdapter& skin)
    {
        for (auto* b : { &power, &reset })
            skin.applySlotStyle (*b, owner, mixerTarget, "strip.route", "strip.action");
        for (auto* b : { &vinyl, &tape, &normal, &fast, &lock })
            skin.applySlotStyle (*b, owner, mixerTarget, "strip.action");
        skin.applySlotStyle (state, owner, mixerTarget, "strip.gain");
        for (auto* label : { &speed, &caption })
            skin.applySlotStyle (*label, owner, mixerTarget, "strip.peak");
        trim.applySkin (owner, mixerTarget, {}, {}, {});
        const bool dark = owner.controller.isDarkAppearance();
        accent = owner.ink (dark ? "colors.console.ledNominal" : "colors.console.eqLightPeak2",
                            findColour (juce::Slider::rotarySliderFillColourId));
        trim.setAccent (accent);
        repaint();
    }

    void refresh()
    {
        const auto fx = owner.controller.getSourceEffects();
        const bool supported = owner.controller.supportsSourceEffects();
        if (last && *last == fx && isEnabled() == supported) return;
        last = fx;
        setEnabled (supported);
        const bool record = fx.selected == SourceDeck::vinyl;
        const bool locked = record && fx.vinyl.locked;
        const bool active = supported && fx.enabled;
        EqControls::setPower (power, active);
        power.setTitle ((active ? "Bypass " : "Enable ") + juce::String (record ? "Vinyl" : "Tape"));
        power.setTooltip (power.getTitle() + " before channel processing");
        state.setText (! supported ? "Unavailable" : active ? "Active" : "Bypassed", juce::dontSendNotification);
        vinyl.setToggleState (record, juce::dontSendNotification);
        tape.setToggleState (! record, juce::dontSendNotification);
        normal.setToggleState (! fx.vinyl.fast, juce::dontSendNotification);
        fast.setToggleState (fx.vinyl.fast, juce::dontSendNotification);
        lock.setToggleState (locked, juce::dontSendNotification);
        for (auto* item : { &normal, &fast, &lock }) item->setVisible (record);
        trim.setEnabled (! locked);
        const auto percent = locked ? 0.f : fx.trim (fx.selected);
        trim.setValue (percent);
        caption.setText (record ? "Pitch trim" : "Tape speed", juce::dontSendNotification);
        amount = locked ? juce::String ("Locked") : juce::String (percent > 0 ? "+" : "")
                      + juce::String (percent, 2) + "%";
        multiplier = juce::String (supported ? fx.playbackRate() : 1., 3) + juce::String::charToString (0xd7);
        caption.setTitle (caption.getText() + " " + amount);
        speed.setTitle ("Playback speed " + multiplier);
        speed.setText (supported ? "Playback speed" : "Available for decoded playback", juce::dontSendNotification);
        resized();
        repaint();
    }

    void resized() override
    {
        if (getLocalBounds().isEmpty()) return;
        auto area = getLocalBounds();
        const bool small = getHeight() < 320;
        const int margin = juce::jlimit (4, 20, getWidth() / 30);
        auto header = area.removeFromTop (small ? 36 : 56).reduced (margin, 0);
        divider = area.getY();
        header = header.withSizeKeepingCentre (header.getWidth(), 30);
        const int selectorWidth = juce::jmin (84, (header.getWidth() - 30) / 4);
        power.setBounds (header.removeFromLeft (30));
        reset.setBounds (header.removeFromRight (juce::jmin (92, header.getWidth() / 3)));
        state.setVisible (getWidth() >= 400);
        if (state.isVisible()) state.setBounds (header.removeFromLeft (78));
        auto select = header.withSizeKeepingCentre (selectorWidth * 2, 30);
        if (state.isVisible()) select.setCentre (getWidth() / 2, select.getCentreY());
        vinyl.setBounds (select.removeFromLeft (selectorWidth).withTrimmedRight (1));
        tape.setBounds (select);
        const int width = juce::jmin (760, area.getWidth());
        area = area.withSizeKeepingCentre (width, juce::jmin (320, area.getHeight()));
        const bool wide = width >= 520;
        auto illustration = wide ? area.removeFromLeft (width / 2) : juce::Rectangle<int>();
        auto opts = area.removeFromTop (small ? 28 : 34);
        auto options = opts.withSizeKeepingCentre (juce::jmin (258, opts.getWidth() - 6), opts.getHeight());
        normal.setBounds (options.removeFromLeft (options.getWidth() / 3).withTrimmedRight (1));
        fast.setBounds (options.removeFromLeft (options.getWidth() / 2));
        lock.setBounds (options.withTrimmedLeft (6));
        auto readings = area.removeFromBottom (small ? 36 : 62);
        if (! wide) illustration = readings.removeFromLeft (readings.getWidth() / 2);
        const int captionHeight = small ? 14 : 20;
        caption.setBounds (readings.removeFromBottom (captionHeight));
        speed.setBounds (illustration.removeFromBottom (captionHeight));
        amountBounds = readings;
        ratio = illustration.removeFromBottom (readings.getHeight());
        drawing = illustration.reduced (margin, 15).toFloat();
        const int diameter = juce::jlimit (0, 166, area.getHeight() - (small ? 2 : 32));
        trim.setBounds (area.withSizeKeepingCentre (diameter, diameter));
    }

    void paint (juce::Graphics& g) override
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel());
        if (! skin || ! last) return;
        SkinRenderContext ctx;
        ctx.bounds = ctx.contentBounds = getLocalBounds().toFloat();
        skin->drawCustomSlot (g, owner, mixerTarget, "strip.surface", SkinRenderTarget::surface, ctx, "source");
        const auto text = skin->slotTextStyleFor (owner, mixerTarget, "strip.name", ctx);
        const auto ink = text ? text->colour : findColour (juce::Label::textColourId);
        g.setColour (ink.withMultipliedAlpha (.1f));
        g.drawHorizontalLine (divider, 0, static_cast<float> (getWidth()));
        if (drawing.getWidth() > 0 && drawing.getHeight() > 0)
            drawSourceDeck (g, drawing, last->selected == SourceDeck::vinyl, ink.withMultipliedAlpha (.82f),
                            last->enabled && isEnabled() ? accent : ink.withMultipliedAlpha (.5f));
        const auto type = text ? text->font : state.getFont();
        if (trim.getHeight() >= 132)
        {
            const auto centre = trim.getBounds().toFloat().getCentre();
            const auto radius = static_cast<float> (trim.getHeight()) * .4f;
            g.setFont (type.withHeight (type.getHeight() * .82f));
            for (int step = -8; step <= 8; ++step)
            {
                const float angle = juce::MathConstants<float>::pi * .75f * static_cast<float> (step) / 8.f;
                const bool major = step % 4 == 0;
                g.setColour (ink.withMultipliedAlpha (major ? .58f : .25f));
                g.drawLine ({ centre.getPointOnCircumference (radius, angle),
                              centre.getPointOnCircumference (radius + (major ? 6 : 3), angle) }, 1.f);
                if (! major) continue;
                const auto point = centre.getPointOnCircumference (radius + 17, angle);
                const auto label = juce::String (step > 0 ? "+" : "") + juce::String (step);
                g.drawText (label, juce::Rectangle<float> (22, 14).withCentre (point), juce::Justification::centred);
            }
        }
        g.setFont (type.withHeight (juce::jmin (type.getHeight() * 2.f, static_cast<float> (ratio.getHeight()) * .78f)));
        g.setColour (ink);
        g.drawText (multiplier, ratio, juce::Justification::centred);
        g.setColour (ink.withMultipliedAlpha (trim.isEnabled() ? 1.f : .6f));
        g.drawText (amount, amountBounds, juce::Justification::centred);
    }

private:
    void change (auto edit)
    {
        auto fx = owner.controller.getSourceEffects();
        edit (fx);
        if (owner.onSourceEffectsChange) owner.onSourceEffectsChange (fx);
    }
    ConsoleMixerComponent& owner;
    juce::TextButton power, vinyl { "Vinyl" }, tape { "Tape" }, normal { juce::String::fromUTF8 ("33⅓ RPM") },
                     fast { "45 RPM" }, lock { "Lock RPM" }, reset { "Reset speed" };
    juce::Label state, speed, caption;
    juce::String multiplier, amount;
    ConsoleKnob trim { "Speed trim", -8, 8, 0, ConsoleKnob::Scale::bipolar, "%", 2, false };
    juce::Rectangle<int> amountBounds, ratio;
    juce::Rectangle<float> drawing;
    juce::Colour accent;
    int divider = 0;
    std::optional<SourceEffects> last;
};

void ConsoleMixerComponent::refreshSourceEffects()
{
    sourcePanel->refresh();
}

ConsoleMixerComponent::ConsoleMixerComponent (PlayerController& player)
    : controller (player), inputs (std::make_unique<InputBank> (*this)),
      sourcePanel (std::make_unique<SourcePanel> (*this))
{
    setTitle ("Mixing console");
    const auto addViewButton = [this] (juce::TextButton& button, const char* id, int order, const char* title)
    {
        addAndMakeVisible (button);
        button.setComponentID (id);
        button.setExplicitFocusOrder (order);
        button.setTitle (title);
        button.setTooltip (title);
        button.setRadioGroupId (1);
        button.setClickingTogglesState (true);
    };
    addViewButton (sourceView, "console.sourceView", 1, "Adjust playback speed before channel processing");
    addViewButton (inputView, "console.input", 2, "Show read-only source peaks before output mixing");
    addViewButton (spatialView, "console.spatial", 3, "Position sources and speakers, and configure headphone rendering");
    addViewButton (outputView, "console.output", 4, "Edit output channels and buses");
    sourceView.onClick = [this] { showBank (Bank::source); };
    inputView.onClick = [this] { showBank (Bank::input); };
    outputView.onClick = [this] { showBank (Bank::output); };
    spatialView.setVisible (false);
    outputView.setToggleState (true, juce::dontSendNotification);
    outputCaption.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (outputCaption);
    bank.addChildComponent (*inputs);
    addChildComponent (*sourcePanel);
    sourcePanel->setExplicitFocusOrder (5);
    viewport.setExplicitFocusOrder (5);
    viewport.setViewedComponent (&bank, false);
    viewport.setScrollBarsShown (false, true);
    viewport.setScrollBarThickness (8);
    viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    addAndMakeVisible (viewport);
    master = std::make_unique<ConsoleStripComponent> (*this, "master");
    master->setExplicitFocusOrder (6);
    addAndMakeVisible (*master);
    master->addAndMakeVisible (masterVu);
    masterVu.setInterceptsMouseClicks (false, true);
    const auto addView = [this] (juce::TextButton& button, bool groups, const juce::String& title)
    {
        master->addChildComponent (button);
        button.setComponentID (groups ? "master.groups" : "master.map");
        button.setTitle (title);
        button.setTooltip (title + (groups ? ". Ear-level speakers first, then heights and LFE."
                                         : ". Front at the far edge, height speakers above the floor."));
        button.setRadioGroupId (1);
        button.setClickingTogglesState (true);
        button.onClick = [this, groups] { grouped = groups; refreshMasterView(); };
    };
    addView (speakerMap, false, "Spatial speaker map");
    addView (speakerGroups, true, "Grouped speaker levels");
}

ConsoleMixerComponent::~ConsoleMixerComponent ()
{
    viewport.setViewedComponent (nullptr, false);
}

juce::Colour ConsoleMixerComponent::ink (const char* key, juce::Colour fallback) const
{
    if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel ()))
        return skin->colourTokenFor (*this, SkinRenderTarget::channelMixer, key, fallback);
    return fallback;
}

void ConsoleMixerComponent::changed (juce::Result result)
{
    if (result.failed ())
    {
        if (onError)
            onError (result.getErrorMessage ());
    }
    else if (onChanged)
        onChanged ();
}

void ConsoleMixerComponent::refresh (OutputLayout next, double sampleRate)
{
    layout = next;
    rate = sampleRate > 0 ? sampleRate : 48000;
    outputCaption.setText (juce::String::fromUTF8 ("Final output · ") + outputLayoutDisplayName (layout),
                           juce::dontSendNotification);
    if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
    {
        for (auto* tab : { &sourceView, &inputView, &spatialView, &outputView })
            skin->applySlotStyle (*tab, *this, mixerTarget, "view.tab", "strip.action");
        skin->applySlotStyle (outputCaption, *this, mixerTarget, "strip.peak");
        inputs->applySkin (*skin);
        sourcePanel->applySkin (*skin);
    }
    refreshSourceEffects();
    std::vector<ConsoleChannelId> ids;
    const auto& state = controller.getConsoleState ();
    for (auto speaker : toAudioChannelSet (layout).getChannelTypes ())
        ids.push_back (consoleSpeakerId (speaker));
    for (const auto& ch : state.channels)
        if (ch.kind == ConsoleChannelKind::virtualBus)
            ids.push_back (ch.id);
    const bool orderChanged = strips.size () != ids.size () ||
                              !std::equal (ids.begin (), ids.end (), strips.begin (),
                                           [] (const auto& id, const auto& strip) { return strip->id == id; });
    if (orderChanged)
    {
        std::vector<std::unique_ptr<ConsoleStripComponent>> ordered;
        for (const auto& id : ids)
        {
            const auto it =
                std::find_if (strips.begin (), strips.end (), [&] (const auto& s) { return s && s->id == id; });
            auto strip = it != strips.end () ? std::move (*it) : std::make_unique<ConsoleStripComponent> (*this, id);
            bank.addChildComponent (*strip);
            strip->setVisible (! inputs->isVisible());
            ordered.push_back (std::move (strip));
        }
        strips = std::move (ordered);
        viewport.watchNestedViewports();
        int position = 1;
        for (auto& strip : strips)
            strip->setExplicitFocusOrder (position++);
        resized ();
    }
    for (auto& strip : strips)
        strip->refresh ();
    if (viewport.isVisible() && inputs->isVisible()) refreshInputs();
    refreshMasterView();
    master->refresh ();
    if (lastSelection != state.selectedChannelId)
    {
        lastSelection = state.selectedChannelId;
        revealSelection();
    }
}

void ConsoleMixerComponent::refreshMasterView()
{
    constexpr auto target = SkinRenderTarget::channelMixer;
    auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    const bool surround = getChannelCount (layout) > 2 && skin && skin->hasSlotStyle (*this, target, "master.surround");
    speakerMap.setVisible (surround);
    speakerGroups.setVisible (surround);
    speakerMap.setToggleState (! grouped, juce::dontSendNotification);
    speakerGroups.setToggleState (grouped, juce::dontSendNotification);
    using View = OutputStageComponent::SpeakerView;
    masterVu.setSpeakerView (surround ? (grouped ? View::grouped : View::spatial) : View::standard);
    if (skin)
    {
        skin->applySlotStyle (masterVu, *this, target, surround ? "master.surround" : "master.vu");
        if (surround)
        {
            skin->applySlotStyle (speakerMap, *this, target, "master.map", "strip.action");
            skin->applySlotStyle (speakerGroups, *this, target, "master.groups", "strip.action");
        }
    }
}

void ConsoleMixerComponent::revealSelection()
{
    if (! viewport.isVisible() || inputs->isVisible()) return;
    for (const auto& strip : strips)
        if (strip->id == controller.getConsoleState().selectedChannelId)
        {
            SkinScrollViewport::revealInViewports (*strip);
            break;
        }
}

void ConsoleMixerComponent::attachRoom (SpeakerRoomComponent& editor)
{
    room = &editor;
    addChildComponent (editor);
    editor.setExplicitFocusOrder (5);
    editor.onDismiss = [this] { updateView(); };
    spatialView.setVisible (true);
    spatialView.onClick = [this]
    {
        if (room->isVisible()) return;
        room->open (*this, spatialView);
        updateView();
        if (room->isShowing() && room->getPeer()) room->grabKeyboardFocus();
    };
}

bool ConsoleMixerComponent::showingSource() const noexcept
{
    return bankView == Bank::source && ! (room && room->isVisible());
}

void ConsoleMixerComponent::updateView()
{
    const bool spatial = room && room->isVisible();
    sourceView.setToggleState (showingSource(), juce::dontSendNotification);
    inputView.setToggleState (! spatial && bankView == Bank::input, juce::dontSendNotification);
    spatialView.setToggleState (spatial, juce::dontSendNotification);
    outputView.setToggleState (! spatial && bankView == Bank::output, juce::dontSendNotification);
    sourcePanel->setVisible (showingSource());
    viewport.setVisible (! spatial && ! showingSource());
    master->setVisible (! spatial);
    if (onViewChanged) onViewChanged();
    resized();
    refreshMeters();
}

void ConsoleMixerComponent::showBank (Bank next)
{
    const bool changed = bankView != next;
    bankView = next;
    if (next != Bank::source && inputs->isVisible() != (next == Bank::input))
    {
        inputs->setVisible (next == Bank::input);
        for (auto& strip : strips)
            strip->setVisible (next == Bank::output);
        viewport.setViewPosition (0, 0);
    }
    if (room && room->isVisible())
        room->dismiss();
    else if (changed)
        updateView();
}

void ConsoleMixerComponent::refreshInputs()
{
    const auto readings = controller.getSourceMonitor();
    inputs->update (readings, readings.available && controller.spatialMonitor().input == Spatial::Input::objects);
}

void ConsoleMixerComponent::refreshMeters ()
{
    if (! master->isVisible()) return;
    master->refreshMeter ();
    if (! viewport.isVisible()) return;
    if (inputs->isVisible())
        refreshInputs();
    else
        for (auto& strip : strips)
            strip->refreshMeter ();
}

void ConsoleMixerComponent::resized ()
{
    const auto count = static_cast<int> (strips.size());
    const bool compact = getTopLevelComponent()->getWidth() <= 1050;
    constexpr int gap = 1;
    constexpr int minStrip = 65, masterGap = 8;
    const auto gaps = juce::jmax (0, count - 1) * gap;
    const int required = count * minStrip + gaps;
    // Keep the Master pinned. Reserve room for the full bank before showing a scrollbar.
    const int masterWidth = juce::jmin (getWidth() * 2 / 5,
        juce::jlimit (168, compact ? 184 : 210, getWidth() - required - masterGap));
    auto area = getLocalBounds();
    auto header = area.removeFromTop (ConsoleLayout::toolbarHeight).reduced (0, 2);
    auto tabs = header.removeFromLeft (ConsoleLayout::tabWidth);
    const bool spatial = room && room->isVisible();
    outputCaption.setVisible (! spatial && header.getWidth() >= 140);
    outputCaption.setBounds (header.removeFromRight (masterWidth));
    const int tabCount = spatialView.isVisible() ? 4 : 3;
    const int buttonWidth = tabs.getWidth() / tabCount;
    for (auto* tab : { &sourceView, &inputView, &spatialView, &outputView })
        if (tab->isVisible())
            tab->setBounds (tabs.removeFromLeft (buttonWidth));
    if (spatial)
    {
        room->setBounds (getLocalBounds());
        return;
    }
    if (showingSource() && area.getWidth() - masterWidth - masterGap < 300)
    {
        master->setVisible (false);
        outputCaption.setVisible (false);
        sourcePanel->setBounds (area);
        return;
    }
    master->setVisible (true);
    auto masterArea = area.removeFromRight (masterWidth);
    area.removeFromRight (masterGap);
    if (showingSource())
    {
        master->setBounds (masterArea);
        sourcePanel->setBounds (area);
        return;
    }
    const int available = area.getWidth();
    const int width = juce::jmax (available, inputs->isVisible() ? inputs->requiredWidth (area.getHeight()) : required);
    const int height = juce::jmax (0, area.getHeight() - (width > area.getWidth() ? viewport.getScrollBarThickness() : 0));
    master->setBounds (masterArea.withTrimmedBottom (required > available ? viewport.getScrollBarThickness() : 0));
    viewport.setBounds (area);
    bank.setSize (width, height);
    viewport.setWantsKeyboardFocus (inputs->isVisible() && width > available);
    if (inputs->isVisible())
    {
        inputs->setBounds (bank.getLocalBounds());
        return;
    }
    for (int index = 0; index < count; ++index)
    {
        const auto start = index * (width - gaps) / count;
        const auto end = (index + 1) * (width - gaps) / count;
        strips[static_cast<size_t> (index)]->setBounds (start + index * gap, 0, end - start, height);
    }
    revealSelection();
}

void ConsoleMixerComponent::paint (juce::Graphics& g)
{
    if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel ()))
    {
        SkinRenderContext ctx;
        ctx.bounds = ctx.contentBounds = getLocalBounds ().toFloat ();
        skin->drawCustomComponent (g, *this, SkinRenderTarget::channelMixer, ctx);
    }
}

void ConsoleMixerComponent::showAddMenu (juce::Component& anchor)
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel ());
    int n = 1;
    for (const auto* label : {"Group", "Aux"})
    {
        juce::PopupMenu formats;
        for (const auto* format : {"Mono", "Stereo", "Output layout"})
            formats.addItem (n++, format);
        menu.addSubMenu (label, formats);
    }
    menu.showMenuAsync (juce::PopupMenu::Options ().withTargetComponent (&anchor),
                        [safe = juce::Component::SafePointer<ConsoleMixerComponent> (this)] (int choice)
                        {
                            if (!safe || choice < 1 || choice > 6)
                                return;
                            const auto format =
                                std::array{ConsoleBusFormat::mono, ConsoleBusFormat::stereo,
                                           ConsoleBusFormat::outputLayout}[static_cast<size_t> ((choice - 1) % 3)];
                            const auto id = safe->controller.createVirtualChannel (
                                choice > 3 ? ConsoleBusRole::aux : ConsoleBusRole::group, format);
                            if (id.isEmpty ())
                                safe->changed (juce::Result::fail (safe->controller.getLastStatusMessage ()));
                            else
                            {
                                safe->showBank (Bank::output);
                                if (safe->onSelect)
                                    safe->onSelect (id, false);
                                if (safe->onChanged)
                                    safe->onChanged ();
                            }
                        });
}

void ConsoleMixerComponent::setDetailedRacks (bool detailed)
{
    if (detailedRacks == detailed) return;
    detailedRacks = detailed;
    for (auto& strip : strips)
        strip->refresh();
    master->refresh();
}

void ConsoleMixerComponent::showRacksMenu (juce::Component& anchor)
{
    showBank (Bank::output);
    const auto& s = controller.getConsoleState ();
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel ());
    menu.addItem (6, "Show all controls", true, detailedRacks);
    menu.addSeparator();
    const std::array<bool, 5> shown{s.showPreRack, s.showEqMiniRack, s.showInsertsRack, s.showSendsRack,
                                    s.showRoutingRack};
    int index = 0;
    for (const auto* label : {"Preamp", "EQ thumbnail", "Inserts", "Sends", "Output routing"})
    {
        menu.addItem (index + 1, label, true, shown[static_cast<size_t> (index)]);
        ++index;
    }
    menu.showMenuAsync (
        juce::PopupMenu::Options ().withTargetComponent (&anchor),
        [safe = juce::Component::SafePointer<ConsoleMixerComponent> (this)] (int item)
        {
            if (! safe || item == 0) return;
            if (item == 6)
            {
                safe->setDetailedRacks (! safe->detailedRacks);
                return;
            }
            const auto& current = safe->controller.getConsoleState ();
            std::array<bool, 5> visible{current.showPreRack, current.showEqMiniRack, current.showInsertsRack,
                                        current.showSendsRack, current.showRoutingRack};
            visible[static_cast<size_t> (item - 1)] = !visible[static_cast<size_t> (item - 1)];
            safe->controller.setConsoleRackVisibility (visible[0], visible[1], visible[2], visible[3], visible[4]);
            if (safe->onChanged)
                safe->onChanged ();
        });
}
