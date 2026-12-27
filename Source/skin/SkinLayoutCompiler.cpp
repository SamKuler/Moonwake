#include "SkinLayoutCompiler.h"
#include "SkinExpression.h"

#include <algorithm>
#include <set>

namespace
{
enum class ParentKind { none, flex, grid, stack, scroll };

struct ParentContext
{
    ParentKind kind = ParentKind::none;
    int gridColumns = 0, gridRows = 0;
};

struct TreeState
{
    std::set<juce::String> components;
    std::set<juce::String> visibleComponents;
    std::set<int> focusOrders;
    bool inlineEffectBrowser = false;
    bool visiblePlotsOnly = false;
};

bool hasProperty (const juce::var& object, const char* name)
{
    return object.isObject() && object.getDynamicObject()->hasProperty (name);
}

float number (const juce::var& object, const char* name, float fallback)
{
    if (! hasProperty (object, name)) return fallback;
    return static_cast<float> (static_cast<double> (object.getProperty (name, {})));
}

SkinLength parseLength (const juce::var& value)
{
    if (value.isVoid() || value.toString() == "auto") return {};
    if (value.isInt() || value.isInt64() || value.isDouble())
        return { SkinLength::Unit::pixels, static_cast<float> (static_cast<double> (value)) };
    const auto text = value.toString();
    if (text.endsWithChar ('%'))
        return { SkinLength::Unit::percent, text.dropLastCharacters (1).getFloatValue() };
    if (text.endsWith ("fr"))
        return { SkinLength::Unit::fraction, text.dropLastCharacters (2).getFloatValue() };
    return {};
}

SkinInsets parseInsets (const juce::var& value)
{
    SkinInsets result;
    if (value.isInt() || value.isInt64() || value.isDouble())
    {
        result.top = result.right = result.bottom = result.left = parseLength (value);
        return result;
    }
    if (! value.isObject()) return result;
    result.top = parseLength (value.getProperty ("top", 0));
    result.right = parseLength (value.getProperty ("right", 0));
    result.bottom = parseLength (value.getProperty ("bottom", 0));
    result.left = parseLength (value.getProperty ("left", 0));
    return result;
}

SkinAlign parseAlign (const juce::String& value, SkinAlign fallback)
{
    if (value == "auto") return SkinAlign::automatic;
    if (value == "start") return SkinAlign::start;
    if (value == "center") return SkinAlign::centre;
    if (value == "end") return SkinAlign::end;
    if (value == "stretch") return SkinAlign::stretch;
    return fallback;
}

SkinJustify parseJustify (const juce::String& value)
{
    if (value == "center") return SkinJustify::centre;
    if (value == "end") return SkinJustify::end;
    if (value == "spaceBetween") return SkinJustify::spaceBetween;
    if (value == "spaceAround") return SkinJustify::spaceAround;
    return SkinJustify::start;
}

bool isExplicitZero (const SkinLength& value)
{
    return value.unit != SkinLength::Unit::automatic && value.value == 0.0f;
}

class Compiler
{
public:
    Compiler (SkinLayoutEntry entryIn, SkinValidationReport& reportIn, bool hasSourcesSection)
        : entry (entryIn), report (reportIn), supportsSourcesSection (hasSourcesSection)
    {
    }

