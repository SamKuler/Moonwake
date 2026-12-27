#include "SpatialControls.h"
#include "ConsoleActions.h"
#include "OutputLayoutMenu.h"
#include "EqControls.h"
#include "ui/SkinMenu.h"
#include "SpatialRoomView.h"
#include "ConsoleMixerComponent.h"
#include "JuceSkinAdapter.h"
#include "SkinScrollViewport.h"
#include "audio/AppleSpatialMixer.h"
#include "audio/SpatialMonitor.h"
#include "audio/SpatialHeadphones.h"
#include "audio/SpatialUpmixer.h"
#include "audio/VirtualSpeakers.h"
#include "audio/HrtfProfile.h"
#include "app/ProductPaths.h"

#include <algorithm>

using Spatial::Input;
using Spatial::Layout;
using Spatial::Mode;
using Spatial::Motion;
using Spatial::Renderer;
using Spatial::TrackingState;

namespace
{
juce::String motionSummary (const Spatial::Trajectory& track)
{
    const char* name = "";
    switch (track.motion)
    {
        case Motion::still: return "Still";
        case Motion::orbit: name = "Orbit"; break;
        case Motion::flyBy: name = "Fly-by"; break;
        case Motion::pendulum: name = "Pendulum"; break;
        case Motion::custom: name = "Path"; break;
    }
    return juce::String (name) + juce::String::fromUTF8 (" · ") + juce::String (track.period, 1) + " s";
}

void splitRow (juce::Rectangle<int> row, std::initializer_list<juce::Component*> controls)
{
    int remaining = static_cast<int> (controls.size());
    for (auto* child : controls) child->setBounds (row.removeFromLeft (row.getWidth() / remaining--));
}

constexpr int levelHeaderHeight = 26;
constexpr int levelButtonWidth = 112;
constexpr int pannerKey = 25, compactKnob = 40;
int sectionGap (int height, int minimum)
{
    return juce::jlimit (minimum, 8, (height - 350) / 20);
}
}

juce::String SpatialControls::formatAzimuth (float degrees)
{
    const auto tenths = juce::roundToInt (degrees * 10.0f);
    return (tenths > 0 ? "+" : "") + juce::String (tenths * 0.1, 1) + juce::String::fromUTF8 ("°");
}

