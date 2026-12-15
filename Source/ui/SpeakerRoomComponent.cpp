#include "SpeakerRoomComponent.h"
#include "ConsoleMixerComponent.h"
#include "ConsoleLayout.h"
#include "JuceSkinAdapter.h"
#include "PlotCameraControls.h"
#include "OutputSpeakerPosition.h"
#include "SpatialControls.h"
#include "SkinScrollViewport.h"
#include "SpatialSpeakerSetup.h"
#include "SpatialSourceOverlay.h"
#include "audio/SpatialHeadphones.h"
#include "skin/SkinComponentBindings.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
constexpr auto mixerTarget = SkinRenderTarget::channelMixer;
using ConsoleLayout::tabWidth;
using ConsoleLayout::toolbarHeight;
constexpr int captionHeight = 26, footerHeight = 30;
using SpatialRoom::home;
using SpatialRoom::Mode;
}

struct SpeakerRoomComponent::Editor
{
    explicit Editor (ConsoleMixerComponent& owner) : controls (owner, style), mapping (owner, owner.controller, style) {}
    SpatialRoom::Style style;
    SpatialControls controls;
    SpatialSpeakerSetup mapping;
    juce::Component sidebar;
    SkinScrollViewport viewport { "Spatial controls" };
    juce::TextButton setup { "Edit speakers" };
    bool restoreObjects = false, viewChosen = false;
    SpatialSourceOverlay overlay;
    ListenerOverlay listener;
    bool turning = false;
    Spatial::Monitor monitor;
    SourceMonitorReadings readings;
    std::optional<uint64_t> outputRevision;
    bool canPan = false;
    bool headphones = false;
    bool flatStereo = false;
    std::optional<float> cachedAngle;
    Spatial::SpeakerMap cachedMap;
    int cachedSelection = -1;
};

SpeakerRoomComponent::~SpeakerRoomComponent()
{
    editor->viewport.setViewedComponent (nullptr, false);
}

SpeakerRoomComponent::SpeakerRoomComponent (ConsoleMixerComponent& owner)
    : editor (std::make_unique<Editor> (owner)), mixer (owner), camera (home)
{
    setComponentID ("master.room");
    setTitle ("Spatial audio map");
    setDescription ("Use 1, 2 and 3 to choose speakers, objects or both. Press 4 to toggle spatial controls. Drag to rotate. Scroll to zoom. Double-click to reset. Escape returns to the mixer.");
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    setWantsKeyboardFocus (true);
    const auto addToggle = [this] (juce::TextButton& button, const char* id, const char* tooltip, int order)
    {
        addAndMakeVisible (button);
        button.setComponentID (id);
        button.setTitle (button.getButtonText());
        button.setTooltip (tooltip);
        button.setExplicitFocusOrder (order);
        button.setClickingTogglesState (true);
        button.onClick = [this, &button]
        {
            if (&button != &panner)
            {
                editor->viewChosen = true;
                editor->restoreObjects = false;
                if (objects.getToggleState()) editor->setup.setToggleState (false, juce::dontSendNotification);
            }
            changeMode();
        };
    };
    addToggle (speakers, "master.speakers", "Show speakers and levels (1)", 1);
    addToggle (objects, "master.objects", "Show object positions from the source (2)", 2);
    addToggle (combined, "master.combined", "Show speakers and object positions together (3)", 3);
    for (auto* view : { &speakers, &objects, &combined }) view->setRadioGroupId (1);
    speakers.setToggleState (true, juce::dontSendNotification);
    addAndMakeVisible (reset);
    reset.setExplicitFocusOrder (4);
    auto& setup = editor->setup;
    setup.setComponentID ("spatial.editSpeakers");
    setup.setTitle ("Speaker setup");
    setup.setTooltip ("Edit speaker angles and channel assignments");
    setup.setExplicitFocusOrder (5);
    setup.setClickingTogglesState (true);
    setup.onClick = [this]
    {
        if (editor->setup.getToggleState() && objects.isVisible() && objects.getToggleState())
        {
            editor->restoreObjects = true;
            combined.setToggleState (true, juce::dontSendNotification);
        }
        editor->controls.finishDrawing();
        syncEditor();
        resized();
        repaint();
    };
    addChildComponent (setup);
    addToggle (panner, "master.panner", "Show or hide spatial controls (4)", 6);
    auto& controls = editor->controls;
    controls.setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    editor->sidebar.addChildComponent (controls);
    editor->sidebar.addChildComponent (editor->mapping);
    auto& viewport = editor->viewport;
    viewport.setComponentID ("spatial.viewport");
    viewport.setExplicitFocusOrder (7);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    viewport.setViewedComponent (&editor->sidebar, false);
    addChildComponent (viewport);
    editor->mapping.onChange = [this] { repaint(); };
    controls.onTrack = [this] (bool enable)
    {
        mixer.controller.setHeadTrackingEnabled (enable);
        syncEditor();
        repaint();
    };
    controls.onRecenter = [this]
    {
        mixer.controller.headTracking().recenter();
        syncEditor();
        repaint();
    };
    controls.onChange = [this] (Spatial::Settings settings)
    {
        mixer.controller.setSpatialSettings (settings);
        syncEditor();
        repaint();
    };
    reset.setComponentID ("master.resetView");
    reset.setTitle ("Reset view");
    reset.getProperties().set (SkinComponentBindings::iconNameProperty, "reload");
    reset.setTooltip ("Return to the front view (Home)");
    reset.onClick = [this] { resetCamera(); };
}

