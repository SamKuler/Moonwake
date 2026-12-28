#include "PluginEditorNativeClip.h"
#include "i18n/TranslationManager.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

@interface MoonwakePluginClipView : NSClipView
{
    juce::RectangleList<int> visibleRegions;
    juce::RectangleList<int> hitRegions;
    CAShapeLayer* occlusionMask;
}
- (void)setVisibleRegions:(const juce::RectangleList<int>&)regions tooltip:(const juce::RectangleList<int>&)tip;
@end

@implementation MoonwakePluginClipView
- (BOOL)isFlipped { return YES; }
- (BOOL)wantsUpdateLayer { return YES; }

- (void)dealloc
{
    [occlusionMask release];
    [super dealloc];
}

- (void)setVisibleRegions:(const juce::RectangleList<int>&)regions tooltip:(const juce::RectangleList<int>&)tip
{
    // The JUCE tooltip paints above the native view but passes input through it.
    hitRegions = regions;
    visibleRegions = regions;
    if (! tip.isEmpty()) visibleRegions.subtract (tip);
    [self setNeedsDisplay:YES];
}

- (void)updateLayer
{
    [super updateLayer];
    auto* layer = [self layer];
    const auto complete = visibleRegions.getRectangle (0);
    if (visibleRegions.getNumRectangles() == 1 && NSEqualRects ([self bounds],
        NSMakeRect (complete.getX(), complete.getY(), complete.getWidth(), complete.getHeight())))
    {
        [layer setMask:nil];
        return;
    }
    if (occlusionMask == nil)
    {
        occlusionMask = [[CAShapeLayer alloc] init];
        [occlusionMask setFillColor:[[NSColor blackColor] CGColor]];
        [occlusionMask setFillRule:kCAFillRuleNonZero];
    }
    const auto layerBounds = [layer bounds];
    const auto maskBounds = CGRectMake (0, 0, layerBounds.size.width, layerBounds.size.height);
    auto path = CGPathCreateMutable();
    for (const auto& rectangle : visibleRegions)
    {
        const auto visible = NSMakeRect (rectangle.getX(), rectangle.getY(), rectangle.getWidth(), rectangle.getHeight());
        const auto converted = NSRectToCGRect ([self convertRectToLayer:visible]);
        CGPathAddRect (path, nullptr, CGRectOffset (converted, -layerBounds.origin.x, -layerBounds.origin.y));
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [occlusionMask setBounds:maskBounds];
    [occlusionMask setFrame:layerBounds];
    [occlusionMask setPath:path];
    [layer setMask:occlusionMask];
    [CATransaction commit];
    CGPathRelease (path);
}

- (NSView*)hitTest:(NSPoint)point
{
    // AppKit supplies hit-test points in the superview's coordinate system.
    const auto local = [self convertPoint:point fromView:[self superview]];
    for (const auto& rectangle : hitRegions)
        if (NSPointInRect (local, NSMakeRect (rectangle.getX(), rectangle.getY(), rectangle.getWidth(), rectangle.getHeight())))
            return [super hitTest:point];
    return nil;
}
@end

namespace
{
// A child JUCE peer keeps every native plug-in subview inside one AppKit clip,
// including AU views delivered asynchronously after the editor is constructed.
class NativeEditorContent final : public juce::Component,
                                  private juce::ComponentMovementWatcher,
                                  private juce::KeyListener
{
public:
    explicit NativeEditorContent (juce::AudioProcessorEditor& value)
        : ComponentMovementWatcher (this), editor (value), clip ([[MoonwakePluginClipView alloc] init])
    {
        [clip setDrawsBackground:NO];
        [clip setWantsLayer:YES];
        if (@available (macOS 14.0, *)) [clip setClipsToBounds:YES];
        setWantsKeyboardFocus (true);
        I18n::bind (*this, [this]
        {
            setName (I18n::tr ("studio.plugInEditor"));
        });
        juce::AccessibilityHandler::setNativeChildForComponent (*this, clip);
        editor.setVisible (false);
        editor.addComponentListener (this);
        editor.addKeyListener (this);
        setSize (editor.getWidth(), editor.getHeight());
    }

    ~NativeEditorContent() override
    {
        overlayWatcher.reset();
        editor.removeComponentListener (this);
        editor.removeKeyListener (this);
        juce::AccessibilityHandler::setNativeChildForComponent (*this, nullptr);
        detach();
        [clip release];
    }

    void setOccludingOverlay (PluginEditorOcclusion* overlay)
    {
        if (occludingOverlay.getComponent() != overlay)
        {
            overlayWatcher.reset();
            occludingOverlay = overlay;
            if (overlay != nullptr)
                overlayWatcher = std::make_unique<OverlayWatcher> (*this, *overlay);
        }
        update();
    }

private:
    class OverlayWatcher final : public juce::ComponentMovementWatcher,
                                 private juce::ChangeListener
    {
    public:
        OverlayWatcher (NativeEditorContent& content, PluginEditorOcclusion& overlay)
            : ComponentMovementWatcher (&overlay), owner (content), source (&overlay)
        { source->addChangeListener (this); }
        ~OverlayWatcher() override
        { if (source != nullptr) source->removeChangeListener (this); }

        void componentMovedOrResized (bool, bool) override { owner.update(); }
        void componentPeerChanged() override { owner.update(); }
        void componentVisibilityChanged() override { owner.update(); }
        void componentBeingDeleted (juce::Component& component) override
        {
            const auto overlayDeleted = getComponent() == &component;
            ComponentMovementWatcher::componentBeingDeleted (component);
            if (overlayDeleted)
            {
                source->removeChangeListener (this);
                source = nullptr;
                owner.occludingOverlay = nullptr;
                owner.update();
            }
        }

    private:
        void changeListenerCallback (juce::ChangeBroadcaster*) override { owner.update(); }
        NativeEditorContent& owner;
        juce::ChangeBroadcaster* source = nullptr;
    };

    using juce::Component::keyPressed;
    void focusGainedWithDirection (FocusChangeType, FocusChangeDirection direction) override
    {
        if (leavingEditor) return;
        auto traverser = editor.createKeyboardFocusTraverser();
        const auto controls = traverser->getAllComponents (&editor);
        if (! controls.empty())
            (direction == FocusChangeDirection::backward ? controls.back() : controls.front())->grabKeyboardFocus();
        else if (auto* peer = editor.getPeer())
            [[clip window] makeFirstResponder:static_cast<NSView*> (peer->getNativeHandle())];
    }

    bool keyPressed (const juce::KeyPress& key, juce::Component*) override
    {
        if (! attached || ! key.isKeyCode (juce::KeyPress::tabKey)) return false;
        auto traverser = editor.createKeyboardFocusTraverser();
        const auto controls = traverser->getAllComponents (&editor);
        auto* current = juce::Component::getCurrentlyFocusedComponent();
        const auto forward = ! key.getModifiers().isShiftDown();
        if (! controls.empty() && current != (forward ? controls.back() : controls.front())) return false;
        const juce::ScopedValueSetter<bool> leaving (leavingEditor, true);
        grabKeyboardFocus();
        moveKeyboardFocusToSibling (forward);
        return true;
    }

    void detach()
    {
        if (attached) editor.removeFromDesktop();
        attached = false;
        [clip removeFromSuperview];
    }

    void update()
    {
        if (updating) return;
        const juce::ScopedValueSetter<bool> inUpdate (updating, true);
        auto* peer = getPeer();
        if (peer == nullptr)
        {
            detach();
            return;
        }
        auto* peerView = static_cast<NSView*> (peer->getNativeHandle());
        if ([clip superview] != peerView)
        {
            detach();
            [peerView addSubview:clip];
        }
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (! attached)
        {
            editor.addToDesktop (0, clip);
            attached = true;
        }
        editor.setTopLeftPosition (0, 0);
        editor.setVisible (isShowing());
        // Plug-in drawing and input both use the editor's native coordinates.
        auto visible = getLocalBounds();
        for (auto* parent = getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
            visible = visible.getIntersection (getLocalArea (parent, parent->getLocalBounds()));
        juce::RectangleList<int> visibleRegions (visible);
        auto* overlay = occludingOverlay.getComponent();
        if (overlay != nullptr && overlay->isShowing() && overlay->getPeer() == peer)
            for (const auto& region : overlay->getRegions())
                visibleRegions.subtract (getLocalArea (overlay, region));
        visibleRegions.consolidate();
        const auto area = peer->getAreaCoveredBy (*this);
        const auto frame = NSMakeRect (area.getX() + visible.getX(), area.getY() + visible.getY(),
                                      visible.getWidth(), visible.getHeight());
        [clip setFrame:frame];
        [clip setBounds:NSMakeRect (visible.getX(), visible.getY(), visible.getWidth(), visible.getHeight())];
        const auto tooltip = overlay != nullptr ? overlay->tooltipRegionsIn (*this) : juce::RectangleList<int>{};
        [clip setVisibleRegions:visibleRegions tooltip:tooltip];
        [clip setHidden:! isShowing() || visible.isEmpty()];
        [CATransaction commit];
    }

    void componentMovedOrResized (bool, bool) override { update(); }
    void componentPeerChanged() override { update(); }
    void componentVisibilityChanged() override { update(); }
    void componentMovedOrResized (juce::Component& component, bool moved, bool resized) override
    {
        if (&component == &editor)
        {
            if (resized) setSize (editor.getWidth(), editor.getHeight());
            return;
        }
        ComponentMovementWatcher::componentMovedOrResized (component, moved, resized);
        // Ancestor resizing changes the clip even when the editor's own frame stays fixed.
        update();
    }

    juce::AudioProcessorEditor& editor;
    MoonwakePluginClipView* clip;
    juce::Component::SafePointer<PluginEditorOcclusion> occludingOverlay;
    std::unique_ptr<OverlayWatcher> overlayWatcher;
    bool updating = false;
    bool attached = false;
    bool leavingEditor = false;
};
}

std::unique_ptr<juce::Component> createNativePluginEditorContent (juce::AudioProcessorEditor& editor)
{
    return std::make_unique<NativeEditorContent> (editor);
}

void setNativePluginEditorOccludingOverlay (juce::Component& content, PluginEditorOcclusion* overlay)
{
    static_cast<NativeEditorContent&> (content).setOccludingOverlay (overlay);
}
