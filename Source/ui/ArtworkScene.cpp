#include "ArtworkScene.h"
#include "VinylArm.h"
#include "MoonwakeArtworkResources.h"
#include "skin/PlayerComponentCatalog.h"
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <cmath>

namespace
{
using Rect = juce::Rectangle<float>;
using Point = juce::Point<float>;
using Transform = juce::AffineTransform;
constexpr float deckHeight = 1000 / 1.96f - 140;
constexpr float flatPanelHeight = 176;
constexpr float flatTapeAspect = 1000 / (deckHeight + flatPanelHeight);
constexpr float physicalTapeAspect = 1000 / (deckHeight + TapeMachineArtwork::panelHeight);
constexpr float pi = juce::MathConstants<float>::pi;

Rect centred (Point centre, float extent)
{
    return Rect (extent, extent).withCentre (centre);
}

Rect fit (Rect bounds, float aspect)
{
    const auto w = std::min (bounds.getWidth(), bounds.getHeight() * aspect);
    return bounds.withSizeKeepingCentre (w, w / aspect);
}

void shadow (juce::Graphics& g, Rect bounds, float depth)
{
    // Two soft contact shadows follow the support surface at any render scale.
    const auto cast = [&] (float opacity, float radius, float offset)
    {
        const auto blur = juce::jmax (1, juce::roundToInt (depth * radius));
        juce::DropShadow (juce::Colours::black.withAlpha (opacity), blur, { 0, juce::roundToInt (depth * offset) })
            .drawForRectangle (g, bounds.toNearestInt());
    };
    cast (.20f, 1.45f, .67f);
    cast (.25f, .55f, .31f);
}

void turn (juce::Graphics& g, const juce::Image& image, Point centre, float radius, float angle, float squash = 1)
{
    const auto half = static_cast<float> (image.getWidth()) * 0.5f;
    g.setOpacity (1);
    g.drawImageTransformed (image, Transform::translation (-half, -half).scaled (radius / half)
        .rotated (angle).scaled (1, squash).translated (centre));
}

juce::Image printedLabel (juce::Colour stock, const juce::String& title, const juce::String& artist, bool tape, bool fast = false)
{
    juce::Image paper (juce::Image::ARGB, 512, 512, true);
    juce::Graphics g (paper);
    g.setColour (stock);
    juce::Path disc;
    disc.setUsingNonZeroWinding (false);
    disc.addEllipse (1, 1, 510, 510);
    if (tape) disc.addEllipse (98, 98, 316, 316);
    g.fillPath (disc);
    const auto ink = stock.contrasting();
    g.setColour (ink.withAlpha (0.72f));
    g.drawEllipse (12, 12, 488, 488, 2.6f);
    g.drawEllipse (20, 20, 472, 472, 1.4f);
    g.setColour (ink);
    const auto caption = title.isNotEmpty() ? title : juce::String ("Moonwake");
    if (tape)
    {
        g.drawEllipse (83, 83, 346, 346, 3);
        const auto arc = [&] (juce::String line, float size, bool top)
        {
            if (line.length() > 21) line = line.substring (0, 20) + juce::String::charToString (0x2026);
            const auto step = juce::jmin (0.20f, 2.45f / static_cast<float> (line.length()));
            g.setFont (juce::FontOptions (juce::jmin (size, step * 224), juce::Font::bold));
            for (int i = 0; i < line.length(); ++i)
            {
                juce::Graphics::ScopedSaveState save (g);
                const auto rad = (static_cast<float> (i) - 0.5f * static_cast<float> (line.length() - 1)) * step;
                g.addTransform (Transform::rotation (top ? rad : -rad, 256, 256));
                g.drawText (line.substring (i, i + 1), 232, top ? 29 : 431, 48, 52, juce::Justification::centred);
            }
        };
        arc (caption.toUpperCase(), 40, true);
        arc (artist.isNotEmpty() ? artist.toUpperCase() : juce::String ("STEREO"), 33, false);
        for (auto start : { 29, 436 })
        {
            g.fillRect (start, 237, 47, 13);
            g.fillRect (start, 257, 47, 6);
        }
    }
    else
    {
        g.setFont (juce::FontOptions (46.0f, juce::Font::bold));
        g.drawFittedText (caption, 89, 84, 334, 95, juce::Justification::centred, 2);
        g.setFont (juce::FontOptions (26.0f));
        g.drawFittedText (artist, 75, 178, 362, 34, juce::Justification::centred, 1);
        g.setFont (juce::FontOptions (36.0f, juce::Font::bold));
        g.drawText ("A", 52, 229, 75, 54, juce::Justification::centred);
        g.setFont (juce::FontOptions (21.0f));
        g.drawText (fast ? "45 RPM" : "33 RPM", 378, 229, 96, 54, juce::Justification::centred);
        g.drawText ("R E C O R D S", 125, 336, 262, 32, juce::Justification::centred);
        g.fillRect (160, 382, 192, 2);
        g.drawText ("MOONWAKE", 125, 388, 262, 36, juce::Justification::centred);
        g.fillRect (160, 429, 192, 2);
    }
    return paper;
}
}

void ArtworkScene::setSource (juce::String name, juce::Image image)
{
    if (cover == image && title == name) return;
    cover = std::move (image);
    thumbnail = {};
    title = std::move (name);
    accent.reset();
    reel = label = {};
}

bool ArtworkScene::setCredits (const juce::String& record, const juce::String& performer)
{
    if (album == record && artist == performer) return false;
    album = record;
    artist = performer;
    reel = label = {};
    return true;
}

juce::Colour ArtworkScene::colour()
{
    if (accent) return *accent;
    accent = juce::Colour (0xffdfc99f);
    if (cover.isNull()) return *accent;
    // Group by hue so opposite colours in a photograph do not average out to grey.
    const auto sample = cover.rescaled (20, 20, juce::Graphics::mediumResamplingQuality);
    struct Bin { float weight = 0; juce::Colour shade; };
    std::array<Bin, 13> bins;
    for (int y = 0; y < sample.getHeight(); ++y)
        for (int x = 0; x < sample.getWidth(); ++x)
        {
            const auto c = sample.getPixelAt (x, y);
            const auto saturation = c.getSaturation();
            auto& bin = bins[saturation < 0.15f ? 12 : static_cast<size_t> (juce::roundToInt (c.getHue() * 12)) % 12];
            const auto weight = c.getFloatAlpha() * (0.05f + c.getBrightness()) * (0.15f + saturation);
            if (weight <= 0) continue;
            bin.weight += weight;
            bin.shade = bin.shade.interpolatedWith (c.withAlpha (1.0f), weight / bin.weight);
        }
    const auto& best = *std::max_element (bins.begin(), bins.end(), [] (auto& a, auto& b) { return a.weight < b.weight; });
    if (best.weight > 0) accent = best.shade.withBrightness (std::clamp (best.shade.getBrightness(), 0.44f, 0.96f));
    return *accent;
}

