#include "AudioVisualiserComponent.h"
#include "i18n/TranslationManager.h"
#include "VisualiserAxisTicks.h"
#include "VisualiserWaterfall.h"
#include "VisualiserTrace.h"
#include "PlotCameraControls.h"

namespace
{
// Orthographic projection. JUCE's planar rotations apply yaw in XZ and pitch in YZ.
class Projection
{
public:
    Projection (juce::Rectangle<float> area, PlotCamera c, bool equalScale = false)
        : centre (area.getCentre()), width (area.getWidth() * 0.34f * c.zoom),
          height (area.getHeight() * 0.32f * c.zoom), rotation (c)
    {
        if (equalScale) width = height = std::min (width, height);
    }
    juce::Point<float> operator() (float x, float y, float z) const
    {
        rotation.apply (x, y, z);
        return { centre.x + x * width, centre.y - y * height };
    }
private:
    juce::Point<float> centre;
    float width, height;
    PlotCameraControls::Rotation rotation;
};

// Accumulate short runs in one mask. Each pixel keeps the newest trace
// intensity even when many nearby samples project onto the same position.
class StereoTrace
{
public:
    StereoTrace (juce::Graphics& g, juce::Rectangle<float> area, float width)
        : bounds (area), scale (std::min (g.getInternalContext().getPhysicalPixelScaleFactor(), 2.f / width)),
          image (juce::Image::SingleChannel, std::max (1, juce::roundToInt (scale * area.getWidth())),
                 std::max (1, juce::roundToInt (scale * area.getHeight())), true, juce::SoftwareImageType()),
          radius (std::clamp (width * scale * 0.5f, 0.5f, 1.f)) {}

    void add (std::span<const juce::Point<float>> points, float opacity)
    {
        // Uncorrelated samples form a cloud. Connecting them would invent diagonals.
        juce::Point<float> mean;
        for (const auto point : points) mean += point;
        mean /= static_cast<float> (points.size());
        float steps = 0, spread = 0;
        auto previous = points.front();
        for (const auto point : points)
        {
            steps += point.getDistanceSquaredFrom (previous);
            spread += point.getDistanceSquaredFrom (mean);
            previous = point;
        }
        juce::Image::BitmapData pixels (image, juce::Image::BitmapData::readWrite);
        const auto mark = [&] (juce::Point<float> p)
        {
            const auto x0 = std::max (0, static_cast<int> (std::floor (p.x - radius)));
            const auto x1 = std::min (pixels.width, static_cast<int> (std::ceil (p.x + radius)));
            const auto y0 = std::max (0, static_cast<int> (std::floor (p.y - radius)));
            const auto y1 = std::min (pixels.height, static_cast<int> (std::ceil (p.y + radius)));
            for (int y = y0; y < y1; ++y)
            {
                auto* line = pixels.getLinePointer (y);
                const float alpha = opacity * 255.f * coverage (p.y, y);
                for (int x = x0; x < x1; ++x)
                    line[x] = std::max (line[x], static_cast<uint8_t> (juce::roundToInt (alpha * coverage (p.x, x))));
            }
        };
        previous = (points.front() - bounds.getPosition()) * scale;
        mark (previous);
        for (const auto point : points.subspan (1))
        {
            const auto p = (point - bounds.getPosition()) * scale;
            if (steps < spread)
            {
                const auto delta = p - previous;
                const auto length = std::max (std::abs (delta.x), std::abs (delta.y));
                for (float d = 1; d < length; ++d) mark (previous + delta * (d / length));
            }
            mark (p);
            previous = p;
        }
    }

    const juce::Image& mask() const { return image; }

