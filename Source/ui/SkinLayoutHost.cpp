#include "SkinLayoutHost.h"

#include "JuceSkinAdapter.h"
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
struct WorkspaceEntryState
{
    bool consume (const juce::String& animationKey)
    {
        return consumedAnimationKeys.insert (animationKey).second;
    }

    std::set<juce::String> consumedAnimationKeys;
};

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

class LayoutViewport final : public juce::Viewport,
                             private juce::FocusChangeListener
{
public:
    explicit LayoutViewport (const juce::String& name)
        : juce::Viewport (name), wheelListener (*this)
    {
        setWantsKeyboardFocus (false);
        setInterceptsMouseClicks (true, true);
        juce::Desktop::getInstance().addFocusChangeListener (this);
        juce::Desktop::getInstance().addGlobalMouseListener (&wheelListener);
    }

    ~LayoutViewport() override
    {
        juce::Desktop::getInstance().removeGlobalMouseListener (&wheelListener);
        juce::Desktop::getInstance().removeFocusChangeListener (this);
    }

    static void revealInViewports (juce::Component& component)
    {
        // Inner viewports move first so outer viewports see the updated position.
        for (auto* ancestor = component.getParentComponent(); ancestor != nullptr;
             ancestor = ancestor->getParentComponent())
            if (auto* viewport = dynamic_cast<LayoutViewport*> (ancestor))
                viewport->reveal (component);
    }

    void watchNestedViewports()
    {
        wheelListener.clear();
        if (auto* content = getViewedComponent()) wheelListener.observe (*content);
    }

private:
    class NestedWheelListener final : public juce::MouseListener,
                                      private juce::ComponentListener
    {
    public:
        explicit NestedWheelListener (LayoutViewport& viewport) : owner (viewport) {}
        ~NestedWheelListener() override { clear(); }
        void clear()
        {
            for (const auto& observed : contents)
                if (observed.component != nullptr) observed.component->removeComponentListener (this);
            contents.clear();
        }
        void observe (juce::Component& component)
        {
            if (auto* viewport = dynamic_cast<juce::Viewport*> (&component))
                if (auto* content = viewport->getViewedComponent())
                {
                    contents.push_back ({ content, -1 });
                    content->addComponentListener (this);
                }
            for (auto* child : component.getChildren()) observe (*child);
        }
        bool movedDuringWheel (const juce::Viewport& viewport) const
        {
            // Global listeners run after the target. A wheel event that moved the
            // inner viewport to its limit must not also move the outer page.
            for (const auto& observed : contents)
                if (observed.component == viewport.getViewedComponent())
                    return observed.wheel == juce::Desktop::getInstance().getMouseWheelMoveCounter();
            return false;
        }
        void mouseWheelMove (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
        {
            owner.forwardWheelAtBoundary (event, wheel);
        }
    private:
        void componentMovedOrResized (juce::Component& component, bool moved, bool) override
        {
            if (moved)
                for (auto& observed : contents)
                    if (observed.component == &component)
                        observed.wheel = juce::Desktop::getInstance().getMouseWheelMoveCounter();
        }
        struct ObservedContent
        {
            juce::Component::SafePointer<juce::Component> component;
            int wheel;
        };
        LayoutViewport& owner;
        std::vector<ObservedContent> contents;
    };

    static juce::Point<int> wheelDirection (juce::Viewport& viewport,
                                           const juce::MouseEvent& event,
                                           const juce::MouseWheelDetails& wheel)
    {
        const auto horizontal = viewport.getHorizontalScrollBar().isVisible();
        const auto vertical = viewport.getVerticalScrollBar().isVisible();
        const auto direction = [] (float delta) { return delta > 0.0f ? -1 : delta < 0.0f ? 1 : 0; };
        if (horizontal && vertical && wheel.deltaX != 0.0f && wheel.deltaY != 0.0f)
            return { direction (wheel.deltaX), direction (wheel.deltaY) };
        if (horizontal && (wheel.deltaX != 0.0f || event.mods.isShiftDown() || ! vertical))
            return { direction (wheel.deltaX != 0.0f ? wheel.deltaX : wheel.deltaY), 0 };
        return { 0, vertical ? direction (wheel.deltaY) : 0 };
    }

    static bool canMove (const juce::Viewport& viewport, juce::Point<int> direction)
    {
        const auto* content = viewport.getViewedComponent();
        if (content == nullptr) return false;
        const auto view = viewport.getViewArea();
        return (direction.x < 0 && view.getX() > 0)
            || (direction.x > 0 && view.getRight() < content->getWidth())
            || (direction.y < 0 && view.getY() > 0)
            || (direction.y > 0 && view.getBottom() < content->getHeight());
    }

    void forwardWheelAtBoundary (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
    {
        if (! isShowing() || event.eventComponent == nullptr
            || event.eventComponent->isCurrentlyBlockedByAnotherModalComponent()
            || ! isParentOf (event.eventComponent)
            || event.mods.isAltDown() || event.mods.isCtrlDown() || event.mods.isCommandDown()) return;
        auto* nested = event.eventComponent;
        while (nested != nullptr && dynamic_cast<juce::Viewport*> (nested) == nullptr)
            nested = nested->getParentComponent();
        if (nested == nullptr || nested == this) return;
        auto* page = nested->getParentComponent();
        while (page != nullptr && dynamic_cast<LayoutViewport*> (page) == nullptr)
            page = page->getParentComponent();
        if (page != this) return;

        // Native viewports consume wheel events at their limits. Route only that
        // blocked case; ordinary bubbling and a child's remaining range stay native.
        bool blocked = false;
        for (auto* current = nested; current != this; current = current->getParentComponent())
            if (auto* viewport = dynamic_cast<juce::Viewport*> (current))
            {
                const auto direction = wheelDirection (*viewport, event, wheel);
                if (direction.isOrigin()) continue;
                if (wheelListener.movedDuringWheel (*viewport)) return;
                if (canMove (*viewport, direction)) return;
                blocked = true;
                break;
            }
        if (! blocked) return;
        for (juce::Component* current = this; current != nullptr; current = current->getParentComponent())
            if (auto* viewport = dynamic_cast<juce::Viewport*> (current))
                if (canMove (*viewport, wheelDirection (*viewport, event, wheel)))
                {
                    viewport->mouseWheelMove (event.getEventRelativeTo (viewport), wheel);
                    return;
                }
    }

    NestedWheelListener wheelListener;

    void globalFocusChanged (juce::Component* focused) override
    {
        if (focused == nullptr || ! isShowing() || ! isParentOf (focused)) return;
        auto* nearest = focused->getParentComponent();
        while (nearest != nullptr && dynamic_cast<LayoutViewport*> (nearest) == nullptr)
            nearest = nearest->getParentComponent();
        if (nearest != this) return;

        revealInViewports (*focused);
    }

    void reveal (juce::Component& focused)
    {
        const auto* content = getViewedComponent();
        if (content == nullptr) return;
        const auto target = content->getLocalArea (&focused, focused.getLocalBounds());
        const auto view = getViewArea();
        const auto offset = [] (int start, int size, int viewStart, int viewSize)
        {
            if (start < viewStart || size > viewSize) return start;
            if (start + size > viewStart + viewSize) return start + size - viewSize;
            return viewStart;
        };
        setViewPosition (offset (target.getX(), target.getWidth(), view.getX(), view.getWidth()),
                         offset (target.getY(), target.getHeight(), view.getY(), view.getHeight()));
    }
};

class LayoutFocusTraverser final : public juce::KeyboardFocusTraverser
{
public:
    std::vector<juce::Component*> getAllComponents (juce::Component* parent) override
    {
        auto components = juce::KeyboardFocusTraverser::getAllComponents (parent);
        const auto order = [parent] (const juce::Component* component)
        {
            for (auto* current = component; current != nullptr && current != parent;
                 current = current->getParentComponent())
                if (current->getProperties().contains (SkinComponentBindings::componentIdProperty))
                {
                    const auto declared = current->getExplicitFocusOrder();
                    return declared > 0 ? declared : std::numeric_limits<int>::max();
                }
            return std::numeric_limits<int>::max();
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
        const auto components = getAllComponents (current->findKeyboardFocusContainer());
        const auto found = std::find (components.begin(), components.end(), current);
        return found != components.end() && std::next (found) != components.end()
                   ? *std::next (found) : nullptr;
    }

    juce::Component* getPreviousComponent (juce::Component* current) override
    {
        const auto components = getAllComponents (current->findKeyboardFocusContainer());
        const auto found = std::find (components.begin(), components.end(), current);
        return found != components.end() && found != components.begin()
                   ? *std::prev (found) : nullptr;
    }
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
                std::shared_ptr<WorkspaceEntryState> workspaceEntryStateToUse,
                juce::Button* selectedSource)
        : session (std::move (sessionToUse)),
          style (&styleToUse),
          scaleFactor (scaleFactorToUse),
          animationKey (std::move (animationKeyToUse)),
          renderer (styleToUse.assets),
          workspaceEntryState (std::move (workspaceEntryStateToUse))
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
        if (! workspaceEntryChecked)
        {
            workspaceEntryChecked = true;
            if (workspaceEntryState != nullptr
                && workspaceEntryState->consume (animationKey))
            {
                context.entryTrigger = SkinAnimationTrigger::workspaceEnter;
                context.entrySequence = 1;
            }
        }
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
    std::shared_ptr<WorkspaceEntryState> workspaceEntryState;
    bool workspaceEntryChecked = false;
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

bool isTextControl (const juce::Component* component)
{
    return dynamic_cast<const juce::Label*> (component) != nullptr
        || dynamic_cast<const juce::Button*> (component) != nullptr
        || dynamic_cast<const juce::ComboBox*> (component) != nullptr
        || dynamic_cast<const juce::TextEditor*> (component) != nullptr;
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
    SkinSceneComponent()
    {
        setName ("Declarative skin scene");
        setInterceptsMouseClicks (false, true);
    }

    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override
    {
        return std::make_unique<LayoutFocusTraverser>();
    }
};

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
        bool individualFade = false;
    };

    Runtime (std::shared_ptr<SkinSession> sessionToUse,
             SkinComponentBindings& bindingsToUse,
             SkinResolvedLayout layoutToUse,
             SkinLayoutEntry entryToUse,
             juce::Rectangle<int> boundsToUse,
             float scaleFactorToUse,
             std::map<juce::String, juce::Point<int>> previousScrollOffsets,
             std::shared_ptr<WorkspaceEntryState> workspaceEntryStateToUse)
        : session (std::move (sessionToUse)),
          bindings (bindingsToUse),
          layout (std::move (layoutToUse)),
          entry (entryToUse),
          bounds (boundsToUse),
          scaleFactor (scaleFactorToUse),
          savedScrollOffsets (std::move (previousScrollOffsets)),
          workspaceEntryState (std::move (workspaceEntryStateToUse)),
          root (std::make_unique<LayoutLayer>())
    {
        root->setBounds (0, 0, bounds.getWidth(), bounds.getHeight());
    }

    void refreshAppearance()
    {
        backdrop = juce::Colours::black;
        const auto skin = session->compiledSkin();
        if (const auto* colour = skin->tokens.find<juce::Colour> ("colors.background"))
            backdrop = colour->withAlpha (1.0f);
        if (const auto* style = skin->resolveStyle (SkinRenderTarget::surface, layout.root.style))
        {
            SkinRenderContext context;
            session->applyAppearance (context);
            context.bounds = context.contentBounds = root->getLocalBounds().toFloat();
            context.scaleFactor = scaleFactor;
            juce::Image sample (juce::Image::ARGB, 1, 1, true);
            juce::Graphics graphics (sample);
            graphics.addTransform (juce::AffineTransform::scale (
                1.0f / static_cast<float> (juce::jmax (1, root->getWidth())),
                1.0f / static_cast<float> (juce::jmax (1, root->getHeight()))));
            SkinRenderer (style->assets).draw (graphics, style->renderer, context, false, *session);
            backdrop = backdrop.overlaidWith (sample.getPixelAt (0, 0)).withAlpha (1.0f);
        }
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
        if (session == nullptr || session->compiledSkin() == nullptr)
        {
            report.addError ("RUNTIME007", {}, {},
                             "Active skin session is unavailable for layout.");
            return false;
        }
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
        if (containsControl (*container, "effects.chain")) return {};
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
    std::shared_ptr<WorkspaceEntryState> workspaceEntryState;
    std::unique_ptr<LayoutLayer> root;
    std::vector<std::unique_ptr<juce::Component>> layers;
    std::map<juce::String, std::unique_ptr<juce::Viewport>> scrollViewports;
    std::map<juce::String, std::unique_ptr<juce::Component>> scrollContents;
    std::vector<Placement> placements;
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
    static bool containsControl (const SkinResolvedNode& node, const juce::String& id)
    {
        return node.componentId == id || std::any_of (node.children.begin(), node.children.end(),
            [&id] (const auto& child) { return containsControl (child, id); });
    }
    static ContentTraits contentTraits (const SkinResolvedNode& node)
    {
        const auto& id = node.componentId;
        ContentTraits result;
        result.nativeEditor = id == "effects.chain";
        result.content = result.nativeEditor || id == "artwork.cover" || id == "lyrics.view"
            || id == "library.grid" || id == "library.tracks" || id == "output.stage"
            || (id.startsWith ("settings.") && id != "settings.open" && ! id.startsWith ("settings.section."));
        result.chrome = id.startsWith ("transport.") || id.startsWith ("workspace.")
            || id.startsWith ("settings.section.") || id.startsWith ("app.brand.") || id == "app.deviceStatus"
            || id == "player.fullscreen" || id == "player.mini" || id == "player.restore" || id == "player.appearance"
            || id == "player.open" || id == "settings.open" || id == "library.open" || id.startsWith ("library.browse");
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
            animationKey, workspaceEntryState, selectedSource);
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
        const auto& properties = component->getProperties();
        const auto identity = properties.contains (SkinComponentBindings::motionIdentityProperty)
            ? "semantic:" + properties[SkinComponentBindings::motionIdentityProperty].toString()
            : "component:" + node.componentId;
        placements.push_back ({ node.componentId, identity + "|" + targetName, component, wrapperPointer,
                                node.style, node.presentation,
                                juce::jlimit (0.0f, 1.0f, alpha), scaleFactor,
                                node.focusOrder, visible,
                                isTextControl (component) || dynamic_cast<juce::Slider*> (component) != nullptr
                                    || *target == SkinRenderTarget::artwork });
    }

    void addScroll (const SkinResolvedNode& node,
                    juce::Component& parent,
                    juce::Point<float> parentOrigin,
                    bool visible,
                    float alpha,
                    SkinValidationReport& report)
    {
        if (node.children.empty()) return;
        auto viewport = std::make_unique<LayoutViewport> (node.nodeId);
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
            if (containsControl (node, "queue.table")) overlayKey = "queue";
            else if (containsControl (node, "effects.browser.list")) overlayKey = "effects";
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
    class Snapshot final : public juce::Component
    {
    public:
        explicit Snapshot (juce::Image value, bool blocksPointer = false) : image (std::move (value))
        { setInterceptsMouseClicks (blocksPointer, false); }
        void paint (juce::Graphics& g) override { g.drawImage (image, getLocalBounds().toFloat()); }
        juce::Image image;
    };
    struct Drawer
    {
        juce::Component::SafePointer<juce::Component> live;
        std::unique_ptr<Snapshot> exit;
        juce::Image image;
        juce::Rectangle<int> position, occlusion;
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
        juce::String sourceId;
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
        juce::String sourceId;
    };
    explicit MotionState (juce::Component& owner) : scene (owner)
    {
        scene.addChildComponent (occluder);
    }
    ~MotionState() { reset(); }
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
        const juce::Component::SafePointer<juce::Component> focused (juce::Component::getCurrentlyFocusedComponent());
        std::stable_sort (controlFades.begin(), controlFades.end(), [] (const auto& a, const auto& b)
        {
            if (a.parent.getComponent() != b.parent.getComponent())
                return std::less<juce::Component*> {} (a.parent.getComponent(), b.parent.getComponent());
            return a.siblingIndex < b.siblingIndex;
        });
        for (auto& flight : controlFades)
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
        controlFades.clear();
        fadeStarts.clear();
        fadeOutgoingIds.clear();
        fadeExits.clear();
    }
    void stageControlFade (Runtime& previous, const Runtime& next, bool transportOnly, bool changed)
    {
        const auto previousArea = previous.transportBounds();
        const auto nextArea = next.transportBounds();
        const auto inTransport = [] (const Runtime& tree, const Runtime::Placement& placement, juce::Rectangle<int> area)
        {
            const auto* node = tree.layout.component (placement.id);
            return node != nullptr && area.contains (node->bounds.getSmallestIntegerContainer()
                .translated (-tree.bounds.getX(), -tree.bounds.getY()));
        };
        const auto eligible = [&] (const Runtime& tree, const Runtime::Placement& placement, juce::Rectangle<int> area)
        {
            const auto* node = tree.layout.component (placement.id);
            if (node == nullptr || node->bounds.isEmpty() || ! placement.visible || placement.alpha <= 0.0f
                || placement.id == "effects.chain") return false;
            // Composite content reflows within its final bounds and uses the page
            // crossfade, preserving meter scales, table cells and internal text.
            if (! placement.individualFade && ! inTransport (tree, placement, area)) return false;
            if (transportOnly && ! area.contains (node->bounds.getSmallestIntegerContainer()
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
            old[id] = { exit.fromAlpha, exit.sourceId };
        }
        for (const auto& placement : previous.placements)
        {
            if (! eligible (previous, placement, previousArea)) continue;
            const auto bounds = scene.getLocalArea (placement.wrapper, placement.wrapper->getLocalBounds()).toFloat();
            const auto alpha = placement.wrapper->getAlpha();
            const auto identity = identityFor (previous, placement);
            old[identity] = { alpha, placement.id };
            if (! targets.contains (identity) && alpha > 0.0f)
            {
                auto image = placement.wrapper->createComponentSnapshot (placement.wrapper->getLocalBounds(), true,
                    UiMotionImage::snapshotScale (*placement.wrapper, placement.wrapper->getLocalBounds()));
                auto ghost = std::make_unique<Snapshot> (std::move (image));
                ghost->setBounds (bounds.getSmallestIntegerContainer());
                ghost->setAlpha (alpha);
                exits.insert_or_assign (identity, FadeExit { std::move (ghost), alpha, placement.id });
            }
        }
        controlFadeDuration = ! changed && controlFadeAnimation.isRunning() ? controlFadeAnimation.remainingMilliseconds()
            : duration (transportOnly ? "durations.transportChange" : "durations.layoutMorph", 240);
        finishControlFade();
        fadeTransportOnly = transportOnly;
        if (controlFadeDuration <= 0) return;
        for (const auto& [id, placement] : targets)
        {
            if (const auto found = old.find (id); found != old.end())
            {
                if (found->second.alpha < 1.0f)
                {
                    fadeStarts.emplace (placement->id, found->second);
                    fadeOutgoingIds.insert (found->second.sourceId);
                }
            }
            else
                fadeStarts.emplace (placement->id, FadeStart { 0.0f, {} });
            exits.erase (id);
        }
        for (const auto& [id, exit] : exits)
        {
            juce::ignoreUnused (id);
            fadeOutgoingIds.insert (exit.sourceId);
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
    std::unique_ptr<Snapshot> captureContent (const Runtime& current,
                                             const std::set<juce::String>* selectedGroups = nullptr)
    {
        if (reduced() || duration ("durations.pageChange", 180) <= 0) return {};
        juce::Rectangle<int> area;
        for (const auto& group : current.contentGroups)
            if (! group.nativeEditor && (selectedGroups == nullptr || selectedGroups->contains (group.id)))
                area = area.getUnion (scene.getLocalArea (group.component, group.component->getLocalBounds()));
        if (pageGhost != nullptr && selectedGroups == nullptr) area = area.getUnion (pageGhost->getBounds());
        for (const auto& [key, group] : current.overlayGroups)
        {
            juce::ignoreUnused (key);
            if (! key.startsWith ("controls:") && area.intersects (group->getBounds())) area.setRight (juce::jmax (area.getX(), group->getX()));
        }
        area = area.getIntersection (scene.getLocalBounds());
        if (area.isEmpty()) return {};
        std::vector<juce::Component*> hidden;
        for (const auto& placement : current.placements)
            if (fadeOutgoingIds.contains (placement.id) && placement.wrapper->isVisible())
            {
                hidden.push_back (placement.wrapper);
                placement.wrapper->setVisible (false);
            }
        const auto scale = UiMotionImage::snapshotScale (scene, area);
        juce::Image image (juce::Image::ARGB,
            juce::jmax (1, juce::roundToInt (static_cast<float> (area.getWidth()) * scale)),
            juce::jmax (1, juce::roundToInt (static_cast<float> (area.getHeight()) * scale)), true);
        juce::Graphics graphics (image);
        graphics.addTransform (juce::AffineTransform::scale (
            static_cast<float> (image.getWidth()) / static_cast<float> (area.getWidth()),
            static_cast<float> (image.getHeight()) / static_cast<float> (area.getHeight())));
        graphics.setOrigin (-area.getPosition());
        const auto paintGroup = [&] (juce::Component& component)
        {
            const auto position = scene.getLocalArea (&component, component.getLocalBounds());
            auto clip = position.getIntersection (area);
            auto alpha = 1.0f;
            for (auto* ancestor = &component; ancestor != &scene && ancestor != nullptr;
                 ancestor = ancestor->getParentComponent())
            {
                if (! ancestor->isVisible()) return;
                alpha *= ancestor->getAlpha();
                clip = clip.getIntersection (scene.getLocalArea (ancestor, ancestor->getLocalBounds()));
            }
            if (clip.isEmpty() || alpha <= 0.0f) return;
            const juce::Graphics::ScopedSaveState save (graphics);
            graphics.reduceClipRegion (clip);
            graphics.setOrigin (position.getPosition());
            graphics.beginTransparencyLayer (alpha);
            component.paintEntireComponent (graphics, true);
            graphics.endTransparencyLayer();
        };
        // Capture eligible groups directly so a reversing page ghost can expand
        // the image bounds while native editors remain outside the paint pass.
        for (const auto& group : current.contentGroups)
            if (! group.nativeEditor && (selectedGroups == nullptr || selectedGroups->contains (group.id)))
                paintGroup (*group.component);
        if (pageGhost != nullptr) paintGroup (*pageGhost);
        for (auto* wrapper : hidden) wrapper->setVisible (true);
        if (! image.isValid()) return {};
        auto snapshot = std::make_unique<Snapshot> (std::move (image));
        snapshot->setBounds (area);
        return snapshot;
    }
    void replaceContent (juce::Component& outgoing, const std::function<void()>& replace)
    {
        auto area = scene.getLocalArea (&outgoing, outgoing.getLocalBounds()).getIntersection (scene.getLocalBounds());
        for (const auto& [key, drawer] : drawers)
            if (! key.startsWith ("controls:") && drawer->live != nullptr && area.intersects (drawer->live->getBounds()))
                area.setRight (juce::jmax (area.getX(), drawer->live->getX()));
        if (reduced() || ! outgoing.isShowing() || area.isEmpty() || duration ("durations.pageChange", 180) <= 0)
        { replace(); return; }
        auto image = scene.createComponentSnapshot (area, true, UiMotionImage::snapshotScale (scene, area));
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
        session = next.session;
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
            || previous->state.settingsSection != next.state.settingsSection
            || previous->state.darkAppearance != next.state.darkAppearance
            || previous->state.miniExpanded != next.state.miniExpanded;
        const auto continuingControlFade = controlFadeAnimation.isRunning() && ! contentChanged && ! transportChanged;
        if (pendingPage == nullptr && previous->bounds == next.bounds
            && (contentChanged || transportChanged || continuingControlFade))
            stageControlFade (*previous, next, ! contentChanged && (! controlFadeAnimation.isRunning() || fadeTransportOnly),
                        contentChanged || transportChanged);
        else finishControlFade();
        carry.clear();
        continuingPage = pageAnimation.isRunning() && ! contentChanged;
        for (const auto& group : previous->contentGroups)
            carry[group.id] = group.component->getAlpha();
        pageDuration = continuingPage ? pageAnimation.remainingMilliseconds() : duration ("durations.pageChange", 180);
        if (contentChanged)
        {
            const auto entireContent = requested || previous->entry != next.entry || previous->workspace != next.workspace
                || previous->state.darkAppearance != next.state.darkAppearance;
            selectChangedContent (*previous, next, entireContent);
            auto captured = std::move (pendingPage);
            if (previous->bounds == next.bounds && pageDuration > 0)
            {
                if (captured == nullptr)
                    captured = captureContent (*previous, entireContent ? nullptr : &animatedContentGroups);
            }
            else captured.reset();
            pageAnimation.cancel();
            pageGhost = std::move (captured);
        }
        else pageAnimation.cancel();
        releasePageBuffers();
        flights.clear();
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
            auto& drawer = drawers[key];
            if (drawer == nullptr) drawer = std::make_unique<Drawer>();
            drawer->alpha = group->getAlpha();
            drawer->position = group->getBounds();
            drawer->occlusion = previous->overlayOcclusionBounds.at (key);
            if (! next.overlayGroups.contains (key))
                drawer->image = duration ("durations.panelExit", 140) > 0
                    ? group->createComponentSnapshot (group->getLocalBounds(), true, UiMotionImage::snapshotScale (*group, group->getLocalBounds())) : juce::Image{};
            group->setBufferedToImage (false);
            drawer->live = nullptr;
        }
    }
    void commit (Runtime& next)
    {
        if (pageGhost != nullptr)
        {
            scene.addAndMakeVisible (*pageGhost);
            pageGhost->toFront (false);
        }
        if (animate && (contentChanged || continuingPage))
        {
            for (const auto& group : next.contentGroups)
            {
                if (! animatedContentGroups.contains (group.id)) continue;
                // Keep new content visible beneath the outgoing image, including resized mini views.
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
                if (p >= 1.0f) { pageGhost.reset(); releasePageBuffers(); if (reduced()) pageAnimation.cancel(); }
            }, [this] { pageGhost.reset(); releasePageBuffers(); flights.clear(); });
        }
        commitControlFade (next);
        for (const auto& [key, group] : next.overlayGroups)
        {
            auto& drawer = drawers[key];
            if (drawer == nullptr) drawer = std::make_unique<Drawer>();
            auto* record = drawer.get();
            const auto destination = next.overlayBounds.at (key);
            if (key.startsWith ("controls:"))
            {
                const auto fromAlpha = animate && ! contentChanged ? record->alpha : 1.0f;
                record->live = group;
                record->exit.reset();
                record->image = {};
                group->setBounds (destination);
                UiMotionImage::buffer (*group);
                record->animation.start (fromAlpha, 1.0f,
                    juce::roundToInt (static_cast<float> (duration ("durations.panelEnter", 220)) * (1.0f - fromAlpha)),
                    [this, record] (float alpha)
                    {
                        record->alpha = reduced() ? 1.0f : alpha;
                        if (record->live != nullptr) record->live->setAlpha (record->alpha);
                        if (reduced()) { record->animation.cancel(); if (record->live != nullptr) record->live->setBufferedToImage (false); }
                    }, [record] { if (record->live != nullptr) record->live->setBufferedToImage (false); });
                continue;
            }
            const auto from = animate ? (record->position.isEmpty() ? scene.getWidth() : record->position.getX()) : destination.getX();
            record->live = group;
            record->occlusion = next.overlayOcclusionBounds.at (key);
            if (from != destination.getX()) UiMotionImage::buffer (*group);
            group->setBounds (destination.withX (from));
            group->toFront (false);
            record->exit.reset();
            record->image = {};
            record->position = {};
            const auto milliseconds = animate ? juce::roundToInt (duration ("durations.panelEnter", 220)
                * juce::jmin (1.0, std::abs (from - destination.getX()) / static_cast<double> (destination.getWidth()))) : 0;
            record->animation.start (static_cast<float> (from), static_cast<float> (destination.getX()), milliseconds,
                [this, record, destination] (float x)
                {
                    if (record->live != nullptr) record->live->setBounds (destination.withX (reduced() ? destination.getX() : juce::roundToInt (x)));
                    syncOcclusion();
                    if (reduced())
                    {
                        record->animation.cancel();
                        if (record->live != nullptr) record->live->setBufferedToImage (false);
                    }
                }, [record] { if (record->live != nullptr) record->live->setBufferedToImage (false); });
        }
        for (auto& [key, drawer] : drawers)
        {
            if (next.overlayGroups.contains (key)) continue;
            auto* record = drawer.get();
            record->live = nullptr;
            const auto fade = key.startsWith ("controls:");
            if (! animate || (fade && contentChanged) || ! record->image.isValid()) { record->exit.reset(); record->image = {}; record->position = {}; continue; }
            if (record->exit == nullptr)
            {
                record->exit = std::make_unique<Snapshot> (record->image, true);
                record->exit->setBounds (record->position);
                scene.addAndMakeVisible (*record->exit);
            }
            record->exit->toFront (false);
            if (fade)
            {
                record->animation.start (record->alpha, 0.0f,
                    juce::roundToInt (static_cast<float> (duration ("durations.panelExit", 140)) * record->alpha),
                    [this, record] (float alpha)
                    {
                        record->alpha = reduced() ? 0.0f : alpha;
                        if (record->exit != nullptr) record->exit->setAlpha (record->alpha);
                        if (reduced()) { record->animation.cancel(); record->exit.reset(); record->image = {}; record->position = {}; }
                    }, [record] { record->exit.reset(); record->image = {}; record->position = {}; record->alpha = 0.0f; });
                continue;
            }
            const auto start = record->exit->getX(), end = scene.getWidth();
            const auto milliseconds = juce::roundToInt (duration ("durations.panelExit", 140)
                * juce::jmin (1.0, std::abs (end - start) / static_cast<double> (record->exit->getWidth())));
            record->animation.start (static_cast<float> (start), static_cast<float> (end), milliseconds,
                [this, record, end] (float x)
                {
                    if (record->exit != nullptr) record->exit->setTopLeftPosition (reduced() ? end : juce::roundToInt (x), record->exit->getY());
                    syncOcclusion();
                    if (reduced()) { record->animation.cancel(); record->exit.reset(); record->image = {}; record->position = {}; syncOcclusion(); }
                }, [this, record] { record->exit.reset(); record->image = {}; record->position = {}; syncOcclusion(); });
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
    std::set<juce::String> fadeOutgoingIds;
    std::map<juce::String, FadeStart> fadeStarts;
    std::map<juce::String, FadeExit> fadeExits;
    std::vector<ControlFade> controlFades;
    UiValueAnimation pageAnimation, controlFadeAnimation;
    int controlFadeDuration = 240;
    bool fadeTransportOnly = false;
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
        if (placement.component != nullptr
            && placement.component->getParentComponent() != nullptr)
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
        if (value.hostParent == nullptr)
        {
            report.addError ("COMPONENT007", "layout", {},
                             "Bound components do not share a host parent.");
            return false;
        }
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
            if (placement.component == nullptr || placement.wrapper == nullptr)
                throw std::runtime_error ("invalid component placement");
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
                if (placement.presentation == "rotary")
                    slider->setSliderStyle (
                        juce::Slider::RotaryHorizontalVerticalDrag);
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
            static_cast<LayoutViewport*> (viewport.get())->watchNestedViewports();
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

    if (runtime != nullptr && ! contentMotionRequested && runtime->session == session
        && runtime->entry == entry && runtime->bounds == bounds && juce::approximatelyEqual (runtime->scaleFactor, scaleFactor)
        && runtime->workspace == workspace && runtime->state == state)
        return true;

    auto resolved = SkinLayoutEngine::resolve (
        skin->layouts.at (entry), bounds.toFloat(), scaleFactor, report, workspace, skin.get(), state);
    if (! resolved) return false;
    captureOriginalStates();

    std::map<juce::String, juce::Point<int>> scrollOffsets;
    if (runtime) scrollOffsets = runtime->scrollOffsets();
    auto workspaceEntryState = runtime != nullptr
                                    && runtime->entry == entry
                                    && runtime->session == session
                                 ? runtime->workspaceEntryState
                                 : std::make_shared<WorkspaceEntryState>();
    std::unique_ptr<Runtime> prepared;
    try
    {
        prepared = std::make_unique<Runtime> (
            session, bindings, std::move (*resolved), entry, bounds,
            scaleFactor, std::move (scrollOffsets),
            std::move (workspaceEntryState));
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
        runtime = std::move (prepared);
        motion->commit (*runtime);
        restoreFocus();
        return true;
    }

    motion->reset();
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
    if (contentMotionRequested) return;
    contentMotionRequested = true;
    if (runtime != nullptr) motion->pendingPage = motion->captureContent (*runtime);
}

PluginEditorOcclusion* SkinLayoutHost::occludingOverlay() const
{
    return &motion->occluder;
}

void SkinLayoutHost::clear()
{
    motion->reset();
    if (runtime) detachRuntime (*runtime);
    restoreOriginalStates();
    runtime.reset();
    if (scene != nullptr && scene->getParentComponent() != nullptr)
        scene->getParentComponent()->removeChildComponent (scene.get());
}

void SkinLayoutHost::revealComponent (juce::Component& component)
{
    if (scene->isParentOf (&component) && component.isShowing())
        LayoutViewport::revealInViewports (component);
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

juce::Colour SkinLayoutHost::backgroundColour() const
{
    if (runtime != nullptr) return runtime->backdrop;
    if (const auto session = manager.activeSession())
        if (const auto* colour = session->compiledSkin()->tokens.find<juce::Colour> ("colors.background"))
            return colour->withAlpha (1.0f);
    return juce::Colours::black;
}
