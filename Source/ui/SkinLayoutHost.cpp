#include "SkinScrollViewport.h"
#include "SkinLayoutHost.h"

#include "JuceSkinAdapter.h"
#include "NotificationLabel.h"
#include "PluginEditorHost.h"
#include "SkinTableListBox.h"
#include "UiValueAnimation.h"
#include "UiMotionImage.h"
#include "skin/SkinRenderer.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace
{
constexpr auto effectPopoverKey = "effectPopover";

class LayoutLayer final : public juce::Component
{
public:
    LayoutLayer()
    {
        setInterceptsMouseClicks (false, true);
    }

    void alphaChanged() override
    {
        // Alpha changes composite the existing JUCE cache; child repaint requests still invalidate it.
        if (getCachedComponentImage() != nullptr && getParentComponent() != nullptr)
            getParentComponent()->repaint (getBoundsInParent());
        else juce::Component::alphaChanged();
    }

    void focusOfChildComponentChanged (FocusChangeType) override
    {
        repaint();
    }
};

class LayoutFocusTraverser final : public juce::KeyboardFocusTraverser
{
public:
    explicit LayoutFocusTraverser (juce::Component* layoutRoot) : root (layoutRoot) {}

    std::vector<juce::Component*> getAllComponents (juce::Component* parent) override
    {
        auto components = juce::KeyboardFocusTraverser::getAllComponents (parent);
        const auto order = [parent] (const juce::Component* component)
        {
            int result = std::numeric_limits<int>::max();
            for (auto* current = component; current != nullptr && current != parent;
                 current = current->getParentComponent())
                if (current->getProperties().contains (SkinComponentBindings::componentIdProperty))
                {
                    const auto declared = current->getExplicitFocusOrder();
                    result = declared > 0 ? declared : std::numeric_limits<int>::max();
                }
            return result;
        };
        // Keep JUCE's order inside each public composite control.
        std::stable_sort (components.begin(), components.end(), [&] (auto* first, auto* second)
        {
            return order (first) < order (second);
        });
        return components;
    }

    juce::Component* getDefaultComponent (juce::Component* parent) override
    {
        const auto components = getAllComponents (parent);
        return components.empty() ? nullptr : components.front();
    }

    juce::Component* getNextComponent (juce::Component* current) override
    {
        // A removed launcher can leave focus on the page root. Nested focus
        // containers still occupy their own place in the page's tab order.
        if (current == root.getComponent()) return getDefaultComponent (current);
        const auto components = getAllComponents (current->findKeyboardFocusContainer());
        const auto found = std::find (components.begin(), components.end(), current);
        return found != components.end() && std::next (found) != components.end()
                   ? *std::next (found) : nullptr;
    }

    juce::Component* getPreviousComponent (juce::Component* current) override
    {
        const auto entering = current == root.getComponent();
        const auto components = getAllComponents (entering ? current : current->findKeyboardFocusContainer());
        if (entering) return components.empty() ? nullptr : components.back();
        const auto found = std::find (components.begin(), components.end(), current);
        return found != components.end() && found != components.begin()
                   ? *std::prev (found) : nullptr;
    }

private:
    juce::Component::SafePointer<juce::Component> root;
};

class PaintLayer final : public juce::Component,
                         private juce::Timer,
                         private juce::Value::Listener
{
public:
    PaintLayer (std::shared_ptr<SkinSession> sessionToUse,
                const SkinRenderStyleEntry& styleToUse,
                float scaleFactorToUse,
                juce::String animationKeyToUse,
                juce::Button* selectedSource)
        : session (std::move (sessionToUse)),
          style (&styleToUse),
          scaleFactor (scaleFactorToUse),
          animationKey (std::move (animationKeyToUse)),
          renderer (styleToUse.assets)
    {
        setInterceptsMouseClicks (false, false);
        if (selectedSource != nullptr)
        {
            selectedState.referTo (selectedSource->getToggleStateValue());
            selectedState.addListener (this);
        }
    }

    ~PaintLayer() override { selectedState.removeListener (this); }

    void paint (juce::Graphics& graphics) override
    {
        if (session == nullptr || style == nullptr) return;
        SkinRenderContext context;
        session->applyAppearance (context);
        context.bounds = getLocalBounds().toFloat();
        context.contentBounds = context.bounds;
        context.scaleFactor = scaleFactor;
        context.state.selected = static_cast<bool> (selectedState.getValue());
        if (style->renderer.transitions.contains (SkinAnimationTrigger::workspaceEnter))
            context.workspaceEntry = SkinLayoutHost::workspaceEntryFor (*this);
        renderer.setAssetCache (style->assets);
        renderer.draw (graphics, style->renderer, context, false, *session,
                       &session->animations(), animationKey);
        if (session->animations().isTimerNeededFor (animationKey))
        {
            if (! isTimerRunning()) startTimerHz (60);
        }
        else
        {
            stopTimer();
        }
    }

    [[nodiscard]] bool isAnimationDriveActive() const noexcept
    {
        return isTimerRunning();
    }

private:
    void valueChanged (juce::Value&) override { repaint(); }

    void timerCallback() override
    {
        if (session != nullptr
            && session->animations().isTimerNeededFor (animationKey))
            repaint();
        else
        {
            stopTimer();
            repaint();
        }
    }

    std::shared_ptr<SkinSession> session;
    const SkinRenderStyleEntry* style = nullptr;
    float scaleFactor = 1.0f;
    juce::String animationKey;
    SkinRenderer renderer;
    juce::Value selectedState;
};

juce::Rectangle<int> relativeBounds (juce::Rectangle<float> absolute,
                                     juce::Point<float> parentOrigin)
{
    return absolute.translated (-parentOrigin.x, -parentOrigin.y)
        .getSmallestIntegerContainer();
}

bool sameRectangle (juce::Rectangle<float> first, juce::Rectangle<float> second)
{
    return std::abs (first.getX() - second.getX()) < 0.01f
        && std::abs (first.getY() - second.getY()) < 0.01f
        && std::abs (first.getWidth() - second.getWidth()) < 0.01f
        && std::abs (first.getHeight() - second.getHeight()) < 0.01f;
}

juce::Component* commonAncestor (const std::vector<juce::Component*>& parents)
{
    if (parents.empty() || parents.front() == nullptr) return nullptr;
    std::vector<juce::Component*> candidates;
    for (auto* candidate = parents.front(); candidate != nullptr;
         candidate = candidate->getParentComponent())
        candidates.push_back (candidate);

    for (auto* candidate : candidates)
    {
        const auto containsCandidate = [candidate] (juce::Component* parent)
        {
            for (auto* current = parent; current != nullptr;
                 current = current->getParentComponent())
                if (current == candidate) return true;
            return false;
        };
        if (std::all_of (parents.begin(), parents.end(), containsCandidate))
            return candidate;
    }
    return nullptr;
}
} // namespace

class SkinLayoutHost::SkinSceneComponent final : public juce::Component
{
public:
    uint64_t workspaceEntry = 0;

    SkinSceneComponent()
    {
        setName ("Declarative skin scene");
        setInterceptsMouseClicks (false, true);
    }

    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override
    {
        return std::make_unique<LayoutFocusTraverser> (getParentComponent());
    }
};

uint64_t SkinLayoutHost::workspaceEntryFor (const juce::Component& component)
{
    if (const auto* owner = component.findParentComponentOfClass<SkinSceneComponent>())
        return owner->workspaceEntry;
    return 0;
}

struct SkinLayoutHost::OriginalComponentState
{
    juce::Component* parent = nullptr;
    int childIndex = -1;
    juce::Rectangle<int> bounds;
    bool visible = true;
    float alpha = 1.0f;
    int focusOrder = 0;
    bool hadStyle = false;
    juce::var style;
    bool hadScaleFactor = false;
    juce::var scaleFactor;
    bool hadPresentation = false;
    juce::var presentation;
    std::optional<juce::Slider::SliderStyle> sliderStyle;
};

struct SkinLayoutHost::Runtime
{
    struct Placement
    {
        juce::String id, motionIdentity;
        juce::Component* component = nullptr;
        juce::Component* wrapper = nullptr;
        juce::String style;
        juce::String presentation;
        float alpha = 1.0f;
        float scaleFactor = 1.0f;
        int focusOrder = 0;
        bool visible = true;
    };

    Runtime (std::shared_ptr<SkinSession> sessionToUse,
             SkinComponentBindings& bindingsToUse,
             SkinResolvedLayout layoutToUse,
             SkinLayoutEntry entryToUse,
             juce::Rectangle<int> boundsToUse,
             float scaleFactorToUse,
             std::map<juce::String, juce::Point<int>> previousScrollOffsets)
        : session (std::move (sessionToUse)),
          bindings (bindingsToUse),
          layout (std::move (layoutToUse)),
          entry (entryToUse),
          bounds (boundsToUse),
          scaleFactor (scaleFactorToUse),
          savedScrollOffsets (std::move (previousScrollOffsets)),
          root (std::make_unique<LayoutLayer>())
    {
        root->setBounds (0, 0, bounds.getWidth(), bounds.getHeight());
    }

    void refreshAppearance()
    {
        backdrop = SkinLayoutHost::resolveBackdrop (*session, layout.root.style, root->getLocalBounds().toFloat(), scaleFactor);
        root->repaint();
    }

    ~Runtime()
    {
        for (auto& [id, viewport] : scrollViewports)
        {
            juce::ignoreUnused (id);
            viewport->setViewedComponent (nullptr, false);
        }
    }

    bool prepare (SkinValidationReport& report)
    {
        buildNode (layout.root, *root, bounds.getPosition().toFloat(),
                   layout.root.clipBounds, true, 1.0f, report);
        std::map<juce::String, int> identityCounts;
        for (const auto& placement : placements)
            if (placement.visible && placement.alpha > 0.0f) ++identityCounts[placement.motionIdentity];
        for (auto& placement : placements)
            if (identityCounts[placement.motionIdentity] > 1)
                placement.motionIdentity += ":component:" + placement.id;
        if (! failed) refreshAppearance();
        return ! failed;
    }

    std::map<juce::String, juce::Point<int>> scrollOffsets() const
    {
        std::map<juce::String, juce::Point<int>> result;
        for (const auto& [id, viewport] : scrollViewports)
        {
            const auto base = scrollBasePositions.contains (id)
                                ? scrollBasePositions.at (id) : juce::Point<int>();
            result.emplace (id, viewport->getViewPosition() - base);
        }
        return result;
    }

    [[nodiscard]] juce::Rectangle<int> transportBounds() const
    {
        const auto count = [] (auto&& self, const SkinResolvedNode& node) -> int
        {
            if (! node.visible) return 0;
            int result = node.componentId.startsWith ("transport.") ? 1 : 0;
            for (const auto& child : node.children) result += self (self, child);
            return result;
        };
        const auto total = count (count, layout.root);
        if (total == 0) return {};
        const auto* container = &layout.root;
        for (;;)
        {
            const auto child = std::find_if (container->children.begin(), container->children.end(),
                [&] (const auto& node) { return count (count, node) == total; });
            if (child == container->children.end()) break;
            container = &*child;
        }
        if (findControl (*container, "effects.chain")) return {};
        return container->bounds.getSmallestIntegerContainer().translated (-bounds.getX(), -bounds.getY());
    }

