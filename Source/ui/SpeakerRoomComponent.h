#pragma once

#include "PointerTooltipClient.h"
#include "SpatialRoomView.h"
#include "audio/OutputLayout.h"
#include "audio/ObjectMix.h"
#include <optional>
#include <juce_gui_basics/juce_gui_basics.h>

class ConsoleMixerComponent;
namespace Spatial { struct Settings; }

class SpeakerRoomComponent final : public juce::Component, public PointerTooltipClient
{
public:
    explicit SpeakerRoomComponent (ConsoleMixerComponent&);
    void setInspectorStyleSource (juce::Component& source) { inspectorStyleSource = &source; }
    void open (juce::Component& host, juce::Component& trigger);
    void showRenderingControls();
    void showMonitorControls();
    void sync();
    bool showsObjects() const { return objects.isEnabled() && (objects.getToggleState() || combined.getToggleState()); }
    bool controlsOpen() const { return showControls; }
    ~SpeakerRoomComponent() override;
    void refreshMeters();
    void dismiss();
    std::function<void()> onDismiss;
    void resized() override;
    void paint (juce::Graphics&) override;
    juce::Rectangle<int> tooltipArea() const override { return room ? room->fieldBounds() : scene; }
    juce::String getTooltip() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    juce::MouseCursor getMouseCursor() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    friend class ConsoleMixerTests;
    struct Editor;
    struct Projection;
    Projection updateProjection (const Spatial::Settings&);
    enum class Panel { rendering, monitoring, sources, setup };
    void toggleControls();
    void setPanel (Panel, bool open = true);
    void goBack();
    void resetCamera();
    void syncEditor();
    void layoutSidebar();
    void changeMode();
    void editSpeaker (std::optional<int> channel);
    void inspectObject (uint64_t);
    void editObject (const ObjectAudio::ObjectEdit&);
    void publishObjects (const ObjectAudio::ObjectMix&);
    const ObjectAudio::Point* objectAt (juce::Point<float>) const;
    int speakerAt (juce::Point<float>) const;
    std::unique_ptr<Editor> editor;
    ConsoleMixerComponent& mixer;
    juce::Component::SafePointer<juce::Component> inspectorStyleSource;
    juce::Component::SafePointer<juce::Component> opener;
    juce::TextButton speakers { "Speakers" }, objects { "Objects" }, combined { "Combined" };
    juce::TextButton spatialTab { "Scene" }, monitorTab { "Monitor" }, panner { "Show" }, objectList { "Object list" };
    juce::TextButton reset { "Reset view" }, bypass { "Bypass spatial" };
    bool showControls = false;
    Panel activePanel = Panel::rendering, primaryPanel = Panel::rendering, previousPanel = Panel::rendering;
    juce::Rectangle<int> scene, summary;
    PlotCamera camera, dragStart;
    std::optional<SpatialRoom::View> room;
    OutputLayout roomLayout = OutputLayout::stereo;
    bool orbiting = false, draggingSource = false;
};