    void draw (juce::Graphics& g, juce::Colour ink) const
    {
        g.setColour (ink);
        g.drawImage (image, bounds, juce::RectanglePlacement::stretchToFit, true);
    }

private:
    float coverage (float centre, int pixel) const
    {
        return std::min (1.f, radius + 0.5f - std::abs (centre - (static_cast<float> (pixel) + 0.5f)));
    }
    juce::Rectangle<float> bounds;
    float scale;
    juce::Image image;
    float radius;
};

// Test label bounds against the projected data in device pixels, including
// the raised parts of the surface that extend beyond the floor grid.
class PlotMask
{
public:
    PlotMask (const juce::Image& image, juce::Rectangle<float> area)
        : pixels (image, juce::Image::BitmapData::readOnly), origin (area.getPosition()),
          sx (static_cast<float> (pixels.width) / area.getWidth()), sy (static_cast<float> (pixels.height) / area.getHeight()) {}

    bool overlaps (juce::Rectangle<float> label) const
    {
        const auto bounds = (label - origin).transformedBy (juce::AffineTransform::scale (sx, sy)).getSmallestIntegerContainer()
                            .getIntersection ({ 0, 0, pixels.width, pixels.height });
        for (int y = bounds.getY(); y < bounds.getBottom(); ++y)
            for (int x = bounds.getX(); x < bounds.getRight(); ++x)
                if (! pixels.getPixelColour (x, y).isTransparent()) return true;
        return false;
    }

private:
    juce::Image::BitmapData pixels;
    juce::Point<float> origin;
    float sx, sy;
};

constexpr std::array traceTickPositions { 0., 1., 0.5, 0.25, 0.75 };

template <class Format, class Measure, class Draw>
void projectedAxisTicks (juce::Graphics& g, juce::Rectangle<float> bounds, juce::Line<float> axis,
                         float lineHeight, float tickWidth, std::vector<juce::Rectangle<float>>& occupied,
                         Format format, Measure measure, Draw draw, const PlotMask& mask,
                         std::span<const double> positions = traceTickPositions, float perspective = 1.f)
{
    const auto delta = axis.getEnd() - axis.getStart();
    const float length = delta.getDistanceFromOrigin();
    auto normal = length > 0 ? juce::Point<float> (-delta.y, delta.x) / length : juce::Point<float> (0, 1);
    const auto offset = axis.getStart() - bounds.getCentre();
    if (offset.x * normal.x + offset.y * normal.y < 0) normal = -normal;
    for (const double position : positions)
    {
        const auto fraction = static_cast<float> (position);
        const auto point = axis.getStart() + delta * (fraction * perspective / std::lerp (1.f, perspective, fraction));
        g.drawLine ({ point - normal * 2.f, point + normal * 2.f }, tickWidth);
        const auto text = format (position);
        const float width = measure (text);
        if (width > bounds.getWidth() || lineHeight > bounds.getHeight()) continue;
        if (! bounds.contains (point)) continue;
        const auto inset = (std::abs (normal.x) * width + std::abs (normal.y) * lineHeight) * 0.5f;
        for (float gap = 3; gap <= 3 + 3 * lineHeight; gap += 0.5f * lineHeight)
        {
            auto centre = point + normal * (inset + gap);
            // Two floor rulers share their nearest corner. Put their endpoint
            // labels on opposite sides of it, leaving the tick itself visible.
            if ((position <= 0 || position >= 1) && normal.y > 0 && normal.x * delta.x * (0.5 - position) > 0)
                centre.x = point.x + std::copysign (width * 0.5f + gap, normal.x);
            const auto label = juce::Rectangle<float> (width, lineHeight).withCentre (centre).constrainedWithin (bounds);
            const auto deltaToLabel = label.getCentre() - point;
            if (deltaToLabel.x * normal.x + deltaToLabel.y * normal.y < inset) break;
            if (std::any_of (occupied.begin(), occupied.end(), [&] (auto other) { return other.expanded (3).intersects (label); })) break;
            if (mask.overlaps (label.expanded (2))) continue;
            occupied.push_back (label);
            juce::Graphics::ScopedSaveState state (g);
            draw (text, label);
            break;
        }
    }
}
}