    std::shared_ptr<SkinSession> session;
    SkinComponentBindings& bindings;
    SkinResolvedLayout layout;
    SkinLayoutEntry entry;
    juce::Rectangle<int> bounds;
    float scaleFactor = 1.0f;
    juce::Component* hostParent = nullptr;
    std::map<juce::String, juce::Point<int>> savedScrollOffsets;
    std::map<juce::String, juce::Point<int>> scrollBasePositions;
    std::unique_ptr<LayoutLayer> root;
    std::vector<std::unique_ptr<juce::Component>> layers;
    std::map<juce::String, std::unique_ptr<juce::Viewport>> scrollViewports;
    std::map<juce::String, std::unique_ptr<juce::Component>> scrollContents;
    std::vector<Placement> placements;
    struct ContentArea
    {
        juce::Component* component;
        juce::Rectangle<int> slot, bounds;
        int minimumHeight;
    };
    std::vector<ContentArea> contentAreas;
    std::vector<juce::Rectangle<int>> fixedControls;

    juce::Rectangle<int> notificationAnchor (juce::Rectangle<int> anchor) const
    {
        // If the page has a fixed header in the way, use the top of the flexible body below it.
        auto top = std::numeric_limits<int>::max();
        for (const auto& area : contentAreas)
        {
            const auto y = area.slot.getY();
            if (y <= anchor.getY() || y >= top || area.bounds.getHeight() - area.minimumHeight < anchor.getHeight()
                || ! area.slot.intersects (anchor.withY (y))) continue;
            const auto header = anchor.withBottom (y);
            if (std::ranges::any_of (fixedControls, [&] (const auto& control) { return header.intersects (control); }))
                top = y;
        }
        return top == std::numeric_limits<int>::max() ? anchor : anchor.withY (top);
    }

    void reserveNotificationSpace (juce::Rectangle<int> notice)
    {
        for (const auto& area : contentAreas)
        {
            const auto inset = notice.intersects (area.slot) ? notice.getBottom() - area.slot.getY() : 0;
            area.component->setBounds (inset <= area.bounds.getHeight() - area.minimumHeight
                                           ? area.bounds.withTrimmedTop (inset) : area.bounds);
        }
    }

    struct ContentGroup
    {
        juce::String id;
        juce::Component* component = nullptr;
        juce::Rectangle<int> finalBounds;
        const SkinResolvedNode* node = nullptr;
        bool nativeEditor = false;
    };
    std::vector<ContentGroup> contentGroups;
    std::map<juce::String, juce::Component*> overlayGroups;
    std::map<juce::String, juce::Rectangle<int>> overlayBounds, overlayOcclusionBounds;
    std::optional<WorkspaceMode> workspace;
    SkinLayoutState state;
    std::set<juce::String> componentIds;
    juce::Colour backdrop { juce::Colours::black };
    bool failed = false;

    [[nodiscard]] bool isAnimationDriveActive() const noexcept
    {
        return std::any_of (layers.begin(), layers.end(), [] (const auto& layer)
        {
            if (const auto* paintLayer = dynamic_cast<const PaintLayer*> (layer.get()))
                return paintLayer->isAnimationDriveActive();
            return false;
        });
    }

private:
    struct ContentTraits { bool content = false, chrome = false, nativeEditor = false; };
    static const SkinResolvedNode* findControl (const SkinResolvedNode& node, const juce::String& id,
                                                bool stopAtPanels = false)
    {
        if (node.componentId == id) return &node;
        for (const auto& child : node.children)
            if (! stopAtPanels || ! child.blocksPointer)
                if (auto* found = findControl (child, id, stopAtPanels)) return found;
        return nullptr;
    }
    static ContentTraits contentTraits (const SkinResolvedNode& node)
    {
        // Resolve shared surface kinds once. Layouts can place a page body and
        // its toolbar in different branches, including inside scroll viewports.
        static const auto pageSurfaces = []
        {
            std::set<juce::String> ids;
            using Kind = SkinComponentKind;
            for (const auto& descriptor : PlayerComponentCatalog::descriptors())
                if (descriptor.kind == Kind::onlineCatalog || descriptor.kind == Kind::channelMixer
                    || descriptor.kind == Kind::playlistGrid || descriptor.kind == Kind::visualizer
                    || descriptor.kind == Kind::lyrics || descriptor.kind == Kind::effectChain
                    || (descriptor.kind == Kind::outputStage && ! descriptor.id.startsWith ("transport.")))
                    ids.insert (descriptor.id);
            return ids;
        }();
        const auto& id = node.componentId;
        ContentTraits result;
        result.nativeEditor = id == "effects.chain";
        result.content = pageSurfaces.contains (id) || id == "artwork.cover" || id == "library.tracks"
            || (id.startsWith ("settings.") && id != "settings.open" && ! id.startsWith ("settings.section."));
        result.chrome = id.startsWith ("transport.") || id.startsWith ("workspace.")
            || id.startsWith ("settings.section.") || id.startsWith ("app.brand.") || id == "app.deviceStatus"
            || id == "player.fullscreen" || id == "player.mini" || id == "player.restore" || id == "player.appearance"
            || id == "player.open" || id == "settings.open" || id == "library.open" || id.startsWith ("library.browse")
            || id == "library.home" || id == "library.globalSearch" || id == "listeningProfile.open" || id == "library.online";
        for (const auto& child : node.children)
        {
            const auto nested = contentTraits (child);
            result.content |= nested.content;
            result.chrome |= nested.chrome;
            result.nativeEditor |= nested.nativeEditor;
        }
        return result;
    }

    juce::Component* addLayer (std::unique_ptr<juce::Component> layer,
                               juce::Component& parent,
                               juce::Rectangle<int> layerBounds,
                               bool visible,
                               float alpha)
    {
        auto* raw = layer.get();
        raw->setBounds (layerBounds);
        raw->setVisible (visible);
        raw->setAlpha (juce::jlimit (0.0f, 1.0f, alpha));
        parent.addChildComponent (raw);
        layers.push_back (std::move (layer));
        return raw;
    }

    void fail (SkinValidationReport& report, juce::String code,
               const juce::String& pointer, juce::String message)
    {
        if (failed) return;
        failed = true;
        report.addError (std::move (code), "layout", pointer, std::move (message));
    }

    void addSurface (const SkinResolvedNode& node,
                     juce::Component& parent,
                     juce::Point<float> parentOrigin,
                     bool visible,
                     float alpha,
                     SkinValidationReport& report)
    {
        if (node.style.isEmpty()) return;
        const auto skin = session->compiledSkin();
        const auto* style = skin->resolveStyle (SkinRenderTarget::surface,
                                                node.style);
        if (style == nullptr)
        {
            fail (report, "LAYOUT013", node.nodeId,
                  "Resolved container style is unavailable in the active skin.");
            return;
        }
        auto* selectedSource = node.selectedBy.isNotEmpty()
            ? dynamic_cast<juce::Button*> (bindings.find (node.selectedBy)) : nullptr;
        if (node.selectedBy.isNotEmpty() && selectedSource == nullptr)
        {
            fail (report, "COMPONENT007", node.nodeId,
                  "Surface selectedBy requires a bound button component.");
            return;
        }
        const auto animationKey = node.animationId.isNotEmpty()
            ? "layout-shared:" + node.animationId + ":" + node.style
            : "layout:" + node.nodeId + ":" + node.style;
        auto layer = std::make_unique<PaintLayer> (
            session, *style, scaleFactor,
            animationKey, selectedSource);
        static_cast<void> (addLayer (
            std::move (layer), parent, relativeBounds (node.bounds, parentOrigin),
            visible, alpha));
    }

    void addComponent (const SkinResolvedNode& node,
                       juce::Component& parent,
                       juce::Point<float> parentOrigin,
                       bool visible,
                       float alpha,
                       SkinValidationReport& report)
    {
        auto* component = bindings.find (node.componentId);
        if (component == nullptr)
        {
            fail (report, "COMPONENT007", node.componentId,
                  "The active layout references a Component ID with no runtime binding.");
            return;
        }
        if (! componentIds.insert (node.componentId).second)
        {
            fail (report, "COMPONENT007", node.componentId,
                  "The active layout resolves the same Component ID more than once.");
            return;
        }

        const auto* descriptor = PlayerComponentCatalog::find (node.componentId);
        if (descriptor == nullptr)
        {
            fail (report, "COMPONENT001", node.componentId,
                  "The active layout references an unknown Component ID.");
            return;
        }
        auto targetName = descriptor->defaultRendererTarget;
        if (node.presentation.isNotEmpty())
            if (const auto found = descriptor->rendererTargetByPresentation.find (
                    node.presentation);
                found != descriptor->rendererTargetByPresentation.end())
                targetName = found->second;
        const auto target = skinRenderTargetFromName (targetName);
        if (! target || session->compiledSkin()->resolveStyle (*target, node.style) == nullptr)
        {
            fail (report, "LAYOUT013", node.nodeId,
                  "Resolved component style is unavailable in the active skin.");
            return;
        }

        auto wrapper = std::make_unique<LayoutLayer>();
        auto* wrapperPointer = addLayer (
            std::move (wrapper), parent, relativeBounds (node.bounds, parentOrigin),
            visible, 1.0f);
        // A scrolling page owns its inset. The mixer reserves space below its fixed toolbar.
        if (visible && descriptor->interactive && descriptor->kind != SkinComponentKind::channelMixer
            && node.componentId != "app.statusActions" && ! wrapperPointer->findParentComponentOfClass<SkinScrollViewport>())
        {
            const auto slot = node.bounds.getSmallestIntegerContainer();
            if (contentTraits (node).content)
            {
                const auto dimensions = descriptor->dimensions.value_or (PlayerComponentCatalog::dimensionsForTarget (targetName));
                contentAreas.push_back ({ component, slot, wrapperPointer->getLocalBounds(),
                                          juce::roundToInt (dimensions.minimumHeight) });
            }
            else fixedControls.push_back (slot);
        }
        const auto& properties = component->getProperties();
        const auto identity = properties.contains (SkinComponentBindings::motionIdentityProperty)
            ? "semantic:" + properties[SkinComponentBindings::motionIdentityProperty].toString()
            : "component:" + node.componentId;
        placements.push_back ({ node.componentId, identity + "|" + targetName, component, wrapperPointer,
                                node.style, node.presentation,
                                juce::jlimit (0.0f, 1.0f, alpha), scaleFactor,
                                node.focusOrder, visible });
    }