    std::optional<SkinLayoutDefinition> run (const juce::var& document)
    {
        SkinLayoutDefinition result;
        result.supportsSourcesSection = supportsSourcesSection;
        result.defaultWorkspace = entry == SkinLayoutEntry::studio
            ? WorkspaceMode::studio : WorkspaceMode::listening;
        if (! parseAncillaryStyles (document, result.ancillaryStyles, {})) return std::nullopt;
        if (const auto* views = document.getProperty ("listeningViews", {}).getArray())
        {
            if (entry != SkinLayoutEntry::listening && entry != SkinLayoutEntry::immersive)
            {
                fail ("LAYOUT020", "/listeningViews", "Listening views belong to Listening or immersive layouts.");
                return std::nullopt;
            }
            result.listeningViews.clear();
            for (const auto& value : *views)
                for (size_t i = 0; i < listeningViewNames.size(); ++i)
                    if (value.toString() == listeningViewNames[i].data())
                        result.listeningViews.push_back (static_cast<ListeningView> (i));
            if (std::find (result.listeningViews.begin(), result.listeningViews.end(), ListeningView::deck)
                == result.listeningViews.end())
            {
                fail ("LAYOUT020", "/listeningViews", "Listening layouts must retain the deck view.");
                return std::nullopt;
            }
            statePaths.insert ("view.listeningView");
        }
        if (const auto* sections = document.getProperty ("settingsSections", {}).getArray())
        {
            if (entry != SkinLayoutEntry::settings)
            {
                fail ("LAYOUT020", "/settingsSections", "Settings sections belong to the Settings layout.");
                return std::nullopt;
            }
            for (const auto& value : *sections)
                for (size_t i = 0; i < settingsSectionNames.size(); ++i)
                    if (value.toString() == settingsSectionNames[i].data())
                        result.settingsSections.push_back (static_cast<SettingsSection> (i));
            for (const auto required : { SettingsSection::audio, SettingsSection::plugins, SettingsSection::appearance })
                if (std::find (result.settingsSections.begin(), result.settingsSections.end(), required)
                    == result.settingsSections.end())
                {
                    fail ("LAYOUT020", "/settingsSections", "Settings navigation must retain Audio, Plug-ins and Appearance.");
                    return std::nullopt;
                }
            statePaths.insert ("view.settingsSection");
        }
        if (hasProperty (document, "preferredSize"))
        {
            const auto size = document.getProperty ("preferredSize", {});
            result.preferredSize = juce::Point<float> (number (size, "width", 0), number (size, "height", 0));
        }
        TreeState baseState;
        auto base = parseNode (document.getProperty ("root", {}), 1, {}, baseState);
        if (! base) return std::nullopt;
        result.base = std::move (*base);
        if (result.preferredSize && (result.preferredSize->x < result.base.common.minWidth
                                    || result.preferredSize->y < result.base.common.minHeight))
        {
            fail ("LAYOUT019", "/preferredSize", "Preferred window size must meet the root minimum dimensions.");
            return std::nullopt;
        }
        if (hasProperty (document, "expandedSize"))
        {
            const auto size = document.getProperty ("expandedSize", {});
            result.expandedSize = juce::Point<float> (number (size, "width", 0), number (size, "height", 0));
            if (entry != SkinLayoutEntry::mini || result.expandedSize->x < result.base.common.minWidth
                || result.expandedSize->y < result.base.common.minHeight
                || result.expandedSize->x > result.base.common.maxWidth
                || result.expandedSize->y > result.base.common.maxHeight)
            {
                fail ("LAYOUT019", "/expandedSize", "Expanded Mini size must fit the root minimum and maximum dimensions.");
                return std::nullopt;
            }
            statePaths.insert ("view.miniExpanded");
        }

        if (const auto* breakpoints = document.getProperty ("breakpoints", {}).getArray())
        {
            for (int i = 0; i < breakpoints->size(); ++i)
            {
                const auto& raw = breakpoints->getReference (i);
                SkinLayoutDefinition::Breakpoint breakpoint;
                if (! parseAncillaryStyles (raw, breakpoint.ancillaryStyles,
                                             "/breakpoints/" + juce::String (i))) return std::nullopt;
                const auto when = raw.getProperty ("when", {});
                breakpoint.widths = parseRange (when, "minWidth", "maxWidth");
                breakpoint.heights = parseRange (when, "minHeight", "maxHeight");
                breakpoint.scaleFactors = parseRange (when, "minScaleFactor", "maxScaleFactor");
                if (hasProperty (when, "workspace"))
                    breakpoint.workspace = workspaceModeFromString (
                        when.getProperty ("workspace", {}).toString());
                if (hasProperty (when, "state"))
                {
                    breakpoint.stateCondition = compileCondition (when.getProperty ("state", {}).toString(),
                        "/breakpoints/" + juce::String (i) + "/when/state");
                    if (! breakpoint.stateCondition) return std::nullopt;
                }
                if (! validRange (breakpoint.widths) || ! validRange (breakpoint.heights)
                    || ! validRange (breakpoint.scaleFactors))
                {
                    fail ("LAYOUT010", "/breakpoints/" + juce::String (i) + "/when",
                          "Breakpoint minimum exceeds its maximum.");
                    return std::nullopt;
                }
                TreeState state;
                auto root = parseNode (raw.getProperty ("root", {}), 1, {}, state);
                if (! root) return std::nullopt;
                breakpoint.root = std::move (*root);
                result.breakpoints.push_back (std::move (breakpoint));
            }
        }
        result.contentSizedLists = std::move (contentSizedLists);
        if (! validateStates (result)) return std::nullopt;
        return result;
    }

private:
    std::optional<SkinExpression> compileCondition (const juce::String& source, const juce::String& pointer)
    {
        auto expression = SkinExpression::compile (source, skinLayoutContextTypes(), SkinTokenStore {},
                                                   report, "layout.json", pointer);
        if (! expression) return std::nullopt;
        if (expression->resultType() != SkinExpressionType::boolean)
        {
            fail ("LAYOUT018", pointer, "Layout state conditions must produce a boolean.");
            return std::nullopt;
        }
        if (expression->referencesContext ("view.artworkStyle") && ! supportsSourcesSection)
        {
            fail ("COMPAT005", pointer, "Artwork style conditions require minAppVersion 0.13.0 or later.");
            return std::nullopt;
        }
        for (const auto& [path, type] : skinLayoutContextTypes())
        {
            juce::ignoreUnused (type);
            if (expression->referencesContext (path)) statePaths.insert (path);
        }
        if ((expression->referencesContext ("view.settingsTaskActive") || expression->referencesContext ("view.customAccent")
             || expression->referencesContext ("view.skinError") || expression->referencesContext ("view.releaseNotesAvailable"))
            && (entry != SkinLayoutEntry::settings || ! supportsSourcesSection))
        {
            fail ("LAYOUT020", pointer, "Settings conditions require a 0.13 Settings layout.");
            return std::nullopt;
        }
        conditions.emplace_back (*expression, pointer);
        return expression;
    }

