#include "SpeakerRoomComponent.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
#include "OutputLayoutMenu.h"
#include "SignalPath.h"
#include "ConsoleActions.h"
#include "ConsoleLayout.h"
#include "EqControls.h"
#include "ConsoleMixerComponent.h"
#include "JuceSkinAdapter.h"
#include "PlotCameraControls.h"
#include "OutputSpeakerPosition.h"
#include "SpatialControls.h"
#include "SkinScrollViewport.h"
#include "SpatialSpeakerSetup.h"
#include "ObjectInspector.h"
#include "SpatialSourceOverlay.h"
#include "audio/MonitorMode.h"
#include "audio/SpatialUpmixer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace
{
constexpr auto mixerTarget = SkinRenderTarget::channelMixer;
constexpr int sideBySideMeterWidth = 484, meterInset = 12;
using SpatialRoom::home;
using SpatialRoom::Mode;
using SetupPage = SpatialSpeakerSetup::Page;

void updateScenePower (juce::TextButton& button, bool bypassed)
{
    EqControls::setPower (button, ! bypassed);
    button.setTitle (bypassed ? I18n::tr ("studio.resumeScene") : I18n::tr ("studio.bypassScene"));
    button.setTooltip (button.getTitle() + I18n::tr ("studio.panningUpmixAndPositionEditsChangeTogether") +
                       I18n::tr ("studio.objectMuteSoloTrimAndHeadphoneMonitoring"));
}
}

struct SpeakerRoomComponent::Editor
{
    explicit Editor (ConsoleMixerComponent& owner) : controls (owner, style), mapping (owner, owner.controller, style), inspector (style) {}
    SpatialRoom::Style style;
    SpatialControls controls;
    SpatialSpeakerSetup mapping;
    SetupPage setupPage = SetupPage::positions;
    ObjectInspector inspector;
    ObjectAudio::ObjectMix objectMix;
    ObjectAudio::Scene displayed;
    std::optional<uint64_t> selectedObject;
    std::optional<ObjectAudio::Point> grabbed;
    std::optional<juce::Point<float>> mapCursor;
    juce::Point<float> grabOffset;
    juce::Component sidebar;
    SkinScrollViewport viewport { {} };
    juce::TextButton setup;
    std::optional<OutputLayout> mix;
    MonitorMode mode = MonitorMode::speakers;
    bool postMaster() const { return isPostMonitor (mode); }
    OutputLayout monitorLayout (OutputLayout layout) const
    {
        return mode == MonitorMode::binaural && layout == OutputLayout::dualMono ? OutputLayout::stereo : layout;
    }
    juce::String trackId;
    bool restoreObjects = false;
    bool manualView = false, sourceMonitor = false, nativeView = false;
    Spatial::Renderer renderer = Spatial::Renderer::automatic;
    SpatialSourceOverlay overlay;
    ListenerOverlay listener;
    bool turning = false;
    Spatial::Monitor monitor;
    SourceMonitorReadings readings;
    std::optional<uint64_t> outputRevision;
    bool canPan = false;
    bool canUpmix = false;
    bool headphones = false;
    bool flatStereo = false;
    bool fieldScene (const Spatial::Settings& settings) const
    {
        return settings.mode == Spatial::Mode::soundfield && monitor.input != Spatial::Input::mono
            && (canPan || monitor.input == Spatial::Input::surround || monitor.input == Spatial::Input::objects)
            && ! mapping.isVisible();
    }
    std::optional<float> cachedAngle;
    Spatial::SpeakerMap cachedMap;
    int cachedSelection = -1;
};

struct SpeakerRoomComponent::Projection
{
    bool virtualStereo, virtualMap, movingSource, headphonePanner;
    OutputLayout layout;
    const Spatial::SpeakerMap& speakerMap;
    int selected;
    Mode mode;
    bool showInput;
    juce::Rectangle<int> field;
};

SpeakerRoomComponent::~SpeakerRoomComponent()
{
    editor->viewport.setViewedComponent (nullptr, false);
}

SpeakerRoomComponent::SpeakerRoomComponent (ConsoleMixerComponent& owner)
    : editor (std::make_unique<Editor> (owner)), mixer (owner), camera (home)
{
    setComponentID ("master.room");
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    setWantsKeyboardFocus (true);
    const auto add = [this] (juce::TextButton& button, const char* id, const char* tooltipId, int order)
    {
        addAndMakeVisible (button);
        button.setComponentID (id);
        I18n::bind (button, [&button, tooltipId] { button.setTooltip (I18n::tr (tooltipId)); });
        button.setExplicitFocusOrder (order);
    };
    add (bypass, "spatial.bypass", "studio.bypassScene", 1);
    bypass.setToggleable (true);
    bypass.onClick = [this]
    {
        auto settings = mixer.controller.getSpatialSettings();
        settings.bypassed = ! settings.bypassed;
        mixer.controller.setSpatialSettings (settings);
        changeMode();
    };
    add (speakers, "master.speakers", "studio.showSpeakersAndLevels1", 2);
    add (objects, "master.objects", "studio.showObjectPositionsFromTheSource2", 3);
    add (combined, "master.combined", "studio.showSpeakersAndObjectPositionsTogether3", 4);
    for (auto* view : { &speakers, &objects, &combined })
    {
        view->setRadioGroupId (2);
        view->setClickingTogglesState (true);
        view->onClick = [this, view]
        {
            if (! view->getToggleState()) return;
            editor->restoreObjects = false;
            editor->manualView = true;
            if (view == &objects) setPanel (Panel::sources);
            if (view == &speakers && activePanel == Panel::sources) setPanel (primaryPanel);
            changeMode();
        };
    }
    speakers.setToggleState (true, juce::dontSendNotification);
    add (objectList, "spatial.objectList", "studio.showObjectLevelsMixAndPosition5", 5);
    add (reset, "master.resetView", "studio.returnToTheFrontViewHome", 6);
    reset.onClick = [this] { resetCamera(); };
    add (spatialTab, "spatial.tab.spatial", "studio.sourceChannelsUpmixAndMotion", 9);
    add (monitorTab, "spatial.tab.monitor", "studio.outputHeadphoneRenderingAndListener7", 10);
    add (editor->setup, "spatial.editSpeakers", "studio.editSpeakerPositionsAndChannelAssignments6", 11);
    for (auto* tab : { &spatialTab, &monitorTab, &editor->setup }) tab->setRadioGroupId (1);
    spatialTab.onClick = [this] { showRenderingControls(); };
    monitorTab.onClick = [this] { showMonitorControls(); };
    add (panner, "master.panner", "studio.showControls4", 12);
    panner.onClick = [this] { toggleControls(); };
    const auto bind = [this] (juce::TextButton& button, Panel target)
    {
        button.setToggleable (true);
        button.onClick = [this, target]
        {
            if (showControls && activePanel == target) return goBack();
            setPanel (target);
            changeMode();
        };
    };
    bind (editor->setup, Panel::setup);
    bind (objectList, Panel::sources);
    auto& controls = editor->controls;
    controls.setFocusContainerType (FocusContainerType::focusContainer);
    editor->sidebar.addChildComponent (controls);
    editor->sidebar.addChildComponent (editor->mapping);
    auto& inspector = editor->inspector;
    editor->sidebar.addChildComponent (inspector);
    inspector.onSelect = [this] (uint64_t id) { inspectObject (id); };
    inspector.onHover = [this] { repaint (scene); repaint (summary); };
    inspector.onEdit = [this] (const auto& edit) { editObject (edit); };
    inspector.onResetAll = [this]
    {
        auto mix = editor->objectMix;
        mix.edits = {};
        publishObjects (mix);
    };
    auto& viewport = editor->viewport;
    viewport.setComponentID ("spatial.viewport");
    viewport.setExplicitFocusOrder (13);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (SpatialRoom::InspectorLayout::gutter);
    viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    viewport.setViewedComponent (&editor->sidebar, false);
    addChildComponent (viewport);
    editor->mapping.onChange = [this] { layoutSidebar(); repaint(); };
    controls.onLayoutChange = [this] { layoutSidebar(); repaint (scene); };
    controls.onPlacement = [this] (std::optional<int> channel) { editSpeaker (channel); };
    editor->mapping.onPageChange = [this] (SetupPage page)
    {
        if (editor->setupPage == page) return;
        editor->setupPage = page;
        changeMode();
    };
    controls.onOutputPorts = [this]
    {
        setPanel (Panel::setup);
        editor->setupPage = SetupPage::ports;
        changeMode();
    };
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
    I18n::bind (*this, [this]
    {
        const auto caption = [] (juce::TextButton& control, const juce::String& text)
        {
            control.setButtonText (text);
            control.setTitle (text);
        };
        caption (objects, I18n::tr ("studio.objects"));
        caption (combined, I18n::tr ("studio.combined"));
        caption (spatialTab, I18n::tr ("studio.scene"));
        caption (monitorTab, I18n::tr ("studio.monitor"));
        caption (objectList, I18n::tr ("studio.objectList"));
        caption (reset, I18n::tr ("studio.resetView"));
        setTitle (I18n::tr ("studio.spatialAudioMap"));
        setDescription (I18n::tr ("studio.use12And3ForSpeakers"));
        editor->setup.setButtonText (I18n::tr ("studio.placement"));
        editor->viewport.setName (I18n::tr ("studio.spatialControls"));
        updateScenePower (bypass, bypass.getToggleState());
        refreshPanelText();
        refreshSpeakerText();
        if (! objects.isEnabled())
        {
            const auto hint = I18n::tr ("studio.thisSourceHasNoObjectPositionsOpen");
            objects.setTooltip (hint);
            combined.setTooltip (hint);
        }
        repaint();
    });
}