    void addScroll (const SkinResolvedNode& node,
                    juce::Component& parent,
                    juce::Point<float> parentOrigin,
                    bool visible,
                    float alpha,
                    SkinValidationReport& report)
    {
        if (node.children.empty()) return;
        auto viewport = std::make_unique<SkinScrollViewport> (node.nodeId);
        auto content = std::make_unique<LayoutLayer>();
        auto* viewportPointer = viewport.get();
        auto* contentPointer = content.get();
        viewportPointer->setBounds (relativeBounds (node.scrollViewportBounds,
                                                    parentOrigin));
        viewportPointer->setVisible (visible);
        viewportPointer->setAlpha (1.0f);
        viewportPointer->setScrollBarsShown (node.scrollVertical,
                                             ! node.scrollVertical);
        viewportPointer->setScrollBarThickness (
            juce::roundToInt (layout.scrollBarWidth));
        contentPointer->setSize (
            juce::jmax (1, juce::roundToInt (node.scrollContentBounds.getWidth())),
            juce::jmax (1, juce::roundToInt (node.scrollContentBounds.getHeight())));
        viewportPointer->setViewedComponent (contentPointer, false);
        parent.addChildComponent (viewportPointer);
        if (visible && node.scrollVertical && ! viewportPointer->findParentComponentOfClass<SkinScrollViewport>())
            contentAreas.push_back ({ viewportPointer, node.scrollViewportBounds.getSmallestIntegerContainer(),
                                      viewportPointer->getBounds(), juce::roundToInt (layout.scrollBarWidth) });

        const auto base = juce::Point<int> (
            juce::roundToInt (node.scrollViewportBounds.getX()
                              - node.scrollContentBounds.getX()),
            juce::roundToInt (node.scrollViewportBounds.getY()
                              - node.scrollContentBounds.getY()));
        scrollBasePositions.insert_or_assign (node.nodeId, base);
        const auto saved = savedScrollOffsets.contains (node.nodeId)
                               ? savedScrollOffsets.at (node.nodeId)
                               : juce::Point<int>();
        viewportPointer->setViewPosition (base + saved);
        scrollContents.emplace (node.nodeId, std::move (content));
        scrollViewports.emplace (node.nodeId, std::move (viewport));

        const auto viewportClip = node.clipBounds.getIntersection (
            node.scrollViewportBounds);
        buildNode (node.children.front(), *contentPointer,
                   node.scrollContentBounds.getPosition(), viewportClip,
                   visible, alpha, report);
    }

    void buildNode (const SkinResolvedNode& node,
                    juce::Component& parent,
                    juce::Point<float> parentOrigin,
                    juce::Rectangle<float> inheritedClip,
                    bool inheritedVisible,
                    float inheritedAlpha,
                    SkinValidationReport& report)
    {
        if (failed) return;
        const auto visible = inheritedVisible && node.visible;
        const auto alpha = juce::jlimit (0.0f, 1.0f,
                                        inheritedAlpha * node.opacity);

        auto* contentParent = &parent;
        auto contentOrigin = parentOrigin;
        const auto isContainer = node.type != SkinLayoutNodeType::component
                              && node.type != SkinLayoutNodeType::visual
                              && node.type != SkinLayoutNodeType::scroll;
        if (isContainer && ! sameRectangle (node.clipBounds, inheritedClip))
        {
            auto clipLayer = std::make_unique<LayoutLayer>();
            contentParent = addLayer (
                std::move (clipLayer), parent,
                relativeBounds (node.bounds, parentOrigin), visible, 1.0f);
            contentOrigin = node.bounds.getPosition();
        }

        juce::String overlayKey;
        if (node.blocksPointer && visible && alpha > 0.0f)
        {
            if (findControl (node, "queue.table")) overlayKey = "queue";
            else if (const auto* list = findControl (node, "effects.browser.list", true))
                overlayKey = list->presentation == "popover" ? effectPopoverKey : "effects";
        }
        if (overlayKey.isEmpty() && node.autoHideControls && visible)
            overlayKey = "controls:" + node.nodeId;
        const auto traits = contentTraits (node);
        const auto inContentGroup = std::any_of (contentGroups.begin(), contentGroups.end(),
            [&parent] (const auto& group) { return group.component == &parent || group.component->isParentOf (&parent); });
        const auto miniRoot = entry == SkinLayoutEntry::mini && node.nodeId == layout.root.nodeId;
        const auto groupContent = visible && ! inContentGroup && overlayKey.isEmpty()
            && (miniRoot || (traits.content && ! traits.chrome))
            && (! traits.nativeEditor || node.type == SkinLayoutNodeType::component);
        if (overlayKey.isNotEmpty() || groupContent)
        {
            auto group = std::make_unique<LayoutLayer>();
            auto* layer = addLayer (std::move (group), *contentParent,
                relativeBounds (node.bounds, contentOrigin), visible, 1.0f);
            contentParent = layer;
            contentOrigin = node.bounds.getPosition();
            if (overlayKey.isNotEmpty())
            {
                overlayGroups[overlayKey] = layer;
                overlayBounds[overlayKey] = relativeBounds (node.bounds, bounds.getPosition().toFloat());
                auto occlusion = layer->getLocalBounds();
                if (const auto* surface = session->compiledSkin()->resolveStyle (SkinRenderTarget::surface, node.style))
                {
                    SkinRenderContext context;
                    session->applyAppearance (context);
                    context.bounds = context.contentBounds = occlusion.toFloat();
                    context.scaleFactor = scaleFactor;
                    occlusion = SkinRenderer (surface->assets).surfaceOcclusionBounds (surface->renderer, context, *session).getSmallestIntegerContainer();
                }
                overlayOcclusionBounds[overlayKey] = occlusion;
            }
            else
                contentGroups.push_back ({ node.nodeId, layer, layer->getBounds(), &node, traits.nativeEditor });
        }

        if (node.type == SkinLayoutNodeType::component)
        {
            addComponent (node, *contentParent, contentOrigin,
                          visible, alpha, report);
            return;
        }

        if (node.blocksPointer && alpha > 0.0f)
        {
            auto barrier = std::make_unique<LayoutLayer>();
            barrier->setInterceptsMouseClicks (true, false);
            static_cast<void> (addLayer (std::move (barrier), *contentParent,
                relativeBounds (node.bounds.getIntersection (node.clipBounds), contentOrigin), visible, 1.0f));
        }

        addSurface (node, *contentParent, contentOrigin, visible, alpha, report);
        if (failed || node.type == SkinLayoutNodeType::visual) return;
        if (node.type == SkinLayoutNodeType::scroll)
        {
            addScroll (node, *contentParent, contentOrigin,
                       visible, alpha, report);
            return;
        }
        for (const auto& child : node.children)
            buildNode (child, *contentParent, contentOrigin, node.clipBounds,
                       visible, alpha, report);
    }
};