void SpeakerRoomComponent::open (juce::Component& host, juce::Component& trigger)
{
    opener = &trigger;
    if (mixer.masterMeter().outputLayout() == OutputLayout::stereo
        || (! mixer.controller.hasObjectPresentation() && Spatial::movable (mixer.controller.getSpatialSettings().mode)))
        panner.setToggleState (true, juce::dontSendNotification);
    host.addAndMakeVisible (*this);
    editor->viewport.setViewPosition (0, 0);
    changeMode();
    sync();
}

void SpeakerRoomComponent::dismiss()
{
    if (! isVisible()) return;
    orbiting = draggingSource = editor->turning = false;
    editor->controls.finishDrawing();
    editor->setup.setToggleState (false, juce::dontSendNotification);
    const auto restoreFocus = hasKeyboardFocus (true);
    setVisible (false);
    if (restoreFocus && opener && opener->isShowing())
        opener->grabKeyboardFocus();
    opener = nullptr;
    if (onDismiss) onDismiss();
}

void SpeakerRoomComponent::changeMode()
{
    orbiting = draggingSource = editor->turning = false;
    if (! editing())
    {
        editor->controls.finishDrawing();
        editor->setup.setToggleState (false, juce::dontSendNotification);
    }
    room.reset();
    syncEditor();
    resized();
    repaint();
}

void SpeakerRoomComponent::syncEditor()
{
    const auto previous = editor->monitor;
    editor->monitor = mixer.controller.spatialMonitor();
    if (! mixer.controller.isPlaying())
    {
        editor->monitor.peaks.fill (0);
    }
    const auto& monitor = editor->monitor;
    const auto readings = mixer.controller.getSourceMonitor();
    if (previous.input != monitor.input || previous.layout != monitor.layout
        || previous.native != monitor.native || previous.binaural != monitor.binaural
        || readings.available != editor->readings.available || readings.layout != editor->readings.layout)
        repaint (getLocalBounds().withHeight (scene.getY()));
    editor->readings = readings;
    const auto output = mixer.masterMeter().outputLayout();
    const bool stereo = output == OutputLayout::stereo;
    const bool objectSource = monitor.input == Spatial::Input::objects;
    const bool chooseView = objectSource || (monitor.input == Spatial::Input::none && ! stereo);
    for (auto* view : { &speakers, &objects, &combined }) view->setVisible (chooseView);
    if (previous.input != monitor.input)
    {
        editor->viewChosen = false;
        editor->restoreObjects = false;
    }
    if (objectSource && ! editor->viewChosen && (previous.input != monitor.input || previous.native != monitor.native))
        (monitor.native ? objects : combined).setToggleState (true, juce::dontSendNotification);
    const auto settings = mixer.controller.getSpatialSettings();
    const bool stereoInput = monitor.input == Spatial::Input::stereo || monitor.input == Spatial::Input::none;
    editor->canPan = stereoInput && output != OutputLayout::mono && output != OutputLayout::dualMono;
    editor->headphones = stereo && settings.headphones && (! stereoInput || settings.mode != Spatial::Mode::direct);
    const bool fixedPair = stereoInput && settings.mode == Spatial::Mode::virtualStereo;
    const bool canEdit = editing() && (! editor->headphones || fixedPair
                                      || (monitor.binaural && ! monitor.native && ! stereoInput));
    const bool toolbarChanged = editor->setup.isVisible() != canEdit;
    editor->setup.setVisible (canEdit);
    if (! canEdit) editor->setup.setToggleState (false, juce::dontSendNotification);
    const bool mapping = editor->setup.getToggleState();
    if (! mapping && editor->restoreObjects)
    {
        objects.setToggleState (true, juce::dontSendNotification);
        editor->restoreObjects = false;
    }
    if (mapping != editor->mapping.isVisible())
    {
        editor->viewport.setViewPosition (0, 0);
        editor->setup.setButtonText (mapping ? "Done" : "Edit speakers");
        editor->setup.setTitle (mapping ? "Finish speaker setup" : "Edit speakers");
        editor->setup.setTooltip (mapping ? "Return to playback controls (Esc)" : "Edit speaker angles and channel assignments");
    }
    const bool openingSetup = mapping && ! editor->mapping.isVisible();
    editor->mapping.setVisible (mapping);
    editor->controls.setVisible (editing() && ! mapping);
    if (mapping)
        editor->mapping.sync (editor->headphones && ! stereoInput ? monitor.layout : output,
                              editor->headphones, fixedPair && editor->headphones, openingSetup);
    editor->flatStereo = stereo && stereoInput && ! mapping && ! editor->headphones && ! Spatial::movable (settings.mode);
    const bool showReset = ! editor->flatStereo;
    if (toolbarChanged || reset.isVisible() != showReset)
    {
        reset.setVisible (showReset);
        resized();
    }
    if (editor->flatStereo)
    {
        room.reset();
        orbiting = editor->turning = draggingSource = false;
    }
    if (! editing()) return;
    if (editor->flatStereo && editor->outputRevision != mixer.controller.getAudioDeviceConfigurationRevision())
    {
        editor->outputRevision = mixer.controller.getAudioDeviceConfigurationRevision();
        editor->controls.setStereoOutputs (editor->mapping.stereoOutputs());
    }
    juce::String status;
    if (! stereo)
    {
        status = outputLayoutDisplayName (output) + juce::String::fromUTF8 ("  ·  ")
               + juce::String (getChannelCount (output)) + (output == OutputLayout::mono ? " channel" : " channels");
    }
    else if (editor->headphones && ! stereoInput)
    {
        if (! monitor.binaural) status = mixer.controller.isPlaying() ? "Stereo fallback" : "Ready";
        else if (monitor.native) status = "Native objects";
        else
        {
            const auto cause = monitor.fallback;
            const auto prefix = cause == ObjectAudio::NativeFallback::isf ? "ISF / "
                : cause == ObjectAudio::NativeFallback::unsupportedControls ? "Fallback / "
                : cause == ObjectAudio::NativeFallback::noDynamicObjects ? "Bed / " : "Virtual ";
            status = prefix + outputLayoutDisplayName (monitor.layout);
        }
    }
    editor->controls.setTracking (mixer.controller.headTracking().read());
    editor->controls.sync (settings, editor->canPan, monitor.input, status, readings);
    layoutSidebar();
}