SpatialControls::SpatialControls (ConsoleMixerComponent& owner, const SpatialRoom::Style& roomStyle)
    : mixer (owner), style (roomStyle)
{
    setComponentID ("spatial.controls");
    setTitle ("Spatial audio");
    int order = 1;
    const auto add = [&] (juce::Component& child, const char* id)
    {
        child.setComponentID (id);
        child.setExplicitFocusOrder (order++);
        addAndMakeVisible (child);
    };
    const auto button = [&] (juce::TextButton& key, const char* id, const char* tip)
    {
        add (key, id);
        key.setTitle (key.getButtonText());
        key.setTooltip (tip);
    };
    const auto choice = [&] (juce::TextButton& key, const char* id, const char* tip, int group,
                             auto& parameter, auto value)
    {
        button (key, id, tip);
        key.setRadioGroupId (group);
        key.onClick = [this, &parameter, value]
        {
            parameter = value;
            publish();
        };
    };
    const auto knob = [&] (ConsoleKnob& control, const char* id, float& parameter, float scale = 1.0f)
    {
        add (control, id);
        control.onChange = [this, &parameter, scale] (double value)
        {
            parameter = static_cast<float> (value) / scale;
            publish();
        };
    };

    button (direct, "spatial.direct", "Route the original channels to their matching speakers");
    button (upmix, "spatial.upmix", "Derive ambience for extra speakers. Stereo can also feed the center from shared L/R audio.");
    button (fixed, "spatial.fixed", "Keep source channels in place and stop spatial motion");
    fixed.onClick = [this] { settings.mode = Mode::direct; publish(); };
    button (spatial, "spatial.source", "Move a point or a stereo pair");
    for (auto* key : { &direct, &upmix }) key->setRadioGroupId (1);
    button (fieldButton, "spatial.field", "Rotate, tilt or move the whole soundfield. LFE stays independent.");
    for (auto* key : { &fixed, &spatial, &fieldButton }) key->setRadioGroupId (9);
    fieldButton.onClick = [this]
    {
        if (fieldMode()) return;
        settings.mode = Mode::soundfield;
        if (settings.motion == Motion::still) settings.centre.distance = 1;
        selectedSource = -1;
        publish();
    };
    button (fieldTarget, "spatial.field.target", "Choose which source to move, animate or reset");
    JuceSkinAdapter::setButtonMark (fieldTarget, JuceSkinAdapter::ButtonMark::menu);
    fieldTarget.onClick = [this] { showFieldTargets(); };
    const auto routeChannels = [this] (bool expand)
    {
        if (upmixAvailable) settings.upmix = expand;
        if (stereoSource && ! fieldMode()) settings.mode = Mode::direct;
        publish();
    };
    direct.onClick = [routeChannels] { routeChannels (false); };
    upmix.onClick = [routeChannels] { routeChannels (true); };
    spatial.onClick = [this]
    {
        if (upmixAvailable) settings.upmix = false;
        settings.mode = input == Input::mono ? Mode::point : lastMovable;
        publish();
    };
    const auto monitorChoice = [&] (juce::TextButton& key, const char* id, const char* tip, int group, MonitorMode mode)
    {
        button (key, id, tip);
        key.setRadioGroupId (group);
        key.onClick = [this, mode] { chooseMonitor (mode); };
    };
    directOut.setButtonText (monitoringChoiceName (MonitorMode::speakers));
    before.setButtonText (monitoringChoiceName (MonitorMode::before));
    monitorChoice (directOut, "spatial.monitor.direct", "Send the mix to the device outputs", 5, MonitorMode::speakers);
    directOut.setTitle ("Speakers: direct output");
    directOut.setTooltip (monitoringDescription (MonitorMode::speakers));
    monitorChoice (before, "spatial.monitor.before", "Render the source for headphones before the stereo mix", 5, MonitorMode::before);
    before.setTitle ("Headphones: render before stereo mixing");
    button (after, "spatial.monitor.after", "Render the finished mix for headphones after Master");
    after.setRadioGroupId (5);
    after.onClick = [this] { chooseMonitor (afterEngine); };
    monitorChoice (moonwake, "spatial.monitor.moonwake", "Moonwake HRTF with adjustable virtual speakers", 6, MonitorMode::binaural);
    const auto available = AppleSpatialMixer::available();
    monitorChoice (apple, "spatial.monitor.apple", available ? "Apple Spatial Mixer with fixed speaker positions"
                                                            : "Apple Spatial Mixer is unavailable on this system", 6, MonitorMode::apple);
    apple.setEnabled (available);
    button (monitorBypass, "spatial.monitor.bypass", "Bypass headphone rendering and keep spatial processing");
    monitorBypass.setToggleable (true);
    monitorBypass.onClick = [this] { settings.monitorBypassed = ! settings.monitorBypassed; publish(); };
    button (calibration, "spatial.monitor.calibration", "Open calibration for the current output");
    calibration.onClick = [this] { if (mixer.onOpenCalibration) mixer.onOpenCalibration(); };
    button (editPorts, "spatial.monitor.ports", "Assign each mix channel to a hardware output");
    editPorts.onClick = [this] { if (onOutputPorts) onOutputPorts(); };
    button (editPositions, "spatial.monitor.placement", "Edit individual virtual speaker positions and channel assignments");
    editPositions.onClick = [this] { if (onPlacement) onPlacement (std::nullopt); };
    add (angle, "spatial.speakerAngle");
    angle.setHelp ("Angle from the front for each speaker. Adjusting restores a symmetric pair.");
    angle.onChange = [this] (double degrees)
    {
        settings.speakerAngle = static_cast<float> (degrees);
        auto& roomMap = settings.map (OutputLayout::stereo, true);
        for (auto& slot : roomMap.slots) slot = { 0, 0, false, slot.feed };
        publish();
    };

    for (int i = 0; i < 2; ++i)
    {
        auto& side = pairPositions[static_cast<size_t> (i)];
        button (side, i == 0 ? "spatial.position.left" : "spatial.position.right",
                i == 0 ? "Edit the left virtual speaker" : "Edit the right virtual speaker");
        side.onClick = [this, i] { if (onPlacement) onPlacement (i); };
    }

    button (reset, "spatial.reset", "Reset source placement and stop motion. Saved paths are kept.");
    reset.onClick = [this]
    {
        if (fieldChannel())
            settings.field (fieldLayout).set (static_cast<size_t> (selectedSource), std::nullopt);
        else if (fieldMode())
        {
            static_cast<Spatial::Trajectory&> (settings) = {};
            settings.offsetX = settings.offsetY = settings.offsetZ = settings.rotation = 0.f;
            if (input != Input::objects)
                settings.field (fieldLayout) = {};
        }
        else
        {
            Spatial::changeMotion (settings, Motion::still, mixer.playbackSeconds());
            settings.centre = {};
            settings.rotation = 0;
            settings.width = Spatial::Parameters {}.width;
            if (monitor == MonitorMode::speakers) settings.room = 0;
        }
        drawingPath = false;
        pathName.setVisible (false);
        publish();
    };
    choice (point, "spatial.point", "Sum L and R to mono and move them as one source", 4, settings.mode, Mode::point);
    choice (pair, "spatial.pair", "Pan left and right together with adjustable width", 4, settings.mode, Mode::pair);
    choice (automatic, "spatial.renderer.auto", "Use native objects when available", 2, settings.renderer, Renderer::automatic);
    choice (speakers, "spatial.renderer.speakers", "Render the mix through virtual speakers", 2, settings.renderer, Renderer::speakers);
    choice (native, "spatial.renderer.native", "Use the positions encoded in the object track", 2, settings.renderer, Renderer::native);
    choice (source, "spatial.layout.source", "Follow the source speaker layout", 3, settings.layout, Layout::source);
    choice (fiveOne, "spatial.layout.fiveOne", "Virtual 5.1 surround", 3, settings.layout, Layout::fiveOne);
    choice (sevenOneFour, "spatial.layout.sevenOneFour", "Virtual 7.1.4 with four height channels", 3, settings.layout, Layout::sevenOneFour);
    choice (nineOneSix, "spatial.layout.nineOneSix", "Virtual 9.1.6 with six height channels", 3, settings.layout, Layout::nineOneSix);
    button (moreLayouts, "spatial.layout.more", "Choose any virtual speaker layout");
    moreLayouts.setRadioGroupId (3);
    moreLayouts.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Source", true, settings.layout == Layout::source);
        menu.addSeparator();
        for (const auto& item : Spatial::virtualLayouts())
            menu.addItem (1 + static_cast<int> (item.choice), outputLayoutDisplayName (item.target), true,
                          settings.layout == item.choice);
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&moreLayouts),
                            [safe = juce::Component::SafePointer<SpatialControls> (this)] (int id)
        {
            if (! safe || ! safe->moreLayouts.isShowing() || id == 0) return;
            safe->settings.layout = static_cast<Layout> (id - 1);
            safe->publish();
        });
    };

    const auto percentage = [&] (ConsoleKnob& control, const char* id, float& parameter, const char* description)
    {
        knob (control, id, parameter, 100.f);
        control.setHelp (description);
    };
    percentage (upmixAmount, "spatial.upmix.amount", settings.upmixAmount, "Overall strength of the source upmix.");
    percentage (upmixAmbience, "spatial.upmix.ambience", settings.upmixAmbience, "Diffusion of the added surround and height channels.");
    percentage (upmixCenter, "spatial.upmix.center", settings.upmixCenter, "Center level derived from sound shared by left and right.");
    percentage (upmixSurround, "spatial.upmix.surround", settings.upmixSurround, "Level of the added ear-level speakers.");
    percentage (upmixHeight, "spatial.upmix.height", settings.upmixHeight, "Level of the added overhead speakers.");
    button (masterMix, "spatial.masterMix", "Show or hide Master sample peaks in dBFS");
    masterMix.setClickingTogglesState (true);
    masterMix.setToggleState (true, juce::dontSendNotification);
    masterMix.onClick = [this]
    {
        updateControls();
        if (onLayoutChange) onLayoutChange();
    };

    add (period, "spatial.period");
    period.onChange = [this] (double seconds)
    {
        Spatial::changePeriod (trajectory, static_cast<float> (seconds), mixer.playbackSeconds());
        publishTrajectory();
    };
    add (motion, "spatial.motion");
    motion.setTitle ("Motion");
    const auto preset = [&] (juce::TextButton& key, Motion value, const char* id, const char* tip)
    {
        key.setComponentID (id);
        key.setTitle (key.getButtonText());
        key.setTooltip (tip);
        key.setExplicitFocusOrder (motion.getNumChildComponents() + 1);
        motion.addAndMakeVisible (key);
        key.setRadioGroupId (1);
        key.onClick = [this, value] { selectMotion (value); };
    };
    preset (still, Motion::still, "spatial.motion.still", "Hold the source in place");
    preset (orbit, Motion::orbit, "spatial.motion.orbit", "Circle the listener");
    preset (flyBy, Motion::flyBy, "spatial.motion.flyBy", "Pass the listener from left to right");
    preset (pendulum, Motion::pendulum, "spatial.motion.pendulum", "Swing around the centre azimuth");
    button (custom, "spatial.motion.custom", "Loop the saved path");
    custom.setTitle ("Follow custom path");
    custom.setToggleable (true);
    custom.onClick = [this] { selectMotion (Motion::custom); };
    button (paths, "spatial.paths", "Load and manage saved paths");
    JuceSkinAdapter::setButtonMark (paths, JuceSkinAdapter::ButtonMark::menu);
    paths.onClick = [this] { showPaths(); };
    add (pathName, "spatial.path.name");
    pathName.setTitle ("Path name");
    pathName.setInputRestrictions (256);
    pathName.setEscapeAndReturnKeysConsumed (true);
    pathName.setSelectAllWhenFocused (true);
    pathName.setVisible (false);
    pathName.onReturnKey = [this] { finishPathName (true); };
    pathName.onEscapeKey = [this] { finishPathName (false); };
    button (savePath, "spatial.path.save", "Save the current path and period");
    savePath.onClick = [this]
    {
        if (pathName.isVisible()) finishPathName (true);
        else editPathName ({}, {});
    };
    button (cancelName, "spatial.path.cancel", "Cancel editing the path name");
    cancelName.onClick = [this] { finishPathName (false); };
    add (draw, "spatial.draw");
    draw.setToggleable (true);
    draw.onClick = [this]
    {
        drawingPath = ! drawingPath;
        updateControls();
    };
    button (clear, "spatial.clear", "Clear the current drawing and keep saved paths");
    clear.setTitle ("Clear custom path");
    clear.onClick = [this]
    {
        if (trajectory.motion == Motion::custom)
            Spatial::changeMotion (trajectory, Motion::still, mixer.playbackSeconds());
        trajectory.pathSize = 0;
        trajectory.path.fill ({});
        publishTrajectory();
    };
    const auto axis = [&] (ConsoleKnob& dial, const char* id, float Spatial::Position::* member)
    {
        add (dial, id);
        dial.onChange = [this, member] (double value) { setSourceCoordinate (member, value); };
    };
    axis (azimuth, "spatial.azimuth", &Spatial::Position::azimuth);
    axis (elevation, "spatial.elevation", &Spatial::Position::elevation);
    axis (distance, "spatial.distance", &Spatial::Position::distance);
    knob (offsetX, "spatial.field.right", settings.offsetX);
    knob (offsetY, "spatial.field.up", settings.offsetY);
    knob (offsetZ, "spatial.field.back", settings.offsetZ);
    knob (width, "spatial.width", settings.width);
    knob (rotation, "spatial.rotation", settings.rotation);
    knob (room, "spatial.room", settings.room, 100.0f);

   #if JUCE_MAC
    add (track, "spatial.trackHead");
    track.setTitle ("Head tracking");
    track.setToggleable (true);
    track.onClick = [this] { if (onTrack) onTrack (pose.state == TrackingState::off); };
   #endif
    button (recenter, "spatial.recenter", "Face forward and level the listener's head");
    recenter.setTitle ("Recenter listener");
    recenter.onClick = [this]
    {
        if (pose.live() && onRecenter) onRecenter();
        else { settings.yaw = settings.pitch = 0; publish(); }
    };
    button (hrtf, "spatial.hrtf", "Choose the headphone response or import a SOFA file");
    hrtf.onClick = [this] { showHrtfs(); };
    knob (yaw, "spatial.yaw", settings.yaw);
    knob (pitch, "spatial.pitch", settings.pitch);
    updateControls();
}

void SpatialControls::showHrtfs()
{
    const auto ids = Spatial::HrtfProfile::installed (ProductPaths::applicationDataRoot());
    juce::PopupMenu menu;
    menu.addSectionHeader ("Headphone response");
    menu.addItem (1, "MIT KEMAR", true, settings.hrtfId.isEmpty());
    for (int i = 0; i < ids.size(); ++i)
        menu.addItem (i + 3, Spatial::HrtfProfile::name (ids[i]), true, settings.hrtfId == ids[i]);
    menu.addSeparator();
    SkinMenu::add (menu, "import", 2, juce::String::fromUTF8 ("Import SOFA…"));
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&hrtf),
                        [safe = juce::Component::SafePointer<SpatialControls> (this), ids] (int selected)
    {
        if (! safe || ! safe->hrtf.isShowing() || selected == 0) return;
        if (selected == 1)
        {
            safe->settings.hrtfId.clear();
            safe->settings.hrtf.reset();
            safe->hrtfError.clear();
            safe->publish();
            return;
        }
        if (selected >= 3)
        {
            safe->loadHrtf (ids[selected - 3]);
            return;
        }

        safe->hrtfChooser = std::make_unique<juce::FileChooser> (
            "Import a SimpleFreeFieldHRIR profile", juce::File {}, "*.sofa");
        safe->hrtfChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                        [safe] (const juce::FileChooser& chooser)
        {
            if (safe && chooser.getResult() != juce::File {}) safe->loadHrtf ({}, chooser.getResult());
        });
    });
}