const juce::Image& ArtworkScene::reelLabel()
{
    if (reel.isNull()) reel = printedLabel (colour(), album.isEmpty() ? title : album, artist, true);
    return reel;
}

void ArtworkScene::drawSleeve (juce::Graphics& g, Rect bounds, ArtworkStyle style, bool physical)
{
    juce::Graphics::ScopedSaveState save (g);
    const bool box = style != ArtworkStyle::vinyl;
    const auto side = std::min (bounds.getWidth(), bounds.getHeight()) * (physical ? (box ? .85f : .89f) : 1.f);
    if (side <= 0) return;
    const auto stock = colour();
    const auto caption = album.isEmpty() ? title : album;
    const auto area = Rect (side, side);
    bool back = false;
    float shade = 0;
    if (physical)
    {
        // Orthographic rigid box. The same three projected axes define the
        // printed faces, binding, exposed edges and pointer silhouette.
        const float yaw = sleevePose.x + (box ? .32f : .19f);
        const float pitch = sleevePose.y - .14f;
        const float roll = box ? -.102f : .055f;
        const auto sy = std::sin (yaw), cy = std::cos (yaw), sp = std::sin (pitch), cp = std::cos (pitch);
        const auto thickness = side * (box ? .079f : .025f);
        auto x = Point (cy, sy * sp).rotatedAboutOrigin (roll);
        auto y = Point (0, cp).rotatedAboutOrigin (roll);
        auto z = Point (sy, -cy * sp).rotatedAboutOrigin (roll);
        const auto span = [=] (float a, float b, float c)
        {
            return side * (std::abs (a) + std::abs (b)) + thickness * std::abs (c);
        };
        // A diagonal can exceed the face dimensions. Fit the whole solid while
        // retaining a constant drag distance for a half-turn.
        const auto scale = std::min ({ 1.0f, bounds.getWidth() / span (x.x, y.x, z.x),
                                           bounds.getHeight() / span (x.y, y.y, z.y) });
        x *= scale;
        y *= scale;
        z *= scale;
        const auto centre = bounds.getCentre();
        const auto face = [&] (Point normal, Point u, Point v, float w, float h)
        {
            const auto base = centre + normal - (u * w + v * h) * .5f;
            const Transform placement (u.x, v.x, base.x, u.y, v.y, base.y);
            juce::Path outline;
            outline.addRectangle (0.f, 0.f, w, h);
            geometry.sleeve.addPath (outline, placement);
            return placement;
        };
        geometry.sleeveSize = side;
        back = cy < 0;
        const auto sign = back ? -1.f : 1.f;
        const auto binding = sy > 0 ? 1.f : -1.f;
        const auto lip = sp < 0 ? 1.f : -1.f;
        const auto spine = face (x * (-binding * side * .5f), z * binding, y, thickness, side);
        const auto edge = face (y * (-lip * side * .5f), x, z * lip, side, thickness);
        const auto front = face (z * (sign * thickness * .5f), x * sign, y, side, side);
        const auto silhouette = geometry.sleeve.getBounds();
        {
            juce::Graphics::ScopedSaveState floor (g);
            g.addTransform (Transform::scale (silhouette.getWidth() * .55f, side * .055f)
                            .translated (centre.x, silhouette.getBottom() - .016f * side));
            g.setGradientFill ({ juce::Colours::black.withAlpha (.25f), {}, juce::Colours::transparentBlack,
                                 Point (1, 0), true });
            g.fillEllipse (-1, -1, 2, 2);
        }
        const auto drawEdge = [&] (Transform matrix, Rect strip, bool vertical)
        {
            if (std::abs (matrix.getDeterminant()) < .001f) return;
            juce::Graphics::ScopedSaveState part (g);
            g.addTransform (matrix);
            const auto base = stock.darker (vertical ? .75f : .22f);
            juce::ColourGradient paper (base.darker (.52f), {}, base, vertical ? strip.getTopRight() : strip.getBottomLeft(), false);
            paper.addColour (.14, base);
            paper.addColour (.85, base.brighter (.12f));
            g.setGradientFill (paper);
            g.fillRect (strip);
            if (vertical && box && binding > 0)
            {
                g.addTransform (Transform::rotation (pi / 2).translated (thickness, 0));
                g.setColour (base.contrasting().withAlpha (.88f));
                g.setFont (juce::FontOptions (.38f * thickness, juce::Font::bold));
                g.drawText (caption.toUpperCase(), Rect (side, thickness).reduced (side * .08f, 0), juce::Justification::centred);
            }
            else
            {
                g.setColour (base.darker (1.0f));
                if (vertical) g.fillRect (thickness * .52f, 0.f, .1f * thickness, side);
                else g.fillRect (0.f, thickness * .3f, side, .07f * thickness);
            }
        };
        drawEdge (spine, { thickness, side }, true);
        drawEdge (edge, { side, thickness }, false);
        if (std::abs (cy) * cp < .002f) return;
        g.addTransform (front);
        shade = .34f * (1 - std::abs (cy) * cp);
    }
    else
    {
        const auto target = centred (bounds.getCentre(), side);
        if (style == ArtworkStyle::tapeMachine) geometry.sleeve.addRectangle (target);
        g.addTransform (Transform::translation (target.getPosition()));
    }

    if (back)
    {
        const auto paper = stock.darker (.97f);
        const auto ink = paper.contrasting();
        g.setColour (paper);
        g.fillRect (area);
        const auto content = area.reduced (side * .087f);
        g.setColour (ink.withAlpha (.94f));
        g.setFont (juce::FontOptions (side * .085f, juce::Font::bold));
        g.drawFittedText (caption, content.withHeight (.21f * side).toNearestInt(), juce::Justification::topLeft, 2);
        g.setFont (juce::FontOptions (side * .039f));
        g.drawText (artist, content.translated (0, side * .22f).withHeight (side * .065f), juce::Justification::centredLeft);
        g.fillRect (content.translated (0, side * .32f).withHeight (side * .002f));
        for (int i = 0; i < 12; ++i)
        {
            const auto n = static_cast<float> (i);
            const auto r = side * (.101f + n * .0067f);
            g.setColour (ink.withAlpha (.16f + n * .014f));
            g.drawEllipse (centred (area.getRelativePoint (.72f, .64f), r * 2), side * .0016f);
        }
        g.setColour (ink.withAlpha (.8f));
        g.setFont (juce::FontOptions (side * .024f, juce::Font::bold));
        g.drawText ("M O O N W A K E", content.withTrimmedTop (content.getHeight() - side * .035f), juce::Justification::centredLeft);
    }
    else if (cover.isValid())
    {
        if (cover.getWidth() != cover.getHeight())
        {
            g.setColour (stock.darker (.68f));
            g.fillRect (area);
        }
        g.setOpacity (1);
        g.drawImage (cover, area, juce::RectanglePlacement::centred);
    }
    else
    {
        g.setColour (stock.darker (.88f));
        g.fillRect (area);
        g.setColour (stock.darker (.88f).contrasting());
        g.setFont (juce::FontOptions (side * .065f, juce::Font::bold));
        g.drawFittedText (title.isEmpty() ? "Moonwake" : title, area.reduced (side * .08f).toNearestInt(),
                          juce::Justification::centred, 3);
    }
    if (physical)
    {
        g.setGradientFill ({ juce::Colours::white.withAlpha (.095f), area.getTopLeft(),
                             juce::Colours::black.withAlpha (.04f + shade), area.getBottomRight(), false });
        g.fillRect (area);
        g.setColour (juce::Colours::black.withAlpha (.23f));
        g.fillRect (side * (back ? .978f : .019f), 0.f, side * .003f, side);
        g.setColour (juce::Colours::white.withAlpha (.18f));
        g.drawRect (area, side * .002f);
    }
}