void SpeakerRoomComponent::refreshMeters()
{
    syncEditor();
    repaint (showsObjects() || editing() ? scene.withBottom (getHeight()) : scene);
}

void SpeakerRoomComponent::sync()
{
    if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&mixer.getLookAndFeel()))
    {
        for (auto* button : { &speakers, &objects, &combined, &reset })
            skin->applySlotStyle (*button, mixer, mixerTarget, button->getComponentID(), "strip.action");
        skin->applySlotStyle (panner, mixer, mixerTarget, "master.speakers", "strip.action");
        skin->applySlotStyle (editor->setup, mixer, mixerTarget, "master.speakers", "strip.action");
        auto& style = editor->style;
        const auto token = [&] (const char* id, juce::Colour fallback)
        {
            return skin->colourTokenFor (mixer, mixerTarget, id, fallback);
        };
        const auto name = skin->slotTextStyleFor (mixer, mixerTarget, "strip.name", {});
        const auto gain = skin->slotTextStyleFor (mixer, mixerTarget, "strip.gain", {});
        const auto peak = skin->slotTextStyleFor (mixer, mixerTarget, "strip.peak", {});
        const auto action = skin->textStyleFor (panner, SkinRenderTarget::textButton, {});
        style.ink = name ? name->colour : mixer.findColour (juce::Label::textColourId);
        style.muted = peak ? peak->colour : style.ink.withMultipliedAlpha (.72f);
        style.font = action ? action->font : panner.getLookAndFeel().getTextButtonFont (panner, panner.getHeight());
        style.title = name ? name->font : style.font;
        style.gain = gain ? gain->font : style.font;
        style.peak = peak ? peak->font : style.font;
        const bool light = style.ink.getPerceivedBrightness() < .5f;
        style.well = token (light ? "colors.listening.strip.display" : "colors.studio.strip.display",
                            token ("colors.console.ledWell", mixer.findColour (juce::ResizableWindow::backgroundColourId)));
        style.surface = token (light ? "colors.listening.strip.surface" : "colors.studio.strip.surface",
                               style.well.interpolatedWith (style.ink, .06f));
        style.bed = token (light ? "colors.console.eqLightPeak2" : "colors.console.ledNominal", style.ink);
        style.height = token (light ? "colors.console.eqLightPeak3" : "colors.console.meterHeight", style.ink);
        style.bass = token (light ? "colors.console.eqLightPeak1" : "colors.console.ledWarn", style.ink);
        style.hold = token (light ? "colors.listening.noticeAlert" : "colors.console.ledHold", style.bass);
        style.clip = token (light ? "colors.console.eqLightLowShelf" : "colors.console.ledClip", style.bass);

        constexpr auto surface = SkinRenderTarget::surface;
        for (auto* panel : std::array<juce::Component*, 2> { &editor->controls, &editor->mapping })
        {
            panel->getProperties().set (JuceSkinAdapter::styleProperty, light ? "surface.consoleLightInspector" : "surface.consoleDarkInspector");
            if (! skin->hasSlotStyle (*panel, surface, "inspector.knob"))
                panel->getProperties().set (JuceSkinAdapter::styleProperty, "surface.consoleInspector");
        }
        const auto heading = skin->slotTextStyleFor (editor->controls, surface, "inspector.label", {});
        style.heading = heading ? heading->font : style.title;
        editor->controls.applySkin (*skin);
        editor->mapping.applySkin (*skin);
    }
    syncEditor();
    repaint();
}