void SpatialControls::loadHrtf (juce::String id, juce::File sourceFile)
{
    hrtfError.clear();
    hrtf.setEnabled (false);
    updateControls();
    if (! hrtfLoader) hrtfLoader = std::make_unique<juce::ThreadPool> (1);
    hrtfLoader->addJob ([safe = juce::Component::SafePointer<SpatialControls> (this), id, sourceFile,
                         root = ProductPaths::applicationDataRoot(), previous = settings.hrtfId]
    {
        Spatial::Settings choice;
        choice.hrtfId = id;
        const auto result = id.isEmpty() ? Spatial::HrtfProfile::install (root, sourceFile, choice)
                                         : Spatial::HrtfProfile::restore (root, choice);
        juce::MessageManager::callAsync ([safe, result, previous, loaded = std::move (choice)] () mutable
        {
            if (! safe) return;
            safe->hrtf.setEnabled (true);
            if (result.failed())
            {
                safe->hrtfError = result.getErrorMessage();
                safe->updateControls();
                if (safe->mixer.onError) safe->mixer.onError (result.getErrorMessage());
                return;
            }
            // Keep newer listener edits while the selected file was loading.
            if (safe->settings.hrtfId != previous) { safe->updateControls(); return; }
            safe->settings.hrtfId = std::move (loaded.hrtfId);
            safe->settings.hrtf = std::move (loaded.hrtf);
            safe->publish();
        });
    });
}

void SpatialControls::sync (const Spatial::Settings& next, bool canPan, bool canUpmix, const Spatial::Monitor& current, const juce::String& actual,
                            const SourceMonitorReadings& levels, MonitorMode mode, bool monitorPage, bool canPlaceSpeakers)
{
    const bool hadInputLevels = showsInputLevels();
    readings = levels;
    const auto mix = mixer.masterMeter().outputLayout();
    const int capacity = mixer.masterMeter().availableOutputChannels();
    if (outputCapacity == capacity && next == settings && mix == mixLayout && monitor == mode && monitoring == monitorPage && speakerPlacement == canPlaceSpeakers
        && canPan == stereoSource && canUpmix == upmixAvailable && current.input == input && current.layout == sourceLayout
        && status == actual && hadInputLevels == showsInputLevels())
    {
        if (showsLevels() && (showsInputLevels() || masterMix.getToggleState())) repaint (guide);
        updateLivePosition();
        return;
    }
    stereoSource = canPan;
    upmixAvailable = canUpmix;
    outputCapacity = capacity;
    if (settings.hrtfId != next.hrtfId) hrtfError.clear();
    settings = next;
    monitor = mode;
    monitoring = monitorPage;
    speakerPlacement = canPlaceSpeakers;
    if (isPostMonitor (mode)) afterEngine = mode;
    else if (mode == MonitorMode::before) afterEngine = mixer.player().afterMixMonitor();
    mixLayout = mix;
    input = current.input;
    sourceLayout = current.layout;
    status = actual;
    updateControls();
}

void SpatialControls::setOutputPorts (juce::StringArray ports)
{
    outputPorts = std::move (ports);
    repaint();
}

void SpatialControls::setTracking (Spatial::HeadPose sample)
{
    if (pose == sample) return;
    const bool changed = pose.state != sample.state;
    pose = sample;
    if (changed) updateControls();
    else if (pose.live())
    {
        yaw.setValue (pose.yawDegrees());
        pitch.setValue (pose.pitchDegrees());
    }
}

void SpatialControls::publish()
{
    if (onChange) onChange (settings);
    updateControls();
}

void SpatialControls::chooseMonitor (MonitorMode mode)
{
    if (mode != monitor && mixer.onChooseMonitor) mixer.onChooseMonitor (mode);
}

bool SpatialControls::virtualPair() const
{
    if (monitor == MonitorMode::before) return stereoSource && input != Input::mono && (settings.bypassed || ! Spatial::movable (settings.mode));
    return monitor == MonitorMode::binaural && (mixLayout == OutputLayout::stereo || mixLayout == OutputLayout::dualMono);
}

void SpatialControls::selectMotion (Motion choice)
{
    drawingPath = false;
    if (trajectory.motion == choice) return updateControls();
    Spatial::changeMotion (trajectory, choice, mixer.playbackSeconds());
    publishTrajectory();
}

void SpatialControls::finishDrawing()
{
    if (! drawing()) return;
    drawingPath = false;
    updateControls();
}

void SpatialControls::publishTrajectory()
{
    motionTarget().write (settings, trajectory);
    publish();
}

void SpatialControls::setSourceCoordinate (float Spatial::Position::* axis, double value)
{
    trajectory.centre.*axis = static_cast<float> (value);
    publishTrajectory();
}

void SpatialControls::selectSource (int channel)
{
    const auto channels = toAudioChannelSet (fieldLayout);
    if (! fieldMode() || input == Input::objects || channel < -1 || channel >= channels.size()
        || (channel >= 0 && channels.getTypeOfChannel (channel) == juce::AudioChannelSet::LFE)) return;
    if (selectedSource == channel) return;
    drawingPath = false;
    pathName.setVisible (false);
    selectedSource = channel;
    updateControls();
    if (onLayoutChange) onLayoutChange();
}

void SpatialControls::showFieldTargets()
{
    const auto channels = toAudioChannelSet (fieldLayout);
    juce::PopupMenu menu;
    const auto description = [] (juce::String name, const Spatial::Trajectory* item)
    {
        if (item && item->motion != Motion::still)
            name += juce::String::fromUTF8 ("   ·   ") + motionSummary (*item);
        return name;
    };
    menu.addItem (1, description ("Entire field", &settings), true, selectedSource < 0);
    menu.addSeparator();
    for (int i = 0; i < channels.size(); ++i)
    {
        const auto type = channels.getTypeOfChannel (i);
        if (type != juce::AudioChannelSet::LFE)
            menu.addItem (i + 2, description (juce::AudioChannelSet::getChannelTypeName (type),
                          settings.field (fieldLayout).find (static_cast<size_t> (i))), true, selectedSource == i);
    }
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&fieldTarget),
                    [safe = juce::Component::SafePointer<SpatialControls> (this), layout = fieldLayout] (int choice)
    {
        if (safe && choice && safe->fieldTarget.isShowing() && safe->fieldLayout == layout)
            safe->selectSource (choice - 2);
    });
}

void SpatialControls::showPaths()
{
    juce::PopupMenu menu, replace, rename, remove;
    const auto selected = motionTarget();
    const auto current = mixer.player().currentSpatialPathPresetId (motionTarget());
    const auto safe = juce::Component::SafePointer<SpatialControls> (this);
    const auto canSave = trajectory.pathSize >= 2;
    for (const auto& item : mixer.player().getSpatialPathPresets())
    {
        const auto id = item.id;
        menu.addItem (item.name, true, trajectory.motion == Motion::custom && id == current, [safe, id, selected]
        {
            if (safe && safe->paths.isShowing() && safe->motionTarget() == selected) safe->pathResult (safe->mixer.player().applySpatialPathPreset (id, selected));
        });
        if (canSave && id != current)
            replace.addItem (item.name, [safe, id, selected, name = item.name]
            {
                if (safe && safe->paths.isShowing() && safe->motionTarget() == selected) safe->pathResult (safe->mixer.player().saveSpatialPathPreset (name, id, selected));
            });
        rename.addItem (item.name, [safe, id, selected, name = item.name]
        {
            if (safe && safe->paths.isShowing() && safe->motionTarget() == selected) safe->editPathName (id, name);
        });
        remove.addItem (item.name, [safe, id, selected]
        {
            if (safe && safe->paths.isShowing() && safe->motionTarget() == selected) safe->pathResult (safe->mixer.player().deleteSpatialPathPreset (id));
        });
    }
    menu.addSeparator();
    if (canSave)
        SkinMenu::add (menu, "save", juce::String::fromUTF8 ("Save path as…"), [safe, selected]
        {
            if (safe && safe->paths.isShowing() && safe->motionTarget() == selected) safe->editPathName ({}, {});
        });
    if (replace.getNumItems() > 0) SkinMenu::subMenu (menu, "replace", "Replace saved path", std::move (replace));
    SkinMenu::subMenu (menu, "edit", "Rename path", std::move (rename));
    SkinMenu::subMenu (menu, "remove", "Delete saved path", std::move (remove));
    SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&paths));
}

void SpatialControls::editPathName (juce::String id, const juce::String& name)
{
    renameId = std::move (id);
    pathName.setText (name, false);
    pathName.setVisible (true);
    updateControls();
    SkinScrollViewport::revealInViewports (pathName);
    if (pathName.getPeer()) pathName.grabKeyboardFocus();
    pathName.selectAll();
}

