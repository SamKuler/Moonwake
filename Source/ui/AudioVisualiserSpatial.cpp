#include "AudioVisualiserComponent.h"
#include "VisualiserAxisTicks.h"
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

void drawStereoTrace (juce::Graphics& g, std::span<const juce::Point<float>> points, float width)
{
    if (points.empty()) return;
    // Joining decorrelated samples fills the plot with artificial diagonals. Compare
    // point-to-point motion with the spread of this slice, independent of its zoom and offset.
    juce::Point<float> mean;
    for (const auto point : points) mean += point;
    mean /= static_cast<float> (points.size());
    float steps = 0.0f, spread = 0.0f;
    auto previous = points.front();
    for (const auto point : points)
    {
        steps += point.getDistanceSquaredFrom (previous);
        spread += point.getDistanceSquaredFrom (mean);
        previous = point;
    }
    if (juce::exactlyEqual (steps, 0.0f))
    {
        g.fillRect (juce::Rectangle<float> (width, width).withCentre (points.front()));
        return;
    }
    if (steps >= spread)
    {
        for (const auto point : points)
            g.fillRect (juce::Rectangle<float> (width, width).withCentre (point));
        return;
    }
    juce::Path trace;
    trace.startNewSubPath (points.front());
    for (const auto point : points.subspan (1)) trace.lineTo (point);
    g.strokePath (trace, juce::PathStrokeType (width, juce::PathStrokeType::curved));
}

template <class Format, class Measure, class Draw>
void projectedAxisTicks (juce::Graphics& g, juce::Rectangle<float> bounds, juce::Line<float> axis,
                         float lineHeight, float tickWidth, std::vector<juce::Rectangle<float>>& occupied,
                         Format format, Measure measure, Draw draw, bool outside = false)
{
    const auto delta = axis.getEnd() - axis.getStart();
    const float length = delta.getDistanceFromOrigin();
    auto normal = length > 0 ? juce::Point<float> (-delta.y, delta.x) / length : juce::Point<float> (0, 1);
    const auto offset = axis.getStart() - bounds.getCentre();
    if (outside && offset.x * normal.x + offset.y * normal.y < 0) normal = -normal;
    for (const double position : { 0.0, 1.0, 0.5, 0.25, 0.75 })
    {
        const auto point = axis.getStart() + delta * static_cast<float> (position);
        g.drawLine ({ point - normal * 2.f, point + normal * 2.f }, tickWidth);
        const auto text = format (position);
        const float width = measure (text);
        if (width > bounds.getWidth() || lineHeight > bounds.getHeight()) continue;
        const auto inset = outside ? (std::abs (normal.x) * width + std::abs (normal.y) * lineHeight) * 0.5f
                                   : lineHeight * 0.65f;
        const auto label = juce::Rectangle<float> (width, lineHeight)
            .withCentre (point + normal * (inset + 3)).constrainedWithin (bounds);
        if (std::any_of (occupied.begin(), occupied.end(), [&] (auto other) { return other.expanded (3).intersects (label); })) continue;
        occupied.push_back (label);
        juce::Graphics::ScopedSaveState state (g);
        draw (text, label);
    }
}
}