void SpeakerRoomComponent::layoutSidebar()
{
    const auto& viewport = editor->viewport;
    const int minimum = editor->mapping.isVisible() ? editor->mapping.minimumHeight() : editor->controls.minimumHeight();
    const int height = std::max (minimum, viewport.getHeight());
    const int scrollbar = height > viewport.getHeight() ? viewport.getScrollBarThickness() : 0;
    editor->sidebar.setSize (std::max (0, viewport.getWidth() - scrollbar), height);
    editor->controls.setBounds (editor->sidebar.getLocalBounds());
    editor->mapping.setBounds (editor->sidebar.getLocalBounds());
}

void SpeakerRoomComponent::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop (toolbarHeight).withTrimmedLeft (tabWidth).reduced (2, 2);
    const auto action = [&] (juce::Button& button, int width)
    {
        if (! button.isVisible()) return;
        button.setBounds (header.removeFromRight (width));
        header.removeFromRight (8);
    };
    action (panner, 78);
    action (editor->setup, 100);
    action (reset, 102);
    const int segmentWidth = juce::jlimit (78, 96, getWidth() / 10);
    auto modes = header.withSizeKeepingCentre (3 * segmentWidth, header.getHeight());
    for (auto* button : { &speakers, &objects, &combined })
        button->setBounds (modes.removeFromLeft (segmentWidth));
    editor->viewport.setVisible (editing());
    if (editing())
    {
        editor->viewport.setBounds (area.removeFromRight (juce::jlimit (308, 344, area.getWidth() * 31 / 100)));
        layoutSidebar();
    }
    scene = area.withTrimmedTop (captionHeight).withTrimmedBottom (footerHeight);
}

bool SpeakerRoomComponent::hitTest (int x, int y)
{
    return x >= tabWidth || y >= toolbarHeight;
}

void SpeakerRoomComponent::resetCamera()
{
    orbiting = false;
    camera = home;
    repaint();
}

void SpeakerRoomComponent::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown()) return;
    orbiting = ! editor->flatStereo && scene.contains (e.getPosition());
    dragStart = camera;
    if (orbiting && editor->mapping.isVisible() && room)
    {
        if (const int index = room->speakerAt (e.position); index >= 0)
        {
            editor->mapping.select (index);
            orbiting = false;
        }
        return;
    }
    if (orbiting && editing() && room)
    {
        auto settings = mixer.controller.getSpatialSettings();
        const auto pose = mixer.controller.headTracking().read();
        pose.apply (settings);
        editor->turning = editor->headphones && ! editor->controls.drawing()
                       && editor->listener.mouseDown (e.position, *room, settings);
        draggingSource = ! editor->turning && editor->canPan && editor->overlay.mouseDown (e.position, e.mods, *room, settings,
            mixer.controller.getCurrentPositionSeconds(), editor->controls.drawing());
        if (draggingSource || editor->turning) orbiting = false;
    }
}

void SpeakerRoomComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (editor->turning && room)
    {
        if (mixer.controller.headTracking().read().live()) return;
        auto settings = mixer.controller.getSpatialSettings();
        editor->listener.mouseDrag (e.position, e.mods, *room, settings);
        mixer.controller.setSpatialSettings (settings);
        syncEditor();
        repaint();
        return;
    }
    if (draggingSource && room && editor->canPan)
    {
        auto settings = mixer.controller.getSpatialSettings();
        if (editor->overlay.mouseDrag (e.position, e.mods, *room, settings))
        {
            mixer.controller.setSpatialSettings (settings);
            syncEditor();
            repaint();
        }
        return;
    }
    if (! orbiting) return;
    camera = SpatialRoom::dragRoom (dragStart, static_cast<float> (e.getDistanceFromDragStartX()),
                                  static_cast<float> (e.getDistanceFromDragStartY()));
    repaint();
}