void SpatialControls::finishPathName (bool save)
{
    if (! save)
    {
        pathName.setVisible (false);
        updateControls();
        return;
    }
    pathResult (renameId.isEmpty() ? mixer.player().saveSpatialPathPreset (pathName.getText(), {}, motionTarget())
                                   : mixer.player().renameSpatialPathPreset (renameId, pathName.getText()));
}

void SpatialControls::pathResult (const juce::Result& result)
{
    if (result.failed())
    {
        if (mixer.onError) mixer.onError (result.getErrorMessage());
        return;
    }
    pathName.setVisible (false);
    settings = mixer.player().getSpatialSettings();
    updateControls();
    if (onLayoutChange) onLayoutChange();
}

void SpatialControls::updateLivePosition()
{
    if (! panning() || (! fieldChannel() && trajectory.motion == Motion::still)) return;
    const auto seconds = mixer.playbackSeconds();
    auto position = Spatial::at (trajectory, seconds);
    if (fieldChannel()) position = Spatial::FieldTransform (settings, seconds).project (position);
    const auto next = (settings.bypassed ? "Preview  " : "Now  ") + formatAzimuth (position.azimuth) + " / " + formatAzimuth (position.elevation);
    if (next == livePosition) return;
    livePosition = next;
    repaint (positionHeader);
}

juce::String SpatialControls::upmixGuidance() const
{
    if (input == Input::none)
        return mixer.isLiveInputSelected() ? "Upmix needs a supported live source" : "Play a track to detect the Upmix source";
    if (input != Input::stereo && input != Input::surround)
        return "Upmix needs stereo, 5.1 or 7.1 audio";
    bool supported = false;
    for (const auto& layout : outputLayouts())
        if (Spatial::canUpmix (sourceLayout, layout.layout))
        {
            supported = true;
            if (layout.channels.size() <= outputCapacity && monitor == MonitorMode::speakers)
                return "Choose a larger Layout for Upmix";
        }
    if (! supported) return "Upmix needs stereo, 5.1 or 7.1 audio";
    if (outputCapacity < 2) return "Upmix needs at least two output channels";
    if (isPostMonitor (monitor)) return "Choose a larger Layout for Upmix";
    return juce::String::fromUTF8 ("Upmix · Choose Mix → HRTF, then a larger Layout");
}

void SpatialControls::updateControls()
{
    const bool sourceMonitor = monitoring && monitor == MonitorMode::before;
    const bool objects = sourceMonitor && input == Input::objects;
    const bool layout = sourceMonitor && (input == Input::surround || (objects && settings.renderer == Renderer::speakers));
    if (input != Input::mono && Spatial::movable (settings.mode)) lastMovable = settings.mode;
    const auto select = [] (juce::TextButton& key, bool visible, bool selected)
    {
        key.setVisible (visible);
        key.setToggleState (selected, juce::dontSendNotification);
    };
    const bool expanded = upmixAvailable && settings.upmix && ! Spatial::canPanSource (input, settings.mode);
    const auto target = expanded && settings.upmixAmount > 0 ? mixLayout : sourceLayout;
    if (fieldLayout != target || input == Input::objects || settings.mode != Mode::soundfield)
        selectedSource = -1;
    if (! panning() || fieldLayout != target)
    {
        drawingPath = false;
        pathName.setVisible (false);
    }
    fieldLayout = target;
    trajectory = motionTarget().read (settings);
    const bool path = trajectory.motion == Motion::custom;
    const bool saved = trajectory.pathSize > 0;
    const bool upmixing = expanded && ! fieldMode() && ! monitoring;
    if (! monitoring && expanded != upmix.getToggleState())
        masterMix.setToggleState (! expanded, juce::dontSendNotification);
    select (direct, ! monitoring, ! expanded);
    select (upmix, ! monitoring, expanded);
    select (fixed, ! monitoring, ! panning());
    select (spatial, ! monitoring && stereoSource, panning() && ! fieldMode());
    select (fieldButton, ! monitoring && input != Input::mono, fieldMode());
    fieldButton.setButtonText (stereoSource ? "Field" : "Soundfield");
    fieldButton.setEnabled (canField());
    fieldTarget.setVisible (fieldMode() && input != Input::objects);
    reset.setTooltip (fieldChannel() ? "Reset this channel's position and motion"
                      : fieldMode() && input != Input::objects ? "Reset the field and all channel positions and motion in this layout"
                      : fieldMode() ? "Reset field motion and transform"
                                    : "Reset source placement and stop motion");
    reset.setTitle (reset.getTooltip());
    if (fieldTarget.isVisible())
    {
        auto name = juce::String ("Entire field");
        if (fieldChannel())
        {
            const auto role = toAudioChannelSet (fieldLayout).getTypeOfChannel (selectedSource);
            name = juce::AudioChannelSet::getChannelTypeName (role);
        }
        fieldTarget.setButtonText (name);
        fieldTarget.setTitle ("Motion and position for " + name);
    }
    upmix.setEnabled (upmixAvailable);
    upmix.setTooltip (upmixAvailable ? juce::String ("Derive additional speaker channels from the source")
                                     : upmixGuidance());
    upmix.setDescription (upmix.getTooltip());
    spatial.setButtonText (input == Input::mono ? "Point" : "Panner");
    spatial.setTitle (spatial.getButtonText());
    spatial.setTooltip (input == Input::mono ? "Move a mono source" : lastMovable == Mode::pair
                        ? "Move left and right together as a stereo pair" : "Sum left and right to a single mono point");
    select (directOut, monitoring, monitor == MonitorMode::speakers);
    select (before, monitoring, monitor == MonitorMode::before);
    const auto hardware = mixer.isLiveInputSelected() && input == Input::none;
    before.setEnabled (! hardware);
    before.setTooltip (hardware ? "Hardware inputs must be mixed first." : monitoringDescription (MonitorMode::before));
    select (after, monitoring, isPostMonitor (monitor));
    after.setButtonText (monitoringChoiceName (afterEngine));
    after.setTitle ("Headphones: mix first, then render with " + monitorModeDisplayName (afterEngine));
    after.setTooltip (monitoringDescription (afterEngine));
    select (moonwake, monitoring && isPostMonitor (monitor), monitor == MonitorMode::binaural);
    select (apple, monitoring && isPostMonitor (monitor), monitor == MonitorMode::apple);
    const bool listening = monitoring && monitor != MonitorMode::speakers;
    monitorBypass.setVisible (listening);
    EqControls::setPower (monitorBypass, ! settings.monitorBypassed);
    monitorBypass.setTitle (settings.monitorBypassed ? "Resume monitor" : "Bypass monitor");
    monitorBypass.setTooltip (monitorBypass.getTitle() + ". This switches headphone rendering only. Scene settings stay in place.");
    calibration.setVisible (monitoring);
    calibration.setButtonText (listening ? "Headphone EQ" : "Speaker calibration");
    calibration.setTitle (calibration.getButtonText());
    const bool shape = panning() && ! fieldMode() && input != Input::mono;
    select (point, shape, settings.mode == Mode::point);
    select (pair, shape, settings.mode == Mode::pair);
    reset.setVisible (panning());
    select (automatic, objects, settings.renderer == Renderer::automatic);
    select (speakers, objects, settings.renderer == Renderer::speakers);
    select (native, objects, settings.renderer == Renderer::native);
    select (source, layout, settings.layout == Layout::source);
    select (fiveOne, layout, settings.layout == Layout::fiveOne);
    select (sevenOneFour, layout, settings.layout == Layout::sevenOneFour);
    select (nineOneSix, layout, settings.layout == Layout::nineOneSix);
    const bool other = settings.layout > Layout::nineOneSix;
    select (moreLayouts, layout, other);
    moreLayouts.setButtonText (other ? outputLayoutDisplayName (Spatial::virtualLayout (OutputLayout::stereo, settings.layout))
                                    : juce::String::fromUTF8 ("More…"));

    const auto show = [] (ConsoleKnob& knob, float value, bool visible)
    {
        knob.setVisible (visible);
        if (visible) knob.setValue (value);
    };
    const auto targets = upmixing ? Spatial::upmixTargets (sourceLayout, mixer.masterMeter().outputLayout()) : Spatial::UpmixTargets {};
    show (upmixAmount, settings.upmixAmount * 100.f, upmixing);
    show (upmixAmbience, settings.upmixAmbience * 100.f, targets.surround || targets.height);
    show (upmixCenter, settings.upmixCenter * 100.f, targets.center);
    show (upmixSurround, settings.upmixSurround * 100.f, targets.surround);
    show (upmixHeight, settings.upmixHeight * 100.f, targets.height);
    masterMix.setVisible (showsLevels());
    JuceSkinAdapter::setButtonMark (masterMix, masterMix.getToggleState() ? JuceSkinAdapter::ButtonMark::hideSection
                                                                        : JuceSkinAdapter::ButtonMark::showSection);
    masterMix.setDescription (masterMix.getToggleState() ? "Hide Master sample peaks in dBFS" : "Show Master sample peaks in dBFS");
    editPorts.setVisible (showingPorts() && ! panning() && ! upmixing);
    show (angle, settings.speakerAngle, monitoring && virtualPair());
    editPositions.setVisible (listening && speakerPlacement && ! angle.isVisible());
    for (size_t i = 0; i < pairPositions.size(); ++i)
    {
        auto& side = pairPositions[i];
        side.setVisible (angle.isVisible());
        if (! side.isVisible()) continue;
        const auto& slot = settings.map (OutputLayout::stereo, true).slots[i];
        const auto position = slot.position ({ i == 0 ? -settings.speakerAngle : settings.speakerAngle, 0 });
        const auto az = formatAzimuth (position.azimuth);
        side.setButtonText (juce::String (i == 0 ? "L   " : "R   ") + az);
        side.setTitle (side.getTooltip() + ", azimuth " + az + ", elevation " + formatAzimuth (position.elevation));
    }
    const bool centre = panning() && ! (path && saved);
    const bool paired = panning() && settings.mode == Mode::pair;
    const bool whole = fieldMode() && ! fieldChannel();
    const auto pos = trajectory.centre;
    show (azimuth, pos.azimuth, centre);
    show (elevation, pos.elevation, centre);
    show (distance, pos.distance, centre && ! whole);
    show (width, settings.width, paired);
    show (rotation, settings.rotation, paired || whole);
    show (offsetX, settings.offsetX, whole);
    show (offsetY, settings.offsetY, whole);
    show (offsetZ, settings.offsetZ, whole);
    show (room, settings.room * 100.0f, (panning() && ! fieldMode() && monitor == MonitorMode::speakers)
                                      || (listening && monitor != MonitorMode::apple));
    room.setExplicitFocusOrder ((panning() ? rotation : pitch).getExplicitFocusOrder() + 1);
    show (period, trajectory.period, panning() && trajectory.motion != Motion::still && (! path || trajectory.pathSize > 1));
    motion.setVisible (panning());
    still.setToggleState (trajectory.motion == Motion::still || (path && ! saved && ! drawing()), juce::dontSendNotification);
    orbit.setToggleState (trajectory.motion == Motion::orbit, juce::dontSendNotification);
    flyBy.setToggleState (trajectory.motion == Motion::flyBy, juce::dontSendNotification);
    pendulum.setToggleState (trajectory.motion == Motion::pendulum, juce::dontSendNotification);
    select (custom, panning(), path && saved);
    custom.setEnabled (saved && ! drawing());
    custom.setTooltip (saved ? "Loop the saved path" : "Draw a path to enable custom motion");
    const bool naming = pathName.isVisible();
    const bool editing = panning() && ! naming && ! drawing();
    select (draw, panning() && ! naming, drawing());
    clear.setVisible (editing && saved);
    const auto presetId = editing && saved ? mixer.player().currentSpatialPathPresetId (motionTarget()) : juce::String();
    paths.setVisible (editing && ! mixer.player().getSpatialPathPresets().empty());
    if (paths.isVisible())
    {
        juce::String name;
        if (presetId.isNotEmpty())
            for (const auto& entry : mixer.player().getSpatialPathPresets())
                if (entry.id == presetId) { name = entry.name; break; }
        if (name.isEmpty() && saved) name = "Paths";
        paths.setButtonText (name.isEmpty() ? "Saved paths" : name);
        paths.setTooltip (name.isNotEmpty() ? name : "Load and manage saved paths");
    }
    savePath.setVisible (naming || (editing && trajectory.pathSize >= 2 && presetId.isEmpty()));
    savePath.setButtonText (naming && renameId.isNotEmpty() ? "Rename" : "Save");
    savePath.setTitle (savePath.getButtonText() + " path");
    savePath.setTooltip (savePath.getTitle());
    setActionGlyph (savePath, naming && renameId.isNotEmpty() ? "edit" : "save");
    cancelName.setVisible (naming);
    draw.setButtonText (drawing() ? "Cancel drawing" : saved ? "Redraw" : "Draw path");
    draw.setTitle (drawing() ? "Cancel path drawing" : saved ? "Redraw custom path" : "Draw custom path");
    draw.setTooltip (drawing() ? "Cancel drawing" : "Drag in the room to draw a new path");
    setActionGlyph (draw, drawing() ? "close" : "drawPath");
    hrtf.setVisible (listening && monitor != MonitorMode::apple);
    const auto profile = Spatial::HrtfProfile::name (settings.hrtfId);
    hrtf.setButtonText (! hrtf.isEnabled() ? juce::String::fromUTF8 ("Loading…") : profile);
    JuceSkinAdapter::setButtonMark (hrtf, hrtf.isEnabled() ? JuceSkinAdapter::ButtonMark::menu
                                                          : JuceSkinAdapter::ButtonMark::none);
    const auto response = "HRTF " + profile;
    hrtf.setTitle (response);
    hrtf.setTooltip (response + ". Choose a profile or import a SOFA file.");
    recenter.setVisible (listening);
   #if JUCE_MAC
    track.setVisible (listening);
    track.setToggleState (pose.state != TrackingState::off, juce::dontSendNotification);
    track.setButtonText (pose.state == TrackingState::off ? "Track head" : "Stop tracking");
    const auto trackingTip = trackingHint();
    track.setTitle (pose.state == TrackingState::off ? "Start head tracking" : "Stop head tracking");
    track.setDescription (trackingTip);
    track.setTooltip (track.getTitle() + ". " + trackingTip);
   #endif
    recenter.setTooltip (pose.live() ? "Set the current head pose as forward" : "Face forward and level the listener's head");
    yaw.setEnabled (! pose.live());
    pitch.setEnabled (! pose.live());
    show (yaw, pose.live() ? pose.yawDegrees() : settings.yaw, listening);
    show (pitch, pose.live() ? pose.pitchDegrees() : settings.pitch, listening);
    updateLivePosition();
    setDescription (hint());
    setTooltip (getDescription());
    resized();
    repaint();
}

