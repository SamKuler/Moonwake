#include "ConsoleMixerComponent.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"
#include "ConsoleChannelName.h"
#include "ConsoleActions.h"
#include "ui/SkinMenu.h"
#include "ConsoleLayout.h"
#include "ConsolePalette.h"
#include "ConsoleKnob.h"
#include "EqControls.h"
#include "ConsoleStripComponent.h"
#include "SpeakerRoomComponent.h"
#include "JuceSkinAdapter.h"
#include "NowPlayingFormatDisplay.h"
#include "ResetMenu.h"
#include "SignalPath.h"
#include "audio/AudioPresentation.h"
#include "skin/PlayerComponentCatalog.h"
#include "audio/SpatialHeadphones.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <ranges>
#include <span>

namespace
{
constexpr auto mixerTarget = SkinRenderTarget::channelMixer;

bool drawMixerPart (juce::Graphics& graphics, ConsoleMixerComponent& owner, juce::StringRef slot,
                    SkinRenderTarget target, juce::Rectangle<float> bounds, juce::String text = {},
                    SkinControlState state = {}, double value = 0.0, juce::String instance = {})
{
    auto* skin = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel());
    if (skin == nullptr || ! skin->hasSlotStyle (owner, mixerTarget, slot)) return false;
    if (bounds.isEmpty()) return true;
    SkinRenderContext context;
    context.bounds = context.contentBounds = bounds;
    context.primaryText = std::move (text);
    context.state = state;
    context.normalisedValue = value;
    return skin->drawCustomSlot (graphics, owner, mixerTarget, slot, target, std::move (context), instance);
}

juce::String audioTrackName (const ObjectAudio::AudioTrack& track, int number)
{
    juce::StringArray parts { I18n::tr ("studio.trackNumber") + juce::String (number), track.title, track.language, track.codec };
    if (track.channels > 0) parts.add (juce::String (track.channels) + I18n::tr ("studio.channelAbbr"));
    parts.removeEmptyStrings();
    return parts.joinIntoString (juce::String::fromUTF8 (" · "));
}
}

class ConsoleMixerComponent::InputBank final : public juce::Component
{
    enum class View { channels, bed, objects };
    enum class Role { front, surround, height, bass };
    using Set = juce::AudioChannelSet;

public:
    static constexpr int tabsWidth = ConsoleLayout::tabWidth;

    explicit InputBank (ConsoleMixerComponent& mixer) : owner (mixer)
    {
        setComponentID ("console.inputs");
        I18n::bind (*this, [this]
        {
            tabCounts.fill (-1);
            refreshLanguage = true;
            setTitle (I18n::tr ("studio.readOnlyInputLevels"));
            caption.setText (I18n::tr ("studio.waitingForInput"), juce::dontSendNotification);
        });
        int order = 0;
        const auto tab = [&] (juce::TextButton& button, View view, const char* id, const char* titleId)
        {
            button.setComponentID (id);
            I18n::bind (button, [&button, titleId]
            {
                button.setTitle (I18n::tr (titleId));
                button.setTooltip (button.getTitle());
            });
            button.setExplicitFocusOrder (++order);
            button.setRadioGroupId (1);
            button.onClick = [this, view]
            {
                selected = view;
                owner.viewport.setViewPosition (0, 0);
                owner.refreshInputs();
            };
            addChildComponent (button);
        };
        tab (channelTab, View::channels, "input.channels", "studio.sourceChannelsBeforeOutputMixing");
        tab (bedTab, View::bed, "input.bed", "studio.fixedSpeakerSignalsBeforeObjectRendering");
        tab (objectTab, View::objects, "input.objects", "studio.sourceLevelsAndPositionsBeforeObjectRendering");
        caption.setComponentID ("input.caption");
        caption.setJustificationType (juce::Justification::centred);
        addAndMakeVisible (caption);
    }

    void applySkin (JuceSkinAdapter& skin)
    {
        for (auto* tab : { &channelTab, &bedTab, &objectTab })
            skin.applySlotStyle (*tab, owner, mixerTarget, "strip.action");
        style = SpatialRoom::mixerStyle (skin, owner, channelTab);
        skin.applySlotStyle (caption, owner, mixerTarget, "strip.peak");
        for (const auto& ch : channels)
        {
            skin.applySlotStyle (ch->name, owner, mixerTarget, "strip.name");
            skin.applySlotStyle (ch->peak, owner, mixerTarget, "strip.gain");
            if (ch->object)
                for (auto& axis : ch->object->axes)
                    skin.applySlotStyle (axis, owner, mixerTarget, "strip.gain");
        }
    }

    void update (const SourceMonitorReadings& next, bool objectPlayback)
    {
        const auto scene = objectPlayback ? owner.objectScene() : ObjectAudio::Scene {};
        std::span<const ObjectAudio::BedSignal> bed;
        std::span<const ObjectAudio::ObjectSignal> objects;
        if (scene.bed) bed = *scene.bed;
        if (scene.signals) objects = *scene.signals;
        if (! objectPlayback) selected = View::channels;
        const bool tabsChanged = objectPlayback != channelTab.isVisible();
        const std::array counts {
            ! next.available ? 0 : next.discreteChannels > 0 ? next.discreteChannels : getChannelCount (next.layout),
            static_cast<int> (bed.size()), static_cast<int> (objects.size())
        };
        if (tabsChanged || counts != tabCounts)
        {
            tabCounts = counts;
            const auto tab = [objectPlayback] (juce::TextButton& button, const juce::String& name, int count)
            {
                button.setButtonText (name + juce::String (count));
                button.setEnabled (count > 0);
                button.setVisible (objectPlayback);
            };
            tab (channelTab, I18n::tr ("studio.channelCount"), counts[0]);
            tab (bedTab, I18n::tr ("studio.bedCount"), counts[1]);
            tab (objectTab, I18n::tr ("studio.objectCount"), counts[2]);
        }
        channelTab.setToggleState (selected == View::channels, juce::dontSendNotification);
        bedTab.setToggleState (selected == View::bed, juce::dontSendNotification);
        objectTab.setToggleState (selected == View::objects, juce::dontSendNotification);

        const auto sameRails = [&]
        {
            if (displayed != selected || tabsChanged) return false;
            if (selected == View::bed)
                return std::ranges::equal (bed, channels, [] (const auto& s, const auto& c) { return s.speaker == c->speaker; });
            if (selected == View::objects)
                return std::ranges::equal (objects, channels, [] (const auto& s, const auto& c)
                    { return s.ordinal == c->object->ordinal && s.id == c->object->id; });
            return next.available == readings.available && next.layout == readings.layout
                && next.discreteChannels == readings.discreteChannels;
        };
        if (std::exchange (refreshLanguage, false) || ! sameRails())
        {
            displayed = selected;
            speakers.clearQuick();
            channels.clear();
            juce::String description;
            if (selected == View::objects)
            {
                for (const auto& signal : objects) addObject (signal);
                description = objects.empty() ? I18n::tr ("studio.objectLevelsUnavailable") : I18n::tr ("studio.sourcePositions");
            }
            else if (selected == View::bed)
            {
                for (const auto& signal : bed) addSpeaker (signal.speaker, false);
                description = bed.empty() ? I18n::tr ("studio.bedLevelsUnavailable") : I18n::tr ("studio.fixedSpeakers");
            }
            else if (next.available)
            {
                const auto set = next.discreteChannels > 0 ? Set::discreteChannels (next.discreteChannels)
                                                           : toAudioChannelSet (next.layout);
                for (const auto type : set.getChannelTypes()) addSpeaker (type, next.discreteChannels > 0);
                description = next.discreteChannels > 0 ? juce::String (next.discreteChannels) + I18n::tr ("studio.channelAbbr")
                    : next.layout == OutputLayout::mono ? I18n::tr ("studio.mono") : localisedOutputLayoutName (next.layout);
                if (objectPlayback) description += I18n::tr ("studio.base");
                else if (next.discreteChannels == 0)
                    description += juce::String::fromUTF8 (" · ") + juce::String (counts[0]) + I18n::tr ("studio.channelAbbr");
            }
            else description = owner.controller.isLiveInputSelected() ? I18n::tr ("studio.waitingForInput") : I18n::tr ("studio.inputLevelsHint");
            // Keep the channels in buffer order. Only their screen positions follow speaker roles.
            std::ranges::stable_sort (speakers, {}, &Channel::role);
            if (! channels.empty())
                description += (selected == View::objects ? I18n::tr ("studio.readOnly") : I18n::tr ("studio.dbfsReadOnly"));
            caption.setText (description, juce::dontSendNotification);
            if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel())) applySkin (*skin);
            owner.resized();
            resized();
            repaint();
        }
        readings = next;
        const bool silent = selected != View::channels && ! owner.controller.isPlaying();
        for (size_t i = 0; i < channels.size(); ++i)
        {
            auto& ch = *channels[i];
            if (ch.object) ch.object->updatePosition (scene.points);
            const float peak = silent ? 0.0f : selected == View::channels ? readings.peaks[i]
                             : selected == View::bed ? bed[i].peak : objects[i].peak;
            const auto db = juce::Decibels::gainToDecibels (peak, -60.0f);
            if (juce::exactlyEqual (ch.db, db)) continue;
            ch.db = db;
            ch.peak.setText (db <= -60.0f ? juce::String::fromUTF8 ("−∞") : I18n::decimal (db, 1),
                             juce::dontSendNotification);
            repaint (ch.meter);
        }
    }

    int requiredWidth (int width, int height) const
    {
        const int bodyHeight = height - headerHeight - (stackCaption (width) ? captionHeight : 0);
        if (selected == View::objects)
            return objectColumns (bodyHeight) * minListWidth;
        const int split = speakerSplit (width, bodyHeight);
        return juce::jmax (split, speakers.size() - split) * minRail;
    }

    void resized() override
    {
        auto body = getLocalBounds();
        auto header = body.removeFromTop (headerHeight).reduced (0, 3);
        if (channelTab.isVisible())
        {
            auto tabs = header.removeFromLeft (tabsWidth);
            channelTab.setBounds (tabs.removeFromLeft (tabs.getWidth() * 3 / 8));
            bedTab.setBounds (tabs.removeFromLeft (tabs.getWidth() * 2 / 5));
            objectTab.setBounds (tabs);
            if (stackCaption (getWidth())) header = body.removeFromTop (captionHeight);
        }
        caption.setBounds (channels.empty() ? body : header);
        if (channels.empty() || body.isEmpty()) return;
        if (selected == View::objects) layoutObjects (body);
        else layoutSpeakers (body);
    }

    void paint (juce::Graphics& g) override
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
        if (! skin) return;
        if (channels.empty())
        {
            SkinRenderContext context;
            context.bounds = context.contentBounds = getLocalBounds().toFloat();
            skin->drawCustomSlot (g, owner, mixerTarget, "strip.surface", SkinRenderTarget::surface, context, "input");
            return;
        }
        const auto captionFont = skin->fontForTokens (owner, mixerTarget, "fonts.workspaceControl", "metrics.textCaption", style.peak);
        for (const auto& ch : channels)
        {
            if (g.clipRegionIntersects (ch->heading)) drawHeading (g, *ch);
            if (! g.clipRegionIntersects (ch->rail)) continue;
            SkinRenderContext ctx;
            ctx.bounds = ctx.contentBounds = ch->rail.toFloat();
            skin->drawCustomSlot (g, owner, mixerTarget, "strip.surface", SkinRenderTarget::surface, ctx, ch->key);
            ctx.normalisedValue = ConsoleStripComponent::meterRange().convertTo0to1 (ch->db);
            if (ch->object)
            {
                const auto colour = SpatialRoom::objectColour (style, ch->object->id);
                if (! drawMixerPart (g, owner, "input.object", SkinRenderTarget::surface,
                                     ch->object->dot.toFloat(), {}, {}, 0, ch->key))
                {
                    g.setColour (colour);
                    g.fillEllipse (ch->object->dot.toFloat());
                }
                if (drawMixerPart (g, owner, "input.meter", SkinRenderTarget::progressBar,
                                   ch->meter.toFloat(), {}, {}, ctx.normalisedValue, ch->key)) continue;
                g.setColour (style.ink.withMultipliedAlpha (.12f));
                g.fillRect (ch->meter);
                g.setColour (ch->db > 0 ? style.clip : colour);
                g.fillRect (ch->meter.withWidth (juce::roundToInt (ch->meter.getWidth() * ctx.normalisedValue)));
                continue;
            }
            if (ch->meter.isEmpty()) continue;
            ConsoleStripComponent::drawMeterScale (g, ch->meter, ch->ticks, captionFont, owner.ink ("colors.console.meterScale", style.ink),
                                                   ch->rail.getWidth() < 90);
            juce::Graphics::ScopedSaveState local (g);
            g.reduceClipRegion (ch->meter);
            g.setOrigin (ch->meter.getPosition());
            ctx.bounds = ctx.contentBounds = ch->meter.withZeroOrigin().toFloat();
            skin->drawCustomSlot (g, owner, mixerTarget, "strip.meter", SkinRenderTarget::progressBar, ctx, ch->key);
        }
    }