void SpeakerRoomComponent::open (juce::Component& host, juce::Component& trigger)
{
    opener = &trigger;
    setPanel (activePanel);
    host.addAndMakeVisible (*this);
    editor->viewport.setViewPosition (0, 0);
    changeMode();
    sync();
}

void SpeakerRoomComponent::showRenderingControls()
{
    setPanel (Panel::rendering);
    editor->viewport.setViewPosition (0, 0);
    changeMode();
}

void SpeakerRoomComponent::showMonitorControls()
{
    setPanel (Panel::monitoring);
    editor->viewport.setViewPosition (0, 0);
    changeMode();
}

void SpeakerRoomComponent::dismiss()
{
    if (! isVisible()) return;
    orbiting = draggingSource = editor->turning = false;
    editor->grabbed.reset();
    editor->controls.finishDrawing();
    editor->mapCursor.reset();
    editor->inspector.highlight ({});
    if (activePanel == Panel::setup) setPanel (primaryPanel, showControls);
    previousPanel = primaryPanel;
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
    editor->grabbed.reset();
    editor->mapCursor.reset();
    editor->inspector.highlight ({});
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
        || readings.available != editor->readings.available || readings.layout != editor->readings.layout
        || readings.discreteChannels != editor->readings.discreteChannels)
        repaint (getLocalBounds().withHeight (scene.getY()));
    editor->readings = readings;
    const auto output = mixer.masterMeter().outputLayout();
    const auto mode = mixer.controller.getMonitorMode();
    const bool modeChanged = mode != editor->mode;
    if (modeChanged || editor->mix != output)
    {
        editor->mix = output;
        editor->mode = mode;
        if (activePanel == Panel::setup) setPanel (primaryPanel, showControls);
        room.reset();
        repaint();
    }
    const bool stereo = output == OutputLayout::stereo;
    const bool objectSource = monitor.input == Spatial::Input::objects;
    const bool empty = monitor.input == Spatial::Input::none && ! readings.available && ! mixer.controller.isLiveInputSelected();
    if (objects.isVisible() != objectSource)
    {
        for (auto* tab : { &speakers, &objects, &combined }) tab->setVisible (objectSource);
        objects.setEnabled (objectSource);
        combined.setEnabled (objectSource);
        const auto hint = I18n::tr ("studio.thisSourceHasNoObjectPositionsOpen");
        objects.setTooltip (objectSource ? I18n::tr ("studio.showObjectPositionsFromTheSource2") : hint);
        combined.setTooltip (objectSource ? I18n::tr ("studio.showSpeakersAndObjectPositionsTogether3") : hint);
        if (! objectSource) speakers.setToggleState (true, juce::dontSendNotification);
    }
    const auto mix = mixer.controller.getObjectMix();
    const auto trackId = mixer.controller.getLoadedTrackId();
    const bool changedSource = trackId != editor->trackId || previous.input != monitor.input;
    editor->trackId = trackId;
    editor->objectMix = mix;
    if (changedSource)
    {
        if (activePanel == Panel::sources) setPanel (primaryPanel, showControls);
        editor->selectedObject.reset();
        editor->grabbed.reset();
        editor->mapCursor.reset();
        editor->inspector.clearScene();
        editor->restoreObjects = false;
    }
    const auto settings = mixer.controller.getSpatialSettings();
    const bool sourceMonitor = mode == MonitorMode::before;
    const bool before = sourceMonitor && ! settings.monitorBypassed;
    // A temporary bypass keeps the chosen inspection view and the configured renderer.
    const bool routeChanged = sourceMonitor != editor->sourceMonitor || (sourceMonitor && editor->renderer != settings.renderer);
    editor->sourceMonitor = sourceMonitor;
    editor->renderer = settings.renderer;
    if (changedSource || routeChanged) editor->manualView = false;
    if (objectSource)
    {
        // A seek temporarily clears the audio page. Wait for a resolved page before
        // treating a change between native voices and a speaker bed as a new render.
        const bool native = before && settings.renderer != Spatial::Renderer::speakers
            && (monitor.binaural ? monitor.native : changedSource || routeChanged || editor->nativeView);
        if (! editor->manualView && (changedSource || routeChanged || native != editor->nativeView))
        {
            editor->restoreObjects = false;
            (native ? objects : combined).setToggleState (true, juce::dontSendNotification);
            if (native && changedSource && activePanel == Panel::rendering) setPanel (Panel::sources, showControls);
            room.reset();
            repaint();
        }
        if (changedSource || native != editor->nativeView)
        {
            editor->nativeView = native;
            refreshSpeakerText();
        }
    }
    if (bypass.getToggleState() != settings.bypassed)
        updateScenePower (bypass, settings.bypassed);
    const bool stereoInput = monitor.input == Spatial::Input::stereo || empty;
    editor->canPan = (stereoInput || monitor.input == Spatial::Input::mono) && output != OutputLayout::mono && output != OutputLayout::dualMono;
    editor->canUpmix = Spatial::canUpmix (monitor, output);
    editor->headphones = mode != MonitorMode::speakers;
    const bool fixedPair = mode == MonitorMode::before && stereoInput && (settings.bypassed || ! Spatial::movable (settings.mode));
    const bool canEdit = mode == MonitorMode::speakers || mode == MonitorMode::binaural || fixedPair
                      || (mode == MonitorMode::before && monitor.binaural && ! monitor.native && ! stereoInput);
    if (! canEdit && activePanel == Panel::setup) setPanel (primaryPanel, showControls);
    const bool docked = panner.isVisible();
    const bool toolbarChanged = editor->setup.isEnabled() != canEdit || objectList.isVisible() != (docked && showsObjects())
                             || editor->viewport.isVisible() != (docked && showControls) || previous.input != monitor.input;
    editor->setup.setEnabled (canEdit);
    const bool mapping = showControls && activePanel == Panel::setup;
    editor->setup.setTooltip (mapping ? I18n::tr ("studio.backFromSpeakerSetupEsc")
                              : mode == MonitorMode::apple ? I18n::tr ("studio.appleSpatialMixerUsesFixedSpeakerPositions")
                              : ! canEdit ? I18n::tr ("studio.thisRendererPositionsSourcesDirectlyAtThe")
                              : editor->headphones ? I18n::tr ("studio.positionAndAssignVirtualSpeakersForHeadphones")
                                                   : I18n::tr ("studio.assignDevicePortsAndSetTheRoom"));
    const bool inspecting = showControls && activePanel == Panel::sources;
    const bool openingSetup = mapping && ! editor->mapping.isVisible();
    const bool openingList = inspecting && ! editor->inspector.isVisible();
    editor->mapping.setVisible (mapping);
    editor->controls.setVisible (activePanel == Panel::rendering || activePanel == Panel::monitoring);
    editor->inspector.setVisible (inspecting);
    auto& source = editor->displayed;
    source = showsObjects() ? mixer.objectScene() : ObjectAudio::Scene {};
    if (inspecting)
    {
        if (! editor->selectedObject && ! source.points.empty()) editor->selectedObject = source.points.front().id;
        editor->inspector.sync (source, editor->selectedObject, mix, source.editable);
    }
    if (! settings.bypassed && source.editable)
        for (auto& point : source.points)
            if (const auto* edit = mix.find (point.id); edit && edit->position)
            {
                point.x = edit->position->x;
                point.y = edit->position->y;
                point.z = edit->position->z;
                point.trail.clear();
            }
    if (settings.fieldActive() && ! source.points.empty())
    {
        const Spatial::FieldTransform transform (settings, mixer.playbackSeconds());
        const auto place = [&] (auto& p)
        {
            const auto world = transform.apply ({ 2 * p.x - 1, p.z, 2 * p.y - 1 });
            p.x = (world.x + 1) * .5f;
            p.y = (world.z + 1) * .5f;
            p.z = world.y;
        };
        for (auto& point : source.points)
        {
            place (point);
            for (auto& prior : point.trail) place (prior);
        }
    }
    if (editor->mapCursor)
    {
        const auto* point = objectAt (*editor->mapCursor);
        editor->inspector.highlight (point ? std::optional (point->id) : std::nullopt);
    }
    if (mapping)
    {
        const auto layout = ! editor->postMaster() && editor->headphones && ! stereoInput ? monitor.layout
                                                                                         : editor->monitorLayout (output);
        const bool pair = editor->headphones && (fixedPair || (editor->postMaster() && layout == OutputLayout::stereo));
        const bool physicalPan = ! editor->headphones && (settings.fieldActive()
            || (editor->canPan && Spatial::canPanSource (monitor.input, settings.mode)));
        editor->mapping.sync (layout, editor->headphones, pair, physicalPan, editor->setupPage, openingSetup);
    }
    editor->flatStereo = stereo && stereoInput && ! editor->headphones && ! Spatial::movable (settings.mode)
                      && settings.mode != Spatial::Mode::soundfield
                      && (! mapping || editor->setupPage == SetupPage::ports);
    const bool showReset = ! editor->flatStereo;
    if (modeChanged || toolbarChanged || reset.isVisible() != showReset)
    {
        reset.setVisible (showReset);
        resized();
    }
    if (editor->flatStereo)
    {
        room.reset();
        orbiting = editor->turning = draggingSource = false;
    }
    if (inspecting || mapping)
    {
        layoutSidebar();
        if (openingList) editor->inspector.revealSelection();
        return;
    }
    if (mode == MonitorMode::speakers && editor->outputRevision != mixer.controller.getAudioDeviceConfigurationRevision())
    {
        editor->outputRevision = mixer.controller.getAudioDeviceConfigurationRevision();
        editor->controls.setOutputPorts (editor->mapping.outputPorts());
    }
    juce::String status;
    if (editor->canUpmix)
        status = localisedOutputLayoutName (monitor.layout) + juce::String::fromUTF8 (" → ") + localisedOutputLayoutName (output) + I18n::tr ("studio.masterSuffix");
    else if (editor->postMaster() && editor->canPan)
        status = empty ? I18n::tr ("studio.noInput") : stereoInput ? I18n::tr ("studio.stereoSource") : I18n::tr ("studio.monoSource");
    else if (! editor->postMaster() && ! stereo)
    {
        status = localisedOutputLayoutName (output) + juce::String::fromUTF8 ("  ·  ")
               + juce::String (getChannelCount (output)) + (output == OutputLayout::mono ? I18n::tr ("studio.singleChannelUnit") : I18n::tr ("studio.channelUnit"));
    }
    if (editor->headphones && (activePanel == Panel::monitoring || ! editor->postMaster()))
    {
        const auto rendering = OutputStageComponent::rendering (mode, output, mixer.controller.isPlaying(), monitor, settings);
        status = settings.monitorBypassed ? SignalPath::monitorBypassText() : rendering.monitor;
    }
    else if (activePanel == Panel::monitoring)
        status = localisedOutputLayoutName (output) + I18n::tr ("studio.outputsArrow");
    editor->controls.setTracking (mixer.controller.headTracking().read());
    editor->controls.sync (settings, editor->canPan, editor->canUpmix, monitor, status, readings, mode, activePanel == Panel::monitoring, canEdit);
    if (showControls) layoutSidebar();
}

