#pragma once

#include "CompiledSkin.h"

#include <array>

namespace SkinHelpStyles
{
struct Binding
{
    SkinRenderTarget target;
    const char* name;
    const char* workspaceSuffix = "";
    bool selectable = false;

    [[nodiscard]] juce::String resolve (const CompiledSkin& skin, bool dark) const
    {
        const auto prefix = skinRenderTargetName (target) + ".";
        const auto custom = prefix + name;
        if (skin.renderers.contains (custom)) return custom;
        const auto workspace = prefix + (dark ? "studio" : "listening") + workspaceSuffix;
        return skin.renderers.contains (workspace) ? workspace : prefix + "default";
    }
};

inline constexpr Binding search { SkinRenderTarget::textEditor, "helpSearch" };
inline constexpr Binding licence { SkinRenderTarget::textEditor, "helpLicence", "ReadOnlyNotice" };
inline constexpr Binding section { SkinRenderTarget::label, "helpSection", "Section" };
inline constexpr Binding topic { SkinRenderTarget::textButton, "helpTopic", "SettingsCategory", true };
inline constexpr Binding primary { SkinRenderTarget::textButton, "helpPrimary", "Primary" };
inline constexpr Binding secondary { SkinRenderTarget::textButton, "helpSecondary" };
inline constexpr std::array bindings { search, licence, section, topic, primary, secondary };
}
