#include "PlayerComponentCatalog.h"

#include "SkinRenderDefinition.h"

#include <algorithm>

namespace
{
juce::String targetFor (SkinComponentKind kind)
{
    switch (kind)
    {
        case SkinComponentKind::surface: return "surface";
        case SkinComponentKind::musicSources: return "musicSources";
        case SkinComponentKind::onlineCatalog: return "onlineCatalog";
        case SkinComponentKind::visualizer: return "visualizer";
        case SkinComponentKind::lyrics: return "lyrics";
        case SkinComponentKind::label: return "label";
        case SkinComponentKind::textButton: return "textButton";
        case SkinComponentKind::toggleButton: return "toggleButton";
        case SkinComponentKind::comboBox: return "comboBox";
        case SkinComponentKind::textEditor: return "textEditor";
        case SkinComponentKind::linearSlider:
        case SkinComponentKind::slider: return "linearSlider";
        case SkinComponentKind::progressBar: return "progressBar";
        case SkinComponentKind::table: return "table";
        case SkinComponentKind::artwork: return "artwork";
        case SkinComponentKind::effectChain: return "effectChain";
        case SkinComponentKind::outputStage: return "outputStage";
        case SkinComponentKind::channelMap: return "channelMap";
        case SkinComponentKind::channelMixer: return "channelMixer";
        case SkinComponentKind::outputCalibration: return "outputCalibration";
        case SkinComponentKind::pluginList: return "pluginList";
        case SkinComponentKind::skinList: return "skinList";
        case SkinComponentKind::directoryList: return "directoryList";
        case SkinComponentKind::smartPlaylistEditor: return "smartPlaylistEditor";
        case SkinComponentKind::smartPlaylistRuleList: return "smartPlaylistRuleList";
        case SkinComponentKind::playlistGrid: return "playlistGrid";
    }
    return {};
}

bool isInteractive (SkinComponentKind kind)
{
    switch (kind)
    {
        case SkinComponentKind::label:
        case SkinComponentKind::artwork:
        case SkinComponentKind::outputStage:
        case SkinComponentKind::progressBar:
            return false;
        case SkinComponentKind::surface:
        case SkinComponentKind::textButton:
        case SkinComponentKind::toggleButton:
        case SkinComponentKind::comboBox:
        case SkinComponentKind::textEditor:
        case SkinComponentKind::linearSlider:
        case SkinComponentKind::slider:
        case SkinComponentKind::table:
        case SkinComponentKind::effectChain:
        case SkinComponentKind::channelMixer:
        case SkinComponentKind::outputCalibration:
        case SkinComponentKind::channelMap:
        case SkinComponentKind::pluginList:
        case SkinComponentKind::skinList:
        case SkinComponentKind::playlistGrid:
        case SkinComponentKind::directoryList:
        case SkinComponentKind::smartPlaylistEditor:
        case SkinComponentKind::musicSources:
        case SkinComponentKind::onlineCatalog:
        case SkinComponentKind::visualizer:
        case SkinComponentKind::lyrics:
        case SkinComponentKind::smartPlaylistRuleList:
            return true;
    }
    return false;
}

SkinComponentDescriptor makeDescriptor (
    juce::String id, SkinComponentKind kind,
    std::set<SkinLayoutEntry> required = {},
    juce::StringArray presentations = {},
    std::map<juce::String, juce::String> targets = {},
    std::vector<SkinComponentDescriptor::Slot> slots = {})
{
    SkinComponentDescriptor result { std::move (id), kind, targetFor (kind), std::move (targets),
             std::move (slots), std::move (required), isInteractive (kind),
             std::move (presentations), "left", {}, {}, {}, {}, {} };
    if (result.requiredIn.contains (SkinLayoutEntry::settings))
    {
        if (result.id.startsWith ("settings.audio.")) result.requiredSettingsSection = SettingsSection::audio;
        else if (result.id.startsWith ("settings.plugins.")) result.requiredSettingsSection = SettingsSection::plugins;
        else if (result.id.startsWith ("settings.skins.")) result.requiredSettingsSection = SettingsSection::appearance;
    }
    if (result.id.startsWith ("settings.appearance.lyrics.") || result.id.startsWith ("settings.desktop."))
        result.requiredSettingsSection = SettingsSection::lyrics;
    else if (result.id.startsWith ("settings.menuBar."))
        result.requiredSettingsSection = SettingsSection::menuBar;
    return result;
}

SkinComponentDescriptor makeReadOnlyDescriptor (
    juce::String id, SkinComponentKind kind,
    std::vector<SkinComponentDescriptor::Slot> slots = {})
{
    auto result = makeDescriptor (std::move (id), kind, {}, {}, {},
                                  std::move (slots));
    result.interactive = false;
    return result;
}

SkinComponentDescriptor makeLabelDescriptor (
    juce::String id, juce::String alignment = "left",
    std::set<SkinLayoutEntry> required = {})
{
    auto result = makeDescriptor (std::move (id), SkinComponentKind::label,
                                  std::move (required));
    result.textAlignment = std::move (alignment);
    return result;
}

SkinComponentDescriptor makeIconDescriptor (
    juce::String id, juce::String iconName,
    std::set<SkinLayoutEntry> required = {},
    juce::String iconPresentation = "only")
{
    auto result = makeDescriptor (std::move (id), SkinComponentKind::textButton,
                                  std::move (required));
    result.iconName = std::move (iconName);
    result.iconPresentation = std::move (iconPresentation);
    result.slots.push_back ({ "icon." + result.iconName, "surface" });
    if (result.iconName == "repeat")
        result.slots.push_back ({ "icon.repeatOne", "surface" });
    if (result.iconName == "play")
    {
        result.slots.push_back ({ "icon.pause", "surface" });
        result.slots.push_back ({ "icon.stop", "surface", false });
    }
    return result;
}

SkinComponentDescriptor makeViewDescriptor (juce::String id, SkinComponentKind kind = SkinComponentKind::textButton,
                                           juce::String icon = {})
{
    auto result = icon.isEmpty() ? makeDescriptor (std::move (id), kind)
                                 : makeIconDescriptor (std::move (id), std::move (icon));
    result.minimumAppVersion = "0.12.0";
    return result;
}

SkinComponentDescriptor version014Descriptor (SkinComponentDescriptor descriptor, SkinComponentDimensions dimensions)
{
    descriptor.minimumAppVersion = "0.14.0";
    descriptor.dimensions = dimensions;
    return descriptor;
}

SkinComponentDescriptor version013Descriptor (SkinComponentDescriptor descriptor)
{
    descriptor.minimumAppVersion = "0.13.0";
    return descriptor;
}

SkinComponentDescriptor makeSectionDescriptor (SkinComponentDescriptor descriptor, SettingsSection section)
{
    descriptor.requiredSettingsSection = section;
    return descriptor;
}

SkinComponentDescriptor makeRuntimeDescriptor (
    juce::String id, SkinComponentKind kind, juce::String styleSource,
    std::vector<SkinComponentDescriptor::Slot> slots)
{
    auto result = makeDescriptor (std::move (id), kind, {}, {}, {}, std::move (slots));
    result.runtimeStyleSource = std::move (styleSource);
    return result;
}

SkinComponentDescriptor makePluginListDescriptor (juce::String id, juce::String minimumVersion = {})
{
    using Slot = SkinComponentDescriptor::Slot;
    auto result = makeDescriptor (std::move (id), SkinComponentKind::pluginList, {}, {}, {}, {
        Slot { "row.surface", "surface" }, Slot { "row.name", "label" },
        Slot { "row.manufacturer", "label" }, Slot { "row.format", "label" },
        Slot { "row.status", "label" }, Slot { "header.label", "label" },
        Slot { "empty.message", "label" }
    });
    if (result.id == "effects.browser.list")
    {
        result.presentations.add ("popover");
        result.rendererTargetByPresentation.emplace ("popover", "pluginList");
    }
    result.minimumAppVersion = std::move (minimumVersion);
    return result;
}

SkinComponentDescriptor makeEffectCatalogDescriptor()
{
    auto result = makeDescriptor ("effects.catalog", SkinComponentKind::comboBox, { SkinLayoutEntry::effects });
    result.requiredAlternatives.add ("effects.browser.list");
    return result;
}

std::set<SkinLayoutEntry> workspaces()
{
    return { SkinLayoutEntry::studio, SkinLayoutEntry::listening };
}

std::set<SkinLayoutEntry> playbackPages()
{
    return { SkinLayoutEntry::studio, SkinLayoutEntry::listening,
             SkinLayoutEntry::library, SkinLayoutEntry::collection, SkinLayoutEntry::online };
}

SkinComponentDescriptor makeTimeDescriptor()
{
    auto result = makeLabelDescriptor ("transport.time", "center", playbackPages());
    result.presentations = { "split" };
    result.rendererTargetByPresentation.emplace ("split", "label");
    return result;
}

std::set<SkinLayoutEntry> transportPresentations()
{
    auto result = playbackPages();
    result.insert (SkinLayoutEntry::immersive);
    result.insert (SkinLayoutEntry::mini);
    return result;
}

std::set<SkinLayoutEntry> libraryPages()
{
    return { SkinLayoutEntry::library, SkinLayoutEntry::collection };
}

SkinComponentDescriptor makeImportDescriptor()
{
    auto result = makeIconDescriptor ("library.add", "add", workspaces());
    result.slots.push_back ({ "icon.close", "surface" });
    return result;
}

SkinComponentDescriptor makeTrackTable (juce::String id, std::set<SkinLayoutEntry> required,
                                        juce::StringArray alternatives = {})
{
    auto result = makeDescriptor (std::move (id), SkinComponentKind::table,
        std::move (required), { "table", "list" },
        { { "table", "table" }, { "list", "table" } }, {
            { "header.surface", "surface" }, { "header.text", "label" },
            { "row.surface", "surface" }, { "cell.title", "label" },
            { "cell.location", "label" }, { "cell.duration", "label" },
            { "cell.artist", "label" }, { "cell.album", "label" }, { "cell.index", "label" }
        });
    if (result.id == "library.tracks")
        result.slots.push_back (SkinComponentDescriptor::Slot::optional014 ("thumbnail.placeholder", "surface"));
    result.requiredAlternatives = std::move (alternatives);
    return result;
}

const std::map<juce::String, juce::String>& iconPathData()
{
    static const juce::String repeatArrows = "M3 11 V8 Q3 5 6 5 H20 M17 2 L20 5 L17 8 M21 13 V16 Q21 19 18 19 H4 M7 16 L4 19 L7 22";
    static const std::map<juce::String, juce::String> paths {
        { "home", "M3 11 L12 3 L21 11 M5 9 V20 H10 V14 H14 V20 H19 V9" },
        { "headphones", "M3 14 V12 A9 9 0 0 1 21 12 V14 M3 13 H7 V20 H5 Q3 20 3 18 Z M21 13 H17 V20 H19 Q21 20 21 18 Z" },
        { "search", "M17 10.5 C17 14 14 17 10.5 17 C7 17 4 14 4 10.5 C4 7 7 4 10.5 4 C14 4 17 7 17 10.5 Z M15.5 15.5 L21 21" },
        { "previousPage", "M15 5 L8 12 L15 19" }, { "nextPage", "M9 5 L16 12 L9 19" },
        { "back", "M10 5 L3 12 L10 19 M3 12 H21" }, { "forward", "M14 5 L21 12 L14 19 M21 12 H3" },
        { "song", "M10 17 V6 L20 4 V15 M10 17 C10 21 3 22 3 18 C3 14 10 13 10 17 Z M20 15 C20 19 13 20 13 16 C13 12 20 11 20 15 Z" },
        { "album", "M3 12 C3 7 7 3 12 3 C17 3 21 7 21 12 C21 17 17 21 12 21 C7 21 3 17 3 12 Z M10 12 C10 9 14 9 14 12 C14 15 10 15 10 12 Z" },
        { "artist", "M8 8 A4 4 0 1 1 16 8 A4 4 0 1 1 8 8 Z M4 21 C4 13 20 13 20 21" },
        { "favourite", "M12 20 L4 12 C-1 5 7 0 12 7 C17 0 25 5 20 12 Z" },
        { "unlock", "M6 10 H20 V21 H6 Z M9 10 V7 A5 5 0 0 1 19 7 M13 14 V17" },
        { "smartPlaylist", "M3 5 H12 M3 10 H10 M3 15 H8 M16 7 Q16 14 9 14 Q16 14 16 21 Q16 14 23 14 Q16 14 16 7 Z" },
        { "transitions", "M3 5 C12 5 12 19 21 19 M3 19 C12 19 12 5 21 5" },
        { "libraryAdd", "M4 4 V20 M8 4 V20 M12 4 L14 10 M14 17 H22 M18 13 V21" },
        { "unfavourite", "M12 20 L4 12 C-1 5 7 0 12 7 C17 0 25 5 20 12 Z M9 11 H15" },
        { "cut", "M8 8 L20 20 M8 16 L20 4 M9 6 A3 3 0 1 1 3 6 A3 3 0 1 1 9 6 M9 18 A3 3 0 1 1 3 18 A3 3 0 1 1 9 18" },
        { "paste", "M8 5 H5 V21 H19 V5 H16 M9 3 H15 V7 H9 Z M9 12 H15 M9 16 H13" },
        { "selectAll", "M4 8 V4 H8 M16 4 H20 V8 M20 16 V20 H16 M8 20 H4 V16 M8 8 H16 V16 H8 Z" },
        { "redo", "M20 10 H10 C2 10 2 20 10 20 H14 M15 5 L20 10 L15 15" },
        { "copy", "M9 9 H21 V21 H9 Z M5 15 H3 V3 H15 V5" },
        { "replace", "M3 7 H20 L16 3 M21 17 H4 L8 21" },
        { "sort", "M3 5 H13 M3 11 H10 M3 17 H7 M18 4 V20 M14 16 L18 20 L22 16" },
        { "export", "M12 15 V3 M7 8 L12 3 L17 8 M5 17 V21 H19 V17" },
        { "undo", "M4 10 H14 C22 10 22 20 14 20 H10 M9 5 L4 10 L9 15" },
        { "video", "M3 5 H16 V19 H3 Z M16 10 L22 7 V17 L16 14" },
        { "image", "M3 4 H21 V20 H3 Z M3 16 L9 10 L15 16 L18 13 L21 16 M15 8 A1 1 0 1 0 17 8 A1 1 0 1 0 15 8" },
        { "routing", "M3 4 H9 V10 H3 Z M15 14 H21 V20 H15 Z M9 7 H18 V11 M15 17 H6 V13" },
        { "unlink", "M6 11 L4 13 C-1 18 6 25 11 20 L13 18 M11 6 L13 4 C18 -1 25 6 20 11 L18 13 M4 4 L20 20" },
        { "login", "M14 3 H21 V21 H14 M2 12 H15 M10 7 L15 12 L10 17" },
        { "logout", "M10 3 H3 V21 H10 M9 12 H22 M17 7 L22 12 L17 17" },
        { "playlistAdd", "M3 5 H18 M3 10 H14 M3 15 H10 M17 12 V21 M12.5 16.5 H21.5" },
        { "bookmark", "M5 21 V5 Q5 3 7 3 H17 Q19 3 19 5 V21 L12 16 Z" },
        { "loadMore", "M6 5 L12 11 L18 5 M6 12 L12 18 L18 12" },
        { "parentFolder", "M5 12 L12 5 L19 12 M12 5 V20" },
        { "folderAdd", "M3 7 V19 H21 V9 H12 L10 6 H3 V7 M12 11 V17 M9 14 H15" },
        { "folderOpen", "M3 11 V6 H10 L12 8 H20 V11 M3 11 H22 L18 20 H3 Z" },
        { "folderRemove", "M3 7 V19 H21 V9 H12 L10 6 H3 V7 M9 14 H15" },
        { "edit", "M4 20 L8 19 L20 7 L17 4 L5 16 Z M14 7 L17 10" },
        { "externalLink", "M14 3 H21 V10 M21 3 L11 13 M10 5 H4 V20 H19 V14" },
        { "expandPlot", "M14 4 H20 V10 M20 4 L13 11 M4 14 V20 H10 M4 20 L11 13" },
        { "openWindow", "M13 4 H20 V11 M20 4 L10 14 M9 5 H4 V20 H19 V15" },
        { "restorePlot", "M20 4 L14 10 M14 4 V10 H20 M4 20 L10 14 M4 14 H10 V20" },
        { "globe", "M21 12 C21 17 17 21 12 21 C7 21 3 17 3 12 C3 7 7 3 12 3 C17 3 21 7 21 12 Z M3 12 H21 M12 3 C7 8 7 16 12 21 C17 16 17 8 12 3 Z" },
        { "lyrics", "M4 5 L20 5 M4 10 L15 10 M4 15 L20 15 M4 20 L13 20" },
        { "fullscreen", "M9 4 L4 4 L4 9 M15 4 L20 4 L20 9 M4 15 L4 20 L9 20 M20 15 L20 20 L15 20" },
        { "exitFullscreen", "M4 9 L9 9 L9 4 M15 4 L15 9 L20 9 M4 15 L9 15 L9 20 M15 20 L15 15 L20 15" },
        { "mini", "M3 5 L21 5 L21 19 L3 19 Z M12 12 L18 12 L18 16 L12 16 Z" },
        { "restore", "M9 4 L4 4 L4 9 M4 4 L11 11 M15 20 L20 20 L20 15 M20 20 L13 13" },
        { "pin", "M8 4 L16 4 M9 4 L9 10 L6 14 L18 14 L15 10 L15 4 M12 14 L12 21" },
        { "more", "M4.3 12 A0.7 0.7 0 1 0 5.7 12 A0.7 0.7 0 1 0 4.3 12 Z M11.3 12 A0.7 0.7 0 1 0 12.7 12 A0.7 0.7 0 1 0 11.3 12 Z M18.3 12 A0.7 0.7 0 1 0 19.7 12 A0.7 0.7 0 1 0 18.3 12 Z" },
        { "add", "M12 4 L12 20 M4 12 L20 12" },
        { "settings", "M4 7 L9 7 M15 7 L20 7 M12 4 L12 10 M4 17 L13 17 M17 17 L20 17 M15 14 L15 20" },
        { "effects", "M4 9 L4 15 M8 5 L8 19 M12 8 L12 16 M16 4 L16 20 M20 9 L20 15" },
        { "speaker", "M3 9 H7 L12 5 V19 L7 15 H3 Z M15.5 9 C17 10.5 17 13.5 15.5 15 M18.5 6 C22 9.5 22 14.5 18.5 18" },
        { "close", "M5 5 L19 19 M19 5 L5 19" },
        { "previous", "M18 4 L9 12 L18 20 L18 4 M7 4 L7 20" },
        { "play", "M8 5 L19 12 L8 19 L8 5" },
        { "stop", "M6 6 L18 6 L18 18 L6 18 Z" },
        { "pause", "M9 5 L9 19 M15 5 L15 19" },
        { "shuffle", "M3 7 L6 7 C10 7 14 17 18 17 L21 17 M18 14 L21 17 L18 20 M3 17 L6 17 C10 17 14 7 18 7 L21 7 M18 4 L21 7 L18 10" },
        { "menu", "M6 9 L12 15 L18 9" },
        { "showSection", "M5 12 H19 M12 5 V19" },
        { "hideSection", "M5 12 H19" },
        { "sectionExpanded", "M6 9 L12 15 L18 9" },
        { "sectionCollapsed", "M9 6 L15 12 L9 18" },
        { "showBottomInspector", "M3 4 H21 V20 H3 Z M3 15 H21" },
        { "hideBottomInspector", "M3 4 H21 V20 H3 Z M6 16 H18 V17 H6 Z" },
        { "showLeftInspector", "M3 4 H21 V20 H3 Z M9 4 V20" },
        { "hideLeftInspector", "M3 4 H21 V20 H3 Z M6 7 H8 V17 H6 Z" },
        { "showRightInspector", "M3 4 H21 V20 H3 Z M15 4 V20" },
        { "hideRightInspector", "M3 4 H21 V20 H3 Z M16 7 H18 V17 H16 Z" },
        { "power", "M12 2 L12 12 M7 5 A9 9 0 1 0 17 5" },
        { "repeat", repeatArrows },
        { "repeatOne", repeatArrows + " M10 10.5 L12.5 8.5 V15.5" },
        { "next", "M6 4 L15 12 L6 20 L6 4 M17 4 L17 20" },
        { "remove", "M7 7 L17 7 L16 20 L8 20 L7 7 M5 7 L19 7 M9 4 L15 4 M10 10 L10 17 M14 10 L14 17" },
        { "playNext", "M4 5 L14 12 L4 19 Z M15 6 H21 M18 3 V9 M18 13 V20" },
        { "queue", "M4 6 L15 6 M4 12 L15 12 M4 18 L10 18 M18 14 L22 17 L18 20 Z" },
        { "moveUp", "M5 14 L12 7 L19 14 M12 7 L12 20" },
        { "moveDown", "M5 10 L12 17 L19 10 M12 4 L12 17" },
        { "scan", "M18 8 C16 4 10 3 6 6 C2 10 4 17 9 19 C13 21 18 18 19 14 M18 4 L18 9 L13 9" },
        { "folderSearch", "M3 7 L10 7 L12 9 L21 9 L21 16 M3 7 L3 19 L12 19 M15 16 C15 14 17 13 19 14 C21 15 21 18 19 19 C17 20 15 18 15 16 M20 19 L22 21" },
        { "import", "M12 4 L12 15 M7 10 L12 15 L17 10 M5 18 L5 20 L19 20 L19 18" },
        { "reload", "M19 8 C17 4 11 3 7 6 C3 9 4 16 8 19 C12 22 18 19 19 14 M19 4 L19 9 L14 9" },
        { "history", "M4 11 A8 8 0 1 1 6 18 M4 5 V11 H10 M12 7 V12 L16 14" },
        { "sidebarRight", "M5 4 H19 Q21 4 21 6 V18 Q21 20 19 20 H5 Q3 20 3 18 V6 Q3 4 5 4 Z M14 4 V20 M17.5 8 V16" },
        { "sidebarOpen", "M5 4 H19 Q21 4 21 6 V18 Q21 20 19 20 H5 Q3 20 3 18 V6 Q3 4 5 4 Z M14 4 V20" },
        { "sidebarLeft", "M5 4 H19 Q21 4 21 6 V18 Q21 20 19 20 H5 Q3 20 3 18 V6 Q3 4 5 4 Z M10 4 V20 M6.5 8 V16" },
        { "recenter", "M5 12 A7 7 0 1 0 19 12 A7 7 0 1 0 5 12 M12 2 V7 M12 17 V22 M2 12 H7 M17 12 H22 M11 12 A1 1 0 1 0 13 12 A1 1 0 1 0 11 12" },
        { "headTracking", "M6 13 V10 A6 6 0 0 1 18 10 V13 M6 10 H5 Q3 10 3 12 V15 Q3 17 5 17 H6 V13 M18 10 H19 Q21 10 21 12 V15 Q21 17 19 17 H18 V13 M8 19 Q12 22 16 19 M13 18 L16 19 L15 22" },
        { "drawPath", "M3 17 C8 7 11 22 17 9 M14 5 L18 3 L20 7 M2 18 A2 2 0 1 0 6 18 A2 2 0 1 0 2 18 M16 8 L18 3" },
        { "save", "M4 4 H16 L20 8 V20 H4 Z M8 4 V10 H15 V4 M8 20 V14 H16 V20" },
        { "reset", "M4 10 A8 8 0 1 1 6 17 M4 4 V10 H10" },
        { "preview", "M3 12 C7 6 17 6 21 12 C17 18 7 18 3 12 M9 12 C9 8 15 8 15 12 C15 16 9 16 9 12" }
    };
    return paths;
}

std::vector<SkinComponentDescriptor::Slot> visualiserToolbarSlots()
{
    return { { "toolbar.window", "textButton", false }, { "toolbar.actionIcon", "textButton", false },
             { "toolbar.freezeIcon", "textButton", false }, { "toolbar.freeze", "toggleButton" }, { "toolbar.clear", "textButton" },
             { "toolbar.selector", "comboBox" }, { "toolbar.status", "label" } };
}

std::vector<SkinComponentDescriptor::Slot> cataloguePanelSlots (
    std::initializer_list<SkinComponentDescriptor::Slot> extra = {})
{
    using Slot = SkinComponentDescriptor::Slot;
    std::vector<Slot> slots {
        { "action", "textButton" }, { "results", "table" }, { "status", "label" },
        { "heading", "label", false }, { "action.primary", "textButton", false },
        { "action.secondary", "textButton", false }, { "action.icon", "textButton", false },
        Slot::withDefault014 ("entity.heading", "label"), Slot::withDefault014 ("section.link", "textButton"),
        Slot::optional014 ("thumbnail.placeholder", "surface")
    };
    slots.insert (slots.end(), extra);
    return slots;
}

std::vector<SkinComponentDescriptor::Slot> searchPanelSlots()
{
    return cataloguePanelSlots ({ { "query", "textEditor" },
                                 SkinComponentDescriptor::Slot::withDefault014 ("query.integrated", "textEditor") });
}

const std::vector<SkinComponentDescriptor>& catalog()
{
    using Kind = SkinComponentKind;
    using Entry = SkinLayoutEntry;
    using Slot = SkinComponentDescriptor::Slot;
    static const std::vector<SkinComponentDescriptor> values {
        makeLabelDescriptor ("app.brand.eyebrow"),
        makeLabelDescriptor ("app.brand.title"),
        makeLabelDescriptor ("app.deviceStatus", "right"),
        [] { auto value = makeLabelDescriptor ("app.status", "left", transportPresentations());
             value.slots.push_back (Slot::optional014 ("notice.thumb", "surface")); return value; }(),
        [] { auto value = version013Descriptor (makeIconDescriptor ("app.statusActions", "close"));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        makeDescriptor ("workspace.studio", Kind::textButton, workspaces()),
        makeDescriptor ("workspace.listening", Kind::textButton, workspaces()),
        makeIconDescriptor ("settings.open", "settings", playbackPages()),

        makeImportDescriptor(),
        makeDescriptor ("library.open", Kind::textButton, libraryPages()),
        version014Descriptor (makeIconDescriptor ("library.home", "home", {}, "leading"), { 68, 28, 110, 36 }),
        version014Descriptor (makeIconDescriptor ("library.globalSearch", "search", {}, "leading"), { 68, 28, 110, 36 }),
        version014Descriptor (makeIconDescriptor ("listeningProfile.open", "headphones", {}, "leading"), { 68, 28, 110, 36 }),
        version014Descriptor (makeDescriptor ("library.home.panel", Kind::onlineCatalog, {}, {}, {},
                                              cataloguePanelSlots()), { 720, 390, 1050, 590 }),
        version014Descriptor (makeDescriptor ("library.globalSearch.panel", Kind::onlineCatalog, {}, {}, {},
                                              searchPanelSlots()), { 440, 248, 760, 520 }),
        version014Descriptor (makeRuntimeDescriptor ("library.quickSearch.panel", Kind::onlineCatalog,
                                                     "library.globalSearch.panel", searchPanelSlots()), { 540, 78, 760, 520 }),
        makeDescriptor ("player.open", Kind::textButton, { Entry::library, Entry::collection, Entry::online }),
        makeDescriptor ("library.back", Kind::textButton, { Entry::collection, Entry::online }),
        version014Descriptor (makeDescriptor ("library.forward", Kind::textButton), { 32, 32, 32, 32 }),
        makeDescriptor ("library.browsePlaylists", Kind::textButton),
        makeDescriptor ("library.browseAlbums", Kind::textButton),
        makeDescriptor ("library.browseArtists", Kind::textButton),
        [] { auto value = makeDescriptor ("library.browseFolders", Kind::textButton);
             value.dimensions = SkinComponentDimensions { 68, 28, 96, 32 }; return value; }(),
        makeDescriptor ("library.browseSongs", Kind::textButton),
        makeDescriptor ("library.browseFavourites", Kind::textButton),
        makeDescriptor ("library.browseQueue", Kind::textButton),
        [] { auto button = version013Descriptor (makeIconDescriptor ("library.online", "globe", {}, "leading"));
             button.slots.front().minimumAppVersion = button.minimumAppVersion;
             button.dimensions = SkinComponentDimensions { 68, 28, 96, 32 }; return button; }(),
        version014Descriptor (makeDescriptor ("library.online.toolbar", Kind::onlineCatalog, {}, {}, {}, {
            { "provider", "comboBox" }, { "query", "textEditor" }, { "action", "textButton" }, { "action.icon", "textButton", false },
            Slot::withDefault014 ("query.integrated", "textEditor"), Slot::withDefault014 ("toolbar.title", "label")
        }), { 460, 32, 740, 36 }),
        version013Descriptor (makeDescriptor ("library.online.panel", Kind::onlineCatalog, { Entry::online }, {}, {}, cataloguePanelSlots ({
            { "provider", "comboBox" }, { "query", "textEditor" },
            Slot::withDefault014 ("query.integrated", "textEditor"), Slot::withDefault014 ("play.primary", "textButton"),
            Slot::withDefault014 ("toolbar.title", "label"), Slot::withDefault014 ("view.tab", "textButton"),
            Slot::optional014 ("album.grid", "playlistGrid"),
            Slot::optional014 ("toolbar.surface", "surface"),
            Slot::optional014 ("navigation.surface", "surface"),
            Slot::optional014 ("navigation.divider", "surface"),
            Slot::optional014 ("entity.surface", "surface"),
            Slot::optional014 ("results.surface", "surface"),
            Slot::optional014 ("pagination.surface", "surface"),
            Slot::optional014 ("account.surface", "surface"),
            Slot::optional014 ("account.qrFrame", "surface"),
            Slot::optional014 ("account.prompt", "label")
        }))),
        makeDescriptor ("library.gridSearch", Kind::textEditor),
        [] { auto value = version013Descriptor (makeIconDescriptor ("library.overview.history", "history"));
             value.dimensions = SkinComponentDimensions { 32, 32, 32, 32 }; return value; }(),
        makeDescriptor ("library.grid", Kind::playlistGrid, { Entry::library }, {}, {}, {
            Slot { "card.surface", "surface" }, Slot { "card.cover", "artwork" },
            Slot { "card.title", "label" }, Slot { "card.summary", "label" }, Slot { "card.date", "label" }
        }),
        makeDescriptor ("library.detailCover", Kind::artwork, {}, { "contain", "cover" },
                        { { "contain", "artwork" }, { "cover", "artwork" } }, {
            Slot { "frame.background", "surface" }, Slot { "frame.overlay", "surface" }
        }),
        makeLabelDescriptor ("library.description"),
        makeDescriptor ("library.play", Kind::textButton),
        makeDescriptor ("library.shufflePlay", Kind::textButton),
        makeDescriptor ("library.search", Kind::textEditor),
        [] { auto value = version013Descriptor (makeIconDescriptor ("library.search.history", "history"));
             value.dimensions = SkinComponentDimensions { 32, 32, 32, 32 }; return value; }(),
        makeDescriptor ("library.collections", Kind::comboBox, {}, {}, {}, { Slot::optional014 ("editor.input", "textEditor") }),
        makeDescriptor ("library.actions", Kind::textButton),
        makeIconDescriptor ("library.newPlaylist", "playlistAdd"),
        makeLabelDescriptor ("library.title"),
        makeLabelDescriptor ("library.count", "right"),
        makeLabelDescriptor ("library.empty", "center"),
        [] { auto value = version013Descriptor (makeDescriptor ("library.emptyAction", Kind::textButton));
             value.dimensions = SkinComponentDimensions { 128, 32, 144, 32 }; return value; }(),
        makeTrackTable ("library.tracks", { Entry::collection }),
        makeIconDescriptor ("queue.toggle", "queue"),
        makeViewDescriptor ("queue.open", Kind::textButton, "queue"),
        makeDescriptor ("queue.actions", Kind::textButton),
        version014Descriptor (makeDescriptor ("queue.radio", Kind::toggleButton), { 72, 26, 76, 30 }),
        makeDescriptor ("library.changeArtwork", Kind::textButton),
        makeLabelDescriptor ("queue.title"),
        makeLabelDescriptor ("queue.count", "right"),
        makeTrackTable ("queue.table", workspaces(), { "library.tracks" }),
        makeLabelDescriptor ("queue.empty", "center"),
        [] { auto value = version013Descriptor (makeDescriptor ("queue.browseLibrary", Kind::textButton));
             value.dimensions = SkinComponentDimensions { 128, 30, 144, 32 }; return value; }(),
        makeIconDescriptor ("queue.remove", "remove"),
        makeDescriptor ("queue.clear", Kind::textButton),
        makeIconDescriptor ("queue.moveUp", "moveUp"),
        makeIconDescriptor ("queue.moveDown", "moveDown"),

        makeDescriptor ("artwork.cover", Kind::artwork, {},
                        { "contain", "cover" },
                        { { "contain", "artwork" }, { "cover", "artwork" } }, {
            Slot { "frame.background", "surface" }, Slot { "frame.overlay", "surface" },
            Slot::optional014 ("vinyl.plinth", "surface"),
            Slot::optional014 ("vinyl.record", "surface"),
            Slot::optional014 ("vinyl.arm", "surface"),
            Slot::optional014 ("vinyl.labelRim", "surface"),
            Slot::optional014 ("vinyl.armBase", "surface"),
            Slot::optional014 ("vinyl.lampGlow", "surface"),
            Slot::optional014 ("vinyl.readout", "label"),
            Slot::optional014 ("vinyl.spindle", "surface"),
            Slot::optional014 ("vinyl.control", "surface"),
            Slot::optional014 ("tape.body", "surface"),
            Slot::optional014 ("tape.panel", "surface"),
            Slot::optional014 ("tape.reel", "surface"),
            Slot::optional014 ("tape.hub", "surface"),
            Slot::optional014 ("tape.head", "surface"),
            Slot::optional014 ("tape.display", "surface"),
            Slot::optional014 ("tape.control", "surface"),
            Slot::optional014 ("tape.indicator", "surface")
        }),
        [] {
            auto backdrop = version013Descriptor (makeDescriptor ("artwork.ambience", Kind::artwork, {},
                { "ambience" }, { { "ambience", "artwork" } }, {
                    Slot { "frame.background", "surface" }, Slot { "frame.overlay", "surface" } }));
            backdrop.dimensions = SkinComponentDimensions {};
            return backdrop;
        }(),
        [] { auto button = version013Descriptor (makeIconDescriptor ("artwork.actions", "more"));
             button.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return button; }(),
        makeLabelDescriptor ("artwork.metadata", "center"),
        makeLabelDescriptor ("nowPlaying.eyebrow"),
        makeLabelDescriptor ("nowPlaying.title"),
        makeLabelDescriptor ("nowPlaying.metadata"),
        makeLabelDescriptor ("nowPlaying.artist"),
        makeViewDescriptor ("transport.title", Kind::label),
        makeViewDescriptor ("transport.artist", Kind::label),
        makeViewDescriptor ("transport.artwork", Kind::artwork),
        makeViewDescriptor ("nowPlaying.album", Kind::label),
        makeViewDescriptor ("nowPlaying.format", Kind::label),
        makeViewDescriptor ("nowPlaying.position", Kind::label),
        makeViewDescriptor ("nowPlaying.favourite", Kind::toggleButton),
        makeViewDescriptor ("library.breadcrumb", Kind::label),
        makeDescriptor ("lyrics.view", Kind::lyrics, {}, { "document", "line" },
                        { { "document", "lyrics" }, { "line", "lyrics" } }, {
            Slot { "line.text", "label" }, Slot { "line.romanization", "label" }, Slot { "line.translation", "label" },
            Slot { "empty.title", "label" }, Slot { "empty.detail", "label" }
        }),
        makeIconDescriptor ("lyrics.toggle", "lyrics"),
        makeIconDescriptor ("lyrics.actions", "more"),
        makeDescriptor ("lyrics.follow", Kind::textButton),
        makeIconDescriptor ("player.fullscreen", "fullscreen"),
        makeIconDescriptor ("player.mini", "mini"),
        makeIconDescriptor ("player.restore", "restore", { Entry::immersive, Entry::mini }),
        makeIconDescriptor ("player.pin", "pin"),
        makeViewDescriptor ("player.view.deck"),
        makeViewDescriptor ("player.view.artwork"),
        makeViewDescriptor ("player.view.lyrics"),
        version013Descriptor (makeDescriptor ("player.view.visualizer", Kind::textButton)),
        [] {
            auto slots = visualiserToolbarSlots();
            slots.insert (slots.end(), { { "plot.surface", "surface" }, { "plot.title", "label" }, { "plot.axis", "label" },
                { "plot.focus", "textButton" }, { "plot.icon", "textButton", false }, { "plot.options", "textButton", false },
                { "toolbar.track", "label", false }, { "panel.insertion", "surface", false },
                Slot::optional014 ("toolbar.surface", "surface"), Slot::optional014 ("plot.window", "visualizer"),
                Slot::optional014 ("panel.emptyAction", "textButton") });
            return version013Descriptor (makeDescriptor ("visualizer.view", Kind::visualizer, {}, { "plotsOnly" },
                                                        { { "plotsOnly", "visualizer" } }, std::move (slots)));
        }(),
        [] {
            auto result = version013Descriptor (makeDescriptor ("visualizer.toolbar", Kind::visualizer, {}, {}, {}, visualiserToolbarSlots()));
            result.dimensions = SkinComponentDimensions { 350, 32, 416, 32 };
            return result;
        }(),
        version013Descriptor (makeLabelDescriptor ("visualizer.unavailable", "center")),
        makeViewDescriptor ("player.appearance"),
        makeViewDescriptor ("player.mini.expand", Kind::textButton, "mini"),
        makeViewDescriptor ("player.mini.options", Kind::textButton, "more"),

        makeIconDescriptor ("transport.previous", "previous", transportPresentations()),
        makeIconDescriptor ("transport.playPause", "play", transportPresentations()),
        makeIconDescriptor ("transport.next", "next", transportPresentations()),
        [] { auto button = makeViewDescriptor ("transport.systemPrevious", Kind::textButton, "previous");
             button.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return button; }(),
        [] { auto button = makeViewDescriptor ("transport.systemPlayPause", Kind::textButton, "play");
             button.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return button; }(),
        [] { auto button = makeViewDescriptor ("transport.systemNext", Kind::textButton, "next");
             button.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return button; }(),
        [] { auto slider = makeDescriptor ("transport.systemSeek", Kind::linearSlider, {},
                 { "linearHorizontal" }, { { "linearHorizontal", "linearSlider" } });
             slider.minimumAppVersion = "0.12.0"; return slider; }(),
        [] { auto label = makeTimeDescriptor(); label.id = "transport.systemTime";
             label.requiredIn.clear(); label.minimumAppVersion = "0.12.0"; return label; }(),
        makeViewDescriptor ("transport.systemShuffle", Kind::toggleButton),
        makeViewDescriptor ("transport.systemRepeat", Kind::textButton, "repeat"),
        makeDescriptor ("transport.seek", Kind::linearSlider, playbackPages(),
                        { "linearHorizontal" }, { { "linearHorizontal", "linearSlider" } }),
        [] { auto meter = makeDescriptor ("transport.liveLevel", Kind::outputStage);
             meter.dimensions = SkinComponentDimensions { 60, 16, 72, 20 };
             meter.minimumAppVersion = "0.12.0"; return meter; }(),
        makeTimeDescriptor(),
        [] { auto label = makeLabelDescriptor ("transport.liveStatus", "center");
             label.minimumAppVersion = "0.12.0"; return label; }(),
        [] { auto label = makeLabelDescriptor ("transport.liveOutput", "left");
             label.minimumAppVersion = "0.12.0"; return label; }(),
        [] { auto label = makeLabelDescriptor ("transport.liveSignal", "left");
             label.minimumAppVersion = "0.12.0"; return label; }(),
        makeDescriptor ("transport.shuffle", Kind::toggleButton),
        makeDescriptor ("transport.repeat", Kind::comboBox),
        makeIconDescriptor ("transport.repeatCycle", "repeat"),
        version014Descriptor (makeDescriptor ("artwork.sourceStatus", Kind::textButton), { 80, 28, 92, 28 }),
        version014Descriptor (makeDescriptor ("artwork.sourceBypass", Kind::textButton), { 28, 28, 32, 28 }),
        version014Descriptor (makeDescriptor ("transport.sourceStatus", Kind::textButton), { 80, 28, 88, 28 }),
        version014Descriptor (makeDescriptor ("transport.sourceBypass", Kind::textButton), { 28, 28, 32, 28 }),
        makeLabelDescriptor ("transport.volumeLabel", "right"),
        makeLabelDescriptor ("transport.volumeValue", "right"),
        makeDescriptor ("transport.volume", Kind::slider, playbackPages(),
                        { "linearHorizontal", "rotary" },
                        { { "linearHorizontal", "linearSlider" },
                          { "rotary", "rotarySlider" } }),

        makeIconDescriptor ("effects.open", "effects"),
        makeIconDescriptor ("effects.close", "close"),
        makeViewDescriptor ("effects.browser.open", Kind::textButton, "add"),
        makeViewDescriptor ("effects.browser.close", Kind::textButton, "close"),
        makeLabelDescriptor ("effects.summary"),
        makeLabelDescriptor ("effects.title"),
        makeDescriptor ("listeningPreset.select", Kind::comboBox, {}, {}, {}, { Slot::optional014 ("editor.input", "textEditor") }),
        makeDescriptor ("listeningPreset.actions", Kind::textButton),
        makeDescriptor ("effects.preset.select", Kind::comboBox, {}, {}, {}, { Slot::optional014 ("editor.input", "textEditor") }),
        makeDescriptor ("effects.preset.actions", Kind::textButton),
        makeLabelDescriptor ("effects.filterLabel"),
        makeDescriptor ("effects.filter", Kind::textEditor, { Entry::effects }),
        makeDescriptor ("effects.typeFilter", Kind::comboBox),
        makeDescriptor ("effects.manufacturerFilter", Kind::comboBox),
        makeDescriptor ("effects.formatFilter", Kind::comboBox),
        makeEffectCatalogDescriptor(),
        makeDescriptor ("effects.scope", Kind::comboBox),
        makeLabelDescriptor ("effects.scopeLabel"),
        makeIconDescriptor ("effects.add", "add", { Entry::effects }),
        makeDescriptor ("effects.clearTails", Kind::textButton),
        makeDescriptor ("effects.bypassAll", Kind::textButton),
        makeDescriptor ("effects.compare.original", Kind::textButton),
        makeDescriptor ("effects.compare.processed", Kind::textButton),
        makeDescriptor ("effects.compare.match", Kind::textButton),
        makeDescriptor ("effects.compare.reset", Kind::textButton),
        makeLabelDescriptor ("effects.compare.status"),
        makeDescriptor ("effects.chain", Kind::effectChain, { Entry::effects }, { "rack" }, { { "rack", "effectChain" } }, {
            Slot { "slot.surface", "surface" }, Slot { "slot.name", "label" },
            Slot { "slot.bypass", "textButton" }, Slot { "slot.editor", "textButton" },
            Slot { "slot.expand", "textButton", false },
            Slot { "slot.remove", "textButton" }, Slot { "slot.scope", "textButton" },
            Slot { "slot.dragIndicator", "surface" }, Slot { "chain.add", "textButton", false },
            Slot::optional014 ("editor.background", "surface")
        }),
        makeLabelDescriptor ("effects.empty", "center"),
        version013Descriptor (makeLabelDescriptor ("effects.systemPlaybackNotice", "center")),
        makeDescriptor ("effects.outputLayout", Kind::comboBox),

        version014Descriptor (makeLabelDescriptor ("console.mixLabel"), { 26, 24, 28, 28 }),
        version014Descriptor (makeLabelDescriptor ("console.monitorLabel"), { 68, 24, 72, 28 }),
        version014Descriptor (makeDescriptor ("console.monitoring", Kind::comboBox), { 152, 26, 168, 28 }),
        version014Descriptor (makeDescriptor ("console.views", Kind::surface), { 260, 28, 288, 28 }),
        version014Descriptor (makeDescriptor ("console.mixer", Kind::channelMixer, {}, {}, {}, {
            Slot::withDefault014 ("view.tab", "textButton"),
            Slot::withDefault014 ("strip.surface", "surface"), Slot::withDefault014 ("strip.name", "label"),
            Slot::withDefault014 ("strip.gain", "label"), Slot::withDefault014 ("strip.peak", "label"),
            Slot::withDefault014 ("strip.fader", "linearSlider"), Slot::withDefault014 ("strip.meter", "progressBar"),
            Slot::optional014 ("strip.vu", "progressBar"),
            Slot::withDefault014 ("strip.mute", "toggleButton"), Slot::withDefault014 ("strip.solo", "toggleButton"),
            Slot::withDefault014 ("strip.action", "textButton"), Slot::withDefault014 ("strip.route", "textButton"),
            Slot::withDefault014 ("strip.insertSlot", "textButton"), Slot::withDefault014 ("strip.sendSlot", "textButton"),
            Slot::withDefault014 ("master.surface", "surface"), Slot::withDefault014 ("master.vu", "outputStage"),
            Slot::withDefault014 ("master.levels", "outputStage"), Slot::withDefault014 ("master.surround", "outputStage"),
            Slot::withDefault014 ("master.map", "textButton"), Slot::withDefault014 ("master.groups", "textButton"),
            Slot::withDefault014 ("master.expand", "textButton"), Slot::withDefault014 ("master.speakers", "textButton"),
            Slot::withDefault014 ("master.objects", "textButton"), Slot::withDefault014 ("master.combined", "textButton"),
            Slot::withDefault014 ("master.resetView", "textButton"),
            Slot::withDefault014 ("master.closeView", "textButton"),
            Slot::optional014 ("spatial.inspector", "surface"),
            Slot::optional014 ("spatial.header", "surface"),
            Slot::optional014 ("spatial.sidebar", "surface"),
            Slot::optional014 ("spatial.footer", "surface"),
            Slot::optional014 ("spatial.controls", "surface"),
            Slot::optional014 ("spatial.setup", "surface"),
            Slot::optional014 ("spatial.objectRow", "surface"),
            Slot::optional014 ("view.divider", "surface"),
            Slot::optional014 ("view.stage", "textButton"),
            Slot::optional014 ("source.section", "label"),
            Slot::optional014 ("source.title", "label"),
            Slot::optional014 ("source.value", "label"),
            Slot::optional014 ("source.vinyl", "surface"),
            Slot::optional014 ("source.tape", "surface"),
            Slot::optional014 ("source.placeholder", "surface"),
            Slot::optional014 ("input.heading", "label"),
            Slot::optional014 ("input.object", "surface"),
            Slot::optional014 ("input.meter", "progressBar"),
            Slot::optional014 ("spatial.title", "label"),
            Slot::optional014 ("spatial.status", "label"),
            Slot::optional014 ("view.title", "label"),
            Slot::optional014 ("view.value", "label"),
            Slot::optional014 ("bank.label", "label"),
            Slot::optional014 ("spatial.port", "textButton"),
            Slot::optional014 ("view.icon", "textButton"),
            Slot::optional014 ("view.power", "textButton"),
            Slot::optional014 ("bank.channel", "textButton"),
            Slot::optional014 ("bank.mode", "textButton"),
            Slot::optional014 ("strip.namePlate", "surface"),
            Slot::optional014 ("strip.role", "label"),
            Slot::optional014 ("strip.insertWell", "surface"),
            Slot::optional014 ("strip.divider", "surface"),
            Slot::optional014 ("strip.caption", "label"),
            Slot::optional014 ("strip.sendGain", "linearSlider"),
            Slot::optional014 ("bank.meter", "progressBar")
        }), { 260, 180, 848, 384 }),
        version014Descriptor (makeDescriptor ("console.inspector", Kind::surface, {},
            { "autoDock", "rightDock" }, { { "autoDock", "surface" }, { "rightDock", "surface" } }, {
            Slot::withDefault014 ("inspector.surface", "surface"), Slot::withDefault014 ("inspector.knob", "rotarySlider"),
            Slot::withDefault014 ("inspector.plot", "surface"), Slot::withDefault014 ("inspector.button", "textButton"),
            Slot::withDefault014 ("inspector.field", "textEditor"), Slot::withDefault014 ("inspector.label", "label"),
            Slot::optional014 ("inspector.tabs", "surface"),
            Slot::optional014 ("inspector.preamp", "surface"),
            Slot::optional014 ("inspector.inserts", "surface"),
            Slot::optional014 ("inspector.equalizer", "surface"),
            Slot::optional014 ("inspector.insertRow", "surface"),
            Slot::optional014 ("inspector.parameters", "surface"),
            Slot::optional014 ("inspector.title", "label"),
            Slot::optional014 ("inspector.readout", "label"),
            Slot::optional014 ("inspector.insertNumber", "label"),
            Slot::optional014 ("inspector.insertStatus", "label"),
            Slot::optional014 ("inspector.empty", "label"),
            Slot::optional014 ("inspector.tab", "textButton"),
            Slot::optional014 ("inspector.heading", "textButton"),
            Slot::optional014 ("inspector.expand", "textButton"),
            Slot::optional014 ("inspector.power", "textButton"),
            Slot::optional014 ("inspector.band", "textButton"),
            Slot::optional014 ("inspector.insertName", "textButton"),
            Slot::optional014 ("inspector.add", "textButton"),
            Slot::optional014 ("inspector.polarity", "textButton"),
            Slot::optional014 ("inspector.zoom", "textButton"),
            Slot::optional014 ("inspector.dock", "textButton"),
            Slot::optional014 ("inspector.window", "textButton"),
            Slot::optional014 ("inspector.options", "textButton"),
            Slot::optional014 ("inspector.filter", "textButton")
        }), { 260, 32, 848, 244 }),
        version014Descriptor (makeIconDescriptor ("console.addChannel", "add", {}, "leading"), { 64, 26, 86, 30 }),
        version014Descriptor (makeDescriptor ("console.racksMenu", Kind::textButton), { 52, 26, 64, 30 }),
        version014Descriptor (makeDescriptor ("effects.channelSelect", Kind::comboBox), { 96, 26, 150, 32 }),

        makeDescriptor ("output.stage", Kind::outputStage),
        version013Descriptor (makeLabelDescriptor ("output.unavailable", "center")),
        makeDescriptor ("output.mixer", Kind::channelMixer, {}, {}, {}, {
            Slot { "row.surface", "surface" }, Slot { "row.source", "label" },
            Slot { "row.destination", "label" }, Slot { "row.peak", "label" },
            Slot { "row.gain", "linearSlider" }, Slot { "row.mute", "toggleButton" },
            Slot { "row.solo", "toggleButton" },
            Slot::withDefault014 ("row.meter", "progressBar"), Slot::withDefault014 ("row.editStrip", "textButton"),
            Slot::withDefault014 ("panel.strip", "outputCalibration"), Slot::withDefault014 ("panel.closeStrip", "textButton"),
            Slot::optional014 ("panel.heading", "label")
        }),
        makeSectionDescriptor (makeDescriptor ("output.calibration", Kind::outputCalibration, {}, {}, {}, {
            Slot { "calibration.channelLabel", "label" }, Slot { "calibration.channel", "comboBox" },
            Slot { "calibration.trimLabel", "label" }, Slot { "calibration.trim", "textEditor" },
            Slot { "calibration.delayLabel", "label" }, Slot { "calibration.delay", "textEditor" },
            Slot { "calibration.polarity", "textButton" }, Slot { "calibration.signalLabel", "label" },
            Slot { "calibration.signal", "comboBox" }, Slot { "calibration.levelLabel", "label" },
            Slot { "calibration.level", "textEditor" }, Slot { "calibration.frequencyLabel", "label" },
            Slot { "calibration.frequency", "textEditor" }, Slot { "calibration.startStop", "textButton" },
            Slot { "calibration.status", "label" },
            Slot::withDefault014 ("calibration.eqResponse", "surface"),
            Slot::withDefault014 ("calibration.eqBandLabel", "label"), Slot::withDefault014 ("calibration.eqBand", "comboBox"),
            Slot::withDefault014 ("calibration.eqBypass", "textButton"),
            Slot::withDefault014 ("calibration.eqFrequencyLabel", "label"), Slot::withDefault014 ("calibration.eqFrequency", "textEditor"),
            Slot::withDefault014 ("calibration.eqGainLabel", "label"), Slot::withDefault014 ("calibration.eqGain", "textEditor"),
            Slot::withDefault014 ("calibration.eqQLabel", "label"), Slot::withDefault014 ("calibration.eqQ", "textEditor"),
            Slot::optional014 ("calibration.eqMasterBypass", "textButton"),
            Slot::optional014 ("calibration.eqType", "textButton"),
            Slot::optional014 ("calibration.trimDial", "rotarySlider"),
            Slot::optional014 ("calibration.delayDial", "rotarySlider"),
            Slot::optional014 ("calibration.eqFrequencyDial", "rotarySlider"),
            Slot::optional014 ("calibration.eqGainDial", "rotarySlider"),
            Slot::optional014 ("calibration.eqQDial", "rotarySlider")
        }), SettingsSection::calibration),
        makeViewDescriptor ("output.title", Kind::label),
        makeDescriptor ("output.mode", Kind::comboBox),
        [] { auto control = version013Descriptor (makeDescriptor ("output.vuReference", Kind::linearSlider, {},
                { "linearVertical" }, { { "linearVertical", "linearSlider" } }));
             control.dimensions = SkinComponentDimensions { 36, 100, 36, 140 }; return control; }(),
        makeDescriptor ("output.reset", Kind::textButton),

        version013Descriptor (makeLabelDescriptor ("settings.appearance.heading")),
        version013Descriptor (makeLabelDescriptor ("settings.appearance.themeHeading")),
        makeViewDescriptor ("settings.appearance.modeLabel", Kind::label),
        makeViewDescriptor ("settings.appearance.mode", Kind::comboBox),
        version014Descriptor (makeLabelDescriptor ("settings.appearance.collectionLayoutLabel"), { 110, 16, 160, 16 }),
        version014Descriptor (makeDescriptor ("settings.appearance.collectionLayout", Kind::comboBox), { 128, 28, 168, 32 }),
        version014Descriptor (makeLabelDescriptor ("settings.appearance.languageLabel"), { 80, 16, 140, 16 }),
        version014Descriptor (makeDescriptor ("settings.appearance.language", Kind::comboBox), { 128, 28, 168, 32 }),
        makeViewDescriptor ("settings.appearance.accentLabel", Kind::label),
        makeViewDescriptor ("settings.appearance.accent", Kind::comboBox),
        [] { auto value = makeViewDescriptor ("settings.appearance.accentCustom", Kind::textButton);
             value.slots = { Slot::optional014 ("picker.surface", "surface"), Slot::optional014 ("picker.input", "textEditor") };
             return value; }(),
        version013Descriptor (makeLabelDescriptor ("settings.appearance.lyrics.heading")),
        version013Descriptor (makeLabelDescriptor ("settings.appearance.lyrics.fontLabel")),
        [] { auto descriptor = version013Descriptor (makeDescriptor ("settings.appearance.lyrics.font", Kind::comboBox, {}, {}, {}, {
                 Slot { "font.search", "textEditor", false }, Slot { "font.list", "table", false },
                 Slot::optional014 ("font.surface", "surface")
             }));
             descriptor.dimensions = SkinComponentDimensions { 180, 32, 280, 32 }; return descriptor; }(),
        version013Descriptor (makeLabelDescriptor ("settings.appearance.lyrics.textSizeLabel")),
        version013Descriptor (makeLabelDescriptor ("settings.appearance.lyrics.textSizeValue", "right")),
        version013Descriptor (makeLabelDescriptor ("settings.appearance.lyrics.lineSpacingLabel")),
        version013Descriptor (makeLabelDescriptor ("settings.appearance.lyrics.lineSpacingValue", "right")),
        [] { auto descriptor = version013Descriptor (makeDescriptor ("settings.appearance.lyrics.textSize", Kind::linearSlider));
             descriptor.dimensions = SkinComponentDimensions { 180, 28, 240, 28 }; return descriptor; }(),
        [] { auto descriptor = version013Descriptor (makeDescriptor ("settings.appearance.lyrics.lineSpacing", Kind::linearSlider));
             descriptor.dimensions = SkinComponentDimensions { 180, 28, 240, 28 }; return descriptor; }(),
        [] { auto descriptor = version013Descriptor (makeDescriptor ("settings.appearance.lyrics.translation", Kind::toggleButton));
             descriptor.dimensions = SkinComponentDimensions { 140, 28, 240, 32 }; return descriptor; }(),
        [] { auto descriptor = version013Descriptor (makeDescriptor ("settings.appearance.lyrics.romanization", Kind::toggleButton));
             descriptor.dimensions = SkinComponentDimensions { 140, 28, 240, 32 }; return descriptor; }(),
        [] { auto descriptor = version013Descriptor (makeIconDescriptor ("settings.appearance.lyrics.reset", "reload"));
             descriptor.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return descriptor; }(),
        [] { auto descriptor = version013Descriptor (makeDescriptor ("settings.appearance.lyrics.preview", Kind::lyrics, {}, {}, {}, {
                 Slot { "line.text", "label", false }, Slot { "line.translation", "label", false },
                 Slot { "line.romanization", "label", false }
             }));
             descriptor.dimensions = SkinComponentDimensions { 240, 160, 400, 192 }; return descriptor; }(),
        makeLabelDescriptor ("settings.title"),
        version013Descriptor (makeDescriptor ("settings.section.playback", Kind::textButton)),
        version013Descriptor (makeDescriptor ("settings.section.lyrics", Kind::textButton)),
        version013Descriptor (makeDescriptor ("settings.section.menuBar", Kind::textButton)),
        version013Descriptor (makeDescriptor ("settings.section.shortcuts", Kind::textButton)),
        version013Descriptor (makeDescriptor ("settings.section.about", Kind::textButton)),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.playback.heading", Kind::label), SettingsSection::playback));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.lyrics.heading", Kind::label), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.shortcuts.heading", Kind::label), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.about.heading", Kind::label), SettingsSection::about));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.playback.modeLabel", Kind::label), SettingsSection::playback));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.playback.mode", Kind::comboBox), SettingsSection::playback));
             value.dimensions = SkinComponentDimensions { 140, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.playback.overlapLabel", Kind::label), SettingsSection::playback));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.playback.overlap", Kind::linearSlider), SettingsSection::playback));
             value.dimensions = SkinComponentDimensions { 140, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.playback.tempoLabel", Kind::label), SettingsSection::playback));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.playback.tempo", Kind::linearSlider), SettingsSection::playback));
             value.dimensions = SkinComponentDimensions { 140, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.playback.status", Kind::label), SettingsSection::playback));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.lyricsHeading", Kind::label), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.visible", Kind::toggleButton), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.pinned", Kind::toggleButton), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.locked", Kind::toggleButton), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.clickThrough", Kind::toggleButton), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.fontLabel", Kind::label), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.font", Kind::comboBox, {}, {}, {}, {
                 Slot { "font.search", "textEditor", false }, Slot { "font.list", "table", false },
                 Slot::optional014 ("font.surface", "surface")
             }), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 180, 32, 280, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeDescriptor ("settings.desktop.preview", Kind::lyrics, {}, {}, {}, {
                 Slot { "line.text", "label", false }, Slot { "line.translation", "label", false },
                 Slot { "line.romanization", "label", false }, Slot { "empty.title", "label", false },
                 Slot { "empty.detail", "label", false },
                 Slot::optional014 ("desktop.content", "lyrics"), Slot::optional014 ("desktop.surface", "surface")
             }));
             value.dimensions = SkinComponentDimensions { 240, 160, 400, 192 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.sizeLabel", Kind::label), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 20, 80, 20 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.size", Kind::linearSlider), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 180, 28, 240, 28 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.lineSpacingLabel", Kind::label), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 20, 80, 20 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.lineSpacing", Kind::linearSlider), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 180, 28, 240, 28 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.desktop.lineSpacingValue", "right"));
             value.dimensions = SkinComponentDimensions { 48, 20, 88, 20 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.desktop.reset", "reload"), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.opacityLabel", Kind::label), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.opacity", Kind::linearSlider), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 140, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.linesLabel", Kind::label), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.lines", Kind::comboBox), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 140, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.translation", Kind::toggleButton), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.desktop.romanization", Kind::toggleButton), SettingsSection::lyrics));
             value.dimensions = SkinComponentDimensions { 64, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.menuBar.heading", Kind::label), SettingsSection::menuBar));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.menuBar.enabled", Kind::toggleButton), SettingsSection::menuBar));
             value.dimensions = SkinComponentDimensions { 64, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.menuBar.captionLabel", Kind::label), SettingsSection::menuBar));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.menuBar.caption", Kind::comboBox), SettingsSection::menuBar));
             value.dimensions = SkinComponentDimensions { 140, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.menuBar.widthLabel", Kind::label), SettingsSection::menuBar));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.menuBar.width", Kind::linearSlider), SettingsSection::menuBar));
             value.dimensions = SkinComponentDimensions { 140, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.menuBar.status", Kind::label), SettingsSection::menuBar));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.shortcuts.playPauseLabel", Kind::label), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.playPause", "edit"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.playPauseClear", "close"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.shortcuts.previousLabel", Kind::label), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.previous", "edit"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.previousClear", "close"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.shortcuts.nextLabel", Kind::label), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.next", "edit"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.nextClear", "close"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.shortcuts.mainLabel", Kind::label), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.main", "edit"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.mainClear", "close"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.shortcuts.lyricsLabel", Kind::label), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.lyrics", "edit"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.lyricsClear", "close"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.shortcuts.defaults", "reload"), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.shortcuts.status", Kind::label), SettingsSection::shortcuts));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.about.version", Kind::label), SettingsSection::about));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.about.weekly", Kind::toggleButton), SettingsSection::about));
             value.dimensions = SkinComponentDimensions { 64, 28, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.about.check", "reload"), SettingsSection::about));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.about.status", Kind::label), SettingsSection::about));
             value.dimensions = SkinComponentDimensions { 64, 20, 240, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.about.notes", Kind::textEditor), SettingsSection::about));
             value.dimensions = SkinComponentDimensions { 240, 64, 240, 64 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.about.release", "externalLink"), SettingsSection::about));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeSectionDescriptor (makeIconDescriptor ("settings.about.download", "import"), SettingsSection::about));
             value.dimensions = SkinComponentDimensions { 28, 28, 32, 32 }; return value; }(),
        version014Descriptor (makeDescriptor ("settings.about.privacy", Kind::textButton), { 88, 28, 114, 32 }),
        version014Descriptor (makeDescriptor ("settings.about.licences", Kind::textButton), { 88, 28, 114, 32 }),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.playback.overlapValue", "right")); value.dimensions = SkinComponentDimensions { 48, 20, 64, 20 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.playback.tempoValue", "right")); value.dimensions = SkinComponentDimensions { 48, 20, 64, 20 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.desktop.sizeValue", "right")); value.dimensions = SkinComponentDimensions { 48, 20, 64, 20 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.desktop.opacityValue", "right")); value.dimensions = SkinComponentDimensions { 48, 20, 64, 20 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.menuBar.widthValue", "right")); value.dimensions = SkinComponentDimensions { 48, 20, 64, 20 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.shortcuts.playPauseValue", "right")); value.dimensions = SkinComponentDimensions { 96, 24, 168, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.shortcuts.previousValue", "right")); value.dimensions = SkinComponentDimensions { 96, 24, 168, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.shortcuts.nextValue", "right")); value.dimensions = SkinComponentDimensions { 96, 24, 168, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.shortcuts.mainValue", "right")); value.dimensions = SkinComponentDimensions { 96, 24, 168, 32 }; return value; }(),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.shortcuts.lyricsValue", "right")); value.dimensions = SkinComponentDimensions { 96, 24, 168, 32 }; return value; }(),
        makeViewDescriptor ("settings.section.audio"),
        makeViewDescriptor ("settings.section.calibration"),
        makeViewDescriptor ("settings.section.loudness"),
        makeViewDescriptor ("settings.section.music"),
        [] { auto button = version013Descriptor (makeDescriptor ("settings.section.sources", Kind::textButton));
             button.dimensions = SkinComponentDimensions { 104, 28, 116, 32 }; return button; }(),
        version013Descriptor (makeSectionDescriptor (makeDescriptor ("settings.sources.panel", Kind::musicSources, {}, {}, {}, {
            { "field.label", "label" }, { "field.editor", "textEditor" }, { "selector", "comboBox" },
            { "action", "textButton" }, { "action.icon", "textButton", false }, { "action.primary", "textButton", false },
            { "action.secondary", "textButton", false }, { "navigation", "textButton", false }, { "heading", "label", false },
            { "section", "label", false }, { "notice", "textEditor", false }, { "enabled", "toggleButton" }, { "items", "table" },
            { "progress", "progressBar" }, { "status", "label" }, { "folders", "directoryList", false },
            { "cache.mode", "comboBox", false }, { "cache.preload", "comboBox", false }, { "cache.status", "label", false },
            Slot::optional014 ("action.disclosure", "textButton"),
            Slot::optional014 ("action.update", "textButton"),
            Slot::optional014 ("navigation.surface", "surface"),
            Slot::optional014 ("form.surface", "surface"),
            Slot::optional014 ("cache.surface", "surface"),
            Slot::optional014 ("folders.surface", "surface"),
            Slot::optional014 ("feedback.surface", "surface")
        }), SettingsSection::sources)),
        makeViewDescriptor ("settings.section.plugins"),
        makeViewDescriptor ("settings.section.appearance"),
        makeIconDescriptor ("settings.close", "close"),
        makeLabelDescriptor ("settings.audio.heading"),
        version013Descriptor (makeLabelDescriptor ("settings.audio.playbackHeading")),
        version013Descriptor (makeLabelDescriptor ("settings.audio.outputHeading")),
        makeViewDescriptor ("settings.audio.inputLabel", Kind::label),
        makeViewDescriptor ("settings.audio.input", Kind::comboBox),
        makeViewDescriptor ("settings.audio.inputToggle", Kind::textButton),
        makeViewDescriptor ("settings.audio.inputStatus", Kind::label),
        [] { auto toggle = version013Descriptor (makeDescriptor ("settings.audio.systemPlayback", Kind::toggleButton));
             toggle.dimensions = SkinComponentDimensions { 144, 28, 156, 32 }; return toggle; }(),
        version013Descriptor (makeLabelDescriptor ("settings.audio.systemPlaybackDescription")),
        makeViewDescriptor ("settings.audio.deviceLabel", Kind::label),
        makeViewDescriptor ("settings.audio.sampleRateLabel", Kind::label),
        makeViewDescriptor ("settings.audio.bufferSizeLabel", Kind::label),
        makeViewDescriptor ("settings.audio.channelLayoutLabel", Kind::label),
        makeLabelDescriptor ("settings.loudness.heading"),
        makeLabelDescriptor ("settings.loudness.modeLabel"),
        makeLabelDescriptor ("settings.loudness.targetLabel"),
        makeSectionDescriptor (makeDescriptor ("settings.loudness.mode", Kind::comboBox), SettingsSection::loudness),
        makeSectionDescriptor (makeDescriptor ("settings.loudness.target", Kind::comboBox), SettingsSection::loudness),
        makeDescriptor ("settings.loudness.preventClipping", Kind::toggleButton),
        makeDescriptor ("settings.loudness.analyze", Kind::textButton),
        makeDescriptor ("settings.loudness.cancel", Kind::textButton),
        makeLabelDescriptor ("settings.loudness.status"),
        makeLabelDescriptor ("settings.calibration.title"),
        makeDescriptor ("settings.audio.device", Kind::comboBox, { Entry::settings }),
        makeIconDescriptor ("settings.audio.deviceConfiguration", "settings"),
        makeDescriptor ("settings.audio.sampleRate", Kind::comboBox, { Entry::settings }),
        makeDescriptor ("settings.audio.bufferSize", Kind::comboBox, { Entry::settings }),
        makeDescriptor ("settings.audio.channelLayout", Kind::comboBox, { Entry::settings }),
        makeReadOnlyDescriptor ("settings.audio.channelMap", Kind::channelMap, {
            Slot { "row.surface", "surface" }, Slot { "row.source", "label" },
            Slot { "row.destination", "label" },
            Slot { "header.label", "label" }, Slot { "empty.message", "label" }
        }),
        makeDescriptor ("settings.audio.routing", Kind::channelMap, {}, {}, {}, {
            Slot { "row.surface", "surface" }, Slot { "row.source", "label" },
            Slot { "row.destination", "label" }, Slot { "row.output", "comboBox" },
            Slot { "header.label", "label" }, Slot { "empty.message", "label" }
        }),
        makeLabelDescriptor ("settings.plugins.formats"),
        version014Descriptor (makeDescriptor ("settings.plugins.isolation", Kind::toggleButton), { 148, 28, 176, 32 }),
        version013Descriptor (makeLabelDescriptor ("settings.plugins.scanHeading")),
        version013Descriptor (makeLabelDescriptor ("settings.plugins.inventoryHeading")),
        version013Descriptor (makeLabelDescriptor ("settings.plugins.reconfigurationTransitionLabel")),
        version013Descriptor (makeDescriptor ("settings.plugins.reconfigurationTransition", Kind::comboBox)),
        makeDescriptor ("settings.plugins.enableVst3", Kind::toggleButton),
        makeDescriptor ("settings.plugins.enableAu", Kind::toggleButton),
        makeDescriptor ("settings.plugins.filter", Kind::textEditor),
        makeDescriptor ("settings.plugins.typeFilter", Kind::comboBox),
        makeDescriptor ("settings.plugins.manufacturerFilter", Kind::comboBox),
        makeDescriptor ("settings.plugins.formatFilter", Kind::comboBox),
        makePluginListDescriptor ("effects.browser.list", "0.12.0"),
        makePluginListDescriptor ("settings.plugins.knownList"),
        makeIconDescriptor ("settings.plugins.scanAll", "scan", { Entry::settings }),
        [] { auto descriptor = makeIconDescriptor ("settings.plugins.scanFolder", "folderAdd", { Entry::settings });
             descriptor.slots.push_back ({ "icon.folderSearch", "surface", false }); return descriptor; }(),
        makeIconDescriptor ("settings.plugins.cancel", "stop", { Entry::settings }),
        version013Descriptor (makeLabelDescriptor ("settings.plugins.scanStatus")),
        makeDescriptor ("settings.plugins.progress", Kind::progressBar, { Entry::settings }),
        makeDescriptor ("settings.plugins.scanScope", Kind::comboBox),
        makeLabelDescriptor ("settings.plugins.defaultLocations"),
        makeDescriptor ("settings.plugins.customDirectories", Kind::comboBox),
        makeIconDescriptor ("settings.plugins.removeDirectory", "folderRemove"),
        makeLabelDescriptor ("settings.skins.heading"),
        makeDescriptor ("settings.skins.library", Kind::skinList, { Entry::settings }, { "fitRows" }, { { "fitRows", "skinList" } }, {
            Slot { "row.surface", "surface" }, Slot { "row.name", "label" },
            Slot { "row.author", "label" }, Slot { "row.version", "label" },
            Slot { "row.status", "label" }, Slot { "empty.message", "label" }
        }),
        makeIconDescriptor ("settings.skins.import", "import", { Entry::settings }),
        makeIconDescriptor ("settings.skins.remove", "remove"),
        makeIconDescriptor ("settings.skins.preview", "preview"),
        makeDescriptor ("settings.skins.apply", Kind::textButton, { Entry::settings }),
        makeDescriptor ("settings.skins.cancelPreview", Kind::textButton, { Entry::settings }),
        version013Descriptor (makeIconDescriptor ("settings.skins.actions", "more")),
        [] { auto value = version013Descriptor (makeLabelDescriptor ("settings.skins.error"));
             value.dimensions = SkinComponentDimensions { 100, 24, 240, 26 }; return value; }(),
        makeIconDescriptor ("settings.skins.reload", "reload", {}, "leading"),
        makeLabelDescriptor ("settings.music.heading"),
        makeSectionDescriptor (makeDescriptor ("settings.music.directories", Kind::directoryList, {}, { "fitRows" }, { { "fitRows", "directoryList" } }, {
            Slot { "row.surface", "surface" }, Slot { "row.name", "label" },
            Slot { "row.path", "label" }, Slot { "row.status", "label" },
            Slot { "empty.message", "label" }
        }), SettingsSection::music),
        makeSectionDescriptor (makeIconDescriptor ("settings.music.add", "folderAdd"), SettingsSection::music),
        makeIconDescriptor ("settings.music.scan", "scan"),
        makeIconDescriptor ("settings.music.cancel", "stop"),
        makeIconDescriptor ("settings.music.remove", "folderRemove"),
        makeDescriptor ("settings.music.automatic", Kind::toggleButton),
        [] { auto value = makeDescriptor ("settings.music.exclusions", Kind::textEditor);
             value.dimensions = SkinComponentDimensions { 100, 30, 300, 32 }; return value; }(),
        makeLabelDescriptor ("settings.music.status"),
        makeRuntimeDescriptor ("library.smartPlaylistEditor", Kind::smartPlaylistEditor,
                               "ancillaryStyles.smartPlaylistEditor", {
            Slot { "editor.heading", "label" }, Slot { "editor.nameLabel", "label" },
            Slot { "editor.name", "textEditor" }, Slot { "editor.match", "comboBox" },
            Slot { "editor.rules", "smartPlaylistRuleList" }, Slot { "editor.add", "textButton" },
            Slot { "editor.preview", "label" }, Slot { "editor.save", "textButton" },
            Slot { "editor.cancel", "textButton" },
            Slot::optional014 ("editor.metadata", "smartPlaylistEditor"),
            Slot::optional014 ("editor.importReview", "smartPlaylistEditor"),
            Slot::optional014 ("editor.matches", "table")
        }),
        makeRuntimeDescriptor ("library.smartPlaylistRules", Kind::smartPlaylistRuleList,
                               "smartPlaylistEditor.<style>.slots[\"editor.rules\"]", {
            Slot { "rule.field", "comboBox" }, Slot { "rule.operator", "comboBox" },
            Slot { "rule.value", "textEditor" }, Slot { "rule.boolean", "comboBox" },
            Slot { "rule.remove", "textButton" }
        })
    };
    return values;
}
} // namespace