private:
    using Rect = juce::Rectangle<int>;

    struct Object
    {
        uint64_t id;
        uint32_t ordinal;
        Rect dot;
        std::array<juce::Label, 3> axes;
        std::array<std::optional<int>, 3> values;

        void updatePosition (std::span<const ObjectAudio::Point> points)
        {
            const auto point = std::ranges::find (points, id, &ObjectAudio::Point::id);
            std::array<std::optional<int>, 3> next;
            if (point != points.end())
                next = { juce::roundToInt (point->x * 1000), juce::roundToInt (point->y * 1000),
                         juce::roundToInt (point->z * 1000) };
            for (size_t i = 0; i < axes.size(); ++i)
            {
                if (values[i] == next[i]) continue;
                values[i] = next[i];
                axes[i].setText (next[i] ? juce::String (*next[i] * .001, 3) : juce::String::fromUTF8 ("—"),
                                 juce::dontSendNotification);
            }
        }
    };

    struct Channel
    {
        juce::String key;
        juce::Label name, peak;
        Rect rail, meter, ticks, heading;
        Set::ChannelType speaker = Set::unknown;
        Role role = Role::front;
        std::unique_ptr<Object> object;
        float db = -61.0f;
    };

    bool stackCaption (int width) const { return channelTab.isVisible() && width < tabsWidth + captionWidth; }

    int speakerSplit (int width, int bodyHeight) const
    {
        const int count = speakers.size();
        if (width >= count * minRail || bodyHeight < 2 * minRowHeight) return count;
        int split = count;
        for (int i = 1; i < count; ++i)
            if (speakers[i - 1]->role != speakers[i]->role && std::abs (2 * i - count) < std::abs (2 * split - count))
                split = i;
        return split == count ? (count + 1) / 2 : split;
    }

    void layoutSpeakers (Rect body)
    {
        const int count = speakers.size();
        const int split = speakerSplit (body.getWidth(), body.getHeight());
        const int rows = split < count ? 2 : 1;
        const int width = body.getWidth() / juce::jmax (split, count - split);
        const bool showRoles = speakers.getFirst()->role != speakers.getLast()->role;
        const int gap = ConsoleLayout::StripMetrics (owner).pixels ("stripGap", 3, 0, 12);
        const int rowHeight = body.getHeight() / rows;
        body = body.withSizeKeepingCentre (body.getWidth(), rows * rowHeight);
        for (int row = 0; row < rows; ++row)
        {
            const int start = row == 0 ? 0 : split, end = row == 0 ? split : count;
            auto area = body.removeFromTop (rowHeight).withSizeKeepingCentre ((end - start) * width, rowHeight);
            auto heading = area.removeFromTop (showRoles ? captionHeight : 0);
            for (int i = start; i < end;)
            {
                const int first = i;
                const auto role = speakers[first]->role;
                while (i < end && speakers[i]->role == role) ++i;
                const int groupWidth = (i - first) * width;
                auto group = area.removeFromLeft (groupWidth);
                for (int j = first; j < i; ++j)
                {
                    auto& ch = *speakers[j];
                    ch.heading = j == first ? heading.removeFromLeft (groupWidth) : Rect {};
                    ch.rail = group.removeFromLeft (group.getWidth() / (i - j));
                    if (j + 1 < end) ch.rail.removeFromRight (gap);
                    if (row + 1 < rows) ch.rail.removeFromBottom (gap);
                    auto rail = ch.rail;
                    ch.name.setBounds (rail.removeFromTop (ConsoleLayout::compactHeader));
                    ch.peak.setBounds (rail.removeFromBottom (captionHeight));
                    const int meter = juce::jlimit (10, 18, rail.getWidth() / 5);
                    const auto content = rail.withSizeKeepingCentre (juce::jmin (meter + 42, rail.getWidth() - 4),
                                                                    juce::jmax (0, rail.getHeight() - 14));
                    ch.meter = content.withWidth (meter);
                    ch.ticks = content.withLeft (ch.meter.getRight());
                }
            }
        }
    }

    int objectColumns (int bodyHeight) const
    {
        const int rows = juce::jmax (1, (bodyHeight - captionHeight - owner.viewport.getScrollBarThickness()) / minObjectHeight);
        return (static_cast<int> (channels.size()) + rows - 1) / rows;
    }

    void layoutObjects (Rect body)
    {
        const int count = static_cast<int> (channels.size());
        const int columns = objectColumns (body.getHeight());
        const int rows = (count + columns - 1) / columns;
        const int width = juce::jmin (body.getWidth() / columns, maxListWidth);
        body = body.withSizeKeepingCentre (width * columns, body.getHeight());
        const int rowHeight = juce::jmin (48, (body.getHeight() - captionHeight) / rows);
        const int axisWidth = juce::jlimit (48, 80, width / 8);
        for (int i = 0; i < count; ++i)
        {
            auto& ch = *channels[static_cast<size_t> (i)];
            auto area = body.withX (body.getX() + (i / rows) * width).withWidth (width).reduced (ConsoleLayout::rackPadding, 0);
            const auto heading = area.removeFromTop (captionHeight);
            ch.heading = i % rows == 0 ? heading : Rect {};
            area.removeFromTop ((i % rows) * rowHeight);
            ch.rail = area.removeFromTop (rowHeight).withTrimmedBottom (1);
            auto line = ch.rail.reduced (2 * ConsoleLayout::rackPadding, 0);
            ch.object->dot = line.removeFromLeft (16).withSizeKeepingCentre (8, 8);
            ch.name.setBounds (line.removeFromLeft (40));
            for (auto& axis : std::views::reverse (ch.object->axes))
                axis.setBounds (line.removeFromRight (axisWidth));
            ch.peak.setBounds (line.removeFromRight (60));
            ch.meter = line.withSizeKeepingCentre (line.getWidth() - 8, 7);
        }
    }

    void drawHeading (juce::Graphics& g, const Channel& ch) const
    {
        g.setFont (style.peak);
        g.setColour (style.muted);
        if (ch.object)
        {
            const auto label = [&] (const juce::String& name, Rect column)
            {
                const auto bounds = column.withY (ch.heading.getY()).withHeight (ch.heading.getHeight());
                if (! drawMixerPart (g, owner, "input.heading", SkinRenderTarget::label,
                                     bounds.toFloat(), name, {}, 0, ch.key + name))
                    g.drawText (name, bounds, juce::Justification::centred);
            };
            label (I18n::tr ("studio.object"), ch.name.getBounds().withLeft (ch.object->dot.getX()));
            label (I18n::tr ("studio.peak"), ch.meter);
            label ("dBFS", ch.peak.getBounds());
            for (size_t i = 0; i < axisNames.size(); ++i)
                label (axisNames[i], ch.object->axes[i].getBounds());
            return;
        }
        const juce::String titles[] { I18n::tr ("studio.front"), I18n::tr ("studio.surround"), I18n::tr ("studio.height"), "LFE" };
        const auto& name = titles[static_cast<size_t> (ch.role)];
        if (! drawMixerPart (g, owner, "input.heading", SkinRenderTarget::label,
                             ch.heading.toFloat(), name, {}, 0, ch.key))
            g.drawFittedText (name, ch.heading, juce::Justification::centred, 1);
    }

    Channel& addRail (const juce::String& key, const juce::String& name, const juce::String& full)
    {
        auto& ch = *channels.emplace_back (std::make_unique<Channel>());
        ch.key = key;
        ch.name.setText (name, juce::dontSendNotification);
        ch.name.setTitle (full);
        ch.name.setTooltip (full);
        ch.peak.setComponentID (key);
        ch.peak.setTitle (full + I18n::tr ("studio.inputPeakInDbfs"));
        for (auto* label : { &ch.name, &ch.peak })
        {
            label->setJustificationType (juce::Justification::centred);
            addAndMakeVisible (label);
        }
        return ch;
    }

    void addSpeaker (Set::ChannelType type, bool discrete)
    {
        const auto name = type == Set::LFE ? juce::String ("LFE") : Set::getAbbreviatedChannelTypeName (type);
        const bool bed = selected == View::bed;
        auto& ch = addRail ((bed ? "bed." : "source.") + name, discrete ? "CH " + name : name,
                            (bed ? I18n::tr ("studio.bedPrefix") : "") + localisedSpeakerName (type));
        ch.speaker = type;
        const auto direction = Spatial::speakerPosition (type);
        ch.role = type == Set::LFE ? Role::bass : direction.elevation > 0 ? Role::height
                : std::abs (direction.azimuth) >= 90 ? Role::surround : Role::front;
        speakers.add (&ch);
    }

    void addObject (const ObjectAudio::ObjectSignal& signal)
    {
        const auto number = juce::String (signal.ordinal + 1);
        auto& ch = addRail ("object." + number, number, I18n::tr ("studio.objectPrefix") + number);
        ch.object = std::make_unique<Object>();
        ch.object->id = signal.id;
        ch.object->ordinal = signal.ordinal;
        const std::array<juce::String, 3> axisHints { I18n::tr ("studio.left0ToRight1"), I18n::tr ("studio.front0ToBack1"), I18n::tr ("studio.heightRelativeToEarLevel0") };
        for (size_t i = 0; i < axisNames.size(); ++i)
        {
            auto& axis = ch.object->axes[i];
            axis.setComponentID (ch.key + "." + juce::String (axisNames[i]).toLowerCase());
            axis.setTitle (ch.name.getTitle() + I18n::tr ("studio.sourceAxis") + axisNames[i]);
            axis.setTooltip (axisHints[i]);
            axis.setText (juce::String::fromUTF8 ("—"), juce::dontSendNotification);
            axis.setJustificationType (juce::Justification::centred);
            addAndMakeVisible (axis);
        }
    }

    static constexpr std::array axisNames { "X", "Y", "Z" };
    static constexpr int headerHeight = 34, captionHeight = 24, captionWidth = 224;
    static constexpr int minRail = 60, minRowHeight = 152;
    static constexpr int minObjectHeight = 22, minListWidth = 360, maxListWidth = 720;
    ConsoleMixerComponent& owner;
    SpatialRoom::Style style;
    juce::TextButton channelTab { I18n::tr ("studio.channelsLabel") }, bedTab { I18n::tr ("studio.bed") }, objectTab { I18n::tr ("studio.objects") };
    juce::Label caption { {}, I18n::tr ("studio.waitingForInput") };
    bool refreshLanguage = false;
    std::array<int, 3> tabCounts {};
    std::vector<std::unique_ptr<Channel>> channels;
    juce::Array<Channel*> speakers;
    SourceMonitorReadings readings;
    View selected = View::channels, displayed = View::channels;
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
        for (int r = 42; r < 100; r += 8)
            ring (124, 110, static_cast<float> (r), secondary, 1.f);
        disc (124, 110, 32, accent.withMultipliedAlpha (.16f));
        ring (124, 110, 32, accent);
        disc (124, 110, 4, accent);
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
    using Mode = ObjectAudio::DecodeMode;

