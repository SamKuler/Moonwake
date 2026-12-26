#include "TapeMachineArtwork.h"
#include "MoonwakeArtworkResources.h"

#include <array>
#include <atomic>
#include <cmath>
#include <map>

namespace
{
constexpr float units = 100.0f;
constexpr double hubRadius = 0.070, fullRadius = 0.183;
using Point = juce::Point<float>;
using Rect = juce::Rectangle<float>;

struct Layer
{
    juce::Image image;
    std::vector<juce::Image> frames;
    Point pivot, anchor;
    float height = 0, pixelsPerUnit = 200;
    double periodDegrees = 0, stepDegrees = 0;
    juce::var description;
    mutable juce::Image interpolated;

    const juce::Image& frame (double value) const
    {
        if (frames.empty()) return image;
        if (periodDegrees <= 0)
        {
            const auto position = juce::jlimit (0.0, 1.0, value) * static_cast<double> (frames.size() - 1);
            return frames[static_cast<size_t> (std::llround (position))];
        }
        auto degrees = std::fmod (juce::radiansToDegrees (value), periodDegrees);
        if (degrees < 0) degrees += periodDegrees;
        const auto phase = degrees / stepDegrees;
        const auto index = static_cast<size_t> (phase);
        const auto& a = frames[index % frames.size()];
        const auto& b = frames[(index + 1) % frames.size()];
        const auto amount = static_cast<juce::uint32> (std::lround ((phase - std::floor (phase)) * 256));
        if (amount == 0) return a;
        if (amount == 256) return b;

        // The spindle, rim and specular highlights are fixed in camera space.
        // Blend premultiplied pixels so both edges of each opening move together.
        juce::Image::BitmapData from (a, juce::Image::BitmapData::readOnly);
        juce::Image::BitmapData to (b, juce::Image::BitmapData::readOnly);
        juce::Image::BitmapData dst (interpolated, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < dst.height; ++y)
        {
            const auto* left = reinterpret_cast<const juce::PixelARGB*> (from.getLinePointer (y));
            const auto* right = reinterpret_cast<const juce::PixelARGB*> (to.getLinePointer (y));
            auto* result = reinterpret_cast<juce::PixelARGB*> (dst.getLinePointer (y));
            for (int x = 0; x < dst.width; ++x)
            {
                auto pixel = left[x];
                pixel.tween (right[x], amount);
                result[x] = pixel;
            }
        }
        return interpolated;
    }
};

struct TapeAssets
{
    explicit TapeAssets (const char* contractResource = "assetcontract_json")
    {
        int size = 0;
        const auto* data = MoonwakeArtworkData::getNamedResource (contractResource, size);
        if (data == nullptr) return;
        contract = juce::JSON::parse (juce::String::fromUTF8 (data, size));
        const auto projection = contract["projection"];
        sinElevation = static_cast<float> (projection["sinElevation"]);
        cosElevation = static_cast<float> (projection["cosElevation"]);
        targetY = static_cast<float> (projection["target"][1]);
        targetZ = static_cast<float> (projection["target"][2]);
        distance = static_cast<float> (projection["distance"]);
        focal = static_cast<float> (projection["focalWorld"]);
        for (const auto* name : { "tape_panel", "tape_deck_lower", "tape_front_kit", "tape_plate_left_atlas", "tape_plate_right_atlas",
                                 "tape_hub_left_atlas", "tape_hub_right_atlas", "tape_pack_top_left", "tape_pack_top_right",
                                 "tape_pack_side_left", "tape_pack_side_right", "tape_rear_material_left", "tape_rear_material_right" })
            load (name);
        // Native image backends prepare their drawing representation lazily.
        // Build it alongside decoding before publishing any images to the UI.
        juce::Image target (juce::Image::ARGB, 1, 1, true, juce::NativeImageType());
        juce::Graphics graphics (target);
        for (const auto& [name, layer] : layers)
        {
            juce::ignoreUnused (name);
            graphics.drawImageAt (layer.image, 0, 0);
        }
    }

