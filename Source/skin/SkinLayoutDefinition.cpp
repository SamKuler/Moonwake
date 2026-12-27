#include "SkinLayoutDefinition.h"

#include <algorithm>

const std::map<juce::String, SkinExpressionType>& skinLayoutContextTypes()
{
    static const std::map<juce::String, SkinExpressionType> types {
        { "view.liveInput", SkinExpressionType::boolean },
        { "view.systemPlaybackActive", SkinExpressionType::boolean },
        { "view.systemAudio", SkinExpressionType::boolean },
        { "view.systemMediaAvailable", SkinExpressionType::boolean },
        { "view.queueOpen", SkinExpressionType::boolean },
        { "view.consoleInspectorExpanded", SkinExpressionType::boolean },
        { "view.consoleSpatial", SkinExpressionType::boolean },
        { "view.lyricsOpen", SkinExpressionType::boolean },
        { "view.listeningView", SkinExpressionType::string },
        { "view.artworkStyle", SkinExpressionType::string },
        { "view.navigationCanGoBack", SkinExpressionType::boolean },
        { "view.customAccent", SkinExpressionType::boolean },
        { "view.librarySearch", SkinExpressionType::boolean },
        { "view.consoleMixing", SkinExpressionType::boolean },
        { "view.libraryHome", SkinExpressionType::boolean },
        { "view.compactCollection", SkinExpressionType::boolean },
        { "view.settingsTaskActive", SkinExpressionType::boolean },
        { "view.skinError", SkinExpressionType::boolean },
        { "view.releaseNotesAvailable", SkinExpressionType::boolean },
        { "view.settingsSection", SkinExpressionType::string },
        { "view.settingsGroup", SkinExpressionType::string },
        { "view.effectsBrowserOpen", SkinExpressionType::boolean },
        { "view.miniExpanded", SkinExpressionType::boolean },
        { "window.fullscreen", SkinExpressionType::boolean },
        { "view.controlsVisible", SkinExpressionType::boolean },
        { "view.darkAppearance", SkinExpressionType::boolean }
    };
    return types;
}

std::optional<SkinSettingsTaskControls> SkinSettingsTaskControls::forSection (SettingsSection section)
{
    switch (section)
    {
        case SettingsSection::music: return SkinSettingsTaskControls { "settings.music.scan", "settings.music.cancel" };
        case SettingsSection::plugins: return SkinSettingsTaskControls { "settings.plugins.scanAll", "settings.plugins.cancel", nullptr, "settings.plugins.progress" };
        case SettingsSection::loudness: return SkinSettingsTaskControls { "settings.loudness.analyze", "settings.loudness.cancel" };
        case SettingsSection::appearance: return SkinSettingsTaskControls { "settings.skins.preview", "settings.skins.cancelPreview", "settings.skins.apply" };
        case SettingsSection::audio: case SettingsSection::calibration: case SettingsSection::sources:
        case SettingsSection::playback: case SettingsSection::lyrics: case SettingsSection::menuBar: case SettingsSection::shortcuts: case SettingsSection::about: return {};
    }
    return {};
}

std::optional<SkinExpressionValue> SkinLayoutState::lookup (std::string_view path) const
{
    if (path == "view.liveInput") return liveInput;
    if (path == "view.systemPlaybackActive") return systemPlaybackActive;
    if (path == "view.systemAudio") return systemAudio;
    if (path == "view.systemMediaAvailable") return systemMediaAvailable;
    if (path == "view.queueOpen") return queueOpen;
    if (path == "view.consoleInspectorExpanded") return consoleInspectorExpanded;
    if (path == "view.consoleSpatial") return consoleSpatial;
    if (path == "view.lyricsOpen") return lyricsOpen;
    if (path == "view.listeningView") return juce::String (listeningViewName (listeningView).data());
    if (path == "view.artworkStyle")
    {
        switch (artworkStyle)
        {
            case ArtworkStyle::cover: return juce::String ("cover");
            case ArtworkStyle::vinyl: return juce::String ("vinyl");
            case ArtworkStyle::tapeMachine: return juce::String ("tapeMachine");
        }
    }
    if (path == "view.navigationCanGoBack") return navigationCanGoBack;
    if (path == "view.customAccent") return customAccent;
    if (path == "view.librarySearch") return librarySearch;
    if (path == "view.consoleMixing") return consoleMixing;
    if (path == "view.libraryHome") return libraryHome;
    if (path == "view.compactCollection") return compactCollection;
    if (path == "view.settingsTaskActive") return settingsTaskActive;
    if (path == "view.skinError") return skinError;
    if (path == "view.releaseNotesAvailable") return releaseNotesAvailable;
    if (path == "view.settingsSection") return juce::String (settingsSectionName (settingsSection).data());
    if (path == "view.settingsGroup") return juce::String (settingsSectionName (settingsSectionGroup (settingsSection)).data());
    if (path == "view.effectsBrowserOpen") return effectsBrowserOpen;
    if (path == "view.miniExpanded") return miniExpanded;
    if (path == "window.fullscreen") return fullscreen;
    if (path == "view.controlsVisible") return controlsVisible;
    if (path == "view.darkAppearance") return darkAppearance;
    return std::nullopt;
}