void SpeakerRoomComponent::mouseUp (const juce::MouseEvent&)
{
    if (draggingSource && editor->controls.drawing())
    {
        editor->controls.finishDrawing();
        repaint();
    }
    orbiting = draggingSource = editor->turning = false;
}

void SpeakerRoomComponent::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (editor->flatStereo || editor->mapping.isVisible() || ! scene.contains (e.getPosition())) return;
    if (editing() && room)
    {
        auto settings = mixer.controller.getSpatialSettings();
        const auto pose = mixer.controller.headTracking().read();
        auto listener = settings;
        pose.apply (listener);
        const bool hitListener = editor->headphones && editor->listener.mouseDoubleClick (e.position, *room, listener);
        if (hitListener || (editor->canPan && editor->overlay.mouseDoubleClick (e.position, *room, settings, mixer.controller.getCurrentPositionSeconds())))
        {
            if (hitListener && pose.live()) mixer.controller.headTracking().recenter();
            else mixer.controller.setSpatialSettings (hitListener ? listener : settings);
            syncEditor();
            repaint();
            return;
        }
    }
    resetCamera();
}

void SpeakerRoomComponent::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (editor->flatStereo) return;
    if (! scene.contains (e.getPosition())) return;
    PlotCameraControls::zoom (camera, wheel.deltaY);
    repaint();
}

juce::MouseCursor SpeakerRoomComponent::getMouseCursor()
{
    return ! editor->flatStereo && (orbiting || scene.contains (getMouseXYRelative())) ? juce::MouseCursor::DraggingHandCursor
                                                             : juce::MouseCursor::NormalCursor;
}

bool SpeakerRoomComponent::keyPressed (const juce::KeyPress& key)
{
    const auto code = key.getKeyCode();
    if (code == juce::KeyPress::escapeKey)
    {
        if (editor->mapping.isVisible()) editor->setup.triggerClick();
        else dismiss();
        return true;
    }
    if (code == juce::KeyPress::homeKey) { resetCamera(); return true; }
    if (! key.getModifiers().isAnyModifierKeyDown() && code >= '1' && code <= '4')
    {
        const std::array buttons { &speakers, &objects, &combined, &panner };
        auto& button = *buttons[static_cast<size_t> (code - '1')];
        if (! button.isVisible()) return false;
        button.setToggleState (&button != &panner || ! editing(), juce::sendNotification);
        return true;
    }
    const int dx = (code == juce::KeyPress::rightKey) - (code == juce::KeyPress::leftKey);
    const int dy = (code == juce::KeyPress::downKey) - (code == juce::KeyPress::upKey);
    if (editor->flatStereo) return false;
    if (dx == 0 && dy == 0) return false;
    camera = SpatialRoom::dragRoom (camera, 20.0f * static_cast<float> (dx), 20.0f * static_cast<float> (dy));
    repaint();
    return true;
}