void SpeakerRoomComponent::refreshMeters()
{
    syncEditor();
    if (editor->canPan || showsObjects()) repaint (summary);
    repaint (scene.withBottom (getHeight()));
}

void SpeakerRoomComponent::sync()
{
    if (auto* skin = dynamic_cast<JuceSkinAdapter*> (&mixer.getLookAndFeel()))
    {
        for (auto* button : { &speakers, &objects, &combined })
            skin->applySlotStyle (*button, mixer, mixerTarget, button->getComponentID(), "strip.action");
        auto& style = editor->style;
        style = SpatialRoom::spatialStyle (*skin, mixer, speakers);
        const bool light = style.ink.getPerceivedBrightness() < .5f;
        const ConsoleActions::Toolbar actions (*skin, mixer, light);
        actions.apply (reset, "reload", "master.resetView");
        actions.apply (objectList, "lyrics", "master.objects");
        actions.apply (panner, "mini", "strip.action", showControls ? "sidebarRight" : "sidebarOpen");
        for (auto* key : { &spatialTab, &monitorTab, &editor->setup })
            skin->applySlotStyle (*key, mixer, mixerTarget, "view.tab", "master.speakers");
        if (skin->hasSlotStyle (mixer, mixerTarget, "view.power"))
            skin->applySlotStyle (bypass, mixer, mixerTarget, "view.power");
        else
            skin->applySlotStyle (bypass, mixer, mixerTarget, "strip.route", "strip.action");

        constexpr auto surface = SkinRenderTarget::surface;
        const bool explicitInspector = skin->hasSlotStyle (mixer, mixerTarget, "spatial.inspector");
        const auto inherited = inspectorStyleSource
            ? inspectorStyleSource->getProperties()[JuceSkinAdapter::styleProperty].toString() : juce::String();
        for (auto* panel : std::array<juce::Component*, 3> { &editor->controls, &editor->mapping, &editor->inspector })
        {
            if (explicitInspector)
                skin->applySlotStyle (*panel, mixer, mixerTarget, "spatial.inspector");
            else if (inherited.isNotEmpty())
                panel->getProperties().set (JuceSkinAdapter::styleProperty, inherited);
            else
            {
                // Legacy layouts can omit the channel inspector entirely.
                panel->getProperties().set (JuceSkinAdapter::styleProperty, light ? "surface.consoleLightInspector" : "surface.consoleDarkInspector");
                if (! skin->hasSlotStyle (*panel, surface, "inspector.knob"))
                    panel->getProperties().set (JuceSkinAdapter::styleProperty, "surface.consoleInspector");
            }
        }
        const auto heading = skin->slotTextStyleFor (editor->controls, surface, "inspector.label", {});
        style.heading = heading ? heading->font : style.title;
        editor->controls.applySkin (*skin);
        editor->mapping.applySkin (*skin);
        editor->inspector.applySkin (*skin);
        // A replacement skin can change row metrics while the viewport stays the same size.
        editor->controls.resized();
        editor->mapping.resized();
        editor->inspector.resized();
        resized();
    }
    syncEditor();
    repaint();
}

void SpeakerRoomComponent::layoutSidebar()
{
    const auto& viewport = editor->viewport;
    const int minimum = editor->mapping.isVisible() ? editor->mapping.minimumHeight()
                      : editor->inspector.isVisible() ? editor->inspector.minimumHeight() : editor->controls.minimumHeight();
    const int height = std::max (minimum, viewport.getHeight());
    // The same gutter is used by all panels, including those that fit without scrolling.
    editor->sidebar.setSize (std::max (0, viewport.getWidth() - viewport.getScrollBarThickness()), height);
    editor->controls.setBounds (editor->sidebar.getLocalBounds());
    editor->mapping.setBounds (editor->sidebar.getLocalBounds());
    editor->inspector.setBounds (editor->sidebar.getLocalBounds());
}