bool SkinLayoutState::matches (const std::optional<SkinExpression>& expression) const
{
    if (! expression) return true;
    const auto value = expression->evaluate ({ [this] (std::string_view path) { return lookup (path); } });
    return value && std::holds_alternative<bool> (*value) && std::get<bool> (*value);
}

std::vector<SkinLayoutState> skinLayoutStateSamples (const std::set<juce::String>& paths)
{
    std::vector<SkinLayoutState> states (1);
    const auto expand = [&] <typename T, size_t N> (T SkinLayoutState::* member, const std::array<T, N>& values)
    {
        const auto previous = states;
        states.clear();
        states.reserve (previous.size() * N);
        for (const auto& state : previous)
            for (const auto value : values)
            {
                auto next = state;
                next.*member = value;
                states.push_back (next);
            }
    };
    const auto mediaState = paths.contains ("view.systemMediaAvailable");
    if (paths.contains ("view.liveInput") || paths.contains ("view.systemAudio") || mediaState)
        expand (&SkinLayoutState::liveInput, std::array { false, true });
    if (paths.contains ("view.systemAudio") || mediaState)
        expand (&SkinLayoutState::systemAudio, std::array { false, true });
    if (mediaState) expand (&SkinLayoutState::systemMediaAvailable, std::array { false, true });
    if (paths.contains ("view.systemPlaybackActive"))
        expand (&SkinLayoutState::systemPlaybackActive, std::array { false, true });
    if (paths.contains ("view.navigationCanGoBack"))
        expand (&SkinLayoutState::navigationCanGoBack, std::array { false, true });
    if (paths.contains ("view.darkAppearance"))
        expand (&SkinLayoutState::darkAppearance, std::array { false, true });
    if (paths.contains ("view.librarySearch"))
        expand (&SkinLayoutState::librarySearch, std::array { false, true });
    if (paths.contains ("view.consoleMixing"))
        expand (&SkinLayoutState::consoleMixing, std::array { false, true });
    if (paths.contains ("view.libraryHome"))
        expand (&SkinLayoutState::libraryHome, std::array { false, true });
    if (paths.contains ("view.compactCollection"))
        expand (&SkinLayoutState::compactCollection, std::array { false, true });
    if (paths.contains ("view.consoleSpatial"))
        expand (&SkinLayoutState::consoleSpatial, std::array { false, true });
    if (paths.contains ("view.consoleInspectorExpanded"))
        expand (&SkinLayoutState::consoleInspectorExpanded, std::array { false, true });
    // Queue and lyrics controls have reachability contracts even without expressions.
    expand (&SkinLayoutState::queueOpen, std::array { false, true });
    expand (&SkinLayoutState::lyricsOpen, std::array { false, true });
    if (paths.contains ("view.listeningView"))
        expand (&SkinLayoutState::listeningView,
                std::array { ListeningView::deck, ListeningView::artwork, ListeningView::lyrics, ListeningView::visualizer });
    if (paths.contains ("view.artworkStyle"))
        expand (&SkinLayoutState::artworkStyle, std::array { ArtworkStyle::cover, ArtworkStyle::vinyl, ArtworkStyle::tapeMachine });
    if (paths.contains ("view.settingsSection") || paths.contains ("view.settingsGroup"))
        expand (&SkinLayoutState::settingsSection, std::array { SettingsSection::audio,
            SettingsSection::calibration, SettingsSection::loudness, SettingsSection::music,
            SettingsSection::plugins, SettingsSection::appearance, SettingsSection::sources,
            SettingsSection::playback, SettingsSection::lyrics, SettingsSection::menuBar, SettingsSection::shortcuts, SettingsSection::about });
    if (paths.contains ("view.settingsTaskActive"))
    {
        const auto idle = states;
        for (auto state : idle)
            if (SkinSettingsTaskControls::forSection (state.settingsSection))
            {
                state.settingsTaskActive = true;
                states.push_back (state);
            }
    }
    if (paths.contains ("view.customAccent"))
    {
        const auto standard = states;
        for (auto state : standard)
            if (state.settingsSection == SettingsSection::appearance)
            {
                state.customAccent = true;
                states.push_back (state);
            }
    }
    if (paths.contains ("view.skinError"))
        expand (&SkinLayoutState::skinError, std::array { false, true });
    if (paths.contains ("view.releaseNotesAvailable"))
        expand (&SkinLayoutState::releaseNotesAvailable, std::array { false, true });
    if (paths.contains ("view.effectsBrowserOpen"))
        expand (&SkinLayoutState::effectsBrowserOpen, std::array { false, true });
    if (paths.contains ("view.miniExpanded"))
        expand (&SkinLayoutState::miniExpanded, std::array { false, true });
    if (paths.contains ("window.fullscreen") || paths.contains ("view.controlsVisible"))
        expand (&SkinLayoutState::fullscreen, std::array { false, true });
    if (paths.contains ("view.controlsVisible"))
        expand (&SkinLayoutState::controlsVisible, std::array { true, false });
    std::erase_if (states, [] (const auto& state)
    {
        return (state.systemAudio && ! state.liveInput)
            || (state.systemPlaybackActive && state.liveInput)
            || (state.systemMediaAvailable && ! state.systemAudio)
            || (state.liveInput && state.queueOpen)
            || (! state.controlsVisible && (! state.fullscreen || state.listeningView == ListeningView::deck
                || state.queueOpen || state.effectsBrowserOpen));
    });
    return states;
}

