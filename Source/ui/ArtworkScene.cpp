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

void shadow (juce::Graphics& g, Rect bounds, float depth, juce::Colour tint)
{
    // Two soft contact shadows follow the support surface at any render scale.
    const auto cast = [&] (float opacity, float radius, float offset)
    {
        const auto blur = juce::jmax (1, juce::roundToInt (depth * radius));
        juce::DropShadow (tint.withMultipliedAlpha (opacity), blur, { 0, juce::roundToInt (depth * offset) })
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

juce::Image printedLabel (juce::Colour stock, const std::optional<juce::Colour>& inkColour,
                          const juce::String& title, const juce::String& artist, bool tape, bool fast = false)
{
    juce::Image paper (juce::Image::ARGB, 512, 512, true);
    juce::Graphics g (paper);
    g.setColour (stock);
    juce::Path disc;
    disc.setUsingNonZeroWinding (false);
    disc.addEllipse (1, 1, 510, 510);
    if (tape) disc.addEllipse (98, 98, 316, 316);
    g.fillPath (disc);
    const auto ink = inkColour.value_or (stock.contrasting());
    g.setColour (ink.withMultipliedAlpha (0.72f));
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

void ArtworkScene::setMaterials (const Materials& next)
{
    if (materials == next) return;
    if (materials.shadow != next.shadow) turntableBase = {};
    materials = next;
    sleeveCache = {};
    label = reel = {};
}

void ArtworkScene::setSource (juce::String name, juce::Image image)
{
    if (cover == image && title == name) return;
    cover = std::move (image);
    thumbnail = {};
    sleeveCache = {};
    title = std::move (name);
    accent.reset();
    reel = label = {};
}

void ArtworkScene::setAlternateCover (const juce::Image& image, float opacity)
{
    if (image.isNull() || opacity <= 0)
    {
        otherSleeve.reset();
        return;
    }
    if (! otherSleeve) otherSleeve = std::make_unique<ArtworkScene>();
    otherSleeve->setSource ({}, image);
    alternateOpacity = opacity;
}

void ArtworkScene::drawCover (juce::Graphics& g, Rect area, float rotation) const
{
    const auto draw = [&] (const juce::Image& image, float opacity)
    {
        const auto transform = juce::RectanglePlacement (juce::RectanglePlacement::fillDestination)
            .getTransformToFit (image.getBounds().toFloat(), area)
            .followedBy (Transform::rotation (rotation, area.getCentreX(), area.getCentreY()));
        g.setOpacity (opacity);
        g.drawImageTransformed (image, transform, false);
    };
    draw (cover, 1.f);
    if (otherSleeve) draw (otherSleeve->cover, alternateOpacity);
}

bool ArtworkScene::setCredits (const juce::String& record, const juce::String& performer)
{
    if (album == record && artist == performer) return false;
    sleeveCache = {};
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
    if (reel.isNull()) reel = printedLabel (materials.paper.value_or (colour()), materials.ink,
                                          album.isEmpty() ? title : album, artist, true);
    return reel;
}

namespace
{
struct SleeveVertex
{
    Point point;
    float w;
};

using SleeveFace = std::array<SleeveVertex, 4>;

juce::Path facePath (const SleeveFace& face)
{
    // Adjacent faces must traverse their shared edge in opposite directions
    // for the non-zero fill to cover the seam at fractional pixel positions.
    const auto u = face[1].point - face[0].point, v = face[3].point - face[0].point;
    const bool reverse = u.x * v.y < u.y * v.x;
    juce::Path p;
    p.startNewSubPath (face[0].point);
    for (size_t i = 1; i < face.size(); ++i) p.lineTo (face[reverse ? face.size() - i : i].point);
    p.closeSubPath();
    return p;
}

// Screen barycentrics are affine. Interpolate u/w, v/w and 1/w to keep the print
// continuous across the diagonal of the projected face.
void drawPrintFace (juce::Graphics& g, const SleeveFace& face, const juce::Image& print)
{
    const auto& [a, b, c, d] = face;
    const auto transform = Transform::fromTargetPoints (a.point.x, a.point.y, b.point.x, b.point.y, d.point.x, d.point.y);
    if (std::abs (transform.getDeterminant()) < .25f) return;
    const auto clip = facePath (face);
    const auto bounds = clip.getBounds().getSmallestIntegerContainer();
    // Integrate fine type and the case seam before sampling a strongly foreshortened axis.
    const auto area = std::abs (transform.getDeterminant());
    const auto filteredSize = [area] (int original, float crossLength)
    {
        return std::clamp (juce::roundToInt (2 * area / crossLength), 1, original);
    };
    const auto filtered = print.rescaled (filteredSize (print.getWidth(), a.point.getDistanceFrom (d.point)),
                                         filteredSize (print.getHeight(), a.point.getDistanceFrom (b.point)),
                                         juce::Graphics::highResamplingQuality);
    const auto map = transform.inverted();
    const auto uv = [&] (Point p) { return p.transformedBy (map) / Point (b.w, d.w); };
    const auto origin = uv (bounds.getPosition().toFloat() + Point (.5f, .5f));
    const auto dx = Point (map.mat00 / b.w, map.mat10 / d.w);
    const auto dy = Point (map.mat01 / b.w, map.mat11 / d.w);
    const auto step = Point (a.w - b.w, a.w - d.w);
    juce::Image image (juce::Image::ARGB, bounds.getWidth(), bounds.getHeight(), false, juce::SoftwareImageType());
    {
        const juce::Image::BitmapData source (filtered, juce::Image::BitmapData::readOnly);
        juce::Image::BitmapData target (image, juce::Image::BitmapData::writeOnly);
        const auto width = static_cast<float> (source.width), height = static_cast<float> (source.height);
        for (int y = 0; y < target.height; ++y)
        {
            const auto row = origin + dy * static_cast<float> (y);
            auto* output = reinterpret_cast<juce::PixelARGB*> (target.getLinePointer (y));
            for (int x = 0; x < target.width; ++x)
            {
                const auto p = row + dx * static_cast<float> (x);
                const float w = a.w / std::max (.001f, 1.f + p.x * step.x + p.y * step.y);
                const auto u = std::clamp (p.x * w * width - .5f, 0.f, width - 1.f);
                const auto v = std::clamp (p.y * w * height - .5f, 0.f, height - 1.f);
                const auto i = static_cast<int> (u), j = static_cast<int> (v);
                const auto right = std::min (i + 1, source.width - 1);
                const auto horizontal = static_cast<juce::uint32> ((u - static_cast<float> (i)) * 256);
                const auto sample = [&] (int line)
                {
                    const auto* pixels = reinterpret_cast<const juce::PixelARGB*> (source.getLinePointer (line));
                    auto value = pixels[i];
                    value.tween (pixels[right], horizontal);
                    return value;
                };
                auto value = sample (j);
                value.tween (sample (std::min (j + 1, source.height - 1)),
                             static_cast<juce::uint32> ((v - static_cast<float> (j)) * 256));
                output[x] = value;
            }
        }
    }
    juce::Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (clip);
    g.setOpacity (1);
    g.drawImageAt (image, bounds.getX(), bounds.getY());
}
}

void ArtworkScene::drawSleeve (juce::Graphics& g, Rect bounds, ArtworkStyle style, bool physical, float opacity)
{
    const auto size = std::min (bounds.getWidth(), bounds.getHeight());
    if (size <= 0) return;
    juce::Graphics::ScopedSaveState state (g);
    const auto target = centred (bounds.getCentre(), size);
    if (! physical)
    {
        if (style == ArtworkStyle::tapeMachine && opacity == 1.f) geometry.sleeve.addRectangle (target);
        g.addTransform (Transform::translation (target.getPosition()));
        if (opacity == 1.f) drawPrint (g, size, false);
        else
        {
            g.setOpacity (opacity);
            g.drawImage (cover, Rect (size, size), juce::RectanglePlacement::centred);
        }
        return;
    }

    const bool box = style != ArtworkStyle::vinyl;
    const auto pixels = std::clamp (juce::roundToInt (size * g.getInternalContext().getPhysicalPixelScaleFactor()), 1, 2048);
    if (sleeveCache.frame.getWidth() != pixels || sleeveCache.pose != sleevePose || sleeveCache.box != box)
        renderSleeve (pixels, box);
    geometry.sleeveSize = size * (box ? .85f : .89f);
    geometry.sleeve = sleeveCache.outline;
    geometry.sleeve.applyTransform (Transform::scale (size / static_cast<float> (pixels)).translated (target.getPosition()));
    g.setOpacity (opacity);
    g.drawImage (sleeveCache.frame, target);
}

void ArtworkScene::renderSleeve (int pixels, bool box)
{
    auto& cache = sleeveCache;
    cache.pose = sleevePose;
    cache.box = box;
    cache.frame = juce::Image (juce::Image::ARGB, pixels, pixels, true, juce::SoftwareImageType());
    cache.outline.clear();
    juce::Graphics g (cache.frame);

    // All dimensions, including camera distance, are in units of one cover width.
    const float yaw = sleevePose.x + (box ? .32f : .19f), pitch = sleevePose.y - .14f;
    const auto sy = std::sin (yaw), cy = std::cos (yaw), sp = std::sin (pitch), cp = std::cos (pitch);
    constexpr float camera = 3.8f;
    const float thickness = box ? .079f : .025f;
    const float size = static_cast<float> (pixels);
    const Point centre (size * .5f, size * .5f);
    const auto rotate = [&] (float x, float y, float z)
    {
        const float depth = z * cy - x * sy;
        return SleeveVertex { { x * cy + z * sy, y * cp - depth * sp }, 1.f - (depth * cp + y * sp) / camera };
    };

    // Bits 0, 1 and 2 select the right, bottom and front planes respectively.
    std::array<SleeveVertex, 8> vertices;
    float floor = 0, extent = 0;
    for (size_t i = 0; i < vertices.size(); ++i)
    {
        auto& v = vertices[i];
        v = rotate ((i & 1) ? .5f : -.5f, (i & 2) ? .5f : -.5f, thickness * ((i & 4) ? .5f : -.5f));
        floor = std::max (floor, v.point.y);
        extent = std::max (extent, std::max (std::abs (v.point.x), std::abs (v.point.y)) / v.w);
    }
    const auto scale = size * std::min (box ? .85f : .89f, .475f / extent);
    for (auto& v : vertices) v.point = centre + v.point * (scale / v.w);
    const auto quad = [&] (size_t start, size_t u, size_t v) -> SleeveFace
    {
        return { vertices[start], vertices[start ^ u], vertices[start ^ u ^ v], vertices[start ^ v] };
    };

    // A plane is visible only when the eye lies outside its half-space.
    const bool back = cy < 0, binding = sy > 0;
    const bool showPrint = std::abs (cy * cp) * camera > thickness * .5f;
    const bool showSpine = std::abs (sy * cp) * camera > .5f;
    const bool showEdge = std::abs (sp) * camera > .5f;
    const auto paper = quad (back ? 1 : 4, 1, 2);
    const auto spine = quad (binding ? 0 : 1, 4, 2);
    const auto edge = quad (sp > 0 ? 2 : 0, 1, 4);
    if (showPrint) cache.outline.addPath (facePath (paper));
    if (showSpine) cache.outline.addPath (facePath (spine));
    if (showEdge) cache.outline.addPath (facePath (edge));

    // Integrate soft contact along the bottom of the case. Lifted sections
    // cast wider, fainter shadows, anchored at their own depth on the floor.
    constexpr int samples = 40;
    for (int i = 0; i < samples; ++i)
    {
        const auto foot = rotate ((static_cast<float> (i) + .5f) / samples - .5f, .5f, 0);
        const float lift = floor - foot.point.y;
        const auto projected = centre + Point (foot.point.x, floor) * (scale / foot.w);
        const auto spread = (.055f + .18f * lift) * scale / foot.w;
        const auto alpha = (.04f + .16f * std::abs (cy)) * std::exp (-9.f * lift);
        juce::Graphics::ScopedSaveState shadowState (g);
        g.addTransform (Transform::scale (spread, spread * .32f).translated (projected));
        g.setGradientFill ({ materials.shadow.withMultipliedAlpha (alpha), {}, materials.shadow.withAlpha (0.f),
                             Point (1, 0), true });
        g.fillEllipse (-1, -1, 2, 2);
    }

    const auto stock = materials.paper.value_or (colour());
    g.setColour (stock.darker (.75f));
    g.fillPath (cache.outline);
    const auto drawEdge = [&] (const SleeveFace& face, bool vertical)
    {
        const auto depth = std::max (2, juce::roundToInt (size * thickness));
        juce::Image strip (juce::Image::ARGB, vertical ? depth : pixels, vertical ? pixels : depth,
                           false, juce::SoftwareImageType());
        {
            juce::Graphics paint (strip);
            const auto area = strip.getBounds().toFloat();
            const auto base = stock.darker (vertical ? .75f : .22f);
            juce::ColourGradient gradient (base.darker (.52f), {}, base, vertical ? area.getTopRight() : area.getBottomLeft(), false);
            gradient.addColour (.14, base);
            gradient.addColour (.85, base.brighter (.12f));
            paint.setGradientFill (gradient);
            paint.fillAll();
            if (vertical && box && binding)
            {
                paint.addTransform (Transform::rotation (pi / 2).translated (area.getWidth(), 0));
                paint.setColour (materials.ink.value_or (base.contrasting()).withMultipliedAlpha (.88f));
                paint.setFont (juce::FontOptions (.38f * area.getWidth(), juce::Font::bold));
                paint.drawText ((album.isEmpty() ? title : album).toUpperCase(),
                                Rect (size, area.getWidth()).reduced (size * .08f, 0), juce::Justification::centred);
            }
            else
            {
                // Both textures increase from back to front across the thickness.
                const float width = static_cast<float> (depth);
                paint.setColour (base.darker (1.f));
                if (vertical) paint.fillRect (.46f * width, 0.f, .08f * width, size);
                else paint.fillRect (0.f, .46f * width, size, .08f * width);
            }
        }
        drawPrintFace (g, face, strip);
    };
    if (showSpine) drawEdge (spine, true);
    if (showEdge) drawEdge (edge, false);
    if (! showPrint) return;
    if (cache.print.getWidth() != pixels || cache.back != back)
    {
        cache.back = back;
        cache.print = juce::Image (juce::Image::ARGB, pixels, pixels, true, juce::SoftwareImageType());
        juce::Graphics paint (cache.print);
        drawPrint (paint, size, back);
        paint.setColour (materials.shadow.withMultipliedAlpha (.23f));
        paint.fillRect (size * (back ? .978f : .019f), 0.f, size * .003f, size);
    }
    drawPrintFace (g, paper, cache.print);
    const auto shade = .34f * (1 - std::abs (cy) * cp);
    g.setGradientFill ({ materials.reflection.withMultipliedAlpha (.095f), paper[0].point,
                         materials.shadow.withMultipliedAlpha (.04f + shade), paper[2].point, false });
    g.fillPath (facePath (paper));
}

void ArtworkScene::drawPrint (juce::Graphics& g, float side, bool back)
{
    const auto stock = materials.paper.value_or (colour());
    const auto caption = album.isEmpty() ? title : album;
    const auto area = Rect (side, side);
    if (back)
    {
        const auto paper = stock.darker (.97f);
        const auto ink = materials.ink.value_or (paper.contrasting());
        g.setColour (paper);
        g.fillRect (area);
        const auto content = area.reduced (side * .087f);
        g.setColour (ink.withMultipliedAlpha (.94f));
        g.setFont (juce::FontOptions (side * .085f, juce::Font::bold));
        g.drawFittedText (caption, content.withHeight (.21f * side).toNearestInt(), juce::Justification::topLeft, 2);
        g.setFont (juce::FontOptions (side * .039f));
        g.drawText (artist, content.translated (0, side * .22f).withHeight (side * .065f), juce::Justification::centredLeft);
        g.fillRect (content.translated (0, side * .32f).withHeight (side * .002f));
        for (int i = 0; i < 12; ++i)
        {
            const auto n = static_cast<float> (i);
            const auto r = side * (.101f + n * .0067f);
            g.setColour (ink.withMultipliedAlpha (.16f + n * .014f));
            g.drawEllipse (centred (area.getRelativePoint (.72f, .64f), r * 2), side * .0016f);
        }
        g.setColour (ink.withMultipliedAlpha (.8f));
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
        g.setColour (materials.ink.value_or (stock.darker (.88f).contrasting()));
        g.setFont (juce::FontOptions (side * .065f, juce::Font::bold));
        g.drawFittedText (title.isEmpty() ? "Moonwake" : title, area.reduced (side * .08f).toNearestInt(),
                          juce::Justification::centred, 3);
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
    if (otherSleeve && cover.isValid())
    {
        otherSleeve->setMaterials (materials);
        otherSleeve->sleevePose = sleevePose;
        otherSleeve->drawSleeve (g, sleeve, style, physical, alternateOpacity);
    }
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

constexpr float tensionOffset = 122;
const auto steel = juce::Colour (0xff6c6864);
const auto steelHighlight = juce::Colour (0xffb5aa9c);

// Local origin is midway between the two tension rollers. The bridge,
// head shoe and ribbon travel together when the transport engages.
struct TapeHeadProfile
{
    juce::Path crown, bridge, base, ribbon;

    TapeHeadProfile()
    {
        crown.startNewSubPath (-164, 12);
        crown.cubicTo (-141, 11, -144, -18, -tensionOffset, -18);
        crown.cubicTo (-103, -18, -103, 5, -79, 5);
        crown.cubicTo (-53, 5, -43, -23, 0, -23);
        crown.cubicTo (43, -23, 53, 5, 79, 5);
        crown.cubicTo (103, 5, 103, -18, tensionOffset, -18);
        crown.cubicTo (144, -18, 141, 11, 164, 12);
        bridge = crown;
        bridge.lineTo (112, 15);
        bridge.cubicTo (69, 16, 55, -1, 0, -1);
        bridge.cubicTo (-55, -1, -69, 16, -112, 15);
        bridge.closeSubPath();

        base = crown;
        base.cubicTo (134, 26, 113, 17, 76, 24);
        base.cubicTo (48, 29, 34, 34, 0, 34);
        base.cubicTo (-34, 34, -48, 29, -76, 24);
        base.cubicTo (-113, 17, -134, 26, -164, 12);
        base.closeSubPath();

        ribbon.startNewSubPath (-tensionOffset, 15);
        ribbon.cubicTo (-58, 17, -55, 27, 0, 27);
        ribbon.cubicTo (55, 27, 58, 17, tensionOffset, 15);
    }
};

void drawTapeHead (juce::Graphics& g, Point centre, juce::Colour tape)
{
    static const TapeHeadProfile profile;
    juce::Graphics::ScopedSaveState save (g);
    g.addTransform (Transform::translation (centre));

    const auto black = juce::Colours::black;
    {
        juce::Graphics::ScopedSaveState contact (g);
        g.addTransform (Transform::scale (172, 22).translated (0, 22));
        g.setGradientFill ({ black.withAlpha (.66f), {}, juce::Colours::transparentBlack, Point (1, 0), true });
        g.fillEllipse (-1, -1, 2, 2);
    }
    juce::ColourGradient cavity (enamel, 0, 0, graphite, 0, 34, false);
    cavity.addColour (.58, juce::Colour (0xff302f30));
    cavity.addColour (.94, juce::Colour (0xff404042));
    g.setGradientFill (cavity);
    g.fillPath (profile.base);
    g.setColour (enamel);
    g.strokePath (profile.base, juce::PathStrokeType (1.2f));

    // Recessed brass shoe, with a narrow highlight along its upper edge.
    const Rect socket (-29, 4, 58, 18);
    g.setColour (engraving.withAlpha (.10f));
    g.fillRoundedRectangle (socket.expanded (1.5f), 7);
    g.setColour (enamel.darker (.65f));
    g.fillRoundedRectangle (socket, 6);
    juce::ColourGradient brass (juce::Colour (0xffdabc8f), 0, 14, juce::Colour (0xff332416), 25, 14, true);
    brass.addColour (.77, juce::Colour (0xff80613f));
    g.setGradientFill (brass);
    g.fillRoundedRectangle ({ -25, 9, 50, 9.5f }, 2.5f);
    g.setGradientFill ({ paper, 0, 10, paper.withAlpha (0.f), 24, 10, true });
    g.fillRect (-24.f, 9.f, 48.f, 1.5f);

    const auto face = juce::Colour (0xff48494a);
    g.setColour (black.withAlpha (.36f));
    g.fillPath (profile.bridge, Transform::translation (0, 1.5f));
    g.setGradientFill ({ face, 0, -8, graphite.brighter (.09f), tensionOffset, -8, true });
    g.fillPath (profile.bridge);
    juce::ColourGradient rim (juce::Colour (0xffd8cdbd), 0, -23, engraving.withAlpha (0.f), 168, -23, true);
    rim.addColour (.32, steel);
    rim.addColour (.71, steelHighlight);
    g.setGradientFill (rim);
    g.strokePath (profile.crown, juce::PathStrokeType (3.2f));

    g.setGradientFill ({ paper.withAlpha (.65f), 0, -23, paper.withAlpha (0.f), 52, -23, true });
    g.strokePath (profile.crown, juce::PathStrokeType (1.5f), Transform::translation (0, -1));

    // The tape passes behind the front lip at the centre of the bridge.
    juce::ColourGradient band (juce::Colour (0xff84807b), 0, 27, tape, tensionOffset, 27, true);
    band.addColour (.35, tape.darker (.32f));
    band.addColour (.80, tape);
    g.setGradientFill (band);
    g.strokePath (profile.ribbon, juce::PathStrokeType (3.6f));
    g.setGradientFill ({ juce::Colour (0xff3d3e40), 0, 27, juce::Colour (0x003d3e40), 71, 27, true });
    g.strokePath (profile.ribbon, juce::PathStrokeType (3), Transform::translation (0, 2));

    const Point lamp (0, -11);
    g.setColour (engraving.withAlpha (.18f));
    g.fillEllipse (centred (lamp, 15));
    g.setColour (enamel);
    g.fillEllipse (centred (lamp, 13));
}

void drawGauge (juce::Graphics& g, float x, float ratio, const char* channel, juce::Colour accent, juce::Colour scaleInk)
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
        g.setColour (over ? red : scaleInk);
        g.strokePath (path, juce::PathStrokeType (over ? 3.4f : 1.35f));
    }
    for (const int db : { -20, -10, -7, -5, -3, -2, -1, 0, 1, 2, 3 })
    {
        const auto value = juce::Decibels::decibelsToGain (static_cast<float> (db));
        const bool major = db == -20 || db == -10 || db == -5 || db == 0 || db == 3;
        const auto ink = db >= 0 ? red : scaleInk;
        g.setColour (ink);
        g.drawLine ({ point (value, 73), point (value, major ? 63 : 68) }, 1.35f);
        if (major) typeset (g, (db > 0 ? "+" : "") + juce::String (db), centred (point (value, 86), 24), 11.5f, ink);
    }
    g.setColour (accent);
    g.drawLine ({ pivot, point (std::clamp (ratio, 0.f, maximum), 78) }, 2.2f);
    g.fillEllipse (centred (pivot, 10));
    typeset (g, channel, centred (pivot.translated (0, 25), 34), 13, scaleInk);
}

void drawLevel (juce::Graphics& g, Rect knob, const Panel& panel, juce::Colour accent, juce::Colour scaleInk, bool custom)
{
    const auto centre = knob.getCentre();
    const auto radius = knob.getWidth() * .5f;
    const auto angle = juce::degreesToRadians (264 * panel.gain - 132);
    for (int i = -15; i <= 15; ++i)
    {
        const auto a = juce::degreesToRadians (static_cast<float> (i) * 8.8f);
        const auto major = i % 3 == 0;
        g.setColour (a <= angle ? accent : scaleInk.withMultipliedAlpha (.46f));
        g.drawLine ({ centre.getPointOnCircumference (radius + 5, a),
                      centre.getPointOnCircumference (radius + (major ? 14 : 10), a) }, major ? 2.1f : 1.35f);
    }
    if (! custom)
    {
        g.setColour (panel.hover == Part::volume || panel.pressed == Part::volume ? juce::Colours::white : paper);
        g.fillEllipse (knob);
    }
    g.setColour (graphite);
    g.drawLine ({ centre.getPointOnCircumference (.49f * radius, angle), centre.getPointOnCircumference (.94f * radius, angle) }, 3.6f);
    typeset (g, "VOLUME", Rect (96, 18).withCentre (centre.translated (0, 67)), 12, scaleInk);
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

void drawReference (juce::Graphics& g, Rect area, const Panel& panel, juce::Colour accent, juce::Colour scaleInk)
{
    const auto x = area.getCentreX();
    typeset (g, "0 VU", centred ({ x, 31 }, 44), 12, scaleInk);
    typeset (g, "dBFS", centred ({ x, 146 }, 44), 11, scaleInk);
    for (int i = 0; i < 3; ++i)
    {
        const auto item = area.withHeight (area.getHeight() / 3).translated (0, static_cast<float> (i) * area.getHeight() / 3);
        const bool active = i == 2 - panel.reference;
        if (active)
        {
            g.setColour (accent);
            g.fillRoundedRectangle (item.reduced (4, 1), 5);
        }
        typeset (g, juce::String (vuReferenceLevelsDb[static_cast<size_t> (i)]), item, 13, active ? enamel : scaleInk);
    }
}

}

bool ArtworkScene::drawTapeButton (juce::Graphics& g, Rect area, Part part, const char* icon, bool enabled,
                                   bool selected, juce::Colour highlight, bool physical)
{
    const bool over = panel.hover == part;
    const bool down = panel.pressed == part && over;
    const bool primary = part == Part::play;
    const bool transport = primary || part == Part::previous || part == Part::next;
    const auto face = (physical ? area : area.reduced (2, 0)).translated (0, transport && down ? 2.f : 0.f);
    const bool custom = drawLayer (g, { "tape.control", icon, part, down ? 1. : 0., selected }, face);
    if (physical && ! custom) return false;
    if (transport)
    {
        if (! custom)
        {
            const auto fill = primary ? highlight : juce::Colour (0xff383c40);
            g.setColour (down ? fill.darker (.25f) : over ? fill.brighter (.22f) : fill);
            g.fillRoundedRectangle (face, 6);
        }
        g.setColour (primary ? enamel : paper);
        drawSymbol (g, face.getCentre(), 9.5f, part, selected);
    }
    else
    {
        const auto centre = area.getCentre();
        if (! custom && (over || selected))
        {
            g.setColour (selected ? highlight.withMultipliedAlpha (.16f) : paper.withAlpha (.12f));
            g.fillRoundedRectangle (face, 6);
        }
        g.setColour ((selected ? highlight : paper).withMultipliedAlpha (enabled ? 1.f : .35f));
        if (const auto path = PlayerComponentCatalog::fallbackIconPath (icon))
            g.strokePath (*path, juce::PathStrokeType (1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                          Transform::translation (centre.x - 12, centre.y - 12 + (panel.pressed == part ? 2.f : 0.f)));
    }
    return true;
}

juce::Point<float> ArtworkScene::Geometry::onDisc (Part part, Point p) const
{
    const auto& plane = vinyl ? record : reels[part == Part::supply ? 0 : 1];
    return p.transformedBy (plane.inverted());
}

ArtworkScene::Part ArtworkScene::Geometry::partAt (Point p) const
{
    if (! insideClip (p)) return Part::none;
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
    const auto progress = frame.hasPosition && panel.duration > 0 ? frame.positionSeconds / panel.duration : frame.progress;
    drawLayer (g, { "tape.display", "display", Part::ruler, progress, frame.playing }, window);
    const auto amber = materials.tapeIndicator.value_or (physical ? juce::Colour (0xffffd395) : printColour (colour()));
    const auto active = panel.hover == Part::ruler || panel.pressed == Part::ruler;
    auto display = physical ? window.reduced (5) : window;
    const auto ruler = display.removeFromBottom (physical ? 18.0f : 14.0f);
    const auto marker = ruler.getX() + ruler.getWidth() * static_cast<float> (progress);
    for (int i = 0; i <= 50; ++i)
    {
        const auto x = ruler.getX() + ruler.getWidth() * static_cast<float> (i) / 50;
        const auto height = i % 5 == 0 ? 7.0f : 4.0f;
        g.setColour (frame.hasPosition && x <= marker ? amber : amber.withMultipliedAlpha (.46f));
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
        g.setColour (amber.withMultipliedAlpha (.76f));
        g.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), physical ? 16.0f : 14.0f, juce::Font::plain));
        g.drawFittedText ("/ " + timeText (panel.duration), time.toNearestInt(), juce::Justification::centredRight, 1);
    }
    display.removeFromRight (6);
    const auto byline = artist.isNotEmpty() ? artist : album;
    const auto song = title.isNotEmpty() ? title : juce::String ("Moonwake");
    g.setColour (materials.tapeText.value_or (physical ? juce::Colour (0xffffebc9) : paper));
    g.setFont (juce::FontOptions (physical ? 21.0f : 19.5f, juce::Font::bold));
    g.drawText (song, byline.isEmpty() ? display : display.removeFromTop (physical ? 28.0f : 26.0f), juce::Justification::centredLeft);
    if (byline.isNotEmpty())
    {
        g.setColour (materials.tapeText.value_or (physical ? amber.withMultipliedAlpha (.9f) : engraving));
        g.setFont (juce::FontOptions (physical ? 17.0f : 15.5f));
        g.drawText (byline, display, juce::Justification::centredLeft);
    }
    return ruler.expanded (0, 4);
}

const juce::Image& ArtworkScene::tapeThumbnail()
{
    if (thumbnail.isNull())
    {
        const auto side = std::min (cover.getWidth(), cover.getHeight());
        const auto square = cover.getBounds().withSizeKeepingCentre (side, side);
        thumbnail = cover.getClippedImage (square).rescaled (256, 256, juce::Graphics::highResamplingQuality);
    }
    return thumbnail;
}

void ArtworkScene::drawTapeThumbnail (juce::Graphics& g, Rect art, Transform controls)
{
    g.setOpacity (1);
    g.drawImage (tapeThumbnail(), art);
    if (otherSleeve)
    {
        g.setOpacity (alternateOpacity);
        g.drawImage (otherSleeve->tapeThumbnail(), art);
        g.setOpacity (1);
    }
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
        shadow (g, front.reduced (14, 4), 17, materials.shadow);
        {
            juce::Graphics::ScopedSaveState face (g);
            g.addTransform (fascia);
            drawPhysicalPanel (g, machine.controlPanel(), frame, levels, controls);
        }
        using Surface = TapeMachineArtwork::Surface;
        geometry.reels = machine.draw (g, tapeArea, frame, reelLabel(),
            [&] (Surface surface, bool right, Rect area, Transform pose)
        {
            if (surface == Surface::deck || surface == Surface::head)
            {
                const bool body = surface == Surface::deck;
                return drawLayer (g, { body ? "tape.body" : "tape.head", body ? "body" : "head",
                                       Part::none, frame.engagement, frame.playing }, area, pose);
            }
            return drawLayer (g, { surface == Surface::reel ? "tape.reel" : "tape.hub",
                                   right ? "takeup" : "supply", right ? Part::takeup : Part::supply,
                                   frame.progress, frame.playing }, area, pose);
        });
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
    drawLayer (g, { "tape.panel", "panel", Part::none, frame.progress, frame.playing }, front.withZeroOrigin());
    const auto highlight = materials.tapeIndicator.value_or (printColour (colour()));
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
        drawTapeButton (g, area, part, icon, enabled, selected, highlight, false);
        return area.transformedBy (controls);
    };
    geometry.shuffle = smallKey (Part::shuffle, "shuffle", panel.canShuffle, panel.shuffled);
    geometry.repeat = smallKey (Part::repeat, panel.repeatOne ? "repeatOne" : "repeat", panel.canRepeat, panel.repeating);
    if (panel.systemSource)
        geometry.processing = smallKey (Part::processing, "power", panel.canOpen, panel.processing);
    else
        geometry.queue = smallKey (Part::queue, "queue", panel.canOpen, panel.queueOpen);

    const auto keyWidth = bank.getWidth() / 3;
    const auto key = [&] (Part part, const char* name)
    {
        const auto cap = bank.removeFromLeft (keyWidth);
        drawTapeButton (g, cap, part, name, true, part == Part::play && frame.playing, highlight, false);
        return cap.transformedBy (controls);
    };
    geometry.previous = key (Part::previous, "previous");
    geometry.play = key (Part::play, "play");
    geometry.next = key (Part::next, "next");
    const auto needle = materials.tapeNeedle.value_or (highlight);
    drawGauge (g, 678, levels.x, "L", needle, materials.tapeEngraving);
    drawGauge (g, 830, levels.y, "R", needle, materials.tapeEngraving);
    const Rect lever (926, 47, 58, 83);
    drawLayer (g, { "tape.control", "reference", Part::reference, .5 * panel.reference }, lever);
    drawReference (g, lever, panel, highlight, materials.tapeEngraving);
    geometry.reference = lever.transformedBy (controls);
    const auto dial = centred ({ 72, 77 }, 76);
    const auto customDial = drawLayer (g, { "tape.control", "volume", Part::volume, panel.gain }, dial);
    drawLevel (g, dial, panel, highlight, materials.tapeEngraving, customDial);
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
    if (! drawLayer (g, { "vinyl.spindle", "spindle", Part::play, panel.progress, playing }, pin))
    {
        g.setColour (enamel.withAlpha (hover ? .9f : 1.f));
        g.fillEllipse (pin);
        g.setColour (engraving.withAlpha (.65f));
        g.drawEllipse (pin, hover ? 1.f : .5f);
    }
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
    const auto customPlinth = drawLayer (g, { "vinyl.plinth", "plinth" }, Rect (500, 420).withCentre ({}));
    if (! customPlinth && turntableBase.isNull())
    {
        const auto base = juce::ImageFileFormat::loadFrom (MoonwakeArtworkData::plinth_png, MoonwakeArtworkData::plinth_pngSize);
        const auto pressing = juce::ImageFileFormat::loadFrom (MoonwakeArtworkData::pressing_png, MoonwakeArtworkData::pressing_pngSize);
        turntableBase = juce::Image (juce::Image::ARGB, 2000, 1680, true, juce::SoftwareImageType());
        juce::Graphics layers (turntableBase);
        juce::DropShadow (materials.shadow.withMultipliedAlpha (.45f), 25, { 0, 20 }).drawForImage (layers, base);
        layers.setOpacity (1);
        layers.drawImageAt (base, 0, 0);
        const auto origin = (centre * 4).roundToInt()
            + turntableBase.getBounds().getCentre() - pressing.getBounds().getCentre();
        layers.drawImageAt (pressing, origin.x, origin.y);
    }
    if (customPlinth)
    {
        const auto pressing = juce::ImageCache::getFromMemory (MoonwakeArtworkData::pressing_png, MoonwakeArtworkData::pressing_pngSize);
        const auto side = static_cast<float> (pressing.getWidth()) * .25f;
        sprite (pressing, centre, side, side);
    }
    else sprite (turntableBase, {}, 500, 420);
    geometry.vinyl = true;
    geometry.record = Transform::scale (150, 150 * squash).translated (centre).followedBy (placement);
    if (label.isNull() || fastLabel != deck.vinyl.fast)
    {
        fastLabel = deck.vinyl.fast;
        label = printedLabel (materials.paper.value_or (colour()), materials.ink,
                              album.isEmpty() ? title : album, artist, false, fastLabel);
    }
    {
        // The dead-wax marks travel under the stationary reflection.
        juce::Graphics::ScopedSaveState rotating (g);
        g.addTransform (Transform::rotation (rotation).scaled (1, squash).translated (centre));
        drawLayer (g, { "vinyl.record", "record", Part::record, panel.progress }, centred ({}, 300));
        g.setColour (materials.reflection.withMultipliedAlpha (.19f));
        for (int i = -1; i <= 1; ++i)
            g.fillRect (static_cast<float> (i) * 2.2f, -57.f, .85f, 2.45f);
        g.setColour (materials.reflection.withMultipliedAlpha (.08f));
        g.drawEllipse (centred ({ .7f, 0 }, 112), .58f);
    }
    turn (g, label, centre, 50, rotation, squash);
    const auto pin = centred (centre, 9.2f);
    if (! drawLayer (g, { "vinyl.spindle", "spindle", Part::none, panel.progress, panel.playing }, pin))
    {
        g.setColour (juce::Colour (0xff191918));
        g.fillEllipse (pin);
        g.setGradientFill ({ juce::Colours::white, centre.translated (-3, -5),
                             juce::Colour (0xff67696b), centre.translated (3, 1), false });
        g.fillEllipse (centred (centre.translated (0, -1.7f), 7.3f));
    }

    const auto pressed = [&] (Part part) { return panel.pressed == part && panel.hover == part; };
    const auto control = [&] (Layer layer, Point origin, int width, int height, Point delta, float turnBy = 0.f)
    {
        const auto area = Rect (static_cast<float> (width), static_cast<float> (height)).withCentre (origin);
        if (drawLayer (g, layer, area, Transform::rotation (turnBy, origin.x, origin.y).translated (delta))) return;
        const auto crop = juce::Rectangle<int> (width * 4, height * 4)
            .withCentre (((origin + Point (250, 210)) * 4).roundToInt());
        const auto image = controls.getClippedImage (crop);
        const auto matrix = Transform::scale (.25f).translated (crop.getPosition().toFloat() * .25f - Point (250, 210))
            .rotated (turnBy, origin.x, origin.y).translated (delta);
        g.setColour (materials.shadow.withMultipliedAlpha (.28f));
        g.drawImageTransformed (image, matrix.translated (1.15f, 2.1f), true);
        g.setOpacity (1);
        g.drawImageTransformed (image, matrix);
    };
    const auto orange = materials.vinylIndicator;
    geometry.play = hit (start, 56, 51);
    geometry.rpm = hit (rpm.translated (13.8f, 3), 52, 30);
    geometry.pitch = hit (pitch, 34, 150);
    geometry.lock = hit (lock, 34, 30);
    geometry.lamp = hit (lamp.translated (9, -4), 45, 37);
    geometry.cue = hit (lever.translated (9, 4), 28, 27);
    geometry.volume = hit (level, 37, 36);
    const auto slide = -deck.vinyl.pitch * (68.16f / 8) * squash;
    geometry.carriage = hit (pitch.translated (0, slide), 34, 19);
    control ({ "vinyl.control", "play", Part::play, deck.key, panel.playing }, start, 47, 45, { 0, 1.7f * deck.key });
    juce::Path arc;
    arc.addCentredArc (ring.x, ring.y, 24.2f, 24.2f * squash, 0, pi * .606f, pi * 1.394f, true);
    g.setColour (orange.withMultipliedAlpha (.9f * deck.pilot));
    g.strokePath (arc, juce::PathStrokeType (1.65f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    const auto ease = [] (float x) { return x * x * (3.f - 2.f * x); };
    control ({ "vinyl.control", "rpm", Part::rpm, deck.selector, deck.vinyl.fast }, rpm, 17, 19, { 27.6f * ease (deck.selector), 0 });
    control ({ "vinyl.control", "pitch", Part::pitch, .5 + deck.vinyl.pitch / 16. }, pitch, 34, 24, { 0, slide });
    control ({ "vinyl.control", "lock", Part::lock, deck.latch, deck.vinyl.locked },
             lock, 21, 22, { 0, pressed (Part::lock) ? 1.8f : deck.latch });
    g.setColour (deck.vinyl.locked || std::abs (deck.vinyl.pitch) < .01f ? orange : graphite);
    g.fillEllipse (centred (led, 3.45f));
    if (deck.latch > 0)
    {
        g.setColour (orange.withMultipliedAlpha (deck.latch));
        g.drawEllipse (centred (lock, 18.7f), 1.45f);
    }
    const auto dial = (panel.gain - .5f) * pi * 1.5f;
    const Point direction { std::sin (dial), -std::cos (dial) * squash };
    drawLayer (g, { "vinyl.control", "volume", Part::volume, panel.gain }, centred (level, 22));
    g.setColour (orange);
    g.drawLine ({ level + direction * 1.6f, level + direction * 8.4f }, 2.15f);
    control ({ "vinyl.control", "cue", Part::cue, lift, panel.playing },
             lever.translated (7, 4), 24, 22, { 0, -lift * 4.7f }, -.68f * lift);
    if (deck.lamp > 0)
    {
        const auto glow = lamp.translated (-20, -34);
        const auto area = centred (glow, 96);
        if (! drawLayer (g, { "vinyl.lampGlow", "lampGlow", Part::lamp, deck.lamp, deck.illuminated }, area))
        {
            g.setGradientFill ({ juce::Colour (0xffffdf9c).withAlpha (.29f * deck.lamp), glow,
                                 juce::Colour (0x00ffd790), glow.translated (48, 0), true });
            g.fillEllipse (area);
        }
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
        control ({ "vinyl.control", "lamp", Part::lamp, deck.lamp, deck.illuminated },
                 lamp.translated (0, -7), 17, 30, { 0, travel * (1 - ease (deck.lamp)) });
    }
    control ({ "vinyl.control", "lampSwitch", Part::lamp, deck.lamp, deck.illuminated },
             lightSwitch, 12, 14, { 0, pressed (Part::lamp) ? 1.4f : 0.f });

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
        g.setColour (orange.withMultipliedAlpha (.68f));
        g.drawEllipse (Rect (diameter, diameter * squash).withCentre (centre), .9f);
    }
    const auto localToView = Transform::fromTargetPoints (0, 0, hinge.x, hinge.y,
        0, VinylArm::reach, end.x, end.y, -VinylArm::reach, 0, cross.x, cross.y);
    if (! drawLayer (g, { "vinyl.arm", "arm", Part::pickup, lift }, VinylArm::skinBounds, localToView))
    {
        g.setColour (materials.shadow.withMultipliedAlpha (.22f));
        g.drawImageTransformed (arm, armPlacement.translated (2, 4 + 5 * lift), true);
        g.setOpacity (1);
        g.drawImageTransformed (arm, armPlacement);
    }
    VinylArm::pickup (geometry.pickup, localToView.followedBy (placement));

    const auto active = panel.pressed != Part::none ? panel.pressed : panel.hover;
    Layer readout { "vinyl.readout", "readout", active };
    auto& value = readout.labelText;
    if (active == Part::pitch || active == Part::rpm || active == Part::lock)
    {
        readout.name = active == Part::pitch ? "pitch" : active == Part::rpm ? "rpm" : "lock";
        readout.value = active == Part::pitch ? .5 + deck.vinyl.pitch / 16.
                      : active == Part::rpm ? deck.selector : deck.latch;
        value = deck.vinyl.fast ? "45 RPM" : "33 1/3 RPM";
        if (deck.vinyl.locked) value += "   LOCK";
        else value += juce::String ("   ") + (deck.vinyl.pitch > 0 ? "+" : "") + juce::String (deck.vinyl.pitch, 2) + "%";
        if (! deck.speedEnabled) value += "   /   Visual only";
    }
    else if (active == Part::volume)
    {
        readout.name = "volume";
        readout.value = panel.gain;
        value = juce::Decibels::toString (juce::Decibels::gainToDecibels (panel.gain), 1);
    }
    else if ((active == Part::pickup || active == Part::record) && panel.duration > 0)
    {
        readout.name = active == Part::pickup ? "pickup" : "record";
        readout.value = panel.progress;
        value = timeText (panel.duration * panel.progress);
    }
    if (value.isNotEmpty())
    {
        const auto pill = Rect (static_cast<float> (value.length()) * 6.25f + 20, 23).withCentre (centre.translated (0, 75));
        if (! drawLayer (g, readout, pill))
        {
            g.setColour (juce::Colour (0xe217191b));
            g.fillRoundedRectangle (pill, 8);
            typeset (g, value, pill, 11, paper);
        }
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
    if (! drawLayer (g, { "tape.body", "body", Part::none, frame.engagement, frame.playing }, shell))
    {
        g.setColour (panel.surface.interpolatedWith (ink, .25f).withAlpha (.48f));
        g.fillRoundedRectangle (shell, 19);
        g.setColour (ink.withAlpha (.14f));
        g.drawRoundedRectangle (shell.reduced (.6f), 18.4f, 1.2f);
        typeset (g, "M O O N W A K E", { 420, 39, 160, 22 }, 14, ink);
    }
    const auto highlight = materials.tapeIndicator.value_or (printColour (colour()));
    const auto oxide = materials.tapeOxide.value_or (juce::Colour (0xff6e4839));
    const auto rollerY = 333 - 8 * frame.engagement;
    const auto tape = materials.tapeOxide.value_or (dark ? juce::Colour (0xffcf9e83) : oxide);
    if (! drawLayer (g, { "tape.head", "head", Part::none, frame.engagement, frame.playing }, { 336, rollerY - 24, 328, 59 }))
        drawTapeHead (g, { 500, rollerY }, tape);
    const auto lamp = centred ({ 500, rollerY - 11 }, 8);
    if (! drawLayer (g, { "tape.indicator", "play", Part::none, frame.engagement, frame.playing }, lamp))
    {
        g.setColour (frame.playing ? highlight : engraving.withAlpha (.44f));
        g.fillEllipse (lamp);
    }
    const auto roller = [&] (Point c)
    {
        g.setColour (enamel);
        g.fillEllipse (centred (c, 33));
        g.setGradientFill ({ juce::Colour (0xff2e3033), c.translated (-6, -14), enamel, c.translated (6, 14), false });
        g.fillEllipse (centred (c, 30));

        const auto cap = centred (c, 22);
        g.setColour (materials.tapeRoller);
        g.fillEllipse (cap);
        g.setGradientFill ({ steelHighlight, c.translated (-3.5f, -10),
                             steelHighlight.withAlpha (0.f), c.translated (-1, -3), false });
        g.drawEllipse (cap, 1.2f);
    };
    for (const auto supply : { true, false })
    {
        const auto direction = supply ? -1.0f : 1.0f;
        const Point reelCentre { 500 + 242 * direction, 182 };
        const Point guide { 500 + 440 * direction, 308 }, tension { 500 + tensionOffset * direction, rollerY };
        constexpr float plateRadius = 158;
        geometry.reels[supply ? 0 : 1] = Transform::scale (plateRadius).translated (reelCentre).followedBy (placement);
        const auto radius = static_cast<float> (TapeMachineArtwork::tapeRadius (frame.progress, supply)) * 788;
        const auto angle = static_cast<float> (supply ? -frame.supplyAngle : -frame.takeupAngle);
        const auto orient = Transform::rotation (angle, reelCentre.x, reelCentre.y);
        const auto rotating = [&] (const char* slot, float diameter)
        {
            return drawLayer (g, { slot, supply ? "supply" : "takeup", supply ? Part::supply : Part::takeup,
                                   frame.progress, frame.playing }, centred (reelCentre, diameter), orient);
        };
        const auto delta = guide - reelCentre;
        const auto theta = std::atan2 (delta.y, delta.x) - direction * std::acos ((radius - 16) / delta.getDistanceFromOrigin());
        const Point normal { std::cos (theta), std::sin (theta) };
        juce::Path path;
        path.startNewSubPath (reelCentre + normal * radius);
        path.lineTo (guide + normal * 16);
        path.addCentredArc (guide.x, guide.y, 16, 16, 0, theta + pi * .5f, pi);
        path.lineTo (tension.translated (0, 15));
        g.setColour (tape);
        g.strokePath (path, juce::PathStrokeType (3.6f));
        roller (guide);
        roller (tension);
        g.setColour (enamel);
        g.fillEllipse (centred (reelCentre, 2 * plateRadius));
        g.setColour (oxide);
        g.fillEllipse (centred (reelCentre, 2 * radius));
        if (! rotating ("tape.reel", 2 * plateRadius))
        {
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
                g.setColour (i % 5 == 0 ? paper : materials.tapeEngraving.withMultipliedAlpha (.52f));
                g.drawLine ({ reelCentre.getPointOnCircumference (plateRadius - 12, a),
                              reelCentre.getPointOnCircumference (plateRadius - (i % 5 == 0 ? 19 : 15), a) }, i % 5 == 0 ? 1.75f : 1.f);
            }
        }
        if (supply) turn (g, reelLabel(), reelCentre, 81, angle);
        else
        {
            g.setColour (enamel);
            g.fillEllipse (centred (reelCentre, 154));
            g.setColour (engraving.withAlpha (.5f));
            for (auto r : { 137.f, 151.f }) g.drawEllipse (centred (reelCentre, r), 1.2f);
        }
        if (rotating ("tape.hub", 84)) continue;
        g.setColour (paper);
        g.fillEllipse (centred (reelCentre, 84));
        g.setColour (graphite);
        g.fillEllipse (centred (reelCentre, 71));
        juce::Path key;
        key.addRoundedRectangle (Rect (48, 10).withCentre (reelCentre), 3);
        g.setColour (paper);
        g.fillPath (key, orient);
        g.setColour (highlight);
        g.fillEllipse (centred (reelCentre.getPointOnCircumference (84, angle), 6));
    }
}