juce::String SpatialControls::trackingHint() const
{
    switch (pose.state)
    {
        case TrackingState::noSensor: return "No motion sensor. Reconnect the headphones.";
        case TrackingState::permission: return "Allow Motion & Fitness access for Moonwake.";
        case TrackingState::denied: return "Motion access denied. Check Privacy & Security.";
        case TrackingState::hidDenied: return "Check Input Monitoring in Privacy & Security.";
        case TrackingState::waiting: return "Waiting for headphone motion data.";
        case TrackingState::unavailable: return "Head tracking requires macOS 14 or later.";
        case TrackingState::failed: return "Motion stopped. Check headphones and retry.";
        case TrackingState::tracking: return "Tracking";
        case TrackingState::off: return "Select headphones with motion tracking as your output, then face forward.";
    }
    return {};
}

juce::String SpatialControls::hint() const
{
    if (drawing()) return "Drag in the room to draw a loop.";
    if (monitoring)
    {
        if (hrtf.isVisible() && hrtfError.isNotEmpty()) return hrtfError;
        if (monitor == MonitorMode::speakers) return "Use Placement to edit speaker angles or output ports.";
        if (settings.monitorBypassed) return "Resume monitoring to hear the headphone render.";
        if (pose.live()) return "Face forward and use Recenter to calibrate.";
        if (pose.state != TrackingState::off) return trackingHint();
        if (monitor == MonitorMode::apple) return "Choose Moonwake for adjustable virtual speakers.";
        if (virtualPair())
        {
            const auto& edits = settings.map (OutputLayout::stereo, true).slots;
            return edits[0].moved || edits[1].moved ? "Turn the dial to restore symmetry."
                                                   : "Select L or R to edit one speaker.";
        }
        if (source.isVisible() || isPostMonitor (monitor)) return "Select Placement to position virtual speakers.";
        return "Drag the listener to turn. Shift-drag to tilt.";
    }
    if (settings.bypassed) return "Edit the preview. Resume the scene to hear the changes.";
    if (fieldMode())
    {
        if (input == Input::objects) return "Objects move with the field. Select an object to edit its position.";
        if (fieldChannel()) return "This source moves within the field. Shift-drag for height.";
        return "Drag a source to move it. Shift-drag for height. LFE stays fixed.";
    }
    if (upmix.getToggleState())
        return settings.upmixAmount > 0 ? "Double-click a dial to reset it." : "At 0% the original channels pass through.";
    if (showingPorts() && ! panning()) return "Use Placement to edit speaker angles or output ports.";
    if (panning())
    {
        if (trajectory.motion == Motion::custom && trajectory.pathSize > 0)
            return juce::String::fromUTF8 ("Drag path points  ·  Shift-drag for height");
        if (trajectory.motion != Motion::still) return "Drag the source to stop motion and move it.";
        if (settings.mode == Mode::pair) return juce::String::fromUTF8 ("Drag L/R for width  ·  Shift-drag for height");
        return juce::String::fromUTF8 ("Drag to move  ·  Shift-drag for height");
    }
    if (input == Input::none)
    {
        if (mixer.isLiveInputSelected()) return "Levels follow the Master mix.";
        if (! readings.available) return "Play a track to hear your settings.";
        return {};
    }
    if (monitor == MonitorMode::before) return "Headphones render the source before the mix.";
    if (input == Input::mono) return "Choose Point to position the mono source.";
    if (stereoSource) return "Original stereo feeds the front L/R channels.";
    if (upmixAvailable) return "Original channels feed matching speakers.";
    return {};
}