    bool validateRootState (const SkinLayoutNode& root)
    {
        TreeState state;
        std::set<juce::String> animationIds;
        std::vector<const SkinLayoutCommon*> selectedSurfaces;
        const SkinLayoutNode* popover = nullptr;
        const auto visit = [&] (auto&& self, const SkinLayoutNode& node, bool ancestorVisible,
                               float ancestorOpacity, bool ancestorZero, const SkinLayoutNode* panel) -> void
        {
            const auto& common = node.common;
            if (common.blocksPointer) panel = &node;
            const auto visible = ancestorVisible && common.visible && viewState.matches (common.visibleWhen);
            const auto opacity = ancestorOpacity * common.opacity;
            const auto zero = ancestorZero || isExplicitZero (common.width) || isExplicitZero (common.height)
                || common.maxWidth <= 0 || common.maxHeight <= 0;
            if (visible && opacity > 0 && ! zero)
            {
                if (common.animationId.isNotEmpty() && ! animationIds.insert (common.animationId).second)
                    fail ("LAYOUT021", common.id, "Visible surfaces must have distinct animationId values.");
                if (common.selectedBy.isNotEmpty()) selectedSurfaces.push_back (&common);
            }
            if (const auto* component = std::get_if<SkinComponentLayout> (&node.payload))
            {
                state.components.insert (component->componentId);
                state.inlineEffectBrowser |= component->componentId == "effects.chain" && component->presentation == "rack";
                if (visible && opacity > 0 && ! zero)
                {
                    state.visibleComponents.insert (component->componentId);
                    state.visiblePlotsOnly |= component->componentId == "visualizer.view" && component->presentation == "plotsOnly";
                    if (component->presentation == "popover")
                    {
                        if (! viewState.effectsBrowserOpen || ! panel)
                            fail ("LAYOUT014", common.id, "A popover needs a blocking panel visible only while the effect browser is open.");
                        popover = panel;
                    }
                }
            }
            const auto children = [&] (const auto& values)
            { for (const auto& child : values) self (self, child, visible, opacity, zero, panel); };
            if (const auto* flex = std::get_if<SkinFlexLayout> (&node.payload)) children (flex->children);
            else if (const auto* grid = std::get_if<SkinGridLayout> (&node.payload)) children (grid->children);
            else if (const auto* stack = std::get_if<SkinStackLayout> (&node.payload)) children (stack->children);
            else if (const auto* scroll = std::get_if<SkinScrollLayout> (&node.payload))
                if (scroll->child) self (self, *scroll->child, visible, opacity, zero, panel);
        };
        visit (visit, root, true, 1.0f, false, nullptr);
        if (popover)
            for (const auto* id : { "effects.filter", "effects.browser.close", "effects.add" })
                if (! state.visibleComponents.contains (id) || ! popover->visibleComponent (id, viewState))
                    fail ("LAYOUT011", popover->common.id, juce::String (id) + " must be visible inside the effect popover.");
        for (const auto* surface : selectedSurfaces)
            if (! state.components.contains (surface->selectedBy))
                fail ("LAYOUT021", surface->id, "selectedBy must reference a button in the same layout root.");
        if (report.hasErrors()) return false;
        return validateRequired (state);
    }

    void collectTaskControls (const SkinLayoutNode& node, bool conditional = false)
    {
        conditional |= node.common.visibleWhen && node.common.visibleWhen->referencesContext ("view.settingsTaskActive");
        if (const auto* component = std::get_if<SkinComponentLayout> (&node.payload); component && conditional)
            for (const auto section : declaredSections)
                if (const auto task = SkinSettingsTaskControls::forSection (section); task
                    && (component->componentId == task->start || component->componentId == task->cancel
                        || (task->apply && component->componentId == task->apply)
                        || (task->progress && component->componentId == task->progress))) stagedSections.insert (section);
        const auto collect = [&] (const auto& children) { for (const auto& child : children) collectTaskControls (child, conditional); };
        if (const auto* flex = std::get_if<SkinFlexLayout> (&node.payload)) collect (flex->children);
        else if (const auto* grid = std::get_if<SkinGridLayout> (&node.payload)) collect (grid->children);
        else if (const auto* stack = std::get_if<SkinStackLayout> (&node.payload)) collect (stack->children);
        else if (const auto* scroll = std::get_if<SkinScrollLayout> (&node.payload); scroll && scroll->child)
            collectTaskControls (*scroll->child, conditional);
    }

