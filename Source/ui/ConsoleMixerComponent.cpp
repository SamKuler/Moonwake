#include "ConsoleMixerComponent.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"
#include "ConsoleChannelName.h"
#include "ConsoleActions.h"
#include "ui/SkinMenu.h"
#include "ConsoleLayout.h"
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
            else description = I18n::tr ("studio.waitingForInput");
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
            ch.peak.setText (db <= -60.0f ? juce::String::fromUTF8 ("−∞") : juce::String (db, 1),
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
                g.setColour (colour);
                g.fillEllipse (ch->object->dot.toFloat());
                g.setColour (style.ink.withMultipliedAlpha (.12f));
                g.fillRect (ch->meter);
                g.setColour (ch->db > 0 ? style.clip : colour);
                g.fillRect (ch->meter.withWidth (juce::roundToInt (ch->meter.getWidth() * ctx.normalisedValue)));
                continue;
            }
            if (ch->meter.isEmpty()) continue;
            ConsoleStripComponent::drawMeterScale (g, ch->meter, ch->ticks, style.title, style.ink,
                                                   ch->rail.getWidth() < 90, false);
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
        const int width = juce::jmin (maxRail, body.getWidth() / juce::jmax (split, count - split));
        const bool showRoles = speakers.getFirst()->role != speakers.getLast()->role;
        const int rowHeight = juce::jmin (body.getHeight() / rows, maxRowHeight);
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
                auto group = area.removeFromLeft (groupWidth).reduced (ConsoleLayout::rackPadding, 0);
                for (int j = first; j < i; ++j)
                {
                    auto& ch = *speakers[j];
                    ch.heading = j == first ? heading.removeFromLeft (groupWidth) : Rect {};
                    ch.rail = group.removeFromLeft (group.getWidth() / (i - j)).withTrimmedRight (1);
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
                g.drawText (name, column.withY (ch.heading.getY()).withHeight (ch.heading.getHeight()),
                            juce::Justification::centred);
            };
            label (I18n::tr ("studio.object"), ch.name.getBounds().withLeft (ch.object->dot.getX()));
            label (I18n::tr ("studio.peak"), ch.meter);
            label ("dBFS", ch.peak.getBounds());
            for (size_t i = 0; i < axisNames.size(); ++i)
                label (axisNames[i], ch.object->axes[i].getBounds());
            return;
        }
        const juce::String titles[] { I18n::tr ("studio.front"), I18n::tr ("studio.surround"), I18n::tr ("studio.height"), "LFE" };
        g.drawFittedText (titles[static_cast<size_t> (ch.role)], ch.heading, juce::Justification::centred, 1);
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
    static constexpr int minRail = 60, maxRail = 112, minRowHeight = 152, maxRowHeight = 448;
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
            setExpanded (! expanded);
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
                setExpanded (expanded);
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
        for (auto* label : { &trackName, &videoName, &offset, &state })
            skin.applySlotStyle (*label, owner, mixerTarget, "strip.gain");
        for (auto* label : { &decodeStatus, &speed, &caption })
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
        area = area.withSizeKeepingCentre (juce::jmin (area.getWidth(), 688), area.getHeight());
        const bool hasVideo = video.key.isNotEmpty();
        const bool narrow = area.getWidth() < 510;
        const bool timing = hasVideo && timingButton.getToggleState();
        // Plan for all available controls once. Disclosure only reveals content below its trigger.
        const int rows = 1 + (track.isVisible() ? 1 : 0) + (automatic.isVisible() ? 1 : 0) + (hasVideo ? 2 : 0);
        const int editorHeight = narrow ? 158 : 152;
        const int freeHeight = getHeight() - editorHeight;
        const int intro = track.isVisible() ? 0 : juce::jlimit (48, 116, freeHeight / (rows + 1));
        const int sectionHeight = juce::jlimit (24, 72, (freeHeight - intro) / rows);
        const int spare = freeHeight - intro - rows * sectionHeight;
        area.removeFromTop (juce::jmax (0, spare / 3));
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
            const auto font = trackName.getFont();
            trackName.setBounds (identity.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (font, trackName.getText()) + 8));
        }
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

        auto effects = section (effectsTitle);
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
        area = area.withSizeKeepingCentre (juce::jmin (640, area.getWidth()), juce::jmin (240, area.getHeight()));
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
        const int diameter = juce::jmin (116, area.getWidth(), area.getHeight());
        trim.setBounds (area.withSizeKeepingCentre (diameter, diameter));
        drawing = illustration.withSizeKeepingCentre (illustration.getWidth(), diameter * 4 / 5).toFloat();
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
        const auto type = text ? text->font : state.getFont();
        g.setFont (type);
        const auto section = [&] (juce::Rectangle<int> title, const juce::String& name)
        {
            if (title != trackTitle)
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
                g.drawImage (cover, square, juce::RectanglePlacement::centred | juce::RectanglePlacement::fillDestination);
            else if (const auto icon = PlayerComponentCatalog::fallbackIconPath ("song"))
            {
                g.setColour (ink.withMultipliedAlpha (.055f));
                g.fillRoundedRectangle (square, 4.f);
                g.setColour (ink.withMultipliedAlpha (.55f));
                const auto scale = square.getWidth() / 48.f;
                g.strokePath (*icon, juce::PathStrokeType (1.45f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                              juce::AffineTransform::scale (scale).translated (square.getX() + scale * 12, square.getY() + scale * 12));
            }
            g.setColour (ink);
            g.setFont (type.withHeight (juce::jmin (type.getHeight() * 1.6f, static_cast<float> (trackTitle.getHeight()))));
            g.drawText (sourceName.isNotEmpty() ? sourceName : I18n::tr ("studio.audioSource"), trackTitle, juce::Justification::centredLeft);
            g.setFont (type);
        }
        if (automatic.isVisible()) section (decodingTitle, I18n::tr ("studio.decoding"));
        if (video.key.isNotEmpty())
        {
            section (videoTitle, video.embedded ? I18n::tr ("studio.movie") : I18n::tr ("studio.linkedVideo"));
            if (timingButton.getToggleState()) section (syncTitle, I18n::tr ("studio.videoTiming"));
        }
        section (effectsTitle, I18n::tr ("studio.playbackMode"));
        if (! expanded) return;
        drawSourceDeck (g, drawing, last->selected == SourceDeck::vinyl, ink.withMultipliedAlpha (.82f),
                        last->enabled && power.isEnabled() ? accent : ink.withMultipliedAlpha (.5f));
        g.setFont (type.withHeight (juce::jmin (type.getHeight() * 1.4f, static_cast<float> (ratio.getHeight()) * .82f)));
        g.setColour (ink);
        g.drawText (multiplier, ratio, juce::Justification::centred);
        g.setColour (ink.withMultipliedAlpha (trim.isEnabled() ? 1.f : .6f));
        g.drawText (amount, amountBounds, juce::Justification::centred);
    }

