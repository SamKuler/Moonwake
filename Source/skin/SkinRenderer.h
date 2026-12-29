#pragma once

#include "audio/OutputLayout.h"

#include "SkinDiagnostic.h"
#include "SkinRenderDefinition.h"

#include <juce_graphics/juce_graphics.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>

class SkinAnimationEngine;
class SkinAssetCache;
struct SpeakerMeterLayout;

struct SkinControlState
{
    bool enabled = true;
    bool hover = false;
    bool pressed = false;
    bool focused = false;
    bool selected = false;
    bool dragging = false;
    // Host input modality, independent of the skin's focused variant.
    bool pointerInput = false;
};

struct SkinRenderContext
{
    struct GlyphStyle
    {
        juce::Range<int> characters;
        float progress = 1.0f, pendingOpacity = 1.0f, rise = 0.0f;
    };
    juce::Rectangle<float> bounds;
    juce::Rectangle<float> contentBounds;
    float scaleFactor = 1.0f;
    float textScale = 1.0f;
    SkinControlState state;
    juce::Colour accentLight { 0xff60646a };
    juce::Colour onAccentLight { juce::Colours::white };
    juce::Colour accentDark { 0xff95989c };
    juce::Colour onAccentDark { juce::Colours::black };
    double normalisedValue = 0.0;
    double minimum = 0.0;
    double maximum = 1.0;
    juce::String primaryText;
    juce::String secondaryText;
    juce::String textAlignment { "left" };
    juce::String displayValue;
    std::optional<juce::Rectangle<float>> primaryTextViewport;
    std::function<juce::Rectangle<float> (juce::Rectangle<float>, const juce::Font&)> primaryTextFrame;
    std::function<juce::Font (const SkinFontValue&, float)> textFont;
    // Host-owned timing decorates shaped primary glyphs without changing skin layout.
    std::function<GlyphStyle (int)> primaryGlyphStyle;
    float primaryGlyphOutset = 0.0f;
    juce::String iconName;
    juce::String iconPathData;
    std::shared_ptr<const juce::Path> iconPath;
    std::array<float, maximumOutputChannels> meterPeaks {};
    std::array<float, maximumOutputChannels> meterRms {};
    std::array<float, maximumOutputChannels> meterVu {};
    double meterVuGain = 1.0;
    std::array<float, maximumOutputChannels> meterTruePeaks {};
    juce::StringArray meterLabels;
    const SpeakerMeterLayout* speakerLayout = nullptr;
    std::array<bool, maximumOutputChannels> meterIsLfe {};
    int repeatItemCount = 0;
    juce::StringArray repeatLabels;
    juce::String scrollOrientation;
    juce::String scrollPart;
    juce::String menuPart;
    double scrollThumbStart = 0.0;
    double scrollThumbSize = 0.0;
    int menuItemIndex = -1;
    int tableRowCount = 0;
    int tableColumnCount = 0;
    uint64_t workspaceEntry = 0;
    bool previewEnter = false;
    std::function<std::optional<SkinExpressionValue> (std::string_view)> extraLookup;
    [[nodiscard]] std::optional<SkinExpressionValue> lookupExtra (std::string_view) const;
};

enum class SkinRenderStatus { ok, recoverableFault, fatalFault };

class SkinRuntimeFaultSink
{
public:
    virtual ~SkinRuntimeFaultSink() = default;
    virtual void reportRenderFault (const SkinDiagnostic&, SkinRenderStatus) = 0;
};

class SkinRenderer final
{
public:
    explicit SkinRenderer (std::shared_ptr<const SkinAssetCache> assets = {});

    void setAssetCache (std::shared_ptr<const SkinAssetCache>);

    SkinRenderStatus draw (juce::Graphics&, const SkinRenderProgram&,
                           const SkinRenderContext&, bool requiredComponent,
                           SkinRuntimeFaultSink&) const;

    SkinRenderStatus draw (juce::Graphics&, const SkinRenderProgram&,
                           const SkinRenderContext&, bool requiredComponent,
                           SkinRuntimeFaultSink&, SkinAnimationEngine*,
                           const juce::String& animationKey) const;

    SkinRenderStatus clipContent (juce::Graphics&, const SkinRenderProgram&,
                                  const SkinRenderContext&, const juce::AffineTransform&,
                                  bool requiredComponent, SkinRuntimeFaultSink&) const;

    [[nodiscard]] juce::Rectangle<float> surfaceOcclusionBounds (
        const SkinRenderProgram&, const SkinRenderContext&, SkinRuntimeFaultSink&) const;

private:
    std::shared_ptr<const SkinAssetCache> assetCache;
};