void AudioVisualiserComponent::drawWaterfall (juce::Graphics& g, juce::Rectangle<float> r, int channel)
{
    if (! columns || spectrogram.isNull()) return;
    juce::Graphics::ScopedSaveState state (g);
    if (! g.reduceClipRegion (r.toNearestInt())) return;
    const auto& frequency = opts.historyFrequency;
    const auto labelWidth = std::max (axisTextWidth (visualiserNumberText (-0.75 * frequency.levelRange) + " dBFS"),
                                      axisTextWidth (visualiserFrequencyText (maximumHz (frequency))));
    const auto inset = std::clamp (labelWidth - r.getWidth() * 0.04f, 0.f, r.getWidth() * 0.16f);
    const auto camera = opts.waterfallCamera;
    const VisualiserWaterfall::View view (r.reduced (inset, 0.f), camera);
    const auto project = [&] (float x, float y, float z) { return view.project (x, y, z); };
    const auto scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    const int width = spectrogram.getWidth() / 2;
    const auto cells = static_cast<size_t> (width * textureBands);
    VisualiserWaterfall surface;
    surface.load (std::span (heights).subspan (static_cast<size_t> (channel) * cells, cells), nextColumn, columns);
    const auto maximum = maximumHz (frequency);
    auto frequencyTicks = frequency.scale == VisualiserScale::linear
        ? visualiserLinearTickValues (0, maximum, visualiserMaximumLinearIntervals)
        : visualiserFrequencyTickValues (maximum, frequency.scale);
    for (auto& hz : frequencyTicks) hz = visualiserPosition (hz, maximum, frequency.scale);
    const auto linear = [] (double range)
    {
        auto values = visualiserLinearTickValues (-range, 0, visualiserMaximumLinearIntervals);
        for (auto& value : values) value = 1 + value / range;
        return values;
    };
    const auto timeTicks = linear (opts.historySeconds);
    g.setColour (appearance.grid);
    for (auto position : timeTicks)
    {
        const float t = static_cast<float> (2 * position - 1);
        g.drawLine ({ project (-1, 0, t), project (1, 0, t) }, appearance.gridWidth);
    }
    for (auto position : frequencyTicks)
    {
        const float t = static_cast<float> (2 * position - 1);
        g.drawLine ({ project (t, 0, -1), project (t, 0, 1) }, appearance.gridWidth);
    }
    auto image = surface.render (std::max (1, juce::roundToInt (r.getWidth() * scale)),
                                 std::max (1, juce::roundToInt (r.getHeight() * scale)),
                                 camera, historyPalette, appearance.waterfallFar, appearance.waterfallNear, inset * scale);
    const PlotMask mask (image, r);
    std::vector<juce::Rectangle<float>> labels;
    const auto draw = [&] (const juce::String& text, juce::Rectangle<float> bounds) { drawCaption (g, "plot.axis", text, bounds); };
    const auto measure = [this] (const juce::String& text) { return axisTextWidth (text); };
    const auto drawAxis = [&] (juce::Line<float> line, const auto& ticks, auto format, float perspective)
    {
        g.setColour (appearance.marker);
        g.drawLine (line, appearance.markerWidth);
        projectedAxisTicks (g, r, line, axisLineHeight(), appearance.gridWidth, labels, format, measure, draw, mask, ticks, perspective);
    };
    // The near edges follow the camera across quadrants. The surface
    // occludes any part of the floor or tick marks behind it.
    const float z = view.c >= 0 ? 1.f : -1.f;
    const float x = view.s >= 0 ? 1.f : -1.f;
    const auto weight = [&] (float f, float t) { return 1 - VisualiserWaterfall::View::perspective * (view.s * f + view.c * t); };
    drawAxis ({ project (-1, 0, z), project (1, 0, z) }, frequencyTicks, [&] (double position)
        { return visualiserFrequencyText (visualiserFrequency (position, maximum, frequency.scale)); },
        weight (1, z) / weight (-1, z));
    drawAxis ({ project (x, 0, -1), project (x, 0, 1) }, timeTicks, [&] (double position)
        { return visualiserNumberText ((position - 1) * opts.historySeconds) + " s"; }, weight (x, 1) / weight (x, -1));
    // In a head-on view perspective puts the near corner farther out than the back one.
    const auto side = x * z;
    const auto outside = std::ranges::max (std::array { juce::Point { x, -z }, juce::Point { x, z }, juce::Point { -x, -z } },
        {}, [&] (auto corner) { return side * project (corner.x, 0, corner.y).x; });
    drawAxis ({ project (outside.x, 0, outside.y), project (outside.x, 1, outside.y) }, linear (frequency.levelRange),
        [&] (double position) { return visualiserNumberText ((position - 1) * frequency.levelRange) + " dBFS"; }, 1.f);
    g.setOpacity (1.f);
    g.drawImage (image, r, juce::RectanglePlacement::stretchToFit);
}

