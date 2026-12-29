#include "skin/SkinSession.h"
#include "JuceSkinAdapter.h"
#include "PlaybackMetadataLabel.h"
#include "NotificationLabel.h"
#include "PointerTooltipClient.h"
#include "SkinLayoutHost.h"
#include "SkinTableListBox.h"
#include "UiMotionImage.h"
#include "UiValueAnimation.h"
#include "ScrollBarAutoFade.h"

#include "skin/SkinAssetCache.h"
#include "skin/SkinFontResolver.h"
#include "skin/SkinComponentBindings.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

const juce::Identifier JuceSkinAdapter::styleProperty { "skinStyle" };
const juce::Identifier JuceSkinAdapter::scaleFactorProperty { "skinScaleFactor" };
const juce::Identifier JuceSkinAdapter::presentationProperty { "skinPresentation" };
const juce::Identifier JuceSkinAdapter::focusVisibleProperty { "skinKeyboardFocusVisible" };

class SkinListContentPainter final : public juce::CachedComponentImage
{
public:
    SkinListContentPainter (juce::Component& childToUse, juce::ListBox& ownerToUse,
                            SkinRenderTarget targetToUse)
        : child (childToUse), owner (&ownerToUse), target (targetToUse) {}

    void paint (juce::Graphics& graphics) override
    {
        juce::Graphics::ScopedSaveState state (graphics);
        if (owner != nullptr)
            if (const auto* adapter = dynamic_cast<const JuceSkinAdapter*> (&owner->getLookAndFeel()))
                adapter->clipListContent (graphics, *owner, child, target);
        if (! graphics.isClipEmpty()) child.paintEntireComponent (graphics, false);
    }
    bool invalidateAll() override { return true; }
    bool invalidate (const juce::Rectangle<int>&) override { return true; }
    void releaseResources() override {}

private:
    juce::Component& child;
    juce::Component::SafePointer<juce::ListBox> owner;
    SkinRenderTarget target;
};

class SkinPopupExit final
{
public:
    explicit SkinPopupExit (JuceSkinAdapter& look) : adapter (look) {}
    int duration (bool entering) const
    {
        return adapter.durationFor (adapter.ancillaryProxy, SkinRenderTarget::popupMenu,
            entering ? "durations.popupEnter" : "durations.popupExit", entering ? 120 : 80);
    }

    juce::String easing (bool entering) const
    {
        const auto* session = adapter.bindingFor (adapter.ancillaryProxy, SkinRenderTarget::popupMenu).session;
        return session ? session->motionSetting (entering ? "popupEnterEasing" : "popupExitEasing") : juce::String {};
    }

    float beginOpen (juce::Component& window)
    {
        float from = 0.0f;
        for (const auto& surface : surfaces)
            if (surface->isVisible() && surface->getScreenBounds() == window.getScreenBounds())
                from = juce::jmax (from, surface->getAlpha());
        if (latestWindow != nullptr && latestWindow->isVisible()
            && latestWindow->getScreenBounds() == window.getScreenBounds())
            from = juce::jmax (from, latestWindow->getAlpha());
        surfaces.clear();
        latestWindow = &window;
        return from;
    }

    void close (juce::Component& window, juce::Image frame, float scale)
    {
        if (latestWindow == &window) latestWindow = nullptr;
        else if (latestWindow != nullptr && latestWindow->isShowing()) return;
        std::erase_if (surfaces, [] (const auto& surface) { return ! surface->isVisible(); });
        if (isReduced() || duration (false) == 0) { surfaces.clear(); return; }
        if (frame.isNull() || ! juce::Process::isForegroundProcess() || window.getAlpha() <= 0.0f) return;
        auto pixels = frame.getWidth() * static_cast<double> (frame.getHeight());
        for (const auto& surface : surfaces) pixels += surface->pixels();
        // Nested menus fade together within the same 16 MiB exit-image budget.
        if (pixels > UiMotionImage::maximumPixels) return;
        auto surface = std::make_unique<Surface> ([this] { return isReduced(); });
        surface->show (window, std::move (frame), scale, duration (false), easing (false));
        surfaces.push_back (std::move (surface));
    }

    bool isReduced() const { return adapter.reduceMotionFor (adapter.ancillaryProxy, SkinRenderTarget::popupMenu); }

private:
    class Surface final : public juce::Component
    {
    public:
        explicit Surface (std::function<bool()> reducedToUse) : reduced (std::move (reducedToUse))
        {
            setInterceptsMouseClicks (false, false);
            setWantsKeyboardFocus (false);
            setAccessible (false);
        }
        ~Surface() override { clear(); }
        void show (juce::Component& window, juce::Image frame, float scale, int durationMs, const juce::String& curve)
        {
            image = std::move (frame);
            desktopScale = scale;
            setBounds (window.getBounds());
            setTransform (window.getTransform());
            const auto alpha = window.getAlpha();
            setAlpha (alpha);
            if (auto* parent = window.getParentComponent()) parent->addChildComponent (this);
            else if (window.isOnDesktop())
            {
                setAlwaysOnTop (window.isAlwaysOnTop());
                addToDesktop (juce::ComponentPeer::windowIsTemporary
                              | juce::ComponentPeer::windowIgnoresMouseClicks
                              | juce::ComponentPeer::windowIgnoresKeyPresses);
            }
            else { clear(); return; }
            setVisible (true);
            toBehind (&window);
            fade.setEasing (curve);
            fade.start (alpha, 0.0f, juce::roundToInt (static_cast<float> (durationMs) * alpha),
                [this] (float value)
                {
                    if (reduced() || ! isShowing() || ! juce::Process::isForegroundProcess())
                    { clear(); return; }
                    setAlpha (value);
                }, [this] { clear(); });
        }
        float getDesktopScaleFactor() const override { return desktopScale; }
        void paint (juce::Graphics& graphics) override
        { graphics.drawImage (image, getLocalBounds().toFloat()); }
        double pixels() const { return image.getWidth() * static_cast<double> (image.getHeight()); }

    private:
        void clear()
        {
            fade.cancel();
            setVisible (false);
            removeFromDesktop();
            if (auto* parent = getParentComponent()) parent->removeChildComponent (this);
            image = {};
        }
        std::function<bool()> reduced;
        juce::Image image;
        UiValueAnimation fade;
        float desktopScale = 1.0f;
    };
    JuceSkinAdapter& adapter;
    juce::Component::SafePointer<juce::Component> latestWindow;
    std::vector<std::unique_ptr<Surface>> surfaces;
};

class SkinPopupWindowPainter final : public juce::CachedComponentImage,
                                     private juce::ComponentListener,
                                     private juce::ImageEffectFilter
{
public:
    SkinPopupWindowPainter (juce::Component& windowToUse, const std::shared_ptr<SkinPopupExit>& exitToUse)
        : window (windowToUse), exit (exitToUse)
    {
        window.addComponentListener (this);
        const auto scale = UiMotionImage::pixelScale (window);
        const auto pixels = window.getWidth() * static_cast<double> (window.getHeight()) * scale * scale;
        // The filter retains JUCE's last painted image by reference, with no snapshot on dismissal.
        if (window.getPeer() != nullptr && pixels <= UiMotionImage::maximumPixels)
            window.setComponentEffect (this);
    }
    ~SkinPopupWindowPainter() override
    {
        entrance.cancel();
        if (observing)
        {
            window.removeComponentListener (this);
            if (window.getComponentEffect() == this) window.setComponentEffect (nullptr);
            window.setAlpha (1.0f);
        }
    }
    void paint (juce::Graphics& graphics) override
    {
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&window.getLookAndFeel()))
        {
            const juce::ScopedValueSetter<juce::Graphics*> scope (adapter->popupFrameGraphics, &graphics);
            window.paintEntireComponent (graphics, false);
        }
        else window.paintEntireComponent (graphics, false);
    }
    bool invalidateAll() override { return true; }
    bool invalidate (const juce::Rectangle<int>&) override { return true; }
    // JUCE releases paint resources before notifying visibility listeners on hide.
    void releaseResources() override {}

private:
    void applyEffect (juce::Image& source, juce::Graphics& graphics, float, float alpha) override
    {
        const auto owner = exit.lock();
        if (owner != nullptr && ! owner->isReduced()
            && source.getWidth() * static_cast<double> (source.getHeight()) <= UiMotionImage::maximumPixels)
            lastFrame = source;
        else lastFrame = {};
        graphics.setOpacity (alpha);
        graphics.drawImageAt (source, 0, 0);
    }

    void componentVisibilityChanged (juce::Component&) override
    {
        if (! window.isVisible()) { close(); return; }
        const auto owner = exit.lock();
        if (owner == nullptr || window.getPeer() == nullptr) return;
        showing = true;
        desktopScale = window.getDesktopScaleFactor();
        const auto from = owner->beginOpen (window);
        if (owner->isReduced()) { window.setAlpha (1.0f); return; }
        window.setAlpha (from);
        entrance.setEasing (owner->easing (true));
        entrance.start (from, 1.0f, juce::roundToInt (static_cast<float> (owner->duration (true)) * (1.0f - from)),
            [this] (float alpha)
            {
                const auto currentOwner = exit.lock();
                if (currentOwner == nullptr || currentOwner->isReduced())
                { entrance.cancel(); window.setAlpha (1.0f); window.repaint(); return; }
                window.setAlpha (alpha);
                // Native peer alpha changes do not invalidate JUCE's effect image.
                // Refresh the transparent opening frame throughout the entrance.
                window.repaint();
            });
    }

    void componentBeingDeleted (juce::Component&) override
    {
        close();
        window.removeComponentListener (this);
        if (window.getComponentEffect() == this) window.setComponentEffect (nullptr);
        observing = false;
    }

    void close()
    {
        entrance.cancel();
        if (! std::exchange (showing, false)) return;
        if (const auto owner = exit.lock()) owner->close (window, lastFrame, desktopScale);
        lastFrame = {};
    }

    juce::Component& window;
    std::weak_ptr<SkinPopupExit> exit;
    juce::Image lastFrame;
    UiValueAnimation entrance;
    float desktopScale = 1.0f;
    bool observing = true, showing = false;
};

class SkinPopupItemPainter final : public juce::CachedComponentImage
{
public:
    explicit SkinPopupItemPainter (juce::Component& itemToUse) : item (itemToUse) {}
    void paint (juce::Graphics& graphics) override
    {
        juce::Graphics::ScopedSaveState state (graphics);
        if (auto* menu = item.getParentComponent())
        {
            const auto inset = menu->getLookAndFeel().getPopupMenuBorderSize();
            graphics.reduceClipRegion (item.getLocalArea (menu, menu->getLocalBounds().reduced (inset)));
        }
        if (graphics.isClipEmpty()) return;
        if (auto* adapter = dynamic_cast<JuceSkinAdapter*> (&item.getLookAndFeel()))
        {
            const juce::ScopedValueSetter<juce::Graphics*> scope (adapter->popupFrameGraphics, nullptr);
            item.paintEntireComponent (graphics, false);
        }
        else item.paintEntireComponent (graphics, false);
    }
    bool invalidateAll() override { return true; }
    bool invalidate (const juce::Rectangle<int>&) override { return true; }
    void releaseResources() override {}
private:
    juce::Component& item;
};

namespace
{
class SkinComboBoxLabel final : public juce::Label
{
public:
    SkinComboBoxLabel() { setAlpha (0.0f); }

    void editorShown (juce::TextEditor* editor) override
    {
        setAlpha (1.0f);
        if (const auto* adapter = dynamic_cast<const JuceSkinAdapter*> (&getLookAndFeel()))
            adapter->configureTextEditor (*editor);
        if (auto* parent = getParentComponent()) parent->repaint();
        juce::Label::editorShown (editor);
    }