void SpeakerRoomComponent::resized()
{
    const auto& style = editor->style;
    const auto& frame = style.frame;
    auto area = getLocalBounds();
    const auto takeHeader = [&]
    {
        auto band = area.removeFromTop (frame.captionHeight);
        const auto height = juce::jmax (ConsoleLayout::toolbarControlHeight, frame.captionHeight - 8);
        return band.withSizeKeepingCentre (band.getWidth(), juce::jmin (band.getHeight(), height));
    };
    auto header = takeHeader();
    const int gap = ConsoleLayout::StripMetrics (mixer).panelGap (0);
    area.removeFromBottom (gap);
    const auto maxSidebar = area.getWidth() - sideBySideMeterWidth - 2 * meterInset - gap;
    const auto sidebarWidth = frame.sidebarWidth == 0 ? juce::jlimit (324, 344, area.getWidth() * 31 / 100)
                                                     : std::min (frame.sidebarWidth, std::max (324, maxSidebar));
    // Keep the active editor and camera intact while a drawer occupies the side of the room.
    const bool docked = sidebarWidth <= maxSidebar;
    panner.setVisible (docked);
    objectList.setVisible (docked && showsObjects());
    const bool panelVisible = docked && showControls;
    editor->viewport.setVisible (panelVisible);
    for (auto* tab : { &spatialTab, &monitorTab, &editor->setup })
        tab->setVisible (panelVisible);
    if (docked)
    {
        const int inset = style.panel.inset;
        const int toggleWidth = ConsoleActions::width (panner, 64);
        auto controls = header.removeFromRight (panelVisible ? sidebarWidth : toggleWidth + 2 * inset).reduced (inset, 0);
        panner.setBounds (controls.removeFromRight (toggleWidth));
        if (panelVisible)
        {
            controls.removeFromRight (4);
            spatialTab.setBounds (controls.removeFromLeft (controls.getWidth() / 3));
            monitorTab.setBounds (controls.removeFromLeft (controls.getWidth() / 2));
            editor->setup.setBounds (controls);
        }
    }
    header = header.reduced (2, 0);
    const auto width = [] (const juce::Button& button) { return button.isVisible() ? ConsoleActions::width (button, 104) : 0; };
    const auto actions = width (reset) + width (objectList);
    bypass.setBounds (header.removeFromLeft (36).reduced (2, 0));
    const auto tabs = objects.isVisible() ? 3 : 0;
    if (tabs > 0) header.removeFromLeft (6);
    const bool split = header.getWidth() < tabs * 76 + actions;
    if (tabs > 0)
    {
        const auto choiceWidth = juce::jmin (92, (header.getWidth() - (split ? 0 : actions)) / tabs);
        for (auto* button : { &speakers, &objects, &combined })
            button->setBounds (header.removeFromLeft (choiceWidth));
    }
    if (split) header = takeHeader().reduced (2, 0);
    const float scale = header.getWidth() < actions ? static_cast<float> (header.getWidth()) / static_cast<float> (actions) : 1.f;
    for (auto* button : { &reset, &objectList })
        if (button->isVisible())
            button->setBounds (header.removeFromRight (static_cast<int> (scale * static_cast<float> (width (*button)))).reduced (1, 0));
    summary = header.reduced (8, 0);
    if (panelVisible)
    {
        editor->viewport.setBounds (area.removeFromRight (sidebarWidth));
        area.removeFromRight (gap);
        layoutSidebar();
    }
    scene = area.withTrimmedBottom (frame.footerHeight);
}

void SpeakerRoomComponent::resetCamera()
{
    orbiting = false;
    camera = home;
    repaint();
}

void SpeakerRoomComponent::toggleControls()
{
    setPanel (activePanel, ! showControls);
    changeMode();
}

void SpeakerRoomComponent::setPanel (Panel next, bool open)
{
    if (next == activePanel && open == showControls) return;
    if (activePanel == Panel::rendering) editor->controls.finishDrawing();
    if (next != activePanel)
    {
        if (editor->restoreObjects)
        {
            objects.setToggleState (true, juce::dontSendNotification);
            editor->restoreObjects = false;
        }
        if (next == Panel::setup) editor->setupPage = SetupPage::positions;
        if (next == Panel::setup && objects.getToggleState())
        {
            editor->restoreObjects = true;
            combined.setToggleState (true, juce::dontSendNotification);
        }
        previousPanel = std::exchange (activePanel, next);
        editor->viewport.setViewPosition (0, 0);
        if (next == Panel::rendering || next == Panel::monitoring) primaryPanel = next;
    }
    showControls = open;
    const auto selected = [this] (Panel panel) { return showControls && activePanel == panel; };
    spatialTab.setToggleState (selected (Panel::rendering), juce::dontSendNotification);
    monitorTab.setToggleState (selected (Panel::monitoring), juce::dontSendNotification);
    setActionGlyph (panner, showControls ? "sidebarRight" : "sidebarOpen");
    objectList.setToggleState (selected (Panel::sources), juce::dontSendNotification);
    editor->setup.setToggleState (selected (Panel::setup), juce::dontSendNotification);
    refreshPanelText();
}

void SpeakerRoomComponent::refreshPanelText()
{
    const auto selected = [this] (Panel panel) { return showControls && activePanel == panel; };
    panner.setButtonText (showControls ? I18n::tr ("studio.hide") : I18n::tr ("studio.show"));
    panner.setTitle (showControls ? I18n::tr ("studio.hideControls") : I18n::tr ("studio.showControls"));
    editor->setup.setTitle (selected (Panel::setup) ? I18n::tr ("studio.backFromSpeakerPlacement") : I18n::tr ("studio.speakerPlacement"));
    panner.setTooltip (showControls ? I18n::tr ("studio.hideSceneControls") : I18n::tr ("studio.showSceneControls"));
    objectList.setTooltip (selected (Panel::sources) ? I18n::tr ("studio.backFromObjectListEsc") : I18n::tr ("studio.showObjectLevelsMixAndPosition5"));
}

void SpeakerRoomComponent::refreshSpeakerText()
{
    const bool native = editor->nativeView;
    speakers.setButtonText (native ? I18n::tr ("studio.reference") : I18n::tr ("studio.speakers"));
    speakers.setTooltip (native ? I18n::tr ("studio.referenceSpeakerLevelsOnlyNativeObjectsFeed")
                                 : I18n::tr ("studio.showSpeakersAndLevels1"));
    combined.setTooltip (native ? I18n::tr ("studio.overlayTheReferenceLayoutOnTheNative")
                                 : I18n::tr ("studio.showSpeakersAndObjectPositionsTogether3"));
    speakers.setTitle (speakers.getButtonText());

}

void SpeakerRoomComponent::goBack()
{
    if ((previousPanel == Panel::sources && ! showsObjects())
        || (previousPanel == Panel::setup && ! editor->setup.isEnabled()))
        previousPanel = primaryPanel;
    setPanel (previousPanel);
    previousPanel = primaryPanel;
    changeMode();
}

void SpeakerRoomComponent::inspectObject (uint64_t id)
{
    editor->selectedObject = id;
    if (! showControls || activePanel != Panel::sources)
    {
        setPanel (Panel::sources);
        changeMode();
    }
    else
    {
        syncEditor();
        repaint();
    }
}

void SpeakerRoomComponent::publishObjects (const ObjectAudio::ObjectMix& mix)
{
    if (! mixer.controller.setObjectMix (mix) && mixer.onError)
        mixer.onError (I18n::tr ("studio.thePlayingSceneChangedSelectTheObject"));
    syncEditor();
    repaint();
}

void SpeakerRoomComponent::editObject (const ObjectAudio::ObjectEdit& edit)
{
    auto mix = editor->objectMix;
    auto slot = std::ranges::find_if (mix.edits, [&] (const auto& e) { return e.active() && e.id == edit.id; });
    if (slot == mix.edits.end())
        slot = std::ranges::find_if (mix.edits, [] (const auto& e) { return ! e.active(); });
    if (slot == mix.edits.end())
    {
        if (mixer.onError)
            mixer.onError (I18n::format ("studio.resetAnObjectBeforeEditingAnotherOne",
                { { "count", juce::String (static_cast<int> (mix.edits.size())) } }));
        return;
    }
    *slot = edit;
    publishObjects (mix);
}