public:
    explicit SourcePanel (ConsoleMixerComponent& mixer) : owner (mixer)
    {
        setComponentID ("console.source");
        int order = 0;
        const auto add = [&] (juce::Component& item, const char* id, const char* descriptionId)
        {
            item.setComponentID (id);
            I18n::bind (item, [&item, descriptionId]
            {
                const auto description = juce::String (descriptionId);
                item.setTitle (description.startsWith ("studio.") ? I18n::tr (description) : description);
            });
            item.setExplicitFocusOrder (++order);
            addAndMakeVisible (item);
        };
        add (track, "source.track", "studio.selectAudioTrack");
        JuceSkinAdapter::setButtonMark (track, JuceSkinAdapter::ButtonMark::menu);
        track.onClick = [this]
        {
            SkinMenu::show (owner.audioTrackMenu(), juce::PopupMenu::Options().withTargetComponent (&track));
        };
        const auto addMode = [&] (juce::TextButton& button, Mode mode, const char* id, const char* titleId)
        {
            add (button, id, titleId);
            I18n::bind (button, [&button, titleId] { button.setTooltip (I18n::tr (titleId)); });
            button.setRadioGroupId (1);
            button.onClick = [this, mode]
            {
                auto choice = owner.controller.getAudioPresentation().selection;
                if (choice.mode == mode) return;
                choice.mode = mode;
                owner.changed (owner.controller.setAudioPresentation (choice));
            };
        };
        addMode (automatic, Mode::automatic, "source.auto", "studio.decodeObjectsWhenAvailableOtherwiseUseChannels");
        addMode (objects, Mode::objects, "source.objects", "studio.decodeTheJocSceneWithItsBed");
        addMode (channels, Mode::channels, "source.channels", "studio.playTheChannelMixIncludingTheCompatible");
        trackName.setComponentID ("source.trackName");
        decodeStatus.setComponentID ("source.decodeStatus");
        videoName.setComponentID ("source.videoName");
        offset.setComponentID ("source.videoOffset");
        add (videoWindow, "source.videoWindow", "studio.showVideo");
        videoWindow.onClick = [this] { videoAction (video.visible ? VideoAction::hide : VideoAction::show); };
        add (fullScreen, "source.videoFullScreen", "studio.fullScreen");
        fullScreen.onClick = [this] { videoAction (VideoAction::fullScreen); };
        add (timingButton, "source.videoTiming", "studio.adjustPictureTiming");
        timingButton.setClickingTogglesState (true);
        timingButton.onClick = [this] { resized(); repaint(); };
        add (earlier, "source.videoEarlier", "studio.moveVideo250MsEarlier");
        earlier.onClick = [this] { videoAction (VideoAction::earlier); };
        add (later, "source.videoLater", "studio.moveVideo250MsLater");
        later.onClick = [this] { videoAction (VideoAction::later); };
        add (resetSync, "source.videoReset", "studio.resetVideoTiming");
        resetSync.onClick = [this] { videoAction (VideoAction::reset); };
        state.setComponentID ("source.effectsStatus");
        add (power, "source.power", "studio.enablePlaybackEffects");
        add (reset, "source.reset", "studio.restoreNormalSpeed");
        add (disclosure, "source.effectsDisclosure", "studio.adjustPlaybackMode");
        disclosure.onClick = [this]
        {
            setExpanded (! disclosure.getToggleState());
            resized();
            repaint();
        };
        add (vinyl, "source.vinyl", "studio.selectVinyl");
        add (tape, "source.tape", "studio.selectTape");
        add (normal, "source.normal", "33 1/3 RPM");
        add (fast, "source.rpm", "45 RPM");
        add (lock, "source.lock", "studio.bypassPitchTrim");
        add (trim, "source.trim", "studio.adjustSpeed");
        for (auto* item : { &trackName, &decodeStatus, &videoName, &offset, &state, &speed, &caption })
        {
            item->setJustificationType (juce::Justification::centred);
            addAndMakeVisible (item);
        }
        trackName.setJustificationType (juce::Justification::centredLeft);
        setExpanded (true);
        I18n::bind (*this, [this]
        {
            automatic.setButtonText (I18n::tr ("studio.auto"));
            objects.setButtonText (I18n::tr ("studio.objects"));
            channels.setButtonText (I18n::tr ("studio.channelsLabel"));
            earlier.setButtonText (I18n::tr ("studio.earlier"));
            later.setButtonText (I18n::tr ("studio.later"));
            resetSync.setButtonText (I18n::tr ("studio.reset"));
            for (auto* button : { &earlier, &later, &resetSync })
                button->setTooltip (button->getTitle());
            vinyl.setButtonText (I18n::tr ("studio.vinyl"));
            tape.setButtonText (I18n::tr ("studio.tape"));
            lock.setButtonText (I18n::tr ("studio.bypassTrim"));
            reset.setButtonText (I18n::tr ("studio.resetSpeed"));
            setTitle (I18n::tr ("studio.playbackSource"));
            reset.setTooltip (I18n::tr ("studio.resetThisDeckToNormalPlaybackSpeed"));
            disclosure.setTooltip (I18n::tr ("studio.showOrHideTheControlsWhileKeeping"));
            lock.setTooltip (I18n::tr ("studio.useTheExactBaseRpmTurnOff"));
            if (last)
            {
                last.reset();
                presentation.reset();
                setExpanded (disclosure.getToggleState());
                refreshVideo (video, true);
                refresh();
            }
        });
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
        const ConsoleActions::Toolbar actions (skin, owner, ! owner.controller.isDarkAppearance());
        actions.apply (videoWindow, "preview");
        actions.apply (fullScreen, "fullscreen");
        actions.apply (resetSync, "reload", "strip.route", "reset");
        actions.apply (reset, "reload", "strip.route", "reset");
        actions.apply (disclosure, "settings", "strip.route");
        for (auto* b : { &power, &timingButton })
            skin.applySlotStyle (*b, owner, mixerTarget, "strip.route", "strip.action");
        for (auto* b : { &track, &automatic, &objects, &channels, &earlier, &later,
                         &vinyl, &tape, &normal, &fast, &lock })
            skin.applySlotStyle (*b, owner, mixerTarget, "strip.action");
        for (auto* label : { &videoName, &offset, &state })
            skin.applySlotStyle (*label, owner, mixerTarget, "strip.gain");
        for (auto* label : { &trackName, &decodeStatus, &speed, &caption })
            skin.applySlotStyle (*label, owner, mixerTarget, "strip.peak");
        trim.applySkin (owner, mixerTarget, {}, {}, {});
        const bool dark = owner.controller.isDarkAppearance();
        accent = owner.ink (dark ? "colors.console.ledNominal" : "colors.console.eqLightPeak2",
                            findColour (juce::Slider::rotarySliderFillColourId));
        trim.setAccent (accent);
        repaint();
    }

    void setArtwork (const juce::String& title, const juce::Image& image)
    {
        sourceName = title;
        cover = image;
        repaint();
    }

    void refresh()
    {
        const auto fx = owner.controller.getSourceEffects();
        const bool supported = owner.controller.supportsSourceEffects();
        const bool active = supported && fx.enabled;
        if (isVisible() && owner.isVisible())
        {
            refreshPresentation();
            if (owner.sourceVideo) refreshVideo (owner.sourceVideo());
        }
        if (last && *last == fx && power.isEnabled() == supported) return;
        last = fx;
        for (auto* button : { &power, &vinyl, &tape, &normal, &fast, &lock, &reset })
            button->setEnabled (supported);
        const bool record = fx.selected == SourceDeck::vinyl;
        const bool locked = record && fx.vinyl.locked;
        const juce::String deck = record ? I18n::tr ("studio.vinyl") : I18n::tr ("studio.tape");
        EqControls::setPower (power, active);
        power.setTitle ((active ? I18n::tr ("studio.bypass") : I18n::tr ("studio.enable")) + deck + I18n::tr ("studio.playbackEffects"));
        power.setTooltip (supported ? power.getTitle() : I18n::tr ("studio.availableForDecodedPlayback"));
        const auto speedText = playbackSpeedText (supported ? fx.playbackRate() : 1., 3);
        state.setText (! supported ? I18n::tr ("studio.unavailableLabel")
                      : active ? deck + juce::String::fromUTF8 (" · ") + speedText : I18n::tr ("studio.original1"),
                       juce::dontSendNotification);
        vinyl.setToggleState (record, juce::dontSendNotification);
        tape.setToggleState (! record, juce::dontSendNotification);
        normal.setToggleState (! fx.vinyl.fast, juce::dontSendNotification);
        fast.setToggleState (fx.vinyl.fast, juce::dontSendNotification);
        lock.setToggleState (locked, juce::dontSendNotification);
        trim.setEnabled (supported && ! locked);
        const auto percent = locked ? 0.f : fx.trim (fx.selected);
        trim.setValue (percent);
        caption.setText (record ? I18n::tr ("studio.pitchTrim") : I18n::tr ("studio.tapeSpeed"), juce::dontSendNotification);
        amount = juce::String (percent > 0 ? "+" : "") + juce::String (percent, 2) + "%";
        multiplier = speedText;
        caption.setTitle (caption.getText() + " " + amount);
        speed.setTitle (I18n::tr ("studio.speedPrefix") + multiplier);
        speed.setText (supported ? I18n::tr ("studio.playbackSpeed") : I18n::tr ("studio.availableForDecodedPlayback"), juce::dontSendNotification);
        resized();
        repaint();
    }

    void resized() override
    {
        if (getLocalBounds().isEmpty()) return;
        const int inset = juce::jlimit (8, 24, getWidth() / 30);
        auto area = getLocalBounds().reduced (inset, 0);
        const bool hasVideo = video.key.isNotEmpty();
        const bool narrow = area.getWidth() < 510;
        const bool timing = hasVideo && timingButton.getToggleState();
        // Plan for all available controls once. Disclosure only reveals content below its trigger.
        const int rows = 1 + (track.isVisible() ? 1 : 0) + (automatic.isVisible() ? 1 : 0) + (hasVideo ? 2 : 0);
        const int editorHeight = narrow ? 158 : 152;
        const int freeHeight = getHeight() - editorHeight;
        const int intro = track.isVisible() ? 0 : juce::jlimit (48, 116, freeHeight / (rows + 1));
        const int sectionHeight = juce::jlimit (24, 72, (freeHeight - intro) / rows);
        const int gap = ConsoleLayout::StripMetrics (owner).panelGap();
        const int separation = juce::jlimit (0, gap, freeHeight - intro - rows * sectionHeight);
        identitySurface = getLocalBounds().withHeight (intro);
        const bool stacked = narrow && sectionHeight >= 48;
        const int controlHeight = juce::jlimit (22, 32, sectionHeight - (stacked ? 26 : 6));
        const auto section = [&] (juce::Rectangle<int>& title)
        {
            auto row = area.removeFromTop (sectionHeight);
            if (stacked) title = row.removeFromTop (24);
            else title = row.removeFromLeft (narrow ? 0 : juce::jmin (176, row.getWidth() / 4));
            return row.withSizeKeepingCentre (row.getWidth(), controlHeight);
        };

        if (track.isVisible())
            track.setBounds (section (trackTitle));
        else
        {
            auto identity = area.removeFromTop (intro);
            const int size = juce::jlimit (32, 80, intro - 28);
            artworkBounds = identity.removeFromLeft (size).withSizeKeepingCentre (size, size);
            identity.removeFromLeft (16);
            identity = identity.withSizeKeepingCentre (identity.getWidth(), juce::jmin (intro, 54));
            trackTitle = identity.removeFromTop (identity.getHeight() - 22);
            auto font = trackName.getFont();
            if (const auto* skin = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel()))
                if (auto style = skin->slotTextStyleFor (owner, mixerTarget, "strip.peak", {}))
                    font = style->font;
            trackName.setBounds (identity.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (font, trackName.getText()) + 2));
        }
        if (! track.isVisible()) area.removeFromTop (separation);
        const auto panelTop = track.isVisible() ? 0 : area.getY();
        if (automatic.isVisible())
        {
            auto row = section (decodingTitle);
            const int statusWidth = juce::jmin (170, row.getWidth() * 2 / 5);
            decodeStatus.setBounds (stacked ? decodingTitle.removeFromRight (statusWidth)
                                            : row.removeFromRight (statusWidth));
            automatic.setBounds (row.removeFromLeft (row.getWidth() / 4));
            objects.setBounds (row.removeFromLeft (row.getWidth() * 6 / 13));
            channels.setBounds (row);
        }

        for (auto* button : { &videoWindow, &fullScreen, &timingButton }) button->setVisible (hasVideo);
        for (auto* button : { &earlier, &later, &resetSync }) button->setVisible (timing);
        if (! hasVideo) videoName.setVisible (false);
        offset.setVisible (timing);
        if (hasVideo)
        {
            auto window = section (videoTitle);
            timingButton.setBounds (window.removeFromRight (juce::jmin (124, window.getWidth() / 3)));
            const int showWidth = ConsoleActions::width (videoWindow, 108);
            const int fullWidth = ConsoleActions::width (fullScreen, 132);
            auto actions = window.removeFromLeft (juce::jmin (showWidth + fullWidth + 4, window.getWidth()));
            videoWindow.setBounds (actions.removeFromLeft ((actions.getWidth() - 4) * showWidth / (showWidth + fullWidth)));
            actions.removeFromLeft (4);
            fullScreen.setBounds (actions);
            const auto name = stacked ? videoTitle.removeFromRight (videoTitle.getWidth() - 112)
                                      : window.withTrimmedLeft (8);
            videoName.setVisible (name.getWidth() >= 84);
            videoName.setBounds (name);
        }

        if (timing)
        {
            auto controls = section (syncTitle);
            resetSync.setBounds (controls.removeFromRight (juce::jmin (ConsoleActions::width (resetSync, 96), controls.getWidth() / 4)));
            const int stepWidth = juce::jmin (122, controls.getWidth() / 3);
            earlier.setBounds (controls.removeFromLeft (stepWidth));
            offset.setBounds (controls.removeFromLeft (juce::jmin (122, controls.getWidth() - stepWidth)));
            later.setBounds (controls.removeFromLeft (stepWidth));
        }

        const bool expanded = disclosure.getToggleState();
        auto effects = section (effectsTitle);
        playbackSurface = getLocalBounds().withTop (panelTop);
        if (! expanded) playbackSurface.setBottom (area.getY());
        power.setBounds (effects.removeFromLeft (controlHeight));
        disclosure.setBounds (effects.removeFromRight (juce::jmin (ConsoleActions::width (disclosure, 104), effects.getWidth() / 2)));
        const bool resetInHeader = ! narrow || isIconOnlyAction (reset);
        if (expanded && resetInHeader)
        {
            effects.removeFromRight (4);
            reset.setBounds (effects.removeFromRight (ConsoleActions::width (reset, 96)));
        }
        state.setBounds (effects.removeFromLeft (118));

        for (auto* button : { &vinyl, &tape, &reset }) button->setVisible (expanded);
        for (auto* button : { &normal, &fast, &lock }) button->setVisible (expanded && vinyl.getToggleState());
        trim.setVisible (expanded);
        const bool captions = expanded && area.getHeight() >= (narrow ? 160 : 112);
        speed.setVisible (captions);
        caption.setVisible (captions);
        if (! expanded) return;

        if (area.getHeight() >= 170) area.removeFromBottom (12);
        area = area.withSizeKeepingCentre (juce::jmin (760, area.getWidth()), juce::jmin (320, area.getHeight()));
        auto row = area.removeFromTop (controlHeight);
        if (! resetInHeader) reset.setBounds (row.removeFromRight (94));
        auto decks = narrow ? row : row.removeFromLeft (row.getWidth() / 2);
        decks = decks.withSizeKeepingCentre (juce::jmin (182, decks.getWidth()), controlHeight);
        vinyl.setBounds (decks.removeFromLeft (decks.getWidth() / 2));
        tape.setBounds (decks);
        if (narrow)
        {
            area.removeFromTop (4);
            row = area.removeFromTop (controlHeight);
        }
        auto options = row.withSizeKeepingCentre (juce::jmin (282, row.getWidth()), controlHeight);
        normal.setBounds (options.removeFromLeft (options.getWidth() / 3));
        fast.setBounds (options.removeFromLeft (options.getWidth() / 2));
        lock.setBounds (options.withTrimmedLeft (8));

        const int readoutHeight = captions ? juce::jmin (54, area.getHeight() / 2) : juce::jmin (20, area.getHeight() / 2);
        amountBounds = area.removeFromBottom (readoutHeight);
        ratio = amountBounds.removeFromLeft (amountBounds.getWidth() / 2);
        if (captions)
        {
            speed.setBounds (ratio.removeFromBottom (20));
            caption.setBounds (amountBounds.removeFromBottom (20));
        }
        auto illustration = area.removeFromLeft (area.getWidth() / 2);
        const int diameter = juce::jmin (156, area.getWidth(), area.getHeight());
        trim.setBounds (area.withSizeKeepingCentre (diameter, diameter));
        drawing = illustration.withSizeKeepingCentre (illustration.getWidth(), diameter * 4 / 5).toFloat();
    }

    void paint (juce::Graphics& g) override
    {
        auto* skin = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel());
        if (! skin || ! last) return;
        SkinRenderContext ctx;
        const auto surface = [&] (juce::Rectangle<int> bounds, const char* key)
        {
            ctx.bounds = ctx.contentBounds = bounds.toFloat();
            skin->drawCustomSlot (g, owner, mixerTarget, "strip.surface", SkinRenderTarget::surface, ctx, key);
        };
        if (! track.isVisible()) surface (identitySurface, "source.track");
        surface (playbackSurface, "source.playback");
        const auto text = skin->slotTextStyleFor (owner, mixerTarget, "strip.name", ctx);
        const auto ink = text ? text->colour : findColour (juce::Label::textColourId);
        const auto type = text ? text->font : state.getFont();
        g.setFont (type);
        const auto section = [&] (juce::Rectangle<int> title, const juce::String& name)
        {
            if (drawMixerPart (g, owner, "source.section", SkinRenderTarget::label, title.toFloat(), name, {}, 0, name)) return;
            if (title.getY() > playbackSurface.getY())
            {
                g.setColour (ink.withMultipliedAlpha (.1f));
                g.drawHorizontalLine (title.getY(), static_cast<float> (title.getX()),
                                      static_cast<float> (getWidth() - title.getX()));
            }
            g.setColour (ink);
            g.drawText (name, title, juce::Justification::centredLeft);
        };
        if (track.isVisible())
            section (trackTitle, I18n::tr ("studio.audioTrack"));
        else
        {
            const auto square = artworkBounds.toFloat();
            if (cover.isValid())
            {
                juce::Graphics::ScopedSaveState saved (g);
                juce::Path crop;
                crop.addRoundedRectangle (square, ConsoleLayout::StripMetrics (owner).panelRadius());
                g.reduceClipRegion (crop);
                g.setOpacity (1.f);
                g.drawImage (cover, square, juce::RectanglePlacement::centred | juce::RectanglePlacement::fillDestination);
            }
            else if (const auto icon = PlayerComponentCatalog::fallbackIconPath ("song");
                     icon && ! drawMixerPart (g, owner, "source.placeholder", SkinRenderTarget::surface, square))
            {
                g.setColour (ink.withMultipliedAlpha (.055f));
                g.fillRoundedRectangle (square, 4.f);
                g.setColour (ink.withMultipliedAlpha (.55f));
                const auto scale = square.getWidth() / 48.f;
                g.strokePath (*icon, juce::PathStrokeType (1.45f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                              juce::AffineTransform::scale (scale).translated (square.getX() + scale * 12, square.getY() + scale * 12));
            }
            g.setColour (ink);
            g.setFont (skin->fontForTokens (owner, mixerTarget, "fonts.workspaceSection", "metrics.textSection", type));
            const auto title = sourceName.isNotEmpty() ? sourceName : I18n::tr ("studio.audioSource");
            if (! drawMixerPart (g, owner, "source.title", SkinRenderTarget::label, trackTitle.toFloat(), title))
                g.drawText (title, trackTitle, juce::Justification::centredLeft);
            g.setFont (type);
        }
        if (automatic.isVisible()) section (decodingTitle, I18n::tr ("studio.decoding"));
        if (video.key.isNotEmpty())
        {
            section (videoTitle, video.embedded ? I18n::tr ("studio.movie") : I18n::tr ("studio.linkedVideo"));
            if (timingButton.getToggleState()) section (syncTitle, I18n::tr ("studio.videoTiming"));
        }
        section (effectsTitle, I18n::tr ("studio.playbackMode"));
        if (! disclosure.getToggleState()) return;
        const bool isVinyl = last->selected == SourceDeck::vinyl;
        SkinControlState deck;
        deck.enabled = power.isEnabled();
        deck.selected = last->enabled;
        if (! drawMixerPart (g, owner, isVinyl ? "source.vinyl" : "source.tape", SkinRenderTarget::surface, drawing, {}, deck))
            drawSourceDeck (g, drawing, isVinyl, ink.withMultipliedAlpha (.82f),
                            last->enabled && power.isEnabled() ? accent : ink.withMultipliedAlpha (.5f));
        g.setFont (skin->fontForTokens (owner, mixerTarget, "fonts.workspaceMedium", "metrics.textLead", type));
        g.setColour (ink);
        if (! drawMixerPart (g, owner, "source.value", SkinRenderTarget::label, ratio.toFloat(), multiplier, {}, 0, "ratio"))
            g.drawText (multiplier, ratio, juce::Justification::centred);
        g.setColour (ink.withMultipliedAlpha (trim.isEnabled() ? 1.f : .6f));
        if (! drawMixerPart (g, owner, "source.value", SkinRenderTarget::label, amountBounds.toFloat(), amount,
                             { trim.isEnabled() }, 0, "amount"))
            g.drawText (amount, amountBounds, juce::Justification::centred);
    }