    void editorAboutToBeHidden (juce::TextEditor* editor) override
    {
        setAlpha (0.0f);
        if (auto* parent = getParentComponent()) parent->repaint();
        juce::Label::editorAboutToBeHidden (editor);
    }
};

juce::ComboBox* inlineComboBoxFor (const juce::TextEditor& editor)
{
    const auto* label = dynamic_cast<const juce::Label*> (editor.getParentComponent());
    return label != nullptr ? dynamic_cast<juce::ComboBox*> (label->getParentComponent()) : nullptr;
}

bool comboBoxIsBeingEdited (const juce::ComboBox& box)
{
    for (auto* child : box.getChildren())
        if (const auto* label = dynamic_cast<const juce::Label*> (child); label != nullptr && label->isBeingEdited())
            return true;
    return false;
}

class NullFaultSink final : public SkinRuntimeFaultSink
{
public:
    void reportRenderFault (const SkinDiagnostic&, SkinRenderStatus) override {}
};

NullFaultSink& nullFaultSink()
{
    static NullFaultSink sink;
    return sink;
}

juce::Component& tableStyleOwner (juce::TableHeaderComponent& header)
{
    for (auto* component = header.getParentComponent(); component != nullptr;
         component = component->getParentComponent())
        if (dynamic_cast<juce::TableListBox*> (component) != nullptr)
            return *component;
    return header;
}

juce::String alignmentNameFor (juce::Justification justification)
{
    switch (justification.getFlags())
    {
        case juce::Justification::topLeft: return "topLeft";
        case juce::Justification::centredTop: return "top";
        case juce::Justification::topRight: return "topRight";
        case juce::Justification::centredLeft: return "left";
        case juce::Justification::centred: return "center";
        case juce::Justification::centredRight: return "right";
        case juce::Justification::bottomLeft: return "bottomLeft";
        case juce::Justification::centredBottom: return "bottom";
        case juce::Justification::bottomRight: return "bottomRight";
        default: return "left";
    }
}

juce::Justification justificationForAlignment (const juce::String& name)
{
    for (const auto flags : { juce::Justification::topLeft, juce::Justification::centredTop,
                             juce::Justification::topRight, juce::Justification::centredLeft,
                             juce::Justification::centred, juce::Justification::centredRight,
                             juce::Justification::bottomLeft, juce::Justification::centredBottom,
                             juce::Justification::bottomRight })
        if (alignmentNameFor (flags) == name) return flags;
    return juce::Justification::centredLeft;
}

SkinRenderLayer layerWithVariants (const SkinRenderProgram& program,
                                   const SkinRenderLayer& source, const SkinControlState& state)
{
    auto layer = source;
    const std::array activeVariants {
        state.selected, state.hover, state.pressed,
        state.dragging, state.focused, ! state.enabled
    };
    const auto prefix = layer.id + ".";
    for (size_t index = 0; index < activeVariants.size(); ++index)
        if (activeVariants[index])
            for (const auto& [path, property] : program.variants[index].properties)
                if (path.startsWith (prefix))
                    layer.properties.insert_or_assign (path.substring (prefix.length()), property);
    return layer;
}

template <typename Predicate>
const SkinRenderLayer* findLayer (
    const std::vector<SkinRenderLayer>& layers, const Predicate& matches)
{
    for (const auto& layer : layers)
    {
        if (matches (layer))
            return &layer;
        if (const auto* nested = findLayer (layer.children, matches))
            return nested;
    }
    return nullptr;
}

template <typename Value>
std::optional<Value> literalProperty (
    const SkinRenderLayer& layer, juce::StringRef propertyName)
{
    const auto found = layer.properties.find (juce::String (propertyName));
    if (found == layer.properties.end())
        return std::nullopt;
    const auto* compiled = std::get_if<SkinCompiledRenderValue> (
        &found->second.value);
    if (compiled == nullptr)
        return std::nullopt;
    if (const auto* value = std::get_if<Value> (compiled))
        return *value;
    return std::nullopt;
}

SkinExpressionContext expressionContextFor (const SkinRenderContext& context)
{
    return { [&context] (std::string_view path)
        -> std::optional<SkinExpressionValue>
    {
        const auto number = [] (double value) -> std::optional<SkinExpressionValue>
        { return SkinExpressionValue (value); };
        const auto boolean = [] (bool value) -> std::optional<SkinExpressionValue>
        { return SkinExpressionValue (value); };
        const auto string = [] (juce::String value) -> std::optional<SkinExpressionValue>
        { return SkinExpressionValue (std::move (value)); };

        if (path == "bounds.x") return number (context.bounds.getX());
        if (path == "bounds.y") return number (context.bounds.getY());
        if (path == "bounds.width") return number (context.bounds.getWidth());
        if (path == "bounds.height") return number (context.bounds.getHeight());
        if (path == "contentBounds.x") return number (context.contentBounds.getX());
        if (path == "contentBounds.y") return number (context.contentBounds.getY());
        if (path == "contentBounds.width") return number (context.contentBounds.getWidth());
        if (path == "contentBounds.height") return number (context.contentBounds.getHeight());
        if (path == "scaleFactor") return number (context.scaleFactor);
        if (path == "appearance.accentLight") return context.accentLight;
        if (path == "appearance.onAccentLight") return context.onAccentLight;
        if (path == "appearance.accentDark") return context.accentDark;
        if (path == "appearance.onAccentDark") return context.onAccentDark;
        if (path == "state.enabled") return boolean (context.state.enabled);
        if (path == "state.hover") return boolean (context.state.hover);
        if (path == "state.pressed") return boolean (context.state.pressed);
        if (path == "state.focused") return boolean (context.state.focused);
        if (path == "state.selected") return boolean (context.state.selected);
        if (path == "state.dragging") return boolean (context.state.dragging);
        if (path == "value.normalized") return number (context.normalisedValue);
        if (path == "value.minimum") return number (context.minimum);
        if (path == "value.maximum") return number (context.maximum);
        if (path == "value.display") return string (context.displayValue);
        if (path == "text.primary") return string (context.primaryText);
        if (path == "text.secondary") return string (context.secondaryText);
        if (path == "text.align") return string (context.textAlignment);
        if (path == "icon.name") return string (context.iconName);
        if (path == "icon.path") return string (context.iconPathData);
        if (path == "menu.part") return string (context.menuPart);
        if (path == "menu.itemIndex") return number (context.menuItemIndex);
        if (path == "table.rowCount") return number (context.tableRowCount);
        if (path == "table.columnCount") return number (context.tableColumnCount);
        return context.lookupExtra (path);
    } };
}

template <typename Value>
std::optional<Value> resolvedProperty (
    const SkinRenderLayer& layer, juce::StringRef propertyName,
    const SkinExpressionContext& expressionContext,
    juce::Rectangle<float> frame)
{
    const auto found = layer.properties.find (juce::String (propertyName));
    if (found == layer.properties.end())
        return std::nullopt;
    const auto value = found->second.resolve (expressionContext, frame);
    if (const auto* typed = std::get_if<Value> (&value))
        return *typed;
    return std::nullopt;
}

juce::Rectangle<float> resolvedFrameFor (
    const SkinRenderLayer& layer, const SkinRenderContext& context,
    const SkinExpressionContext& expressionContext, bool clampSize = true)
{
    const auto number = [&] (juce::StringRef property, double fallback)
    {
        return static_cast<float> (resolvedProperty<double> (
            layer, property, expressionContext, context.bounds).value_or (fallback));
    };

    if (layer.properties.contains ("frame.anchor"))
    {
        const auto anchor = resolvedProperty<juce::String> (
            layer, "frame.anchor", expressionContext, context.bounds)
                                .value_or ("bounds");
        auto frame = anchor == "contentBounds" ? context.contentBounds : context.bounds;
        const auto top = number ("frame.inset.top", 0.0);
        const auto right = number ("frame.inset.right", 0.0);
        const auto bottom = number ("frame.inset.bottom", 0.0);
        const auto left = number ("frame.inset.left", 0.0);
        const auto width = frame.getWidth() - left - right;
        const auto height = frame.getHeight() - top - bottom;
        frame.setBounds (frame.getX() + left, frame.getY() + top,
                         clampSize ? juce::jmax (0.0f, width) : width,
                         clampSize ? juce::jmax (0.0f, height) : height);
        return frame;
    }

    if (layer.properties.contains ("frame.x"))
        return { number ("frame.x", 0.0), number ("frame.y", 0.0),
                 juce::jmax (0.0f, number ("frame.width", 0.0)),
                 juce::jmax (0.0f, number ("frame.height", 0.0)) };
    return context.bounds;
}
} // namespace

float JuceSkinAdapter::renderingScaleFactorFor (const juce::Component& component)
{
    const auto overrideValue = static_cast<double> (
        component.getProperties().getWithDefault (
            JuceSkinAdapter::scaleFactorProperty, 0.0));
    if (std::isfinite (overrideValue) && overrideValue > 0.0)
        return static_cast<float> (overrideValue);

    const auto componentScale =
        juce::Component::getApproximateScaleFactorForComponent (&component);
    auto platformScale = component.getPeer() != nullptr
        ? component.getPeer()->getPlatformScaleFactor() : 1.0;
    if (component.getPeer() == nullptr)
    {
        if (const auto* display = juce::Desktop::getInstance().getDisplays()
                                      .getDisplayForPoint (juce::Desktop::getMousePosition().toFloat()))
            platformScale = display->scale;
    }
    const auto result = static_cast<double> (componentScale) * platformScale;
    return static_cast<float> (
        std::isfinite (result) && result > 0.0 ? result : 1.0);
}

JuceSkinAdapter::JuceSkinAdapter (StyleProvider provider, SkinRenderer& rendererToUse)
    : styleProvider (std::move (provider)), renderer (rendererToUse),
      popupExit (std::make_shared<SkinPopupExit> (*this))
{
    ancillaryProxy.setName ("Skin ancillary renderer proxy");
    setColour (juce::PopupMenu::backgroundColourId, juce::Colours::transparentBlack);
}

JuceSkinAdapter::~JuceSkinAdapter()
{
    stopTimer();
    while (! animationOwners.empty())
        componentBeingDeleted (*animationOwners.begin()->first);
}

bool JuceSkinAdapter::isAnimationDriveActive() const noexcept
{
    return isTimerRunning() || std::any_of (scrollBarFades.begin(), scrollBarFades.end(),
        [] (const auto& fade) { return fade->isActive(); });
}

void JuceSkinAdapter::watchScrollBar (juce::ScrollBar& bar)
{
    std::erase_if (scrollBarFades, [this] (const auto& fade)
    {
        const auto* component = fade->component();
        return component == nullptr || &component->getLookAndFeel() != this;
    });
    if (! bar.isShowing() || std::any_of (scrollBarFades.begin(), scrollBarFades.end(),
            [&bar] (const auto& fade) { return fade->component() == &bar; }))
        return;
    scrollBarFades.push_back (std::make_unique<ScrollBarAutoFade> (bar,
        [this, &bar] { return reduceMotionFor (bar, SkinRenderTarget::scrollBar); },
        [this, &bar] (juce::StringRef key, int fallback) { return durationFor (bar, SkinRenderTarget::scrollBar, key, fallback); },
        [this, &bar]
        {
            const auto* session = bindingFor (bar, SkinRenderTarget::scrollBar).session;
            return session ? session->motionSetting ("scrollBarEasing") : juce::String {};
        }));
}

JuceSkinAdapter::RuntimeBinding JuceSkinAdapter::bindingFor (
    const juce::Component& component, SkinRenderTarget target,
    const juce::String& forcedStyle) const
{
    if (! styleProvider) return {};
    auto style = forcedStyle;
    if (style.isEmpty())
        style = component.getProperties().getWithDefault (styleProperty, "default").toString();
    if (style.isEmpty()) style = "default";
    return styleProvider (component, target, style);
}

namespace
{
bool keyboardFocusVisible (const juce::Component& component)
{
    for (auto* ancestor = &component; ancestor != nullptr; ancestor = ancestor->getParentComponent())
        if (ancestor->getProperties().contains (JuceSkinAdapter::focusVisibleProperty))
            return ancestor->getProperties()[JuceSkinAdapter::focusVisibleProperty];
    return true;
}

bool styleUsesContext (const SkinRenderStyleEntry* entry, juce::StringRef context)
{
    if (entry == nullptr) return false;
    const auto& program = entry->renderer;
    const juce::String key (context);
    if (program.contextPaths.contains (key)) return true;
    return key.startsWith ("state.") && std::ranges::any_of (program.variants, [&] (const auto& variant)
        { return key == "state." + variant.name && ! variant.properties.empty(); });
}

}

bool JuceSkinAdapter::usesContext (const juce::Component& component, SkinRenderTarget target,
                                   juce::StringRef context) const
{
    return styleUsesContext (bindingFor (component, target).styleEntry, context);
}