const std::vector<juce::String>& skinLayoutEntryNames()
{
    static const std::vector<juce::String> names { "studio", "listening", "effects", "settings", "library", "collection", "immersive", "mini", "online" };
    return names;
}

std::optional<SkinLayoutEntry> skinLayoutEntryFromName (juce::StringRef name)
{
    const auto& names = skinLayoutEntryNames();
    const auto found = std::find (names.begin(), names.end(), juce::String (name));
    if (found == names.end()) return std::nullopt;
    return static_cast<SkinLayoutEntry> (std::distance (names.begin(), found));
}

juce::String skinLayoutEntryName (SkinLayoutEntry entry)
{
    return skinLayoutEntryNames()[static_cast<size_t> (entry)];
}

const std::set<SkinLayoutEntry>& requiredSkinLayoutEntries()
{
    static const std::set<SkinLayoutEntry> entries {
        SkinLayoutEntry::studio, SkinLayoutEntry::listening, SkinLayoutEntry::effects, SkinLayoutEntry::settings
    };
    return entries;
}

const std::vector<SkinComponentDescriptor>& PlayerComponentCatalog::descriptors()
{
    return catalog();
}

const PlayerComponentCatalog::SlotMap& PlayerComponentCatalog::slotsForTarget (const juce::String& target)
{
    static const auto tables = []
    {
        std::map<juce::String, SlotMap> result;
        for (const auto& component : descriptors())
        {
            const auto collect = [&] (const juce::String& owner)
            {
                for (const auto& slot : component.slots)
                    result[owner].try_emplace (slot.name, slot);
            };
            collect (component.defaultRendererTarget);
            for (const auto& [_, owner] : component.rendererTargetByPresentation) collect (owner);
        }
        for (const auto* name : { "signal.source", "signal.output", "signal.neutral",
                                  "signal.change", "signal.unverified" })
            result["popupMenu"].try_emplace (name, SkinComponentDescriptor::Slot::optional014 (name, "surface"));

        // Internal buttons share the same target as independently placed buttons.
        for (const auto& [name, _] : iconPathData())
        {
            const auto key = "icon." + name;
            result["textButton"].try_emplace (key, SkinComponentDescriptor::Slot::optional014 (key.toRawUTF8(), "surface"));
        }
        return result;
    }();
    static const SlotMap empty;
    const auto found = tables.find (target);
    return found == tables.end() ? empty : found->second;
}