const ObjectAudio::Point* SpeakerRoomComponent::objectAt (juce::Point<float> cursor) const
{
    if (! room || ! showsObjects() || ! room->containsOverlayPoint (cursor)) return nullptr;
    const auto radius = editor->style.objects.selectionRadius() + 1.f;
    float nearest = std::numeric_limits<float>::max();
    const ObjectAudio::Point* target = nullptr;
    for (const auto& p : editor->displayed.points)
    {
        const auto origin = room->project (SpatialRoom::objectPosition (p.x, p.y, p.z));
        if (! room->hitsMarker (cursor, origin, radius)) continue;
        const auto distance = cursor.getDistanceFrom (origin);
        if (distance < nearest)
        {
            target = &p;
            nearest = distance;
        }
    }
    return target;
}

int SpeakerRoomComponent::speakerAt (juce::Point<float> cursor) const
{
    return room && editor->setup.isEnabled() && room->fieldBounds().contains (cursor.toInt())
         ? room->speakerAt (cursor) : -1;
}

juce::String SpeakerRoomComponent::getTooltip()
{
    if (! editor->mapCursor || ! tooltipArea().contains (editor->mapCursor->toInt()) || editor->flatStereo) return {};
    if (editor->controls.drawing()) return I18n::tr ("studio.dragToDrawALoop");
    if (objectAt (*editor->mapCursor))
        return editor->displayed.editable ? I18n::tr ("studio.dragToMoveTheObjectShiftDrag") : I18n::tr ("studio.selectTheObjectToFollowIt");
    if (speakerAt (*editor->mapCursor) >= 0) return I18n::tr ("studio.selectThisSpeaker");
    if (! editor->mapping.isVisible())
    {
        const auto settings = mixer.controller.getSpatialSettings();
        if ((editor->canPan && Spatial::canPanSource (editor->monitor.input, settings.mode)) || editor->fieldScene (settings))
            return I18n::tr ("studio.dragTheBackgroundToRotateDragA");
        if (editor->headphones && ! mixer.controller.headTracking().read().live())
            return I18n::tr ("studio.dragTheBackgroundToRotateDragThe");
    }
    return I18n::tr ("studio.dragToRotateScrollToZoomDouble");
}

void SpeakerRoomComponent::mouseMove (const juce::MouseEvent& e)
{
    editor->mapCursor = e.position;
    if (editor->controls.isVisible() && mixer.controller.getSpatialSettings().mode == Spatial::Mode::soundfield)
        repaint (scene);
    const auto* point = objectAt (e.position);
    editor->inspector.highlight (point ? std::optional (point->id) : std::nullopt);
}

void SpeakerRoomComponent::mouseExit (const juce::MouseEvent&)
{
    editor->mapCursor.reset();
    if (editor->controls.isVisible() && mixer.controller.getSpatialSettings().mode == Spatial::Mode::soundfield)
        repaint (scene);
    editor->inspector.highlight ({});
}

void SpeakerRoomComponent::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown()) return;
    editor->mapCursor.reset();
    orbiting = ! editor->flatStereo && scene.contains (e.getPosition());
    if (! orbiting) return;
    // A click can arrive after a layout change and before the next paint.
    updateProjection (mixer.controller.getSpatialSettings());
    dragStart = camera;
    if (const auto* point = editor->controls.drawing() ? nullptr : objectAt (e.position))
    {
        editor->grabbed = *point;
        editor->inspector.highlight (point->id);
        editor->grabOffset = room->project (SpatialRoom::objectPosition (point->x, point->y, point->z)) - e.position;
        orbiting = false;
        return;
    }
    if (! editor->mapping.isVisible() && room)
    {
        auto settings = mixer.controller.getSpatialSettings();
        const bool field = editor->fieldScene (settings);
        const bool pan = editor->canPan && Spatial::canPanSource (editor->monitor.input, settings.mode);
        const auto seconds = mixer.playbackSeconds();
        draggingSource = (pan || field) && editor->overlay.mouseDown (e.position, e.mods, *room, settings,
            seconds, editor->controls.drawing(), editor->controls.motionTarget());
        if (field && ! draggingSource && activePanel == Panel::rendering && editor->monitor.input != Spatial::Input::objects)
        {
            const int index = editor->overlay.grabChannel (e.position, *room, settings, seconds, editor->controls.sourceBed(),
                                                          editor->mode == MonitorMode::before);
            if (index >= 0)
            {
                editor->controls.selectSource (index);
                draggingSource = true;
                repaint();
            }
        }
        editor->turning = ! draggingSource && editor->headphones && ! editor->controls.drawing()
                       && ! mixer.controller.headTracking().read().live()
                       && editor->listener.mouseDown (e.position, *room, settings);
        if (draggingSource || editor->turning) orbiting = false;
    }
}

void SpeakerRoomComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (editor->grabbed && room)
    {
        if (! editor->displayed.editable || e.getDistanceFromDragStart() < 3) return;
        const auto& p = *editor->grabbed;
        ObjectAudio::ObjectEdit edit;
        if (const auto* prior = editor->objectMix.find (p.id)) edit = *prior;
        edit.id = p.id;
        ObjectAudio::Position position { p.x, p.y, p.z };
        if (e.mods.isShiftDown())
            position.z = p.z - 2.f * static_cast<float> (e.getDistanceFromDragStartY())
                                  / static_cast<float> (std::max (1, scene.getHeight()));
        else
        {
            const auto world = room->onHorizontalPlane (e.position + editor->grabOffset,
                                                         SpatialRoom::objectPosition (p.x, p.y, p.z));
            position.x = .5f + .5f * world.x / SpatialRoom::floorDeck.x;
            position.y = .5f + .5f * world.z / SpatialRoom::floorDeck.z;
        }
        const auto settings = mixer.controller.getSpatialSettings();
        if (settings.fieldActive())
        {
            const Spatial::FieldTransform transform (settings, mixer.playbackSeconds());
            const auto local = transform.inverse ({ 2 * position.x - 1, position.z, 2 * position.y - 1 });
            position = { (local.x + 1) * .5f, (local.z + 1) * .5f, local.y };
        }
        position.x = std::clamp (position.x, 0.f, 1.f);
        position.y = std::clamp (position.y, 0.f, 1.f);
        position.z = std::clamp (position.z, -1.f, 1.f);
        edit.position = position;
        editObject (edit);
        return;
    }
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
    if (draggingSource && room)
    {
        auto settings = mixer.controller.getSpatialSettings();
        if (editor->overlay.mouseDrag (e.position, e.mods, *room, settings, mixer.playbackSeconds()))
        {
            mixer.controller.setSpatialSettings (settings);
            syncEditor();
            repaint();
        }
        return;
    }
    if (! orbiting || ! e.mouseWasDraggedSinceMouseDown()) return;
    camera = SpatialRoom::dragRoom (dragStart, static_cast<float> (e.getDistanceFromDragStartX()),
                                  static_cast<float> (e.getDistanceFromDragStartY()));
    repaint();
}

void SpeakerRoomComponent::editSpeaker (std::optional<int> channel)
{
    if (! showControls || activePanel != Panel::setup || editor->setupPage != SetupPage::positions)
    {
        setPanel (Panel::setup);
        editor->setupPage = SetupPage::positions;
        changeMode();
    }
    editor->mapping.select (channel.value_or (editor->mapping.selectedChannel()), true);
}

