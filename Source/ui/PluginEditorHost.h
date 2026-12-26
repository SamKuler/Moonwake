#pragma once

#include "PluginEditorOcclusion.h"
#include "plugins/PluginControlScope.h"
#include <juce_audio_utils/juce_audio_utils.h>

class JuceSkinAdapter;

// Owns one editor while its viewport and floating window borrow the component.
class PluginEditorHost final : public juce::Component,
                               private juce::ComponentListener,
                               private juce::FocusChangeListener,
                               private juce::AsyncUpdater
{
public:
    explicit PluginEditorHost (juce::AudioProcessor&, const PluginControlScope& = {});
    ~PluginEditorHost() override;
    void resized() override;
    void applySkin (const JuceSkinAdapter&);
    void dock();
    void fitToRack (int width);
    // Page overlay regions clip the docked native editor without resizing it.
    void setOccludingOverlay (PluginEditorOcclusion*);
    void showWindow();
    void revealFocusedControl();
    [[nodiscard]] bool isFloating() const noexcept { return floating; }
    [[nodiscard]] int requiredHeight (int width) const;
    std::function<void()> onPlacementChanged;
    // Coalesced after the plug-in has completed its native resize callback.
    std::function<void()> onSizeChanged;
    // The focus rectangle uses this host's coordinates, including the viewport offset.
    std::function<void (juce::Rectangle<int>)> onEditorFocusChanged;

private:
    class EditorWindow;
    void globalFocusChanged (juce::Component*) override;
    void handleAsyncUpdate() override;
    juce::Component& dockedComponent() const;
    void componentMovedOrResized (juce::Component&, bool, bool) override;
    juce::AudioProcessor& processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
   #if JUCE_MAC
    std::unique_ptr<juce::Component> nativeContent;
    juce::Component::SafePointer<PluginEditorOcclusion> occludingOverlay;
   #endif
    juce::Viewport viewport;
    std::unique_ptr<EditorWindow> window;
    bool floating = false;
    bool fittingEditor = false;
    int requestedRackWidth = 0;
    juce::Point<int> preferredEditorSize;
};