void SpatialControls::applySkin (JuceSkinAdapter& skin)
{
    constexpr auto target = SkinRenderTarget::channelMixer;
    for (auto* button : { &directOut, &before, &after })
        skin.applySlotStyle (*button, mixer, target, "strip.action");
    for (auto* button : { &direct, &upmix, &fixed, &spatial, &fieldButton, &point, &pair,
                          &moonwake, &apple, &automatic, &speakers, &native,
                          &source, &fiveOne, &sevenOneFour, &nineOneSix, &still, &orbit, &flyBy, &pendulum, &custom })
        skin.applySlotStyle (*button, mixer, target, "master.speakers", "strip.action");
    for (auto* button : { &moreLayouts, &hrtf, &masterMix, &calibration, &paths,
                          &fieldTarget, &editPorts, &editPositions, &pairPositions[0], &pairPositions[1] })
        skin.applySlotStyle (*button, mixer, target, "strip.action");
    skin.applySlotStyle (monitorBypass, mixer, target, "strip.route", "strip.action");
    const ConsoleActions::Toolbar actions (skin, mixer, style.ink.getPerceivedBrightness() < .5f);
    actions.apply (reset, "reload", "strip.action", "reset");
    actions.apply (track, "preview", "strip.action", "headTracking");
    actions.apply (recenter, "settings", "strip.action", "recenter");
    actions.apply (draw, "edit");
    actions.apply (clear, "remove");
    actions.apply (savePath, "import");
    actions.apply (cancelName, "close");

    constexpr auto surface = SkinRenderTarget::surface;
    pathName.setTextToShowWhenEmpty ("Path name", style.muted);
    skin.applySlotStyle (pathName, *this, surface, "inspector.field");
    skin.configureTextEditor (pathName);
    for (auto* knob : { &angle, &azimuth, &elevation, &distance, &offsetX, &offsetY, &offsetZ, &width, &rotation, &room, &period, &yaw, &pitch,
                        &upmixAmount, &upmixAmbience, &upmixCenter, &upmixSurround, &upmixHeight })
    {
        knob->applySkin (*this, surface, "inspector.knob", "inspector.field", "inspector.label");
        knob->setAccent (knob == &yaw || knob == &pitch || knob == &upmixHeight ? style.height : knob == &period ? style.bass : style.bed);
    }
}

int SpatialControls::masterExpansionHeight() const
{
    if (! upmix.getToggleState()) return 0;
    const int channels = getChannelCount (mixer.masterMeter().outputLayout());
    return 18 * ((channels + 1) / 2);
}

int SpatialControls::minimumHeight() const
{
    const auto& panel = style.panel;
    const int row = panel.pitch();
    if (monitoring)
    {
        const int headerAndFooter = 2 * panel.vertical + 18 + 2 * row + 32 + panel.gap;
        if (showingPorts()) return headerAndFooter + row + 56 + getChannelCount (mixLayout) * 24;
        const int listener = 2 * row + 72;
        const int renderer = (automatic.isVisible() ? 1 : 0) + (source.isVisible() ? 1 : 0);
        const int placement = angle.isVisible() ? 20 + 80 + 2 * panel.gap : row;
        return headerAndFooter + listener + placement + renderer * (22 + panel.gap + row)
            + (isPostMonitor (monitor) ? 26 + panel.gap : 0);
    }
    if (panning())
    {
        const int action = pannerKey + panel.gap, dial = compactKnob + panel.gap;
        const int scene = 2 * panel.vertical + 3 * row;
        const int movement = 2 * panel.gap + 34 + 2 * action + panel.gap;
        return scene + movement + 3 * dial + 22 + 18 + panel.gap;
    }
    if (upmix.getToggleState()) return 2 * row + 212 + masterExpansionHeight();
    return 2 * row + (showsInputLevels() ? 350 : 236);
}

void SpatialControls::layoutMonitor()
{
    const auto& panel = style.panel;
    auto area = panel.content (getLocalBounds());
    const auto row = [&] (int height = 0) { return panel.row (area, height); };
    const int third = area.getWidth() / 3;
    speakerGroup = row();
    headphoneGroup = row();
    directOut.setBounds (speakerGroup.withTrimmedLeft (third));
    splitRow (headphoneGroup.withTrimmedLeft (third), { &before, &after });
    auto actions = row (32);
    if (monitorBypass.isVisible())
    {
        monitorBypass.setBounds (actions.removeFromLeft (32));
        actions.removeFromLeft (4);
    }
    calibration.setBounds (actions.removeFromRight (monitorBypass.isVisible() ? 108 : 138));
    header = actions.withTrimmedRight (6);
    footer = area.removeFromBottom (18);
    if (isPostMonitor (monitor))
    {
        engineHeader = row (26);
        splitRow (engineHeader.withTrimmedLeft (third), { &moonwake, &apple });
    }
    if (showingPorts())
    {
        sourceHeader = row();
        editPorts.setBounds (sourceHeader.removeFromRight (third));
        guide = area;
        return;
    }
    if (automatic.isVisible())
    {
        sourceHeader = row (22);
        auto options = row();
        automatic.setBounds (options.removeFromLeft (options.getWidth() / 5));
        speakers.setBounds (options.removeFromLeft (options.getWidth() * 44 / 100));
        native.setBounds (options);
    }
    if (source.isVisible())
    {
        layoutHeader = row (22);
        moreLayouts.setBounds (layoutHeader.withWidth (84).withRightX (area.getRight()));
        splitRow (row(), { &source, &fiveOne, &sevenOneFour, &nineOneSix });
    }
    // The listener stays at the foot of the panel across engines and input layouts.
    const int dialHeight = juce::jlimit (72, 106, 72 + (getHeight() - 420) / 3);
    const int listenerHeight = dialHeight + 2 * panel.pitch();
    if (angle.isVisible())
    {
        sourceHeader = row (20);
        guide = row (juce::jlimit (80, 100, area.getHeight() - listenerHeight - panel.gap));
        angle.setBounds (guide.removeFromLeft (third));
        auto sides = guide.withTrimmedLeft (10);
        placementRow = sides.removeFromTop (20);
        const int key = juce::jmin (28, (sides.getHeight() - 4) / 2);
        for (auto& side : pairPositions)
        {
            sides.removeFromTop (2);
            side.setBounds (sides.removeFromTop (key).withWidth (third + 8));
        }
    }
    else
    {
        placementRow = row();
        if (editPositions.isVisible())
            editPositions.setBounds (placementRow.removeFromRight (108));
    }
    area.removeFromTop (std::max (0, area.getHeight() - listenerHeight));
    listenerHeader = row();
    auto listener = listenerHeader.withTrimmedLeft (third);
    recenter.setBounds (listener.removeFromRight (ConsoleActions::width (recenter, third)));
    listener.removeFromRight (4);
    if (track.isVisible()) track.setBounds (listener.removeFromRight (ConsoleActions::width (track, third - 4)));
    profileRow = row();
    if (hrtf.isVisible()) hrtf.setBounds (profileRow.withTrimmedLeft (third));
    splitRow (area.removeFromTop (dialHeight), { &yaw, &pitch, &room });
}