void AudioVisualiserComponent::drawWaterfall (juce::Graphics& g, juce::Rectangle<float> r, int channel)
{
    if (! columns || spectrogram.isNull()) return;
    const Projection project (r, opts.waterfallCamera);
    const int width = spectrogram.getWidth() / 2;
    const int slices = std::min (columns, 100);
    const VisualiserBandAxis axis { opts.historyFrequency.scale, textureBands };
    const bool lightCanvas = colours (0)[0].getPerceivedBrightness() >= 0.5f;
    g.setColour (appearance.grid);
    for (int i = 0; i <= 4; ++i)
    {
        const float t = static_cast<float> (i) * 0.5f - 1;
        g.drawLine ({ project (-1, -0.8f, t), project (1, -0.8f, t) }, appearance.referenceWidth);
        g.drawLine ({ project (t, -0.8f, -1), project (t, -0.8f, 1) }, appearance.referenceWidth);
    }
    for (int s = 0; s < slices; ++s)
    {
        // Pool every column into one depth slice. Skipping columns hides short transients.
        const int age = (slices - 1 - s) * columns / slices;
        const int end = (slices - s) * columns / slices;
        std::array<uint8_t, textureBands> strongestBins {};
        for (int row = age; row < end; ++row)
        {
            const int column = (nextColumn - 1 - row + width) % width;
            const auto* bins = heights.data() + (channel * width + column) * textureBands;
            for (size_t b = 0; b < strongestBins.size(); ++b)
                strongestBins[b] = std::max (strongestBins[b], bins[b]);
        }
        const float z = 1 - 2.f * static_cast<float> (age) / static_cast<float> (std::max (1, width - 1));
        juce::Path line;
        float strongest = 0;
        bool aboveFloor = false;
        auto previous = project (-1, -0.8f, z);
        for (int b = 0; b < textureBands; ++b)
        {
            const float level = strongestBins[static_cast<size_t> (b)] / 255.f;
            strongest = std::max (strongest, level);
            const auto pt = project (static_cast<float> (2 * axis.centre (b) - 1), 2 * level - 0.8f, z);
            if (level > 0)
            {
                if (! aboveFloor) line.startNewSubPath (previous);
                line.lineTo (pt);
                aboveFloor = true;
            }
            else if (aboveFloor) { line.lineTo (pt); aboveFloor = false; }
            previous = pt;
        }
        auto ink = energyColour (0, strongest);
        if (lightCanvas && (opts.palettes[0] == SignalPalette::inferno || opts.palettes[0] == SignalPalette::viridis))
            ink = ink.darker (0.6f);
        g.setColour (ink.withMultipliedAlpha (std::lerp (appearance.waterfallFar, appearance.waterfallNear, (z + 1) / 2)));
        g.strokePath (line, juce::PathStrokeType (appearance.traceWidth * 0.85f, juce::PathStrokeType::curved));
    }
    std::vector<juce::Rectangle<float>> labels;
    const auto draw = [&] (const juce::String& text, juce::Rectangle<float> bounds) { drawCaption (g, "plot.axis", text, bounds); };
    const auto measure = [this] (const juce::String& text) { return axisTextWidth (text); };
    const auto drawAxis = [&] (juce::Line<float> line, auto format)
    {
        g.setColour (appearance.marker);
        g.drawLine (line, appearance.markerWidth);
        projectedAxisTicks (g, r, line, axisLineHeight(), appearance.gridWidth, labels, format, measure, draw);
    };
    drawAxis ({ project (-1, -0.8f, 1), project (1, -0.8f, 1) }, [&] (double position)
        { return visualiserFrequencyText (visualiserFrequency (position, maximumHz (opts.historyFrequency), opts.historyFrequency.scale)); });
    drawAxis ({ project (1, -0.8f, -1), project (1, -0.8f, 1) }, [&] (double position)
        { return visualiserNumberText ((position - 1) * opts.historySeconds) + " s"; });
    drawAxis ({ project (-1, -0.8f, -1), project (-1, 1.2f, -1) }, [&] (double position)
        { return visualiserNumberText ((position - 1) * opts.historyFrequency.levelRange) + " dBFS"; });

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
        const auto rawStart = end - raw.size();
        const auto first = trail.empty() ? rawStart : std::min (rawStart, trail.front().position);
        const auto span = static_cast<uint64_t> (std::ceil (data.sampleRate * opts.trailMs / 1000.0));
        const auto count = std::min (span, end - first);
        constexpr uint64_t run = AudioVisualiserSnapshot::trailSlice;
        const auto slices = std::min<uint64_t> (32, (count + run - 1) / run);
        for (uint64_t j = 0; j < slices; ++j)
        {
            const auto from = end - count + j * count / slices;
            const auto until = end - count + (j + 1) * count / slices;
            std::array<juce::Point<float>, run> points;
            size_t used = 0;
            const auto add = [&] (uint64_t position, const auto& sample)
            {
                const auto z = 1.f - 2.f * static_cast<float> (end - 1 - position) / static_cast<float> (span);
                const auto pt = project (std::clamp (sample[0], -1.f, 1.f), std::clamp (sample[1], -1.f, 1.f), z);
                points[used++] = pt;
            };
            if (until > rawStart)
            {
                const auto length = std::min (run, until - std::max (from, rawStart));
                for (auto i = until - length; i < until; ++i) add (i, raw[i - rawStart]);
            }
            else
            {
                const auto stop = std::lower_bound (trail.begin(), trail.end(), until,
                    [] (const auto& point, uint64_t time) { return point.position < time; });
                auto begin = stop;
                while (begin != trail.begin() && (begin - 1)->position >= from
                       && (begin == stop || (begin - 1)->position + 1 == begin->position)
                       && stop - begin < AudioVisualiserSnapshot::trailSlice)
                    --begin;
                for (auto point = begin; point != stop; ++point) add (point->position, point->value);
            }
            const float age = 1.f - static_cast<float> (end - until) / static_cast<float> (span);
            g.setColour (ink.withMultipliedAlpha (std::lerp (appearance.trailOld, appearance.trailNew, age * age)));
            drawStereoTrace (g, std::span (points).first (used), appearance.traceWidth * 0.85f);
        }
        std::vector<juce::Rectangle<float>> labels;
        const auto measure = [this] (const juce::String& text) { return axisTextWidth (text); };
        const auto draw = [&] (const juce::String& text, juce::Rectangle<float> bounds) { drawCaption (g, "plot.axis", text, bounds); };
        for (size_t i = 0; i < axes.size(); ++i)
        {
            g.setColour (appearance.marker);
            projectedAxisTicks (g, r, axes[i], axisLineHeight(), appearance.gridWidth, labels, [&] (double position)
                { return i == 2 ? visualiserNumberText ((position - 1) * opts.trailMs) + " ms"
                    : shared.signalLabel (static_cast<int> (i)) + " " + visualiserNumberText (2 * position - 1) + " FS"; }, measure, draw, true);
        }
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
        [ms] (double value) { return visualiserNumberText (ms ? -value : value) + " FS"; },
        [this] (const juce::String& text) { return axisTextWidth (text); });
    for (const auto& tick : xTicks)
    {
        const auto text = visualiserNumberText (ms ? -tick.value : tick.value) + " FS";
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
    const auto position = [&] (const AudioVisualiserSnapshot::StereoSample& sample)
    {
        const auto [x, y] = sample;
        return centre + juce::Point<float> (h * std::clamp (x, -1.f, 1.f), -h * std::clamp (y, -1.f, 1.f));
    };
    const auto xy = shared.xy();
    if (xy.size() < 2) return;
    // Bound the cost of stroking self-intersecting traces on dense, uncorrelated inputs.
    constexpr size_t sectionLength = AudioVisualiserSnapshot::trailSlice;
    for (size_t first = 0; first + 1 < xy.size(); first += sectionLength)
    {
        const auto last = std::min (first + sectionLength, xy.size() - 1);
        std::array<juce::Point<float>, sectionLength + 1> points;
        for (auto k = first; k <= last; ++k) points[k - first] = position (xy[k]);
        const auto age = static_cast<float> (last) / static_cast<float> (xy.size() - 1);
        g.setColour (ink.withMultipliedAlpha (std::lerp (appearance.xyOld, appearance.xyNew, age * age)));
        drawStereoTrace (g, std::span (points).first (last - first + 1), appearance.traceWidth);
    }
}