    bool validateStates (SkinLayoutDefinition& definition)
    {
        declaredViews = definition.listeningViews;
        declaredSections = definition.settingsSections;
        const auto explicitPaths = statePaths;
        if (entry == SkinLayoutEntry::immersive) statePaths.insert ("window.fullscreen");
        if (entry == SkinLayoutEntry::collection || entry == SkinLayoutEntry::online) statePaths.insert ("view.navigationCanGoBack");
        auto samples = skinLayoutStateSamples (statePaths);
        std::erase_if (samples, [&] (const auto& state)
        {
            return definition.projectState (state).settingsSection != state.settingsSection;
        });
        definition.validationStates = samples;
        std::erase_if (definition.validationStates, [&] (const auto& state)
        {
            return (entry == SkinLayoutEntry::immersive && ! state.fullscreen)
                || (! declaredSections.empty()
                    && std::find (declaredSections.begin(), declaredSections.end(), state.settingsSection) == declaredSections.end())
                || (std::find (declaredViews.begin(), declaredViews.end(), state.listeningView) == declaredViews.end()
                    && (entry == SkinLayoutEntry::listening || entry == SkinLayoutEntry::immersive));
        });
        definition.usesViewStates = std::any_of (definition.breakpoints.begin(), definition.breakpoints.end(),
            [] (const auto& breakpoint) { return breakpoint.stateCondition.has_value(); })
            || std::any_of (explicitPaths.begin(), explicitPaths.end(), [] (const auto& path)
                { return path != "view.queueOpen" && path != "view.lyricsOpen"; });
        for (const auto& state : samples)
            for (const auto& [expression, pointer] : conditions)
                if (const auto value = expression.evaluate ({ [&state] (auto path) { return state.lookup (path); } });
                    ! value || ! std::holds_alternative<bool> (*value))
                {
                    fail ("LAYOUT018", pointer, "Condition cannot be evaluated in every supported view state.");
                    return false;
                }
        const auto coveredByEarlier = [&] (size_t index, const SkinLayoutState& state, WorkspaceMode workspace)
        {
            const auto& branch = definition.breakpoints[index];
            for (size_t earlierIndex = 0; earlierIndex < index; ++earlierIndex)
            {
                const auto& earlier = definition.breakpoints[earlierIndex];
                if ((! earlier.workspace || *earlier.workspace == workspace) && state.matches (earlier.stateCondition)
                    && containsRange (earlier.widths, branch.widths) && containsRange (earlier.heights, branch.heights)
                    && containsRange (earlier.scaleFactors, branch.scaleFactors)) return true;
            }
            return false;
        };
        const bool usesTaskPhase = statePaths.contains ("view.settingsTaskActive") && ! declaredSections.empty();
        if (usesTaskPhase)
        {
            collectTaskControls (definition.base);
            for (const auto& branch : definition.breakpoints) collectTaskControls (branch.root);
        }
        for (size_t index = 0; index < definition.breakpoints.size(); ++index)
        {
            const auto& branch = definition.breakpoints[index];
            bool reachable = false;
            const bool switchesTask = usesTaskPhase && branch.stateCondition
                && branch.stateCondition->referencesContext ("view.settingsTaskActive");
            for (const auto& state : definition.validationStates)
                for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
                {
                    if ((branch.workspace && *branch.workspace != workspace) || ! state.matches (branch.stateCondition)
                        || coveredByEarlier (index, state, workspace)) continue;
                    reachable = true;
                    if (switchesTask && SkinSettingsTaskControls::forSection (state.settingsSection))
                    {
                        auto opposite = state;
                        opposite.settingsTaskActive = ! state.settingsTaskActive;
                        if (! opposite.matches (branch.stateCondition)) stagedSections.insert (state.settingsSection);
                    }
                }
            if (! reachable)
            {
                fail ("LAYOUT010", "/breakpoints/" + juce::String (static_cast<int> (index)) + "/when",
                      "Breakpoint is unreachable in its supported workspace and view states.");
                return false;
            }
        }
        for (const auto& state : definition.validationStates)
            for (const auto workspace : { WorkspaceMode::studio, WorkspaceMode::listening })
            {
                viewState = state;
                currentWorkspace = workspace;
                bool baseReachable = true;
                for (size_t index = 0; index < definition.breakpoints.size(); ++index)
                {
                    const auto& branch = definition.breakpoints[index];
                    if ((branch.workspace && *branch.workspace != workspace) || ! state.matches (branch.stateCondition)
                        || coveredByEarlier (index, state, workspace)) continue;
                    if (! validateRootState (branch.root)) return false;
                    if (! branch.widths.minimum && ! branch.widths.maximum
                        && ! branch.heights.minimum && ! branch.heights.maximum
                        && ! branch.scaleFactors.minimum && ! branch.scaleFactors.maximum)
                        baseReachable = false;
                }
                if (baseReachable && ! validateRootState (definition.base)) return false;
            }
        return true;
    }

    bool parseAncillaryStyles (const juce::var& document,
                               std::map<juce::String, juce::String>& styles,
                               const juce::String& pointer)
    {
        const auto raw = document.getProperty ("ancillaryStyles", {});
        if (const auto* object = raw.getDynamicObject())
            for (const auto& property : object->getProperties())
            {
                const auto target = property.name.toString();
                const auto style = property.value.toString();
                if (! style.startsWith (target + "."))
                {
                    fail ("LAYOUT013", pointer + "/ancillaryStyles/" + target,
                          "Ancillary style must name a renderer of its declared target.");
                    return false;
                }
                styles.emplace (target, style);
            }
        return true;
    }