bool JuceSkinAdapter::slotUsesContext (const juce::Component& owner, SkinRenderTarget ownerTarget,
                                       juce::StringRef slot, SkinRenderTarget slotTarget, juce::StringRef context) const
{
    const auto* entry = bindingFor (owner, ownerTarget).styleEntry;
    if (! entry) return false;
    const auto mapped = entry->slotStyles.find (juce::String (slot));
    const auto style = mapped == entry->slotStyles.end() ? juce::String ("default") : mapped->second;
    return styleUsesContext (bindingFor (owner, slotTarget, style).styleEntry, context);
}

bool JuceSkinAdapter::ownsRotaryIndicator (const juce::Slider& slider) const
{
    const auto* style = bindingFor (slider, SkinRenderTarget::rotarySlider).styleEntry;
    return style && style->renderer.ownsRotaryIndicator;
}

bool JuceSkinAdapter::drawBinding (
    juce::Graphics& graphics, const juce::Component& component,
    SkinRenderTarget target, SkinRenderContext context,
    const juce::String& forcedStyle, const juce::String& instanceKey,
    std::optional<juce::Rectangle<float>> iconArea, const juce::String& slotPath)
{
    RuntimeBinding binding;
    try
    {
        binding = bindingFor (component, target, forcedStyle);
    }
    catch (...)
    {
        return false;
    }
    if (binding.styleEntry == nullptr) return false;
    if (context.bounds.isEmpty()) context.bounds = component.getLocalBounds().toFloat();
    if (context.contentBounds.isEmpty()) context.contentBounds = context.bounds;
    context.scaleFactor = juce::jmax (0.01f, renderingScaleFactorFor (component));
    if (binding.session != nullptr) binding.session->applyAppearance (context);
    auto& sink = binding.faultSink != nullptr ? *binding.faultSink : nullFaultSink();
    const auto style = forcedStyle.isNotEmpty()
                     ? forcedStyle
                     : component.getProperties().getWithDefault (
                           styleProperty, "default").toString();
    // A fixed slot is part of the control. Only repeated rows/items compete for
    // the virtual-instance history while the user scrolls.
    const auto animationKey = binding.animations != nullptr && ! binding.styleEntry->renderer.transitions.empty()
        ? animationKeyFor (component, *binding.animations, target,
                           slotPath.isEmpty() ? style : style + ":" + slotPath, instanceKey)
        : juce::String {};
    if (binding.styleEntry->renderer.transitions.contains (SkinAnimationTrigger::workspaceEnter))
        context.workspaceEntry = SkinLayoutHost::workspaceEntryFor (component);
    if (binding.styleEntry->renderer.transitions.contains (SkinAnimationTrigger::focused))
        context.state.pointerInput = ! keyboardFocusVisible (component);
    renderer.setAssetCache (binding.styleEntry->assets);
    renderer.draw (graphics, binding.styleEntry->renderer, context,
                   binding.requiredComponent, sink, binding.animations, animationKey);
    if (animationKey.isNotEmpty() && binding.animations->isTimerNeededFor (animationKey))
        watchAnimations (component, target, style);

    // Composite buttons use their slot's material and child bounds, independent
    // of the outer component's style and size.
    if (target == SkinRenderTarget::textButton && context.iconName.isNotEmpty() && context.iconPathData.isNotEmpty())
    {
        const auto slot = binding.styleEntry->findIconSlot (context.iconName);
        if (slot != binding.styleEntry->slotStyles.end())
        {
            if (! iconArea)
            {
                auto local = context;
                const auto origin = context.bounds.getPosition();
                local.bounds = context.bounds.withPosition (0, 0);
                local.contentBounds = context.contentBounds - origin;
                if (const auto controls = controlStyleFor (component, target, std::move (local), forcedStyle);
                    controls && controls->iconBounds)
                    iconArea = *controls->iconBounds + origin;
            }
            if (iconArea && ! iconArea->isEmpty())
            {
                context.bounds = context.contentBounds = *iconArea;
                drawBinding (graphics, component, SkinRenderTarget::surface, std::move (context),
                             slot->second, instanceKey, {},
                             slotPath.isEmpty() ? slot->first : slotPath + "/" + slot->first);
            }
        }
    }
    return true;
}

bool JuceSkinAdapter::drawSlotBinding (
    juce::Graphics& graphics, const juce::Component& component,
    SkinRenderTarget ownerTarget, juce::StringRef slotNameRef,
    SkinRenderTarget slotTarget, SkinRenderContext context,
    const juce::String& instanceKey, const juce::String& fixedPart)
{
    RuntimeBinding owner;
    try
    {
        owner = bindingFor (component, ownerTarget);
    }
    catch (...)
    {
        return false;
    }
    if (owner.styleEntry == nullptr) return false;
    const juce::String slotName (slotNameRef);
    const auto mapped = owner.styleEntry->slotStyles.find (slotName);
    const auto requestedStyle = mapped != owner.styleEntry->slotStyles.end()
                              ? mapped->second : juce::String ("default");
    return drawBinding (graphics, component, slotTarget, std::move (context),
                        requestedStyle, instanceKey, {},
                        fixedPart.isEmpty() ? slotName : slotName + "/" + fixedPart);
}

bool JuceSkinAdapter::hasVisibleKeyboardFocus (const juce::Component& component, bool includeChildren)
{
    return component.hasKeyboardFocus (includeChildren) && keyboardFocusVisible (component);
}

SkinControlState JuceSkinAdapter::stateFor (
    const juce::Component& component, bool over, bool down, bool selected)
{
    SkinControlState state;
    state.enabled = component.isEnabled();
    state.hover = over;
    state.pressed = down;
    state.focused = hasVisibleKeyboardFocus (component, true);
    state.selected = selected;
    state.dragging = down && state.enabled && std::ranges::any_of (
        juce::Desktop::getInstance().getMouseSources(), [&component] (const auto& source)
        {
            return source.getComponentUnderMouse() == &component && source.isDragging()
                && source.hasMovedSignificantlySincePressed();
        });
    return state;
}

juce::String JuceSkinAdapter::animationKeyFor (
    const juce::Component& component, SkinAnimationEngine& engine, SkinRenderTarget target,
    const juce::String& style, const juce::String& instanceKey)
{
    auto* owner = const_cast<juce::Component*> (&component);
    auto [it, inserted] = animationOwners.try_emplace (owner);
    if (inserted) owner->addComponentListener (this);
    // Preview cancellation can restore a still-live engine for the same control.
    auto& engines = it->second.engines;
    std::erase_if (engines, [] (const auto& ref) { return ref.get() == nullptr; });
    if (std::ranges::none_of (engines, [&engine] (const auto& ref) { return ref.get() == &engine; }))
        engines.emplace_back (&engine);
    return SkinAnimationEngine::instanceKey (
        it->second.key + ":" + skinRenderTargetName (target) + ":" + style, instanceKey);
}

void JuceSkinAdapter::componentBeingDeleted (juce::Component& component)
{
    component.removeComponentListener (this);
    const auto owner = animationOwners.find (&component);
    for (const auto& engine : owner->second.engines)
        if (engine.get() != nullptr)
            engine->releaseOwner (owner->second.key);
    animationOwners.erase (owner);
    if (animationWatches.erase (&component) != 0 && animationWatches.empty())
        stopTimer();
}

void JuceSkinAdapter::watchAnimations (
    const juce::Component& component, SkinRenderTarget target, const juce::String& style)
{
    // A repaint covers every slot and row owned by this component.
    animationWatches.insert_or_assign (const_cast<juce::Component*> (&component), AnimationWatch { target, style });
    if (! isTimerRunning()) startTimerHz (60);
}

void JuceSkinAdapter::timerCallback()
{
    bool repaintDesktop = false;
    for (auto it = animationWatches.begin(); it != animationWatches.end();)
    {
        auto* component = it->first;
        if (component != &ancillaryProxy && ! component->isShowing())
        {
            it = animationWatches.erase (it);
            continue;
        }

        RuntimeBinding binding;
        try
        {
            binding = bindingFor (*component, it->second.target, it->second.style);
        }
        catch (...)
        {
            it = animationWatches.erase (it);
            continue;
        }
        if (binding.animations == nullptr)
        {
            it = animationWatches.erase (it);
            continue;
        }

        if (component == &ancillaryProxy)
            repaintDesktop = true;
        else
            component->repaint();
        if (binding.animations->isTimerNeededFor (animationOwners.at (component).key))
            ++it;
        else
            it = animationWatches.erase (it);
    }

    if (repaintDesktop)
        for (int index = 0; index < juce::Desktop::getInstance().getNumComponents(); ++index)
            if (auto* component = juce::Desktop::getInstance().getComponent (index))
                component->repaint();
    if (animationWatches.empty()) stopTimer();
}

namespace
{
const juce::Identifier buttonMarkProperty { "moonwakeButtonMark" };

void drawButtonMark (juce::Graphics& g, JuceSkinAdapter::ButtonMark mark, juce::Rectangle<float> bounds,
                     juce::Colour ink)
{
    using Mark = JuceSkinAdapter::ButtonMark;
    const auto centre = bounds.getCentre();
    g.setColour (ink);
    const bool left = mark == Mark::showLeftInspector || mark == Mark::hideLeftInspector;
    const bool right = mark == Mark::showRightInspector || mark == Mark::hideRightInspector;
    if (left || right || mark == Mark::showBottomInspector || mark == Mark::hideBottomInspector)
    {
        const auto panel = bounds.withSizeKeepingCentre (14.f, 12.f);
        g.drawRoundedRectangle (panel, 2.f, 1.25f);
        if (mark == Mark::hideRightInspector)
            g.fillRoundedRectangle (panel.reduced (2.f).removeFromRight (3.f), .6f);
        else if (mark == Mark::showRightInspector)
            g.drawVerticalLine (juce::roundToInt (centre.x + 3), panel.getY(), panel.getBottom());
        else if (mark == Mark::hideLeftInspector)
            g.fillRoundedRectangle (panel.reduced (2.f).removeFromLeft (3.f), .6f);
        else if (mark == Mark::showLeftInspector)
            g.drawVerticalLine (juce::roundToInt (centre.x - 3), panel.getY(), panel.getBottom());
        else if (mark == Mark::hideBottomInspector)
            g.fillRoundedRectangle (panel.reduced (2.f).removeFromBottom (3.f), .6f);
        else
            g.drawHorizontalLine (juce::roundToInt (centre.y + 2), panel.getX(), panel.getRight());
        return;
    }
    juce::Path path;
    if (mark == Mark::sectionCollapsed)
    {
        path.startNewSubPath (-1.5f, -3.5f);
        path.lineTo (2.f, 0.f);
        path.lineTo (-1.5f, 3.5f);
    }
    else if (mark == Mark::menu || mark == Mark::sectionExpanded)
    {
        path.startNewSubPath (-3.5f, -1.5f);
        path.lineTo (0.f, 2.f);
        path.lineTo (3.5f, -1.5f);
    }
    else
    {
        path.startNewSubPath (-4.f, 0.f);
        path.lineTo (4.f, 0.f);
        if (mark == Mark::showSection)
        {
            path.startNewSubPath (0.f, -4.f);
            path.lineTo (0.f, 4.f);
        }
    }
    g.strokePath (path, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                  juce::AffineTransform::translation (centre.x, centre.y));
}
}

void JuceSkinAdapter::setButtonMark (juce::Button& button, ButtonMark mark)
{
    if (button.getProperties().set (buttonMarkProperty, static_cast<int> (mark))) button.repaint();
}