struct SkinLayoutHost::MotionState
{
    template <typename Callback>
    static void forEachNativeEditor (juce::Component& component, Callback&& visit)
    {
        if (! component.isVisible() || component.getAlpha() <= 0.0f) return;
        if (auto* editor = dynamic_cast<PluginEditorHost*> (&component))
        {
            if (! editor->isFloating()) visit (*editor);
            return;
        }
        for (auto* child : component.getChildren()) forEachNativeEditor (*child, visit);
    }
    static juce::Rectangle<int> visibleEditorBounds (juce::Component& relativeTo, juce::Component& editor)
    {
        auto area = relativeTo.getLocalArea (&editor, editor.getLocalBounds());
        for (auto* parent = editor.getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
        {
            if (parent->getAlpha() <= 0.0f) return {};
            area = area.getIntersection (relativeTo.getLocalArea (parent, parent->getLocalBounds()));
        }
        return area;
    }
    class Snapshot final : public juce::Component
    {
    public:
        explicit Snapshot (juce::Image value, bool blocksPointer = false) : image (std::move (value))
        { setInterceptsMouseClicks (blocksPointer, false); }
        void paint (juce::Graphics& g) override
        {
            // Editor layout and creation can finish after the page is committed.
            // Resolve live native regions at paint time, including viewport clipping.
            if (nativeRack != nullptr && nativeRack->isShowing())
                forEachNativeEditor (*nativeRack, [&] (juce::Component& editor)
                { g.excludeClipRegion (visibleEditorBounds (*this, editor)); });
            g.drawImage (image, getLocalBounds().toFloat());
        }
        juce::Component::SafePointer<juce::Component> nativeRack;
        struct ControlImage
        {
            juce::String id, identity, style, presentation;
            juce::Rectangle<int> bounds;
            float alpha = 1.0f;
            juce::Image image;
        };
        juce::Image image;
        std::vector<ControlImage> controls;
        std::vector<juce::Rectangle<int>> exclusions;
    };
    struct Drawer
    {
        juce::Component::SafePointer<juce::Component> live;
        std::unique_ptr<Snapshot> exit;
        juce::Image image;
        juce::Rectangle<int> position, occlusion;
        juce::Point<int> closed;
        float travel = 0.0f;
        float alpha = 0.0f;
        UiValueAnimation animation;
    };
    struct Flight
    {
        juce::Component::SafePointer<juce::Component> component;
        float fromAlpha = 1.0f;
        bool fade = false;
    };
    struct FadeStart
    {
        float alpha = 1.0f;
    };
    struct ControlFade
    {
        juce::Component::SafePointer<juce::Component> wrapper, parent, component;
        juce::Rectangle<int> parentBounds, destination;
        float fromAlpha = 1.0f;
        int siblingIndex = 0;
    };
    struct FadeExit
    {
        std::unique_ptr<Snapshot> snapshot;
        float fromAlpha = 1.0f;
    };
    explicit MotionState (juce::Component& owner) : scene (owner)
    {
        scene.addChildComponent (occluder);
    }
    ~MotionState() { reset(); }
    void setSession (std::shared_ptr<SkinSession> replacement)
    {
        if (session == replacement) return;
        session = std::move (replacement);
        if (! session) return;
        pageAnimation.setEasing (session->motionSetting ("pageEasing"));
        controlFadeAnimation.setEasing (session->motionSetting ("transportEasing"));
    }
    int duration (const char* key, int fallback) const
    {
        if (session != nullptr)
            if (const auto* value = session->compiledSkin()->tokens.find<int64_t> (key))
                return static_cast<int> (*value);
        return fallback;
    }
    bool reduced() const
    { return session == nullptr || session->animations().isReduceMotionEnabled() || ! scene.isShowing(); }
    void reset()
    {
        pageAnimation.cancel();
        finishControlFade();
        restoreControls (pageControls);
        pageControlIds.clear();
        pageGhost.reset();
        releasePageBuffers();
        for (auto& [key, drawer] : drawers)
        {
            juce::ignoreUnused (key);
            if (drawer->live != nullptr) drawer->live->setBufferedToImage (false);
        }
        flights.clear();
        drawers.clear();
        carry.clear();
        animatedContentGroups.clear();
        pendingPage.reset();
        occluder.setRegions ({});
    }
    bool isRunning() const
    {
        return pageAnimation.isRunning() || controlFadeAnimation.isRunning() || std::any_of (drawers.begin(), drawers.end(),
            [] (const auto& item) { return item.second->animation.isRunning(); });
    }
    void finish (const Runtime* current)
    {
        finishControlFade();
        restoreControls (pageControls);
        pageControlIds.clear();
        pageAnimation.cancel();
        for (const auto& flight : flights)
            if (flight.component != nullptr)
            {
                flight.component->setAlpha (1.0f);
            }
        releasePageBuffers();
        flights.clear();
        pageGhost.reset();
        pendingPage.reset();
        carry.clear();
        animatedContentGroups.clear();
        for (auto& [key, drawer] : drawers)
        {
            drawer->animation.cancel();
            if (drawer->live != nullptr && current != nullptr)
            {
                if (const auto found = current->overlayBounds.find (key); found != current->overlayBounds.end())
                    drawer->live->setBounds (found->second);
                drawer->live->setAlpha (1.0f);
                drawer->live->setBufferedToImage (false);
            }
            drawer->exit.reset();
            drawer->image = {};
            drawer->position = {};
            drawer->alpha = drawer->live != nullptr ? 1.0f : 0.0f;
        }
        syncOcclusion();
    }
    void finishControlFade()
    {
        controlFadeAnimation.cancel();
        restoreControls (controlFades);
        fadeStarts.clear();
        fadeExits.clear();
    }
    void restoreControls (std::vector<ControlFade>& controls)
    {
        const juce::Component::SafePointer<juce::Component> focused (juce::Component::getCurrentlyFocusedComponent());
        std::stable_sort (controls.begin(), controls.end(), [] (const auto& a, const auto& b)
        {
            if (a.parent.getComponent() != b.parent.getComponent())
                return std::less<juce::Component*> {} (a.parent.getComponent(), b.parent.getComponent());
            return a.siblingIndex < b.siblingIndex;
        });
        for (auto& flight : controls)
            if (flight.wrapper != nullptr)
            {
                flight.wrapper->setAlpha (1.0f);
                if (flight.parent != nullptr) flight.parent->addAndMakeVisible (*flight.wrapper, flight.siblingIndex);
                flight.wrapper->setBounds (flight.parentBounds);
                if (flight.component != nullptr) flight.component->setBounds (flight.wrapper->getLocalBounds());
                flight.wrapper->setBufferedToImage (false);
            }
        if (focused != nullptr && focused->isShowing() && focused->isEnabled()
            && scene.isParentOf (focused.getComponent())) focused->grabKeyboardFocus();
        controls.clear();
    }
    void stageControlFade (Runtime& previous, const Runtime& next, bool changed)
    {
        const auto previousArea = previous.transportBounds();
        const auto nextArea = next.transportBounds();
        const auto eligible = [&] (const Runtime& tree, const Runtime::Placement& placement, juce::Rectangle<int> area)
        {
            const auto* node = tree.layout.component (placement.id);
            if (node == nullptr || node->bounds.isEmpty() || ! placement.visible || placement.alpha <= 0.0f
                || placement.id == "effects.chain") return false;
            if (! area.contains (node->bounds.getSmallestIntegerContainer()
                    .translated (-tree.bounds.getX(), -tree.bounds.getY()))) return false;
            // Use the actual viewport offsets when deciding which controls are fully visible.
            for (auto* parent = placement.wrapper->getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
                if (! parent->getLocalBounds().contains (parent->getLocalArea (placement.wrapper, placement.wrapper->getLocalBounds()))) return false;
            return std::none_of (tree.overlayGroups.begin(), tree.overlayGroups.end(), [&] (const auto& overlay)
                { return overlay.second == placement.wrapper || overlay.second->isParentOf (placement.wrapper); });
        };
        // Controls crossfade at their final positions. Placement geometry keeps
        // both endpoints available when a transition reverses.
        const auto identityFor = [] (const Runtime& tree, const Runtime::Placement& placement)
        {
            const auto* node = tree.layout.component (placement.id);
            const auto position = node->bounds.getSmallestIntegerContainer()
                .translated (-tree.bounds.getX(), -tree.bounds.getY());
            return placement.motionIdentity + "|position:" + position.toString();
        };
        std::map<juce::String, FadeStart> old;
        std::map<juce::String, const Runtime::Placement*> targets;
        for (const auto& placement : next.placements)
            if (eligible (next, placement, nextArea)) targets.emplace (identityFor (next, placement), &placement);
        auto exits = std::move (fadeExits);
        for (auto& [id, exit] : exits)
        {
            exit.fromAlpha = exit.snapshot->getAlpha();
            old[id] = { exit.fromAlpha };
        }
        for (const auto& placement : previous.placements)
        {
            if (! eligible (previous, placement, previousArea)) continue;
            const auto bounds = scene.getLocalArea (placement.wrapper, placement.wrapper->getLocalBounds()).toFloat();
            const auto alpha = placement.wrapper->getAlpha();
            const auto identity = identityFor (previous, placement);
            old[identity] = { alpha };
            if (! targets.contains (identity) && alpha > 0.0f)
            {
                auto image = placement.wrapper->createComponentSnapshot (placement.wrapper->getLocalBounds(), true,
                    UiMotionImage::snapshotScale (*placement.wrapper, placement.wrapper->getLocalBounds()));
                auto ghost = std::make_unique<Snapshot> (std::move (image));
                ghost->setBounds (bounds.getSmallestIntegerContainer());
                ghost->setAlpha (alpha);
                exits.insert_or_assign (identity, FadeExit { std::move (ghost), alpha });
            }
        }
        controlFadeDuration = ! changed && controlFadeAnimation.isRunning() ? controlFadeAnimation.remainingMilliseconds()
            : duration ("durations.transportChange", 240);
        finishControlFade();
        if (controlFadeDuration <= 0) return;
        for (const auto& [id, placement] : targets)
        {
            if (const auto found = old.find (id); found != old.end())
            {
                if (found->second.alpha < 1.0f)
                {
                    fadeStarts.emplace (placement->id, found->second);
                }
            }
            else
                fadeStarts.emplace (placement->id, FadeStart { 0.0f });
            exits.erase (id);
        }
        fadeExits = std::move (exits);
    }
    void commitControlFade (Runtime& next)
    {
        for (const auto& placement : next.placements)
        {
            const auto start = fadeStarts.find (placement.id);
            if (start == fadeStarts.end()) continue;
            auto* wrapper = placement.wrapper;
            auto* parent = wrapper->getParentComponent();
            const auto destination = scene.getLocalArea (wrapper, wrapper->getLocalBounds());
            controlFades.push_back ({ wrapper, parent, placement.component, wrapper->getBounds(),
                                     destination, start->second.alpha, parent->getIndexOfChildComponent (wrapper) });
        }
        for (auto& fade : controlFades)
        {
            scene.addAndMakeVisible (*fade.wrapper);
            fade.wrapper->setBounds (fade.destination);
            UiMotionImage::buffer (*fade.wrapper);
        }
        for (auto& [id, exit] : fadeExits)
        {
            juce::ignoreUnused (id);
            scene.addAndMakeVisible (*exit.snapshot);
        }
        if (controlFades.empty() && fadeExits.empty()) return;
        const auto update = [this] (float progress)
        {
            const auto t = reduced() ? 1.0f : progress;
            for (auto& fade : controlFades)
                if (fade.wrapper != nullptr)
                    fade.wrapper->setAlpha (fade.fromAlpha + (1.0f - fade.fromAlpha) * t);
            for (auto& [id, exit] : fadeExits)
            {
                juce::ignoreUnused (id);
                exit.snapshot->setAlpha (exit.fromAlpha * (1.0f - t));
            }
            if (reduced()) finishControlFade();
        };
        update (0.0f);
        if (! reduced()) controlFadeAnimation.start (0.0f, 1.0f, controlFadeDuration, update, [this] { finishControlFade(); });
    }
    void releasePageBuffers()
    {
        for (const auto& flight : flights)
            if (flight.component != nullptr && flight.fade) flight.component->setBufferedToImage (false);
    }
    void syncOcclusion()
    {
        juce::RectangleList<int> regions;
        for (const auto& [key, drawer] : drawers)
        {
            if (key.startsWith ("controls:")) continue;
            if (drawer->live != nullptr && drawer->live->isShowing())
                regions.add (drawer->occlusion.translated (drawer->live->getX(), drawer->live->getY()));
            if (drawer->exit != nullptr && drawer->exit->isShowing())
                regions.add (drawer->occlusion.translated (drawer->exit->getX(), drawer->exit->getY()));
        }
        occluder.setRegions (std::move (regions));
    }
    static bool sameContent (const SkinResolvedNode& first, const SkinResolvedNode& second)
    {
        return first.type == second.type && first.nodeId == second.nodeId
            && first.componentId == second.componentId && first.style == second.style
            && first.presentation == second.presentation && sameRectangle (first.bounds, second.bounds)
            && sameRectangle (first.clipBounds, second.clipBounds)
            && sameRectangle (first.scrollViewportBounds, second.scrollViewportBounds)
            && sameRectangle (first.scrollContentBounds, second.scrollContentBounds)
            && juce::approximatelyEqual (first.opacity, second.opacity)
            && first.zIndex == second.zIndex && first.visible == second.visible
            && first.scrollVertical == second.scrollVertical && first.blocksPointer == second.blocksPointer
            && first.autoHideControls == second.autoHideControls
            && std::equal (first.children.begin(), first.children.end(),
                           second.children.begin(), second.children.end(), sameContent);
    }
    void selectChangedContent (const Runtime& previous, const Runtime& next, bool entireContent)
    {
        animatedContentGroups.clear();
        for (const auto& group : previous.contentGroups)
        {
            const auto found = std::find_if (next.contentGroups.begin(), next.contentGroups.end(),
                [&group] (const auto& candidate) { return candidate.id == group.id; });
            if (entireContent || found == next.contentGroups.end() || ! sameContent (*group.node, *found->node))
                animatedContentGroups.insert (group.id);
        }
        for (const auto& group : next.contentGroups)
            if (entireContent || std::none_of (previous.contentGroups.begin(), previous.contentGroups.end(),
                [&group] (const auto& candidate) { return candidate.id == group.id; }))
                animatedContentGroups.insert (group.id);
    }
    juce::Rectangle<int> pageBounds (const Runtime& current, const Runtime& incoming,
                                      const std::set<juce::String>* selectedGroups) const
    {
        juce::Rectangle<int> area;
        for (const auto& group : current.contentGroups)
            if (selectedGroups == nullptr || selectedGroups->contains (group.id))
                area = area.getUnion (scene.getLocalArea (group.component, group.component->getLocalBounds()));
        for (const auto& group : incoming.contentGroups)
            if (selectedGroups == nullptr || selectedGroups->contains (group.id))
                area = area.getUnion (incoming.root->getLocalArea (group.component, group.component->getLocalBounds()));
        for (const auto& [key, group] : current.overlayGroups)
            if (key.startsWith ("controls:"))
                area = area.getUnion (scene.getLocalArea (group, group->getLocalBounds()));
        for (const auto& [key, bounds] : incoming.overlayBounds)
            if (key.startsWith ("controls:")) area = area.getUnion (bounds);
        for (const auto& [key, drawer] : drawers)
            if (key.startsWith ("controls:") && drawer->exit != nullptr)
                area = area.getUnion (drawer->exit->getBounds());
        if (pageGhost != nullptr) area = area.getUnion (pageGhost->getBounds());
        area = area.getIntersection (scene.getLocalBounds());
        return area;
    }
    bool canLiftControl (const Runtime& tree, const Runtime::Placement& placement) const
    {
        if (placement.wrapper->getAlpha() < 1.0f) return false;
        const auto area = tree.root->getLocalArea (placement.wrapper, placement.wrapper->getLocalBounds());
        for (const auto& [key, bounds] : tree.overlayBounds)
            if (! key.startsWith ("controls:") && bounds.intersects (area)) return false;
        for (auto* parent = placement.wrapper->getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
            if (parent->getAlpha() < 1.0f || ! parent->getLocalBounds().contains (
                parent->getLocalArea (placement.wrapper, placement.wrapper->getLocalBounds()))) return false;
        return true;
    }
    std::unique_ptr<Snapshot> captureContent (const Runtime& current,
                                             const std::set<juce::String>* selectedGroups = nullptr,
                                             const Runtime* incoming = nullptr)
    {
        if (reduced() || duration ("durations.pageChange", 180) <= 0) return {};
        // Before-content notifications arrive before the destination layout is known.
        const auto area = incoming != nullptr ? pageBounds (current, *incoming, selectedGroups) : scene.getLocalBounds();
        if (area.isEmpty()) return {};
        const auto scale = UiMotionImage::snapshotScale (scene, area);
        juce::Image image (juce::Image::ARGB,
            juce::jmax (1, juce::roundToInt (static_cast<float> (area.getWidth()) * scale)),
            juce::jmax (1, juce::roundToInt (static_cast<float> (area.getHeight()) * scale)), true, juce::SoftwareImageType());
        // Software clipping skips excluded subtrees; CoreGraphics tests only complex clip bounds.
        juce::Graphics graphics (image);
        const auto toImage = juce::AffineTransform::translation (-static_cast<float> (area.getX()), -static_cast<float> (area.getY()))
            .scaled (static_cast<float> (image.getWidth()) / static_cast<float> (area.getWidth()),
                     static_cast<float> (image.getHeight()) / static_cast<float> (area.getHeight()));
        std::vector<juce::Rectangle<int>> exclusions;
        const auto excludeSceneBounds = [&] (juce::Rectangle<int> bounds)
        {
            exclusions.push_back (bounds);
            graphics.excludeClipRegion (bounds.toFloat().transformedBy (toImage).getSmallestIntegerContainer());
        };
        const auto excludeIndependentLayers = [&] (const Runtime& tree)
        {
            for (const auto& [key, bounds] : tree.overlayBounds)
                if (! key.startsWith ("controls:")) excludeSceneBounds (bounds);
        };
        for (const auto& placement : current.placements)
            if (placement.id == "effects.chain" && placement.visible && placement.alpha > 0.0f)
                forEachNativeEditor (*placement.component, [&] (juce::Component& editor)
                {
                    // Host caches regenerate whole layers, bypassing the native-editor clip.
                    for (auto* layer = &editor; layer != &scene; layer = layer->getParentComponent())
                        layer->setBufferedToImage (false);
                    excludeSceneBounds (visibleEditorBounds (scene, editor));
                });
        excludeIndependentLayers (current);
        for (const auto& [key, group] : current.overlayGroups)
            if (! key.startsWith ("controls:"))
                excludeSceneBounds (scene.getLocalArea (group, group->getLocalBounds()));
        if (incoming != nullptr) excludeIndependentLayers (*incoming);
        for (const auto& [key, drawer] : drawers)
            if (! key.startsWith ("controls:") && drawer->exit != nullptr)
                excludeSceneBounds (drawer->exit->getBounds());
        // Keep transport paint separate until the destination is known. Its
        // transparent pixels belong to the page background, even in a pre-capture.
        // During an interrupted fade, controls already under its old snapshot
        // retain that compositing order; only the existing live layer is separated.
        std::vector<Snapshot::ControlImage> controls;
        std::vector<std::pair<juce::Component*, float>> hidden;
        for (const auto& placement : current.placements)
            if (placement.id.startsWith ("transport.") && placement.visible && placement.alpha > 0.0f
                && canLiftControl (current, placement)
                && (pageGhost == nullptr || pageControlIds.contains (placement.id)
                    || ! pageGhost->getBounds().intersects (scene.getLocalArea (placement.wrapper, placement.wrapper->getLocalBounds()))))
            {
                auto* wrapper = placement.wrapper;
                controls.push_back ({ placement.id, placement.motionIdentity, placement.style, placement.presentation,
                    scene.getLocalArea (wrapper, wrapper->getLocalBounds()), placement.alpha,
                    wrapper->createComponentSnapshot (wrapper->getLocalBounds(), true,
                        UiMotionImage::snapshotScale (*wrapper, wrapper->getLocalBounds())) });
                hidden.emplace_back (wrapper, wrapper->getAlpha());
                wrapper->setAlpha (0.0f);
            }
        const juce::ScopeGuard restore ([&]
        {
            for (const auto& [component, alpha] : hidden) component->setAlpha (alpha);
        });
        graphics.fillAll (current.backdrop);
        graphics.addTransform (toImage);
        scene.paintEntireComponent (graphics, true);
        auto snapshot = std::make_unique<Snapshot> (std::move (image));
        snapshot->setBounds (area);
        snapshot->controls = std::move (controls);
        snapshot->exclusions = std::move (exclusions);
        return snapshot;
    }
    void replaceContent (juce::Component& outgoing, const std::function<void()>& replace)
    {
        const auto area = scene.getLocalArea (&outgoing, outgoing.getLocalBounds()).getIntersection (scene.getLocalBounds());
        if (reduced() || ! outgoing.isShowing() || area.isEmpty() || duration ("durations.pageChange", 180) <= 0)
        { replace(); return; }
        auto image = scene.createComponentSnapshot (area, true, UiMotionImage::snapshotScale (scene, area));
        const auto toImage = juce::AffineTransform::translation (-static_cast<float> (area.getX()), -static_cast<float> (area.getY()))
            .scaled (static_cast<float> (image.getWidth()) / static_cast<float> (area.getWidth()),
                     static_cast<float> (image.getHeight()) / static_cast<float> (area.getHeight()));
        for (const auto& [key, drawer] : drawers)
        {
            if (key.startsWith ("controls:")) continue;
            const auto* overlay = drawer->live != nullptr ? drawer->live.getComponent() : drawer->exit.get();
            if (overlay != nullptr && area.intersects (overlay->getBounds()))
                image.clear (overlay->getBounds().toFloat().transformedBy (toImage).getSmallestIntegerContainer());
        }
        restoreControls (pageControls);
        pageControlIds.clear();
        pageAnimation.cancel();
        releasePageBuffers();
        for (const auto& flight : flights)
            if (flight.component != nullptr) flight.component->setAlpha (1.0f);
        flights.clear();
        pageGhost = std::make_unique<Snapshot> (std::move (image));
        pageGhost->setBounds (area);
        replace();
        scene.addAndMakeVisible (*pageGhost);
        for (const auto& [key, drawer] : drawers)
        {
            juce::ignoreUnused (key);
            if (drawer->live != nullptr) drawer->live->toFront (false);
            if (drawer->exit != nullptr) drawer->exit->toFront (false);
        }
        pageAnimation.start (1.0f, 0.0f, duration ("durations.pageChange", 180), [this] (float alpha)
        {
            if (pageGhost != nullptr) pageGhost->setAlpha (reduced() ? 0.0f : alpha);
            if (reduced()) { pageAnimation.cancel(); pageGhost.reset(); }
        }, [this] { pageGhost.reset(); });
    }
    void stage (Runtime* previous, Runtime& next, bool requested)
    {
        restoreControls (pageControls);
        setSession (next.session);
        const auto miniChange = previous != nullptr
            && ((previous->entry != next.entry && (previous->entry == SkinLayoutEntry::mini || next.entry == SkinLayoutEntry::mini))
                || (next.entry == SkinLayoutEntry::mini && previous->state.miniExpanded != next.state.miniExpanded));
        animate = previous != nullptr && previous->session == next.session && ! reduced()
            && (previous->bounds == next.bounds || miniChange)
            && previous->state.fullscreen == next.state.fullscreen;
        if (! animate) { reset(); contentChanged = false; return; }
        const auto transportChanged = previous->state.liveInput != next.state.liveInput
            || previous->state.systemAudio != next.state.systemAudio
            || previous->state.systemMediaAvailable != next.state.systemMediaAvailable;
        contentChanged = requested || previous->entry != next.entry || previous->workspace != next.workspace
            || previous->state.lyricsOpen != next.state.lyricsOpen
            || previous->state.listeningView != next.state.listeningView
            || previous->state.artworkStyle != next.state.artworkStyle
            || previous->state.settingsSection != next.state.settingsSection
            || previous->state.darkAppearance != next.state.darkAppearance
            || previous->state.miniExpanded != next.state.miniExpanded;
        const auto continuingControlFade = controlFadeAnimation.isRunning() && ! contentChanged && ! transportChanged;
        if (pendingPage == nullptr && previous->bounds == next.bounds
            && ! contentChanged && (transportChanged || continuingControlFade))
            stageControlFade (*previous, next, transportChanged);
        else finishControlFade();
        carry.clear();
        continuingPage = pageAnimation.isRunning() && ! contentChanged;
        for (const auto& group : previous->contentGroups)
            carry[group.id] = group.component->getAlpha();
        pageDuration = continuingPage ? pageAnimation.remainingMilliseconds() : duration ("durations.pageChange", 180);
        if (contentChanged)
        {
            const auto entireContent = requested || previous->entry != next.entry || previous->workspace != next.workspace
                || previous->state.artworkStyle != next.state.artworkStyle
                || previous->state.darkAppearance != next.state.darkAppearance;
            selectChangedContent (*previous, next, entireContent);
            auto captured = std::move (pendingPage);
            if (previous->bounds == next.bounds && pageDuration > 0)
            {
                const auto* selectedGroups = entireContent ? nullptr : &animatedContentGroups;
                if (captured == nullptr)
                    captured = captureContent (*previous, selectedGroups, &next);
                else
                {
                    const auto area = pageBounds (*previous, next, selectedGroups);
                    if (area.isEmpty()) captured.reset();
                    else
                    {
                        const auto oldBounds = captured->getBounds();
                        const auto oldToImage = juce::AffineTransform::translation (-static_cast<float> (oldBounds.getX()), -static_cast<float> (oldBounds.getY()))
                            .scaled (static_cast<float> (captured->image.getWidth()) / static_cast<float> (oldBounds.getWidth()),
                                     static_cast<float> (captured->image.getHeight()) / static_cast<float> (oldBounds.getHeight()));
                        captured->image = captured->image.getClippedImage (area.toFloat().transformedBy (oldToImage).getSmallestIntegerContainer());
                        captured->setBounds (area);
                        const auto toImage = juce::AffineTransform::translation (-static_cast<float> (area.getX()), -static_cast<float> (area.getY()))
                            .scaled (static_cast<float> (captured->image.getWidth()) / static_cast<float> (area.getWidth()),
                                     static_cast<float> (captured->image.getHeight()) / static_cast<float> (area.getHeight()));
                        const auto clearRegion = [&] (juce::Rectangle<int> bounds)
                        { captured->image.clear (bounds.toFloat().transformedBy (toImage).getSmallestIntegerContainer()); };
                        for (const auto& [key, bounds] : next.overlayBounds)
                            if (! key.startsWith ("controls:")) clearRegion (bounds);
                    }
                }
            }
            else captured.reset();
            pageControlIds.clear();
            if (captured != nullptr)
            {
                const auto area = captured->getBounds();
                const auto toImage = juce::AffineTransform::translation (-static_cast<float> (area.getX()), -static_cast<float> (area.getY()))
                    .scaled (static_cast<float> (captured->image.getWidth()) / static_cast<float> (area.getWidth()),
                             static_cast<float> (captured->image.getHeight()) / static_cast<float> (area.getHeight()));
                juce::Graphics graphics (captured->image);
                const auto exclude = [&] (juce::Rectangle<int> bounds)
                { graphics.excludeClipRegion (bounds.toFloat().transformedBy (toImage).getSmallestIntegerContainer()); };
                for (const auto& bounds : captured->exclusions) exclude (bounds);
                for (const auto& [key, bounds] : next.overlayBounds)
                    if (! key.startsWith ("controls:")) exclude (bounds);
                graphics.addTransform (toImage);
                for (const auto& old : captured->controls)
                {
                    const auto found = std::find_if (next.placements.begin(), next.placements.end(),
                        [&old] (const auto& item) { return item.id == old.id; });
                    if (found != next.placements.end() && found->visible && found->motionIdentity == old.identity
                        && found->style == old.style && found->presentation == old.presentation
                        && juce::approximatelyEqual (found->alpha, old.alpha) && canLiftControl (next, *found)
                        && next.root->getLocalArea (found->wrapper, found->wrapper->getLocalBounds()) == old.bounds)
                        pageControlIds.insert (old.id);
                    else
                        graphics.drawImage (old.image, old.bounds.toFloat());
                }
                captured->controls.clear();
                captured->exclusions.clear();
            }
            pageAnimation.cancel();
            pageGhost = std::move (captured);
        }
        else pageAnimation.cancel();
        releasePageBuffers();
        flights.clear();
        if (contentChanged)
            std::erase_if (drawers, [] (const auto& entry) { return entry.first.startsWith ("controls:"); });
        for (auto& [key, drawer] : drawers)
        {
            juce::ignoreUnused (key);
            drawer->animation.cancel();
            if (drawer->exit != nullptr)
            {
                drawer->alpha = drawer->exit->getAlpha();
                drawer->position = drawer->exit->getBounds();
                drawer->image = drawer->exit->image;
            }
        }
        for (const auto& [key, group] : previous->overlayGroups)
        {
            if (contentChanged && key.startsWith ("controls:"))
            {
                group->setBufferedToImage (false);
                continue;
            }
            auto& drawer = drawers[key];
            if (drawer == nullptr) drawer = std::make_unique<Drawer>();
            drawer->alpha = group->getAlpha();
            drawer->position = group->getBounds();
            drawer->occlusion = previous->overlayOcclusionBounds.at (key);
            if (! next.overlayGroups.contains (key))
                drawer->image = exitDuration (key) > 0
                    ? group->createComponentSnapshot (group->getLocalBounds(), true, UiMotionImage::snapshotScale (*group, group->getLocalBounds())) : juce::Image{};
            group->setBufferedToImage (false);
            drawer->live = nullptr;
        }
    }
    int exitDuration (const juce::String& key) const
    {
        return key == effectPopoverKey ? duration ("durations.popupExit", 80) : duration ("durations.panelExit", 140);
    }
    juce::Point<int> closedPosition (juce::Rectangle<int> bounds) const
    {
        const auto edge = session->motionSetting ("drawerEdge");
        if (edge == "left") return bounds.withRightX (0).getPosition();
        if (edge == "top") return bounds.withBottomY (0).getPosition();
        if (edge == "bottom") return bounds.withY (scene.getHeight()).getPosition();
        return bounds.withX (scene.getWidth()).getPosition();
    }
    void slideDrawer (Drawer& drawer, juce::Point<int> from, juce::Point<int> to, int fullDuration)
    {
        const auto delta = (to - from).toFloat();
        const auto fraction = juce::jmin (1.0f, delta.getDistanceFromOrigin() / juce::jmax (1.0f, drawer.travel));
        const auto finishSlide = [this, &drawer]
        {
            if (drawer.live != nullptr) drawer.live->setBufferedToImage (false);
            drawer.exit.reset();
            drawer.image = {};
            drawer.position = {};
            syncOcclusion();
        };
        drawer.animation.start (0.0f, 1.0f, juce::roundToInt (static_cast<float> (fullDuration) * fraction),
            [this, &drawer, from, delta, finishSlide] (float progress)
            {
                const auto immediate = reduced();
                auto* overlay = drawer.live != nullptr ? drawer.live.getComponent() : drawer.exit.get();
                if (overlay != nullptr)
                    overlay->setTopLeftPosition (from + (delta * (immediate ? 1.0f : progress)).roundToInt());
                if (immediate) { drawer.animation.cancel(); finishSlide(); }
                else syncOcclusion();
            }, finishSlide);
    }
    void commit (Runtime& next)
    {
        if (pageGhost != nullptr)
        {
            pageGhost->nativeRack = next.bindings.find ("effects.chain");
            scene.addAndMakeVisible (*pageGhost);
            pageGhost->toFront (false);
        }
        if (animate && (contentChanged || continuingPage))
        {
            for (const auto& group : next.contentGroups)
            {
                if (! animatedContentGroups.contains (group.id)) continue;
                float alpha = 1.0f;
                if (continuingPage)
                    if (const auto found = carry.find (group.id); found != carry.end())
                        alpha = found->second;
                if (! group.nativeEditor) UiMotionImage::buffer (*group.component);
                flights.push_back ({ group.component, alpha, ! group.nativeEditor });
            }
            const auto ghostAlpha = pageGhost != nullptr ? pageGhost->getAlpha() : 0.0f;
            pageAnimation.start (0.0f, 1.0f, pageDuration, [this, ghostAlpha] (float progress)
            {
                const auto p = reduced() ? 1.0f : progress;
                for (const auto& flight : flights)
                    if (flight.component != nullptr)
                    {
                        flight.component->setAlpha (flight.fade ? flight.fromAlpha + (1.0f - flight.fromAlpha) * p : 1.0f);
                    }
                if (pageGhost != nullptr) pageGhost->setAlpha (ghostAlpha * (1.0f - p));
                if (p >= 1.0f)
                {
                    pageGhost.reset();
                    releasePageBuffers();
                    restoreControls (pageControls);
                    pageControlIds.clear();
                    if (reduced()) pageAnimation.cancel();
                }
            }, [this]
            {
                pageGhost.reset();
                releasePageBuffers();
                flights.clear();
                restoreControls (pageControls);
                pageControlIds.clear();
            });
        }
        if (pageGhost != nullptr)
            for (const auto& placement : next.placements)
                if (pageControlIds.contains (placement.id))
                {
                    auto* wrapper = placement.wrapper;
                    auto* parent = wrapper->getParentComponent();
                    const auto destination = scene.getLocalArea (wrapper, wrapper->getLocalBounds());
                    pageControls.push_back ({ wrapper, parent, placement.component, wrapper->getBounds(),
                                              destination, 1.0f, parent->getIndexOfChildComponent (wrapper) });
                }
        for (auto& control : pageControls)
        {
            scene.addAndMakeVisible (*control.wrapper);
            control.wrapper->setBounds (control.destination);
        }
        commitControlFade (next);
        for (const auto& [key, group] : next.overlayGroups)
        {
            auto& drawer = drawers[key];
            if (drawer == nullptr) drawer = std::make_unique<Drawer>();
            auto* record = drawer.get();
            const auto popover = key == effectPopoverKey;
            const auto enter = popover ? duration ("durations.popupEnter", 120) : duration ("durations.panelEnter", 220);
            record->animation.setEasing (session->motionSetting (popover ? "popupEnterEasing" : "panelEnterEasing"));
            const auto destination = next.overlayBounds.at (key);
            record->live = group;
            record->occlusion = next.overlayOcclusionBounds.at (key);
            if (popover || key.startsWith ("controls:"))
            {
                const auto fromAlpha = animate && ! contentChanged ? record->alpha : 1.0f;
                record->exit.reset();
                record->image = {};
                group->setBounds (destination);
                UiMotionImage::buffer (*group);
                record->animation.start (fromAlpha, 1.0f,
                    juce::roundToInt (static_cast<float> (enter) * (1.0f - fromAlpha)),
                    [this, record] (float alpha)
                    {
                        record->alpha = reduced() ? 1.0f : alpha;
                        if (record->live != nullptr) record->live->setAlpha (record->alpha);
                        if (reduced()) { record->animation.cancel(); if (record->live != nullptr) record->live->setBufferedToImage (false); }
                    }, [record] { if (record->live != nullptr) record->live->setBufferedToImage (false); });
                continue;
            }
            const auto target = destination.getPosition();
            record->closed = closedPosition (destination);
            record->travel = (target - record->closed).toFloat().getDistanceFromOrigin();
            const auto from = animate ? (record->position.isEmpty() ? record->closed : record->position.getPosition()) : target;
            if (from != target) UiMotionImage::buffer (*group);
            group->setBounds (destination.withPosition (from));
            group->toFront (false);
            record->exit.reset();
            record->image = {};
            record->position = {};
            slideDrawer (*record, from, target, enter);
        }
        for (auto& [key, drawer] : drawers)
        {
            if (next.overlayGroups.contains (key)) continue;
            auto* record = drawer.get();
            record->live = nullptr;
            const auto fade = key == effectPopoverKey || key.startsWith ("controls:");
            if (! animate || (fade && contentChanged) || ! record->image.isValid()) { record->exit.reset(); record->image = {}; record->position = {}; continue; }
            if (record->exit == nullptr)
            {
                record->exit = std::make_unique<Snapshot> (record->image, true);
                record->exit->setBounds (record->position);
                scene.addAndMakeVisible (*record->exit);
            }
            record->exit->toFront (false);
            record->animation.setEasing (session->motionSetting (key == effectPopoverKey ? "popupExitEasing" : "panelExitEasing"));
            if (fade)
            {
                record->animation.start (record->alpha, 0.0f,
                    juce::roundToInt (static_cast<float> (exitDuration (key)) * record->alpha),
                    [record] (float alpha)
                    {
                        record->alpha = alpha;
                        if (record->exit != nullptr) record->exit->setAlpha (alpha);
                    },
                    [this, record]
                    {
                        record->exit.reset();
                        record->image = {};
                        record->position = {};
                        record->alpha = 0.0f;
                        syncOcclusion();
                    }, [this] { return reduced(); });
                continue;
            }
            slideDrawer (*record, record->exit->getPosition(), record->closed, exitDuration (key));
        }
        syncOcclusion();
    }
    juce::Component& scene;
    PluginEditorOcclusion occluder;
    std::shared_ptr<SkinSession> session;
    std::map<juce::String, std::unique_ptr<Drawer>> drawers;
    std::unique_ptr<Snapshot> pageGhost, pendingPage;
    std::map<juce::String, float> carry;
    std::set<juce::String> animatedContentGroups;
    std::vector<Flight> flights;
    std::map<juce::String, FadeStart> fadeStarts;
    std::map<juce::String, FadeExit> fadeExits;
    std::vector<ControlFade> controlFades, pageControls;
    std::set<juce::String> pageControlIds;
    UiValueAnimation pageAnimation, controlFadeAnimation;
    int controlFadeDuration = 240;
    int pageDuration = 180;
    bool animate = false, contentChanged = false, continuingPage = false;
};

SkinLayoutHost::SkinLayoutHost (SkinManager& managerToUse,
                                SkinComponentBindings& bindingsToUse)
    : manager (managerToUse), bindings (bindingsToUse),
      scene (std::make_unique<SkinSceneComponent>()), motion (std::make_unique<MotionState> (*scene))
{
}

SkinLayoutHost::~SkinLayoutHost()
{
    clear();
}

void SkinLayoutHost::captureOriginalStates()
{
    for (const auto& id : bindings.ids())
    {
        auto* component = bindings.find (id);
        if (component == nullptr || originalStates.contains (component)) continue;
        auto& properties = component->getProperties();
        OriginalComponentState state;
        state.parent = component->getParentComponent();
        state.childIndex = state.parent != nullptr
                             ? state.parent->getIndexOfChildComponent (component) : -1;
        state.bounds = component->getBounds();
        state.visible = component->isVisible();
        state.alpha = component->getAlpha();
        state.focusOrder = component->getExplicitFocusOrder();
        state.hadStyle = properties.contains (JuceSkinAdapter::styleProperty);
        if (state.hadStyle) state.style = properties[JuceSkinAdapter::styleProperty];
        state.hadScaleFactor = properties.contains (JuceSkinAdapter::scaleFactorProperty);
        if (state.hadScaleFactor)
            state.scaleFactor = properties[JuceSkinAdapter::scaleFactorProperty];
        state.hadPresentation = properties.contains (
            JuceSkinAdapter::presentationProperty);
        if (state.hadPresentation)
            state.presentation = properties[JuceSkinAdapter::presentationProperty];
        if (auto* slider = dynamic_cast<juce::Slider*> (component))
            state.sliderStyle = slider->getSliderStyle();
        originalStates.emplace (component, std::move (state));
    }
}

void SkinLayoutHost::restoreOriginalStates (const Runtime* next)
{
    for (const auto& [component, state] : originalStates)
    {
        juce::ignoreUnused (state);
        if (component->getParentComponent() != nullptr)
            component->getParentComponent()->removeChildComponent (component);
    }

    std::vector<std::pair<juce::Component*, const OriginalComponentState*>> ordered;
    ordered.reserve (originalStates.size());
    for (const auto& [component, state] : originalStates)
        ordered.push_back ({ component, &state });
    std::stable_sort (ordered.begin(), ordered.end(), [] (const auto& first,
                                                           const auto& second)
    {
        if (first.second->parent != second.second->parent)
            return std::less<juce::Component*>() (first.second->parent,
                                                   second.second->parent);
        return first.second->childIndex < second.second->childIndex;
    });

    for (const auto& [component, state] : ordered)
    {
        if (state->parent != nullptr)
            state->parent->addChildComponent (component, state->childIndex);
        const auto keepsPresentation = next != nullptr
            && std::any_of (next->placements.begin(), next->placements.end(),
                            [component] (const auto& placement)
                            {
                                return placement.component == component;
                            });
        auto* table = dynamic_cast<SkinTableListBox*> (component);
        if (table == nullptr || ! keepsPresentation)
        {
            component->setBounds (state->bounds);
            if (table != nullptr) table->resetPresentation();
        }
        component->setAlpha (state->alpha);
        component->setExplicitFocusOrder (state->focusOrder);
        auto& properties = component->getProperties();
        if (state->hadStyle)
            properties.set (JuceSkinAdapter::styleProperty, state->style);
        else
            properties.remove (JuceSkinAdapter::styleProperty);
        if (state->hadScaleFactor)
            properties.set (JuceSkinAdapter::scaleFactorProperty,
                            state->scaleFactor);
        else
            properties.remove (JuceSkinAdapter::scaleFactorProperty);
        if (! keepsPresentation)
        {
            const auto previousPresentation = properties[JuceSkinAdapter::presentationProperty];
            if (state->hadPresentation)
                properties.set (JuceSkinAdapter::presentationProperty, state->presentation);
            else
                properties.remove (JuceSkinAdapter::presentationProperty);
            if (previousPresentation != properties[JuceSkinAdapter::presentationProperty])
                component->invalidateAccessibilityHandler();
        }
        if (! keepsPresentation && state->sliderStyle)
            if (auto* slider = dynamic_cast<juce::Slider*> (component))
                slider->setSliderStyle (*state->sliderStyle);
        component->setVisible (state->visible);
    }
}

void SkinLayoutHost::detachRuntime (Runtime& value)
{
    for (const auto& placement : value.placements)
        if (placement.component->getParentComponent() != nullptr)
            placement.component->getParentComponent()->removeChildComponent (
                placement.component);
    for (const auto& [key, group] : value.overlayGroups)
    {
        juce::ignoreUnused (key);
        if (auto* parent = group->getParentComponent()) parent->removeChildComponent (group);
    }
    if (value.root->getParentComponent() != nullptr)
        value.root->getParentComponent()->removeChildComponent (value.root.get());
}

bool SkinLayoutHost::attachRuntime (Runtime& value,
                                    SkinValidationReport& report)
{
    try
    {
        if (scene->getParentComponent() != value.hostParent)
        {
            if (scene->getParentComponent() != nullptr)
                scene->getParentComponent()->removeChildComponent (scene.get());
            value.hostParent->addAndMakeVisible (*scene);
        }
        scene->setBounds (value.bounds);
        value.root->setBounds (0, 0, value.bounds.getWidth(), value.bounds.getHeight());
        scene->addAndMakeVisible (*value.root);

        restoreOriginalStates (&value);
        for (const auto& id : bindings.ids())
            if (auto* component = bindings.find (id)) component->setVisible (false);

        for (const auto& placement : value.placements)
        {
            placement.wrapper->addAndMakeVisible (*placement.component);
            placement.component->setAlpha (placement.alpha);
            placement.component->setExplicitFocusOrder (placement.focusOrder);
            auto& properties = placement.component->getProperties();
            if (placement.style.isNotEmpty())
                properties.set (JuceSkinAdapter::styleProperty, placement.style);
            else
                properties.remove (JuceSkinAdapter::styleProperty);
            properties.set (JuceSkinAdapter::scaleFactorProperty,
                            placement.scaleFactor);
            auto* table = dynamic_cast<SkinTableListBox*> (placement.component);
            const auto presentation = table != nullptr && placement.presentation.isEmpty()
                ? juce::String ("table") : placement.presentation;
            const auto previousPresentation = properties[JuceSkinAdapter::presentationProperty];
            if (presentation.isNotEmpty())
                properties.set (JuceSkinAdapter::presentationProperty,
                                presentation);
            else
                properties.remove (JuceSkinAdapter::presentationProperty);
            if (previousPresentation != properties[JuceSkinAdapter::presentationProperty])
                placement.component->invalidateAccessibilityHandler();
            if (table != nullptr) table->setPresentation (presentation);
            auto* viewport = dynamic_cast<juce::Viewport*> (placement.component);
            if (auto* list = dynamic_cast<juce::ListBox*> (placement.component))
                viewport = list->getViewport();
            // Reparenting can leave a viewport's cached width from its previous look and feel.
            // Use the resolved layout metrics before content measures its available width.
            if (viewport != nullptr)
                viewport->setScrollBarThickness (juce::roundToInt (value.layout.scrollBarWidth));
            placement.component->setBounds (placement.wrapper->getLocalBounds());
            if (auto* slider = dynamic_cast<juce::Slider*> (placement.component))
            {
                auto sliderPresentation = placement.presentation;
                if (sliderPresentation.isEmpty())
                    if (const auto* descriptor = PlayerComponentCatalog::find (placement.id))
                        sliderPresentation = descriptor->presentations[0];
                if (sliderPresentation == "rotary")
                    slider->setSliderStyle (
                        juce::Slider::RotaryHorizontalVerticalDrag);
                else if (sliderPresentation == "linearVertical")
                    slider->setSliderStyle (juce::Slider::LinearVertical);
                else
                    slider->setSliderStyle (juce::Slider::LinearHorizontal);
            }
            if (auto* editor = dynamic_cast<juce::TextEditor*> (
                    placement.component))
                if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (
                        &editor->getLookAndFeel()))
                    adapter->configureTextEditor (*editor);
            placement.component->resized();
            if (auto* list = dynamic_cast<juce::ListBox*> (placement.component))
                if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&list->getLookAndFeel()))
                    if (const auto* descriptor = PlayerComponentCatalog::find (placement.id))
                        if (const auto target = skinRenderTargetFromName (descriptor->defaultRendererTarget))
                            adapter->configureListContentClip (*list, *target);
            placement.component->setVisible (placement.visible);
        }
        for (const auto& [id, viewport] : value.scrollViewports)
        {
            juce::ignoreUnused (id);
            static_cast<SkinScrollViewport*> (viewport.get())->watchNestedViewports();
        }
        value.root->toFront (false);
        for (const auto& group : value.contentGroups)
        {
            group.component->setBounds (group.finalBounds);
            group.component->setAlpha (1.0f);
        }
        for (const auto& [key, group] : value.overlayGroups)
        {
            scene->addAndMakeVisible (*group);
            group->setBounds (value.overlayBounds.at (key));
            group->toFront (false);
        }
        return true;
    }
    catch (...)
    {
        report.addError ("RUNTIME007", "layout", {},
                         "The resolved component tree could not be committed atomically.");
        return false;
    }
}

