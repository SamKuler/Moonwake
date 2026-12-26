#pragma once

#include "PlotCameraControls.h"
#include "SpeakerRoomGeometry.h"
#include "audio/ObjectScene.h"

#include <array>
#include <optional>
#include <span>
#include <vector>

class JuceSkinAdapter;
namespace juce { class Component; class TextButton; }

namespace SpatialRoom
{
inline constexpr PlotCamera home { -0.24f, 0.62f, 1.0f };
inline constexpr Position seat { 0, floorY, 0 };
inline constexpr float compassRadius = .52f;
inline PlotCamera dragRoom (PlotCamera start, float dx, float dy)
{
    // Move the near side of the room with the pointer.
    auto result = start;
    PlotCameraControls::orbit (result, start, -dx, -dy);
    return result;
}
enum class Mode { speakers, objects, combined, panner };

struct InspectorLayout
{
    static constexpr int gutter = 8, vertical = 8;
    int inset = 12, rowHeight = 28, gap = 4, portRowHeight = 36, objectRowHeight = 38;

    int pitch() const { return rowHeight + gap; }

    // The viewport reserves the scrollbar gutter even on pages that fit.
    juce::Rectangle<int> content (juce::Rectangle<int> area) const
    {
        return area.withTrimmedLeft (inset).withTrimmedRight (inset - gutter).reduced (0, vertical);
    }

    juce::Rectangle<int> row (juce::Rectangle<int>& area, int height = 0) const
    {
        auto result = area.removeFromTop (height > 0 ? height : rowHeight);
        area.removeFromTop (gap);
        return result;
    }
};

struct Style
{
    juce::Font font { juce::FontOptions {} };
    juce::Font title { font }, heading { font }, gain { font }, peak { font };
    juce::Colour ink, muted, well, surface, bed, height, bass, hold, clip;

    using Tint = std::optional<juce::Colour>;
    InspectorLayout panel;
    struct Frame
    {
        int captionHeight = 36, footerHeight = 30, sidebarWidth = 0, meterHeight = 32;
        float meterThickness = 4;
        Tint divider, meterTrack, objectList;
    } frame;
    struct Grid
    {
        Tint floor, overhead, outline, lines, axes, volume, projection;
        float lineWidth = .85f, outlineWidth = 1.15f;
        int divisions = 8, overheadDivisions = 4;
    } grid;
    struct Speakers
    {
        Tint cabinet, energy, selected, badge;
        float lineWidth = 1.45f, cornerRadius = 3.f, meterThickness = 2.5f;
    } speakers;
    struct Objects
    {
        Tint marker, fill, trail, selected;
        float radius = 11.f, lineWidth = 1.7f, trailWidth = 1.8f, trailOpacity = .68f;
        float selectionRadius() const { return std::max (16.f, radius + 5.f); }
    } objects;
    struct Overlay
    {
        Tint compass, listener, direction, cone, elevation, path, knot, source, left, right, active, editing;
        float listenerDiameter = 32, sourceDiameter = 20, knotDiameter = 8;
        float directionWidth = 2, pathWidth = 1.6f, activeWidth = 2, bypassOpacity = .48f;
    } overlay;