void AudioVisualiserComponent::drawStereo (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto& data = shared.snapshot();
    auto square = r.withSizeKeepingCentre (std::min (r.getWidth(), r.getHeight()), std::min (r.getWidth(), r.getHeight()));
    auto centre = square.getCentre();
    float h = square.getHeight() * 0.45f;
    const auto ink = traceColour (3);
    if (opts.stereo == StereoMode::trail)
    {
        const Projection project (r.reduced (12, 8), opts.stereoCamera, true);
        const auto edge = project (-1, 0, 1).x <= project (-1, 0, -1).x ? 1.f : -1.f;
        const auto axes = std::array { juce::Line<float> (project (-1, -1, 1), project (1, -1, 1)),
                                      juce::Line<float> (project (-1, -1, edge), project (-1, 1, edge)),
                                      juce::Line<float> (project (1, -1, -1), project (1, -1, 1)) };
        g.setColour (appearance.marker);
        for (auto axis : axes) g.drawLine (axis, appearance.markerWidth);
        const auto raw = shared.raw();
        const auto trail = shared.trail();
        const auto end = data.rawEndPosition();
        StereoTrace raster (g, r, appearance.traceWidth * 0.85f);
        const auto span = static_cast<uint64_t> (std::ceil (data.sampleRate * opts.trailMs / 1000.0));

        std::array<juce::Point<float>, AudioVisualiserSnapshot::trailSlice> points;
        size_t used = 0;
        uint64_t next = 0;
        const auto flush = [&]
        {
            const float age = 1.f - static_cast<float> (end - next) / static_cast<float> (span);
            raster.add (std::span (points).first (used), std::lerp (appearance.trailOld, appearance.trailNew, age * age));
            used = 0;
        };
        const auto add = [&] (uint64_t position, const auto& sample)
        {
            if (used && (position != next || used == points.size())) flush();
            next = position + 1;
            const auto z = 1.f - 2.f * static_cast<float> (end - next) / static_cast<float> (span);
            points[used++] = project (std::clamp (sample[0], -1.f, 1.f), std::clamp (sample[1], -1.f, 1.f), z);
        };
        VisualiserTrace::timeTrail (raw, trail, end, span, add);
        if (used) flush();
        const PlotMask mask (raster.mask(), r);
        std::vector<juce::Rectangle<float>> labels;
        const auto measure = [this] (const juce::String& text) { return axisTextWidth (text); };
        const auto draw = [&] (const juce::String& text, juce::Rectangle<float> bounds) { drawCaption (g, "plot.axis", text, bounds); };
        for (size_t i = 0; i < axes.size(); ++i)
        {
            g.setColour (appearance.marker);
            projectedAxisTicks (g, r, axes[i], axisLineHeight(), appearance.gridWidth, labels, [&] (double position)
                { return i == 2 ? visualiserNumberText ((position - 1) * opts.trailMs) + " ms"
                    : shared.signalLabel (static_cast<int> (i)) + " " + visualiserNumberText (2 * position - 1) + " FS"; }, measure, draw, mask);
        }
        raster.draw (g, ink);
        return;
    }

    if (opts.stereo == StereoMode::fan || isPolarStereoMode (opts.stereo))
    {
        drawPolar (g, r);
        return;
    }
    const bool ms = opts.stereo == StereoMode::midSide;
    g.setColour (appearance.grid);
    if (ms)
    {
        juce::Path frame;
        frame.startNewSubPath (centre.x, centre.y - h);
        frame.lineTo (centre.x + h, centre.y);
        frame.lineTo (centre.x, centre.y + h);
        frame.lineTo (centre.x - h, centre.y);
        frame.closeSubPath();
        g.strokePath (frame, juce::PathStrokeType (appearance.referenceWidth));
    }
    const auto diagonal = ms ? h * 0.5f : h;
    for (float d : { -1.f, 1.f })
        g.drawLine (centre.x - diagonal, centre.y - diagonal * d, centre.x + diagonal, centre.y + diagonal * d, appearance.referenceWidth);
    if (! ms)
    {
        g.setColour (appearance.reference);
        g.drawLine (centre.x - h, centre.y, centre.x + h, centre.y, appearance.referenceWidth);
        g.drawLine (centre.x, centre.y - h, centre.x, centre.y + h, appearance.referenceWidth);
    }
    const auto label = [&] (const juce::String& text, juce::Point<float> point)
    {
        drawCaption (g, "plot.axis", text,
            juce::Rectangle<float> (axisTextWidth (text), axisLineHeight()).withCentre (point).constrainedWithin (r));
    };
    if (ms)
    {
        label (shared.signalLabel (0), { centre.x - h * 0.6f, centre.y - h * 0.6f });
        label (shared.signalLabel (1), { centre.x + h * 0.6f, centre.y - h * 0.6f });
        label ("M", { centre.x, centre.y - h - axisLineHeight() * 0.6f });
        label ("+S", { centre.x - h, centre.y + axisLineHeight() });
        label ("-S", { centre.x + h, centre.y + axisLineHeight() });
    }
    else
    {
        label (shared.signalLabel (0), { centre.x + h, centre.y + axisLineHeight() });
        label (shared.signalLabel (1), { centre.x, centre.y - h - axisLineHeight() * 0.6f });
    }
    const auto xTicks = visualiserLinearTicks (-1, 1, 2 * h, axisSpacing(), false,
        [this, ms] (double value) { return stereoTick (ms ? -value : value); },
        [this] (const juce::String& text) { return axisTextWidth (text); });
    for (const auto& tick : xTicks)
    {
        const auto text = stereoTick (ms ? -tick.value : tick.value);
        const float x = centre.x - h + static_cast<float> (tick.position) * 2 * h;
        g.setColour (appearance.grid);
        g.drawLine (x, centre.y + h - 3, x, centre.y + h, appearance.gridWidth);
        label (text, { centre.x - h + tick.labelStart + tick.labelSize * 0.5f, centre.y + h + axisLineHeight() * 0.5f });
    }
    if (ms)
    {
        drawSampleTrace (g, centre, h);
        return;
    }
    const auto xy = shared.xy();
    if (xy.size() < 2) return;
    float limit = 1.f;
    if (opts.autoTraceScale())
    {
        limit = 0.f;
        for (const auto& [left, right] : xy)
            limit = std::max ({ limit, std::abs (left), std::abs (right) });
        if (limit <= 0.f) return;
    }
    const auto position = [&] (const AudioVisualiserSnapshot::StereoSample& sample)
    {
        const auto [x, y] = sample;
        return centre + juce::Point<float> (h * std::clamp (x / limit, -1.f, 1.f), -h * std::clamp (y / limit, -1.f, 1.f));
    };
    StereoTrace raster (g, r, appearance.traceWidth);
    constexpr size_t sectionLength = AudioVisualiserSnapshot::trailSlice;
    for (size_t first = 0; first + 1 < xy.size(); first += sectionLength)
    {
        const auto last = std::min (first + sectionLength, xy.size() - 1);
        std::array<juce::Point<float>, sectionLength + 1> points;
        for (auto k = first; k <= last; ++k) points[k - first] = position (xy[k]);
        const auto age = static_cast<float> (last) / static_cast<float> (xy.size() - 1);
        raster.add (std::span (points).first (last - first + 1), std::lerp (appearance.xyOld, appearance.xyNew, age * age));
    }
    raster.draw (g, ink);
}

