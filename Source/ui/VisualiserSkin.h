#pragma once

#include "JuceSkinAdapter.h"
#include "skin/SkinTokenStore.h"

// Resolve the selected renderer's overrides before the package-wide plot defaults.
class VisualiserSkin
{
public:
    VisualiserSkin() = default;
    VisualiserSkin (const JuceSkinAdapter& adapter, const juce::Component& owner)
        : tokens (adapter.tokensFor (owner, SkinRenderTarget::visualizer)),
          style (owner.getProperties()[JuceSkinAdapter::styleProperty].toString())
    {
        if (style.isEmpty() || style == "default") style = "visualizer.default";
    }

    float metric (juce::StringRef key, float fallback, float minimum = 0, float maximum = 1) const
    {
        if (const auto* value = find<double> ("metrics.", key))
            return std::clamp (static_cast<float> (*value), minimum, maximum);
        return fallback;
    }

    int pixels (juce::StringRef key, int fallback, int minimum, int maximum) const
    {
        return juce::roundToInt (metric (key, static_cast<float> (fallback),
                                        static_cast<float> (minimum), static_cast<float> (maximum)));
    }

    juce::Colour colour (juce::StringRef key, juce::Colour fallback) const
    {
        if (const auto* value = find<juce::Colour> ("colors.", key)) return *value;
        return fallback;
    }

    std::optional<juce::ColourGradient> energyRamp() const
    {
        const auto* ramp = find<SkinGradientValue> ("gradients.", "energy");
        if (ramp == nullptr) return {};
        juce::ColourGradient gradient (ramp->stops.front().colour, 0, 0, ramp->stops.back().colour, 1, 0, false);
        for (const auto& stop : ramp->stops) gradient.addColour (stop.position, stop.colour);
        return gradient;
    }

private:
    template <typename Value>
    const Value* find (const juce::String& group, juce::StringRef key) const
    {
        if (! tokens) return nullptr;
        if (const auto* value = tokens->find<Value> (group + style + "." + key)) return value;
        return tokens->find<Value> (group + "visualizer." + key);
    }

    const SkinTokenStore* tokens = nullptr;
    juce::String style;
};

struct VisualiserPlotStyle
{
    explicit VisualiserPlotStyle (const VisualiserSkin& skin = {}, const SkinResolvedControlStyle& controls = {})
        : headerHeight (skin.pixels ("headerHeight", 32, 32, 72)),
          actionGap (skin.pixels ("actionGap", 2, 0, 24)),
          titleGap (skin.pixels ("titleGap", 2, 0, 32)),
          axisGap (skin.metric ("axisGap", std::max (4.f, controls.itemGap.value_or (8.f) * 0.6f), 4, 32)),
          legendGap (skin.metric ("legendGap", 2, 0, 24)),
          footerGap (skin.metric ("footerGap", 4, 0, 24)),
          grid (controls.gridColour.value_or (juce::Colours::grey)),
          reference (skin.colour ("reference", grid)),
          marker (skin.colour ("marker", grid)),
          clip (skin.colour ("clip", juce::Colours::red)),
          gridWidth (skin.metric ("gridWidth", 0.65f, 0.25f, 6)),
          referenceWidth (skin.metric ("referenceWidth", 1, 0.25f, 6)),
          markerWidth (skin.metric ("markerWidth", 0.8f, 0.25f, 6)),
          markerRadius (skin.metric ("markerRadius", 0, 0, 6)),
          spokeWidth (skin.metric ("spokeWidth", 0.55f, 0.25f, 6)),
          traceWidth (controls.traceWidth.value_or (1.05f)),
          peakWidth (skin.metric ("peakWidth", std::max (0.8f, traceWidth * 0.8f), 0.5f, 6)),
          peakDash (skin.metric ("peakDash", 3, 0, 32)),
          peakOpacity (skin.metric ("peakOpacity", 0.9f)),
          barPeakHeight (skin.metric ("barPeakHeight", 1, 0.5f, 6)),
          barTop (skin.metric ("barTop", 0.86f)),
          barBottom (skin.metric ("barBottom", 0.28f)),
          curveFillTop (skin.metric ("curveFillTop", 0.13f)),
          curveFillBottom (skin.metric ("curveFillBottom", 0.015f)),
          envelopeWidth (skin.metric ("envelopeWidth", std::max (0.8f, traceWidth * 0.73f), 0.5f, 6)),
          envelopeFill (skin.metric ("envelopeFill", 0.25f)),
          overlayFill (skin.metric ("overlayFill", 0.16f)),
          envelopeStroke (skin.metric ("envelopeStroke", 0.84f)),
          waterfallFar (skin.metric ("waterfallFar", 0.16f)),
          waterfallNear (skin.metric ("waterfallNear", 0.88f)),
          trailOld (skin.metric ("trailOld", 0.07f)),
          trailNew (skin.metric ("trailNew", 0.79f)),
          xyOld (skin.metric ("xyOld", 0.2f)),
          xyNew (skin.metric ("xyNew", 0.92f)),
          fanFill (skin.metric ("fanFill", 0.16f)),
          polarLevelOpacity (skin.metric ("polarLevelOpacity", 0.86f)),
          energyRamp (skin.energyRamp())
    {
    }

    int headerHeight, actionGap, titleGap;
    float axisGap, legendGap, footerGap;
    juce::Colour grid, reference, marker, clip;
    float gridWidth, referenceWidth, markerWidth, markerRadius, spokeWidth, traceWidth;
    float peakWidth, peakDash, peakOpacity, barPeakHeight, barTop, barBottom, curveFillTop, curveFillBottom;
    float envelopeWidth, envelopeFill, overlayFill, envelopeStroke;
    float waterfallFar, waterfallNear, trailOld, trailNew, xyOld, xyNew, fanFill, polarLevelOpacity;
    std::optional<juce::ColourGradient> energyRamp;
};