bool SkinLayoutHost::apply (SkinLayoutEntry entry,
                            juce::Rectangle<int> bounds,
                            float scaleFactor,
                            SkinValidationReport& report,
                            std::optional<WorkspaceMode> workspace, SkinLayoutState state, std::shared_ptr<SkinSession> session)
{
    if (! session) session = manager.activeSession();
    const auto skin = session != nullptr ? session->compiledSkin() : nullptr;
    if (skin == nullptr || ! skin->layouts.contains (entry))
    {
        report.addError ("RUNTIME007", "layout", {},
                         "The active skin does not provide the requested layout.");
        return false;
    }

    const auto& definition = skin->layouts.at (entry);
    for (const auto& id : definition.contentSizedLists)
        if (auto* list = dynamic_cast<juce::ListBox*> (bindings.find (id)); list && list->getListBoxModel())
            state.listRowCounts[id] = list->getListBoxModel()->getNumRows();
    if (runtime != nullptr && ! contentMotionRequested && runtime->session == session
        && runtime->entry == entry && runtime->bounds == bounds && juce::approximatelyEqual (runtime->scaleFactor, scaleFactor)
        && runtime->workspace == workspace && runtime->state == state)
        return true;

    auto resolved = SkinLayoutEngine::resolve (
        definition, bounds.toFloat(), scaleFactor, report, workspace, skin.get(), state);
    if (! resolved) return false;
    captureOriginalStates();

    std::map<juce::String, juce::Point<int>> scrollOffsets;
    if (runtime) scrollOffsets = runtime->scrollOffsets();
    std::unique_ptr<Runtime> prepared;
    try
    {
        prepared = std::make_unique<Runtime> (
            session, bindings, std::move (*resolved), entry, bounds,
            scaleFactor, std::move (scrollOffsets));
        prepared->workspace = workspace;
        prepared->state = state;
        if (! prepared->prepare (report)) return false;
    }
    catch (...)
    {
        report.addError ("RUNTIME007", "layout", {},
                         "The resolved component tree could not be prepared safely.");
        return false;
    }

    std::vector<juce::Component*> parents;
    for (const auto& placement : prepared->placements)
        if (const auto found = originalStates.find (placement.component);
            found != originalStates.end())
            parents.push_back (found->second.parent);
    prepared->hostParent = commonAncestor (parents);
    if (prepared->hostParent == nullptr)
    {
        report.addError ("COMPONENT007", "layout", {},
                         "All components in a layout must share a component-tree ancestor.");
        return false;
    }

    const juce::Component::SafePointer<juce::Component> focused (
        scene->isParentOf (juce::Component::getCurrentlyFocusedComponent())
            ? juce::Component::getCurrentlyFocusedComponent() : nullptr);
    const auto restoreFocus = [&]
    {
        if (focused != nullptr && scene->isParentOf (focused.getComponent())
            && focused->isShowing() && focused->isEnabled())
            focused->grabKeyboardFocus();
    };
    motion->stage (runtime.get(), *prepared, contentMotionRequested);
    contentMotionRequested = false;
    auto previous = std::move (runtime);
    if (previous) detachRuntime (*previous);
    if (attachRuntime (*prepared, report))
    {
        if (! previous || previous->entry != entry || previous->session != session)
            scene->workspaceEntry = session->beginWorkspaceEntry();
        runtime = std::move (prepared);
        motion->commit (*runtime);
        restoreFocus();
        return true;
    }

    motion->reset();
    motion->setSession (previous ? previous->session : nullptr);
    detachRuntime (*prepared);
    if (previous != nullptr)
    {
        SkinValidationReport rollbackReport;
        if (attachRuntime (*previous, rollbackReport))
            runtime = std::move (previous);
        else
        {
            restoreOriginalStates();
            if (scene->getParentComponent() != nullptr)
                scene->getParentComponent()->removeChildComponent (scene.get());
        }
    }
    else
    {
        restoreOriginalStates();
        if (scene->getParentComponent() != nullptr)
            scene->getParentComponent()->removeChildComponent (scene.get());
    }
    restoreFocus();
    return false;
}

