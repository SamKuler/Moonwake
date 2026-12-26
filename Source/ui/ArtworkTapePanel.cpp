#include "ArtworkScene.h"

namespace
{
using Part = ArtworkScene::Part;
using Point = juce::Point<float>;
using Rect = juce::Rectangle<float>;
using Region = juce::Rectangle<int>;

Point position (const juce::var& pair)
{
    return { static_cast<float> (pair[0]), static_cast<float> (pair[1]) };
}

Region region (const juce::var& values)
{
    return { values[0], values[1], values[2], values[3] };
}

void light (juce::Graphics& g, Point centre, float diameter, std::optional<juce::Colour> tint)
{
    const auto colour = tint.value_or (juce::Colour (0xffffaa4b));
    g.setGradientFill ({ colour.withMultipliedAlpha (.55f), centre, colour.withAlpha (0.0f),
                         centre.translated (diameter * 1.6f, 0), true });
    g.fillEllipse (Rect (diameter * 3.2f, diameter * 3.2f).withCentre (centre));
    g.setColour (tint.value_or (juce::Colour (0xffffd494)));
    g.fillEllipse (Rect (diameter, diameter).withCentre (centre));
}

void needle (juce::Graphics& g, Point pivot, float ratio, juce::Colour tint)
{
    const auto angle = juce::degreesToRadians (-55.0f + 72.212f * juce::jlimit (0.0f, 1.41254f, ratio));
    const auto tip = pivot.getPointOnCircumference (76, angle);
    g.setColour (juce::Colour (0x3b382312));
    g.drawLine ({ pivot.translated (1.5f, 0), tip.translated (1.5f, 2) }, 1.9f);
    g.setColour (tint);
    g.drawLine ({ pivot, tip }, 1.6f);
}
}

void ArtworkScene::drawPhysicalPanel (juce::Graphics& g, const TapeMachineArtwork::ControlPanel& face,
                                      const TapeMachineArtwork::Frame& frame, Point levels,
                                      juce::AffineTransform controls)
{
    const auto& layout = face.layout;
    const int scale = layout["scale"], overlap = layout["overlap"];
    const auto draw = [&] (Region destination, juce::Point<int> offset)
    {
        const auto source = destination.translated (offset.x, offset.y) * scale;
        g.setOpacity (1);
        g.drawImage (face.atlas, destination.getX(), destination.getY(), destination.getWidth(), destination.getHeight(),
                     source.getX(), source.getY(), source.getWidth(), source.getHeight());
    };
    const int width = layout["width"], height = layout["height"];
    draw ({ 0, -overlap, width, height + overlap }, { 0, overlap });
    const auto styledPanel = drawLayer (g, { "tape.panel", "panel", Part::none, frame.progress, frame.playing },
                                        Region (width, height).toFloat());

    auto display = region (layout["screen"]).toFloat();
    if (geometry.sleeve.isEmpty() && cover.isValid())
    {
        drawTapeThumbnail (g, display.removeFromLeft (display.getHeight()), controls);
        display.removeFromLeft (7);
    }
    geometry.ruler = drawTapeDisplay (g, display, frame, true).transformedBy (controls);

    // The render contains the neutral instrument. Each patch includes the key's
    // own contact shadow and stops on the fixed metal between neighbouring keys.
    const auto key = [&] (const char* name, Part part, bool alternate, bool enabled, bool selected)
    {
        const auto centre = position (layout[name]);
        const bool round = part == Part::shuffle || part == Part::repeat || part == Part::queue || part == Part::processing;
        const auto pressed = panel.pressed == part && panel.hover == part;
        const auto pose = (alternate ? 2 : 0) + (pressed ? 1 : 0);
        const auto cap = (round ? Rect (35, 35) : Rect (65, 44)).withCentre (centre);
        const auto* icon = part == Part::processing ? "power" : part == Part::repeat && alternate ? "repeatOne" : name;
        const bool custom = drawTapeButton (g, cap, part, icon, enabled, selected,
                                            materials.tapeIndicator.value_or (juce::Colour (0xffffd494)), true);
        if (! custom && (styledPanel || pose != 0))
            draw (region (layout["cuts"][name]), position (layout["keys"][pose]).roundToInt());
        if (! custom && (! enabled || panel.hover == part))
        {
            g.setColour (juce::Colour (! enabled ? 0x79000000 : pressed ? 0x20000000 : 0x1effffff));
            if (round) g.fillEllipse (cap);
            else g.fillRoundedRectangle (cap, 2);
        }
        return Rect (round ? 50.0f : 74.0f, 54).withCentre (centre).transformedBy (controls);
    };
    geometry.previous = key ("previous", Part::previous, false, true, false);
    geometry.play = key ("play", Part::play, frame.playing, true, frame.playing);
    geometry.next = key ("next", Part::next, false, true, false);
    geometry.shuffle = key ("shuffle", Part::shuffle, false, panel.canShuffle, panel.shuffled);
    geometry.repeat = key ("repeat", Part::repeat, panel.repeatOne, panel.canRepeat, panel.repeating);
    if (panel.systemSource) geometry.processing = key ("queue", Part::processing, true, panel.canOpen, panel.processing);
    else geometry.queue = key ("queue", Part::queue, false, panel.canOpen, panel.queueOpen);

    const auto pilot = Rect (16, 2.6f).withCentre (position (layout["play"]).translated (0, 15));
    if (! drawLayer (g, { "tape.indicator", "play", Part::none, frame.engagement, frame.playing }, pilot) && frame.playing)
    {
        g.setColour (materials.tapeIndicator.value_or (juce::Colour (0xffbaf9cd)));
        g.fillRoundedRectangle (pilot, 1);
    }
    const auto indicator = [&] (const char* name, Point centre, float diameter, bool active)
    {
        if (! drawLayer (g, { "tape.indicator", name, Part::none, active ? 1. : 0., active },
                         Rect (diameter, diameter).withCentre (centre)) && active)
            light (g, centre, diameter, materials.tapeIndicator);
    };
    indicator ("shuffle", { position (layout["shuffle"]).x, 119 }, 4.5f, panel.shuffled);
    indicator ("repeat", { position (layout["repeat"]).x, 119 }, 4.5f, panel.repeating);
    indicator (panel.systemSource ? "power" : "queue", { position (layout["queue"]).x, 119 },
               4.5f, panel.systemSource ? panel.processing : panel.queueOpen);

    const auto lever = region (layout["leverCut"]);
    const int detent = 2 - panel.reference;
    if (! drawLayer (g, { "tape.control", "reference", Part::reference, .5 * panel.reference }, lever.toFloat())
        && (styledPanel || detent != 0))
        draw (lever, position (layout["lever"][detent]).roundToInt());
    indicator ("reference", position (layout["detents"][detent]), 3.6f, panel.canCalibrate);
    geometry.reference = lever.toFloat().transformedBy (controls);

    const auto centre = position (layout["volume"]);
    const auto angle = juce::degreesToRadians (264 * panel.gain - 132);
    drawLayer (g, { "tape.control", "volume", Part::volume, panel.gain }, Rect (76, 76).withCentre (centre));
    g.setColour (juce::Colour (0xff25272b));
    g.drawLine ({ centre.getPointOnCircumference (15, angle), centre.getPointOnCircumference (34, angle) }, 3.1f);
    geometry.volume = Rect (94, 94).withCentre (centre).transformedBy (controls);
    const auto tint = materials.tapeNeedle.value_or (juce::Colour (0xff241d17));
    needle (g, position (layout["L"]), levels.x, tint);
    needle (g, position (layout["R"]), levels.y, tint);
}