namespace
{
using SpatialRoom::Style;

using StereoPeaks = std::array<float, 2>;

void drawChannel (juce::Graphics& g, const Style& style, juce::Rectangle<float> row,
                  size_t channel, float peak, bool large)
{
    const auto db = juce::Decibels::gainToDecibels (peak, -60.f);
    const auto colour = db > 0 ? style.clip : channel == 0 ? style.height : style.bed;
    g.setColour (colour);
    g.setFont (large ? style.title : style.font);
    g.drawText (channel == 0 ? "L" : "R", row.removeFromLeft (large ? 30 : 20), juce::Justification::centredLeft);
    auto value = row.removeFromRight (large ? 64 : 46);
    g.setColour (db > 0 ? style.clip : style.ink);
    g.setFont (large ? style.gain : style.peak);
    g.drawText (db <= -60 ? juce::String::fromUTF8 ("−∞") : juce::String (db, 1), value, juce::Justification::centredRight);
    const auto rail = row.withSizeKeepingCentre (row.getWidth(), large ? 10.f : 4.f);
    g.setColour (style.ink.withAlpha (.12f));
    g.fillRoundedRectangle (rail, 2);
    g.setColour (colour);
    g.fillRoundedRectangle (rail.withWidth (rail.getWidth() * std::clamp ((db + 60) / 60, 0.f, 1.f)), 2);
}

void drawStereoLevels (juce::Graphics& g, const Style& style, juce::Rectangle<float> row,
                       const juce::String& title, const StereoPeaks& peaks)
{
    g.setColour (style.muted);
    g.setFont (style.font);
    g.drawText (title, row.removeFromLeft (102), juce::Justification::centredLeft);
    const auto width = (row.getWidth() - 28) / 2;
    drawChannel (g, style, row.removeFromLeft (width), 0, peaks[0], false);
    drawChannel (g, style, row.removeFromRight (width), 1, peaks[1], false);
}

void drawOriginal (juce::Graphics& g, const Style& style, juce::Rectangle<int> scene,
                   const StereoPeaks& input, const StereoPeaks& output)
{
    g.setColour (style.well);
    g.fillRect (scene);
    auto area = scene.toFloat().withSizeKeepingCentre (std::min (560.f, scene.toFloat().getWidth() * .8f), 324);
    for (const auto* peaks : { &input, &output })
    {
        auto title = area.removeFromTop (28);
        g.setColour (style.ink);
        g.setFont (style.title);
        g.drawText (peaks == &input ? "Stereo input" : "Master output", title, juce::Justification::centredLeft);
        g.setColour (style.muted);
        g.setFont (style.font);
        g.drawText ("Sample peak  /  dBFS", title, juce::Justification::centredRight);
        area.removeFromTop (8);
        for (size_t i : { 0u, 1u })
            drawChannel (g, style, area.removeFromTop (36), i, (*peaks)[i], true);
        auto scale = area.removeFromTop (22).withTrimmedLeft (30).withTrimmedRight (64);
        g.setFont (style.peak);
        g.setColour (style.muted);
        for (int db : { -60, -48, -36, -24, -12, 0 })
        {
            const auto x = scale.getX() + scale.getWidth() * (1 + static_cast<float> (db) / 60);
            g.drawText (juce::String (db), scale.withWidth (42).withCentre ({ x, scale.getCentreY() }), juce::Justification::centred);
        }
        area.removeFromTop (64);
    }
}

SpatialRoom::View makeRoom (juce::Rectangle<int> scene, PlotCamera camera, const juce::Font& font,
                            OutputLayout layout, Mode mode, const Spatial::Settings* stereo,
                            const Spatial::SpeakerMap& map, int selected)
{
    const auto channels = toAudioChannelSet (layout).getChannelTypes();
    const SpeakerMeterLayout plan (channels);
    std::array<SpatialRoom::Speaker, maximumOutputChannels> nodes;
    size_t n = 0;
    for (auto channel : channels)
    {
        const bool lfe = channel == juce::AudioChannelSet::LFE;
        auto label = lfe ? juce::String ("LFE") : juce::AudioChannelSet::getAbbreviatedChannelTypeName (channel);
        const auto& edit = map.slots[n];
        const auto standard = stereo ? Spatial::sources (*stereo, {})[n] : Spatial::speakerPosition (channel);
        const auto direction = edit.position (standard);
        if (stereo && mode == Mode::speakers)
            label += "  " + SpatialControls::formatAzimuth (direction.azimuth);
        auto cabinet = standard.distance > 0 ? SpatialRoom::directionalCabinet (standard, stereo != nullptr, edit)
                                             : SpatialRoom::outputCabinet (plan.speakers[n], lfe);
        nodes[n] = { cabinet, label, static_cast<int> (n) == selected };
        ++n;
    }
    return { scene, camera, font, std::span (nodes).first (n), mode };
}
}