private:
    void setExpanded (bool show)
    {
        disclosure.setButtonText (show ? I18n::tr ("studio.done") : I18n::tr ("studio.adjust"));
        disclosure.setTitle (show ? I18n::tr ("studio.closePlaybackModeControls") : I18n::tr ("studio.adjustPlaybackMode"));
        disclosure.setToggleState (show, juce::dontSendNotification);
        setActionGlyph (disclosure, show ? "sectionExpanded" : "sectionCollapsed");
        disclosure.setTooltip (disclosure.getTitle());
    }

    void videoAction (VideoAction action)
    {
        if (owner.onVideoAction) owner.onVideoAction (video.key, action);
    }

    void refreshVideo (SourceVideo next, bool force = false)
    {
        if (! force && video == next) return;
        if (next.key != video.key) timingButton.setToggleState (false, juce::dontSendNotification);
        video = std::move (next);
        videoName.setText (video.name, juce::dontSendNotification);
        videoName.setTitle (video.name);
        videoName.setTooltip (video.name);
        videoWindow.setButtonText (video.visible ? I18n::tr ("studio.hideVideo") : I18n::tr ("studio.showVideo"));
        videoWindow.setToggleState (video.visible, juce::dontSendNotification);
        setActionGlyph (fullScreen, video.fullScreen ? "exitFullscreen" : "fullscreen");
        fullScreen.setButtonText (video.fullScreen ? I18n::tr ("studio.exitFullScreen") : I18n::tr ("studio.fullScreen"));
        for (auto* button : { &videoWindow, &fullScreen })
        {
            button->setTitle (button->getButtonText());
            button->setTooltip (button->getTitle());
        }
        const auto ms = juce::roundToInt (video.offsetSeconds * 1000.0);
        const auto text = juce::String (ms > 0 ? "+" : "") + juce::String (ms) + " ms";
        timingButton.setButtonText (ms == 0 ? I18n::tr ("studio.sync") : I18n::tr ("studio.syncPrefix") + text);
        timingButton.setTooltip (video.name + I18n::tr ("studio.videoOffset") + text);
        offset.setText (text, juce::dontSendNotification);
        offset.setTitle (I18n::tr ("studio.videoOffsetLabel") + text);
        offset.setTooltip (I18n::tr ("studio.positiveOffsetsMoveThePictureEarlierAudio"));
        resetSync.setEnabled (ms != 0);
        resized();
        repaint();
    }

    juce::String singleSourceName() const
    {
        auto& player = owner.controller;
        if (player.isLiveInputSelected()) return I18n::tr ("studio.liveInput");
        if (player.isSystemPlaybackActive()) return I18n::tr ("studio.systemPlaybackTitle");
        const auto& playlist = player.getPlaylist();
        const auto loaded = player.getLoadedTrackId();
        const auto* current = playlist.getSelectedTrack();
        if (loaded.isNotEmpty() && (! current || current->id != loaded))
            current = playlist.getTrack (playlist.indexOfId (loaded));
        if (! current) return I18n::tr ("studio.noTrackLoaded");
        const auto format = buildTrackTechnicalPresentation (*current).text;
        return format.isNotEmpty() ? format : current->title;
    }

    void refreshPresentation()
    {
        auto next = owner.controller.getAudioPresentation();
        const bool available = next.hasObjects || ! next.tracks.empty();
        const bool busy = available && owner.controller.getViewState().loading;
        const bool active = available && owner.controller.hasObjectPresentation();
        const auto fallback = available ? I18n::tr ("studio.currentStream") : singleSourceName();
        if (presentation == next && loading == busy && renderingObjects == active
            && (available || trackName.getText() == fallback)) return;
        presentation = std::move (next);
        loading = busy;
        renderingObjects = active;
        const auto& info = *presentation;
        const auto mode = info.selection.mode;
        const auto stream = busy && info.selection.stream >= 0 ? info.selection.stream : info.selectedStream;
        const auto current = std::ranges::find (info.tracks, stream, &ObjectAudio::AudioTrack::index);
        const auto name = current == info.tracks.end() ? fallback
            : audioTrackName (*current, 1 + static_cast<int> (current - info.tracks.begin()));
        track.setVisible (info.tracks.size() > 1);
        track.setButtonText (name);
        track.setTitle (I18n::tr ("studio.audioTrackSelect") + name);
        track.setTooltip (name);
        track.setEnabled (! busy);
        trackName.setVisible (! track.isVisible());
        trackName.setText (name, juce::dontSendNotification);
        trackName.setTitle (I18n::tr ("studio.audioTrackPrefix") + name);
        trackName.setTooltip (name);
        for (auto* button : { &automatic, &objects, &channels })
        {
            button->setVisible (info.hasObjects);
            button->setEnabled (! busy);
        }
        automatic.setToggleState (mode == Mode::automatic, juce::dontSendNotification);
        objects.setToggleState (mode == Mode::objects, juce::dontSendNotification);
        channels.setToggleState (mode == Mode::channels, juce::dontSendNotification);
        decodeStatus.setVisible (info.hasObjects);
        decodeStatus.setText (busy ? I18n::tr ("studio.loading") : active ? I18n::tr ("studio.jocScene")
            : I18n::tr ("studio.compatibleChannels"), juce::dontSendNotification);
        decodeStatus.setTitle (I18n::tr ("studio.currentDecoding") + decodeStatus.getText());
        decodeStatus.setTooltip (decodeStatus.getTitle());
        resized();
        repaint();
    }

    void change (auto edit)
    {
        auto fx = owner.controller.getSourceEffects();
        edit (fx);
        if (owner.onSourceEffectsChange) owner.onSourceEffectsChange (fx);
    }
    ConsoleMixerComponent& owner;
    juce::TextButton track, automatic, objects, channels;
    juce::Label trackName, decodeStatus, videoName, offset;
    SourceVideo video;
    juce::TextButton videoWindow, fullScreen, timingButton, earlier, later, resetSync;
    std::optional<ObjectAudio::Presentation> presentation;
    bool loading = false, renderingObjects = false;
    juce::TextButton power, vinyl, tape, normal { juce::String::fromUTF8 ("33⅓ RPM") },
                     fast { "45 RPM" }, lock, reset, disclosure { I18n::tr ("studio.adjust") };
    juce::Label state, speed, caption;
    juce::String multiplier, amount, sourceName;
    juce::Image cover;
    juce::Rectangle<int> artworkBounds, identitySurface, playbackSurface;
    ConsoleKnob trim { "studio.speedTrim", -8, 8, 0, ConsoleKnob::Scale::bipolar, "%", 2, false };
    juce::Rectangle<int> trackTitle, decodingTitle, videoTitle, syncTitle, effectsTitle, amountBounds, ratio;
    juce::Rectangle<float> drawing;
    juce::Colour accent;
    std::optional<SourceEffects> last;
};