void SpatialControls::resized()
{
    if (getLocalBounds().isEmpty()) return;
    if (monitoring) return layoutMonitor();
    const auto& panel = style.panel;
    const int gap = sectionGap (getHeight(), panel.gap);
    const int key = juce::jlimit (pannerKey, 28, getHeight() / 18);
    auto area = panel.content (getLocalBounds());
    const int third = area.getWidth() / 3;
    header = panel.row (area);
    footer = area.removeFromBottom (18);
    area.removeFromBottom (gap);

    const auto knobs = [&] (juce::Rectangle<int> row, std::initializer_list<ConsoleKnob*> controls)
    {
        int remaining = static_cast<int> (std::ranges::count_if (controls, &juce::Component::isVisible));
        for (auto* knob : controls)
        {
            if (! knob->isVisible()) continue;
            const int columnWidth = row.getWidth() / remaining--;
            const auto cell = row.removeFromLeft (columnWidth);
            // In short panels, use the knob's horizontal layout so the readout does not crowd the dial.
            if (cell.getHeight() < 72)
                knob->setBounds (cell.withSizeKeepingCentre (columnWidth, juce::jmin (compactKnob, cell.getHeight())));
            else
                knob->setBounds (cell.withSizeKeepingCentre (upmix.getToggleState() ? third : std::min (columnWidth, cell.getHeight()),
                                                             cell.getHeight()));
        }
    };
    splitRow (header.withTrimmedLeft (third), { &direct, &upmix });
    positionMode = panel.row (area);
    auto modes = positionMode.withTrimmedLeft (third);
    if (spatial.isVisible() && fieldButton.isVisible())
        splitRow (modes, { &fixed, &spatial, &fieldButton });
    else
        splitRow (modes, { &fixed, spatial.isVisible() ? &spatial : &fieldButton });

    if (upmix.getToggleState() && ! fieldMode())
    {
        area.removeFromTop (2 * gap);
        const auto targets = { &upmixCenter, &upmixSurround, &upmixHeight };
        const int rows = std::ranges::count_if (targets, &juce::Component::isVisible) > 1 ? 2 : 1;
        const int meter = levelHeaderHeight + masterExpansionHeight();
        const int height = std::min (120, (area.getHeight() - meter - (rows + 1) * gap) / rows);
        guide = area.removeFromBottom (meter);
        masterMix.setBounds (guide.withSize (levelButtonWidth, levelHeaderHeight));
        area.removeFromBottom (2 * gap);
        sourceHeader = area;
        area = area.withSizeKeepingCentre (area.getWidth(), rows * height + (rows - 1) * gap);
        if (rows == 1)
            knobs (area, { &upmixAmount, &upmixAmbience, &upmixCenter, &upmixSurround, &upmixHeight });
        else
        {
            knobs (area.removeFromTop (height), { &upmixAmount, &upmixAmbience });
            area.removeFromTop (gap);
            knobs (area, targets);
        }
        return;
    }

    if (! panning())
    {
        area.removeFromTop (2 * gap);
        if (showsLevels())
        {
            guide = area;
            const auto levels = showsInputLevels() ? area.removeFromBottom (100) : guide;
            masterMix.setBounds (levels.withSize (levelButtonWidth, levelHeaderHeight));
        }
        else
        {
            sourceHeader = area.removeFromTop (28);
            editPorts.setBounds (sourceHeader.removeFromRight (third));
            area.removeFromTop (gap);
            guide = area;
        }
        return;
    }

    shapeRow = panel.row (area);
    reset.setBounds (shapeRow.removeFromRight (ConsoleActions::width (reset, 72)));
    shapeRow.removeFromRight (gap);
    auto shape = shapeRow.withTrimmedLeft (third);
    if (fieldTarget.isVisible()) fieldTarget.setBounds (shape);
    else if (point.isVisible()) splitRow (shape, { &point, &pair });
    area.removeFromTop (2 * gap - panel.gap);
    motionHeader = area.removeFromTop (34);
    period.setBounds (motionHeader.withWidth (motionHeader.getWidth() / 2).withRightX (area.getRight()));
    area.removeFromTop (gap);

    auto presets = area.removeFromTop (key);
    custom.setBounds (presets.removeFromRight (presets.getWidth() / 5));
    motion.setBounds (presets);
    presets = motion.getLocalBounds();
    const int column = presets.getWidth() / 5;
    still.setBounds (presets.removeFromLeft (column));
    orbit.setBounds (presets.removeFromLeft (column));
    flyBy.setBounds (presets.removeFromLeft (column * 5 / 4));
    pendulum.setBounds (presets);
    area.removeFromTop (gap);

    auto tools = area.removeFromTop (key);
    if (pathName.isVisible())
    {
        cancelName.setBounds (tools.removeFromRight (ConsoleActions::width (cancelName, 64)));
        tools.removeFromRight (gap);
        savePath.setBounds (tools.removeFromRight (ConsoleActions::width (savePath, 70)));
        tools.removeFromRight (gap);
        pathName.setBounds (tools);
    }
    else
    {
        const auto action = [&] (juce::TextButton& button, int size)
        {
            if (! button.isVisible()) return;
            button.setBounds (tools.removeFromRight (ConsoleActions::width (button, size)));
            tools.removeFromRight (gap);
        };
        action (draw, paths.isVisible() ? 72 : 106);
        action (clear, 54);
        action (savePath, 52);
        if (paths.isVisible()) paths.setBounds (tools);
    }
    area.removeFromTop (2 * gap);

    positionHeader = area.removeFromTop (22);
    area.removeFromTop (gap);

    // Fixed cells keep shared dials under the pointer when a voice or path changes.
    const bool compact = area.getHeight() < 2 * 72 + gap;
    const int rows = compact ? 3 : 2;
    const int height = std::min (112, (area.getHeight() - (rows - 1) * gap) / rows);
    area = area.withSizeKeepingCentre (area.getWidth(), rows * height + (rows - 1) * gap);
    const auto controlsRow = [&] (std::initializer_list<ConsoleKnob*> controls)
    {
        auto row = area.removeFromTop (height);
        area.removeFromTop (gap);
        int remaining = static_cast<int> (controls.size());
        for (auto* knob : controls)
        {
            auto cell = row.removeFromLeft (row.getWidth() / remaining--);
            const int w = compact ? cell.getWidth() : std::min (cell.getWidth(), height);
            knob->setBounds (cell.withSizeKeepingCentre (w, compact ? std::min (compactKnob, height) : height));
        }
    };
    if (fieldChannel()) fieldContext = area.withTop (area.getBottom() - 27);
    if (fieldMode() && ! fieldChannel())
    {
        if (compact)
        {
            controlsRow ({ &azimuth, &elevation });
            controlsRow ({ &rotation, &offsetX });
            controlsRow ({ &offsetY, &offsetZ });
        }
        else
        {
            controlsRow ({ &azimuth, &elevation, &rotation });
            controlsRow ({ &offsetX, &offsetY, &offsetZ });
        }
    }
    else if (compact)
    {
        controlsRow ({ &azimuth, &elevation });
        controlsRow ({ &distance, &room });
        controlsRow ({ &width, &rotation });
    }
    else
    {
        controlsRow ({ &azimuth, &elevation, &distance });
        controlsRow ({ &width, &rotation, &room });
    }
}

void SpatialControls::drawSpeakerLevels (juce::Graphics& g, juce::Rectangle<int> rows, bool fromSource) const
{
    const auto& meter = mixer.masterMeter();
    const auto layout = fromSource ? readings.layout : meter.outputLayout();
    auto title = rows.removeFromTop (levelHeaderHeight);
    if (fromSource)
    {
        g.setFont (style.heading);
        g.setColour (style.ink);
        g.drawText (outputLayoutDisplayName (layout) + (input == Input::objects ? " base" : " input"),
                    title, juce::Justification::centredLeft);
    }
    g.setFont (style.font);
    g.setColour (style.muted);
    g.drawText ("Sample peak  /  dBFS", title, juce::Justification::centredRight);
    if (! fromSource && ! masterMix.getToggleState()) return;

    g.setFont (style.peak);
    const auto channels = toAudioChannelSet (layout).getChannelTypes();
    const auto plan = fromSource ? SpeakerMeterLayout (channels) : meter.speakerLayout();
    const bool split = rows.getHeight() < channels.size() * 19;
    const int rowsPerColumn = split ? (channels.size() + 1) / 2 : channels.size();
    const int gap = ! split && plan.bankRows == 2 ? 8 : 0;
    const int height = std::min (36, (rows.getHeight() - gap) / rowsPerColumn);
    const int columnWidth = split ? (rows.getWidth() - 16) / 2 : rows.getWidth();
    for (int i = 0; i < channels.size(); ++i)
    {
        const auto index = static_cast<size_t> (i);
        const auto peak = fromSource ? readings.peaks[index] : meter.samplePeak (index);
        const auto db = juce::Decibels::gainToDecibels (peak, -60.f);
        const auto& speaker = plan.speakers[index];
        const auto colour = channels[i] == juce::AudioChannelSet::LFE ? style.bass
                          : speaker.bankRow == 1 ? style.height : style.bed;
        const int order = speaker.bankIndex + (speaker.bankRow == 1 ? channels.size() - speaker.bankCount : 0);
        auto row = rows.withSize (columnWidth, height).translated ((order / rowsPerColumn) * (columnWidth + 16),
                       (order % rowsPerColumn) * height + speaker.bankRow * gap);
        g.setColour (colour);
        const auto name = channels[i] == juce::AudioChannelSet::LFE ? "LFE"
            : juce::AudioChannelSet::getAbbreviatedChannelTypeName (channels[i]);
        g.drawText (name, row.removeFromLeft (split ? 29 : 42), juce::Justification::centredLeft);
        g.setColour (db > 0 ? style.clip : style.ink);
        g.drawText (db <= -60 ? juce::String::fromUTF8 ("−∞") : juce::String (db, 1),
                    row.removeFromRight (split ? 38 : 46), juce::Justification::centredRight);
        const auto bar = row.toFloat().withSizeKeepingCentre (static_cast<float> (row.getWidth()), style.frame.meterThickness);
        g.setColour (style.frame.meterTrack.value_or (style.ink.withAlpha (.12f)));
        g.fillRoundedRectangle (bar, 2);
        g.setColour (db > 0 ? style.clip : colour);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * std::clamp ((db + 60) / 60, 0.f, 1.f)), 2);
    }
}