void AudioVisualiserComponent::drawSampleTrace (juce::Graphics& g, juce::Point<float> origin, float radius)
{
    const bool folded = opts.stereo == StereoMode::polarSample;
    const auto scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    const auto size = std::max (1, juce::roundToInt (radius * scale));
    const auto height = (folded ? size : 2 * size) + 1;
    const auto& history = shared.polarHistory();
    const bool rebuild = sampleTraceImage.getWidth() != 2 * size + 1 || sampleTraceImage.getHeight() != height
        || sampleTraceEpoch != history.sampleTraceEpoch();
    if (rebuild || sampleTraceRevision != history.revision())
    {
        if (rebuild)
        {
            sampleTraceImage = juce::Image (juce::Image::SingleChannel, 2 * size + 1, height, true, juce::SoftwareImageType());
            sampleClips = {};
            sampleTraceEpoch = history.sampleTraceEpoch();
        }
        juce::Image::BitmapData pixels (sampleTraceImage, juce::Image::BitmapData::readWrite);
        // Store faint history in the pixel mask, bounded by the display size.
        const auto afterglow = static_cast<uint8_t> (folded ? 9 : 10);
        if (! rebuild)
            for (int y = 0; y < height; ++y)
            {
                auto* line = pixels.getLinePointer (y);
                for (int x = 0; x < pixels.width; ++x) line[x] = std::min (line[x], afterglow);
            }
        std::optional<juce::Image::BitmapData> clips;
        const auto automatic = opts.autoTraceScale();
        const auto peak = folded ? 1.f : appearance.xyNew;
        const auto trail = folded ? 0.7f : std::lerp (appearance.xyOld, appearance.xyNew, 0.75f);
        for (const auto& point : history.sampleTrace())
        {
            const auto [side, mid] = point.position (folded, automatic);
            const int x = size + juce::roundToInt (side * static_cast<float> (size));
            const int y = size - juce::roundToInt (mid * static_cast<float> (size));
            if (point.clipped)
            {
                if (! clips)
                {
                    if (sampleClips.isNull())
                        sampleClips = juce::Image (juce::Image::SingleChannel, pixels.width, height, true, juce::SoftwareImageType());
                    clips.emplace (sampleClips, juce::Image::BitmapData::readWrite);
                }
                *clips->getPixelPointer (x, y) = 255;
                continue;
            }
            // Fresh dots stand out briefly above the trail's exponential decay.
            const auto flash = point.intensity * point.intensity;
            const auto brightness = std::max (peak * flash * flash, trail * point.intensity);
            auto& alpha = *pixels.getPixelPointer (x, y);
            const auto value = std::lerp (static_cast<float> (afterglow), 255.f, brightness);
            alpha = std::max (alpha, static_cast<uint8_t> (juce::roundToInt (value)));
        }
        sampleTraceRevision = history.revision();
    }
    const auto topLeft = (origin * scale).roundToInt().translated (-size, -size);
    const auto transform = juce::AffineTransform::translation (topLeft).scaled (1.f / scale);
    g.setColour (traceColour (3));
    g.drawImageTransformed (sampleTraceImage, transform, true);
    if (sampleClips.isValid())
    {
        g.setColour (appearance.clip);
        g.drawImageTransformed (sampleClips, transform, true);
    }
}