void ConsoleMixerComponent::setSourceArtwork (const juce::String& title, const juce::Image& image)
{
    sourcePanel->setArtwork (title, image);
}

void ConsoleMixerComponent::refreshSourceEffects()
{
    sourcePanel->refresh();
}

void ConsoleMixerComponent::StageButton::paintButton (juce::Graphics& g, bool over, bool down)
{
    if (! header)
        return juce::TextButton::paintButton (g, over, down);
    const ConsolePalette p (*header);
    auto box = getLocalBounds();
    const auto state = JuceSkinAdapter::stateFor (*this, over, down, getToggleState());
    if (! drawMixerPart (g, *header, "view.stage", SkinRenderTarget::textButton, box.toFloat(), {}, state, 0, stage)
        && (over || down || JuceSkinAdapter::hasVisibleKeyboardFocus (*this)))
    {
        g.setColour (p.lift);
        g.fillRoundedRectangle (box.toFloat(), 4.f);
    }
    const auto* skin = dynamic_cast<JuceSkinAdapter*> (&header->getLookAndFeel());
    if (! skin) return;
    const auto selected = getToggleState();
    const auto font = skin->fontForTokens (*header, mixerTarget, selected ? "fonts.workspaceMedium" : "fonts.workspaceControl",
                                          "metrics.textSecondary", g.getCurrentFont());
    g.setFont (font);
    box = box.reduced (2, 0);
    const auto caption = [&] (juce::Rectangle<int> bounds, const juce::String& name)
    {
        if (drawMixerPart (g, *header, "view.title", SkinRenderTarget::label, bounds.toFloat(), name, state, 0, stage)) return;
        g.setColour (selected ? p.accentInk : p.ink3);
        g.drawFittedText (name, bounds, juce::Justification::centredBottom, 1, .85f);
    };
    caption (box.removeFromTop (box.getHeight() / 2), stage);
    g.setColour (p.ink);
    const auto& value = shortened.isNotEmpty() && juce::GlyphArrangement::getStringWidthInt (font, getButtonText()) > box.getWidth()
                          ? shortened : getButtonText();
    if (! drawMixerPart (g, *header, "view.value", SkinRenderTarget::label, box.toFloat(), value, state, 0, stage))
        g.drawFittedText (value, box, juce::Justification::centredTop, 1, .79f);
}

// The route shares the Studio view bar. Opening a stage navigates without
// changing the decoder, renderer, mix layout or playback position.
class ConsoleMixerComponent::Route final : public juce::Component
{
    class Step final : public StageButton
    {
    public:
        void setCaption (const SignalPath::Caption& next, const juce::String& action)
        {
            caption = next;
            juce::StringArray parts { caption.name, caption.detail };
            parts.removeEmptyStrings();
            const auto description = parts.joinIntoString (" / ");
            setTitle (description.isEmpty() ? action : action + ", " + description);
            setTooltip (description.isEmpty() ? action : description + "\n" + action);
            repaint();
        }

        SignalPath::Caption caption;
    };

public:
    explicit Route (ConsoleMixerComponent& mixer) : owner (mixer)
    {
        setComponentID ("console.path");
        setInterceptsMouseClicks (false, true);
        setFocusContainerType (FocusContainerType::focusContainer);
        setExplicitFocusOrder (5);
        const auto add = [this] (juce::TextButton& button, const char* id, std::function<void()> action)
        {
            button.setComponentID (getComponentID() + "." + id);
            button.onClick = std::move (action);
            button.setMouseCursor (juce::MouseCursor::PointingHandCursor);
            addChildComponent (button);
        };
        add (source, "source", [this] { owner.showBank (Bank::source); });
        add (input, "input", [this] { owner.showBank (Bank::input); });
        add (scene, "spatial", [this] { openSpatial (false); });
        add (mix, "mixer", [this] { owner.showBank (Bank::output); });
        add (monitor, "monitor", [this] { openSpatial (true); });
        add (correction, "correction", [this] { if (owner.onOpenCalibration) owner.onOpenCalibration(); });
        add (device, "device", [this] { if (owner.onDevice) owner.onDevice(); });
        add (details, "details", [this] { if (owner.onSignalPath) owner.onSignalPath (details); });
        I18n::bind (*this, [this]
        {
            setTitle (I18n::tr ("studio.signalPathTitle"));
            details.setButtonText (I18n::tr ("studio.signalPath"));
            details.setTitle (I18n::tr ("studio.openSignalPathDetails"));
            details.setTooltip (details.getTitle());
        });
    }

    void applySkin (JuceSkinAdapter& skin)
    {
        for (auto* child : getChildren())
            skin.applySlotStyle (*child, owner, mixerTarget, "strip.route", "view.tab");
        style = SpatialRoom::mixerStyle (skin, owner, source);
        resized();
    }

    void sync (const SignalPath::Overview& next)
    {
        if (path == next) return;
        path = next;
        source.setCaption (path.source, I18n::tr ("studio.audioTrackAndDecoding"));
        input.setCaption (path.input, I18n::tr ("studio.inspectInputLevels"));
        scene.setCaption (path.scene, I18n::tr ("studio.openScene"));
        mix.setCaption (path.mix, I18n::tr ("studio.openTheMixerAndMasterInserts"));
        monitor.setCaption (path.monitor, I18n::tr ("studio.openMonitor"));
        correction.setCaption (path.correction, I18n::tr ("studio.editOutputCorrection"));
        device.setCaption (path.device, I18n::tr ("studio.audioSettings"));
        steps[3] = path.beforeMix ? &monitor : &mix;
        steps[4] = path.beforeMix ? &mix : &monitor;
        int order = 0;
        for (auto* step : steps) step->setExplicitFocusOrder (++order);
        resized();
    }

    const SignalPath::Overview* visiblePath() const noexcept
    {
        return monitor.isVisible() || (getHeight() >= ConsoleLayout::sideHeader && scene.isVisible()) ? &path : nullptr;
    }

    void resized() override
    {
        if (getHeight() >= ConsoleLayout::sideHeader && owner.viewBar)
            return layoutStages();
        for (auto* step : steps)
        {
            step->header = nullptr;
            step->setToggleState (false, juce::dontSendNotification);
        }
        // Measure first: a caption update (for example, a changing object count)
        // must not move the live buttons through an intermediate wide layout.
        struct Slot { juce::String text; juce::Rectangle<int> bounds; };
        std::array<Slot, 7> slots;
        const auto measure = [&] (bool compact, const juce::String& sourceName)
        {
            int extent = 0;
            for (size_t i = 0; i < steps.size(); ++i)
            {
                const auto* step = steps[i];
                const auto& caption = step->caption;
                auto& slot = slots[i];
                slot.text = step == &source ? sourceName : compact && caption.compact ? *caption.compact : caption.name;
                if (step == &device && path.mix.name.isNotEmpty()) slot.text.clear();
                if (slot.text.isEmpty()) continue;
                if (extent > 0) extent += step == &input ? 6 : compact ? 12 : 16;
                const auto width = juce::GlyphArrangement::getStringWidthInt (style.font, slot.text) + (compact ? 8 : 12);
                slot.bounds = { extent, 0, width, getHeight() };
                extent += width;
            }
            return extent;
        };
        auto extent = measure (false, path.source.name);
        if (extent > getWidth()) extent = measure (true, path.source.name);
        if (extent > getWidth() && path.source.compact) extent = measure (true, *path.source.compact);
        if (extent > getWidth() && path.input.name.isNotEmpty()) extent = measure (true, {});
        const bool folded = extent == 0 || extent > getWidth();
        details.setVisible (folded && getWidth() >= 90);
        details.setBounds (getLocalBounds().removeFromLeft (96));
        for (size_t i = 0; i < steps.size(); ++i)
        {
            auto& step = *steps[i];
            const auto& slot = slots[i];
            const bool visible = ! folded && slot.text.isNotEmpty();
            step.setVisible (visible);
            if (visible)
            {
                step.setButtonText (slot.text);
                step.setBounds (slot.bounds);
            }
        }
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (style.muted.withMultipliedAlpha (.72f));
        const float y = static_cast<float> (getHeight()) * .5f;
        int right = -1;
        for (const auto* step : steps)
        {
            if (! step->isVisible()) continue;
            if (right >= 0)
            {
                const auto gap = getLocalBounds().withLeft (right).withRight (step->getX());
                if (drawMixerPart (g, owner, "view.divider", SkinRenderTarget::surface, gap.toFloat(), {},
                                   { .selected = step == &input }, 0, step->getComponentID()))
                {
                    right = step->getRight();
                    continue;
                }
                const auto x = static_cast<float> (step->getX() + right) * .5f;
                if (getHeight() >= ConsoleLayout::sideHeader)
                {
                    g.drawLine (x - 2, y - 3, x + 1, y, 1.f);
                    g.drawLine (x - 2, y + 3, x + 1, y, 1.f);
                }
                else if (step == &input)
                    g.fillEllipse (x - 1, y - 1, 2, 2);
                else
                {
                    g.drawLine (x - 5, y, x + 5, y, 1.1f);
                    g.drawLine (x + 1, y - 3.5f, x + 5, y, 1.1f);
                    g.drawLine (x + 1, y + 3.5f, x + 5, y, 1.1f);
                }
            }
            right = step->getRight();
        }
    }

private:
    void layoutStages()
    {
        details.setVisible (false);
        // In a two-line header the route button owns the entire column, including its title.
        const auto tabFor = [this] (Step* step) -> juce::TextButton*
        {
            if (step == &source) return &owner.sourceView;
            if (step == &input) return &owner.inputView;
            if (step == &scene) return &owner.spatialView;
            if (step == &mix) return &owner.outputView;
            return nullptr;
        };
        int count = 0;
        const bool direct = owner.controller.getMonitorMode() == MonitorMode::speakers && path.mix.name.isNotEmpty();
        for (auto* step : steps)
        {
            const auto* tab = tabFor (step);
            const auto shown = tab ? (step != &scene || owner.room != nullptr)
                                   : step->caption.name.isNotEmpty() && (step != &device || path.mix.name.isEmpty())
                                       && (step != &monitor || ! direct);
            step->setVisible (shown);
            if (shown) ++count;
        }
        const int gap = getWidth() >= count * 62 ? 10 : 6;
        auto area = getLocalBounds();
        for (auto* step : steps)
        {
            if (! step->isVisible()) continue;
            auto bounds = area.removeFromLeft ((area.getWidth() - (count - 1) * gap) / count);
            area.removeFromLeft (gap);
            --count;
            auto* tab = tabFor (step);
            step->setToggleState (tab && tab->getToggleState(), juce::dontSendNotification);
            step->header = &owner;
            step->stage = tab ? tab->getButtonText() : step == &monitor ? (bounds.getWidth() < 50 ? I18n::tr ("studio.consoleMonitorShort") : I18n::tr ("studio.monitor")) : step == &device ? I18n::tr ("studio.device") : "EQ";
            step->shortened = step->caption.compact.value_or (juce::String());
            if (step->caption.bypassed) step->shortened = I18n::tr ("player.bypass");
            if (step == &mix && step->caption.detail.isNotEmpty())
            {
                step->shortened = owner.controller.areAllEffectsBypassed() ? I18n::tr ("studio.consoleFxOff")
                    : step->caption.compact.value_or (I18n::tr ("studio.mix"));
                step->setButtonText (step->caption.detail);
            }
            else if (step->caption.name.isNotEmpty())
                step->setButtonText (step->caption.name);
            else
                step->setButtonText (step == &source ? I18n::tr ("studio.none") : step == &scene ? I18n::tr ("studio.off") : I18n::tr ("studio.consoleIdle"));
            step->setBounds (bounds);
        }
        repaint();
    }

    void openSpatial (bool monitoring)
    {
        if (! owner.room) return;
        owner.openRoom (monitoring ? monitor : scene);
        if (monitoring) owner.room->showMonitorControls();
        else owner.room->showRenderingControls();
    }
    ConsoleMixerComponent& owner;
    Step source, input, scene, mix, monitor, correction, device;
    juce::TextButton details;
    std::array<Step*, 7> steps { &source, &input, &scene, &mix, &monitor, &correction, &device };
    SignalPath::Overview path;
    SpatialRoom::Style style;
};

const SignalPath::Overview* ConsoleMixerComponent::visibleSignalPath() const noexcept
{
    return viewBar && viewBar->isVisible() ? route->visiblePath() : nullptr;
}

void ConsoleMixerComponent::updateSignalPath (const SignalPath::Overview& path)
{
    if (viewBar) route->sync (path);
    const auto destination = path.beforeMix ? path.device.name : path.monitor.compact.value_or (path.monitor.name);
    if (outputDestination != destination)
    {
        outputDestination = destination;
        master->repaint();
    }
}

