#include "AudioVisualiserComponent.h"
#include "VisualiserAxisTicks.h"

namespace
{
// Orthographic projection. JUCE's planar rotations apply yaw in XZ and pitch in YZ.
class Projection
{
public:
    Projection (juce::Rectangle<float> area, PlotCamera c)
        : centre (area.getCentre()), width (area.getWidth() * 0.34f * c.zoom),
          height (area.getHeight() * 0.32f * c.zoom), yaw (juce::AffineTransform::rotation (c.yaw)),
          pitch (juce::AffineTransform::rotation (c.pitch)) {}
    juce::Point<float> operator() (float x, float y, float z) const
    {
        yaw.transformPoint (x, z);
        pitch.transformPoint (y, z);
        return { centre.x + x * width, centre.y - y * height };
    }
private:
    juce::Point<float> centre;
    float width, height;
    juce::AffineTransform yaw, pitch;
};

template <class Format, class Measure, class Draw>
void projectedAxisTicks (juce::Graphics& g, juce::Rectangle<float> bounds, juce::Line<float> axis,
                         float lineHeight, std::vector<juce::Rectangle<float>>& occupied,
                         Format format, Measure measure, Draw draw)
{
    const auto delta = axis.getEnd() - axis.getStart();
    const float length = delta.getDistanceFromOrigin();
    const auto normal = length > 0 ? juce::Point<float> (-delta.y, delta.x) / length : juce::Point<float> (0, 1);
    for (const double position : { 0.0, 1.0, 0.5, 0.25, 0.75 })
    {
        const auto point = axis.getStart() + delta * static_cast<float> (position);
        g.drawLine ({ point - normal * 2.f, point + normal * 2.f }, 0.65f);
        const auto text = format (position);
        const float width = measure (text);
        if (width > bounds.getWidth() || lineHeight > bounds.getHeight()) continue;
        const auto label = juce::Rectangle<float> (width, lineHeight)
            .withCentre (point + normal * (lineHeight * 0.65f + 3)).constrainedWithin (bounds);
        if (std::any_of (occupied.begin(), occupied.end(), [&] (auto other) { return other.expanded (3).intersects (label); })) continue;
        occupied.push_back (label);
        juce::Graphics::ScopedSaveState state (g);
        draw (text, label);
    }
}


template <class Measure, class Draw>
void relativeEnergyScale (juce::Graphics& g, juce::Rectangle<float> area, juce::Point<float> origin,
                          float radius, float lineHeight, Measure measure, Draw draw)
{
    std::vector<juce::Rectangle<float>> labels;
    for (const double energy : { 0.0, 1.0, 0.25, 0.5 })
    {
        const float distance = radius * static_cast<float> (std::sqrt (energy));
        const auto text = visualiserNumberText (energy * 100) + "%";
        const auto bounds = juce::Rectangle<float> (area.getX(), origin.y - distance - lineHeight * 0.5f,
                                                    measure (text), lineHeight).constrainedWithin (area);
        if (std::any_of (labels.begin(), labels.end(), [&] (auto other) { return other.expanded (2).intersects (bounds); })) continue;
        labels.push_back (bounds);
        if (distance > 0)
        {
            juce::Path arc;
            arc.addCentredArc (origin.x, origin.y, distance, distance, 0,
                              -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi, true);
            g.strokePath (arc, juce::PathStrokeType (0.65f));
        }
        juce::Graphics::ScopedSaveState state (g);
        draw (text, bounds);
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
    g.setColour (style.gridColour.value_or (juce::Colours::grey));
    for (int i = 0; i <= 4; ++i)
    {
        const float t = i * 0.5f - 1;
        g.drawLine ({ project (-1, -0.8f, t), project (1, -0.8f, t) });
        g.drawLine ({ project (t, -0.8f, -1), project (t, -0.8f, 1) });
    }
    for (int s = 0; s < slices; ++s)
    {
        const int age = (slices - 1 - s) * (columns - 1) / std::max (1, slices - 1);
        const int column = (nextColumn - 1 - age + width) % width;
        const float z = 1 - 2.f * age / std::max (1, width - 1);
        juce::Path line;
        float strongest = 0;
        bool aboveFloor = false;
        for (int b = 0; b < textureBands; ++b)
        {
            const auto offset = static_cast<size_t> ((channel * width + column) * textureBands + b);
            const float level = heights[offset] / 255.f;
            strongest = std::max (strongest, level);
            const auto pt = project (static_cast<float> (2 * axis.centre (b) - 1), 2 * level - 0.8f, z);
            if (level > 0)
            {
                if (! aboveFloor) line.startNewSubPath (pt); else line.lineTo (pt);
                aboveFloor = true;
            }
            else if (aboveFloor) { line.lineTo (pt); aboveFloor = false; }
        }
        auto ink = energyColour (0, strongest);
        if (lightCanvas && (opts.palettes[0] == SignalPalette::inferno || opts.palettes[0] == SignalPalette::viridis))
            ink = ink.darker (0.6f);
        g.setColour (ink.withMultipliedAlpha (0.16f + 0.72f * (z + 1) / 2));
        g.strokePath (line, juce::PathStrokeType (style.traceWidth.value_or (1.05f) * 0.85f, juce::PathStrokeType::curved));
    }
    std::vector<juce::Rectangle<float>> labels;
    const auto draw = [&] (const juce::String& text, juce::Rectangle<float> bounds) { drawCaption (g, "plot.axis", text, bounds); };
    const auto measure = [this] (const juce::String& text) { return axisTextWidth (text); };
    const auto drawAxis = [&] (juce::Line<float> line, auto format)
    {
        g.setColour (style.gridColour.value_or (juce::Colours::grey));
        g.drawLine (line, 0.8f);
        projectedAxisTicks (g, r, line, axisLineHeight(), labels, format, measure, draw);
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
    const auto raw = shared.raw();
    const auto trail = shared.trail();
    const auto xy = shared.xy();
    if (data.channelLabels.size() < 2 || shared.history().empty()) return;
    auto square = r.withSizeKeepingCentre (std::min (r.getWidth(), r.getHeight()), std::min (r.getWidth(), r.getHeight()));
    auto centre = square.getCentre();
    float h = square.getHeight() * 0.45f;
    const auto grid = style.gridColour.value_or (juce::Colours::grey);
    const auto ink = traceColour (3);
    if (opts.stereo == StereoMode::trail)
    {
        const Projection project (r.reduced (12, 8), opts.stereoCamera);
        const auto axes = std::array { juce::Line<float> (project (-1, 0, 1), project (1, 0, 1)),
                                      juce::Line<float> (project (0, -1, 1), project (0, 1, 1)),
                                      juce::Line<float> (project (-0.95f, -0.8f, -1), project (-0.95f, -0.8f, 1)) };
        g.setColour (grid);
        for (auto axis : axes) g.drawLine (axis, 0.8f);
        const double span = data.sampleRate * opts.trailMs / (1000.0 * data.trailStride);
        const auto count = std::min (trail.size(), static_cast<size_t> (std::ceil (span)));
        if (count < 2) return;

        // Leave gaps between age slices so repeated cycles reveal the time axis.
        // Inside each slice the line joins consecutive, timestamped stereo samples.
        const int slices = std::min (32, static_cast<int> (count / 2));
        const int sliceCount = std::max (1, static_cast<int> (count) / slices);
        for (int j = 0; j < slices; ++j)
        {
            const size_t end = (static_cast<size_t> (j) + 1) * (count - 1) / static_cast<size_t> (slices);
            const auto points = std::min<size_t> (64, std::max (2, sliceCount / 3));
            const auto first = end >= points ? end - points + 1 : 0;
            juce::Path path;
            for (auto i = first; i <= end; ++i)
            {
                auto xy = trail[trail.size() - count + i];
                const float z = static_cast<float> (1.0 - 2 * ((count - 1 - i) / span + (data.rawEndSeconds - data.trailEndSeconds) * 1000 / opts.trailMs));
                const auto pt = project (std::clamp (xy[0], -1.f, 1.f), std::clamp (xy[1], -1.f, 1.f), z);
                if (i == first) path.startNewSubPath (pt); else path.lineTo (pt);
            }
            const float age = static_cast<float> (j + 1) / slices;
            g.setColour (ink.withMultipliedAlpha (0.07f + 0.72f * age * age));
            g.strokePath (path, juce::PathStrokeType (style.traceWidth.value_or (1.05f) * 0.85f, juce::PathStrokeType::curved));
        }
        std::vector<juce::Rectangle<float>> labels;
        const auto measure = [this] (const juce::String& text) { return axisTextWidth (text); };
        const auto draw = [&] (const juce::String& text, juce::Rectangle<float> bounds) { drawCaption (g, "plot.axis", text, bounds); };
        for (size_t i = 0; i < axes.size(); ++i)
        {
            g.setColour (grid);
            projectedAxisTicks (g, r, axes[i], axisLineHeight(), labels, [&] (double position)
                { return i == 2 ? visualiserNumberText ((position - 1) * opts.trailMs) + " ms"
                    : shared.signalLabel (static_cast<int> (i)) + " " + visualiserNumberText (2 * position - 1) + " FS"; }, measure, draw);
        }
        return;
    }

    if (isPolarStereoMode (opts.stereo))
    {
        drawPolar (g, r);
        return;
    }
    if (opts.stereo == StereoMode::fan)
    {
        // Fold antipodal samples together: angle zero is in-phase, either horizontal endpoint is antiphase.
        std::array<double, 65> energy {};
        constexpr float pi = juce::MathConstants<float>::pi;
        const size_t samples = std::min<size_t> (4096, raw.size());
        for (auto it = raw.end() - samples; it != raw.end(); ++it)
        {
            auto mid = ((*it)[0] + (*it)[1]) * 0.5f, side = ((*it)[1] - (*it)[0]) * 0.5f;
            const auto angle = std::remainder (std::atan2 (side, mid), pi);
            auto bin = static_cast<size_t> (juce::jlimit (0, 64, juce::roundToInt (64 * (angle / pi + 0.5f))));
            energy[bin] += mid * mid + side * side;
        }
        const float radius = std::min (r.getWidth() * 0.39f, (r.getHeight() - 18) * 0.86f);
        const auto origin = juce::Point<float> (r.getCentreX(), r.getBottom() - 4);
        g.setColour (grid);
        relativeEnergyScale (g, r, origin, radius, axisLineHeight(),
            [this] (const juce::String& text) { return axisTextWidth (text); },
            [&] (const juce::String& text, juce::Rectangle<float> bounds) { drawCaption (g, "plot.axis", text, bounds); });
        const auto peak = *std::max_element (energy.begin(), energy.end());
        juce::Path fan;
        fan.startNewSubPath (origin);
        for (size_t i = 0; i < energy.size(); ++i)
        {
            const float angle = (static_cast<float> (i) / 64 - 0.5f) * pi;
            if (i % 16 == 0)
            {
                const auto edge = origin.getPointOnCircumference (radius, angle);
                g.setColour (grid);
                g.drawLine ({ origin, edge });
                const auto name = i == 32 ? juce::String ("M") : i == 16 ? shared.signalLabel (0)
                    : i == 48 ? shared.signalLabel (1) : juce::String ("Anti");
                drawCaption (g, "plot.axis", name,
                    juce::Rectangle<float> (axisTextWidth (name), axisLineHeight())
                        .withCentre ({ edge.x, edge.y - axisLineHeight() * 0.6f }).constrainedWithin (r));
            }
            const auto length = peak > 0 ? static_cast<float> (std::sqrt (energy[i] / peak)) : 0.f;
            fan.lineTo (origin.getPointOnCircumference (radius * length, angle));
        }
        fan.closeSubPath();
        g.setColour (ink.withMultipliedAlpha (0.16f));
        g.fillPath (fan);
        g.setColour (ink);
        g.strokePath (fan, juce::PathStrokeType (style.traceWidth.value_or (1.05f), juce::PathStrokeType::curved));
        return;
    }
    const bool ms = opts.stereo == StereoMode::midSide;
    g.setColour (grid);
    for (float d : { -1.f, 1.f })
        g.drawLine (centre.x - h, centre.y - h * d, centre.x + h, centre.y + h * d);
    g.drawLine (centre.x - h, centre.y, centre.x + h, centre.y);
    g.drawLine (centre.x, centre.y - h, centre.x, centre.y + h);
    const auto label = [&] (const juce::String& text, juce::Point<float> point)
    {
        drawCaption (g, "plot.axis", text,
            juce::Rectangle<float> (axisTextWidth (text), axisLineHeight()).withCentre (point).constrainedWithin (r));
    };
    if (ms)
    {
        label (shared.signalLabel (0), { centre.x - h, centre.y - h });
        label (shared.signalLabel (1), { centre.x + h, centre.y - h });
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
        g.setColour (grid);
        g.drawLine (x, centre.y + h - 3, x, centre.y + h, 0.65f);
        label (text, { centre.x - h + tick.labelStart + tick.labelSize * 0.5f, centre.y + h + axisLineHeight() * 0.5f });
    }
    const auto position = [&] (const AudioVisualiserSnapshot::StereoSample& xy)
    {
        const float x = ms ? (xy[1] - xy[0]) * 0.5f : xy[0];
        const float y = ms ? (xy[0] + xy[1]) * 0.5f : xy[1];
        return centre + juce::Point<float> (h * std::clamp (x, -1.f, 1.f), -h * std::clamp (y, -1.f, 1.f));
    };
    if (xy.size() < 2) return;
    constexpr size_t sections = 4;
    for (size_t j = 0; j < sections; ++j)
    {
        const size_t first = j * (xy.size() - 1) / sections;
        const size_t last = (j + 1) * (xy.size() - 1) / sections;
        juce::Path trace;
        trace.startNewSubPath (position (xy[first]));
        for (size_t k = first + 1; k <= last; ++k) trace.lineTo (position (xy[k]));
        g.setColour (ink.withMultipliedAlpha (0.32f + 0.2f * static_cast<float> (j)));
        g.strokePath (trace, juce::PathStrokeType (style.traceWidth.value_or (1.05f), juce::PathStrokeType::curved));
    }
}

juce::Rectangle<float> AudioVisualiserComponent::polarPlotBounds (juce::Rectangle<float> r) const
{
    const auto radius = std::max (1.f, std::min (r.getWidth() * 0.42f, r.getHeight() - axisLineHeight() - 5));
    return { r.getCentreX() - radius, r.getBottom() - 3 - radius, 2 * radius, radius };
}

void AudioVisualiserComponent::drawPolar (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto& history = shared.polarHistory();
    const auto ink = traceColour (3);
    const auto grid = style.gridColour.value_or (juce::Colours::grey);
    const auto labelHeight = axisLineHeight();
    const auto plot = polarPlotBounds (r);
    const auto radius = plot.getHeight();
    const juce::Point<float> origin { plot.getCentreX(), plot.getBottom() };
    constexpr float pi = juce::MathConstants<float>::pi;
    g.setColour (grid);
    for (float amplitude : { 0.25f, 0.5f, 1.f })
    {
        juce::Path arc;
        arc.addCentredArc (origin.x, origin.y, radius * amplitude, radius * amplitude, 0, -pi * 0.5f, pi * 0.5f, true);
        g.strokePath (arc, juce::PathStrokeType (0.65f));
    }
    for (int i = 0; i <= 4; ++i)
    {
        const auto angle = (static_cast<float> (i) / 4.f - 0.5f) * pi;
        const auto edge = origin.getPointOnCircumference (radius, angle);
        g.setColour (grid);
        g.drawLine ({ origin, edge }, i == 1 || i == 3 ? 0.8f : 0.55f);
        const auto label = i == 0 || i == 4 ? juce::String ("Anti") : i == 1 ? shared.signalLabel (0)
            : i == 3 ? shared.signalLabel (1) : juce::String ("M");
        const auto width = axisTextWidth (label);
        drawCaption (g, "plot.axis", label,
            juce::Rectangle<float> (width, labelHeight).withCentre ({ edge.x, edge.y - labelHeight * 0.6f }).constrainedWithin (r));
    }
    if (opts.stereo == StereoMode::polarSample)
    {
        if (polarSampleImage.isNull() || polarImageRevision != history.revision() || polarImageColour != ink)
        {
            if (polarSampleImage.isNull())
                polarSampleImage = juce::Image (juce::Image::ARGB, VisualiserPolarHistory::width, VisualiserPolarHistory::height, true, juce::SoftwareImageType());
            juce::Image::BitmapData pixels (polarSampleImage, juce::Image::BitmapData::writeOnly);
            const auto& intensity = history.sampleIntensities();
            std::array<juce::Colour, 256> shades;
            for (size_t i = 0; i < shades.size(); ++i) shades[i] = ink.withMultipliedAlpha (static_cast<float> (i) / 255.f);
            for (int y = 0; y < VisualiserPolarHistory::height; ++y)
                for (int x = 0; x < VisualiserPolarHistory::width; ++x)
                    pixels.setPixelColour (x, y, shades[static_cast<size_t> (juce::roundToInt (255 * intensity[static_cast<size_t> (y * VisualiserPolarHistory::width + x)]))]);
            polarImageRevision = history.revision();
            polarImageColour = ink;
        }
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (polarSampleImage, juce::Rectangle<float> (origin.x - radius, origin.y - radius, 2 * radius, radius));
    }
    else
    {
        g.setColour (ink.withMultipliedAlpha (0.86f));
        const auto& levels = history.levels();
        for (size_t i = 0; i < levels.size(); ++i)
        {
            const auto angle = (static_cast<float> (i) / static_cast<float> (levels.size() - 1) - 0.5f) * pi;
            const auto edge = origin.getPointOnCircumference (radius * std::min (1.f, levels[i]), angle);
            g.drawLine ({ origin, edge }, std::max (0.75f, style.traceWidth.value_or (1.05f) * 0.8f));
        }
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
    const auto header = plotHeader (static_cast<size_t> (currentPlot)).withRight (settings.getX());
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
        settingsMenu (static_cast<size_t> (currentPlot), e.getScreenPosition());
        return;
    }
    if (onTitleDrag && e.mods.isLeftButtonDown() && point.y < 32)
    {
        if (onTitleDrag) onTitleDrag();
        return;
    }
    if (onPanelDrag && e.mods.isLeftButtonDown() && plotHeader (static_cast<size_t> (currentPlot)).contains (point))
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
    camera.yaw = std::remainder (dragOrigin.yaw + e.getDistanceFromDragStartX() * 0.008f, juce::MathConstants<float>::twoPi);
    camera.pitch = std::clamp (dragOrigin.pitch - e.getDistanceFromDragStartY() * 0.008f, -1.5f, 1.5f);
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
    camera.zoom = std::clamp (camera.zoom * std::exp (wheel.deltaY * 0.6f), 0.4f, 2.5f);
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