    void load (const char* name)
    {
        const auto description = contract["assets"][name];
        if (description.isVoid()) return;
        int size = 0;
        const auto resourceName = description["file"].toString().replaceCharacter ('.', '_');
        const auto* data = MoonwakeArtworkData::getNamedResource (resourceName.toRawUTF8(), size);
        if (data == nullptr) return;
        Layer layer;
        layer.image = juce::ImageFileFormat::loadFrom (data, static_cast<size_t> (size));
        layer.description = description;
        if (description.hasProperty ("worldAnchor") && description["scalePolicy"].toString() != "UV-mapped")
        {
            const auto pivot = description["pivotPixels"], anchor = description["worldAnchor"];
            layer.pivot = { static_cast<float> (pivot[0]), static_cast<float> (pivot[1]) };
            layer.anchor = { static_cast<float> (anchor[0]), static_cast<float> (anchor[1]) };
            layer.height = static_cast<float> (anchor[2]);
            layer.pixelsPerUnit = static_cast<float> (description["exportPPU"]);
        }
        const auto count = static_cast<int> (description["frameCount"]);
        if (count > 0)
        {
            const int width = description["frameSize"][0], height = description["frameSize"][1];
            const int columns = description["columns"];
            if (description["kind"].toString() == "phase-atlas")
            {
                layer.periodDegrees = static_cast<double> (description["periodDegrees"]);
                layer.stepDegrees = static_cast<double> (description["stepDegrees"]);
                layer.image = layer.image.convertedToFormat (juce::Image::ARGB);
                layer.interpolated = juce::Image (juce::Image::ARGB, width, height, false);
            }
            layer.frames.reserve (static_cast<size_t> (count));
            for (int index = 0; index < count; ++index)
                layer.frames.push_back (layer.image.getClippedImage ({ index % columns * width, index / columns * height, width, height }));
        }
        layers.emplace (name, std::move (layer));
    }

    const Layer& layer (const juce::String& name) const
    {
        const auto found = layers.find (name);
        if (found != layers.end()) return found->second;
        static const Layer empty;
        return empty;
    }

    Point project (Point plane, float height) const
    {
        const auto dy = plane.y - targetY, dz = height - targetZ;
        const auto scale = units * focal / (distance + dy * cosElevation - dz * sinElevation);
        return { plane.x * scale, -(dy * sinElevation + dz * cosElevation) * scale };
    }

    Point eyeOnDeck() const { return { 0, targetY - distance * cosElevation }; }

    Point position (const char* name) const
    {
        const auto value = contract["layout"][name];
        return { static_cast<float> (value[0]), static_cast<float> (value[1]) };
    }

    float dimension (const char* part, const char* value) const
    { return static_cast<float> (contract["physicalDimensions"][part][value]); }

    juce::AffineTransform plane (Point centre, float height) const
    {
        const auto origin = project (centre, height);
        const auto axis = [&] (Point d) { return (project (centre + d, height) - project (centre - d, height)) * .5f; };
        const auto x = axis ({ 1, 0 }), y = axis ({ 0, -1 });
        return { x.x, y.x, origin.x, x.y, y.y, origin.y };
    }

    void draw (juce::Graphics& g, const char* name, double value = 0) const
    {
        const auto& part = layer (name);
        const auto& image = part.frame (value);
        if (image.isNull()) return;
        const auto scale = units / part.pixelsPerUnit;
        const auto origin = project (part.anchor, part.height) - part.pivot * scale;
        g.setOpacity (1);
        g.drawImageTransformed (image, juce::AffineTransform::scale (scale).translated (origin));
    }