    std::optional<SkinLayoutNode> parseNode (
        const juce::var& value, int depth, ParentContext parent, TreeState& state)
    {
        if (depth > 32)
        {
            fail ("LAYOUT003", {}, "Layout tree exceeds depth 32.");
            return std::nullopt;
        }
        if (++nodeCount > 5000)
        {
            fail ("LAYOUT004", {}, "Layout file declares more than 5000 nodes.");
            return std::nullopt;
        }

        SkinLayoutNode node;
        if (! parseCommon (value, node.common)) return std::nullopt;
        if (! nodeIds.insert (node.common.id).second)
        {
            fail ("LAYOUT002", node.common.id, "Layout node id is duplicated.");
            return std::nullopt;
        }
        if (parent.kind != ParentKind::stack && hasProperty (value, "anchors"))
        {
            fail ("LAYOUT008", node.common.id, "Anchors are valid only on direct stack children.");
            return std::nullopt;
        }
        const auto hasGridPlacement = hasProperty (value, "column") || hasProperty (value, "row")
                                   || hasProperty (value, "columnSpan") || hasProperty (value, "rowSpan");
        if (parent.kind != ParentKind::grid && hasGridPlacement)
        {
            fail ("LAYOUT007", node.common.id,
                  "Grid placement fields are valid only on direct grid children.");
            return std::nullopt;
        }
        if (parent.kind == ParentKind::grid && ! validateGridPlacement (node.common, parent))
            return std::nullopt;
        if (parent.kind == ParentKind::stack && ! validateStackAnchors (node.common))
            return std::nullopt;

        const auto type = value.getProperty ("type", {}).toString();
        if (type == "row" || type == "column")
        {
            node.nodeType = type == "row" ? SkinLayoutNodeType::row
                                           : SkinLayoutNodeType::column;
            SkinFlexLayout layout;
            layout.gap = number (value, "gap", 0.0f);
            layout.align = parseAlign (value.getProperty ("align", "stretch").toString(),
                                       SkinAlign::stretch);
            layout.justify = parseJustify (value.getProperty ("justify", "start").toString());
            if (! parseChildren (value.getProperty ("children", {}), depth, { ParentKind::flex },
                                 state, layout.children))
                return std::nullopt;
            node.payload = std::move (layout);
        }
        else if (type == "grid")
        {
            node.nodeType = SkinLayoutNodeType::grid;
            SkinGridLayout layout;
            for (const auto& track : *value.getProperty ("columns", {}).getArray())
                layout.columns.push_back (parseLength (track));
            for (const auto& track : *value.getProperty ("rows", {}).getArray())
                layout.rows.push_back (parseLength (track));
            layout.columnGap = number (value, "columnGap", 0.0f);
            layout.rowGap = number (value, "rowGap", 0.0f);
            ParentContext childContext { ParentKind::grid,
                                         static_cast<int> (layout.columns.size()),
                                         static_cast<int> (layout.rows.size()) };
            if (! parseChildren (value.getProperty ("children", {}), depth, childContext,
                                 state, layout.children))
                return std::nullopt;
            node.payload = std::move (layout);
        }
        else if (type == "stack")
        {
            node.nodeType = SkinLayoutNodeType::stack;
            SkinStackLayout layout;
            if (! parseChildren (value.getProperty ("children", {}), depth, { ParentKind::stack },
                                 state, layout.children))
                return std::nullopt;
            node.payload = std::move (layout);
        }
        else if (type == "scroll")
        {
            node.nodeType = SkinLayoutNodeType::scroll;
            SkinScrollLayout layout;
            layout.direction = value.getProperty ("direction", {}).toString() == "horizontal"
                ? SkinScrollLayout::Direction::horizontal : SkinScrollLayout::Direction::vertical;
            auto child = parseNode (value.getProperty ("child", {}), depth + 1,
                                    { ParentKind::scroll }, state);
            if (! child) return std::nullopt;
            layout.child = std::make_unique<SkinLayoutNode> (std::move (*child));
            node.payload = std::move (layout);
        }
        else if (type == "component")
        {
            node.nodeType = SkinLayoutNodeType::component;
            SkinComponentLayout layout;
            layout.componentId = value.getProperty ("component", {}).toString();
            if (layout.componentId.startsWith ("effects.browser.")
                || (layout.componentId == "effects.chain" && value.getProperty ("presentation", {}).toString() == "rack"))
                statePaths.insert ("view.effectsBrowserOpen");
            layout.presentation = value.getProperty ("presentation", {}).toString();
            if (layout.presentation == "fitRows") contentSizedLists.addIfNotAlreadyThere (layout.componentId);
            layout.focusOrder = static_cast<int> (value.getProperty ("focusOrder", 0));
            if (! validateComponent (node.common, layout, state))
                return std::nullopt;
            node.payload = std::move (layout);
        }
        else
        {
            node.nodeType = SkinLayoutNodeType::visual;
            if (! node.common.style.startsWith ("surface."))
            {
                fail ("LAYOUT013", node.common.id,
                      "Visual nodes must use a surface renderer target.");
                return std::nullopt;
            }
            node.payload = SkinVisualLayout {};
        }

        if (type != "component" && type != "visual" && node.common.style.isNotEmpty()
            && ! node.common.style.startsWith ("surface."))
        {
            fail ("LAYOUT013", node.common.id,
                  "Container styles must use a surface renderer target.");
            return std::nullopt;
        }
        if (node.common.selectedBy.isNotEmpty() || node.common.animationId.isNotEmpty())
        {
            if (type == "component" || ! node.common.style.startsWith ("surface."))
            {
                fail ("LAYOUT021", node.common.id, "Surface state and animation bindings require a surface style.");
                return std::nullopt;
            }
            if (node.common.selectedBy.isNotEmpty())
            {
                const auto* source = PlayerComponentCatalog::find (node.common.selectedBy);
                if (source == nullptr || (source->kind != SkinComponentKind::textButton
                                         && source->kind != SkinComponentKind::toggleButton))
                {
                    fail ("LAYOUT021", node.common.id, "selectedBy must name a public button component.");
                    return std::nullopt;
                }
            }
        }
        return node;
    }

    bool parseCommon (const juce::var& value, SkinLayoutCommon& common)
    {
        common.id = value.getProperty ("id", {}).toString();
        common.style = value.getProperty ("style", {}).toString();
        common.selectedBy = value.getProperty ("selectedBy", {}).toString();
        common.animationId = value.getProperty ("animationId", {}).toString();
        common.width = parseLength (value.getProperty ("width", {}));
        common.height = parseLength (value.getProperty ("height", {}));
        common.minWidth = number (value, "minWidth", 0.0f);
        common.minHeight = number (value, "minHeight", 0.0f);
        common.maxWidth = number (value, "maxWidth", std::numeric_limits<float>::infinity());
        common.maxHeight = number (value, "maxHeight", std::numeric_limits<float>::infinity());
        common.grow = number (value, "grow", 0.0f);
        common.shrink = number (value, "shrink", 1.0f);
        common.margin = parseInsets (value.getProperty ("margin", {}));
        common.padding = parseInsets (value.getProperty ("padding", {}));
        common.alignSelf = parseAlign (value.getProperty ("alignSelf", "auto").toString(),
                                       SkinAlign::automatic);
        common.aspectRatio = number (value, "aspectRatio", 0.0f);
        common.opacity = number (value, "opacity", 1.0f);
        common.clip = static_cast<bool> (value.getProperty ("clip", false));
        common.blocksPointer = value.getProperty ("pointerEvents", "none").toString() == "block";
        common.zIndex = static_cast<int> (value.getProperty ("zIndex", 0));
        common.visible = static_cast<bool> (value.getProperty ("visible", true));
        if (hasProperty (value, "visibleWhen"))
        {
            const auto expression = compileCondition (value.getProperty ("visibleWhen", {}).toString(),
                                                       common.id + "/visibleWhen");
            if (! expression) return false;
            common.visibleWhen = *expression;
        }
        common.gridColumn = static_cast<int> (value.getProperty ("column", 0));
        common.gridRow = static_cast<int> (value.getProperty ("row", 0));
        common.columnSpan = static_cast<int> (value.getProperty ("columnSpan", 1));
        common.rowSpan = static_cast<int> (value.getProperty ("rowSpan", 1));
        if (common.minWidth > common.maxWidth || common.minHeight > common.maxHeight)
        {
            fail ("LAYOUT005", common.id, "Layout min constraint exceeds max constraint.");
            return false;
        }
        const auto anchors = value.getProperty ("anchors", {});
        if (anchors.isObject())
        {
            if (hasProperty (anchors, "top")) common.anchors.top = parseLength (anchors["top"]);
            if (hasProperty (anchors, "right")) common.anchors.right = parseLength (anchors["right"]);
            if (hasProperty (anchors, "bottom")) common.anchors.bottom = parseLength (anchors["bottom"]);
            if (hasProperty (anchors, "left")) common.anchors.left = parseLength (anchors["left"]);
            if (hasProperty (anchors, "centerX")) common.anchors.centreX = number (anchors, "centerX", 0);
            if (hasProperty (anchors, "centerY")) common.anchors.centreY = number (anchors, "centerY", 0);
        }
        return true;
    }