void SpeakerRoomComponent::paint (juce::Graphics& g)
{
    const auto& style = editor->style;
    const auto& meter = mixer.masterMeter();
    auto settings = mixer.controller.getSpatialSettings();
    const auto pose = mixer.controller.headTracking().read();
    pose.apply (settings);
    const auto time = mixer.controller.getCurrentPositionSeconds();
    const auto& monitor = editor->monitor;
    const bool binaural = editor->headphones;
    const auto& input = editor->readings;
    const StereoPeaks stereoPeaks { input.peaks[0], input.peaks[1] };
    const bool virtualStereo = meter.outputLayout() == OutputLayout::stereo && editor->canPan
                            && editor->headphones && settings.mode == Spatial::Mode::virtualStereo;
    const bool virtualMap = ! editor->canPan && editor->headphones && monitor.binaural;
    const bool movingSource = editor->canPan && Spatial::movable (settings.mode);
    const bool onlyObjects = (objects.isVisible() && objects.getToggleState()) || (binaural && movingSource);
    const auto display = virtualMap ? monitor.layout : meter.outputLayout();
    const Spatial::SpeakerMap reference {};
    const auto& map = virtualMap && monitor.native ? reference : settings.map (display, virtualMap || virtualStereo);
    const int selected = editor->mapping.isVisible() ? editor->mapping.selectedChannel() : -1;
    const auto mode = onlyObjects ? Mode::objects : showsObjects() || movingSource ? Mode::combined : Mode::speakers;
    const auto source = showsObjects() ? mixer.objectScene() : ObjectAudio::Scene {};
    const auto bounds = getLocalBounds().toFloat();
    const auto canvas = scene.withTop (scene.getY() - captionHeight).withBottom (getHeight());
    g.setColour (style.surface);
    g.fillRect (canvas);
    const auto key = canvas.withHeight (captionHeight).reduced (12, 0);
    g.setFont (style.font);
    g.setColour (style.muted);
    const auto output = outputLayoutDisplayName (meter.outputLayout());
    const auto arrow = juce::String::fromUTF8 ("  →  ");
    const auto from = monitor.input == Spatial::Input::objects ? juce::String ("Objects")
                    : monitor.input == Spatial::Input::surround ? (input.available ? outputLayoutDisplayName (input.layout) : "Surround")
                    : monitor.input == Spatial::Input::stereo ? "Stereo" : "No input";
    const auto render = [&]() -> juce::String
    {
        if (movingSource) return binaural ? "Panner HRTF" : "Panner";
        if (virtualStereo) return "Virtual pair HRTF";
        if (editor->canPan) return "Original";
        if (virtualMap) return monitor.native ? "Native HRTF" : outputLayoutDisplayName (display) + " HRTF";
        if (binaural) return mixer.controller.isPlaying() ? "Stereo fallback" : "Ready";
        return meter.outputLayout() == OutputLayout::stereo ? "Downmix" : "Speaker mix";
    };
    const auto destination = virtualMap || virtualStereo || (movingSource && binaural) ? "Headphones" : output + " out";
    g.drawFittedText (from + arrow + render() + arrow + destination,
                      key, juce::Justification::centredLeft, 1, .9f);
    if (editor->flatStereo)
    {
        drawOriginal (g, style, scene, stereoPeaks, { meter.samplePeak (0), meter.samplePeak (1) });
        g.setColour (style.muted);
        g.setFont (style.font);
        g.drawText ("Levels before and after the master chain", scene.withY (scene.getBottom()).withHeight (footerHeight),
                    juce::Justification::centred);
        return;
    }
    auto footer = bounds.withTop (static_cast<float> (scene.getBottom())).withRight (static_cast<float> (scene.getRight())).reduced (12, 0);
    const auto legend = [&] (juce::Colour colour, const juce::String& label, float width)
    {
        auto slot = footer.removeFromLeft (width);
        g.setColour (colour);
        g.fillEllipse (slot.getX(), slot.getCentreY()-3.5f, 7, 7);
        g.setColour (style.ink.withAlpha (0.86f));
        g.drawText (label, slot.withTrimmedLeft (14), juce::Justification::centredLeft);
    };
    if (editing())
    {
        const auto centre = Spatial::at (settings, time);
        if (! editor->canPan)
        {
            if (source.available)
            {
                legend (style.hold, juce::String (static_cast<int> (source.points.size())) + " objects", 106);
                if (virtualMap && monitor.native && mode != Mode::objects)
                    legend (style.bed, "Reference peaks", 128);
            }
            else
                legend (style.bed, virtualMap && monitor.native ? "Reference peaks" : virtualMap ? "Speaker peaks" : "Channel mix", 128);
        }
        else if (virtualStereo)
            legend (style.bed, "Input peaks", 110);
        else if (! Spatial::movable (settings.mode))
            legend (style.ink.withAlpha (.62f), "Original", 90);
        else
        {
            const auto az = centre.azimuth;
            const auto degrees = juce::String::fromUTF8 ("°");
            legend (style.hold, "Az " + juce::String (juce::roundToInt (az)) + degrees, 88);
            legend (style.height, "El " + juce::String (juce::roundToInt (centre.elevation)) + degrees, 82);
            g.drawText (juce::String (centre.distance, 2) + " m", footer.removeFromLeft (78), juce::Justification::centredLeft);
        }
        g.setColour (style.muted);
        g.drawText (juce::String (time, 2) + " s", footer.removeFromLeft (100), juce::Justification::centredLeft);
    }
    else if (mode != Mode::objects)
    {
        if (virtualMap && monitor.native) legend (style.ink, "Reference", 92);
        legend (style.bed, "Ear level", 86);
        if (SpeakerMeterLayout (toAudioChannelSet (display).getChannelTypes()).bankRows == 2) legend (style.height, "Height", 76);
        if (toAudioChannelSet (display).getChannelIndexForType (juce::AudioChannelSet::LFE) >= 0)
            legend (style.bass, "LFE", 58);
        g.setColour (style.muted);
        const bool rms = meter.showTruePeak() && ! virtualMap && ! virtualStereo;
        g.drawText (rms ? "RMS + true peak (dBFS)" : "Sample peak (dBFS)", footer.removeFromLeft (160),
                    juce::Justification::centredLeft);
    }
    if (! editing() && showsObjects())
    {
        g.setColour (style.ink.withAlpha (0.86f));
        const auto dot = footer.removeFromLeft (17).getCentre().translated (-3, 0);
        g.drawEllipse (juce::Rectangle<float> (10, 10).withCentre (dot), 1.25f);
        if (! source.points.empty()) g.fillEllipse (juce::Rectangle<float> (4, 4).withCentre (dot));
        if (source.available)
        {
            const auto count = static_cast<int> (source.points.size());
            const auto summary = count == 0 ? juce::String ("No active objects")
                                             : juce::String (count) + (count == 1 ? " object" : " objects");
            g.drawText (summary, footer.removeFromLeft (118), juce::Justification::centredLeft);
            g.setColour (style.muted);
            g.drawText (juce::String (source.positionSeconds, 3) + " s", footer.removeFromLeft (96), juce::Justification::centredLeft);
        }
        else
            g.drawText ("No object position data", footer.removeFromLeft (214), juce::Justification::centredLeft);
    }
    g.setColour (style.muted);
    const bool tracking = binaural && pose.live();
    const auto divider = juce::String::fromUTF8 ("   ·   ");
    juce::String hint = selected >= 0 ? "Click a speaker to edit its position and routing"
                      : tracking ? "Head tracking" + divider + "Roll " + juce::String (pose.rollDegrees(), 1) + juce::String::fromUTF8 ("°")
                      : binaural && editing() ? "Drag listener to turn" + divider + "Shift for tilt"
                      : "Drag to rotate" + divider + "Scroll to zoom";
    const auto fullHint = hint + divider + (tracking ? "Double-click to recenter" : "Double-click to reset");
    if (selected < 0 && juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), fullHint) + 12 <= footer.getWidth())
        hint = fullHint;
    else if (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), hint) + 8 > footer.getWidth())
        hint = selected >= 0 ? "Select a speaker" : tracking ? "Head tracking"
             : binaural && editing() ? "Drag listener to turn" : "Drag to rotate";
    g.drawFittedText (hint, footer.toNearestInt(), juce::Justification::centredRight, 1);

    const auto angle = virtualStereo ? std::optional<float> (settings.speakerAngle) : std::nullopt;
    const bool showInput = editing() && monitor.input == Spatial::Input::stereo && ! virtualStereo;
    const auto field = scene.withTrimmedBottom ((binaural ? 30 : 0) + (showInput ? 24 : 0));
    if (! room || roomLayout != display || editor->cachedAngle != angle
        || editor->cachedMap != map || editor->cachedSelection != selected
        || ! room->matches (field, camera, style.font, mode))
    {
        roomLayout = display;
        editor->cachedAngle = angle;
        editor->cachedMap = map;
        editor->cachedSelection = selected;
        room = makeRoom (field, camera, style.font, display, mode, virtualStereo ? &settings : nullptr, map, selected);
    }
    const auto& signal = meter.meterReadings();
    const bool rms = meter.showTruePeak() && ! editing() && ! virtualMap && ! virtualStereo;
    std::array<SpatialRoom::Level, maximumOutputChannels> levels;
    const auto active = std::span (levels).first (static_cast<size_t> (getChannelCount (roomLayout)));
    for (size_t i = 0; i < active.size(); ++i)
    {
        const auto feed = map.slots[i].input (static_cast<int> (i));
        const auto peak = virtualStereo ? (feed < 0 ? 0.f : stereoPeaks[static_cast<size_t> (feed)])
                                        : virtualMap ? monitor.peaks[i] : meter.samplePeak (i);
        active[i] = { juce::Decibels::gainToDecibels (rms ? signal.rms[i] * std::sqrt (2.0f) : peak, -60.0f),
                      juce::Decibels::gainToDecibels (rms ? signal.truePeak[i] : peak, -60.0f) };
    }
    room->draw (g, style, active, rms, source.points, binaural);
    if (movingSource) editor->overlay.draw (g, *room, style, settings, time, editor->controls.drawing());
    if (binaural) editor->listener.draw (g, *room, style, settings);
    auto meters = scene.toFloat().withTop (static_cast<float> (field.getBottom()));
    g.setColour (style.surface);
    g.fillRect (meters);
    meters = meters.withSizeKeepingCentre (std::min (530.f, meters.getWidth() - 24), meters.getHeight());
    if (showInput) drawStereoLevels (g, style, meters.removeFromTop (24), "Stereo input", stereoPeaks);
    if (binaural)
        drawStereoLevels (g, style, meters, "Headphone out", { meter.samplePeak (0), meter.samplePeak (1) });
}