    juce::var contract;
    std::map<juce::String, Layer> layers;
    float sinElevation, cosElevation, targetY, targetZ, distance, focal;
};

void drawPack (juce::Graphics& g, const TapeAssets& art, Point centre, float radius, bool right)
{
    const auto zTop = art.dimension ("tape", "topZ"), zBottom = art.dimension ("tape", "bottomZ");
    // The wall ends at the two eye tangents. Its upper and lower edges have different
    // projected centres, so a translated ellipse would expose gaps at the outer rim.
    const auto density = g.getInternalContext().getPhysicalPixelScaleFactor();
    const auto eye = art.eyeOnDeck() - centre;
    const auto facing = std::atan2 (eye.y, eye.x);
    const auto extent = std::acos (radius / eye.getDistanceFromOrigin());
    const auto rim = [=] (float angle) { return centre + Point (std::cos (angle), std::sin (angle)) * radius; };
    constexpr size_t segments = 80;
    struct Edge { Point top, bottom; float u; };
    std::array<Edge, segments + 1> edges;
    juce::Path top, wall;
    for (size_t i = 0; i <= segments; ++i)
    {
        const auto angle = extent * (2.0f * static_cast<float> (i) / segments - 1.0f);
        const auto pt = rim (facing + angle);
        auto& edge = edges[i];
        edge = { art.project (pt, zTop), art.project (pt, zBottom), (1.0f + std::sin (angle)) * 0.5f };
        // Let the two antialiased masks overlap by one device pixel along their shared edge.
        const auto underlap = edge.top.translated (0, 1.0f / density);
        if (i == 0)
        {
            wall.startNewSubPath (edge.top);
            top.startNewSubPath (underlap);
        }
        else
        {
            wall.lineTo (edge.top);
            top.lineTo (underlap);
        }
    }
    for (auto it = edges.rbegin(); it != edges.rend(); ++it) wall.lineTo (it->bottom);
    wall.closeSubPath();
    for (size_t i = 1; i < segments; ++i)
        top.lineTo (art.project (rim (facing + extent + (juce::MathConstants<float>::twoPi - 2 * extent)
            * static_cast<float> (i) / segments), zTop));
    top.closeSubPath();
    {
        juce::Graphics::ScopedSaveState surface (g);
        g.reduceClipRegion (top);
        art.draw (g, right ? "tape_pack_top_right" : "tape_pack_top_left");
    }
    const auto& side = art.layer (right ? "tape_pack_side_right" : "tape_pack_side_left").image;
    if (side.isNull()) return;
    // A single coverage mask keeps antialiasing on the cylinder perimeter.
    // The material field varies continuously with surface normal and height.
    const auto area = wall.getBounds().expanded (1 / density);
    const int width = static_cast<int> (std::ceil (area.getWidth() * density));
    const int height = static_cast<int> (std::ceil (area.getHeight() * density));
    juce::Image field (juce::Image::RGB, width, height, true, juce::SoftwareImageType());
    {
        juce::Image::BitmapData source (side, juce::Image::BitmapData::readOnly);
        juce::Image::BitmapData target (field, juce::Image::BitmapData::writeOnly);
        const auto px = area.getWidth() / static_cast<float> (width);
        const auto py = area.getHeight() / static_cast<float> (height);
        size_t next = 1;
        for (int x = 0; x < width; ++x)
        {
            const auto worldX = area.getX() + (static_cast<float> (x) + 0.5f) * px;
            while (next < segments && edges[next].top.x < worldX) ++next;
            const auto& a = edges[next - 1];
            const auto& b = edges[next];
            const auto t = juce::jlimit (0.0f, 1.0f, (worldX - a.top.x) / (b.top.x - a.top.x));
            const auto curveTop = std::lerp (a.top.y, b.top.y, t);
            const auto depth = std::lerp (a.bottom.y, b.bottom.y, t) - curveTop;
            const auto sourceX = std::lerp (a.u, b.u, t) * static_cast<float> (source.width - 1);
            const auto x0 = static_cast<int> (sourceX), x1 = juce::jmin (source.width - 1, x0 + 1);
            const auto fractionX = sourceX - static_cast<float> (x0);
            // Only shade the tape band. Include the steep silhouette at both tangent points.
            const auto padding = 2.0f + std::abs (b.top.y - a.top.y) / (b.top.x - a.top.x) * px / py;
            const auto firstRow = juce::jmax (0, static_cast<int> ((curveTop - area.getY()) / py - padding));
            const auto lastRow = juce::jmin (height, static_cast<int> ((curveTop + depth - area.getY()) / py + padding) + 1);
            for (int y = firstRow; y < lastRow; ++y)
            {
                const auto worldY = area.getY() + (static_cast<float> (y) + 0.5f) * py;
                const auto sourceY = juce::jlimit (0.0f, 1.0f, (worldY - curveTop) / depth) * static_cast<float> (source.height - 1);
                const auto y0 = static_cast<int> (sourceY), y1 = juce::jmin (source.height - 1, y0 + 1);
                const auto upper = source.getPixelColour (x0, y0).interpolatedWith (source.getPixelColour (x1, y0), fractionX);
                const auto lower = source.getPixelColour (x0, y1).interpolatedWith (source.getPixelColour (x1, y1), fractionX);
                target.setPixelColour (x, y, upper.interpolatedWith (lower, sourceY - static_cast<float> (y0)));
            }
        }
    }
    g.setFillType (juce::FillType (field, juce::AffineTransform::scale (area.getWidth() / static_cast<float> (width),
        area.getHeight() / static_cast<float> (height)).translated (area.getPosition())));
    g.fillPath (wall);
}

struct RearRun
{
    juce::Path path;
};

RearRun rearRun (Point reel, Point guide, float packRadius, float guideRadius, bool right)
{
    // The outer guide is outside the maximum pack radius. The variable
    // common tangent and its entry arc remain behind both contact cylinders.
    const auto delta = guide - reel;
    const auto phi = std::atan2 (delta.y, delta.x);
    const auto turn = std::acos ((packRadius - guideRadius) / delta.getDistanceFromOrigin());
    const auto angle = phi + (right ? turn : -turn);
    const Point normal (std::cos (angle), std::sin (angle));
    RearRun run;
    run.path.startNewSubPath (reel + normal * packRadius);
    run.path.lineTo (guide + normal * guideRadius);
    const auto end = right ? 0.0f : -juce::MathConstants<float>::pi;
    const auto sweep = std::remainder (end - angle, juce::MathConstants<float>::twoPi);
    constexpr int divisions = 24;
    for (int index = 1; index <= divisions; ++index)
    {
        const auto bearing = angle + sweep * static_cast<float> (index) / divisions;
        run.path.lineTo (guide + Point (std::cos (bearing), std::sin (bearing)) * guideRadius);
    }
    return run;
}

void drawRearRun (juce::Graphics& g, const TapeAssets& art, Point reel, Point guide, float radius, bool right)
{
    const auto halfThickness = art.dimension ("tape", "thicknessWorld") * 0.5f;
    const auto run = rearRun (reel, guide, radius + halfThickness,
                             art.dimension ("guide_short", "barrelContactRadius") + halfThickness, right);
    std::vector<Point> points;
    juce::PathFlatteningIterator iterator (run.path);
    while (iterator.next())
    {
        if (points.empty()) points.push_back ({ iterator.x1, iterator.y1 });
        points.push_back ({ iterator.x2, iterator.y2 });
    }
    const auto& surface = art.layer (right ? "tape_rear_material_right" : "tape_rear_material_left").image;
    if (surface.isNull()) return;
    const auto zTop = art.dimension ("tape", "topZ"), zBottom = art.dimension ("tape", "bottomZ");
    float length = 0;
    for (size_t index = 1; index < points.size(); ++index) length += points[index - 1].getDistanceFrom (points[index]);
    float distance = 0;
    for (size_t index = 1; index < points.size(); ++index)
    {
        const auto next = distance + points[index - 1].getDistanceFrom (points[index]);
        const auto a = art.project (points[index - 1], zTop), b = art.project (points[index], zTop);
        const auto c = art.project (points[index - 1], zBottom), d = art.project (points[index], zBottom);
        juce::Path face;
        face.startNewSubPath (a); face.lineTo (b); face.lineTo (d); face.lineTo (c); face.closeSubPath();
        const auto map = juce::AffineTransform::fromTargetPoints (distance / length * static_cast<float> (surface.getWidth()), 0, a.x, a.y,
            next / length * static_cast<float> (surface.getWidth()), 0, b.x, b.y,
            distance / length * static_cast<float> (surface.getWidth()), static_cast<float> (surface.getHeight()), c.x, c.y);
        g.setFillType (juce::FillType (surface, map));
        g.fillPath (face);
        distance = next;
    }
}
}