void JuceSkinAdapter::drawButtonBackground (
    juce::Graphics& graphics, juce::Button& button, const juce::Colour&,
    bool highlighted, bool down)
{
    SkinRenderContext context;
    context.state = stateFor (button, highlighted, down, button.getToggleState());
    context.primaryText = button.getButtonText();
    const auto mark = static_cast<ButtonMark> (static_cast<int> (button.getProperties()[buttonMarkProperty]));
    if (mark != ButtonMark::none)
    {
        constexpr auto target = SkinRenderTarget::textButton;
        auto area = button.getLocalBounds().toFloat();
        const bool disclosure = mark == ButtonMark::sectionExpanded || mark == ButtonMark::sectionCollapsed;
        const auto width = juce::jlimit (0.f, area.getWidth(),
            metricTokenFor (button, target, "metrics.button.markWidth", disclosure ? 18.f : 20.f));
        const auto gutter = context.primaryText.isEmpty() ? area
            : disclosure ? area.removeFromLeft (width) : area.removeFromRight (width);
        context.contentBounds = area;
        static constexpr const char* marks[] {
            "", "menu", "showSection", "hideSection", "showBottomInspector", "hideBottomInspector",
            "showLeftInspector", "hideLeftInspector", "showRightInspector", "hideRightInspector",
            "sectionExpanded", "sectionCollapsed"
        };
        const juce::String semantic (marks[static_cast<size_t> (mark)]);
        const auto slot = "icon." + semantic;
        if (hasSlotStyle (button, target, slot))
        {
            context.iconName = semantic;
            context.iconPathData = PlayerComponentCatalog::fallbackIconPathData (semantic);
            context.iconPath = PlayerComponentCatalog::fallbackIconPath (semantic);
            drawBinding (graphics, button, target, std::move (context), {}, {}, gutter);
            return;
        }
        const auto style = textStyleFor (button, target, context);
        if (drawBinding (graphics, button, target, std::move (context)))
        {
            const auto ink = style ? style->colour : button.findColour (juce::TextButton::textColourOffId);
            drawButtonMark (graphics, mark, gutter, ink.withMultipliedAlpha (.8f));
        }
        return;
    }
    context.iconName = button.getProperties()
                           .getWithDefault (SkinComponentBindings::iconNameProperty, {})
                           .toString();
    const auto glyph = button.getProperties().getWithDefault (
        SkinComponentBindings::iconGlyphProperty, context.iconName).toString();
    context.iconPathData = PlayerComponentCatalog::fallbackIconPathData (glyph);
    context.iconPath = PlayerComponentCatalog::fallbackIconPath (glyph);
    drawBinding (graphics, button, SkinRenderTarget::textButton, std::move (context));
}

void JuceSkinAdapter::drawButtonText (
    juce::Graphics&, juce::TextButton&, bool, bool)
{
    // Text is part of the declarative textButton renderer and must not be painted twice.
}

void JuceSkinAdapter::drawToggleButton (
    juce::Graphics& graphics, juce::ToggleButton& button,
    bool highlighted, bool down)
{
    if (button.getProperties()[SkinComponentBindings::iconPresentationProperty].toString() == "only")
    {
        drawButtonBackground (graphics, button, {}, highlighted, down);
        return;
    }
    SkinRenderContext context;
    context.state = stateFor (button, highlighted, down, button.getToggleState());
    context.primaryText = button.getButtonText();
    drawBinding (graphics, button, SkinRenderTarget::toggleButton, std::move (context));
}

void JuceSkinAdapter::drawComboBox (
    juce::Graphics& graphics, int width, int height, bool down,
    int, int, int, int, juce::ComboBox& box)
{
    SkinRenderContext context;
    context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.state = stateFor (box, box.isMouseOver (true), down);
    // Keep the trigger visible; the popup owns keyboard focus feedback while open.
    context.state.focused = context.state.focused && ! box.isPopupActive();
    if (! comboBoxIsBeingEdited (box))
        context.primaryText = box.getText().isNotEmpty() ? box.getText() : box.getTextWhenNothingSelected();
    context.extraLookup = [open = box.isPopupActive(), selected = box.getSelectedId() > 0] (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "combo.popupOpen") return SkinExpressionValue (open);
        if (path == "combo.hasSelection") return SkinExpressionValue (selected);
        return std::nullopt;
    };
    drawBinding (graphics, box, SkinRenderTarget::comboBox, std::move (context));
}

void JuceSkinAdapter::drawComboBoxTextWhenNothingSelected (
    juce::Graphics&, juce::ComboBox&, juce::Label&)
{
    // The comboBox renderer owns both selected text and the empty-selection prompt.
}

juce::Label* JuceSkinAdapter::createComboBoxTextBox (juce::ComboBox&)
{
    return new SkinComboBoxLabel;
}

void JuceSkinAdapter::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (box.getLocalBounds());
    box.setColour (juce::ComboBox::textColourId, juce::Colours::transparentBlack);
    label.setColour (juce::Label::textColourId, juce::Colours::transparentBlack);
    label.setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    label.setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    label.setAlpha (label.isBeingEdited() ? 1.0f : 0.0f);
}

void JuceSkinAdapter::fillTextEditorBackground (
    juce::Graphics& graphics, int width, int height, juce::TextEditor& editor)
{
    configureTextEditor (editor);
    // The enclosing combo owns the background and the single focus treatment.
    if (inlineComboBoxFor (editor) != nullptr) return;
    SkinRenderContext context;
    context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.state = stateFor (editor, editor.isMouseOver (true), false);
    // The renderer draws the empty prompt; editable text, selection and caret
    // share its label geometry through the native editor viewport.
    if (editor.isEmpty() && ! editor.hasKeyboardFocus (false))
        context.primaryText = editor.getTextToShowWhenEmpty();
    drawBinding (graphics, editor, SkinRenderTarget::textEditor, std::move (context));
}

std::optional<JuceSkinAdapter::TextStyle> JuceSkinAdapter::textStyleFor (
    const juce::Component& component, SkinRenderTarget target, SkinRenderContext context,
    const juce::String& forcedStyle) const
{
    RuntimeBinding binding;
    try { binding = bindingFor (component, target, forcedStyle); }
    catch (...) { return std::nullopt; }
    if (binding.styleEntry == nullptr) return std::nullopt;
    if (context.bounds.isEmpty()) context.bounds = component.getLocalBounds().toFloat();
    if (context.contentBounds.isEmpty()) context.contentBounds = context.bounds;
    context.scaleFactor = juce::jmax (0.01f, renderingScaleFactorFor (component));
    if (binding.session != nullptr) binding.session->applyAppearance (context);
    const auto expressionContext = expressionContextFor (context);
    const bool tableText = target == SkinRenderTarget::label && context.primaryText.isNotEmpty()
                        && dynamic_cast<const juce::TableListBox*> (&component) != nullptr;
    const auto& rendererProgram = binding.styleEntry->renderer;
    const auto* found = findLayer (rendererProgram.baseLayers, [&] (const SkinRenderLayer& candidate)
    {
        if (! tableText) return candidate.id == "label";
        if (candidate.primitive != SkinPrimitive::text) return false;
        const auto styled = layerWithVariants (rendererProgram, candidate, context.state);
        return resolvedProperty<juce::String> (styled, "text", expressionContext,
            resolvedFrameFor (styled, context, expressionContext)) == context.primaryText;
    });
    if (found == nullptr) return std::nullopt;
    const auto layer = layerWithVariants (rendererProgram, *found, context.state);
    const auto bounds = resolvedFrameFor (layer, context, expressionContext);
    const auto fontValue = resolvedProperty<SkinFontValue> (layer, "font", expressionContext, bounds);
    const auto fontSize = resolvedProperty<double> (layer, "fontSize", expressionContext, bounds);
    const auto colour = resolvedProperty<juce::Colour> (layer, "color", expressionContext, bounds);
    if (! fontValue || ! fontSize || *fontSize <= 0.0 || ! colour) return std::nullopt;
    const auto fontBinding = layer.properties.find ("font");
    const auto assets = fontBinding != layer.properties.end() && fontBinding->second.assets != nullptr
        ? fontBinding->second.assets : binding.styleEntry->assets;
    const auto scaledFontSize = static_cast<float> (*fontSize) * context.textScale;
    const auto font = context.textFont ? context.textFont (*fontValue, scaledFontSize)
        : assets != nullptr ? assets->makeFont (*fontValue, scaledFontSize)
                            : SkinFontResolver::makeFallbackFont (*fontValue, scaledFontSize);
    const auto opacity = resolvedProperty<bool> (layer, "visible", expressionContext, bounds).value_or (true)
        ? juce::jlimit (0.0, 1.0, resolvedProperty<double> (layer, "opacity", expressionContext, bounds).value_or (1.0))
        : 0.0;
    // Intrinsic measurement must retain padding even before a text frame has room to draw.
    const auto measurementFrame = resolvedFrameFor (layer, context, expressionContext, false);
    return TextStyle { font, colour->withMultipliedAlpha (static_cast<float> (opacity)), bounds,
        justificationForAlignment (resolvedProperty<juce::String> (layer, "align", expressionContext, bounds).value_or ("left")),
        juce::jlimit (1, 32, juce::roundToInt (resolvedProperty<double> (layer, "maxLines", expressionContext, bounds).value_or (1.0))),
        juce::jmax (0.0f, context.bounds.getWidth() - measurementFrame.getWidth()),
        juce::jmax (0.0f, context.bounds.getHeight() - measurementFrame.getHeight()) };
}

int JuceSkinAdapter::durationFor (const juce::Component& component, SkinRenderTarget target,
                                  juce::StringRef key, int fallback) const
{
    if (const auto* tokens = tokensFor (component, target))
        if (const auto* value = tokens->find<int64_t> (juce::String (key)))
            return static_cast<int> (*value);
    return fallback;
}

int JuceSkinAdapter::pageFadeDurationFor (const juce::Component& component, SkinRenderTarget target) const
{
    const auto binding = bindingFor (component, target);
    if (! binding.session || (binding.animations && binding.animations->isReduceMotionEnabled())) return 0;
    const auto* value = binding.session->compiledSkin()->tokens.find<int64_t> ("durations.pageChange");
    return value ? static_cast<int> (*value) : 0;
}

bool JuceSkinAdapter::reduceMotionFor (const juce::Component& component, SkinRenderTarget target) const
{
    const auto binding = bindingFor (component, target);
    return binding.animations != nullptr && binding.animations->isReduceMotionEnabled();
}

const SkinTokenStore* JuceSkinAdapter::tokensFor (const juce::Component& component, SkinRenderTarget target) const
{
    const auto* session = bindingFor (component, target).session;
    return session ? &session->compiledSkin()->tokens : nullptr;
}

float JuceSkinAdapter::metricTokenFor (const juce::Component& component, SkinRenderTarget target,
                                      juce::StringRef token, float fallback) const
{
    if (const auto* tokens = tokensFor (component, target))
        if (const auto* value = tokens->find<double> (juce::String (token)))
            return static_cast<float> (*value);
    return fallback;
}

juce::Colour JuceSkinAdapter::colourTokenFor (const juce::Component& component, SkinRenderTarget target,
                                               juce::StringRef token, juce::Colour fallback) const
{
    if (const auto* tokens = tokensFor (component, target))
        if (const auto* value = tokens->find<juce::Colour> (juce::String (token)))
            return *value;
    return fallback;
}

juce::Font JuceSkinAdapter::fontForTokens (const juce::Component& component, SkinRenderTarget target,
                                             juce::StringRef face, juce::StringRef size, const juce::Font& fallback) const
{
    const auto* session = bindingFor (component, target).session;
    if (session == nullptr) return fallback;
    const auto& skin = *session->compiledSkin();
    const auto* height = skin.tokens.find<double> (juce::String (size));
    return skin.fontForToken (juce::String (face), height ? juce::jlimit (1.f, 256.f, static_cast<float> (*height))
                                                         : fallback.getHeight(), fallback);
}

std::optional<JuceSkinAdapter::TextStyle> JuceSkinAdapter::slotTextStyleFor (
    const juce::Component& component, SkinRenderTarget ownerTarget,
    juce::StringRef slot, SkinRenderContext context, const juce::String& forcedStyle) const
{
    const auto owner = bindingFor (component, ownerTarget, forcedStyle);
    if (owner.styleEntry == nullptr) return std::nullopt;
    const auto found = owner.styleEntry->slotStyles.find (juce::String (slot));
    return textStyleFor (component, SkinRenderTarget::label, std::move (context),
        found != owner.styleEntry->slotStyles.end() ? found->second : juce::String ("default"));
}