    bool parseChildren (const juce::var& raw, int parentDepth, ParentContext parent,
                        TreeState& state, std::vector<SkinLayoutNode>& result)
    {
        const auto* children = raw.getArray();
        jassert (children != nullptr);
        if (children == nullptr) return false;
        for (const auto& child : *children)
        {
            auto parsed = parseNode (child, parentDepth + 1, parent, state);
            if (! parsed) return false;
            result.push_back (std::move (*parsed));
        }
        return true;
    }

    bool validateGridPlacement (const SkinLayoutCommon& common, ParentContext parent)
    {
        if ((common.gridColumn == 0 && common.columnSpan != 1)
            || (common.gridRow == 0 && common.rowSpan != 1)
            || (common.gridColumn > 0
                && common.gridColumn + common.columnSpan - 1 > parent.gridColumns)
            || (common.gridRow > 0 && common.gridRow + common.rowSpan - 1 > parent.gridRows))
        {
            fail ("LAYOUT007", common.id, "Grid placement or span exceeds declared tracks.");
            return false;
        }
        return true;
    }

    bool validateStackAnchors (const SkinLayoutCommon& common)
    {
        const auto horizontalEdges = static_cast<int> (common.anchors.left.has_value())
                                   + static_cast<int> (common.anchors.right.has_value());
        const auto verticalEdges = static_cast<int> (common.anchors.top.has_value())
                                 + static_cast<int> (common.anchors.bottom.has_value());
        if ((horizontalEdges == 2 && common.width.unit == SkinLength::Unit::pixels)
            || (verticalEdges == 2 && common.height.unit == SkinLength::Unit::pixels)
            || (common.anchors.centreX && horizontalEdges > 0)
            || (common.anchors.centreY && verticalEdges > 0))
        {
            fail ("LAYOUT008", common.id, "Stack anchors over-constrain an axis.");
            return false;
        }
        return true;
    }

    bool validateComponent (const SkinLayoutCommon& common, const SkinComponentLayout& component,
                            TreeState& state)
    {
        const auto* descriptor = PlayerComponentCatalog::find (component.componentId);
        if (descriptor == nullptr)
        {
            fail ("COMPONENT001", common.id, "Layout references an unknown Component ID.");
            return false;
        }
        const bool homePanel = descriptor->id == "library.home.panel";
        if ((descriptor->kind == SkinComponentKind::onlineCatalog
             && entry != (homePanel ? SkinLayoutEntry::library : SkinLayoutEntry::online))
            || (descriptor->kind == SkinComponentKind::musicSources && entry != SkinLayoutEntry::settings)
            || (descriptor->id == "settings.section.sources" && entry != SkinLayoutEntry::settings))
        {
            fail ("LAYOUT020", common.id, "Source controls must belong to their declared page.");
            return false;
        }
        if (! state.components.insert (component.componentId).second)
        {
            fail ("COMPONENT003", common.id, "Component ID appears more than once in one root.");
            return false;
        }
        auto expectedTarget = descriptor->defaultRendererTarget;
        if (component.presentation.isNotEmpty())
        {
            const auto target = descriptor->rendererTargetByPresentation.find (component.presentation);
            if (! descriptor->presentations.contains (component.presentation)
                || target == descriptor->rendererTargetByPresentation.end())
            {
                fail ("LAYOUT014", common.id, "Component presentation is not supported.");
                return false;
            }
            expectedTarget = target->second;
        }
        if (common.style.isNotEmpty()
            && common.style.upToFirstOccurrenceOf (".", false, false) != expectedTarget)
        {
            fail ("LAYOUT013", common.id, "Style renderer target does not match the component.");
            return false;
        }
        if (descriptor->interactive)
        {
            if (component.focusOrder <= 0 || ! state.focusOrders.insert (component.focusOrder).second)
            {
                fail ("LAYOUT012", common.id,
                      "Interactive components require a unique positive focusOrder.");
                return false;
            }
        }
        return true;
    }