const SkinComponentDescriptor* PlayerComponentCatalog::find (const juce::String& id)
{
    const auto& values = catalog();
    const auto found = std::find_if (values.begin(), values.end(), [&] (const auto& value)
    {
        return value.id == id;
    });
    return found == values.end() ? nullptr : &*found;
}

bool PlayerComponentCatalog::isRequired (const juce::String& id, SkinLayoutEntry entry)
{
    for (const auto& descriptor : descriptors())
        if (descriptor.requiredIn.contains (entry)
            && (descriptor.id == id || descriptor.requiredAlternatives.contains (id)))
            return true;
    return false;
}

juce::String PlayerComponentCatalog::fallbackIconPathData (juce::StringRef iconNameRef)
{
    const juce::String iconName (iconNameRef);
    const auto& paths = iconPathData();
    const auto found = paths.find (iconName);
    return found == paths.end() ? juce::String() : found->second;
}

std::shared_ptr<const juce::Path> PlayerComponentCatalog::fallbackIconPath (
    juce::StringRef iconNameRef)
{
    const juce::String iconName (iconNameRef);
    static const auto compiled = []
    {
        std::map<juce::String, std::shared_ptr<const juce::Path>> result;
        for (const auto& [name, data] : iconPathData())
            if (const auto path = skinCompileSvgPathData (data, 256))
                result.emplace (name, path->path);
        return result;
    }();
    const auto found = compiled.find (iconName);
    return found == compiled.end() ? nullptr : found->second;
}