std::unique_ptr<juce::ComponentTraverser> SkinLayoutHost::createKeyboardFocusTraverser() const
{
    return scene->createKeyboardFocusTraverser();
}

juce::String SkinLayoutHost::ancillaryStyleFor (SkinRenderTarget target) const
{
    if (runtime == nullptr) return {};
    const auto& styles = runtime->layout.ancillaryStyles;
    const auto found = styles.find (skinRenderTargetName (target));
    return found != styles.end() ? found->second : juce::String{};
}

void SkinLayoutHost::animateNextContentChange()
{
    if (contentMotionRequested || (runtime && runtime->entry == SkinLayoutEntry::settings
        && runtime->state.settingsSection == SettingsSection::sources)) return;
    contentMotionRequested = true;
    if (runtime != nullptr) motion->pendingPage = motion->captureContent (*runtime);
}

void SkinLayoutHost::setTransientOpacity (juce::Component& component, float opacity) const
{
    if (! runtime) return;
    const auto& placements = runtime->placements;
    const auto found = std::ranges::find (placements, &component, &Runtime::Placement::component);
    if (found != placements.end()) component.setAlpha (found->alpha * opacity);
}

void SkinLayoutHost::layoutNotification (NotificationLabel& label, juce::Component& close, const JuceSkinAdapter& skin)
{
    if (! runtime) return;
    if (! label.isVisible()) return runtime->reserveNotificationSpace ({});
    auto& layer = *label.getParentComponent();
    const auto& notice = *runtime->layout.component ("app.status");
    const auto original = notice.bounds.getSmallestIntegerContainer();
    const juce::Point<int> base { original.getWidth(), original.getHeight() };
    auto limit = base;
    const auto action = close.isVisible() ? label.getLocalArea (&close, close.getLocalBounds()) : juce::Rectangle<int> {};
    const bool inside = label.getLocalBounds().intersects (action);
    label.setBorderSize ({ 0, 0, 0, inside ? label.getWidth() - action.getX() : 0 });

    // Centring on the pixel grid can shift the notice by half a pixel.
    const auto offsetX = original.toFloat().getCentreX() - runtime->bounds.toFloat().getCentreX();
    const bool topOverlay = runtime->entry != SkinLayoutEntry::mini && notice.zIndex > 0
        && offsetX >= -0.5f && original.getCentreY() < runtime->bounds.getCentreY()
        && (! close.isVisible() || inside);
    const bool centred = topOverlay && offsetX <= 0.5f;
    const auto anchor = centred ? runtime->notificationAnchor (original) : original;
    const auto shift = centred ? anchor.getY() - runtime->bounds.getY()
                                     - runtime->root->getLocalArea (&layer, layer.getLocalBounds()).getY() : 0;
    if (topOverlay)
    {
        if (offsetX > 0.5f)
        {
            const auto expansion = juce::jlimit (1.f, 4.f, skin.metricTokenFor (
                label, SkinRenderTarget::label, "metrics.notice.maxWidthRatio", 4.f / 3.f));
            limit.x = std::max (base.x, std::min (static_cast<int> (static_cast<float> (base.x) * expansion), layer.getRight()));
        }
        limit.y = std::max (base.y, layer.getParentHeight() - layer.getY() - shift);
    }
    // Keep the skin's minimum panel heights. Longer messages scroll within the remaining space.
    if (centred)
        for (const auto& area : runtime->contentAreas)
        {
            const auto available = area.slot.getY() + area.bounds.getHeight() - area.minimumHeight - anchor.getY();
            if (available >= base.y && anchor.withHeight (limit.y).intersects (area.slot))
                limit.y = std::min (limit.y, available);
        }
    const auto size = label.fit (skin, base, limit);
    runtime->reserveNotificationSpace (centred ? anchor.withHeight (size.y) : juce::Rectangle<int>());
    const auto centreOffset = shift + size.y / 2 - layer.getHeight() / 2;
    layer.setBounds (layer.getRight() - size.x, layer.getY() + shift, size.x, size.y);
    label.setBounds (layer.getLocalBounds());
    if (inside && centreOffset != 0)
    {
        auto* button = close.getParentComponent();
        button->setTopLeftPosition (button->getX(), button->getY() + centreOffset);
    }
}

