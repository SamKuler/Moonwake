#include "SkinLayoutDefinition.h"

#include <algorithm>

const std::map<juce::String, SkinExpressionType>& skinLayoutContextTypes()
{
    static const std::map<juce::String, SkinExpressionType> types {
        { "view.queueOpen", SkinExpressionType::boolean },
        { "view.lyricsOpen", SkinExpressionType::boolean },
        { "view.listeningView", SkinExpressionType::string },
        { "view.settingsSection", SkinExpressionType::string },
        { "view.effectsBrowserOpen", SkinExpressionType::boolean },
        { "view.miniExpanded", SkinExpressionType::boolean },
        { "window.fullscreen", SkinExpressionType::boolean },
        { "view.controlsVisible", SkinExpressionType::boolean }
    };
    return types;
}

std::optional<SkinExpressionValue> SkinLayoutState::lookup (std::string_view path) const
{
    if (path == "view.queueOpen") return queueOpen;
    if (path == "view.lyricsOpen") return lyricsOpen;
    if (path == "view.listeningView") return juce::String (listeningViewName (listeningView).data());
    if (path == "view.settingsSection") return juce::String (settingsSectionName (settingsSection).data());
    if (path == "view.effectsBrowserOpen") return effectsBrowserOpen;
    if (path == "view.miniExpanded") return miniExpanded;
    if (path == "window.fullscreen") return fullscreen;
    if (path == "view.controlsVisible") return controlsVisible;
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
    // Queue and lyrics controls have reachability contracts even without expressions.
    expand (&SkinLayoutState::queueOpen, std::array { false, true });
    expand (&SkinLayoutState::lyricsOpen, std::array { false, true });
    if (paths.contains ("view.listeningView"))
        expand (&SkinLayoutState::listeningView,
                std::array { ListeningView::deck, ListeningView::artwork, ListeningView::lyrics });
    if (paths.contains ("view.settingsSection"))
        expand (&SkinLayoutState::settingsSection, std::array { SettingsSection::audio,
            SettingsSection::calibration, SettingsSection::loudness, SettingsSection::music,
            SettingsSection::plugins, SettingsSection::appearance });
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
        return ! state.controlsVisible && (! state.fullscreen || state.listeningView == ListeningView::deck
            || state.queueOpen || state.effectsBrowserOpen);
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