juce::Rectangle<float> AudioVisualiserComponent::polarPlotBounds (juce::Rectangle<float> r) const
{
    const auto radius = std::max (1.f, std::min (r.getWidth() * 0.42f, r.getHeight() - axisLineHeight() - 5));
    return { r.getCentreX() - radius, r.getBottom() - 3 - radius, 2 * radius, radius };
}

void AudioVisualiserComponent::drawPolar (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto ink = traceColour (3);
    const auto labelHeight = axisLineHeight();
    const auto plot = polarPlotBounds (r);
    const auto radius = plot.getHeight();
    const juce::Point<float> origin { plot.getCentreX(), plot.getBottom() };
    constexpr float pi = juce::MathConstants<float>::pi;
    g.setColour (appearance.grid);
    for (float level : { 0.25f, 0.5f, 1.f })
    {
        const bool energy = opts.stereo == StereoMode::fan && opts.fanMeasure == FanMeasure::energy;
        const auto distance = radius * (energy ? std::sqrt (level) : level);
        juce::Path arc;
        arc.addCentredArc (origin.x, origin.y, distance, distance, 0, -pi * 0.5f, pi * 0.5f, true);
        g.strokePath (arc, juce::PathStrokeType (appearance.gridWidth));
    }
    for (int i = 0; i <= 4; ++i)
    {
        const auto angle = (static_cast<float> (i) / 4.f - 0.5f) * pi;
        const auto edge = origin.getPointOnCircumference (radius, angle);
        const bool channel = i == 1 || i == 3;
        g.setColour (channel ? appearance.marker : appearance.reference);
        g.drawLine ({ origin, edge }, channel ? appearance.markerWidth : appearance.spokeWidth);
        if (channel && appearance.markerRadius > 0)
            g.fillEllipse (juce::Rectangle<float> (2 * appearance.markerRadius, 2 * appearance.markerRadius).withCentre (edge));
        const auto label = i == 0 || i == 4 ? I18n::tr ("studio.anti") : i == 1 ? shared.signalLabel (0)
            : i == 3 ? shared.signalLabel (1) : juce::String ("M");
        const auto width = axisTextWidth (label);
        const auto x = i == 0 ? edge.x - width * 0.5f - 2 : i == 4 ? edge.x + width * 0.5f + 2 : edge.x;
        drawCaption (g, "plot.axis", label,
            juce::Rectangle<float> (width, labelHeight).withCentre ({ x, edge.y - labelHeight * 0.6f }).constrainedWithin (r));
    }
    if (opts.stereo == StereoMode::fan)
    {
        const auto radii = shared.fanRadii();
        const float binWidth = pi / static_cast<float> (radii.size());
        juce::Path fan;
        fan.startNewSubPath (origin);
        for (size_t i = 0; i <= radii.size(); ++i)
        {
            // The antiphase sector straddles the two ends of the semicircle.
            const float centre = static_cast<float> (i) * binWidth - pi * 0.5f;
            const float start = std::max (-pi * 0.5f, centre - binWidth * 0.5f);
            const float end = std::min (pi * 0.5f, centre + binWidth * 0.5f);
            const float length = radius * static_cast<float> (radii[i % radii.size()]);
            fan.lineTo (origin.getPointOnCircumference (length, start));
            fan.lineTo (origin.getPointOnCircumference (length, end));
        }
        fan.closeSubPath();
        if (fan.getBounds().isEmpty()) return;
        g.setColour (ink.withMultipliedAlpha (appearance.fanFill));
        g.fillPath (fan);
        g.setColour (ink);
        g.strokePath (fan, juce::PathStrokeType (appearance.traceWidth, juce::PathStrokeType::curved));
        return;
    }
    const auto& history = shared.polarHistory();
    constexpr auto step = pi / (VisualiserPolarHistory::bands - 1);
    if (opts.stereo == StereoMode::polarSample)
    {
        drawSampleTrace (g, origin, radius);
        return;
    }
    const auto contour = [&] (const VisualiserPolarHistory::Levels& levels)
    {
        juce::Path path;
        path.startNewSubPath (origin);
        auto previous = origin;
        for (size_t i = 0; i < levels.size(); ++i)
        {
            const auto angle = static_cast<float> (i) * step - pi * 0.5f;
            const auto edge = origin.getPointOnCircumference (radius * std::min (1.f, levels[i]), angle);
            // Tangents follow the arc at each measured direction.
            const auto delta = (edge - origin) * (step / 3.f);
            const auto tangent = juce::Point<float> (-delta.y, delta.x);
            path.cubicTo (previous, edge - tangent, edge);
            previous = edge + tangent;
        }
        path.closeSubPath();
        return path;
    };
    g.setColour (ink.withMultipliedAlpha (appearance.polarLevelOpacity * 0.5f));
    g.fillPath (contour (history.previousLevels (opts.polarScale)));
    g.setColour (ink.withMultipliedAlpha (appearance.polarLevelOpacity));
    g.strokePath (contour (history.levels (opts.polarScale)), juce::PathStrokeType (appearance.traceWidth, juce::PathStrokeType::curved));

    const auto& markers = history.clipMarkers();
    const auto diameter = std::max (3.f, appearance.traceWidth * 4.f);
    g.setColour (appearance.clip);
    for (size_t i = 0; i < markers.size(); ++i)
        if (markers[i] > 0.f)
        {
            const auto angle = static_cast<float> (i) * step - pi * 0.5f;
            const auto edge = origin.getPointOnCircumference (radius, angle);
            g.fillEllipse (juce::Rectangle<float> (diameter, diameter).withCentre (edge));
        }
}

