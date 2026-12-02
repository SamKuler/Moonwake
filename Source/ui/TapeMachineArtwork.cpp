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
    double periodDegrees = 360, stepDegrees = 3;
    juce::var description;

    const juce::Image& frame (double value) const
    {
        if (frames.empty()) return image;
        if (description["kind"].toString() == "linear-atlas")
        {
            const auto position = juce::jlimit (0.0, 1.0, value) * static_cast<double> (frames.size() - 1);
            return frames[static_cast<size_t> (std::llround (position))];
        }
        auto degrees = std::fmod (juce::radiansToDegrees (value), periodDegrees);
        if (degrees < 0) degrees += periodDegrees;
        const auto index = static_cast<size_t> (std::llround (degrees / stepDegrees)) % frames.size();
        return frames[index];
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
        for (const auto* name : { "tape_deck_lower", "tape_front_kit", "tape_plate_left_atlas", "tape_plate_right_atlas",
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
        if (description["scalePolicy"].toString() != "UV-mapped")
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
    { return { plane.x * units, -(plane.y * sinElevation + height * cosElevation) * units }; }

    Point position (const char* name) const
    {
        const auto value = contract["layout"][name];
        return { static_cast<float> (value[0]), static_cast<float> (value[1]) };
    }

    float dimension (const char* part, const char* value) const
    { return static_cast<float> (contract["physicalDimensions"][part][value]); }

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
    float sinElevation = 0.3090169944f, cosElevation = 0.9510565163f;
};

void drawPack (juce::Graphics& g, const TapeAssets& art, Point centre, float radius, bool right)
{
    const auto zTop = art.dimension ("tape", "topZ"), zBottom = art.dimension ("tape", "bottomZ");
    const auto topCentre = art.project (centre, zTop);
    {
        juce::Graphics::ScopedSaveState surface (g);
        juce::Path mask;
        mask.addEllipse (topCentre.x - radius * units, topCentre.y - radius * units * art.sinElevation,
                         radius * units * 2, radius * units * art.sinElevation * 2);
        g.reduceClipRegion (mask);
        art.draw (g, right ? "tape_pack_top_right" : "tape_pack_top_left");
    }
    const auto& side = art.layer (right ? "tape_pack_side_right" : "tape_pack_side_left").image;
    if (side.isNull()) return;
    const auto rx = radius * units, ry = rx * art.sinElevation;
    const auto depth = (zTop - zBottom) * units * art.cosElevation;
    const auto cx = topCentre.x, cy = topCentre.y;
    constexpr float kappa = 0.55228475f;
    juce::Path wall;
    wall.startNewSubPath (cx - rx, cy);
    wall.cubicTo (cx - rx, cy + kappa * ry, cx - kappa * rx, cy + ry, cx, cy + ry);
    wall.cubicTo (cx + kappa * rx, cy + ry, cx + rx, cy + kappa * ry, cx + rx, cy);
    wall.lineTo (cx + rx, cy + depth);
    wall.cubicTo (cx + rx, cy + depth + kappa * ry, cx + kappa * rx, cy + depth + ry, cx, cy + depth + ry);
    wall.cubicTo (cx - kappa * rx, cy + depth + ry, cx - rx, cy + depth + kappa * ry, cx - rx, cy + depth);
    wall.closeSubPath();

    // A single coverage mask keeps antialiasing on the cylinder perimeter.
    // The material field varies continuously with surface normal and height.
    const auto density = g.getInternalContext().getPhysicalPixelScaleFactor();
    const auto area = wall.getBounds().expanded (1 / density);
    const int width = static_cast<int> (std::ceil (area.getWidth() * density));
    const int height = static_cast<int> (std::ceil (area.getHeight() * density));
    juce::Image field (juce::Image::RGB, width, height, false, juce::SoftwareImageType());
    {
        juce::Image::BitmapData source (side, juce::Image::BitmapData::readOnly);
        juce::Image::BitmapData target (field, juce::Image::BitmapData::writeOnly);
        for (int x = 0; x < width; ++x)
        {
            const auto worldX = area.getX() + (static_cast<float> (x) + 0.5f) * area.getWidth() / static_cast<float> (width);
            const auto normalX = juce::jlimit (-1.0f, 1.0f, (worldX - cx) / rx);
            const auto curveTop = cy + ry * std::sqrt (juce::jmax (0.0f, 1 - normalX * normalX));
            const auto sourceX = (normalX + 1) * 0.5f * static_cast<float> (source.width - 1);
            const auto x0 = static_cast<int> (sourceX), x1 = juce::jmin (source.width - 1, x0 + 1);
            const auto fractionX = sourceX - static_cast<float> (x0);
            for (int y = 0; y < height; ++y)
            {
                const auto worldY = area.getY() + (static_cast<float> (y) + 0.5f) * area.getHeight() / static_cast<float> (height);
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

void TapeMachineArtwork::draw (juce::Graphics& g, Rect bounds, const Frame& frame)
{
    if (bounds.isEmpty()) return;
    const auto& art = resources->forDrawing();
    const auto& deck = art.layer ("tape_deck_lower");
    const auto visible = deck.description["visibleBounds"];
    const auto pixelScale = units / deck.pixelsPerUnit;
    const auto deckOrigin = art.project (deck.anchor, deck.height) - deck.pivot * pixelScale;
    const auto contentLeft = deckOrigin.x + static_cast<float> (visible[0]) * pixelScale;
    const auto contentWidth = static_cast<float> (visible[2]) * pixelScale;
    const auto contentBottom = deckOrigin.y + (static_cast<float> (visible[1]) + static_cast<float> (visible[3])) * pixelScale;
    constexpr float contentTop = -202;
    const auto scale = juce::jmin (bounds.getWidth() / contentWidth, bounds.getHeight() / (contentBottom - contentTop));
    juce::Graphics::ScopedSaveState saved (g);
    g.addTransform (juce::AffineTransform::scale (scale).translated (
        bounds.getCentreX() - (contentLeft + contentWidth * 0.5f) * scale, bounds.getBottom() - contentBottom * scale));
    const auto left = art.position ("reel_left"), right = art.position ("reel_right");
    const auto leftRadius = static_cast<float> (tapeRadius (frame.progress, true) * 10);
    const auto rightRadius = static_cast<float> (tapeRadius (frame.progress, false) * 10);
    art.draw (g, "tape_deck_lower", frame.engagement);
    drawRearRun (g, art, left, art.position ("guide_short"), leftRadius, false);
    drawRearRun (g, art, right, art.position ("guide_short_right"), rightRadius, true);
    drawPack (g, art, left, leftRadius, false);
    drawPack (g, art, right, rightRadius, true);
    art.draw (g, "tape_plate_left_atlas", frame.supplyAngle);
    art.draw (g, "tape_plate_right_atlas", frame.takeupAngle);
    art.draw (g, "tape_hub_left_atlas", frame.supplyAngle);
    art.draw (g, "tape_hub_right_atlas", frame.takeupAngle);
    art.draw (g, "tape_front_kit", frame.engagement);
}

double TapeMachineArtwork::tapeRadius (double progress, bool supply)
{
    const auto amount = supply ? 1.0 - juce::jlimit (0.0, 1.0, progress) : juce::jlimit (0.0, 1.0, progress);
    return std::sqrt (hubRadius * hubRadius + (fullRadius * fullRadius - hubRadius * hubRadius) * amount);
}
