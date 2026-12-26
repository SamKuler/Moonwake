#include "PluginEditorHost.h"
#include "JuceSkinAdapter.h"

#if JUCE_MAC
#include "PluginEditorNativeClip.h"
#endif

namespace
{
struct EditorLayout
{
    explicit EditorLayout (const PluginEditorHost& host, int width)
    {
        if (const auto* skin = dynamic_cast<const JuceSkinAdapter*> (&host.getLookAndFeel()))
        {
            const auto metric = [&] (const char* key, float fallback)
                { return skin->metricTokenFor (host, SkinRenderTarget::effectChain, key, fallback); };
            padding = juce::roundToInt (juce::jlimit (0.f, 48.f, metric ("metrics.effects.editorPadding", 0.f)));
            padding = juce::jmin (padding, juce::jmax (0, (width - 1) / 2));
            align = juce::jlimit (0.f, 1.f, metric ("metrics.effects.editorAlignment", 0.5f));
        }
        available = juce::jmax (0, width - 2 * padding);
    }

    int padding = 0, available = 0;
    float align = 0.5f;
};
}

class PluginEditorHost::EditorWindow final : public juce::DocumentWindow
{
public:
    explicit EditorWindow (PluginEditorHost& host)
        : DocumentWindow (host.processor.getName(), host.findColour (juce::ResizableWindow::backgroundColourId), closeButton), owner (host)
    {
        setUsingNativeTitleBar (true);
        setResizable (owner.editor->isResizable(), false);
        setConstrainer (&editorConstraints);
    }
    ~EditorWindow() override { setConstrainer (nullptr); }
    void closeButtonPressed() override { owner.dock(); }
private:
    class EditorConstraints final : public juce::BorderedComponentBoundsConstrainer
    {
    public:
        explicit EditorConstraints (EditorWindow& value) : window (value) {}
        juce::ComponentBoundsConstrainer* getWrappedConstrainer() const override
        {
            auto* content = dynamic_cast<juce::AudioProcessorEditor*> (window.getContentComponent());
            return content != nullptr ? content->getConstrainer() : nullptr;
        }
        juce::BorderSize<int> getAdditionalBorder() const override
        {
            const auto contentBorder = window.getContentComponentBorder();
            if (const auto* peer = window.getPeer())
                if (const auto frame = peer->getFrameSizeIfPresent()) return frame->addedTo (contentBorder);
            return contentBorder;
        }
    private:
        EditorWindow& window;
    };
    PluginEditorHost& owner;
    EditorConstraints editorConstraints { *this };
};

PluginEditorHost::PluginEditorHost (juce::AudioProcessor& value, const PluginControlScope&) : processor (value)
{
    setColour (juce::ResizableWindow::backgroundColourId, juce::Colours::black);
    editor.reset (processor.createEditorAndMakeActive());
    if (editor == nullptr)
        editor = std::make_unique<juce::GenericAudioProcessorEditor> (processor);
    preferredEditorSize = { editor->getWidth(), editor->getHeight() };
    // Preserve the plug-in's own drawing when it becomes a rack child.
    editor->setLookAndFeel (&editor->getLookAndFeel());
    editor->addComponentListener (this);
   #if JUCE_MAC
    nativeContent = createNativePluginEditorContent (*editor);
    nativeContent->addComponentListener (this);
   #endif
    viewport.setViewedComponent (&dockedComponent(), false);
    viewport.setWantsKeyboardFocus (false);
    viewport.setScrollBarsShown (false, true);
    addAndMakeVisible (viewport);
    juce::Desktop::getInstance().addFocusChangeListener (this);
}

PluginEditorHost::~PluginEditorHost()
{
    const PluginControlScope control;
    cancelPendingUpdate();
    juce::Desktop::getInstance().removeFocusChangeListener (this);
    editor->removeComponentListener (this);
    window.reset();
    viewport.setViewedComponent (nullptr, false);
   #if JUCE_MAC
    nativeContent->removeComponentListener (this);
    nativeContent.reset();
   #endif
    processor.editorBeingDeleted (editor.get());
    editor.reset();
}

void PluginEditorHost::applySkin (const JuceSkinAdapter& skin)
{
    const auto background = skin.colourTokenFor (*this, SkinRenderTarget::effectChain,
                                                  "colors.effects.editorBackground", juce::Colours::black);
    setColour (juce::ResizableWindow::backgroundColourId, background);
    if (window) window->setBackgroundColour (background);
}