SkinComponentDimensions PlayerComponentCatalog::dimensionsForTarget (juce::StringRef targetRef)
{
    const juce::String target (targetRef);
    if (target == "onlineCatalog") return { 440, 248, 760, 420 };
    if (target == "musicSources") return { 380, 240, 660, 440 };
    if (target == "visualizer") return { 840, 440, 940, 480 };
    if (target == "lyrics") return { 80, 28, 360, 300 };
    if (target == "label") return { 0, 16, 80, 20 };
    if (target == "textButton") return { 28, 28, 84, 34 };
    if (target == "toggleButton") return { 28, 28, 104, 30 };
    if (target == "comboBox") return { 60, 28, 132, 32 };
    if (target == "textEditor") return { 60, 28, 160, 32 };
    if (target == "linearSlider") return { 60, 24, 140, 28 };
    if (target == "rotarySlider") return { 48, 48, 72, 72 };
    if (target == "progressBar") return { 40, 4, 140, 6 };
    if (target == "table") return { 180, 100, 360, 220 };
    if (target == "playlistGrid") return { 120, 160, 600, 400 };
    if (target == "artwork") return { 120, 120, 300, 300 };
    if (target == "effectChain") return { 220, 120, 360, 300 };
    if (target == "outputCalibration") return { 180, 160, 340, 400 };
    if (target == "outputStage") return { 180, 140, 300, 420 };
    if (target == "smartPlaylistEditor") return { 560, 360, 760, 480 };
    if (target == "smartPlaylistRuleList") return { 512, 100, 700, 240 };
    if (target == "directoryList") return { 180, 100, 360, 160 };
    if (target == "channelMixer" || target == "channelMap" || target == "pluginList" || target == "skinList")
        return { 180, 100, 360, 240 };
    return {};
}
