#pragma once

#include "SkinRenderer.h"

#include <array>

struct SkinResolvedRowLayout
{
    float rowHeight = 0.0f, rowGap = 0.0f, headerHeight = 0.0f;
    std::map<juce::String, juce::Rectangle<float>> slots;

    [[nodiscard]] juce::Rectangle<float> rowSurface (float width) const;
};

struct SkinMetadataFieldBounds
{
    juce::Rectangle<int> label, input;
};

struct SkinImportReviewBounds
{
    juce::Rectangle<int> matches;
    std::array<juce::Rectangle<int>, 5> actions;
};

[[nodiscard]] std::array<SkinMetadataFieldBounds, 8> skinMetadataFields (
    const SkinResolvedRowLayout&, juce::Rectangle<int> dialog);
[[nodiscard]] SkinImportReviewBounds skinImportReviewBounds (
    const SkinResolvedRowLayout&, juce::Rectangle<int> dialog);

enum class SkinRowLayoutMode { validate, runtime };

[[nodiscard]] const SkinRenderPropertyDescriptor& skinRowLayoutMetricDescriptor (juce::StringRef);
[[nodiscard]] const SkinRenderPropertyDescriptor& skinRowLayoutFrameDescriptor (juce::StringRef);
[[nodiscard]] std::map<juce::String, SkinExpressionType>
    skinRowLayoutContextTypes (SkinRenderTarget, bool slotFrame);

[[nodiscard]] std::optional<SkinResolvedRowLayout> resolveSkinRowLayout (
    const SkinRenderProgram&, const SkinRenderContext&, SkinValidationReport&,
    SkinRowLayoutMode = SkinRowLayoutMode::validate);