bool SkinLayoutHost::inspectorOpensOnLeft() const
{
    return runtime && runtime->layout.inspectorOpensOnLeft;
}

const juce::Component* SkinLayoutHost::queueDrawer() const
{
    if (runtime != nullptr)
        if (const auto drawer = runtime->overlayGroups.find ("queue"); drawer != runtime->overlayGroups.end())
            return drawer->second;
    return nullptr;
}

juce::Component* SkinLayoutHost::effectPopover() const
{
    if (runtime)
        if (const auto found = runtime->overlayGroups.find (effectPopoverKey); found != runtime->overlayGroups.end())
            return found->second;
    return nullptr;
}

void SkinLayoutHost::positionEffectPopover (juce::Rectangle<int> anchor)
{
    auto* browser = effectPopover();
    if (! browser) return;
    const auto metric = [this] (const char* name, int fallback)
    {
        const auto* value = runtime->session->compiledSkin()->tokens.find<double> (name);
        return value ? juce::roundToInt (std::clamp (*value, 0.0, 48.0)) : fallback;
    };
    const auto gap = metric ("metrics.effectPopover.gap", 5);
    const auto inset = metric ("metrics.effectPopover.windowInset", 8);
    const auto available = scene->getLocalBounds().reduced (
        std::clamp ((scene->getWidth() - browser->getWidth()) / 2, 0, inset),
        std::clamp ((scene->getHeight() - browser->getHeight()) / 2, 0, inset));
    auto bounds = browser->getLocalBounds().withPosition (anchor.getX(), anchor.getBottom() + gap);
    if (bounds.getRight() > available.getRight()) bounds.setX (anchor.getRight() - bounds.getWidth());
    const auto above = anchor.getY() - bounds.getHeight() - gap;
    if (bounds.getBottom() > available.getBottom() && above >= available.getY()) bounds.setY (above);
    bounds = bounds.constrainedWithin (available);
    runtime->overlayBounds.at (effectPopoverKey) = bounds;
    browser->setBounds (bounds);
    motion->syncOcclusion();
}