void JuceSkinAdapter::configureTextEditor (juce::TextEditor& editor) const
{
    SkinRenderContext context;
    context.state = stateFor (editor, editor.isMouseOver (true), false);
    if (editor.getPasswordCharacter() == 0) context.primaryText = editor.getText();
    const auto* combo = inlineComboBoxFor (editor);
    if (combo != nullptr)
    {
        context.state = stateFor (*combo, combo->isMouseOver (true), combo->isMouseButtonDown());
        context.extraLookup = [open = combo->isPopupActive(), selected = combo->getSelectedId() > 0]
            (std::string_view path) -> std::optional<SkinExpressionValue>
        {
            if (path == "combo.popupOpen") return SkinExpressionValue (open);
            if (path == "combo.hasSelection") return SkinExpressionValue (selected);
            return std::nullopt;
        };
    }
    const auto editingStyle = combo ? bindingFor (*combo, SkinRenderTarget::comboBox).styleEntry : nullptr;
    juce::String editorStyle;
    if (editingStyle != nullptr)
        if (const auto found = editingStyle->slotStyles.find ("editor.input"); found != editingStyle->slotStyles.end())
            editorStyle = found->second;
    const auto style = combo && editorStyle.isEmpty() ? textStyleFor (*combo, SkinRenderTarget::comboBox, context)
                                                    : textStyleFor (editor, SkinRenderTarget::textEditor, context, editorStyle);
    if (! style) return;
    if (editor.findColour (juce::TextEditor::textColourId) != style->colour)
        editor.applyColourToAllText (style->colour, true);
    if (const auto controls = controlStyleFor (editor, SkinRenderTarget::textEditor, context, editorStyle))
        for (const auto& [id, colour] : {
                 std::pair<int, std::optional<juce::Colour>> { juce::TextEditor::highlightColourId, controls->selectionColour },
                 { juce::TextEditor::highlightedTextColourId, controls->selectedTextColour },
                 { juce::CaretComponent::caretColourId, controls->caretColour } })
            if (colour && editor.findColour (id) != *colour) editor.setColour (id, *colour);
    editor.setTextToShowWhenEmpty (editor.getTextToShowWhenEmpty(), juce::Colours::transparentBlack);
    if (editor.getFont() != style->font) editor.applyFontToAllText (style->font, true);
    if (! editor.getLocalBounds().isEmpty())
    {
        const auto frame = style->bounds.getSmallestIntegerContainer().getIntersection (editor.getLocalBounds());
        const juce::BorderSize<int> border (frame.getY(), frame.getX(),
            editor.getHeight() - frame.getBottom(), editor.getWidth() - frame.getRight());
        if (editor.getBorder() != border) editor.setBorder (border);
        editor.setIndents (0, 0);
        editor.setJustification (style->alignment);
    }
}

void JuceSkinAdapter::drawTextEditorOutline (
    juce::Graphics&, int, int, juce::TextEditor&)
{
    // Outline and focus are layers in the textEditor renderer.
}

void JuceSkinAdapter::drawLinearSlider (
    juce::Graphics& graphics, int x, int y, int width, int height,
    float, float, float,
    juce::Slider::SliderStyle, juce::Slider& slider)
{
    SkinRenderContext context;
    juce::ignoreUnused (x, y, width, height);
    context.bounds = slider.getLocalBounds().toFloat();
    context.contentBounds = context.bounds;
    context.state = stateFor (slider, slider.isMouseOver (true), slider.isMouseButtonDown());
    context.minimum = slider.getMinimum();
    context.maximum = slider.getMaximum();
    context.normalisedValue = slider.valueToProportionOfLength (slider.getValue());
    context.displayValue = slider.getTextFromValue (slider.getValue());
    drawBinding (graphics, slider, SkinRenderTarget::linearSlider, std::move (context));
}

static SkinRenderContext rotaryContext (juce::Slider& slider, float start, float end)
{
    SkinRenderContext context;
    context.bounds = slider.getLocalBounds().toFloat();
    context.contentBounds = context.bounds;
    context.state = JuceSkinAdapter::stateFor (slider, slider.isMouseOver (true), slider.isMouseButtonDown());
    context.minimum = slider.getMinimum();
    context.maximum = slider.getMaximum();
    // JUCE rounds the paint callback's position to float before any skin pixel rounding.
    const auto value = slider.getValue();
    context.normalisedValue = juce::jlimit (0.0, 1.0, slider.valueToProportionOfLength (value));
    context.displayValue = slider.getTextFromValue (value);
    context.extraLookup = [&slider, start, end] (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "rotary.startAngle") return static_cast<double> (juce::radiansToDegrees (start)) - 90.0;
        if (path == "rotary.endAngle") return static_cast<double> (juce::radiansToDegrees (end)) - 90.0;
        if (path == "rotary.zero") return slider.getMinimum() < 0 && slider.getMaximum() > 0
            ? slider.valueToProportionOfLength (0.0) : 0.0;
        if (path == "rotary.inspector") return static_cast<bool> (slider.getProperties()["moonwakeRotaryInspector"]);
        if (path == "rotary.accent") return slider.findColour (juce::Slider::rotarySliderFillColourId);
        return std::nullopt;
    };
    return context;
}

static std::optional<SkinResolvedControlStyle> sliderControlStyle (const JuceSkinAdapter& adapter, juce::Slider& slider)
{
    if (! slider.isRotary()) return adapter.controlStyleFor (slider, SkinRenderTarget::linearSlider);
    const auto angles = slider.getRotaryParameters();
    return adapter.controlStyleFor (slider, SkinRenderTarget::rotarySlider,
        rotaryContext (slider, angles.startAngleRadians, angles.endAngleRadians));
}

void JuceSkinAdapter::drawRotarySlider (
    juce::Graphics& graphics, int x, int y, int width, int height,
    float sliderPos, float start, float end, juce::Slider& slider)
{
    juce::ignoreUnused (x, y, width, height, sliderPos);
    drawBinding (graphics, slider, SkinRenderTarget::rotarySlider, rotaryContext (slider, start, end));
}

void JuceSkinAdapter::drawProgressBar (
    juce::Graphics& graphics, juce::ProgressBar& progressBar,
    int width, int height, double progress, const juce::String& text)
{
    const bool circular = progressBar.getResolvedStyle() == juce::ProgressBar::Style::circular;
    const bool waiting = progress < 0.0 || progress > 1.0;
    const bool reduced = reduceMotionFor (progressBar, SkinRenderTarget::progressBar);
    const int period = durationFor (progressBar, SkinRenderTarget::progressBar, "durations.progress.cycle", 1000);
    const auto phase = waiting && ! reduced && period > 0
        ? std::fmod (juce::Time::getMillisecondCounterHiRes(), static_cast<double> (period)) / period : 0.0;
    SkinRenderContext context;
    context.extraLookup = [circular, waiting, reduced, phase] (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "progress.indeterminate") return waiting;
        if (path == "progress.circular") return circular;
        if (path == "progress.phase") return phase;
        if (path == "progress.reducedMotion") return reduced;
        return std::nullopt;
    };
    context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.state = stateFor (progressBar, progressBar.isMouseOver (true), false);
    context.normalisedValue = juce::jlimit (0.0, 1.0, progress);
    context.displayValue = text;
    drawBinding (graphics, progressBar, SkinRenderTarget::progressBar, std::move (context));
}

juce::Slider::SliderLayout JuceSkinAdapter::getSliderLayout (juce::Slider& slider)
{
    if (const auto controls = sliderControlStyle (*this, slider); controls && controls->trackBounds)
    {
        juce::Slider::SliderLayout layout;
        layout.sliderBounds = controls->trackBounds->toNearestInt();
        return layout;
    }
    return juce::LookAndFeel_V4::getSliderLayout (slider);
}

int JuceSkinAdapter::getSliderThumbRadius (juce::Slider& slider)
{
    if (const auto controls = sliderControlStyle (*this, slider); controls && controls->thumbRadius)
        return juce::roundToInt (*controls->thumbRadius);
    return juce::LookAndFeel_V4::getSliderThumbRadius (slider);
}

int JuceSkinAdapter::getDefaultScrollbarWidth()
{
    if (const auto controls = controlStyleFor (ancillaryProxy, SkinRenderTarget::scrollBar);
        controls && controls->thickness)
        return juce::roundToInt (*controls->thickness);
    return juce::LookAndFeel_V4::getDefaultScrollbarWidth();
}

int JuceSkinAdapter::getMinimumScrollbarThumbSize (juce::ScrollBar& scrollBar)
{
    SkinRenderContext context;
    context.scrollOrientation = scrollBar.isVertical() ? "vertical" : "horizontal";
    if (const auto controls = controlStyleFor (scrollBar, SkinRenderTarget::scrollBar, context);
        controls && controls->minThumbLength)
        return juce::roundToInt (*controls->minThumbLength);
    return juce::LookAndFeel_V4::getMinimumScrollbarThumbSize (scrollBar);
}

void JuceSkinAdapter::drawScrollbar (
    juce::Graphics& graphics, juce::ScrollBar& scrollBar, int x, int y,
    int width, int height, bool vertical, int thumbStart, int thumbSize,
    bool over, bool down)
{
    watchScrollBar (scrollBar);
    SkinRenderContext context;
    context.bounds = { static_cast<float> (x), static_cast<float> (y),
                       static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.state = stateFor (scrollBar, over, down);
    context.scrollOrientation = vertical ? "vertical" : "horizontal";
    context.scrollPart = "bar";
    context.scrollThumbStart = thumbStart;
    context.scrollThumbSize = thumbSize;
    drawBinding (graphics, scrollBar, SkinRenderTarget::scrollBar,
                 std::move (context), "default");
}

void JuceSkinAdapter::drawScrollbarButton (
    juce::Graphics& graphics, juce::ScrollBar& scrollBar, int width, int height,
    int buttonDirection, bool vertical, bool over, bool down)
{
    watchScrollBar (scrollBar);
    SkinRenderContext context;
    context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.state = stateFor (scrollBar, over, down);
    context.scrollOrientation = vertical ? "vertical" : "horizontal";
    context.scrollPart = buttonDirection == 0 || buttonDirection == 3
                       ? "buttonStart" : "buttonEnd";
    context.iconName = "direction" + juce::String (buttonDirection);
    drawBinding (graphics, scrollBar, SkinRenderTarget::scrollBar,
                 std::move (context), "default",
                 "button:" + juce::String (buttonDirection));
}

namespace
{
juce::String editorCommandIcon (int command)
{
    using namespace juce::StandardApplicationCommandIDs;
    switch (command)
    {
        case cut:       return "cut";
        case copy:      return "copy";
        case paste:     return "paste";
        case del:       return "remove";
        case selectAll: return "selectAll";
        case undo:      return "undo";
        case redo:      return "redo";
    }
    return {};
}

void setMenuColumns (SkinRenderContext& context, bool leading, bool hasSubMenu)
{
    context.extraLookup = [leading, hasSubMenu] (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "menu.leadingWidth") return leading ? 22.0 : 0.0;
        if (path == "menu.hasSubMenu") return hasSubMenu;
        return std::nullopt;
    };
}
}

int JuceSkinAdapter::getPopupMenuBorderSize()
{
    const auto style = controlStyleFor (ancillaryProxy, SkinRenderTarget::popupMenu);
    // Legacy renderers inherit the default style; the final fallback also covers
    // older third-party packages whose default renderer predates this metric.
    return static_cast<int> (std::ceil (style && style->padding ? *style->padding : 6.0f));
}

void JuceSkinAdapter::preparePopupMenuWindow (juce::Component& window)
{
    juce::LookAndFeel_V4::preparePopupMenuWindow (window);
    window.setCachedComponentImage (new SkinPopupWindowPainter (window, popupExit));
    for (auto* child : window.getChildren())
        if (child->getCachedComponentImage() == nullptr)
            child->setCachedComponentImage (new SkinPopupItemPainter (*child));
}

void JuceSkinAdapter::drawResizableFrame (
    juce::Graphics& graphics, int width, int height, const juce::BorderSize<int>& border)
{
    // Only the menu window's own graphics scope suppresses JUCE's extra frame.
    // Item painters clear this scope while painting their child components.
    if (&graphics != popupFrameGraphics)
        juce::LookAndFeel_V4::drawResizableFrame (graphics, width, height, border);
}

juce::Font JuceSkinAdapter::getPopupMenuFont()
{
    SkinRenderContext context;
    context.menuPart = "item";
    if (const auto style = textStyleFor (ancillaryProxy, SkinRenderTarget::popupMenu, std::move (context)))
        return style->font;
    return juce::LookAndFeel_V4::getPopupMenuFont();
}