private:
    void setExpanded (bool show)
    {
        expanded = show;
        disclosure.setButtonText (show ? I18n::tr ("studio.done") : I18n::tr ("studio.adjust"));
        disclosure.setTitle (show ? I18n::tr ("studio.closePlaybackModeControls") : I18n::tr ("studio.adjustPlaybackMode"));
        disclosure.setToggleState (show, juce::dontSendNotification);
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
    bool loading = false, renderingObjects = false, expanded = false;
    juce::TextButton power, vinyl, tape, normal { juce::String::fromUTF8 ("33⅓ RPM") },
                     fast { "45 RPM" }, lock, reset, disclosure { I18n::tr ("studio.adjust") };
    juce::Label state, speed, caption;
    juce::String multiplier, amount, sourceName;
    juce::Image cover;
    juce::Rectangle<int> artworkBounds;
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

// The route shares the Studio view bar. Opening a stage navigates without
// changing the decoder, renderer, mix layout or playback position.
class ConsoleMixerComponent::Route final : public juce::Component
{
    class Step final : public juce::TextButton
    {
    public:
        void setCaption (const SignalPath::Caption& next, const juce::String& action)
        {
            caption = next;
            const auto description = caption.name + (caption.detail.isEmpty() ? juce::String() : " / " + caption.detail);
            setTitle (action + ", " + description);
            setTooltip (description + "\n" + action);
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
        return monitor.isVisible() ? &path : nullptr;
    }

    void resized() override
    {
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
                const auto x = static_cast<float> (step->getX() + right) * .5f;
                if (step == &input)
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
    void openSpatial (bool monitoring)
    {
        if (! owner.room) return;
        if (! owner.room->isVisible()) owner.spatialView.onClick();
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
}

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
        route->applySkin (*skin);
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

bool ConsoleMixerComponent::showingMixer() const noexcept
{
    return bankView == Bank::output && ! (room && room->isVisible());
}

void ConsoleMixerComponent::setViewBar (juce::Component& host)
{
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
    const bool spatial = room && room->isVisible();
    sourceView.setToggleState (showingSource(), juce::dontSendNotification);
    inputView.setToggleState (! spatial && bankView == Bank::input, juce::dontSendNotification);
    spatialView.setToggleState (spatial, juce::dontSendNotification);
    outputView.setToggleState (! spatial && bankView == Bank::output, juce::dontSendNotification);
    sourcePanel->setVisible (showingSource());
    if (showingSource()) refreshSourceEffects();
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
    inputs->update (controller.getSourceMonitor(), controller.hasObjectPresentation());
}

void ConsoleMixerComponent::refreshMeters ()
{
    if (master->isVisible()) master->refreshMeter ();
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
    constexpr int gap = 1;
    constexpr int minStrip = 65, masterGap = 8;
    // The inspector can move between the side and bottom when the mix changes.
    // Size Master from the window; only the channel bank should absorb overflow.
    const int masterWidth = juce::jmin (getWidth() * 2 / 5,
        juce::jlimit (168, 210, getTopLevelComponent()->getWidth() / 6));
    auto area = getLocalBounds();
    auto header = viewBar ? viewBar->getLocalBounds() : area.removeFromTop (ConsoleLayout::toolbarHeight).reduced (0, 2);
    // Size the tabs from the host, independent of which route stages are active.
    const auto tabsWidth = viewBar ? juce::jlimit (4 * 64, ConsoleLayout::tabWidth, header.getWidth() * 3 / 8)
                                   : ConsoleLayout::tabWidth;
    auto tabs = header.removeFromLeft (tabsWidth);
    const auto tabHeight = juce::jmin (tabs.getHeight(), ConsoleLayout::toolbarHeight - 4);
    tabs = tabs.withSizeKeepingCentre (tabs.getWidth(), tabHeight);
    const bool spatial = room && room->isVisible();
    outputCaption.setVisible (! viewBar && ! spatial && header.getWidth() >= 140);
    if (viewBar) route->setBounds (header.withTrimmedLeft (16));
    else outputCaption.setBounds (header.removeFromRight (masterWidth));
    const int tabCount = spatialView.isVisible() ? 4 : 3;
    const int buttonWidth = tabs.getWidth() / tabCount;
    for (auto* tab : { &sourceView, &inputView, &spatialView, &outputView })
        if (tab->isVisible())
            tab->setBounds (tabs.removeFromLeft (buttonWidth));
    if (spatial)
    {
        if (! room->expanded()) room->setBounds (getLocalBounds());
        return;
    }
    const int minimum = showingSource() ? 300 : InputBank::tabsWidth;
    const bool showMaster = showingMixer() || area.getWidth() - masterWidth - masterGap >= minimum;
    master->setVisible (showMaster);
    if (! showMaster) outputCaption.setVisible (false);
    auto masterArea = area.removeFromRight (showMaster ? masterWidth : 0);
    if (showMaster) area.removeFromRight (masterGap);
    // Reserve the same scrollbar gutter at the foot of every strip.
    const int height = juce::jmax (0, area.getHeight() - viewport.getScrollBarThickness());
    if (showMaster) master->setBounds (masterArea.withHeight (height));
    if (showingSource())
    {
        sourcePanel->setBounds (area.withHeight (height));
        return;
    }
    const int available = area.getWidth();
    // Spread the spare pixels across a whole page of strips. The first and
    // last pages then both end at a channel boundary beside Master.
    const int span = juce::jmax (available, minStrip) + gap;
    const int columns = juce::jmax (1, juce::jmin (count, span / (minStrip + gap)));
    const auto edge = [span, columns] (int index) { return index * span / columns; };
    const int width = juce::jmax (available, inputs->isVisible() ? inputs->requiredWidth (available, area.getHeight())
                                                               : edge (count) - gap);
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
        const auto start = edge (index);
        strips[static_cast<size_t> (index)]->setBounds (start, 0, edge (index + 1) - start - gap, height);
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
        for (const auto& format : {I18n::tr ("studio.mono"), I18n::tr ("studio.stereo"), I18n::tr ("studio.followMixLayout")})
            formats.addItem (n++, format);
        menu.addSubMenu (label, formats);
    }
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options ().withTargetComponent (&anchor),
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
    menu.addItem (6, I18n::tr ("studio.showAllControls"), true, detailedRacks);
    menu.addSeparator();
    const std::array<bool, 5> shown{s.showPreRack, s.showEqMiniRack, s.showInsertsRack, s.showSendsRack,
                                    s.showRoutingRack};
    int index = 0;
    for (const auto& label : {I18n::tr ("studio.preamp"), I18n::tr ("studio.eqThumbnail"), I18n::tr ("studio.inserts"), I18n::tr ("studio.sends"), I18n::tr ("studio.outputRouting")})
    {
        menu.addItem (index + 1, label, true, shown[static_cast<size_t> (index)]);
        ++index;
    }
    SkinMenu::show (std::move (menu),
        juce::PopupMenu::Options ().withTargetComponent (&anchor),
        [safe = juce::Component::SafePointer<ConsoleMixerComponent> (this)] (int item)
        {
            if (! safe || item <= 0) return;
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