// The overview is also a drop target for inserts on channels outside the
// visible bank. Delegate the actual move and its validation to the strip.
class ConsoleMixerComponent::ChannelJump final : public juce::TextButton, public juce::DragAndDropTarget
{
public:
    ChannelJump (ConsoleMixerComponent& mixer, ConsoleStripComponent& target)
        : owner (mixer), strip (target)
    {
        setComponentID ("console.jump." + strip.id);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus (false);
        onClick = [this]
        {
            if (! owner.viewport.getViewArea().contains (strip.getBounds()))
            {
                const auto index = std::ranges::find_if (owner.strips, [this] (const auto& entry) { return entry.get() == &strip; });
                const auto start = juce::jmax (0, static_cast<int> (index - owner.strips.begin()) - owner.pageSize / 2);
                owner.viewport.setViewPosition (owner.strips[static_cast<size_t> (start)]->getX(), 0);
                owner.updatePage();
            }
            if (owner.onSelect) owner.onSelect (strip.id, Section::none);
        };
    }

    void refresh()
    {
        const auto* channel = owner.controller.getConsoleState().findChannel (strip.id);
        if (! channel) return;
        const auto name = consoleChannelDisplayName (*channel);
        setButtonText (name);
        setTitle (I18n::format ("studio.consoleShowChannel", {{ "name", name }}));
        setTooltip (name);
        muted = channel->muted;
        repaint();
    }

    bool isInterestedInDragSource (const SourceDetails& drag) override
    {
        return strip.isInterestedInDragSource (drag)
            && (drag.description["channel"].toString() != strip.id || drag.description.getProperty ("copy", false)
                || juce::ModifierKeys::getCurrentModifiers().isAltDown());
    }

    void itemDragEnter (const SourceDetails&) override { receiving = true; repaint(); }
    void itemDragExit (const SourceDetails&) override { receiving = false; repaint(); }
    void itemDropped (const SourceDetails& drag) override
    {
        receiving = false;
        repaint();
        auto forwarded = drag;
        forwarded.localPosition = { 0, strip.getHeight() };
        strip.itemDropped (forwarded);
    }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto* skin = dynamic_cast<JuceSkinAdapter*> (&owner.getLookAndFeel());
        if (! skin) return;
        const ConsolePalette p (owner);
        const auto inView = owner.viewport.getViewArea().intersects (strip.getBounds());
        auto state = JuceSkinAdapter::stateFor (*this, over, down, inView);
        state.dragging = receiving;
        const auto custom = drawMixerPart (g, owner, "bank.channel", SkinRenderTarget::textButton, getLocalBounds().toFloat(),
                                           getButtonText(), state, 0, strip.id);
        if (! custom && (over || down || inView || receiving))
            g.fillAll (over || down || receiving ? p.lift : p.strip);
        auto text = getLocalBounds().reduced (1, 2);
        const auto& meter = strip.reading();
        const bool cut = muted || meter.soloSuppressed;
        auto bar = text.removeFromBottom (3).reduced (2, 0);
        if (! custom)
        {
            g.setColour (cut || ! inView ? p.ink3 : p.ink);
            g.setFont (skin->fontForTokens (owner, mixerTarget, "fonts.workspaceControl", "metrics.textCaption", g.getCurrentFont()));
            g.drawText (getButtonText(), text, juce::Justification::centred, true);
        }
        const auto db = juce::Decibels::gainToDecibels (meter.peak, -60.f);
        const auto level = juce::jlimit (0.f, 1.f, (db + 60.f) / 60.f);
        state.selected = meter.clipped;
        state.enabled = ! cut;
        if (drawMixerPart (g, owner, "bank.meter", SkinRenderTarget::progressBar,
                           bar.toFloat(), {}, state, level, strip.id)) return;
        g.setColour (p.tick);
        g.fillRoundedRectangle (bar.toFloat(), 1.f);
        g.setColour (meter.clipped ? p.clip : cut ? p.ink3 : p.go);
        g.fillRect (bar.removeFromLeft (juce::roundToInt (static_cast<float> (bar.getWidth()) * level)));
    }

private:
    ConsoleMixerComponent& owner;
    ConsoleStripComponent& strip;
    bool muted = false, receiving = false;
};

ConsoleMixerComponent::ConsoleMixerComponent (PlayerController& player)
    : controller (player), route (std::make_unique<Route> (*this)), inputs (std::make_unique<InputBank> (*this)),
      sourcePanel (std::make_unique<SourcePanel> (*this))
{
    I18n::bind (*this, [this]
    {
        sourceView.setButtonText (I18n::tr ("studio.source"));
        inputView.setButtonText (I18n::tr ("studio.input"));
        spatialView.setButtonText (I18n::tr ("studio.spatial"));
        outputView.setButtonText (I18n::tr ("studio.mixer"));
        speakerMap.setButtonText (I18n::tr ("studio.map"));
        speakerGroups.setButtonText (I18n::tr ("studio.bars"));
        setTitle (I18n::tr ("studio.mixingConsole"));
        viewport.setName (I18n::tr ("studio.consoleChannels"));
        for (auto& jump : jumps) jump->refresh();
        outputCaption.setText (I18n::tr ("studio.masterMixPrefix") + localisedOutputLayoutName (layout), juce::dontSendNotification);
    });
    const auto addViewButton = [this] (juce::TextButton& button, const char* id, int order, const char* titleId)
    {
        addAndMakeVisible (button);
        button.setComponentID (id);
        button.setExplicitFocusOrder (order);
        I18n::bind (button, [&button, titleId]
        {
            button.setTitle (I18n::tr (titleId));
            button.setTooltip (button.getTitle());
        });
        button.setRadioGroupId (1);
        button.setClickingTogglesState (true);
    };
    addViewButton (sourceView, "console.sourceView", 1, "studio.audioTrackDecodingVideoTimingAndPlayback");
    addViewButton (inputView, "console.input", 2, "studio.showReadOnlySourcePeaksBeforeOutput");
    addViewButton (spatialView, "console.spatial", 3, "studio.positionSourcesAndInspectSpeakersAndObjects");
    addViewButton (outputView, "console.output", 4, "studio.mixChannelsGroupsAndAuxiliaryBuses");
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
    viewport.getHorizontalScrollBar().addListener (this);
    channelRange.setJustificationType (juce::Justification::centred);
    for (auto* button : { &insertNames, &insertIcons })
    {
        const bool tiles = button == &insertIcons;
        button->setComponentID (tiles ? "console.insertTiles" : "console.insertNames");
        I18n::bind (*button, [button, tiles]
        {
            button->setName (tiles ? I18n::tr ("studio.consoleIcons") : I18n::tr ("studio.consoleNames"));
            button->setTitle (tiles ? I18n::tr ("studio.consoleShowIcons") : I18n::tr ("studio.consoleShowNames"));
            button->setTooltip (button->getTitle());
        });
        button->setMouseCursor (juce::MouseCursor::PointingHandCursor);
        button->onClick = [this, tiles] { setInsertTiles (tiles); };
        button->setSkinPainter ([this, button, tiles] (juce::Graphics& g, bool over, bool down)
        {
            const ConsolePalette p (*this);
            auto box = button->getLocalBounds().toFloat();
            if (drawMixerPart (g, *this, "bank.mode", SkinRenderTarget::textButton, box, button->getName(),
                               JuceSkinAdapter::stateFor (*button, over, down, tiles == insertTiles), 0,
                               button->getComponentID())) return true;
            if (over || down)
            {
                g.setColour (down ? p.tick : p.hair);
                g.fillRoundedRectangle (box, 4.f);
            }
            g.setColour (over || down ? p.ink : p.ink3);
            const auto x = box.getCentreX() - 5.f, y = box.getCentreY() - 4.f;
            if (tiles)
            {
                for (const auto dx : { 0.f, 6.f })
                    for (const auto dy : { 0.f, 5.f })
                        g.drawRect (x + dx, y + dy, 3.5f, 3.f, 1.f);
            }
            else
            {
                for (const auto dy : { 0.f, 3.5f, 7.f })
                {
                    g.fillEllipse (x, y + dy, 1.5f, 1.5f);
                    g.fillRect (x + 3.f, y + dy, 7.f, 1.3f);
                }
            }
            if (JuceSkinAdapter::hasVisibleKeyboardFocus (*button))
                g.drawRoundedRectangle (box.reduced (.5f), 4.f, 1.f);
            return true;
        });
        addChildComponent (*button);
    }
    for (auto* button : { &previousPage, &nextPage })
    {
        const bool next = button == &nextPage;
        button->setComponentID (next ? "console.nextPage" : "console.previousPage");
        I18n::bind (*button, [button, next]
        {
            button->setTitle (next ? I18n::tr ("studio.consoleNext") : I18n::tr ("studio.consolePrevious"));
            button->setTooltip (button->getTitle());
        });
        button->setButtonText (juce::String::fromUTF8 (next ? "›" : "‹"));
        button->onClick = [this, next] { pageChannels (next ? 1 : -1); };
    }
    master = std::make_unique<ConsoleStripComponent> (*this, "master");
    master->setExplicitFocusOrder (6);
    addAndMakeVisible (*master);
    master->addAndMakeVisible (masterVu);
    masterVu.setInterceptsMouseClicks (false, true);
    const auto addView = [this] (juce::TextButton& button, bool groups, const char* titleId)
    {
        master->addChildComponent (button);
        button.setComponentID (groups ? "master.groups" : "master.map");
        I18n::bind (button, [&button, titleId, groups]
        {
            button.setTitle (I18n::tr (titleId));
            button.setTooltip (button.getTitle() + (groups ? I18n::tr ("studio.earLevelSpeakersFirstThenHeightsAnd")
                                                          : I18n::tr ("studio.frontAtTheTopInnerSpeakersAre")));
        });
        button.setRadioGroupId (1);
        button.setClickingTogglesState (true);
        button.onClick = [this, groups] { grouped = groups; refreshMasterView(); };
    };
    addView (speakerMap, false, "studio.spatialSpeakerMap");
    addView (speakerGroups, true, "studio.groupedSpeakerLevels");
}

ConsoleMixerComponent::~ConsoleMixerComponent ()
{
    if (vu) controller.setStripVuEnabled (false);
    viewport.getHorizontalScrollBar().removeListener (this);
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
    outputCaption.setText (I18n::tr ("studio.masterMixPrefix") + localisedOutputLayoutName (layout),
                           juce::dontSendNotification);
    if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel()))
    {
        for (auto* tab : { &sourceView, &inputView, &spatialView, &outputView })
            skin->applySlotStyle (*tab, *this, mixerTarget, "view.tab", "strip.action");
        skin->applySlotStyle (outputCaption, *this, mixerTarget, "strip.peak");
        skin->applySlotStyle (channelRange, *this, mixerTarget, "strip.peak");
        for (auto* button : { &previousPage, &nextPage })
            skin->applySlotStyle (*button, *this, mixerTarget, "strip.route");
        route->applySkin (*skin);
        inputs->applySkin (*skin);
        sourcePanel->applySkin (*skin);
    }
    refreshSourceEffects();
    refreshMasterView();
    std::vector<ConsoleChannelId> ids;
    const auto& state = controller.getConsoleState ();
    const auto speakers = toAudioChannelSet (layout);
    for (auto speaker : speakers.getChannelTypes ())
        ids.push_back (consoleSpeakerId (speaker));
    preampAdjusted = std::ranges::any_of (state.channels, [&] (const auto& channel)
    {
        return (channel.kind != ConsoleChannelKind::speaker || speakers.getChannelIndexForType (channel.speaker) >= 0)
            && (channel.polarityInverted || ! juce::exactlyEqual (channel.trimDb, 0.0f));
    });
    for (const auto& ch : state.channels)
        if (ch.kind == ConsoleChannelKind::virtualBus)
            ids.push_back (ch.id);
    const bool orderChanged = strips.size () != ids.size () ||
                              !std::equal (ids.begin (), ids.end (), strips.begin (),
                                           [] (const auto& id, const auto& strip) { return strip->id == id; });
    if (orderChanged)
    {
        jumps.clear();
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
        {
            strip->setExplicitFocusOrder (position++);
            jumps.push_back (std::make_unique<ChannelJump> (*this, *strip));
            addChildComponent (*jumps.back());
        }
        resized ();
    }
    for (auto& jump : jumps) jump->refresh();
    for (auto& strip : strips)
        strip->refresh ();
    if (viewport.isVisible() && inputs->isVisible()) refreshInputs();
    master->refresh ();
    if (! rowLabels.isEmpty()) layoutGutter();
    if (lastSelection != state.selectedChannelId)
    {
        lastSelection = state.selectedChannelId;
        revealSelection();
    }
}

void ConsoleMixerComponent::visibilityChanged()
{
    controller.setStripVuEnabled (vu && isVisible() && showingMixer());
}

void ConsoleMixerComponent::appendVuSettings (juce::PopupMenu& menu)
{
    const auto safe = juce::Component::SafePointer<ConsoleMixerComponent> (this);
    menu.addSectionHeader (I18n::tr ("studio.consoleVuPosition"));
    for (const auto& [tap, name] : { std::pair { ConsoleVuTap::preFx, I18n::tr ("studio.consolePreFx") },
                                     std::pair { ConsoleVuTap::preFader, I18n::tr ("studio.consolePreFader") },
                                     std::pair { ConsoleVuTap::postFader, I18n::tr ("studio.consolePostFader") } })
        menu.addItem (name, true, tap == controller.getConsoleVuTap(), [safe, tap]
        {
            if (! safe) return;
            safe->controller.setConsoleVuTap (tap);
            safe->repaint();
        });
    menu.addSeparator();
    menu.addSectionHeader (I18n::tr ("studio.consoleVuReference"));
    for (auto level : vuReferenceLevelsDb)
        menu.addItem (juce::String (level) + " dBFS", true, level == controller.getVuReferenceDb(), [safe, level]
        {
            if (! safe) return;
            safe->controller.setVuReferenceDb (level);
            safe->masterVu.setVuReferenceDb (level);
            safe->master->refresh();
            safe->repaint();
        });
}