void JuceSkinAdapter::getIdealPopupMenuItemSize (const juce::String& text, bool separator,
                                                int standardHeight, int& width, int& height)
{
    juce::LookAndFeel_V4::getIdealPopupMenuItemSize (text, separator, standardHeight, width, height);
    if (separator) return;
    SkinRenderContext context;
    context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.menuPart = "item";
    // JUCE sizes a menu before it passes the item images to the renderer.
    setMenuColumns (context, true, true);
    context.primaryText = text;
    if (const auto layout = rowLayoutFor (ancillaryProxy, SkinRenderTarget::popupMenu, context))
    {
        height = juce::jmax (height, static_cast<int> (std::ceil (layout->rowHeight)));
        context.bounds.setHeight (static_cast<float> (height));
        context.contentBounds = context.bounds;
    }
    if (const auto style = textStyleFor (ancillaryProxy, SkinRenderTarget::popupMenu, context))
    {
        // JUCE adds both menu borders when it builds each column.
        width = juce::jmax (width, static_cast<int> (std::ceil (juce::GlyphArrangement::getStringWidth (style->font, text)
            + style->horizontalInset)));
        height = juce::jmax (height, static_cast<int> (std::ceil (style->font.getHeight()
            + style->verticalInset)));
    }
}

juce::Rectangle<int> JuceSkinAdapter::getTooltipBounds (
    const juce::String& text, juce::Point<int> screenPosition, juce::Rectangle<int> parentArea)
{
    // JUCE supplies the pointer and available area in the tooltip parent's coordinates.
    auto* component = tooltipTarget.getComponent();
    const auto* surface = dynamic_cast<const PointerTooltipClient*> (component);
    const auto inOwner = [&] (juce::Component* c, juce::Rectangle<int> area)
    {
        return tooltipCoordinateParent != nullptr ? tooltipCoordinateParent->getLocalArea (c, area)
                                                   : c->localAreaToGlobal (area);
    };
    if (surface != nullptr && component->isShowing())
    {
        auto visible = inOwner (component, surface->tooltipArea()).getIntersection (parentArea);
        for (auto* p = component->getParentComponent(); p != nullptr && p != tooltipCoordinateParent.getComponent();
             p = p->getParentComponent())
            visible = visible.getIntersection (inOwner (p, p->getLocalBounds()));
        if (visible.contains (screenPosition)) parentArea = visible;
    }
    const auto placeTip = [&] (juce::Rectangle<int> bounds, int gap)
    {
        if (component == nullptr || ! component->isShowing()) return bounds;
        if (surface != nullptr)
        {
            // Prefer the outer side of the cursor so the centre of the scene stays visible.
            const auto above = bounds.withY (screenPosition.y - gap - bounds.getHeight());
            const auto below = bounds.withY (screenPosition.y + gap);
            const auto outer = screenPosition.y < parentArea.getCentreY() ? above : below;
            return parentArea.contains (outer) ? outer : bounds;
        }
        const auto target = inOwner (component, component->getLocalBounds()).getIntersection (parentArea);
        if (target.isEmpty()) return bounds;
        const auto atPointer = bounds;
        bounds = bounds.withCentre (target.getCentre());
        const auto below = bounds.withY (target.getBottom() + gap).constrainedWithin (parentArea);
        const auto above = bounds.withY (target.getY() - gap - bounds.getHeight()).constrainedWithin (parentArea);
        if (target.getCentreY() > parentArea.getCentreY() && above.getBottom() <= target.getY() - gap) return above;
        if (below.getY() >= target.getBottom() + gap) return below;
        if (above.getBottom() <= target.getY() - gap) return above;
        const auto right = bounds.withX (target.getRight() + gap).constrainedWithin (parentArea);
        if (right.getX() >= target.getRight() + gap) return right;
        const auto left = bounds.withX (target.getX() - gap - bounds.getWidth()).constrainedWithin (parentArea);
        return left.getRight() <= target.getX() - gap ? left : atPointer;
    };
    const auto fallback = juce::LookAndFeel_V4::getTooltipBounds (text, screenPosition, parentArea);
    SkinRenderContext context;
    context.bounds = parentArea.withPosition (0, 0).toFloat();
    context.contentBounds = context.bounds;
    context.primaryText = text;
    const auto controls = controlStyleFor (ancillaryProxy, SkinRenderTarget::tooltip, context);
    if (! controls || ! controls->maxWidth || ! controls->offsetX || ! controls->offsetY)
        return placeTip (fallback, 8);
    const auto clearance = juce::jlimit (0, juce::jmin (parentArea.getWidth(), parentArea.getHeight()) / 8,
                                         juce::roundToInt (*controls->offsetY));
    parentArea = parentArea.reduced (clearance);
    context.bounds = parentArea.withPosition (0, 0).toFloat();
    context.bounds.setWidth (juce::jmin (context.bounds.getWidth(), *controls->maxWidth));
    context.contentBounds = context.bounds;
    const auto style = textStyleFor (ancillaryProxy, SkinRenderTarget::tooltip, context);
    if (! style) return placeTip (fallback, juce::roundToInt (*controls->offsetY));
    const auto horizontalInset = style->horizontalInset;
    const auto verticalInset = style->verticalInset;
    const auto textWidth = juce::jmax (1.0f, context.bounds.getWidth() - horizontalInset);
    juce::AttributedString attributed;
    attributed.append (text, style->font, style->colour);
    juce::TextLayout layout;
    layout.createLayout (attributed, textWidth);
    const auto width = static_cast<int> (std::ceil (layout.getWidth() + horizontalInset));
    const auto height = static_cast<int> (std::ceil (
        juce::jmin (juce::jmax (style->font.getHeight(), layout.getHeight()),
                    style->font.getHeight() * static_cast<float> (style->maxLines)) + verticalInset));
    const auto offsetX = juce::roundToInt (*controls->offsetX);
    const auto offsetY = juce::roundToInt (*controls->offsetY);
    return placeTip (juce::Rectangle<int> (
        screenPosition.x > parentArea.getCentreX() ? screenPosition.x - width - offsetX : screenPosition.x + offsetX,
        screenPosition.y > parentArea.getCentreY() ? screenPosition.y - height - offsetY : screenPosition.y + offsetY,
        width, height).constrainedWithin (parentArea), offsetY);
}

void JuceSkinAdapter::drawPopupMenuBackground (
    juce::Graphics& graphics, int width, int height)
{
    // ImageEffectFilter paints into a separate graphics context inside the prepared window scope.
    if (popupFrameGraphics != nullptr) popupFrameGraphics = &graphics;
    popupItemIndices.clear();
    nextPopupItemIndex = 0;
    SkinRenderContext context;
    context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.menuPart = "background";
    drawBinding (graphics, ancillaryProxy, SkinRenderTarget::popupMenu,
                 std::move (context), "default", "background");
}

void JuceSkinAdapter::drawPopupMenuItem (
    juce::Graphics& graphics, const juce::Rectangle<int>& area,
    bool separator, bool active, bool highlighted, bool ticked, bool hasSubMenu,
    const juce::String& text, const juce::String& shortcut,
    const juce::Drawable* icon, const juce::Colour*)
{
    drawPopupMenuPart (graphics, area, separator, active, highlighted, ticked,
                       hasSubMenu, text, shortcut,
                       popupItemIndexFor (nullptr, separator), icon ? icon->getName() : juce::String(), icon != nullptr);
}

void JuceSkinAdapter::drawPopupMenuItemWithOptions (
    juce::Graphics& graphics, const juce::Rectangle<int>& area, bool highlighted,
    const juce::PopupMenu::Item& item, const juce::PopupMenu::Options& options)
{
    const auto hasSubMenu = item.subMenu != nullptr
        && (item.itemID == 0 || item.subMenu->getNumItems() > 0);
    auto* target = options.getTargetComponent();
    auto glyph = item.image ? item.image->getName() : juce::String();
    if (glyph.isEmpty() && dynamic_cast<juce::TextEditor*> (target))
        glyph = editorCommandIcon (item.itemID);
    drawPopupMenuPart (graphics, area, item.isSeparator, item.isEnabled,
                       highlighted, item.isTicked, hasSubMenu, item.text,
                       item.shortcutKeyDescription,
                       popupItemIndexFor (&item, item.isSeparator), glyph,
                       item.image != nullptr || dynamic_cast<juce::ComboBox*> (target) != nullptr);
}

int JuceSkinAdapter::popupItemIndexFor (
    const juce::PopupMenu::Item* item, bool separator)
{
    if (separator) return -1;
    if (item != nullptr)
    {
        const auto found = popupItemIndices.find (item);
        if (found != popupItemIndices.end()) return found->second;
        const auto index = nextPopupItemIndex++;
        popupItemIndices.emplace (item, index);
        return index;
    }
    return nextPopupItemIndex++;
}

namespace
{
SkinRenderContext popupItemContext (juce::Rectangle<int> bounds, bool active, bool highlighted,
                                    bool ticked, const juce::String& text,
                                    const juce::String& secondary, int itemIndex)
{
    SkinRenderContext context;
    context.bounds = context.contentBounds = bounds.toFloat();
    context.state.enabled = active;
    context.state.hover = highlighted;
    context.state.selected = ticked;
    context.primaryText = text;
    context.secondaryText = secondary;
    context.menuItemIndex = itemIndex;
    context.menuPart = "item";
    if (ticked) context.iconName = "checked";
    return context;
}
}

void JuceSkinAdapter::drawPopupMenuValue (
    juce::Graphics& graphics, const juce::PopupMenu::CustomComponent& row,
    bool ticked, const juce::String& text, const juce::String& value)
{
    constexpr auto target = SkinRenderTarget::popupMenu;
    auto context = popupItemContext (row.getLocalBounds(), row.isEnabled(), row.isItemHighlighted(),
                                     ticked, text, value, popupItemIndexFor (row.getItem(), false));
    setMenuColumns (context, true, false);
    if (! usesContext (row, target, "text.secondary"))
    {
        // Single-column skins share the resolved label frame with the live value.
        if (const auto style = textStyleFor (row, target, context))
        {
            auto frame = style->bounds.getIntersection (context.bounds);
            const auto amount = frame.removeFromRight (std::ceil (juce::GlyphArrangement::getStringWidth (style->font, value)));
            context.primaryTextFrame = [right = amount.getX()] (juce::Rectangle<float> area, const juce::Font& font)
            {
                return area.withRight (juce::jlimit (area.getX(), area.getRight(), right - font.getHeight() * 0.5f));
            };
            drawBinding (graphics, row, target, std::move (context));
            graphics.setFont (style->font);
            graphics.setColour (style->colour.withMultipliedAlpha (ticked ? 1.f : 0.72f));
            graphics.drawText (value, amount, juce::Justification::centredRight);
            return;
        }
        context.primaryText = text + " " + value;
    }
    drawBinding (graphics, row, target, std::move (context));
}

void JuceSkinAdapter::drawPopupMenuPart (
    juce::Graphics& graphics, const juce::Rectangle<int>& area,
    bool separator, bool active, bool highlighted, bool ticked,
    bool hasSubMenu, const juce::String& text, const juce::String& shortcut,
    int itemIndex, const juce::String& glyph, bool reserveColumn)
{
    auto context = popupItemContext (area.reduced (getPopupMenuBorderSize(), 0), active,
                                     highlighted, ticked, text, shortcut, itemIndex);
    if (separator) context.menuPart = "separator";
    setMenuColumns (context, ticked || glyph.isNotEmpty() || reserveColumn, hasSubMenu);
    if (! ticked && hasSubMenu) context.iconName = "submenu";
    if (! ticked && glyph.isNotEmpty())
    {
        context.iconPath = PlayerComponentCatalog::fallbackIconPath (glyph);
        if (context.iconPath)
        {
            context.iconPathData = PlayerComponentCatalog::fallbackIconPathData (glyph);
            if (! hasSubMenu) context.iconName = glyph;
        }
    }
    const auto itemKey = (separator ? "separator:" : "item:")
        + juce::String (itemIndex) + ":" + juce::String (area.getX())
        + ":" + juce::String (area.getY()) + ":" + text;
    drawBinding (graphics, ancillaryProxy, SkinRenderTarget::popupMenu,
                 std::move (context), "default", itemKey);
}