ArtworkScene::Rect ArtworkScene::compose (juce::Graphics& g, Rect bounds, ArtworkStyle style, ArtworkPresentation mode)
{
    geometry.sleeve.clear();
    const auto tape = style == ArtworkStyle::tapeMachine;
    const auto physical = mode.threeDimensional;
    const auto record = style == ArtworkStyle::vinyl && ! physical;
    const auto aspect = tape ? (physical ? physicalTapeAspect : flatTapeAspect)
                      : style == ArtworkStyle::vinyl && physical ? 500.0f / 420 : 1.0f;
    const auto canvas = bounds.reduced (bounds.getWidth() * .035f, bounds.getHeight() * .06f);
    // The parked tube projects to the right of the record. Reserve only the clearance
    // that would otherwise fall outside the artwork viewport.
    constexpr auto armSpace = .215f;
    if (! mode.showCover || style == ArtworkStyle::cover)
    {
        if (! record) return fit (canvas, aspect);
        auto disc = fit (canvas, 1 + armSpace);
        disc = disc.withWidth (disc.getHeight());
        return disc.withX (std::min (canvas.getCentreX() - disc.getWidth() * .5f,
                                     canvas.getRight() - disc.getWidth() * (1 + armSpace)));
    }
    const auto width = physical ? (tape ? 1.11f : 1.03f) : 1.0f;
    constexpr float gap = .105f;
    auto composition = fit (canvas, width + gap + aspect + (record ? armSpace : 0.f));
    const auto unit = composition.getHeight();
    auto sleeve = composition.removeFromLeft (width * unit);
    if (tape && physical) sleeve = sleeve.withHeight (width * unit).withCentre (sleeve.getCentre());
    drawSleeve (g, sleeve, style, physical);
    composition.removeFromLeft (gap * unit);
    if (record) composition.setWidth (unit);
    return composition;
}

