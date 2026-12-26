#pragma once

#include "PluginEditorOcclusion.h"
#include "skin/SkinComponentBindings.h"
#include "skin/SkinLayoutEngine.h"
#include "skin/SkinManager.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <map>
#include <memory>

class JuceSkinAdapter;
class NotificationLabel;

class SkinLayoutHost
{
public:
    SkinLayoutHost (SkinManager&, SkinComponentBindings&);
    ~SkinLayoutHost();

    bool apply (SkinLayoutEntry, juce::Rectangle<int> bounds, float scaleFactor,
                SkinValidationReport&, std::optional<WorkspaceMode> workspace = {}, SkinLayoutState state = {},
                std::shared_ptr<SkinSession> session = {});
    void clear();
    void revealComponent (juce::Component&);
    void setTransientOpacity (juce::Component&, float opacity) const;
    void layoutNotification (NotificationLabel&, juce::Component& close, const JuceSkinAdapter&);
    [[nodiscard]] const juce::Component* queueDrawer() const;
    [[nodiscard]] juce::Component* effectPopover() const;
    void positionEffectPopover (juce::Rectangle<int> anchor);
    [[nodiscard]] bool inspectorOpensOnLeft() const;
    [[nodiscard]] PluginEditorOcclusion* occludingOverlay() const;
    void animateNextContentChange();
    void finishAnimations();
    void refreshAppearance();
    [[nodiscard]] juce::Colour backgroundColour() const;
    static juce::Colour resolveBackdrop (SkinSession&, const juce::String& rootStyle,
                                         juce::Rectangle<float> bounds, float scaleFactor);
    void animateContentReplacement (juce::Component& outgoing, const std::function<void()>& replace);
    [[nodiscard]] std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() const;
    [[nodiscard]] bool isAnimationDriveActive() const noexcept;
    [[nodiscard]] static uint64_t workspaceEntryFor (const juce::Component&);
    [[nodiscard]] juce::String ancillaryStyleFor (SkinRenderTarget) const;

private:
    class SkinSceneComponent;
    struct OriginalComponentState;
    struct Runtime;
    struct MotionState;

    void captureOriginalStates();
    void restoreOriginalStates (const Runtime* next = nullptr);
    bool attachRuntime (Runtime&, SkinValidationReport&);
    void detachRuntime (Runtime&);

    SkinManager& manager;
    SkinComponentBindings& bindings;
    std::unique_ptr<SkinSceneComponent> scene;
    std::map<juce::Component*, OriginalComponentState> originalStates;
    std::unique_ptr<Runtime> runtime;
    std::unique_ptr<MotionState> motion;
    bool contentMotionRequested = false;
};