struct TapeMachineArtwork::Resources final : juce::ChangeBroadcaster
{
    ~Resources() override { worker.removeAllJobs (true, -1); }

    void prepare()
    {
        if (requested) return;
        requested = true;
        worker.addJob ([this]
        {
            images = std::make_unique<TapeAssets>();
            ready.store (true, std::memory_order_release);
            sendChangeMessage();
        });
    }

    const TapeAssets* get() const
    {
        return ready.load (std::memory_order_acquire) ? images.get() : nullptr;
    }

    const TapeAssets& forDrawing()
    {
        if (const auto* full = get())
        {
            startupImages.reset();
            return *full;
        }
        // The small atlas retains every mechanical pose and uses the same world
        // anchors. Loading the full atlas changes detail without changing motion.
        if (startupImages == nullptr)
            startupImages = std::make_unique<TapeAssets> ("startupcontract_json");
        return *startupImages;
    }

    std::unique_ptr<TapeAssets> images;
    std::unique_ptr<TapeAssets> startupImages;
    std::atomic<bool> ready { false };
    bool requested = false;
    juce::ThreadPool worker { juce::ThreadPool::Options().withNumberOfThreads (1)
        .withThreadName ("Tape artwork").withDesiredThreadPriority (juce::Thread::Priority::low) };
};