    bool validateRequired (const TreeState& state)
    {
        const auto focus = viewState.listeningView != ListeningView::deck
            && std::find (declaredViews.begin(), declaredViews.end(), viewState.listeningView) != declaredViews.end()
            && (entry == SkinLayoutEntry::listening
                || (entry == SkinLayoutEntry::immersive && currentWorkspace == WorkspaceMode::listening));
        const auto chromeHidden = focus && viewState.fullscreen && ! viewState.controlsVisible;
        // The tape mechanism operates the bound transport. Its actions menu also
        // exposes the queue and playback modes when the separate dock is hidden.
        const bool tapeControls = focus && viewState.listeningView == ListeningView::artwork
            && viewState.artworkStyle == ArtworkStyle::tapeMachine
            && (! viewState.liveInput || viewState.systemMediaAvailable)
            && state.visibleComponents.contains ("artwork.cover")
            && state.visibleComponents.contains ("artwork.actions");
        const auto require = [&] (const juce::String& id, bool chrome = false, bool onMachine = false)
        {
            juce::StringArray alternatives { id };
            if (const auto* descriptor = PlayerComponentCatalog::find (id))
                alternatives.addArray (descriptor->requiredAlternatives);
            const auto containsAny = [&alternatives] (const auto& components)
            {
                return std::any_of (alternatives.begin(), alternatives.end(),
                                    [&components] (const auto& candidate) { return components.contains (candidate); });
            };
            if (! containsAny (state.components))
            {
                fail ("COMPONENT004", id, "View layout is missing a required component.");
                return false;
            }
            if (! containsAny (state.visibleComponents) && ! (chrome && chromeHidden) && ! onMachine)
            {
                fail ("LAYOUT011", id, "Required view component is not reachable.");
                return false;
            }
            return true;
        };
        if (state.visiblePlotsOnly && ! require ("visualizer.toolbar", true)) return false;
        const auto queueReachable = state.visibleComponents.contains ("queue.toggle") || tapeControls;
        if (! viewState.liveInput && ! chromeHidden && state.components.contains ("queue.toggle") && ! queueReachable)
        {
            fail ("LAYOUT011", "queue.toggle", "The queue toggle must remain reachable in both view states.");
            return false;
        }
        if (! viewState.liveInput && viewState.queueOpen && (state.components.contains ("queue.toggle")
                          || state.components.contains ("library.browseQueue") || state.components.contains ("queue.open"))
            && ! state.visibleComponents.contains ("queue.table"))
        {
            fail ("LAYOUT011", "queue.table", "A queue opener requires a visible queue table when view.queueOpen is true.");
            return false;
        }
        if (! viewState.liveInput && ! viewState.queueOpen && (state.components.contains ("library.browseQueue") || state.components.contains ("queue.open"))
            && ! state.visibleComponents.contains ("queue.table")
            && ! queueReachable)
        {
            fail ("LAYOUT011", "queue.toggle", "A collapsible queue opener requires a visible queue toggle.");
            return false;
        }
        if (! chromeHidden && state.components.contains ("lyrics.toggle")
            && (! state.visibleComponents.contains ("lyrics.toggle")
                || (viewState.lyricsOpen && ! state.visibleComponents.contains ("lyrics.view"))))
        {
            fail ("LAYOUT011", "lyrics.view", "The lyrics toggle must stay reachable and reveal lyrics.view when view.lyricsOpen is true.");
            return false;
        }
        const auto hasEffectBrowser = state.inlineEffectBrowser || state.components.contains ("effects.browser.open");
        if (hasEffectBrowser)
        {
            const auto opener = state.inlineEffectBrowser ? "effects.chain" : "effects.browser.open";
            if (! require (viewState.effectsBrowserOpen ? "effects.browser.close" : opener)) return false;
            if (viewState.effectsBrowserOpen)
                for (const auto* id : { "effects.filter", "effects.catalog", "effects.add" })
                    if (! require (id)) return false;
        }
        if (! focus && (entry == SkinLayoutEntry::listening
            || (entry == SkinLayoutEntry::immersive && currentWorkspace == WorkspaceMode::listening))
            && declaredViews.size() > 1)
            for (const auto view : declaredViews)
                if (view != viewState.listeningView
                    && ! require ("player.view." + juce::String (listeningViewName (view).data()))) return false;
        if (focus)
        {
            if (! require ("player.view.deck", true)) return false;
            for (const auto* id : { "transport.previous", "transport.playPause", "transport.next" })
                if (! (viewState.liveInput && (juce::String (id) == "transport.previous" || juce::String (id) == "transport.next"))
                    && ! require (id, true, tapeControls)) return false;
            if (! require ("app.status")
                || ! require (viewState.listeningView == ListeningView::lyrics ? "lyrics.view"
                              : viewState.listeningView == ListeningView::visualizer ? "visualizer.view" : "artwork.cover")) return false;
            return entry != SkinLayoutEntry::immersive || require ("player.restore", true);
        }
        if (state.visibleComponents.contains ("settings.sources.panel")
            && (viewState.settingsSection != SettingsSection::sources
                || std::find (declaredSections.begin(), declaredSections.end(), SettingsSection::sources) == declaredSections.end()))
        {
            fail ("LAYOUT020", "settings.sources.panel", "The music sources form belongs to the Sources section.");
            return false;
        }
        if (! declaredSections.empty())
        {
            for (const auto section : declaredSections)
            {
                const auto group = settingsSectionGroup (section);
                const bool hasGroup = group != section
                    && std::find (declaredSections.begin(), declaredSections.end(), group) != declaredSections.end();
                if ((! hasGroup || group == settingsSectionGroup (viewState.settingsSection))
                    && ! require ("settings.section." + juce::String (settingsSectionName (section).data()))) return false;
            }
            if (! state.visibleComponents.contains ("settings.close") && ! state.visibleComponents.contains ("settings.open"))
            {
                fail ("LAYOUT011", "settings.close", "Sectioned Settings must provide a visible close or Settings toggle.");
                return false;
            }
        }
        const auto task = stagedSections.contains (viewState.settingsSection)
            ? SkinSettingsTaskControls::forSection (viewState.settingsSection) : std::nullopt;
        if (task && (! require (viewState.settingsTaskActive ? task->cancel : task->start)
            || (viewState.settingsTaskActive && task->apply && ! require (task->apply)))) return false;
        for (const auto& descriptor : PlayerComponentCatalog::descriptors())
            if (! declaredSections.empty() && descriptor.requiredSettingsSection
                    ? *descriptor.requiredSettingsSection == viewState.settingsSection
                    : descriptor.requiredIn.contains (entry))
            {
                if (hasEffectBrowser && ! viewState.effectsBrowserOpen
                    && (descriptor.id == "effects.filter" || descriptor.id == "effects.catalog" || descriptor.id == "effects.add")) continue;
                if (viewState.liveInput && (descriptor.id == "transport.previous"
                    || descriptor.id == "transport.next" || descriptor.id == "transport.seek"
                    || descriptor.id == "transport.time" || descriptor.id == "queue.table")) continue;
                if (descriptor.id == "library.back" && ! viewState.navigationCanGoBack) continue;
                if (descriptor.id == "settings.about.notes" && statePaths.contains ("view.releaseNotesAvailable")
                    && ! viewState.releaseNotesAvailable) continue;
                const auto processingFormat = descriptor.id == "settings.audio.sampleRate"
                    || descriptor.id == "settings.audio.bufferSize" || descriptor.id == "settings.audio.channelLayout";
                if (viewState.systemPlaybackActive && processingFormat) continue;
                if (task && (viewState.settingsTaskActive ? descriptor.id == task->start
                    : descriptor.id == task->cancel || (task->apply && descriptor.id == task->apply)
                        || (task->progress && descriptor.id == task->progress))) continue;
                if (descriptor.id == "library.online.panel" && viewState.librarySearch && statePaths.contains ("view.librarySearch"))
                {
                    if (! require ("library.globalSearch.panel", true)) return false;
                    continue;
                }
                if (descriptor.id == "library.grid" && viewState.libraryHome && statePaths.contains ("view.libraryHome"))
                {
                    if (! require ("library.home.panel", true)) return false;
                    continue;
                }
                auto alternatives = descriptor.requiredAlternatives;
                alternatives.add (descriptor.id);
                const auto containsAny = [&alternatives] (const auto& components)
                {
                    return std::any_of (alternatives.begin(), alternatives.end(),
                                        [&components] (const auto& id) { return components.contains (id); });
                };
                if (! containsAny (state.components))
                {
                    fail ("COMPONENT004", descriptor.id,
                          "Final layout root is missing a required component or its supported alternative.");
                    return false;
                }
                if (! containsAny (state.visibleComponents))
                {
                    if (descriptor.id == "queue.table" && ! viewState.queueOpen
                        && state.visibleComponents.contains ("queue.toggle")) continue;
                    fail ("LAYOUT011", descriptor.id,
                          "Required component is statically hidden, transparent or zero-sized.");
                    return false;
                }
            }
        return true;
    }