void JuceSkinAdapter::drawPopupMenuSectionHeader (
    juce::Graphics& graphics, const juce::Rectangle<int>& area,
    const juce::String& sectionName)
{
    SkinRenderContext context;
    context.bounds = area.toFloat();
    context.contentBounds = context.bounds;
    context.primaryText = sectionName;
    context.menuPart = "sectionHeader";
    drawBinding (graphics, ancillaryProxy, SkinRenderTarget::popupMenu,
                 std::move (context), "default", "section:" + sectionName);
}

void JuceSkinAdapter::drawPopupMenuUpDownArrow (
    juce::Graphics& graphics, int width, int height, bool isScrollUpArrow)
{
    SkinRenderContext context;
    context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.menuPart = "item";
    context.iconName = isScrollUpArrow ? "scrollUp" : "scrollDown";
    drawBinding (graphics, ancillaryProxy, SkinRenderTarget::popupMenu,
                 std::move (context), "default",
                 isScrollUpArrow ? "scrollUp" : "scrollDown");
}

void JuceSkinAdapter::drawPopupMenuColumnSeparatorWithOptions (
    juce::Graphics& graphics, const juce::Rectangle<int>& area,
    const juce::PopupMenu::Options&)
{
    SkinRenderContext context;
    context.bounds = area.toFloat();
    context.contentBounds = context.bounds;
    context.menuPart = "separator";
    drawBinding (graphics, ancillaryProxy, SkinRenderTarget::popupMenu,
                 std::move (context), "default", "columnSeparator");
}

void JuceSkinAdapter::drawTooltip (
    juce::Graphics& graphics, const juce::String& text, int width, int height)
{
    SkinRenderContext context;
    context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.primaryText = text;
    drawBinding (graphics, ancillaryProxy, SkinRenderTarget::tooltip,
                 std::move (context), "default");
}

void JuceSkinAdapter::drawTableHeaderBackground (
    juce::Graphics& graphics, juce::TableHeaderComponent& header)
{
    auto& owner = tableStyleOwner (header);
    SkinRenderContext context;
    context.bounds = header.getLocalBounds().toFloat();
    context.contentBounds = context.bounds;
    context.state = stateFor (header, header.isMouseOver (true), false);
    context.tableColumnCount = header.getNumColumns (true);
    if (const auto* table = dynamic_cast<const SkinTableListBox*> (&owner))
        if (const auto layout = table->resolvedRowLayout())
            if (const auto found = layout->slots.find ("header.surface"); found != layout->slots.end())
            {
                context.bounds = found->second;
                context.contentBounds = context.bounds;
            }
    if (! drawSlotBinding (graphics, owner, SkinRenderTarget::table,
                           "header.surface", SkinRenderTarget::surface, context))
        drawBinding (graphics, owner, SkinRenderTarget::table, std::move (context));
}

void JuceSkinAdapter::drawTableHeaderColumn (
    juce::Graphics& graphics, juce::TableHeaderComponent& header,
    const juce::String& name, int columnId, int width, int height,
    bool over, bool down, int)
{
    auto& owner = tableStyleOwner (header);
    SkinRenderContext context;
    context.bounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    context.contentBounds = context.bounds;
    context.state = stateFor (header, over, down);
    context.primaryText = name;
    context.textAlignment = columnId == 3 ? "right" : "left";
    context.tableColumnCount = header.getNumColumns (true);
    const auto textDrawn = drawSlotBinding (
        graphics, owner, SkinRenderTarget::table, "header.text",
        SkinRenderTarget::label, context, {}, juce::String (columnId));
    if (! textDrawn)
        drawBinding (graphics, owner, SkinRenderTarget::table, std::move (context));
}

void JuceSkinAdapter::drawLabel (juce::Graphics& graphics, juce::Label& label)
{
    if (dynamic_cast<juce::ComboBox*> (label.getParentComponent()) != nullptr)
        return;
    SkinRenderContext context;
    context.state = stateFor (label, label.isMouseOver (true), false);
    context.primaryText = label.getText();
    context.textAlignment = alignmentNameFor (label.getJustificationType());
    const auto componentId = label.getProperties().getWithDefault (
        SkinComponentBindings::componentIdProperty, {}).toString();
    if (const auto* descriptor = PlayerComponentCatalog::find (componentId))
        context.textAlignment = descriptor->textAlignment;
    if (componentId == "app.status")
    {
        context.secondaryText = label.getDescription();
        context.contentBounds = label.getBorderSize().subtractedFrom (label.getLocalBounds()).toFloat();
        if (auto* notification = dynamic_cast<NotificationLabel*> (&label))
        {
            context.secondaryText = notification->skinSeverity();
            context.primaryText = notification->displayText();
            context.primaryTextViewport = notification->textViewport (context.contentBounds);
        }
    }
    if (auto* metadata = dynamic_cast<PlaybackMetadataLabel*> (&label);
        metadata != nullptr && metadata->isShowing() && ! reduceMotionFor (label, SkinRenderTarget::label))
    {
        const auto speed = metricTokenFor (label, SkinRenderTarget::label, "metrics.metadata.scrollSpeed", 30.f);
        const auto pause = durationFor (label, SkinRenderTarget::label, "durations.metadata.pause", 1400);
        if (speed > 0.f)
            context.primaryTextFrame = [metadata, speed, pause] (juce::Rectangle<float> frame, const juce::Font& font)
                { return metadata->scrollingFrame (frame, font, juce::jlimit (1.f, 500.f, speed), pause * 0.001); };
    }
    if ((componentId == "transport.time" || componentId == "transport.systemTime")
        && label.getProperties()[presentationProperty].toString() == "split")
    {
        context.primaryText = label.getProperties().getWithDefault (SkinComponentBindings::elapsedTimeProperty, "0:00").toString();
        context.secondaryText = label.getProperties().getWithDefault (SkinComponentBindings::totalTimeProperty, "0:00").toString();
    }
    drawBinding (graphics, label, SkinRenderTarget::label, std::move (context));
}

bool JuceSkinAdapter::drawCustomComponent (
    juce::Graphics& graphics, const juce::Component& component,
    SkinRenderTarget target, SkinRenderContext context,
    const juce::String& instanceKey)
{
    auto state = stateFor (component, component.isMouseOver (true),
                           component.isMouseButtonDown(), context.state.selected);
    state.dragging = context.state.dragging || state.dragging;
    // Child controls paint their own focus feedback.
    state.focused = hasVisibleKeyboardFocus (component);
    context.state = state;
    return drawBinding (graphics, component, target, std::move (context), {},
                        instanceKey);
}

bool JuceSkinAdapter::drawCustomSlot (
    juce::Graphics& graphics, const juce::Component& owner,
    SkinRenderTarget ownerTarget, juce::StringRef slotName,
    SkinRenderTarget slotTarget, SkinRenderContext context,
    const juce::String& instanceKey)
{
    return drawSlotBinding (graphics, owner, ownerTarget, slotName, slotTarget,
                            std::move (context), instanceKey);
}

std::optional<SkinResolvedRowLayout> JuceSkinAdapter::rowLayoutFor (
    const juce::Component& component, SkinRenderTarget target,
    SkinRenderContext context) const
{
    auto binding = bindingFor (component, target);
    if (binding.styleEntry == nullptr || ! binding.styleEntry->renderer.rowLayout)
        binding = bindingFor (component, target, "default");
    if (binding.styleEntry == nullptr || ! binding.styleEntry->renderer.rowLayout)
        return std::nullopt;

    if (context.bounds.isEmpty()) context.bounds = component.getLocalBounds().toFloat();
    if (context.bounds.isEmpty()) return std::nullopt;
    if (context.contentBounds.isEmpty()) context.contentBounds = context.bounds;
    context.scaleFactor = juce::jmax (0.01f, renderingScaleFactorFor (component));
    if (binding.session != nullptr) binding.session->applyAppearance (context);
    SkinValidationReport report;
    auto layout = resolveSkinRowLayout (binding.styleEntry->renderer, context, report, SkinRowLayoutMode::runtime);
    if (binding.faultSink != nullptr)
        for (const auto& diagnostic : report.getDiagnostics())
            binding.faultSink->reportRenderFault (
                diagnostic, diagnostic.severity == SkinDiagnosticSeverity::warning
                    ? SkinRenderStatus::ok
                    : binding.requiredComponent ? SkinRenderStatus::fatalFault
                                                : SkinRenderStatus::recoverableFault);
    return layout;
}

std::optional<SkinResolvedControlStyle> JuceSkinAdapter::controlStyleFor (
    const juce::Component& component, SkinRenderTarget target,
    SkinRenderContext context, const juce::String& forcedStyle) const
{
    auto binding = bindingFor (component, target, forcedStyle);
    if (binding.styleEntry == nullptr || ! binding.styleEntry->renderer.controlStyle)
        binding = bindingFor (component, target, "default");
    if (binding.styleEntry == nullptr || ! binding.styleEntry->renderer.controlStyle)
        return std::nullopt;
    if (context.bounds.isEmpty()) context.bounds = component.getLocalBounds().toFloat();
    if (context.contentBounds.isEmpty()) context.contentBounds = context.bounds;
    context.scaleFactor = juce::jmax (0.01f, renderingScaleFactorFor (component));
    if (binding.session != nullptr) binding.session->applyAppearance (context);
    SkinValidationReport report;
    auto controls = resolveSkinControlStyle (binding.styleEntry->renderer, context, report);
    if (binding.faultSink != nullptr)
        for (const auto& diagnostic : report.getDiagnostics())
            binding.faultSink->reportRenderFault (
                diagnostic, diagnostic.severity == SkinDiagnosticSeverity::warning
                    ? SkinRenderStatus::ok
                    : binding.requiredComponent ? SkinRenderStatus::fatalFault
                                                : SkinRenderStatus::recoverableFault);
    return controls;
}

void JuceSkinAdapter::applyActionIcon (juce::Button& button, const juce::Component& owner,
                                       SkinRenderTarget target, juce::StringRef iconSlot,
                                       juce::StringRef textSlot, juce::StringRef glyph) const
{
    const auto* material = bindingFor (owner, target).styleEntry;
    bool hasIcon = false;
    if (material)
    {
        const auto mapped = material->slotStyles.find (juce::String (iconSlot));
        if (mapped != material->slotStyles.end())
            if (const auto* icon = bindingFor (button, SkinRenderTarget::textButton, mapped->second).styleEntry)
            {
                // A dedicated button may draw its own fixed glyph. A partial
                // icon set needs a text fallback for its missing actions.
                const auto first = icon->slotStyles.lower_bound ("icon.");
                hasIcon = first == icon->slotStyles.end() || ! first->first.startsWith ("icon.")
                    || icon->findIconSlot (juce::String (glyph)) != icon->slotStyles.end()
                    || icon->renderer.contextPaths.contains ("icon.name")
                    || icon->renderer.contextPaths.contains ("icon.path");
            }
    }
    button.getProperties().set (SkinComponentBindings::iconPresentationProperty, hasIcon ? "only" : "text");
    button.getProperties().set (SkinComponentBindings::iconNameProperty, hasIcon ? juce::String (glyph) : juce::String {});
    applySlotStyle (button, owner, target, hasIcon ? iconSlot : textSlot);
}

bool JuceSkinAdapter::slotUsesOwnerStyle (const juce::Component& owner, SkinRenderTarget target, juce::StringRef slot) const
{
    const auto* style = bindingFor (owner, target).styleEntry;
    if (style == nullptr) return false;
    const auto found = style->slotStyles.find (juce::String (slot));
    return found != style->slotStyles.end() && bindingFor (owner, target, found->second).styleEntry == style;
}

bool JuceSkinAdapter::hasSlotStyle (const juce::Component& owner, SkinRenderTarget target, juce::StringRef slot) const
{
    const auto binding = bindingFor (owner, target);
    return binding.styleEntry && binding.styleEntry->slotStyles.contains (juce::String (slot));
}

void JuceSkinAdapter::applySlotStyle (juce::Component& child, const juce::Component& owner,
                                     SkinRenderTarget ownerTarget, juce::StringRef slot, juce::StringRef fallback) const
{
    const auto binding = bindingFor (owner, ownerTarget);
    if (binding.styleEntry == nullptr) return;
    auto found = binding.styleEntry->slotStyles.find (juce::String (slot));
    if (found == binding.styleEntry->slotStyles.end() && ! fallback.isEmpty())
        found = binding.styleEntry->slotStyles.find (juce::String (fallback));
    const auto style = found != binding.styleEntry->slotStyles.end() ? found->second : juce::String ("default");
    if (child.getProperties().getWithDefault (styleProperty, {}).toString() == style) return;
    child.getProperties().set (styleProperty, style);
    child.resized();
    child.repaint();
}