TapeMachineArtwork::TapeMachineArtwork() { resources->addChangeListener (this); }
TapeMachineArtwork::~TapeMachineArtwork() { resources->removeChangeListener (this); }
void TapeMachineArtwork::prepare() { resources->prepare(); }
bool TapeMachineArtwork::isReady() const { return resources->get() != nullptr; }
void TapeMachineArtwork::changeListenerCallback (juce::ChangeBroadcaster*)
{
    if (onReady) onReady();
}

TapeMachineArtwork::ControlPanel TapeMachineArtwork::controlPanel() const
{
    const auto& layer = resources->forDrawing().layer ("tape_panel");
    return { layer.image, layer.description["layout"] };
}

TapeMachineArtwork::ReelPlanes TapeMachineArtwork::draw (juce::Graphics& g, Rect bounds, const Frame& frame,
                                                        const juce::Image& reelLabel, const SurfacePainter& paint)
{
    if (bounds.isEmpty()) return {};
    const auto& art = resources->forDrawing();
    const auto& deck = art.layer ("tape_deck_lower");
    const auto visible = deck.description["visibleBounds"];
    const auto pixelScale = units / deck.pixelsPerUnit;
    const auto deckOrigin = art.project (deck.anchor, deck.height) - deck.pivot * pixelScale;
    const auto contentLeft = deckOrigin.x + static_cast<float> (visible[0]) * pixelScale;
    const auto contentWidth = static_cast<float> (visible[2]) * pixelScale;
    const auto contentBottom = deckOrigin.y + (static_cast<float> (visible[1]) + static_cast<float> (visible[3])) * pixelScale;
    const auto& reel = art.layer ("tape_plate_left_atlas");
    const auto contentTop = -units * static_cast<float> (reel.description["worldProjectionBounds"][3]);
    const auto scale = juce::jmin (bounds.getWidth() / contentWidth, bounds.getHeight() / (contentBottom - contentTop));
    juce::Graphics::ScopedSaveState saved (g);
    const auto placement = juce::AffineTransform::scale (scale).translated (
        bounds.getCentreX() - (contentLeft + contentWidth * 0.5f) * scale, bounds.getBottom() - contentBottom * scale);
    g.addTransform (placement);
    const auto left = art.position ("reel_left"), right = art.position ("reel_right");
    const auto leftRadius = static_cast<float> (tapeRadius (frame.progress, true) * 10);
    const auto rightRadius = static_cast<float> (tapeRadius (frame.progress, false) * 10);
    const auto linear = [&] (Surface surface, const char* name)
    {
        // Projected extents stay fixed during the startup-to-full atlas swap.
        if (paint)
        {
            const auto box = art.layer (name).description["worldProjectionBounds"];
            const float x0 = box[0], y0 = box[1], x1 = box[2], y1 = box[3];
            if (paint (surface, false, Rect (x0, -y1, x1 - x0, y1 - y0) * units, {})) return;
        }
        art.draw (g, name, frame.engagement);
    };
    const auto plateZ = art.dimension ("reel", "plateZ");
    const auto radius = art.dimension ("reel", "radius");
    const ReelPlanes reels { art.plane (left, plateZ), art.plane (right, plateZ) };
    const auto rotating = [&] (Surface surface, bool takeup, const char* name)
    {
        const auto angle = takeup ? frame.takeupAngle : frame.supplyAngle;
        if (paint)
        {
            const auto r = units * (surface == Surface::reel ? radius : reelLabelRadius * 316 / 512);
            const auto pose = juce::AffineTransform::scale (1 / units).rotated (static_cast<float> (-angle))
                .followedBy (reels[takeup ? 1 : 0]);
            if (paint (surface, takeup, { -r, -r, 2 * r, 2 * r }, pose)) return;
        }
        art.draw (g, name, angle);
    };
    linear (Surface::deck, "tape_deck_lower");
    drawRearRun (g, art, left, art.position ("guide_short"), leftRadius, false);
    drawRearRun (g, art, right, art.position ("guide_short_right"), rightRadius, true);
    drawPack (g, art, left, leftRadius, false);
    drawPack (g, art, right, rightRadius, true);
    rotating (Surface::reel, false, "tape_plate_left_atlas");
    rotating (Surface::reel, true, "tape_plate_right_atlas");
    if (reelLabel.isValid())
    {
        const auto half = static_cast<float> (reelLabel.getWidth()) * .5f;
        g.drawImageTransformed (reelLabel, juce::AffineTransform::translation (-half, -half)
            .scaled (reelLabelRadius / half).rotated (static_cast<float> (-frame.supplyAngle))
            .followedBy (art.plane (left, plateZ + .026f)));
    }
    rotating (Surface::hub, false, "tape_hub_left_atlas");
    rotating (Surface::hub, true, "tape_hub_right_atlas");
    linear (Surface::head, "tape_front_kit");
    const auto unitDisc = juce::AffineTransform::scale (radius);
    return { unitDisc.followedBy (reels[0]).followedBy (placement),
             unitDisc.followedBy (reels[1]).followedBy (placement) };
}

double TapeMachineArtwork::tapeRadius (double progress, bool supply)
{
    const auto amount = supply ? 1.0 - juce::jlimit (0.0, 1.0, progress) : juce::jlimit (0.0, 1.0, progress);
    return std::sqrt (hubRadius * hubRadius + (fullRadius * fullRadius - hubRadius * hubRadius) * amount);
}
