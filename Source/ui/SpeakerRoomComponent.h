#pragma once

#include "SpatialRoomView.h"
#include "audio/OutputLayout.h"
#include <optional>
#include <juce_gui_basics/juce_gui_basics.h>

class ConsoleMixerComponent;

class SpeakerRoomComponent final : public juce::Component
{
public:
    explicit SpeakerRoomComponent (ConsoleMixerComponent&);
    void open (juce::Component& host, juce::Component& trigger);
    void sync();
    bool showsObjects() const { return objects.isVisible() && (objects.getToggleState() || combined.getToggleState()); }
    bool editing() const { return panner.getToggleState(); }
    ~SpeakerRoomComponent() override;
    void refreshMeters();
    void dismiss();
    std::function<void()> onDismiss;
    void resized() override;
    void paint (juce::Graphics&) override;
    bool hitTest (int x, int y) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    juce::MouseCursor getMouseCursor() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    struct Editor;
    void resetCamera();
    void syncEditor();
    void layoutSidebar();
    void changeMode();
    std::unique_ptr<Editor> editor;
    ConsoleMixerComponent& mixer;
    juce::Component::SafePointer<juce::Component> opener;
    juce::TextButton speakers { "Speakers" }, objects { "Objects" }, combined { "Combined" };
    juce::TextButton panner { "Controls" };
    juce::TextButton reset { "Reset view" };
    juce::Rectangle<int> scene;
    PlotCamera camera, dragStart;
    std::optional<SpatialRoom::View> room;
    OutputLayout roomLayout = OutputLayout::stereo;
    bool orbiting = false, draggingSource = false;
};