void ConsoleMixerComponent::setMasterMeterMode (OutputStageComponent::MeterMode mode, bool showVu)
{
    masterVu.setMeterMode (mode);
    const bool show = mode == OutputStageComponent::MeterMode::loudness;
    if (loudness == show && vu == showVu) return;
    loudness = show;
    vu = showVu;
    visibilityChanged();
    master->resized();
    for (auto& strip : strips) strip->resized();
    layoutGutter();
    repaint();
}

void ConsoleMixerComponent::refreshMasterView()
{
    constexpr auto target = SkinRenderTarget::channelMixer;
    auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    verticalMasterMeters = (getChannelCount (layout) <= 2 || ! rowLabels.isEmpty())
        && skin && skin->hasSlotStyle (*this, target, "master.levels");
    const bool surround = (! verticalMasterMeters || showSpeakerMeters) && getChannelCount (layout) > 2
        && skin && skin->hasSlotStyle (*this, target, "master.surround");
    speakerMap.setVisible (surround);
    speakerGroups.setVisible (surround);
    speakerMap.setToggleState (! grouped, juce::dontSendNotification);
    speakerGroups.setToggleState (grouped, juce::dontSendNotification);
    using View = OutputStageComponent::SpeakerView;
    masterVu.setSpeakerView (surround ? (grouped ? View::grouped : View::spatial) : View::standard);
    if (skin)
    {
        skin->applySlotStyle (masterVu, *this, target, surround ? "master.surround"
                                                          : verticalMasterMeters ? "master.levels" : "master.vu");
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
    spatialView.onClick = [this] { openRoom (spatialView); };
}

void ConsoleMixerComponent::openRoom (juce::Button& trigger)
{
    if (! room || room->isVisible()) return;
    room->open (*this, trigger);
    updateView();
    if (room->isShowing() && room->getPeer()) room->grabKeyboardFocus();
}

bool ConsoleMixerComponent::showingSource() const noexcept
{
    return bankView == Bank::source && ! (room && room->isVisible());
}

bool ConsoleMixerComponent::showingMixer() const noexcept
{
    return bankView == Bank::output && ! (room && room->isVisible());
}

void ConsoleMixerComponent::setViewBar (juce::Component& host, std::initializer_list<juce::Component*> toolbar)
{
    // The skin can anchor tool groups at either edge of the bank.
    if (host.isVisible() && host.getHeight() >= ConsoleLayout::sideHeader && showingMixer())
    {
        const auto band = getLocalBounds().withHeight (ConsoleLayout::toolbarHeight);
        juce::RectangleList<int> space (band);
        for (const auto* button : toolbar)
            if (button->isVisible())
            {
                const auto bounds = getLocalArea (button, button->getLocalBounds());
                if (bounds.intersects (band))
                    space.subtract (bounds.withY (0).withHeight (band.getHeight()).expanded (4, 0));
            }
        pageArea = {};
        for (const auto& gap : space)
            if (gap.getWidth() > pageArea.getWidth()) pageArea = gap;
    }

    // Older skins leave the view controls in the mixer itself.
    auto* next = host.isVisible() ? &host : nullptr;
    if (viewBar != next)
    {
        viewBar = next;
        if (viewBar) viewBar->addAndMakeVisible (*route);
        else if (auto* previous = route->getParentComponent()) previous->removeChildComponent (route.get());
        if (room) room->resized();
        auto& parent = viewBar ? *viewBar : static_cast<juce::Component&> (*this);
        for (auto* tab : { &sourceView, &inputView, &spatialView, &outputView })
            parent.addChildComponent (tab);
    }
    resized();
}

void ConsoleMixerComponent::updateView()
{
    visibilityChanged();
    const bool spatial = room && room->isVisible();
    sourceView.setToggleState (showingSource(), juce::dontSendNotification);
    inputView.setToggleState (! spatial && bankView == Bank::input, juce::dontSendNotification);
    spatialView.setToggleState (spatial, juce::dontSendNotification);
    outputView.setToggleState (! spatial && bankView == Bank::output, juce::dontSendNotification);
    sourcePanel->setVisible (showingSource());
    if (showingSource()) refreshSourceEffects();
    viewport.setVisible (! spatial && ! showingSource());
    master->setVisible (showingMixer());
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
    inputs->update (controller.getSourceMonitor(), controller.hasObjectPresentation());
}

void ConsoleMixerComponent::refreshMeters ()
{
    if (master->isVisible()) master->refreshMeter ();
    if (! viewport.isVisible()) return;
    if (inputs->isVisible())
        refreshInputs();
    else
    {
        for (auto& strip : strips)
            strip->refreshMeter ();
        for (auto& jump : jumps)
            if (jump->isVisible()) jump->repaint();
    }
}

void ConsoleMixerComponent::scrollBarMoved (juce::ScrollBar*, double)
{
    updatePage();
}

void ConsoleMixerComponent::pageChannels (int direction)
{
    const auto x = viewport.getViewPositionX();
    const auto current = std::ranges::count_if (strips, [x] (const auto& strip) { return strip->getBounds().getCentreX() < x; });
    const auto index = juce::jlimit (0, juce::jmax (0, static_cast<int> (strips.size()) - pageSize),
                                     static_cast<int> (current) + direction * pageSize);
    if (! strips.empty()) viewport.setViewPosition (strips[static_cast<size_t> (index)]->getX(), 0);
    updatePage();
}

void ConsoleMixerComponent::updatePage()
{
    if (! previousPage.isVisible()) return;
    const auto view = viewport.getViewArea();
    previousPage.setEnabled (view.getX() > 0);
    nextPage.setEnabled (view.getRight() < bank.getWidth());
    if (channelRange.isVisible())
    {
        int first = 0, last = 0, total = 0;
        for (const auto& strip : strips)
        {
            ++total;
            if (! view.intersects (strip->getBounds())) continue;
            if (! first) first = total;
            last = total;
        }
        channelRange.setText (juce::String (first) + juce::String::fromUTF8 ("–") + juce::String (last)
                              + " / " + juce::String (total), juce::dontSendNotification);
    }
    else
        for (auto& jump : jumps) jump->repaint();
}

void ConsoleMixerComponent::setInsertTiles (bool tiles)
{
    if (! controller.getConsoleState().showInsertsRack)
    {
        const auto& s = controller.getConsoleState();
        controller.setConsoleRackVisibility (s.showPreRack, s.showEqMiniRack, true, s.showSendsRack, s.showRoutingRack);
        if (onChanged) onChanged();
    }
    insertTiles = tiles;
    layoutGutter();
    for (auto& strip : strips) strip->resized();
    master->resized();
    repaint();
}

void ConsoleMixerComponent::layoutGutter()
{
    const auto& state = controller.getConsoleState();
    const ConsoleLayout::StripRows rows (rowLabels, state, loudness, vu, speakerMap.isVisible(), insertTiles, stripWidth, masterWidth, layout,
                                         ConsoleLayout::StripMetrics (*this));
    const bool visible = !rows.inserts.isEmpty();
    insertNames.setVisible (visible && insertTiles);
    insertIcons.setVisible (visible && !insertTiles);
    insertNames.setModelToggleState (!insertTiles);
    insertIcons.setModelToggleState (insertTiles);
    if (visible)
        (insertTiles ? insertNames : insertIcons).setBounds (rows.inserts.withSize (18, rows.slotHeight + 2));
    if (! rowLabels.isEmpty()) repaint (rowLabels);
}

void ConsoleMixerComponent::layoutNavigation (juce::Rectangle<int> area)
{
    // Single-line skins retain the page counter next to the signal path.
    const bool stacked = viewBar && viewBar->getHeight() >= ConsoleLayout::sideHeader;
    auto* host = stacked ? this : viewBar;
    const int count = static_cast<int> (jumps.size());
    const bool show = host && showingMixer() && area.getWidth() >= 100;
    const bool pages = show && count > pageSize;
    constexpr int arrowWidth = 24, jumpWidth = 28;
    const bool jumpBar = pages && stacked && area.getWidth() >= 2 * arrowWidth + jumpWidth * count;
    for (auto* child : std::array<juce::Component*, 3> { &previousPage, &channelRange, &nextPage })
    {
        if (child->getParentComponent() != host)
        {
            if (host) host->addChildComponent (child);
            else if (auto* parent = child->getParentComponent()) parent->removeChildComponent (child);
        }
        child->setVisible (child == &channelRange ? show && ! jumpBar : pages);
    }
    for (auto& jump : jumps) jump->setVisible (jumpBar);
    if (! show) return;
    const int width = !pages ? 90 : jumpBar ? 2 * arrowWidth + jumpWidth * count : 120;
    area = area.withSizeKeepingCentre (juce::jmin (width, area.getWidth()), juce::jmin (26, area.getHeight()));
    if (! pages)
    {
        channelRange.setBounds (area);
        channelRange.setText (juce::String (count) + (count == 1 ? I18n::tr ("studio.singleChannelUnit") : I18n::tr ("studio.channelUnit")), juce::dontSendNotification);
        return;
    }
    previousPage.setBounds (area.removeFromLeft (arrowWidth));
    nextPage.setBounds (area.removeFromRight (arrowWidth));
    if (! jumpBar)
        channelRange.setBounds (area);
    else
        for (auto& jump : jumps) jump->setBounds (area.removeFromLeft (jumpWidth));
}

void ConsoleMixerComponent::setContentTop (int top)
{
    if (std::exchange (contentTop, top) != top) resized();
}

void ConsoleMixerComponent::resized ()
{
    const auto count = static_cast<int> (strips.size());
    const auto windowWidth = getTopLevelComponent()->getWidth();
    const bool small = windowWidth < 1120;
    auto* adapter = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    const bool overview = showingMixer() && getWidth() >= 370 && getHeight() >= 460
        && adapter && adapter->hasSlotStyle (*this, mixerTarget, "master.levels");
    const ConsoleLayout::StripMetrics metrics (*this);
    const int gap = metrics.pixels ("stripGap", overview ? 3 : 1, 0, 12);
    const int masterGap = metrics.pixels ("masterGap", metrics.panelGap(), 0, 20);
    const int minStrip = overview && narrowStrips ? metrics.pixels ("narrowStripWidth", 56, 56, 112)
        : metrics.pixels ("stripWidth", overview ? 70 : 65, overview ? 56 : 65, 160);
    const auto oldMaster = masterWidth;
    const auto preferredMaster = overview ? (small ? 126 : 142) : juce::jlimit (168, 210, windowWidth / 6);
    masterWidth = juce::jmin (getWidth() * 2 / 5,
                              metrics.pixels ("masterWidth", preferredMaster, overview ? 126 : 168, 240));
    auto area = getLocalBounds();
    auto header = viewBar ? viewBar->getLocalBounds() : area.removeFromTop (ConsoleLayout::toolbarHeight).reduced (0, 2);
    const bool spatial = room && room->isVisible();
    const bool stacked = viewBar && header.getHeight() >= ConsoleLayout::sideHeader;
    for (auto* tab : { &sourceView, &inputView, &spatialView, &outputView })
        tab->setVisible (! stacked && (tab != &spatialView || room != nullptr));
    outputCaption.setVisible (! viewBar && showingMixer() && header.getWidth() >= ConsoleLayout::tabWidth + 140);
    juce::Rectangle<int> navigation;
    if (stacked)
    {
        if (route->getBounds() == header) route->resized();
        else route->setBounds (header);
        if (showingMixer()) navigation = area.removeFromTop (ConsoleLayout::toolbarHeight).getIntersection (pageArea);
    }
    else
    {
        const auto tabsWidth = viewBar && header.getWidth() >= 440 ? 224 : viewBar ? juce::jlimit (4 * 64, ConsoleLayout::tabWidth, header.getWidth() * 3 / 8)
                                       : ConsoleLayout::tabWidth;
        auto tabs = header.removeFromLeft (tabsWidth);
        const auto tabHeight = juce::jmin (tabs.getHeight(), ConsoleLayout::toolbarControlHeight);
        tabs = tabs.withSizeKeepingCentre (tabs.getWidth(), tabHeight);
        if (viewBar && showingMixer() && header.getWidth() >= 222)
            navigation = header.removeFromRight (120);
        if (viewBar) route->setBounds (header.withTrimmedLeft (overview ? 6 : 16));
        else outputCaption.setBounds (header.removeFromRight (masterWidth));
        const int buttonWidth = tabs.getWidth() / (spatialView.isVisible() ? 4 : 3);
        for (auto* tab : { &sourceView, &inputView, &spatialView, &outputView })
            if (tab->isVisible())
                tab->setBounds (tabs.removeFromLeft (buttonWidth));
    }
    area.removeFromTop (juce::jmax (0, contentTop - area.getY()));
    const bool wasOverview = ! rowLabels.isEmpty();
    const bool modeChanged = overview != wasOverview;
    rowLabels = overview ? area.removeFromLeft (metrics.pixels ("gutterWidth", 56, 54, 88)).withTrimmedBottom (viewport.getScrollBarThickness())
                         : juce::Rectangle<int>();
    if (modeChanged) refreshMasterView();
    if (! overview) layoutGutter();
    if (! showingMixer()) layoutNavigation ({});
    if (spatial)
    {
        room->setBounds (area);
        return;
    }
    // Source and Input own the whole stage. Only the output bank reserves a pinned strip.
    const int height = juce::jmax (0, area.getHeight() - viewport.getScrollBarThickness());
    if (showingSource())
    {
        sourcePanel->setBounds (area.withHeight (height));
        return;
    }
    if (inputs->isVisible())
    {
        const int width = juce::jmax (area.getWidth(), inputs->requiredWidth (area.getWidth(), height));
        viewport.setBounds (area);
        bank.setSize (width, height);
        viewport.setWantsKeyboardFocus (width > area.getWidth());
        inputs->setBounds (bank.getLocalBounds());
        return;
    }

    auto masterArea = area.removeFromRight (masterWidth);
    area.removeFromRight (masterGap);
    const int available = area.getWidth();
    // Distribute rounding pixels across a page so first and last columns
    // are never clipped. Separate user buses when the bank fits in one page.
    const int span = juce::jmax (available, overview ? 56 : 65) + gap;
    const int columns = juce::jmax (1, juce::jmin (count, span / (minStrip + gap)));
    const int speakerCount = getChannelCount (layout);
    const int cluster = overview && columns == count && count > speakerCount && span >= columns * (minStrip + gap) + 8 ? 8 : 0;
    const auto oldWidth = stripWidth;
    stripWidth = (span - cluster) / columns - gap;
    const bool relayout = modeChanged || stripWidth != oldWidth || masterWidth != oldMaster;
    const auto place = [relayout] (ConsoleStripComponent& strip, juce::Rectangle<int> bounds)
    {
        // JUCE calls resized() only for size changes. Moving a pinned strip can still change its shared rows.
        const bool refreshRows = relayout && strip.getLocalBounds() == bounds.withZeroOrigin();
        strip.setBounds (bounds);
        if (refreshRows) strip.resized();
    };
    place (*master, masterArea.withHeight (height));
    const auto edge = [span, cluster, columns] (int index) { return index * (span - cluster) / columns; };
    const int width = juce::jmax (available, edge (count) + cluster - gap);
    const bool resizedBank = viewport.getWidth() != available || width != bank.getWidth() || columns != pageSize;
    // Anchor a resized bank to the first visible channel, not its former
    // pixel offset. Reopening the inspector must keep full strips in view.
    int first = 0;
    if (resizedBank && count > columns)
        while (first < count - columns && strips[static_cast<size_t> (first)]->getBounds().getCentreX() < viewport.getViewPositionX())
            ++first;
    pageSize = columns;
    viewport.setBounds (area);
    bank.setSize (width, height);
    viewport.setWantsKeyboardFocus (false);
    for (int index = 0; index < count; ++index)
    {
        const auto start = edge (index);
        place (*strips[static_cast<size_t> (index)], { start + (index >= speakerCount ? cluster : 0), 0,
                                                      edge (index + 1) - start - gap, height });
    }
    layoutGutter();
    layoutNavigation (navigation);
    if (resizedBank) viewport.setViewPosition (edge (first), 0);
    if (resizedBank || modeChanged) revealSelection();
    updatePage();
}

void ConsoleMixerComponent::paint (juce::Graphics& g)
{
    auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    if (! skin) return;
    SkinRenderContext ctx;
    ctx.bounds = ctx.contentBounds = getLocalBounds().toFloat();
    skin->drawCustomComponent (g, *this, mixerTarget, ctx);
    if (rowLabels.isEmpty()) return;
    const ConsolePalette p (*this);
    const auto& state = controller.getConsoleState();
    const ConsoleLayout::StripRows rows (rowLabels, state, loudness, vu, speakerMap.isVisible(), insertTiles, stripWidth, masterWidth, layout,
                                         ConsoleLayout::StripMetrics (*this));
    const auto font = skin->fontForTokens (*this, mixerTarget, "fonts.workspaceControl", "metrics.textSecondary", g.getCurrentFont());
    g.setFont (font);
    const float x = static_cast<float> (rowLabels.getX()) + 5.5f;
    int lineStart = 0;
    const auto label = [&] (juce::Rectangle<int> bounds, const juce::String& caption, bool hasButton = false)
    {
        if (bounds.isEmpty()) return;
        if (hasButton) bounds.removeFromLeft (18);
        if (drawMixerPart (g, *this, "bank.label", SkinRenderTarget::label, bounds.toFloat(), caption, {}, 0, caption)) return;
        const auto y = bounds.getCentreY();
        const int gap = hasButton ? 9 : 3;
        if (lineStart > 0)
        {
            g.setColour (p.tick);
            g.drawVerticalLine (rowLabels.getX() + 5, static_cast<float> (lineStart), static_cast<float> (y - gap));
        }
        lineStart = y + gap;
        g.setColour (p.ink3);
        if (!hasButton)
        {
            g.drawEllipse (x - 3.f, static_cast<float> (y) - 3.f, 6.f, 6.f, 1.1f);
            bounds.removeFromLeft (14);
        }
        g.drawFittedText (caption, bounds, juce::Justification::centredLeft, 1);
    };
    label (rows.pre, I18n::tr ("studio.consolePreampShort"));
    if (!rows.inserts.isEmpty()) label (rows.inserts.withHeight (rows.slotHeight + 2), I18n::tr ("studio.inserts"), true);
    label (rows.eq, "EQ");
    if (rows.sendSlotHeight > 0) label (rows.sends.withHeight (rows.sendSlotHeight), I18n::tr ("studio.sends"));
    else label (rows.sends, "LUFS");
    label (rows.vu, "VU");
    if (!rows.fader.isEmpty()) label (rows.fader.withHeight (28), I18n::tr ("studio.fader"));
    label (rows.values, I18n::tr ("studio.consoleLevel"));
    label (rows.output, I18n::tr ("studio.consoleOutput"));
    if (! strips.empty() && strips.front()->showSharedScale())
    {
        const auto meter = strips.front()->overviewMeter();
        const auto column = juce::Rectangle<int> (rowLabels.getRight() - 31, rowLabels.getY() + meter.getY(), 26, meter.getHeight());
        const auto ticks = skin->fontForTokens (*this, mixerTarget, "fonts.workspaceControl", "metrics.textCaption", font);
        ConsoleStripComponent::drawOverviewScale (g, column, ticks, ink ("colors.console.meterScale", p.ink), true);
    }
}

juce::PopupMenu ConsoleMixerComponent::audioTrackMenu()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    const auto info = controller.getAudioPresentation();
    const auto loaded = controller.getLoadedTrackId();
    int number = 0;
    for (const auto& stream : info.tracks)
    {
        auto name = audioTrackName (stream, ++number);
        if (stream.isDefault) name += I18n::tr ("studio.default");
        menu.addItem (name, true, stream.index == info.selectedStream,
            [safe = juce::Component::SafePointer<ConsoleMixerComponent> (this), loaded, index = stream.index]
            {
                if (! safe || safe->controller.getLoadedTrackId() != loaded) return;
                const auto current = safe->controller.getAudioPresentation();
                if (current.selectedStream == index) return;
                auto choice = current.selection;
                choice.stream = index;
                if (choice.mode == ObjectAudio::DecodeMode::objects) choice.mode = ObjectAudio::DecodeMode::automatic;
                safe->changed (safe->controller.setAudioPresentation (choice));
            });
    }
    return menu;
}