int AudioVisualiserComponent::cameraPanelAt (juce::Point<int> pt) const
{
    if ((currentPlot == VisualiserPlot::spectrogram) && opts.spectrogram == SpectrogramMode::waterfall && getLocalBounds().contains (pt)) return 0;
    if ((currentPlot == VisualiserPlot::stereo) && opts.stereo == StereoMode::trail && getLocalBounds().contains (pt)) return 3;
    return -1;
}
void AudioVisualiserComponent::mouseMove (const juce::MouseEvent& e)
{
    const auto header = plotHeader().withRight (settings.getX());
    setMouseCursor (onPanelDrag && header.contains (e.getPosition())
        ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
}

void AudioVisualiserComponent::mouseDown (const juce::MouseEvent& e)
{
    dragPanel = -1;
    draggingTitle = false;
    if (! isEnabled()) return;
    const auto point = e.getPosition();
    if (e.mods.isPopupMenu())
    {
        showSettingsMenu (e.getScreenPosition());
        return;
    }
    if (onTitleDrag && e.mods.isLeftButtonDown() && point.y < plotHeader().getBottom())
    {
        if (onTitleDrag) onTitleDrag();
        return;
    }
    if (onPanelDrag && e.mods.isLeftButtonDown() && plotHeader().contains (point))
    {
        draggingTitle = true;
        return;
    }
    dragPanel = cameraPanelAt (point);
    dragOrigin = dragPanel == 0 ? opts.waterfallCamera : opts.stereoCamera;
}
void AudioVisualiserComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (isEnabled() && draggingTitle && onPanelDrag)
    {
        if (e.getDistanceFromDragStart() >= 6) onPanelDrag (e);
        return;
    }
    if (! isEnabled() || dragPanel < 0) return;
    auto next = opts;
    auto& camera = dragPanel == 0 ? next.waterfallCamera : next.stereoCamera;
    PlotCameraControls::orbit (camera, dragOrigin, static_cast<float> (e.getDistanceFromDragStartX()),
                               static_cast<float> (e.getDistanceFromDragStartY()));
    shared.setOptions (next);
}
void AudioVisualiserComponent::mouseUp (const juce::MouseEvent& e)
{
    if (std::exchange (draggingTitle, false) && onPanelDragEnd) onPanelDragEnd (e);
    dragPanel = -1;
}
void AudioVisualiserComponent::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (! isEnabled()) return;
    const int panel = cameraPanelAt (e.getPosition());
    if (panel < 0) { juce::Component::mouseWheelMove (e, wheel); return; }
    auto next = opts;
    auto& camera = panel == 0 ? next.waterfallCamera : next.stereoCamera;
    PlotCameraControls::zoom (camera, wheel.deltaY);
    shared.setOptions (next);
}
bool AudioVisualiserComponent::keyPressed (const juce::KeyPress& key)
{
    if (isEnabled() && key == juce::KeyPress::escapeKey && expanded && onExpand)
    {
        onExpand();
        return true;
    }
    return false;
}