void JuceSkinAdapter::configureListBox (juce::ListBox& list) const
{
    list.setOutlineThickness (0);
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
}

void JuceSkinAdapter::configureListContentClip (juce::ListBox& list, SkinRenderTarget target) const
{
    for (auto* child : list.getChildren())
        if (child->getCachedComponentImage() == nullptr)
            child->setCachedComponentImage (new SkinListContentPainter (*child, list, target));
}

void JuceSkinAdapter::clipListContent (juce::Graphics& graphics, const juce::ListBox& list,
                                      const juce::Component& child, SkinRenderTarget target) const
{
    const auto binding = bindingFor (list, target);
    if (binding.styleEntry == nullptr || binding.styleEntry->renderer.contentClip.isEmpty()) return;
    SkinRenderContext context;
    context.bounds = context.contentBounds = list.getLocalBounds().toFloat();
    context.scaleFactor = juce::jmax (0.01f, renderingScaleFactorFor (list));
    context.state = stateFor (list, list.isMouseOver (true), false);
    context.state.focused = hasVisibleKeyboardFocus (list);
    if (auto* model = list.getListBoxModel()) context.tableRowCount = model->getNumRows();
    if (const auto* table = dynamic_cast<const juce::TableListBox*> (&list))
        context.tableColumnCount = table->getHeader().getNumColumns (true);
    context.extraLookup = [presentation = list.getProperties().getWithDefault (presentationProperty, "table").toString()]
        (std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "table.presentation") return SkinExpressionValue (presentation);
        return std::nullopt;
    };
    const auto origin = child.getLocalPoint (&list, juce::Point<float> {});
    const auto xAxis = child.getLocalPoint (&list, juce::Point<float> { 1, 0 });
    const auto yAxis = child.getLocalPoint (&list, juce::Point<float> { 0, 1 });
    const juce::AffineTransform ownerToChild (
        xAxis.x - origin.x, yAxis.x - origin.x, origin.x,
        xAxis.y - origin.y, yAxis.y - origin.y, origin.y);
    auto& sink = binding.faultSink != nullptr ? *binding.faultSink : nullFaultSink();
    if (binding.session != nullptr) binding.session->applyAppearance (context);
    renderer.clipContent (graphics, binding.styleEntry->renderer, context, ownerToChild,
                          binding.requiredComponent, sink);
}

bool JuceSkinAdapter::drawListBoxBackground (
    juce::Graphics& graphics, juce::ListBox& list,
    int rowCount, int columnCount)
{
    SkinRenderContext context;
    context.state = stateFor (list, list.isMouseOver (true), false);
    context.tableRowCount = juce::jmax (0, rowCount);
    context.tableColumnCount = juce::jmax (0, columnCount);
    context.repeatItemCount = context.tableColumnCount;
    if (const auto* table = dynamic_cast<const juce::TableListBox*> (&list))
    {
        const auto& header = table->getHeader();
        for (int i = 0; i < header.getNumColumns (true); ++i)
            context.repeatLabels.add (header.getColumnName (header.getColumnIdOfIndex (i, true)));
    }
    return drawBinding (graphics, list, SkinRenderTarget::table,
                        std::move (context));
}

namespace
{
SkinRenderContext tableRowContext (int rowNumber, SkinControlState state,
                                   const JuceSkinAdapter::TableRowText& row, bool available = true,
                                   bool playing = false, bool favourite = false, int dropEdge = 0,
                                   bool animating = false, double playbackSeconds = 0.0)
{
    SkinRenderContext context;
    context.state = state;
    context.primaryText = row.title;
    context.secondaryText = row.location;
    context.normalisedValue = animating ? 1.0 : 0.0;
    context.extraLookup = [row, rowNumber, selected = state.selected, available, playing, favourite, dropEdge, animating, playbackSeconds]
                          (std::string_view path)
        -> std::optional<SkinExpressionValue>
    {
        if (path == "row.index")
            return SkinExpressionValue (static_cast<double> (rowNumber));
        if (path == "row.selected") return SkinExpressionValue (selected);
        if (path == "row.playing") return SkinExpressionValue (playing);
        if (path == "row.animating") return SkinExpressionValue (animating);
        if (path == "row.playbackSeconds") return SkinExpressionValue (playing ? playbackSeconds : 0.0);
        if (path == "row.favourite") return SkinExpressionValue (favourite);
        if (path == "row.dropEdge") return SkinExpressionValue (static_cast<double> (dropEdge));
        if (path == "row.available") return SkinExpressionValue (available);
        if (path == "row.title") return SkinExpressionValue (row.title);
        if (path == "row.location") return SkinExpressionValue (row.location);
        if (path == "row.artist") return SkinExpressionValue (row.artist);
        if (path == "row.album") return SkinExpressionValue (row.album);
        if (path == "row.duration") return SkinExpressionValue (row.duration);
        return std::nullopt;
    };
    return context;
}

SkinRenderContext tableCellContext (SkinRenderContext context, juce::Rectangle<float> bounds,
                                    const juce::String& columnId, const juce::String& text,
                                    const juce::String& alignment)
{
    context.bounds = context.contentBounds = bounds;
    context.primaryText = text;
    context.textAlignment = alignment;
    context.extraLookup = [lookup = std::move (context.extraLookup), columnId] (
        std::string_view path) -> std::optional<SkinExpressionValue>
    {
        if (path == "column.id") return SkinExpressionValue (columnId);
        return lookup (path);
    };
    return context;
}
}

std::optional<JuceSkinAdapter::TextStyle> JuceSkinAdapter::tableCellTextStyleFor (
    const juce::ListBox& list, int rowNumber, bool selected, const TableRowText& row,
    juce::Rectangle<float> bounds, const juce::String& columnId, const juce::String& text,
    const juce::String& alignment) const
{
    auto context = tableRowContext (rowNumber, stateFor (list, false, false, selected), row);
    return slotTextStyleFor (list, SkinRenderTarget::table, "cell." + columnId,
        tableCellContext (std::move (context), bounds, columnId, text, alignment));
}

void JuceSkinAdapter::drawListBoxRow (
    juce::Graphics& graphics, juce::Component& list, int rowNumber,
    int width, int height, bool selected, const juce::String& primaryText,
    const juce::String& locationText, const juce::String& durationText,
    const std::optional<ListBoxRowGeometry>& geometry, bool hovered, bool pressed,
    bool available, const juce::String& artist, const juce::String& album,
    bool playing, bool favourite, int dropEdge, bool playbackActive, double playbackSeconds)
{
    const auto animating = playing && playbackActive && ! reduceMotionFor (list, SkinRenderTarget::table);
    auto context = tableRowContext (rowNumber, stateFor (list, hovered, pressed, selected),
        { primaryText, locationText, durationText, artist, album }, available, playing, favourite,
        dropEdge, animating, playbackSeconds);
    context.bounds = context.contentBounds = { 0.0f, 0.0f, static_cast<float> (width), static_cast<float> (height) };
    const auto rowKey = "row:" + juce::String (rowNumber);
    const auto rowWidth = static_cast<float> (width);
    auto surfaceContext = context;
    if (geometry && geometry->surface)
        surfaceContext.bounds = *geometry->surface;
    else if (const auto* table = dynamic_cast<const SkinTableListBox*> (&list))
        if (const auto layout = table->resolvedRowLayout())
            surfaceContext.bounds = layout->rowSurface (rowWidth);
    surfaceContext.contentBounds = surfaceContext.bounds;
    const auto surfaceDrawn = ! surfaceContext.bounds.isEmpty() && drawSlotBinding (
        graphics, list, SkinRenderTarget::table, "row.surface",
        SkinRenderTarget::surface, surfaceContext, rowKey + ":surface");
    const auto cells = geometry.value_or (ListBoxRowGeometry::proportional (rowWidth, static_cast<float> (height)));
    const auto drawCell = [&] (juce::Rectangle<float> bounds,
                               const juce::String& columnId,
                               const juce::String& text,
                               const juce::String& alignment)
    {
        if (bounds.isEmpty()) return false;
        return drawSlotBinding (
            graphics, list, SkinRenderTarget::table, "cell." + columnId,
            SkinRenderTarget::label, tableCellContext (context, bounds, columnId, text, alignment),
            rowKey + ":" + columnId);
    };
    const auto titleDrawn = drawCell (cells.title, "title", primaryText, "left");
    const auto locationDrawn = drawCell (cells.location, "location", locationText, "left");
    const auto durationDrawn = drawCell (cells.duration, "duration", durationText, "right");
    const auto artistDrawn = drawCell (cells.artist, "artist", artist, "left");
    const auto albumDrawn = drawCell (cells.album, "album", album, "left");
    const auto indexDrawn = drawCell (cells.index, "index", juce::String (rowNumber + 1), "right");
    if (! surfaceDrawn && ! titleDrawn && ! locationDrawn && ! durationDrawn && ! artistDrawn && ! albumDrawn && ! indexDrawn)
        drawBinding (graphics, list, SkinRenderTarget::table, std::move (context));
}

std::optional<JuceSkinAdapter::ArtworkImageStyle>
JuceSkinAdapter::artworkImageStyleFor (
    const juce::Component& component, SkinRenderContext context) const
{
    return artworkLayerStyleFor (component, std::move (context), "image-clip");
}

std::optional<JuceSkinAdapter::ArtworkImageStyle>
JuceSkinAdapter::artworkAmbienceStyleFor (
    const juce::Component& component, SkinRenderContext context) const
{
    return artworkLayerStyleFor (component, std::move (context), "image-ambience");
}

std::optional<JuceSkinAdapter::ArtworkImageStyle>
JuceSkinAdapter::artworkLayerStyleFor (
    const juce::Component& component, SkinRenderContext context, juce::StringRef layerId) const
{
    RuntimeBinding binding;
    try
    {
        binding = bindingFor (component, SkinRenderTarget::artwork);
    }
    catch (...)
    {
        return std::nullopt;
    }
    if (binding.styleEntry == nullptr)
        return std::nullopt;

    const auto found = std::find_if (
        binding.styleEntry->renderer.baseLayers.begin(),
        binding.styleEntry->renderer.baseLayers.end(),
        [layerId] (const SkinRenderLayer& layer) { return layer.id == layerId; });
    if (found == binding.styleEntry->renderer.baseLayers.end()
        || found->primitive != SkinPrimitive::roundedRectangle)
        return std::nullopt;

    if (context.bounds.isEmpty())
        context.bounds = component.getLocalBounds().toFloat();
    if (context.contentBounds.isEmpty())
        context.contentBounds = context.bounds;
    context.scaleFactor = juce::jmax (0.01f, renderingScaleFactorFor (component));
    if (binding.session != nullptr) binding.session->applyAppearance (context);
    auto state = stateFor (component, component.isMouseOver (true),
                           component.isMouseButtonDown(), context.state.selected);
    state.dragging = context.state.dragging || state.dragging;
    context.state = state;
    const auto layer = layerWithVariants (binding.styleEntry->renderer, *found, state);
    const auto expressionContext = expressionContextFor (context);
    auto bounds = resolvedFrameFor (layer, context, expressionContext);
    if (! std::isfinite (bounds.getX()) || ! std::isfinite (bounds.getY())
        || ! std::isfinite (bounds.getWidth()) || ! std::isfinite (bounds.getHeight())
        || bounds.isEmpty())
        return std::nullopt;

    auto radius = static_cast<float> (resolvedProperty<double> (
        layer, "radius", expressionContext, bounds).value_or (0.0));
    if (! std::isfinite (radius))
        return std::nullopt;
    radius = juce::jlimit (0.0f,
                           juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f,
                           radius);
    return ArtworkImageStyle {
        bounds, radius,
        resolvedProperty<bool> (layer, "clip", expressionContext, bounds).value_or (false),
        static_cast<float> (juce::jlimit (0.0, 1.0,
            resolvedProperty<double> (layer, "opacity", expressionContext, bounds).value_or (1.0))),
        resolvedProperty<bool> (layer, "visible", expressionContext, bounds).value_or (true)
    };
}