void AudioVisualiserComponent::drawSampleTrace (juce::Graphics& g, juce::Point<float> origin, float radius)
{
    const bool folded = opts.stereo == StereoMode::polarSample;
    const auto scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    const auto size = std::max (1, juce::roundToInt (radius * scale));
    const auto height = (folded ? size : 2 * size) + 1;
    const auto& history = shared.polarHistory();
    const bool resize = sampleTraceImage.getWidth() != 2 * size + 1 || sampleTraceImage.getHeight() != height;
    if (resize || sampleTraceRevision != history.revision())
    {
        if (resize)
            sampleTraceImage = juce::Image (juce::Image::SingleChannel, 2 * size + 1, height, true, juce::SoftwareImageType());
        else
            sampleTraceImage.clear (sampleTraceImage.getBounds());
        juce::Image::BitmapData pixels (sampleTraceImage, juce::Image::BitmapData::readWrite);
        for (const auto& point : history.sampleTrace())
        {
            const auto extent = static_cast<float> (folded && point.mid < 0.f ? -size : size);
            const int x = size + juce::roundToInt (point.side * extent);
            const int y = size - juce::roundToInt (point.mid * extent);
            const auto brightness = folded ? point.intensity : std::lerp (appearance.xyOld, appearance.xyNew, point.intensity);
            auto& alpha = *pixels.getPixelPointer (x, y);
            alpha = std::max (alpha, static_cast<uint8_t> (juce::roundToInt (255.f * brightness)));
        }
        sampleTraceRevision = history.revision();
    }
    const auto topLeft = (origin * scale).roundToInt().translated (-size, -size);
    g.setColour (traceColour (3));
    g.drawImageTransformed (sampleTraceImage, juce::AffineTransform::translation (topLeft).scaled (1.f / scale), true);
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
        const auto label = i == 0 || i == 4 ? juce::String ("Anti") : i == 1 ? shared.signalLabel (0)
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
    if (opts.stereo == StereoMode::polarSample)
    {
        drawSampleTrace (g, origin, radius);
        return;
    }

    const auto& history = shared.polarHistory();
    const auto contour = [&] (const VisualiserPolarHistory::Levels& levels)
    {
        juce::Path path;
        path.startNewSubPath (origin);
        const auto step = pi / static_cast<float> (levels.size() - 1);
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
    g.fillPath (contour (history.previousLevels()));
    g.setColour (ink.withMultipliedAlpha (appearance.polarLevelOpacity));
    g.strokePath (contour (history.levels()), juce::PathStrokeType (appearance.traceWidth, juce::PathStrokeType::curved));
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
