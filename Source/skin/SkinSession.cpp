#include "SkinSession.h"

#include <cmath>

#if JUCE_MAC
 #import <AppKit/AppKit.h>
#elif JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

namespace
{
double relativeLuminance (juce::Colour colour)
{
    const auto linear = [] (double channel)
    {
        return channel <= 0.04045 ? channel / 12.92
                                 : std::pow ((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear (colour.getFloatRed())
         + 0.7152 * linear (colour.getFloatGreen())
         + 0.0722 * linear (colour.getFloatBlue());
}

double contrastRatio (juce::Colour first, juce::Colour second)
{
    const auto a = relativeLuminance (first), b = relativeLuminance (second);
    return (juce::jmax (a, b) + 0.05) / (juce::jmin (a, b) + 0.05);
}

juce::Colour readableAccent (juce::Colour colour, juce::Colour surface,
                             juce::Colour endpoint)
{
    if (contrastRatio (colour, surface) >= 4.5) return colour;
    float lower = 0.0f, upper = 1.0f;
    for (int iteration = 0; iteration < 12; ++iteration)
    {
        const auto amount = (lower + upper) * 0.5f;
        if (contrastRatio (colour.interpolatedWith (endpoint, amount), surface) >= 4.5)
            upper = amount;
        else
            lower = amount;
    }
    return colour.interpolatedWith (endpoint, upper);
}

juce::Colour accentForeground (juce::Colour colour)
{
    return contrastRatio (colour, juce::Colours::white)
             >= contrastRatio (colour, juce::Colours::black)
        ? juce::Colours::white : juce::Colours::black;
}
}

SkinSession::SkinSession (std::shared_ptr<const CompiledSkin> compiled,
                          bool preview, SkinAnimationEngine::Clock clock)
    : skin (std::move (compiled)), animationEngine (std::move (clock)), previewSession (preview)
{
    jassert (skin != nullptr && skin->assets != nullptr);
    setAccentColour (juce::Colour (0xff60646a));
}

void SkinSession::setAccentColour (juce::Colour colour)
{
    colour = colour.withAlpha (1.0f);
    if (accentColour == colour) return;
    accentColour = colour;
    accentLight = readableAccent (colour, juce::Colour (0xffe8e8e8), juce::Colours::black);
    accentDark = readableAccent (colour, juce::Colour (0xff303030), juce::Colours::white);
    onAccentLight = accentForeground (accentLight);
    onAccentDark = accentForeground (accentDark);
}

juce::Colour SkinSession::readableTextColour (juce::Colour text, juce::Colour surface)
{
    return readableAccent (text.withAlpha (1.0f), surface, accentForeground (surface));
}

void SkinSession::applyAppearance (SkinRenderContext& context) const
{
    // Only the first route belongs to preview installation. Detached views can paint before it.
    context.previewEnter = previewSession && workspaceEntry <= 1;
    context.accentLight = accentLight;
    context.onAccentLight = onAccentLight;
    context.accentDark = accentDark;
    context.onAccentDark = onAccentDark;
}

bool SkinSession::refreshMotionPreference()
{
   #if JUCE_MAC
    const auto reduced = [[NSWorkspace sharedWorkspace] accessibilityDisplayShouldReduceMotion] != NO;
   #elif JUCE_WINDOWS
    BOOL animationsEnabled = TRUE;
    if (SystemParametersInfo (SPI_GETCLIENTAREAANIMATION, 0, &animationsEnabled, 0) == FALSE) return false;
    const auto reduced = animationsEnabled == FALSE;
   #else
    return false;
   #endif
   #if JUCE_MAC || JUCE_WINDOWS
    if (animationEngine.isReduceMotionEnabled() == reduced) return false;
    animationEngine.setReduceMotionEnabled (reduced);
    return true;
   #endif
}

std::shared_ptr<const CompiledSkin> SkinSession::compiledSkin() const
{
    return skin;
}

SkinSessionHealth SkinSession::health() const noexcept
{
    return currentHealth;
}

const SkinValidationReport& SkinSession::runtimeReport() const noexcept
{
    return report;
}

bool SkinSession::isPreview() const noexcept
{
    return previewSession;
}

uint64_t SkinSession::beginWorkspaceEntry() noexcept
{
    return ++workspaceEntry;
}

juce::String SkinSession::motionSetting (juce::StringRef key) const
{
    if (const auto* value = skin->tokens.find<juce::String> ("strings.motion." + juce::String (key)))
        return *value;
    return {};
}

SkinAnimationEngine& SkinSession::animations() noexcept
{
    return animationEngine;
}

SkinAssetCache& SkinSession::assets() const
{
    jassert (skin != nullptr && skin->assets != nullptr);
    return *skin->assets;
}

void SkinSession::commitPreview() noexcept
{
    previewSession = false;
}

void SkinSession::setFatalCallback (std::function<void()> callback)
{
    fatalCallback = std::move (callback);
}

void SkinSession::reportRenderFault (const SkinDiagnostic& diagnostic,
                                     SkinRenderStatus status)
{
    const auto key = diagnostic.code + juce::String::charToString (0x1f)
                   + diagnostic.file + juce::String::charToString (0x1f)
                   + diagnostic.pointer;
    if (diagnosticKeys.insert (key).second)
    {
        if (diagnostic.severity == SkinDiagnosticSeverity::error)
            report.addError (diagnostic.code, diagnostic.file, diagnostic.pointer,
                             diagnostic.message, diagnostic.suggestion);
        else
            report.addWarning (diagnostic.code, diagnostic.file, diagnostic.pointer,
                               diagnostic.message, diagnostic.suggestion);
    }

    if (status == SkinRenderStatus::fatalFault)
        currentHealth = SkinSessionHealth::fatal;
    else if (currentHealth == SkinSessionHealth::healthy)
        currentHealth = SkinSessionHealth::degraded;

    if (currentHealth == SkinSessionHealth::fatal && ! fatalCallbackSent)
    {
        fatalCallbackSent = true;
        if (fatalCallback) fatalCallback();
    }
}