void ConsoleMixerComponent::showAddMenu (juce::Component& anchor)
{
    juce::PopupMenu menu;
    int n = 1;
    for (const auto& label : {I18n::tr ("studio.group"), I18n::tr ("studio.aux")})
    {
        juce::PopupMenu formats;
        for (const auto format : ConsoleLayout::busFormats)
            formats.addItem (n++, ConsoleLayout::busFormatName (format, layout));
        menu.addSubMenu (label, formats);
    }
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options ().withTargetComponent (&anchor),
                        [safe = juce::Component::SafePointer<ConsoleMixerComponent> (this)] (int choice)
                        {
                            if (!safe || choice < 1 || choice > 6)
                                return;
                            const auto format =
                                ConsoleLayout::busFormats[static_cast<size_t> ((choice - 1) % 3)];
                            const auto id = safe->controller.createVirtualChannel (
                                choice > 3 ? ConsoleBusRole::aux : ConsoleBusRole::group, format);
                            if (id.isEmpty ())
                                safe->changed (juce::Result::fail (safe->controller.getLastStatusMessage ()));
                            else
                            {
                                if (safe->onSelect)
                                    safe->onSelect (id, Section::none);
                                if (safe->onChanged)
                                    safe->onChanged ();
                            }
                        });
}

void ConsoleMixerComponent::revealInsert (const ConsoleChannelId& channel, int slotId)
{
    if (channel == master->id) return master->revealInsert (slotId);
    for (auto& strip : strips)
        if (strip->id == channel) return strip->revealInsert (slotId);
}

void ConsoleMixerComponent::setMasterSpeakerView (OutputStageComponent::SpeakerView view)
{
    showSpeakerMeters = view != OutputStageComponent::SpeakerView::standard;
    grouped = view == OutputStageComponent::SpeakerView::grouped;
    refreshMasterView();
    master->resized();
    for (auto& strip : strips) strip->resized();
    layoutGutter();
    repaint();
}

juce::PopupMenu ConsoleMixerComponent::channelResetMenu (const ConsoleChannelId& id)
{
    using Part = PlayerController::ChannelReset;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    const auto* channel = controller.getConsoleState().findChannel (id);
    if (! channel) return menu;
    const auto add = [&] (Part part, const juce::String& label, const juce::String& confirmation = {})
    {
        ResetMenu::add (menu, label, controller.canResetChannel (id, part),
            [safe = juce::Component::SafePointer<ConsoleMixerComponent> (this), id, part,
             revision = controller.getEffectChainRevision()]
            {
                if (! safe) return;
                if (part == Part::inserts && revision != safe->controller.getEffectChainRevision())
                {
                    safe->changed (juce::Result::fail (I18n::tr ("studio.thePlugInChainChangedReviewThe")));
                    return;
                }
                safe->changed (safe->controller.resetChannel (id, part));
            }, confirmation);
    };
    add (Part::strip, I18n::tr ("studio.resetStripEq"));
    add (Part::equalizer, I18n::tr ("studio.resetEqOnly"));
    if (channel->kind != ConsoleChannelKind::master)
        add (Part::routing, I18n::tr ("studio.resetRouting"), I18n::format ("studio.resetRoute", {{ "name", consoleChannelDisplayName (*channel) }}));
    const auto count = channel->inserts.size();
    add (Part::inserts, I18n::tr ("studio.clearInserts"),
         I18n::format (count == 1 ? "studio.removeOneInsert" : "studio.removeInserts",
                       {{ "count", juce::String (count) }, { "name", consoleChannelDisplayName (*channel) }}));
    return menu;
}

void ConsoleMixerComponent::showRacksMenu (juce::Component& anchor)
{
    const auto& s = controller.getConsoleState ();
    juce::PopupMenu menu;
    const auto* skin = dynamic_cast<JuceSkinAdapter*> (&getLookAndFeel());
    const bool overview = skin && skin->hasSlotStyle (*this, mixerTarget, "master.levels");
    if (overview)
    {
        menu.addSectionHeader (I18n::tr ("studio.inserts"));
        menu.addItem (7, I18n::tr ("studio.consoleNames"), true, s.showInsertsRack && ! insertTiles);
        menu.addItem (8, I18n::tr ("studio.consoleIcons"), true, s.showInsertsRack && insertTiles);
        menu.addSectionHeader (I18n::tr ("studio.consoleShowInStrips"));
    }
    menu.addItem (1, I18n::tr ("studio.preamp"), true, s.showPreRack);
    menu.addItem (3, I18n::tr ("studio.inserts"), true, s.showInsertsRack);
    menu.addItem (2, I18n::tr ("studio.eqThumbnail"), true, s.showEqMiniRack);
    menu.addItem (4, I18n::tr ("studio.sends"), true, s.showSendsRack);
    menu.addItem (5, I18n::tr ("studio.outputRouting"), true, s.showRoutingRack);
    menu.addSeparator();
    if (overview) menu.addItem (9, I18n::tr ("studio.consoleNarrow"), true, narrowStrips);
    SkinMenu::show (std::move (menu),
        juce::PopupMenu::Options ().withTargetComponent (&anchor),
        [safe = juce::Component::SafePointer<ConsoleMixerComponent> (this)] (int item)
        {
            if (! safe || item <= 0) return;
            if (item == 7 || item == 8)
                return safe->setInsertTiles (item == 8);
            if (item == 9)
            {
                safe->narrowStrips = ! safe->narrowStrips;
                safe->resized();
                safe->repaint();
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