namespace
{
using Part = ArtworkScene::Part;
using Panel = ArtworkScene::Panel;
const auto paper = juce::Colour (0xffeeeae0);
const auto graphite = juce::Colour (0xff202327);
const auto enamel = juce::Colour (0xff121417);
const auto engraving = juce::Colour (0xffc7c8c5);

juce::Colour printColour (juce::Colour colour)
{
    return colour.withMultipliedSaturation (.85f).withBrightness (.97f).interpolatedWith (paper, .23f);
}

void typeset (juce::Graphics& g, const juce::String& text, Rect area, float size, juce::Colour colour)
{
    g.setColour (colour);
    g.setFont (juce::FontOptions (size, juce::Font::bold));
    g.drawText (text, area, juce::Justification::centred);
}

juce::String timeText (double time)
{
    const auto seconds = static_cast<int> (time);
    return juce::String (seconds / 60).paddedLeft ('0', 2) + ":" + juce::String (seconds % 60).paddedLeft ('0', 2);
}

void drawGauge (juce::Graphics& g, float x, float ratio, const char* channel, juce::Colour accent)
{
    const Point pivot (x, 119);
    const auto angle = [] (float value) { return juce::degreesToRadians (-55.f + 72.212f * value); };
    const auto point = [&] (float value, float radius) { return pivot.getPointOnCircumference (radius, angle (value)); };
    constexpr float maximum = 1.41254f;
    const auto red = juce::Colour (0xffff7053);
    for (const auto over : { false, true })
    {
        juce::Path path;
        path.addCentredArc (x, pivot.y, 73, 73, 0, angle (over ? 1.0f : 0.0f), angle (over ? maximum : 1.0f), true);
        g.setColour (over ? red : engraving);
        g.strokePath (path, juce::PathStrokeType (over ? 3.4f : 1.35f));
    }
    for (const int db : { -20, -10, -7, -5, -3, -2, -1, 0, 1, 2, 3 })
    {
        const auto value = juce::Decibels::decibelsToGain (static_cast<float> (db));
        const bool major = db == -20 || db == -10 || db == -5 || db == 0 || db == 3;
        const auto ink = db >= 0 ? red : engraving;
        g.setColour (ink);
        g.drawLine ({ point (value, 73), point (value, major ? 63 : 68) }, 1.35f);
        if (major) typeset (g, (db > 0 ? "+" : "") + juce::String (db), centred (point (value, 86), 24), 11.5f, ink);
    }
    g.setColour (accent);
    g.drawLine ({ pivot, point (std::clamp (ratio, 0.f, maximum), 78) }, 2.2f);
    g.fillEllipse (centred (pivot, 10));
    typeset (g, channel, centred (pivot.translated (0, 25), 34), 13, engraving);
}

void drawLevel (juce::Graphics& g, Rect knob, const Panel& panel, juce::Colour accent)
{
    const auto centre = knob.getCentre();
    const auto radius = knob.getWidth() * .5f;
    const auto angle = juce::degreesToRadians (264 * panel.gain - 132);
    for (int i = -15; i <= 15; ++i)
    {
        const auto a = juce::degreesToRadians (static_cast<float> (i) * 8.8f);
        const auto major = i % 3 == 0;
        g.setColour (a <= angle ? accent : engraving.withAlpha (.46f));
        g.drawLine ({ centre.getPointOnCircumference (radius + 5, a),
                      centre.getPointOnCircumference (radius + (major ? 14 : 10), a) }, major ? 2.1f : 1.35f);
    }
    g.setColour (panel.hover == Part::volume || panel.pressed == Part::volume ? juce::Colours::white : paper);
    g.fillEllipse (knob);
    g.setColour (graphite);
    g.drawLine ({ centre.getPointOnCircumference (.49f * radius, angle), centre.getPointOnCircumference (.94f * radius, angle) }, 3.6f);
    typeset (g, "VOLUME", Rect (96, 18).withCentre (centre.translated (0, 67)), 12, engraving);
}

void drawSymbol (juce::Graphics& g, Point centre, float size, Part part, bool playing)
{
    const auto primary = part == Part::play;
    juce::Path symbol;
    if (primary && playing)
    {
        for (float x : { -.42f, .42f })
            symbol.addRoundedRectangle (x - .205f, -1, .41f, 2, .07f);
    }
    else
    {
        const auto direction = part == Part::previous ? -1.0f : 1.0f;
        const auto start = primary ? -.66f : -.90f;
        symbol.addTriangle (direction * start, -1, direction * start, 1, direction * (start + 1.65f), 0);
        if (! primary) symbol.addRectangle (part == Part::previous ? -1.0f : .72f, -1, .28f, 2);
    }
    g.fillPath (symbol, Transform::scale (size).translated (centre));
}

void drawKey (juce::Graphics& g, Rect key, Part part, const Panel& panel, bool playing, juce::Colour accent)
{
    const bool over = panel.hover == part;
    const bool down = panel.pressed == part && over;
    const bool primary = part == Part::play;
    const auto face = key.reduced (2, 0).translated (0, down ? 2.f : 0.f);
    const auto fill = primary ? accent : juce::Colour (0xff383c40);
    g.setColour (down ? fill.darker (.25f) : over ? fill.brighter (.22f) : fill);
    g.fillRoundedRectangle (face, 6);
    g.setColour (primary ? enamel : paper);
    drawSymbol (g, face.getCentre(), 9.5f, part, playing);
}

void drawAuxiliary (juce::Graphics& g, Rect area, Part part, const char* icon, const Panel& panel,
                    bool enabled, bool selected, juce::Colour accent)
{
    const auto centre = area.getCentre();
    if (panel.hover == part || selected)
    {
        g.setColour (selected ? accent.withAlpha (.16f) : paper.withAlpha (.12f));
        g.fillRoundedRectangle (area.reduced (2, 0), 6);
    }
    g.setColour ((selected ? accent : paper).withAlpha (enabled ? 1.f : .35f));
    if (const auto path = PlayerComponentCatalog::fallbackIconPath (icon))
        g.strokePath (*path, juce::PathStrokeType (1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                      Transform::translation (centre.x - 12, centre.y - 12 + (panel.pressed == part ? 2.f : 0.f)));
}

void drawReference (juce::Graphics& g, Rect area, const Panel& panel, juce::Colour accent)
{
    const auto x = area.getCentreX();
    typeset (g, "0 VU", centred ({ x, 31 }, 44), 12, engraving);
    typeset (g, "dBFS", centred ({ x, 146 }, 44), 11, engraving);
    for (int i = 0; i < 3; ++i)
    {
        const auto item = area.withHeight (area.getHeight() / 3).translated (0, static_cast<float> (i) * area.getHeight() / 3);
        const bool active = i == 2 - panel.reference;
        if (active)
        {
            g.setColour (accent);
            g.fillRoundedRectangle (item.reduced (4, 1), 5);
        }
        typeset (g, juce::String (vuReferenceLevelsDb[static_cast<size_t> (i)]), item, 13, active ? enamel : engraving);
    }
}

}

juce::Point<float> ArtworkScene::Geometry::onDisc (Part part, Point p) const
{
    const auto& plane = vinyl ? record : reels[part == Part::supply ? 0 : 1];
    return p.transformedBy (plane.inverted());
}

ArtworkScene::Part ArtworkScene::Geometry::partAt (Point p) const
{
    if (sleeve.contains (p)) return Part::sleeve;
    if (previous.contains (p)) return Part::previous;
    if (play.contains (p)) return Part::play;
    if (next.contains (p)) return Part::next;
    if (shuffle.contains (p)) return Part::shuffle;
    if (repeat.contains (p)) return Part::repeat;
    if (queue.contains (p)) return Part::queue;
    if (processing.contains (p)) return Part::processing;
    if (reference.contains (p)) return Part::reference;
    if (rpm.contains (p)) return Part::rpm;
    if (pitch.contains (p) || carriage.contains (p)) return Part::pitch;
    if (lock.contains (p)) return Part::lock;
    if (lamp.contains (p)) return Part::lamp;
    if (cue.contains (p)) return Part::cue;
    if (volume.contains (p)) return Part::volume;
    if (ruler.contains (p)) return Part::ruler;
    if (vinyl && pickup.contains (p)) return Part::pickup;
    const auto hits = [&] (Part part)
    {
        const auto r = onDisc (part, p).getDistanceFromOrigin();
        return r > .10f && r <= 1;
    };
    if (vinyl && hits (Part::record)) return Part::record;
    if (tape && hits (Part::supply)) return Part::supply;
    if (tape && hits (Part::takeup)) return Part::takeup;
    return Part::none;
}

ArtworkScene::Rect ArtworkScene::drawTapeDisplay (juce::Graphics& g, Rect window,
                                                   const TapeMachineArtwork::Frame& frame, bool physical)
{
    const auto amber = physical ? juce::Colour (0xffffd395) : printColour (colour());
    const auto active = panel.hover == Part::ruler || panel.pressed == Part::ruler;
    auto display = physical ? window.reduced (5) : window;
    const auto ruler = display.removeFromBottom (physical ? 18.0f : 14.0f);
    const auto marker = ruler.getX() + ruler.getWidth() * static_cast<float> (frame.progress);
    for (int i = 0; i <= 50; ++i)
    {
        const auto x = ruler.getX() + ruler.getWidth() * static_cast<float> (i) / 50;
        const auto height = i % 5 == 0 ? 7.0f : 4.0f;
        g.setColour (frame.hasPosition && x <= marker ? amber : amber.withAlpha (.46f));
        g.fillRect (x, ruler.getBottom() - 3 - height, 1.35f, height);
    }
    if (frame.hasPosition)
    {
        g.setColour (active ? juce::Colours::white : amber);
        g.fillRect (marker - 1.5f, ruler.getY(), active ? 4.0f : 3.0f, 13.0f);
    }

    const auto adjusting = panel.pressed == Part::volume || panel.hover == Part::volume;
    auto time = display.removeFromRight (physical ? 106.0f : 82.0f);
    const auto value = adjusting ? juce::Decibels::toString (juce::Decibels::gainToDecibels (panel.gain), 1)
        : frame.hasPosition ? timeText (frame.positionSeconds) : juce::String ("--:--");
    g.setColour (amber);
    g.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), adjusting ? 19.0f : (physical ? 27.0f : 21.0f), juce::Font::plain));
    g.drawFittedText (value, time.removeFromTop (physical ? 30.0f : 21.0f).toNearestInt(), juce::Justification::centredRight, 1);
    if (frame.hasPosition)
    {
        g.setColour (amber.withAlpha (.76f));
        g.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), physical ? 16.0f : 14.0f, juce::Font::plain));
        g.drawFittedText ("/ " + timeText (panel.duration), time.toNearestInt(), juce::Justification::centredRight, 1);
    }
    display.removeFromRight (6);
    const auto byline = artist.isNotEmpty() ? artist : album;
    const auto song = title.isNotEmpty() ? title : juce::String ("Moonwake");
    g.setColour (physical ? juce::Colour (0xffffebc9) : paper);
    g.setFont (juce::FontOptions (physical ? 21.0f : 19.5f, juce::Font::bold));
    g.drawText (song, byline.isEmpty() ? display : display.removeFromTop (physical ? 28.0f : 26.0f), juce::Justification::centredLeft);
    if (byline.isNotEmpty())
    {
        g.setColour (physical ? amber.withAlpha (.9f) : engraving);
        g.setFont (juce::FontOptions (physical ? 17.0f : 15.5f));
        g.drawText (byline, display, juce::Justification::centredLeft);
    }
    return ruler.expanded (0, 4);
}