SkinScrollLayout::SkinScrollLayout (const SkinScrollLayout& other)
    : direction (other.direction),
      child (other.child != nullptr ? std::make_unique<SkinLayoutNode> (*other.child) : nullptr)
{
}

SkinScrollLayout& SkinScrollLayout::operator= (const SkinScrollLayout& other)
{
    if (this != &other)
    {
        direction = other.direction;
        child = other.child != nullptr ? std::make_unique<SkinLayoutNode> (*other.child) : nullptr;
    }
    return *this;
}

SkinScrollLayout::~SkinScrollLayout() = default;

SkinLayoutNodeType SkinLayoutNode::type() const
{
    return nodeType;
}

SkinLayoutDefinition::Selection SkinLayoutDefinition::select (juce::Rectangle<float> bounds, float scale,
                                                             WorkspaceMode mode, const SkinLayoutState& state) const
{
    for (const auto& bp : breakpoints)
        if ((! bp.workspace || *bp.workspace == mode) && state.matches (bp.stateCondition)
            && bp.widths.contains (bounds.getWidth()) && bp.heights.contains (bounds.getHeight())
            && bp.scaleFactors.contains (scale))
        {
            auto styles = ancillaryStyles;
            for (const auto& [target, style] : bp.ancillaryStyles) styles.insert_or_assign (target, style);
            return { bp.root, std::move (styles) };
        }
    return { base, ancillaryStyles };
}

const SkinLayoutNode* SkinLayoutNode::visibleComponent (const juce::String& id, const SkinLayoutState& state) const
{
    if (! common.visible || ! state.matches (common.visibleWhen)) return nullptr;
    return std::visit ([&] (const auto& content) -> const SkinLayoutNode*
    {
        using T = std::decay_t<decltype (content)>;
        if constexpr (std::is_same_v<T, SkinComponentLayout>)
            return content.componentId == id ? this : nullptr;
        else if constexpr (std::is_same_v<T, SkinScrollLayout>)
            return content.child ? content.child->visibleComponent (id, state) : nullptr;
        else if constexpr (requires { content.children; })
            for (const auto& child : content.children)
                if (const auto* found = child.visibleComponent (id, state)) return found;
        return nullptr;
    }, payload);
}