    float markerRoundness = 1;
    void fillMarker (juce::Graphics&, juce::Rectangle<float>) const;
    void outlineMarker (juce::Graphics&, juce::Rectangle<float>, float width) const;
};

Style mixerStyle (const JuceSkinAdapter&, const juce::Component& mixer, juce::TextButton& action);
Style spatialStyle (const JuceSkinAdapter&, const juce::Component& mixer, juce::TextButton& action);
bool drawRegion (juce::Graphics&, const juce::Component& mixer, juce::StringRef slot,
                 juce::Rectangle<int>, bool selected = false, bool enabled = true,
                 bool hover = false, const juce::String& instance = {});

inline juce::Colour objectColour (const Style& style, uint64_t id)
{
    if (style.objects.marker) return *style.objects.marker;
    const auto hue = style.height.withRotatedHue (.33f + static_cast<float> (id % 256) * .2763932f);
    return style.well.contrasting (hue, .5f);
}

struct Speaker
{
    Cabinet cabinet;
    juce::String label;
    bool selected = false;
};

struct Level
{
    float db, peakDb;
    juce::Colour signal (juce::Colour tint, const Style& style) const { return peakDb > 0 ? style.clip : tint; }
};

// The projection owns static geometry. Level updates keep the original channel order.
class View
{
public:
    View (juce::Rectangle<int>, PlotCamera, const juce::Font&, std::span<const Speaker>,
          Mode = Mode::speakers, float roundness = 1);
    bool matches (juce::Rectangle<int>, PlotCamera, const juce::Font&, Mode = Mode::speakers, float roundness = 1) const;
    bool hitsMarker (juce::Point<float> cursor, juce::Point<float> origin, float radius) const;
    juce::Point<float> project (Position) const;
    Position reference() const { return mode == Mode::panner ? listener : seat; }
    int speakerAt (juce::Point<float>) const;
    juce::Point<float> bearing (float yawDegrees, float radius) const;
    float listenerYaw (juce::Point<float> cursor) const;
    juce::Rectangle<int> fieldBounds() const { return bounds; }
    bool containsOverlayPoint (juce::Point<float> p) const { return overlay.containsPoint (p.toInt()); }
    void clipOverlay (juce::Graphics& g) const { g.reduceClipRegion (overlay); }

    Position onHorizontalPlane (juce::Point<float> p, Position anchor) const
    {
        // Intersect the pointer ray with the horizontal plane through the grabbed point.
        const auto screen = (p - centre) / scale;
        const auto sine = rotation.pitch.mat10, cosine = rotation.pitch.mat00;
        const float tilt = planeTilt (anchor.y);
        const float slope = sine + screen.y * cosine / focalLength;
        auto undoYaw = rotation.yaw.inverted();
        if (std::abs (tilt) < planThreshold)
        {
            // Edge-on, use the same yaw in plan view to keep depth controllable.
            auto delta = (p - project (anchor)) * ((1 - depth (anchor) / focalLength) / scale);
            undoYaw.transformPoint (delta.x, delta.y);
            return { anchor.x + delta.x, anchor.y, anchor.z + delta.y };
        }
        const float distance = tilt / (tilt > 0 ? std::max (.05f, slope) : std::min (-.05f, slope));
        float x = screen.x * distance;
        float z = (1 - distance) * focalLength * cosine + screen.y * distance * sine;
        undoYaw.transformPoint (x, z);
        return { x, anchor.y, z };
    }

    float depth (Position) const;
    void draw (juce::Graphics&, const Style&, std::span<const Level>, bool showTruePeak,
               std::span<const ObjectAudio::Point> = {}, bool interactiveListener = false) const;

private:
    static constexpr float focalLength = 7.0f;
    static constexpr float planThreshold = .12f;
    static constexpr int meterInset = 98;
    struct PlacedSpeaker
    {
        Speaker speaker;
        size_t channel;
        float depth;
        std::array<juce::Point<float>, 8> corners;
        juce::Rectangle<float> box, tag;

        juce::Colour tint (const Style&) const;
        void drawCabinet (juce::Graphics&, const View&, const Style&, Level) const;
    };

    void placeLabels();
    static bool usesSideColumns (Mode view, size_t count)
    {
        return view == Mode::objects || view == Mode::combined || (count > 0 && (count != 2 || view == Mode::panner));
    }
    void drawObjects (juce::Graphics&, const Style&, std::span<const ObjectAudio::Point>) const;
    float planeTilt (float y) const { return rotation.pitch.mat10 - y / focalLength; }
    Position viewPoint (Position) const;
    juce::Rectangle<int> bounds;
    juce::RectangleList<int> overlay;
    PlotCameraControls::Rotation rotation;
    PlotCamera camera;
    juce::Font font;
    Mode mode;
    float markerRoundness;
    std::vector<PlacedSpeaker> speakers;
    juce::Point<float> centre;
    float scale = 1.0f;
    bool heights = false;
    Deck overhead = heightDeck;
};
}