void ArtworkScene::drawTapeThumbnail (juce::Graphics& g, Rect art, Transform controls)
{
    if (thumbnail.isNull())
    {
        const auto side = std::min (cover.getWidth(), cover.getHeight());
        const auto square = cover.getBounds().withSizeKeepingCentre (side, side);
        thumbnail = cover.getClippedImage (square).rescaled (256, 256, juce::Graphics::highResamplingQuality);
    }
    g.setOpacity (1);
    g.drawImage (thumbnail, art);
    geometry.sleeve.addRectangle (art.transformedBy (controls));
    if (panel.hover == Part::sleeve)
    {
        g.setColour (juce::Colour (panel.pressed == Part::sleeve ? 0x40000000 : 0x17ffffff));
        g.fillRect (art);
    }
}

void ArtworkScene::drawTape (juce::Graphics& g, Rect bounds, TapeMachineArtwork& machine,
                             const TapeMachineArtwork::Frame& frame, Point levels, bool physical)
{
    if (bounds.isEmpty()) return;
    juce::Graphics::ScopedSaveState save (g);
    const auto scale = bounds.getWidth() / 1000;
    const auto placement = Transform::scale (scale).translated (bounds.getPosition());
    g.addTransform (placement);
    geometry.tape = true;
    const Rect tapeArea (0, 0, 1000, deckHeight);
    const Rect front (0, deckHeight, 1000, physical ? TapeMachineArtwork::panelHeight : flatPanelHeight);
    const auto fascia = Transform::translation (front.getPosition());
    const auto controls = fascia.followedBy (placement);
    if (physical)
    {
        shadow (g, front.reduced (14, 4), 17);
        {
            juce::Graphics::ScopedSaveState face (g);
            g.addTransform (fascia);
            drawPhysicalPanel (g, machine.controlPanel(), frame, levels, controls);
        }
        geometry.reels = machine.draw (g, tapeArea, frame, reelLabel());
    }
    else
    {
        drawFlatTape (g, tapeArea, frame);
        juce::Path lowerPanel;
        lowerPanel.addRoundedRectangle (front.getX(), front.getY(), front.getWidth(), front.getHeight(),
                                        19, 19, false, false, true, true);
        g.setColour (graphite.withAlpha (.91f));
        g.fillPath (lowerPanel);
    }
    for (auto& plane : geometry.reels) plane = plane.followedBy (placement);
    if (physical) return;

    g.addTransform (fascia);
    const auto highlight = printColour (colour());
    g.setColour (juce::Colour (0xff424549));
    for (const float x : { 141.f, 591.f, 911.f })
        g.drawVerticalLine (static_cast<int> (x), 26, 150);
    const Rect art (162, 24, 128, 128);
    const auto embedded = geometry.sleeve.isEmpty() && cover.isValid();
    if (embedded) drawTapeThumbnail (g, art, controls);
    const auto left = embedded ? art.getRight() + 18 : art.getX();
    const Rect window (left, art.getY(), 570 - left, 75);
    geometry.ruler = drawTapeDisplay (g, window, frame, false).transformedBy (controls);
    auto bank = window.withY (111).withHeight (41).expanded (2, 0);
    auto aux = bank.removeFromRight (117);
    bank.removeFromRight (8);
    const auto smallKey = [&] (Part part, const char* icon, bool enabled, bool selected)
    {
        const auto area = aux.removeFromLeft (39);
        drawAuxiliary (g, area, part, icon, panel, enabled, selected, highlight);
        return area.transformedBy (controls);
    };
    geometry.shuffle = smallKey (Part::shuffle, "shuffle", panel.canShuffle, panel.shuffled);
    geometry.repeat = smallKey (Part::repeat, panel.repeatOne ? "repeatOne" : "repeat", panel.canRepeat, panel.repeating);
    if (panel.systemSource)
        geometry.processing = smallKey (Part::processing, "power", panel.canOpen, panel.processing);
    else
        geometry.queue = smallKey (Part::queue, "queue", panel.canOpen, panel.queueOpen);

    const auto keyWidth = bank.getWidth() / 3;
    const auto key = [&] (Part part)
    {
        const auto cap = bank.removeFromLeft (keyWidth);
        drawKey (g, cap, part, panel, frame.playing, highlight);
        return cap.transformedBy (controls);
    };
    geometry.previous = key (Part::previous);
    geometry.play = key (Part::play);
    geometry.next = key (Part::next);
    drawGauge (g, 678, levels.x, "L", highlight);
    drawGauge (g, 830, levels.y, "R", highlight);
    const Rect lever (926, 47, 58, 83);
    drawReference (g, lever, panel, highlight);
    geometry.reference = lever.transformedBy (controls);
    const auto dial = centred ({ 72, 77 }, 76);
    drawLevel (g, dial, panel, highlight);
    geometry.volume = dial.expanded (9).transformedBy (controls);
}