PluginEditorOcclusion* SkinLayoutHost::occludingOverlay() const
{
    return &motion->occluder;
}

void SkinLayoutHost::clear()
{
    motion->reset();
    motion->setSession ({});
    if (runtime) detachRuntime (*runtime);
    restoreOriginalStates();
    runtime.reset();
    if (scene != nullptr && scene->getParentComponent() != nullptr)
        scene->getParentComponent()->removeChildComponent (scene.get());
}

void SkinLayoutHost::revealComponent (juce::Component& component)
{
    if (scene->isParentOf (&component) && component.isShowing())
        SkinScrollViewport::revealInViewports (component);
}

bool SkinLayoutHost::isAnimationDriveActive() const noexcept
{
    return motion->isRunning() || (runtime != nullptr && runtime->isAnimationDriveActive());
}

void SkinLayoutHost::animateContentReplacement (juce::Component& outgoing, const std::function<void()>& replace)
{
    motion->replaceContent (outgoing, replace);
}

void SkinLayoutHost::finishAnimations()
{
    motion->finish (runtime.get());
    contentMotionRequested = false;
}

void SkinLayoutHost::refreshAppearance()
{
    finishAnimations();
    if (runtime != nullptr) runtime->refreshAppearance();
}

juce::Colour SkinLayoutHost::resolveBackdrop (SkinSession& session, const juce::String& rootStyle,
                                             juce::Rectangle<float> bounds, float scaleFactor)
{
    auto backdrop = juce::Colours::black;
    const auto skin = session.compiledSkin();
    if (const auto* colour = skin->tokens.find<juce::Colour> ("colors.background"))
        backdrop = colour->withAlpha (1.0f);
    if (const auto* style = skin->resolveStyle (SkinRenderTarget::surface, rootStyle))
    {
        SkinRenderContext context;
        session.applyAppearance (context);
        context.bounds = context.contentBounds = bounds;
        context.scaleFactor = scaleFactor;
        juce::Image sample (juce::Image::ARGB, 1, 1, true);
        juce::Graphics graphics (sample);
        graphics.addTransform (juce::AffineTransform::scale (
            1.0f / juce::jmax (1.f, bounds.getWidth()),
            1.0f / juce::jmax (1.f, bounds.getHeight())));
        SkinRenderer (style->assets).draw (graphics, style->renderer, context, false, session);
        backdrop = backdrop.overlaidWith (sample.getPixelAt (0, 0)).withAlpha (1.0f);
    }
    return backdrop;
}

juce::Colour SkinLayoutHost::backgroundColour() const
{
    if (runtime != nullptr) return runtime->backdrop;
    if (const auto session = manager.activeSession())
        if (const auto* colour = session->compiledSkin()->tokens.find<juce::Colour> ("colors.background"))
            return colour->withAlpha (1.0f);
    return juce::Colours::black;
}