void SpeakerRoomComponent::mouseUp (const juce::MouseEvent& e)
{
    if (const auto grabbed = std::exchange (editor->grabbed, {}))
    {
        editor->inspector.highlight ({});
        inspectObject (grabbed->id);
        editor->inspector.revealSelection (true);
    }
    else if (orbiting && e.mouseWasClicked())
    {
        // A drag starting on a cabinet or its level label still rotates the room.
        if (const int channel = speakerAt (e.mouseDownPosition); channel >= 0)
            editSpeaker (channel);
    }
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
    if (objectAt (e.position) || speakerAt (e.position) >= 0) return;
    if (room)
    {
        auto settings = mixer.controller.getSpatialSettings();
        const auto pose = mixer.controller.headTracking().read();
        auto listener = settings;
        if (pose.live())
        {
            listener.headphones = editor->headphones;
            pose.apply (listener);
        }
        const bool hitSource = editor->canPan && Spatial::canPanSource (editor->monitor.input, settings.mode)
                            && editor->overlay.mouseDoubleClick (e.position, *room, settings,
                                                                                 mixer.playbackSeconds());
        const bool hitListener = ! hitSource && editor->headphones && editor->listener.mouseDoubleClick (e.position, *room, listener);
        if (hitSource || hitListener)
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
    const auto cursor = getMouseXYRelative();
    if (! orbiting && (objectAt (cursor.toFloat()) || speakerAt (cursor.toFloat()) >= 0))
        return juce::MouseCursor::PointingHandCursor;
    return ! editor->flatStereo && (orbiting || scene.contains (cursor)) ? juce::MouseCursor::DraggingHandCursor
                                                                        : juce::MouseCursor::NormalCursor;
}

bool SpeakerRoomComponent::keyPressed (const juce::KeyPress& key)
{
    const auto code = key.getKeyCode();
    if (code == juce::KeyPress::escapeKey)
    {
        if (! showControls) toggleControls();
        else if (activePanel == Panel::setup || activePanel == Panel::sources) goBack();
        else dismiss();
        return true;
    }
    if (code == juce::KeyPress::homeKey) { resetCamera(); return true; }
    if (! key.getModifiers().isAnyModifierKeyDown() && code >= '1' && code <= '7')
    {
        const std::array buttons { &speakers, &objects, &combined, &panner, &objectList, &editor->setup, &monitorTab };
        auto& button = *buttons[static_cast<size_t> (code - '1')];
        // Panel shortcuts also open the inspector when its tabs are folded away.
        const auto available = code >= '6' ? panner.isVisible() : button.isVisible();
        if (! available || ! button.isEnabled()) return false;
        if (code <= '3') button.setToggleState (true, juce::dontSendNotification);
        button.onClick();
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
    g.drawText (db <= -60 ? juce::String::fromUTF8 ("−∞") : I18n::decimal (db, 1), value, juce::Justification::centredRight);
    const auto rail = row.withSizeKeepingCentre (row.getWidth(), style.frame.meterThickness * (large ? 2.5f : 1.f));
    g.setColour (style.frame.meterTrack.value_or (style.ink.withAlpha (.12f)));
    g.fillRoundedRectangle (rail, 2);
    g.setColour (colour);
    g.fillRoundedRectangle (rail.withWidth (rail.getWidth() * std::clamp ((db + 60) / 60, 0.f, 1.f)), 2);
}

void drawStereoLevels (juce::Graphics& g, const Style& style, juce::Rectangle<float> row,
                       const juce::String& title, const StereoPeaks& peaks)
{
    g.setColour (style.muted);
    g.setFont (style.font);
    const bool compact = row.getWidth() < 360.f;
    g.drawText (title, row.removeFromLeft (compact ? 48.f : 102.f), juce::Justification::centredLeft);
    if (compact && row.getHeight() >= 30.f)
    {
        drawChannel (g, style, row.removeFromTop (row.getHeight() / 2), 0, peaks[0], false);
        drawChannel (g, style, row, 1, peaks[1], false);
        return;
    }
    const auto width = (row.getWidth() - (compact ? 10.f : 28.f)) / 2;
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
        g.drawText (peaks == &input ? I18n::tr ("studio.stereoInput") : I18n::tr ("studio.masterOutput"), title, juce::Justification::centredLeft);
        g.setColour (style.muted);
        g.setFont (style.font);
        g.drawText (I18n::tr ("studio.samplePeakDbfs"), title, juce::Justification::centredRight);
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

SpatialRoom::View makeRoom (juce::Rectangle<int> scene, PlotCamera camera, const Style& style,
                            OutputLayout layout, Mode mode, std::optional<float> pairAngle,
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
        const auto standard = SpatialSpeakerSetup::referencePosition (channel, pairAngle);
        const auto direction = edit.position (standard);
        if ((pairAngle || (selected >= 0 && layout == OutputLayout::stereo)) && mode == Mode::speakers)
            label += "  " + SpatialControls::formatAzimuth (direction.azimuth);
        auto cabinet = standard.distance > 0 ? SpatialRoom::directionalCabinet (standard, pairAngle.has_value(), edit)
                                             : SpatialRoom::outputCabinet (plan.speakers[n], lfe);
        nodes[n] = { cabinet, label, static_cast<int> (n) == selected };
        ++n;
    }
    return { scene, camera, style.font, std::span (nodes).first (n), mode, style.markerRoundness };
}
}

SpeakerRoomComponent::Projection SpeakerRoomComponent::updateProjection (const Spatial::Settings& settings)
{
    const auto& meter = mixer.masterMeter();
    const auto& monitor = editor->monitor;
    const auto& style = editor->style;
    const bool binaural = editor->headphones;
    const bool postMaster = editor->postMaster();
    const bool sourceHrtf = binaural && ! postMaster;
    const bool movingSource = editor->canPan && Spatial::canPanSource (monitor.input, settings.mode)
                           && ! (sourceHrtf && settings.bypassed && editor->mapping.isVisible());
    const bool virtualStereo = sourceHrtf && editor->canPan && monitor.input != Spatial::Input::mono && ! movingSource;
    const bool virtualMap = sourceHrtf && ! editor->canPan && monitor.binaural;
    const bool onlyObjects = objects.isVisible() && objects.getToggleState();
    const bool headphonePanner = sourceHrtf && movingSource;
    const auto display = virtualMap ? monitor.layout : editor->monitorLayout (meter.outputLayout());
    static constexpr Spatial::SpeakerMap reference {};
    const auto& map = editor->mode == MonitorMode::apple || (virtualMap && monitor.native)
                    ? reference : settings.map (display, postMaster || virtualMap || virtualStereo);
    const int selected = editor->mapping.isVisible() ? editor->mapping.selectedChannel() : -1;
    const bool fieldView = editor->fieldScene (settings) && monitor.input != Spatial::Input::objects;
    const auto mode = movingSource || fieldView ? Mode::panner : onlyObjects ? Mode::objects
                    : showsObjects() ? Mode::combined : Mode::speakers;
    const bool fixedPair = virtualStereo || (editor->mode == MonitorMode::binaural && display == OutputLayout::stereo);
    const auto angle = fixedPair ? std::optional<float> (settings.speakerAngle) : std::nullopt;
    const bool showInput = monitor.input == Spatial::Input::stereo;
    // Meter information can change without resizing the room or its hit-test projection.
    const int meterHeight = style.frame.meterHeight + (scene.getWidth() < sideBySideMeterWidth ? 16 : 0);
    const auto field = scene.withTrimmedBottom (showInput || binaural ? meterHeight : 0);
    if (! editor->flatStereo && (! room || roomLayout != display || editor->cachedAngle != angle
        || editor->cachedMap != map || editor->cachedSelection != selected
        || ! room->matches (field, camera, style.font, mode, style.markerRoundness)))
    {
        roomLayout = display;
        editor->cachedAngle = angle;
        editor->cachedMap = map;
        editor->cachedSelection = selected;
        if (headphonePanner)
            room.emplace (field, camera, style.font, std::span<const SpatialRoom::Speaker> {}, mode, style.markerRoundness);
        else
            room = makeRoom (field, camera, style, display, mode, angle, map, selected);
    }
    return { virtualStereo, virtualMap, movingSource, headphonePanner, display, map, selected, mode, showInput, field };
}

void SpeakerRoomComponent::paint (juce::Graphics& g)
{
    const auto& style = editor->style;
    const auto& meter = mixer.masterMeter();
    auto settings = mixer.controller.getSpatialSettings();
    const auto pose = mixer.controller.headTracking().read();
    settings.headphones = editor->headphones;
    pose.apply (settings);
    const auto time = mixer.playbackSeconds();
    const auto& monitor = editor->monitor;
    const bool binaural = editor->headphones;
    const bool postMaster = editor->postMaster();
    const bool sourceHrtf = binaural && ! postMaster;
    const auto& input = editor->readings;
    const StereoPeaks stereoPeaks { input.peaks[0], input.peaks[1] };
    const auto [virtualStereo, virtualMap, movingSource, headphonePanner, display, map, selected, mode, showInput, field]
        = updateProjection (settings);
    const bool upmixing = ! settings.bypassed && editor->canUpmix && settings.upmix && settings.upmixAmount > 0 && ! movingSource;
    const auto& source = editor->displayed;
    const auto footerBounds = scene.withY (scene.getBottom()).withHeight (style.frame.footerHeight);
    const auto radius = ConsoleLayout::StripMetrics (mixer).panelRadius (0);
    const auto header = getLocalBounds().withHeight (scene.getY());
    juce::Path panels;
    panels.addRoundedRectangle (scene.getUnion (footerBounds).toFloat(), radius);
    if (editor->viewport.isVisible())
        panels.addRoundedRectangle (editor->viewport.getBounds().toFloat(), radius);
    g.setColour (style.surface);
    g.fillPath (panels);
    panels.addRectangle (header);
    g.reduceClipRegion (panels);
    SpatialRoom::drawRegion (g, mixer, "spatial.header", header, settings.bypassed);
    SpatialRoom::drawRegion (g, mixer, "spatial.footer", footerBounds);
    if (editor->viewport.isVisible())
    {
        const auto sidebar = editor->viewport.getBounds();
        SpatialRoom::drawRegion (g, mixer, "spatial.inspector", sidebar);
        SpatialRoom::drawRegion (g, mixer, "spatial.sidebar", sidebar, activePanel == Panel::monitoring);
    }
    auto key = summary;
    g.setFont (style.font);
    const auto separator = juce::String::fromUTF8 ("  ·  ");
    juce::String sceneName;
    const auto* route = mixer.visibleSignalPath();
    const bool sceneWarning = settings.bypassed && ! (route && route->scene.bypassed);
    const bool monitorWarning = settings.monitorBypassed && binaural && ! (route && route->monitor.bypassed)
                             && ! (activePanel == Panel::monitoring && editor->viewport.isVisible());
    if (sceneWarning && monitorWarning)
        sceneName = I18n::tr ("studio.sceneAndMonitorBypassed");
    else if (sceneWarning)
        sceneName = SignalPath::sceneBypassText();
    else if (monitorWarning)
        sceneName = SignalPath::monitorBypassText();
    else if (route == nullptr)
    {
        const bool live = mixer.controller.isLiveInputSelected();
        if (! live && monitor.input == Spatial::Input::none && input.discreteChannels <= 0 && ! input.available)
            sceneName = I18n::tr ("studio.noInput");
        else
        {
            sceneName = live ? I18n::tr ("studio.liveInput")
                      : monitor.input == Spatial::Input::objects ? I18n::tr ("studio.objects")
                      : input.discreteChannels > 0 ? juce::String (input.discreteChannels) + I18n::tr ("studio.channelAbbr")
                      : localisedOutputLayoutName (input.available ? input.layout : monitor.layout);
            const auto rendering = OutputStageComponent::rendering (editor->mode, meter.outputLayout(),
                                                                    mixer.controller.isPlaying(), monitor, settings);
            if (rendering.transform.isNotEmpty()) sceneName += separator + rendering.transform;
            sceneName += separator + (binaural ? rendering.monitor : localisedOutputLayoutName (display) + I18n::tr ("studio.mixSuffix"));
        }
    }
    if (monitor.input == Spatial::Input::objects && editor->objectMix.active())
    {
        const auto& edits = editor->objectMix.edits;
        const auto changed = std::ranges::count_if (edits, &ObjectAudio::ObjectEdit::active);
        if (sceneName.isNotEmpty()) sceneName += separator;
        sceneName += I18n::format (changed == 1 ? "studio.editedCountOne" : "studio.editedCount",
                                   {{ "count", juce::String (static_cast<int> (changed)) }});
        if (! editor->inspector.isVisible())
        {
            if (std::ranges::any_of (edits, &ObjectAudio::ObjectEdit::solo)) sceneName += separator + I18n::tr ("studio.soloLabel");
            if (std::ranges::any_of (edits, &ObjectAudio::ObjectEdit::muted)) sceneName += separator + I18n::tr ("studio.muted");
            if (! settings.bypassed && std::ranges::any_of (edits, [] (const auto& e) { return e.position.has_value(); }))
                sceneName += separator + I18n::tr ("studio.fixed");
        }
    }
    const auto hovered = editor->inspector.highlightedObject();
    const auto selectedId = editor->inspector.isVisible() ? editor->selectedObject : std::nullopt;
    const auto detail = hovered ? hovered : selectedId;
    if (detail && key.getWidth() >= juce::GlyphArrangement::getStringWidthInt (style.font, sceneName) + 256)
    {
        const auto point = std::ranges::find (source.points, *detail, &ObjectAudio::Point::id);
        if (point != source.points.end())
        {
            auto readout = key.removeFromRight (246);
            g.setColour (SpatialRoom::objectColour (style, point->id));
            g.drawText (I18n::tr ("studio.objectPrefix") + juce::String (point->ordinal + 1), readout.removeFromLeft (78), juce::Justification::centredLeft);
            g.setColour (style.ink);
            g.drawText ("X  " + juce::String (point->x, 3), readout.removeFromLeft (54), juce::Justification::centredLeft);
            g.drawText ("Y  " + juce::String (point->y, 3), readout.removeFromLeft (54), juce::Justification::centredLeft);
            g.drawText ("Z  " + juce::String (point->z, 3), readout, juce::Justification::centredLeft);
        }
    }
    if (movingSource && settings.mode == Spatial::Mode::pair
        && key.getWidth() >= juce::GlyphArrangement::getStringWidthInt (style.font, sceneName) + 281)
    {
        const auto pair = Spatial::sources (settings, Spatial::at (settings, time));
        for (size_t i : { 1u, 0u })
        {
            const auto text = (i == 0 ? "L  " : "R  ") + SpatialControls::formatAzimuth (pair[i].azimuth)
                            + " / " + SpatialControls::formatAzimuth (pair[i].elevation);
            g.setColour (i == 0 ? style.height : style.bed);
            g.drawFittedText (text, key.removeFromRight (112), juce::Justification::centredRight, 1, .86f);
        }
        g.setColour (style.muted);
        g.drawText (I18n::tr ("studio.azEl"), key.removeFromRight (49), juce::Justification::centredRight);
        key.removeFromRight (8);
    }
    g.setColour (style.muted);
    if (sceneWarning || monitorWarning) g.setColour (style.hold);
    if (key.getWidth() >= 84) g.drawFittedText (sceneName, key, juce::Justification::centredLeft, 1, .9f);
    if (editor->flatStereo)
    {
        drawOriginal (g, style, scene, stereoPeaks, { meter.samplePeak (0), meter.samplePeak (1) });
        g.setColour (style.muted);
        g.setFont (style.font);
        g.drawText (I18n::tr ("studio.levelsBeforeAndAfterTheMasterChain"), footerBounds,
                    juce::Justification::centred);
        return;
    }
    auto footer = footerBounds.toFloat().reduced (12, 0);
    const auto legend = [&] (juce::Colour colour, const juce::String& label, float width)
    {
        auto slot = footer.removeFromLeft (width);
        g.setColour (colour);
        g.fillEllipse (slot.getX(), slot.getCentreY()-3.5f, 7, 7);
        g.setColour (style.ink.withAlpha (0.86f));
        g.drawText (label, slot.withTrimmedLeft (14), juce::Justification::centredLeft);
    };
    const bool overview = ! showControls && mode != Mode::panner;
    const bool rms = overview && meter.showTruePeak() && ! virtualMap && ! virtualStereo;
    if (! overview)
    {
        const auto centre = Spatial::at (settings, time);
        if (settings.bypassed && (movingSource || editor->fieldScene (settings)))
            legend (style.hold, I18n::tr ("studio.preview"), 90);
        else if (editor->fieldScene (settings) && monitor.input != Spatial::Input::objects)
        {
            const auto layout = upmixing ? meter.outputLayout() : monitor.layout;
            legend (style.height, localisedOutputLayoutName (layout) + I18n::tr ("studio.sourceCount"), 122);
        }
        else if (upmixing)
            legend (style.bed, I18n::tr ("studio.upmix"), 90);
        else if (! editor->canPan)
        {
            if (source.available)
            {
                const auto count = static_cast<int> (source.points.size());
                legend (style.hold, juce::String (count) + I18n::tr (count == 1 ? "studio.objectUnit" : "studio.objectsUnit"), 106);
                if (virtualMap && monitor.native && mode != Mode::objects)
                    legend (style.bed, I18n::tr ("studio.referencePeaks"), 128);
            }
            else
                legend (style.bed, virtualMap && monitor.native ? I18n::tr ("studio.referencePeaks") : postMaster ? I18n::tr ("studio.virtualSpeakers")
                                 : virtualMap ? I18n::tr ("studio.speakerPeaks") : I18n::tr ("studio.channelMix"), 128);
        }
        else if (virtualStereo)
            legend (style.bed, I18n::tr ("studio.inputPeaks"), 110);
        else if (! Spatial::movable (settings.mode))
            legend (style.ink.withAlpha (.62f), I18n::tr ("studio.original"), 90);
        else
        {
            const auto az = centre.azimuth;
            const auto degrees = juce::String::fromUTF8 ("°");
            legend (style.hold, I18n::tr ("studio.azimuthPrefix") + juce::String (juce::roundToInt (az)) + degrees, 88);
            legend (style.height, I18n::tr ("studio.elevationPrefix") + juce::String (juce::roundToInt (centre.elevation)) + degrees, 82);
            g.drawText (juce::String (centre.distance, 2) + " m", footer.removeFromLeft (78), juce::Justification::centredLeft);
        }
        g.setColour (style.muted);
        g.drawText (juce::String (time, 2) + " s", footer.removeFromLeft (100), juce::Justification::centredLeft);
    }
    else if (mode != Mode::objects)
    {
        if (virtualMap && monitor.native) legend (style.ink, I18n::tr ("studio.reference"), 92);
        legend (style.bed, I18n::tr ("studio.earLevel"), 86);
        if (SpeakerMeterLayout (toAudioChannelSet (display).getChannelTypes()).bankRows == 2) legend (style.height, I18n::tr ("studio.height"), 76);
        if (toAudioChannelSet (display).getChannelIndexForType (juce::AudioChannelSet::LFE) >= 0)
            legend (style.bass, "LFE", 58);
        g.setColour (style.muted);
        g.drawText (rms ? I18n::tr ("studio.rmsTruePeakDbfs") : I18n::tr ("studio.samplePeakDbfsLabel"), footer.removeFromLeft (160),
                    juce::Justification::centredLeft);
    }
    if (overview && showsObjects())
    {
        g.setColour (style.ink.withAlpha (0.86f));
        const auto dot = footer.removeFromLeft (17).getCentre().translated (-3, 0);
        g.drawEllipse (juce::Rectangle<float> (10, 10).withCentre (dot), 1.25f);
        if (! source.points.empty()) g.fillEllipse (juce::Rectangle<float> (4, 4).withCentre (dot));
        if (source.available)
        {
            const auto count = static_cast<int> (source.points.size());
            const auto objectCount = count == 0 ? I18n::tr ("studio.noActiveObjects")
                                             : juce::String (count) + (count == 1 ? I18n::tr ("studio.objectUnit") : I18n::tr ("studio.objectsUnit"));
            g.drawText (objectCount, footer.removeFromLeft (118), juce::Justification::centredLeft);
            g.setColour (style.muted);
            g.drawText (juce::String (source.positionSeconds, 3) + " s", footer.removeFromLeft (96), juce::Justification::centredLeft);
        }
        else
            g.drawText (I18n::tr ("studio.noObjectPositionData"), footer.removeFromLeft (214), juce::Justification::centredLeft);
    }
    g.setColour (style.muted);
    if (binaural && pose.live())
        g.drawText (I18n::tr ("studio.roll") + juce::String (pose.rollDegrees(), 1) + juce::String::fromUTF8 ("°"),
                    footer, juce::Justification::centredRight);

    const auto& signal = meter.meterReadings();
    std::array<SpatialRoom::Level, maximumOutputChannels> levels;
    const auto active = std::span (levels).first (headphonePanner || mode == Mode::objects ? 0u : static_cast<size_t> (getChannelCount (roomLayout)));
    for (size_t i = 0; i < active.size(); ++i)
    {
        const int feed = virtualMap ? static_cast<int> (i) : map.slots[i].input (static_cast<int> (i));
        if (feed < 0)
        {
            active[i] = { -60.f, -60.f };
            continue;
        }
        const auto channel = static_cast<size_t> (feed);
        const auto peak = virtualStereo ? stereoPeaks[channel] : virtualMap ? monitor.peaks[channel] : meter.samplePeak (channel);
        active[i] = { juce::Decibels::gainToDecibels (rms ? signal.rms[channel] * std::sqrt (2.0f) : peak, -60.0f),
                      juce::Decibels::gainToDecibels (rms ? signal.truePeak[channel] : peak, -60.0f) };
    }
    room->draw (g, style, active, rms, source.points, binaural);
    if (selectedId || hovered)
    {
        juce::Graphics::ScopedSaveState saved (g);
        room->clipOverlay (g);
        for (const auto& point : source.points)
            if (point.id == selectedId || point.id == hovered)
            {
                const auto p = room->project (SpatialRoom::objectPosition (point.x, point.y, point.z));
                const auto colour = SpatialRoom::objectColour (style, point.id);
                const auto diameter = 2 * style.objects.selectionRadius();
                const auto ring = juce::Rectangle<float> (diameter, diameter).withCentre (p);
                if (point.id == hovered)
                {
                    g.setColour (colour.withMultipliedAlpha (.17f));
                    style.fillMarker (g, ring);
                }
                g.setColour (point.id == selectedId ? style.objects.selected.value_or (style.hold) : colour);
                style.outlineMarker (g, ring, 1.6f);
            }
    }
    if (binaural) editor->listener.draw (g, *room, style, settings);
    if (movingSource || editor->fieldScene (settings))
    {
        if (settings.bypassed) g.beginTransparencyLayer (style.overlay.bypassOpacity);
        editor->overlay.draw (g, *room, style, settings, time, editor->controls.drawing(), editor->controls.motionTarget());
        if (editor->fieldScene (settings) && monitor.input != Spatial::Input::objects)
        {
            const auto bed = editor->canUpmix && settings.upmix && settings.upmixAmount > 0 ? meter.outputLayout() : monitor.layout;
            editor->overlay.drawField (g, *room, style, settings, time, bed, editor->controls.fieldSelection(),
                                       sourceHrtf, editor->mapCursor);
        }
        if (settings.bypassed) g.endTransparencyLayer();
    }
    auto meters = scene.toFloat().withTop (static_cast<float> (field.getBottom()));
    g.setColour (style.surface);
    g.fillRect (meters);
    meters = meters.withSizeKeepingCentre (std::min (530.f, meters.getWidth() - 2 * meterInset), meters.getHeight());
    if (showInput && binaural)
    {
        const bool stackMeters = scene.getWidth() < sideBySideMeterWidth;
        auto inputLevels = stackMeters ? meters.removeFromTop (meters.getHeight() / 2)
                                       : meters.removeFromLeft (meters.getWidth() / 2);
        const auto gap = stackMeters ? 0.f : 10.f;
        drawStereoLevels (g, style, inputLevels.withTrimmedRight (gap), I18n::tr ("studio.input"), stereoPeaks);
        drawStereoLevels (g, style, meters.withTrimmedLeft (gap), I18n::tr ("studio.output"), mixer.controller.getMonitorPeaks());
    }
    else if (binaural)
        drawStereoLevels (g, style, meters, meters.getWidth() < 360 ? I18n::tr ("studio.output") : I18n::tr ("studio.monitorOut"), mixer.controller.getMonitorPeaks());
    else if (showInput)
        drawStereoLevels (g, style, meters, meters.getWidth() < 360 ? I18n::tr ("studio.input") : I18n::tr ("studio.stereoInput"), stereoPeaks);
}
