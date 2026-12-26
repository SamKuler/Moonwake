#pragma once

#include "app/PlayerViewMode.h"

#include <juce_core/juce_core.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace juce { class Path; }

enum class SkinComponentKind
{
    surface, label, textButton, toggleButton, comboBox, textEditor, linearSlider,
    slider, progressBar, table, artwork, effectChain, outputStage,
    channelMap, pluginList, skinList, channelMixer, playlistGrid,
    directoryList, smartPlaylistEditor, smartPlaylistRuleList, outputCalibration, lyrics, visualizer, musicSources, onlineCatalog
};

enum class SkinLayoutEntry { studio, listening, effects, settings, library, collection, immersive, mini, online };

[[nodiscard]] const std::vector<juce::String>& skinLayoutEntryNames();
[[nodiscard]] std::optional<SkinLayoutEntry> skinLayoutEntryFromName (juce::StringRef);
[[nodiscard]] juce::String skinLayoutEntryName (SkinLayoutEntry);
[[nodiscard]] const std::set<SkinLayoutEntry>& requiredSkinLayoutEntries();

struct SkinComponentDimensions
{
    float minimumWidth = 0.0f, minimumHeight = 0.0f;
    float preferredWidth = 0.0f, preferredHeight = 0.0f;
};

struct SkinComponentDescriptor
{
    struct Slot
    {
        juce::String name;
        juce::String rendererTarget;
        bool requiredInRowLayout = true;
        bool usesDefaultRenderer = true;
        juce::String minimumAppVersion {};

        static Slot optional014 (const char* name, const char* target)
        {
            return { name, target, false, false, "0.14.0" };
        }

        static Slot withDefault014 (const char* name, const char* target)
        {
            return { name, target, false, true, "0.14.0" };
        }
    };

    juce::String id;
    SkinComponentKind kind = SkinComponentKind::label;
    juce::String defaultRendererTarget;
    std::map<juce::String, juce::String> rendererTargetByPresentation;
    std::vector<Slot> slots;
    std::set<SkinLayoutEntry> requiredIn;
    bool interactive = false;
    juce::StringArray presentations;
    juce::String textAlignment { "left" };
    juce::String iconName;
    juce::String iconPresentation;
    juce::StringArray requiredAlternatives;
    juce::String minimumAppVersion;
    std::optional<SkinComponentDimensions> dimensions;
    std::optional<SettingsSection> requiredSettingsSection = std::nullopt;
    juce::String runtimeStyleSource {};

    [[nodiscard]] bool canPlaceInLayout() const noexcept { return runtimeStyleSource.isEmpty(); }
};


class PlayerComponentCatalog
{
public:
    [[nodiscard]] static const std::vector<SkinComponentDescriptor>& descriptors();
    using SlotMap = std::map<juce::String, SkinComponentDescriptor::Slot>;
    [[nodiscard]] static const SlotMap& slotsForTarget (const juce::String& target);
    [[nodiscard]] static const SkinComponentDescriptor* find (const juce::String& id);
    [[nodiscard]] static bool isRequired (const juce::String& id, SkinLayoutEntry);
    [[nodiscard]] static juce::String fallbackIconPathData (juce::StringRef iconName);
    [[nodiscard]] static std::shared_ptr<const juce::Path> fallbackIconPath (
        juce::StringRef iconName);
    [[nodiscard]] static SkinComponentDimensions dimensionsForTarget (juce::StringRef target);
};