void ArtworkScene::drawRecordSpindle (juce::Graphics& g, Rect disc, bool playing)
{
    const auto centre = disc.getCentre();
    const auto size = juce::jmax (32.f, disc.getWidth() * .1f);
    geometry.play = centred (centre, size);
    const auto hover = panel.hover == Part::play;
    const auto down = panel.pressed == Part::play;
    const auto pin = hover ? geometry.play.reduced (down ? size * .07f : 0.f)
                           : centred (centre, disc.getWidth() * .024f);
    g.setColour (enamel.withAlpha (hover ? .9f : 1.f));
    g.fillEllipse (pin);
    g.setColour (engraving.withAlpha (.65f));
    g.drawEllipse (pin, hover ? 1.f : .5f);
    if (hover)
    {
        g.setColour (paper);
        drawSymbol (g, centre, pin.getWidth() * .18f, Part::play, playing);
    }
}

void ArtworkScene::drawTurntable (juce::Graphics& g, Rect bounds, float rotation, float angle, float lift)
{
    using namespace VinylDeck;
    const auto rect = fit (bounds, 500.f / 420);
    const auto placement = Transform::scale (rect.getWidth() / 500.f).translated (rect.getCentre());
    const auto hit = [&] (Point pt, float w, float h)
    {
        return Rect (w, h).withCentre (pt).transformedBy (placement);
    };
    const auto controls = juce::ImageCache::getFromMemory (MoonwakeArtworkData::startcap_png, MoonwakeArtworkData::startcap_pngSize);
    const auto arm = juce::ImageCache::getFromMemory (MoonwakeArtworkData::tonearm_png, MoonwakeArtworkData::tonearm_pngSize);
    juce::Graphics::ScopedSaveState saved (g);
    g.addTransform (placement);
    g.setImageResamplingQuality (juce::Graphics::mediumResamplingQuality);
    const auto sprite = [&] (juce::Image image, Point at, float width, float height)
    {
        g.setOpacity (1);
        g.drawImage (image, Rect (width, height).withCentre (at), juce::RectanglePlacement::stretchToFit);
    };
    if (turntableBase.isNull())
    {
        const auto base = juce::ImageFileFormat::loadFrom (MoonwakeArtworkData::plinth_png, MoonwakeArtworkData::plinth_pngSize);
        const auto pressing = juce::ImageFileFormat::loadFrom (MoonwakeArtworkData::pressing_png, MoonwakeArtworkData::pressing_pngSize);
        turntableBase = juce::Image (juce::Image::ARGB, 2000, 1680, true, juce::SoftwareImageType());
        juce::Graphics layers (turntableBase);
        juce::DropShadow (juce::Colours::black.withAlpha (.45f), 25, { 0, 20 }).drawForImage (layers, base);
        layers.setOpacity (1);
        layers.drawImageAt (base, 0, 0);
        const auto origin = (centre * 4).roundToInt()
            + turntableBase.getBounds().getCentre() - pressing.getBounds().getCentre();
        layers.drawImageAt (pressing, origin.x, origin.y);
    }
    sprite (turntableBase, {}, 500, 420);
    geometry.vinyl = true;
    geometry.record = Transform::scale (150, 150 * squash).translated (centre).followedBy (placement);
    if (label.isNull() || fastLabel != deck.vinyl.fast)
    {
        fastLabel = deck.vinyl.fast;
        label = printedLabel (colour(), album.isEmpty() ? title : album, artist, false, fastLabel);
    }
    {
        // The dead-wax marks travel under the stationary reflection.
        juce::Graphics::ScopedSaveState rotating (g);
        g.addTransform (Transform::rotation (rotation).scaled (1, squash).translated (centre));
        g.setColour (juce::Colours::white.withAlpha (.19f));
        for (int i = -1; i <= 1; ++i)
            g.fillRect (static_cast<float> (i) * 2.2f, -57.f, .85f, 2.45f);
        g.setColour (juce::Colours::white.withAlpha (.08f));
        g.drawEllipse (centred ({ .7f, 0 }, 112), .58f);
    }
    turn (g, label, centre, 50, rotation, squash);
    g.setColour (juce::Colour (0xff191918));
    g.fillEllipse (centred (centre, 9.2f));
    g.setGradientFill ({ juce::Colours::white, centre.translated (-3, -5),
                         juce::Colour (0xff67696b), centre.translated (3, 1), false });
    g.fillEllipse (centred (centre.translated (0, -1.7f), 7.3f));

    const auto pressed = [&] (Part part) { return panel.pressed == part && panel.hover == part; };
    const auto control = [&] (Point origin, int width, int height, Point delta, float turnBy = 0.f)
    {
        const auto crop = juce::Rectangle<int> (width * 4, height * 4)
            .withCentre (((origin + Point (250, 210)) * 4).roundToInt());
        const auto image = controls.getClippedImage (crop);
        const auto matrix = Transform::scale (.25f).translated (crop.getPosition().toFloat() * .25f - Point (250, 210))
            .rotated (turnBy, origin.x, origin.y).translated (delta);
        g.setColour (juce::Colours::black.withAlpha (.28f));
        g.drawImageTransformed (image, matrix.translated (1.15f, 2.1f), true);
        g.setOpacity (1);
        g.drawImageTransformed (image, matrix);
    };
    const auto orange = juce::Colour (0xffff8357);
    geometry.play = hit (start, 56, 51);
    geometry.rpm = hit (rpm.translated (13.8f, 3), 52, 30);
    geometry.pitch = hit (pitch, 34, 150);
    geometry.lock = hit (lock, 34, 30);
    geometry.lamp = hit (lamp.translated (9, -4), 45, 37);
    geometry.cue = hit (lever.translated (9, 4), 28, 27);
    geometry.volume = hit (level, 37, 36);
    const auto slide = -deck.vinyl.pitch * (68.16f / 8) * squash;
    geometry.carriage = hit (pitch.translated (0, slide), 34, 19);
    control (start, 47, 45, { 0, 1.7f * deck.key });
    juce::Path arc;
    arc.addCentredArc (ring.x, ring.y, 24.2f, 24.2f * squash, 0, pi * .606f, pi * 1.394f, true);
    g.setColour (orange.withAlpha (.9f * deck.pilot));
    g.strokePath (arc, juce::PathStrokeType (1.65f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    const auto ease = [] (float x) { return x * x * (3.f - 2.f * x); };
    control (rpm, 17, 19, { 27.6f * ease (deck.selector), 0 });
    control (pitch, 34, 24, { 0, slide });
    control (lock, 21, 22, { 0, pressed (Part::lock) ? 1.8f : deck.latch });
    g.setColour (deck.vinyl.locked || std::abs (deck.vinyl.pitch) < .01f ? orange : graphite);
    g.fillEllipse (centred (led, 3.45f));
    if (deck.latch > 0)
    {
        g.setColour (orange.withAlpha (deck.latch));
        g.drawEllipse (centred (lock, 18.7f), 1.45f);
    }
    const auto dial = (panel.gain - .5f) * pi * 1.5f;
    const Point direction { std::sin (dial), -std::cos (dial) * squash };
    g.setColour (orange);
    g.drawLine ({ level + direction * 1.6f, level + direction * 8.4f }, 2.15f);
    control (lever.translated (7, 4), 24, 22, { 0, -lift * 4.7f }, -.68f * lift);
    if (deck.lamp > 0)
    {
        const auto glow = lamp.translated (-20, -34);
        g.setGradientFill ({ juce::Colour (0xffffdf9c).withAlpha (.29f * deck.lamp), glow,
                             juce::Colour (0x00ffd790), glow.translated (48, 0), true });
        g.fillEllipse (centred (glow, 96));
    }
    {
        juce::Graphics::ScopedSaveState clip (g);
        // The barrel slides behind the front half of the socket on the deck plane.
        constexpr float capRadius = 6.26f, travel = (32.2f - 2.9f * .5f) * rise;
        juce::Path socket;
        socket.addCentredArc (lamp.x, lamp.y, capRadius, capRadius * squash, 0, pi * .5f, pi * 1.5f, true);
        socket.lineTo (lamp.translated (-9, -22));
        socket.lineTo (lamp.translated (9, -22));
        socket.closeSubPath();
        g.reduceClipRegion (socket);
        control (lamp.translated (0, -7), 17, 30, { 0, travel * (1 - ease (deck.lamp)) });
    }
    control (lightSwitch, 12, 14, { 0, pressed (Part::lamp) ? 1.4f : 0.f });

    // Rotate on the record plane, then project height. Pivot and needle stay
    // registered to the same groove in the 2D drawing and the tilted camera.
    const auto tip = VinylArm::pivot + Point (0, VinylArm::length).rotatedAboutOrigin (angle);
    const auto contact = centre + Point (tip.x, tip.y * squash);
    geometry.stylus = contact.transformedBy (placement);
    const auto end = contact.translated (0, -rise * lift * 12);
    const auto cross = hinge + Point (-VinylArm::length * std::cos (angle),
                                      -VinylArm::length * std::sin (angle) * squash);
    const auto rest = centre + Point (VinylArm::pivot.x, (VinylArm::pivot.y + VinylArm::length) * squash);
    const auto pose = Transform::fromTargetPoints (hinge.x, hinge.y, hinge.x, hinge.y,
        rest.x, rest.y, end.x, end.y, hinge.x - VinylArm::length, hinge.y, cross.x, cross.y);
    const auto armPlacement = Transform::scale (.25f).translated (armCentre - Point (45, 165)).followedBy (pose);
    if ((panel.hover == Part::pickup || panel.pressed == Part::pickup) && tip.getDistanceFromOrigin() < 150)
    {
        const auto diameter = tip.getDistanceFromOrigin() * 2;
        g.setColour (orange.withAlpha (.68f));
        g.drawEllipse (Rect (diameter, diameter * squash).withCentre (centre), .9f);
    }
    g.setColour (juce::Colours::black.withAlpha (.22f));
    g.drawImageTransformed (arm, armPlacement.translated (2, 4 + 5 * lift), true);
    g.setOpacity (1);
    g.drawImageTransformed (arm, armPlacement);
    const auto localToView = Transform::fromTargetPoints (0, 0, hinge.x, hinge.y,
        0, VinylArm::reach, end.x, end.y, -VinylArm::reach, 0, cross.x, cross.y);
    VinylArm::pickup (geometry.pickup, localToView.followedBy (placement));

    const auto active = panel.pressed != Part::none ? panel.pressed : panel.hover;
    juce::String value;
    if (active == Part::pitch || active == Part::rpm || active == Part::lock)
    {
        value = deck.vinyl.fast ? "45 RPM" : "33 1/3 RPM";
        if (deck.vinyl.locked) value += "   LOCK";
        else value += juce::String ("   ") + (deck.vinyl.pitch > 0 ? "+" : "") + juce::String (deck.vinyl.pitch, 2) + "%";
        if (! deck.speedEnabled) value += "   /   Visual only";
    }
    if (active == Part::volume)
        value = juce::Decibels::toString (juce::Decibels::gainToDecibels (panel.gain), 1);
    if (active == Part::pickup || active == Part::record)
        value = panel.duration > 0 ? timeText (panel.duration * panel.progress) : juce::String();
    if (value.isNotEmpty())
    {
        const auto pill = Rect (static_cast<float> (value.length()) * 6.25f + 20, 23).withCentre (centre.translated (0, 75));
        g.setColour (juce::Colour (0xe217191b));
        g.fillRoundedRectangle (pill, 8);
        typeset (g, value, pill, 11, paper);
    }
}

void ArtworkScene::drawFlatTape (juce::Graphics& g, Rect area, const TapeMachineArtwork::Frame& frame)
{
    const auto placement = Transform::scale (area.getWidth() / 1000, area.getHeight() / deckHeight)
        .translated (area.getPosition());
    juce::Graphics::ScopedSaveState save (g);
    g.addTransform (placement);
    const auto dark = panel.surface.getPerceivedBrightness() < .5f;
    const auto ink = dark ? engraving : graphite;
    const Rect shell (0, 0, 1000, deckHeight + flatPanelHeight);
    g.setColour (panel.surface.interpolatedWith (ink, .25f).withAlpha (.48f));
    g.fillRoundedRectangle (shell, 19);
    g.setColour (ink.withAlpha (.14f));
    g.drawRoundedRectangle (shell.reduced (.6f), 18.4f, 1.2f);
    const auto highlight = printColour (colour());
    const auto oxide = juce::Colour (0xff6e4839);
    typeset (g, "M O O N W A K E", { 420, 39, 160, 22 }, 14, ink);
    const auto rollerY = 337 - 14 * frame.engagement;
    const auto roller = [&] (Point c, float radius)
    {
        g.setColour (graphite);
        g.fillEllipse (centred (c, 2 * radius));
        g.setColour (paper);
        g.drawEllipse (centred (c, radius * 1.44f), 1.2f);
        g.fillEllipse (centred (c, radius * .6f));
    };
    for (const auto supply : { true, false })
    {
        const auto direction = supply ? -1.0f : 1.0f;
        const Point reelCentre { 500 + 242 * direction, 182 };
        const Point guide { 500 + 440 * direction, 307 }, tension { 500 + 125 * direction, rollerY };
        constexpr float plateRadius = 158;
        geometry.reels[supply ? 0 : 1] = Transform::scale (plateRadius).translated (reelCentre).followedBy (placement);
        const auto radius = static_cast<float> (TapeMachineArtwork::tapeRadius (frame.progress, supply)) * 788;
        const auto angle = static_cast<float> (supply ? -frame.supplyAngle : -frame.takeupAngle);
        const auto delta = guide - reelCentre;
        const auto theta = std::atan2 (delta.y, delta.x) - direction * std::acos ((radius - 16) / delta.getDistanceFromOrigin());
        const Point normal { std::cos (theta), std::sin (theta) };
        juce::Path path;
        path.startNewSubPath (reelCentre + normal * radius);
        path.lineTo (guide + normal * 16);
        path.addCentredArc (guide.x, guide.y, 16, 16, 0, theta + pi * .5f, pi);
        path.lineTo (tension.translated (0, 14));
        path.lineTo (500, 345);
        g.setColour (dark ? juce::Colour (0xffb68a72) : oxide);
        g.strokePath (path, juce::PathStrokeType (3.6f));
        roller (guide, 17);
        roller (tension, 15);
        g.setColour (enamel);
        g.fillEllipse (centred (reelCentre, 2 * plateRadius));
        g.setColour (oxide);
        g.fillEllipse (centred (reelCentre, 2 * radius));
        juce::Path plate;
        plate.setUsingNonZeroWinding (false);
        plate.addEllipse (centred (reelCentre, 2 * plateRadius - 2));
        for (int i = 0; i < 3; ++i)
        {
            const auto a = angle + static_cast<float> (i) * 2 * pi / 3;
            juce::Path opening, slot;
            opening.addCentredArc (reelCentre.x, reelCentre.y, 115, 115, 0, a - .43f, a + .43f, true);
            juce::PathStrokeType (44, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)
                .createStrokedPath (slot, opening);
            plate.addPath (slot);
        }
        g.setColour (juce::Colour (0xff2d3033));
        g.fillPath (plate);
        g.setColour (juce::Colour (0xff6b6d6e));
        g.drawEllipse (centred (reelCentre, 2 * plateRadius - 11), 1);
        for (int i = 0; i < 60; ++i)
        {
            const auto a = angle + static_cast<float> (i) * pi / 30;
            g.setColour (i % 5 == 0 ? paper : engraving.withAlpha (.52f));
            g.drawLine ({ reelCentre.getPointOnCircumference (plateRadius - 12, a),
                          reelCentre.getPointOnCircumference (plateRadius - (i % 5 == 0 ? 19 : 15), a) }, i % 5 == 0 ? 1.75f : 1.f);
        }
        if (supply) turn (g, reelLabel(), reelCentre, 81, angle);
        else
        {
            g.setColour (enamel);
            g.fillEllipse (centred (reelCentre, 154));
            g.setColour (engraving.withAlpha (.5f));
            for (auto r : { 137.f, 151.f }) g.drawEllipse (centred (reelCentre, r), 1.2f);
        }
        g.setColour (paper);
        g.fillEllipse (centred (reelCentre, 84));
        g.setColour (graphite);
        g.fillEllipse (centred (reelCentre, 71));
        juce::Path key;
        key.addRoundedRectangle (Rect (48, 10).withCentre (reelCentre), 3);
        const auto orient = Transform::rotation (angle, reelCentre.x, reelCentre.y);
        g.setColour (paper);
        g.fillPath (key, orient);
        g.setColour (highlight);
        g.fillEllipse (centred (reelCentre.getPointOnCircumference (84, angle), 6));
    }
    g.setColour (graphite);
    g.fillRoundedRectangle ({ 432, 290, 136, 65 }, 9);
    g.setColour (enamel);
    g.fillRoundedRectangle ({ 442, 331, 116, 13 }, 4);
    g.setColour (frame.playing ? highlight : engraving.withAlpha (.44f));
    g.fillRoundedRectangle ({ 481, 309, 38, 4 }, 2);
    for (const auto x : { 419.f, 581.f }) roller ({ x, 322 }, 10);
}