void SpatialControls::paint (juce::Graphics& g)
{
    SpatialRoom::drawRegion (g, mixer, "spatial.controls", getLocalBounds(), monitoring, isEnabled());
    const auto line = style.frame.divider.value_or (style.ink.withMultipliedAlpha (.10f));
    const auto label = [&] (const juce::String& text, juce::Rectangle<int> bounds, const juce::Font& face,
                            juce::Colour colour, juce::Justification align = juce::Justification::centredLeft)
    {
        g.setFont (face);
        g.setColour (colour);
        g.drawText (text, bounds, align);
    };
    const auto rule = [&] (juce::Rectangle<int> above)
    {
        g.setColour (line);
        const int gap = monitoring ? style.panel.gap : sectionGap (getHeight(), style.panel.gap);
        const auto& span = monitoring ? speakerGroup : header;
        g.fillRect (span.getX(), above.getY() - gap, span.getWidth(), 1);
    };
    if (monitoring)
    {
        const bool directMode = monitor == MonitorMode::speakers;
        label ("Speakers", speakerGroup, style.heading, directMode ? style.bed : style.muted);
        label ("Headphones", headphoneGroup, style.heading, directMode ? style.muted : style.bed);
        if (isPostMonitor (monitor))
            label ("Engine", engineHeader, style.heading, style.ink);
        g.setColour (monitorBypass.getToggleState() && monitorBypass.isVisible() ? style.hold : style.bed);
        g.setFont (style.font);
        g.drawFittedText (status, header, juce::Justification::centredLeft, 2, .95f);
        if (angle.isVisible()) label ("Virtual speakers", sourceHeader, style.heading, style.ink);
        else if (editPositions.isVisible())
            label ("Virtual speakers", placementRow, style.heading, style.ink);
        else if (! directMode)
        {
            label ("Positions", placementRow, style.heading, style.ink);
            const auto placement = monitor == MonitorMode::apple ? juce::String ("Fixed by Apple")
                                 : stereoSource && monitor == MonitorMode::before ? juce::String ("Scene panner")
                                 : juce::String ("From source");
            label (placement, placementRow.withTrimmedLeft (placementRow.getWidth() / 3), style.font, style.muted,
                   juce::Justification::centredRight);
        }
        if (automatic.isVisible()) label ("Object renderer", sourceHeader, style.heading, style.ink);
        if (source.isVisible()) label ("Virtual layout", layoutHeader, style.heading, style.ink);
    }
    else
    {
        label ("Source", header, style.heading, style.ink);
        label ("Position", positionMode, style.heading, style.ink);
        if (! panning())
        {
            if (upmixAvailable) label (status, footer, style.font, style.muted, juce::Justification::centred);
            if (showsLevels()) rule (guide);
            if (upmix.getToggleState()) rule (sourceHeader);
        }
    }
    if (panning())
    {
        label (fieldMode() ? (input == Input::objects ? "Object scene" : "Target")
                           : input == Input::mono ? "Mono source" : "Shape", shapeRow, style.heading, style.ink);
        if (! paths.isVisible() && ! pathName.isVisible())
            label (drawing() ? juce::String::fromUTF8 ("Drawing…") : "Custom path", draw.getBounds().withLeft (header.getX()).withWidth (120),
                   style.font, drawing() ? style.bed : style.muted);
        rule (motionHeader);
        label ("Motion", motionHeader.withRight (period.getX()), style.heading, style.ink);
        rule (positionHeader);

        juce::String heading = "Position";
        switch (trajectory.motion)
        {
            case Motion::still: break;
            case Motion::orbit: heading = "Orbit origin"; break;
            case Motion::flyBy: heading = "Fly-by centre"; break;
            case Motion::pendulum: heading = "Swing centre"; break;
            case Motion::custom: heading = juce::String (trajectory.pathSize) + " path points"; break;
        }
        if (fieldChannel() && trajectory.motion == Motion::still) heading = "Local position";
        if (fieldMode() && ! fieldChannel()) heading = "Field transform";
        label (heading, positionHeader, style.heading, style.ink);
        if (fieldChannel() && settings.motion != Motion::still)
        {
            rule (fieldContext);
            label ("Entire field", fieldContext, style.font, style.muted);
            label (motionSummary (settings), fieldContext, style.font, style.muted, juce::Justification::centredRight);
        }
        if (trajectory.motion != Motion::still || fieldChannel())
            label (livePosition, positionHeader.withTrimmedLeft (104), style.font, style.bass, juce::Justification::centredRight);
    }
    else if (showsLevels())
    {
        auto rows = guide;
        if (masterMix.isVisible())
        {
            drawSpeakerLevels (g, rows.withTop (masterMix.getY()), false);
            rows.setBottom (masterMix.getY() - 14);
        }
        if (showsInputLevels()) drawSpeakerLevels (g, rows, true);
    }
    else if (angle.isVisible())
    {
        const auto& edits = settings.map (OutputLayout::stereo, true).slots;
        const bool moved = edits[0].moved || edits[1].moved;
        label (moved ? juce::String ("Custom angles") : juce::String (settings.speakerAngle * 2, 1) + juce::String::fromUTF8 ("° apart"),
               placementRow, style.heading, style.bed);
        for (size_t i = 0; i < pairPositions.size(); ++i)
        {
            const auto channel = edits[i].input (static_cast<int> (i));
            auto row = pairPositions[i].getBounds().withRight (guide.getRight());
            const auto feed = monitor == MonitorMode::before ? " input" : " mix";
            label (channel < 0 ? juce::String ("Muted") : juce::String (channel == 0 ? "L" : "R") + feed,
                   row.withLeft (pairPositions[i].getRight() + 4), style.font, channel < 0 ? style.bass : style.muted,
                   juce::Justification::centredRight);
        }
    }
    else if (showingPorts())
    {
        rule (sourceHeader);
        label ("Output ports", sourceHeader, style.heading, style.ink);
        auto rows = guide;
        const auto channels = toAudioChannelSet (mixLayout).getChannelTypes();
        const int height = std::min (34, rows.getHeight() / channels.size());
        for (int i = 0; i < channels.size(); ++i)
        {
            auto row = rows.removeFromTop (height);
            const auto name = juce::AudioChannelSet::getChannelTypeName (channels[i]);
            const auto abbreviation = juce::AudioChannelSet::getAbbreviatedChannelTypeName (channels[i]);
            label (abbreviation, row.removeFromLeft (40), style.heading, style.bed);
            if (name != abbreviation && juce::GlyphArrangement::getStringWidthInt (style.font, name) < 88)
                label (name, row.removeFromLeft (92), style.font, style.ink);
            label (outputPorts[i].isEmpty() ? juce::String ("Unavailable") : outputPorts[i],
                   row, style.font, style.muted, juce::Justification::centredRight);
        }
    }

    if (recenter.isVisible())
    {
        rule (listenerHeader);
        label ("Listener", listenerHeader, style.heading, style.ink);
        if (track.isVisible() && isIconOnlyAction (track) && pose.state != TrackingState::off)
        {
            const auto* state = pose.live() ? "Tracking" : pose.state == TrackingState::noSensor ? "Searching"
                               : pose.state == TrackingState::permission || pose.state == TrackingState::waiting ? "Waiting" : "Unavailable";
            label (state, listenerHeader.withTrimmedLeft (78).withRight (track.getX() - 6),
                   style.font, pose.live() ? style.bed : style.muted, juce::Justification::centredRight);
        }
        label ("HRTF profile", profileRow, style.font, style.muted);
        if (monitor == MonitorMode::apple)
            label ("Apple default", profileRow, style.font, style.muted, juce::Justification::centredRight);
    }
    const bool report = (hrtf.isVisible() && hrtfError.isNotEmpty())
                     || (track.isVisible() && ! settings.monitorBypassed && pose.state != TrackingState::off && ! pose.live());
    if (report || drawing())
    {
        g.setFont (style.font);
        g.setColour (drawing() ? style.bed : style.bass);
        g.drawFittedText (getDescription(), footer, juce::Justification::centred, monitoring ? 2 : 1);
    }
    else if (!monitoring && !upmixAvailable)
    {
        g.setFont (style.font);
        g.setColour (style.muted);
        g.drawFittedText (upmix.getTooltip(), footer, juce::Justification::centred, 1);
    }
    else if (monitorBypass.isVisible())
    {
        const auto hintText = settings.monitorBypassed
            ? (getChannelCount (mixLayout) > 2 ? "Master is downmixed to stereo." : "Headphone rendering is off.")
            : monitor == MonitorMode::before ? "Headphone rendering precedes the mixer."
                                             : "Headphone rendering follows Master.";
        label (hintText, footer, style.font, style.muted, juce::Justification::centred);
    }
}
