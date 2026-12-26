#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <map>

class SkinTokenStore;

// Each window resolves its own skin once per appearance change, including all mounted strips.
struct ConsolePalette
{
    ConsolePalette() = default;
    explicit ConsolePalette (const juce::Component&);
    void apply (const SkinTokenStore&, bool darkAppearance);
    struct PluginInfo { juce::String category, manufacturer, format; };
    using PluginMap = std::map<juce::String, PluginInfo>;
    std::shared_ptr<const PluginMap> plugins;
    [[nodiscard]] const PluginInfo* pluginInfo (const juce::String& identifier) const;
    [[nodiscard]] juce::String insertLabel (const juce::String& id, const juce::String& name,
                                            const juce::Font&, int width) const;
    [[nodiscard]] juce::Colour plugin (const juce::String& identifier) const;

    bool dark = true;
    juce::Colour floor, strip, stripGroup, stripAux, stripMaster, panel, lift, lift2, sink, well;
    juce::Colour ink, ink2, ink3, hair, grid, tick, accent, onAccent, accentInk, group, aux;
    juce::Colour go, warn, clip, mute, solo, onFlag, dyn, sat, filt, verb, dly, img;
};