    static SkinLayoutDefinition::InclusiveRange parseRange (
        const juce::var& value, const char* minimum, const char* maximum)
    {
        SkinLayoutDefinition::InclusiveRange result;
        if (hasProperty (value, minimum)) result.minimum = number (value, minimum, 0);
        if (hasProperty (value, maximum)) result.maximum = number (value, maximum, 0);
        return result;
    }

    static bool validRange (const SkinLayoutDefinition::InclusiveRange& range)
    {
        return ! range.minimum || ! range.maximum || *range.minimum <= *range.maximum;
    }

    static bool containsRange (const SkinLayoutDefinition::InclusiveRange& outer,
                               const SkinLayoutDefinition::InclusiveRange& inner)
    {
        const auto minimumContained = ! outer.minimum
            || (inner.minimum && *outer.minimum <= *inner.minimum);
        const auto maximumContained = ! outer.maximum
            || (inner.maximum && *outer.maximum >= *inner.maximum);
        return minimumContained && maximumContained;
    }

    void fail (juce::String code, juce::String pointer, juce::String message)
    {
        report.addError (std::move (code), "layout.json", std::move (pointer),
                         std::move (message));
    }

    SkinLayoutEntry entry;
    SkinValidationReport& report;
    bool supportsSourcesSection;
    std::set<juce::String> nodeIds;
    int nodeCount = 0;
    SkinLayoutState viewState;
    WorkspaceMode currentWorkspace = WorkspaceMode::listening;
    std::set<juce::String> statePaths;
    juce::StringArray contentSizedLists;
    std::vector<std::pair<SkinExpression, juce::String>> conditions;
    std::vector<ListeningView> declaredViews;
    std::vector<SettingsSection> declaredSections;
    std::set<SettingsSection> stagedSections;
};
} // namespace

std::optional<SkinLayoutDefinition> SkinLayoutCompiler::compile (
    const SkinValidatedDocument& document, SkinLayoutEntry entry,
    SkinValidationReport& report, bool supportsSourcesSection)
{
    if (document.kind() != SkinSchemaDocument::layout)
    {
        report.addError ("LAYOUT001", "layout.json", {},
                         "SkinLayoutCompiler requires a validated layout document.");
        return std::nullopt;
    }
    return Compiler (entry, report, supportsSourcesSection).run (document.value());
}
