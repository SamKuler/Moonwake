#pragma once

#include "app/WorkspaceMode.h"
#include "app/PlayerViewMode.h"
#include "SkinExpression.h"
#include <array>

#include <juce_graphics/juce_graphics.h>

#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <variant>
#include <vector>

struct SkinLength
{
    enum class Unit { automatic, pixels, percent, fraction };
    Unit unit = Unit::automatic;
    float value = 0.0f;
};

enum class SkinLayoutNodeType { row, column, grid, stack, scroll, component, visual };
enum class SkinAlign { automatic, start, centre, end, stretch };
enum class SkinJustify { start, centre, end, spaceBetween, spaceAround };

struct SkinInsets
{
    SkinLength top, right, bottom, left;
};

struct SkinAnchors
{
    std::optional<SkinLength> top, right, bottom, left;
    std::optional<float> centreX, centreY;
};

struct SkinSettingsTaskControls
{
    const char* start;
    const char* cancel;
    const char* apply = nullptr;
    const char* progress = nullptr;

    [[nodiscard]] static std::optional<SkinSettingsTaskControls> forSection (SettingsSection);
};

struct SkinLayoutState
{
    bool queueOpen = false;
    bool lyricsOpen = false;
    ListeningView listeningView = ListeningView::deck;
    SettingsSection settingsSection = SettingsSection::audio;
    bool effectsBrowserOpen = false;
    bool miniExpanded = false;
    bool fullscreen = false;
    bool controlsVisible = true;
    bool darkAppearance = false;
    bool liveInput = false;
    bool systemAudio = false;
    bool systemMediaAvailable = false;
    bool settingsTaskActive = false, customAccent = false;
    std::map<juce::String, int> listRowCounts {};
    bool systemPlaybackActive = false;
    bool navigationCanGoBack = false;
    ArtworkStyle artworkStyle = ArtworkStyle::cover;
    bool skinError = false;
    bool releaseNotesAvailable = false;
    bool consoleInspectorExpanded = true;
    bool consoleSmallBank = false;
    bool consoleMixing = true;
    bool consoleSpatial = false;
    bool onlineCatalogue = true;
    bool compactCollection = false;
    bool libraryHome = false;
    bool librarySearch = false;
    bool operator== (const SkinLayoutState&) const = default;

    [[nodiscard]] std::optional<SkinExpressionValue> lookup (std::string_view) const;
    [[nodiscard]] bool matches (const std::optional<SkinExpression>&) const;
};

[[nodiscard]] const std::map<juce::String, SkinExpressionType>& skinLayoutContextTypes();
[[nodiscard]] std::vector<SkinLayoutState> skinLayoutStateSamples (const std::set<juce::String>& paths);

struct SkinLayoutCommon
{
    juce::String id, style, selectedBy, animationId;
    SkinLength width, height;
    float minWidth = 0.0f, minHeight = 0.0f;
    float maxWidth = std::numeric_limits<float>::infinity();
    float maxHeight = std::numeric_limits<float>::infinity();
    float grow = 0.0f, shrink = 1.0f;
    SkinInsets margin, padding;
    float aspectRatio = 0.0f, opacity = 1.0f;
    int zIndex = 0, gridColumn = 0, gridRow = 0, columnSpan = 1, rowSpan = 1;
    bool visible = true, clip = false;
    bool blocksPointer = false;
    std::optional<SkinExpression> visibleWhen;
    SkinAnchors anchors;
    SkinAlign alignSelf = SkinAlign::automatic;
};

struct SkinLayoutNode;

struct SkinFlexLayout
{
    float gap = 0.0f;
    SkinAlign align = SkinAlign::stretch;
    SkinJustify justify = SkinJustify::start;
    std::vector<SkinLayoutNode> children;
};

struct SkinGridLayout
{
    std::vector<SkinLength> columns, rows;
    float columnGap = 0.0f, rowGap = 0.0f;
    std::vector<SkinLayoutNode> children;
};

struct SkinStackLayout { std::vector<SkinLayoutNode> children; };

struct SkinScrollLayout
{
    enum class Direction { vertical, horizontal };
    SkinScrollLayout() = default;
    SkinScrollLayout (const SkinScrollLayout&);
    SkinScrollLayout& operator= (const SkinScrollLayout&);
    SkinScrollLayout (SkinScrollLayout&&) noexcept = default;
    SkinScrollLayout& operator= (SkinScrollLayout&&) noexcept = default;
    ~SkinScrollLayout();

    Direction direction = Direction::vertical;
    std::unique_ptr<SkinLayoutNode> child;
};

struct SkinComponentLayout
{
    juce::String componentId, presentation;
    int focusOrder = 0;
};

struct SkinVisualLayout {};

struct SkinLayoutNode
{
    SkinLayoutNodeType nodeType = SkinLayoutNodeType::visual;
    SkinLayoutCommon common;
    std::variant<SkinFlexLayout, SkinGridLayout, SkinStackLayout,
                 SkinScrollLayout, SkinComponentLayout, SkinVisualLayout> payload;

    [[nodiscard]] SkinLayoutNodeType type() const;
    const SkinLayoutNode* visibleComponent (const juce::String& id, const SkinLayoutState&) const;
};

struct SkinLayoutDefinition
{
    struct InclusiveRange
    {
        std::optional<float> minimum, maximum;
        [[nodiscard]] bool contains (float value) const
        {
            return (! minimum || value >= *minimum)
                && (! maximum || value <= *maximum);
        }
    };

    struct Breakpoint
    {
        InclusiveRange widths, heights, scaleFactors;
        std::optional<WorkspaceMode> workspace;
        std::optional<SkinExpression> stateCondition;
        SkinLayoutNode root;
        std::map<juce::String, juce::String> ancillaryStyles;
    };

    struct Selection
    {
        const SkinLayoutNode& root;
        std::map<juce::String, juce::String> ancillary;
    };
    Selection select (juce::Rectangle<float>, float scaleFactor, WorkspaceMode, const SkinLayoutState&) const;

    std::optional<juce::Point<float>> preferredSize;
    std::optional<juce::Point<float>> expandedSize;
    std::vector<ListeningView> listeningViews { ListeningView::deck };
    std::vector<SettingsSection> settingsSections;
    std::vector<SkinLayoutState> validationStates;
    bool usesViewStates = false, supportsSourcesSection = true;
    [[nodiscard]] SkinLayoutState projectState (SkinLayoutState state) const
    {
        // Sources is the first section introduced after the six-state 0.12 contract.
        if (! supportsSourcesSection && state.settingsSection >= SettingsSection::sources)
            state.settingsSection = SettingsSection::audio;
        return state;
    }
    juce::StringArray contentSizedLists;
    SkinLayoutNode base;
    std::vector<Breakpoint> breakpoints;
    WorkspaceMode defaultWorkspace = WorkspaceMode::listening;
    std::map<juce::String, juce::String> ancillaryStyles;
};