void PluginEditorHost::resized()
{
    const EditorLayout layout (*this, getWidth());
    const auto width = juce::jmin (layout.available, dockedComponent().getWidth());
    const auto offset = static_cast<int> (static_cast<float> (layout.available - width) * layout.align);
    viewport.setBounds (layout.padding + offset, layout.padding, width, juce::jmax (0, getHeight() - 2 * layout.padding));
}

juce::Component& PluginEditorHost::dockedComponent() const
{
   #if JUCE_MAC
    return *nativeContent;
   #else
    return *editor;
   #endif
}

int PluginEditorHost::requiredHeight (int width) const
{
    if (floating) return 0;
    const EditorLayout layout (*this, width);
    return dockedComponent().getHeight() + 2 * layout.padding
        + (dockedComponent().getWidth() > layout.available ? viewport.getScrollBarThickness() : 0);
}

void PluginEditorHost::fitToRack (int width)
{
    if (floating || width <= 0) return;
    width = EditorLayout (*this, width).available;
    // Negotiate only when the rack width changes. Plug-in resize replies update
    // the displayed size without starting another size request.
    if (requestedRackWidth != width)
    {
        requestedRackWidth = width;
        if (editor->isResizable())
        {
            const juce::ScopedValueSetter<bool> fitting (fittingEditor, true);
            editor->setBoundsConstrained ({ 0, 0, width, editor->getHeight() });
        }
    }
    resized();
}

void PluginEditorHost::setOccludingOverlay (PluginEditorOcclusion* overlay)
{
   #if JUCE_MAC
    occludingOverlay = overlay;
    setNativePluginEditorOccludingOverlay (*nativeContent, floating ? nullptr : overlay);
   #else
    juce::ignoreUnused (overlay);
   #endif
}

void PluginEditorHost::dock()
{
    const PluginControlScope control;
    if (window != nullptr)
    {
        window->clearContentComponent();
        window->setVisible (false);
    }
    floating = false;
    requestedRackWidth = 0;
    viewport.setViewedComponent (&dockedComponent(), false);
   #if JUCE_MAC
    setNativePluginEditorOccludingOverlay (*nativeContent, occludingOverlay.getComponent());
   #endif
    if (onPlacementChanged) onPlacementChanged();
}

void PluginEditorHost::showWindow()
{
    if (! floating)
    {
       #if JUCE_MAC
        setNativePluginEditorOccludingOverlay (*nativeContent, nullptr);
       #endif
        viewport.setViewedComponent (nullptr, false);
        if (window == nullptr) window = std::make_unique<EditorWindow> (*this);
        floating = true;
        {
            const juce::ScopedValueSetter<bool> fitting (fittingEditor, true);
            editor->setBoundsConstrained ({ editor->getX(), editor->getY(), preferredEditorSize.x, preferredEditorSize.y });
        }
        window->setContentNonOwned (editor.get(), true);
        window->centreWithSize (window->getWidth(), window->getHeight());
    }
    window->setVisible (true);
    window->toFront (true);
    if (onPlacementChanged) onPlacementChanged();
}

void PluginEditorHost::componentMovedOrResized (juce::Component& component, bool, bool wasResized)
{
    if (wasResized && ! fittingEditor)
    {
        if (&component == editor.get())
            preferredEditorSize = { editor->getWidth(), editor->getHeight() };
        // VST3 resizeView commits its embedded view after notifying component listeners.
        // Refitting here would change the outer editor while that commit is still in flight.
        triggerAsyncUpdate();
    }
}

void PluginEditorHost::handleAsyncUpdate()
{
    resized();
    if (onSizeChanged) onSizeChanged();
}

void PluginEditorHost::globalFocusChanged (juce::Component* focused)
{
    if (floating || focused == nullptr || ! editor->isParentOf (focused)) return;
    auto control = editor->getLocalArea (focused, focused->getLocalBounds());
    const auto view = viewport.getViewArea();
    if (control.getX() < view.getX()) viewport.setViewPosition (control.getX(), 0);
    else if (control.getRight() > view.getRight())
        viewport.setViewPosition (control.getRight() - view.getWidth(), 0);
    if (onEditorFocusChanged)
        onEditorFocusChanged (getLocalArea (&dockedComponent(), control));
}

void PluginEditorHost::revealFocusedControl()
{
    globalFocusChanged (juce::Component::getCurrentlyFocusedComponent());
}
