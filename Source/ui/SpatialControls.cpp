#include "SpatialControls.h"
#include "i18n/NumberFormat.h"
#include "i18n/TranslationManager.h"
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
    juce::String name;
    switch (track.motion)
    {
        case Motion::still: return I18n::tr ("studio.still");
        case Motion::orbit: name = I18n::tr ("studio.orbit"); break;
        case Motion::flyBy: name = I18n::tr ("studio.flyBy"); break;
        case Motion::pendulum: name = I18n::tr ("studio.pendulum"); break;
        case Motion::custom: name = I18n::tr ("studio.path"); break;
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
    int order = 1;
    const auto add = [&] (juce::Component& child, const char* id)
    {
        child.setComponentID (id);
        child.setExplicitFocusOrder (order++);
        addAndMakeVisible (child);
    };
    const auto button = [&] (juce::TextButton& key, const char* id, const char* tipId)
    {
        add (key, id);
        key.setTitle (key.getButtonText());
        I18n::bind (key, [&key, tipId] { key.setTooltip (I18n::tr (tipId)); });
    };
    const auto choice = [&] (juce::TextButton& key, const char* id, const char* tipId, int group,
                             auto& parameter, auto value)
    {
        button (key, id, tipId);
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

    button (direct, "spatial.direct", "studio.routeTheOriginalChannelsToTheirMatching");
    button (upmix, "spatial.upmix", "studio.deriveAmbienceForExtraSpeakersStereoCan");
    button (fixed, "spatial.fixed", "studio.keepSourceChannelsInPlaceAndStop");
    fixed.onClick = [this] { settings.mode = Mode::direct; publish(); };
    button (spatial, "spatial.source", "studio.moveAPointOrAStereoPair");
    for (auto* key : { &direct, &upmix }) key->setRadioGroupId (1);
    button (fieldButton, "spatial.field", "studio.rotateTiltOrMoveTheWholeSoundfield");
    for (auto* key : { &fixed, &spatial, &fieldButton }) key->setRadioGroupId (9);
    fieldButton.onClick = [this]
    {
        if (fieldMode()) return;
        settings.mode = Mode::soundfield;
        if (settings.motion == Motion::still) settings.centre.distance = 1;
        selectedSource = -1;
        publish();
    };
    button (fieldTarget, "spatial.field.target", "studio.chooseWhichSourceToMoveAnimateOr");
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
    const auto monitorChoice = [&] (juce::TextButton& key, const char* id, const char* tipId, int group, MonitorMode mode)
    {
        button (key, id, tipId);
        key.setRadioGroupId (group);
        key.onClick = [this, mode] { chooseMonitor (mode); };
    };
    monitorChoice (directOut, "spatial.monitor.direct", "studio.sendTheMixToTheDeviceOutputs", 5, MonitorMode::speakers);
    monitorChoice (before, "spatial.monitor.before", "studio.renderTheSourceForHeadphonesBeforeThe", 5, MonitorMode::before);
    button (after, "spatial.monitor.after", "studio.renderTheFinishedMixForHeadphonesAfter");
    after.setRadioGroupId (5);
    after.onClick = [this] { chooseMonitor (afterEngine); };
    monitorChoice (moonwake, "spatial.monitor.moonwake", "studio.moonwakeHrtfWithAdjustableVirtualSpeakers", 6, MonitorMode::binaural);
    const auto available = AppleSpatialMixer::available();
    monitorChoice (apple, "spatial.monitor.apple", available ? "studio.appleSpatialMixerWithFixedSpeakerPositions"
                                                            : "studio.appleSpatialMixerIsUnavailableOnThis", 6, MonitorMode::apple);
    apple.setEnabled (available);
    button (monitorBypass, "spatial.monitor.bypass", "studio.bypassHeadphoneRenderingAndKeepSpatialProcessing");
    monitorBypass.setToggleable (true);
    monitorBypass.onClick = [this] { settings.monitorBypassed = ! settings.monitorBypassed; publish(); };
    button (calibration, "spatial.monitor.calibration", "studio.openCalibrationForTheCurrentOutput");
    calibration.onClick = [this] { if (mixer.onOpenCalibration) mixer.onOpenCalibration(); };
    button (editPorts, "spatial.monitor.ports", "studio.assignEachMixChannelToAHardware");
    editPorts.onClick = [this] { if (onOutputPorts) onOutputPorts(); };
    button (editPositions, "spatial.monitor.placement", "studio.editIndividualVirtualSpeakerPositionsAndChannel");
    editPositions.onClick = [this] { if (onPlacement) onPlacement (std::nullopt); };
    add (angle, "spatial.speakerAngle");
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
                i == 0 ? "studio.editTheLeftVirtualSpeaker" : "studio.editTheRightVirtualSpeaker");
        side.onClick = [this, i] { if (onPlacement) onPlacement (i); };
    }

    button (reset, "spatial.reset", "studio.resetSourcePlacementAndStopMotionSaved");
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
    choice (point, "spatial.point", "studio.sumLAndRToMonoAnd", 4, settings.mode, Mode::point);
    choice (pair, "spatial.pair", "studio.panLeftAndRightTogetherWithAdjustable", 4, settings.mode, Mode::pair);
    choice (automatic, "spatial.renderer.auto", "studio.useNativeObjectsWhenAvailable", 2, settings.renderer, Renderer::automatic);
    choice (speakers, "spatial.renderer.speakers", "studio.renderTheMixThroughVirtualSpeakers", 2, settings.renderer, Renderer::speakers);
    choice (native, "spatial.renderer.native", "studio.useThePositionsEncodedInTheObject", 2, settings.renderer, Renderer::native);
    choice (source, "spatial.layout.source", "studio.followTheSourceSpeakerLayout", 3, settings.layout, Layout::source);
    choice (fiveOne, "spatial.layout.fiveOne", "studio.virtual51Surround", 3, settings.layout, Layout::fiveOne);
    choice (sevenOneFour, "spatial.layout.sevenOneFour", "studio.virtual714WithFourHeight", 3, settings.layout, Layout::sevenOneFour);
    choice (nineOneSix, "spatial.layout.nineOneSix", "studio.virtual916WithSixHeight", 3, settings.layout, Layout::nineOneSix);
    button (moreLayouts, "spatial.layout.more", "studio.chooseAnyVirtualSpeakerLayout");
    moreLayouts.setRadioGroupId (3);
    moreLayouts.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.addItem (1, I18n::tr ("studio.source"), true, settings.layout == Layout::source);
        menu.addSeparator();
        for (const auto& item : Spatial::virtualLayouts())
            menu.addItem (1 + static_cast<int> (item.choice), localisedOutputLayoutName (item.target), true,
                          settings.layout == item.choice);
        SkinMenu::show (std::move (menu), juce::PopupMenu::Options().withTargetComponent (&moreLayouts),
                            [safe = juce::Component::SafePointer<SpatialControls> (this)] (int id)
        {
            if (! safe || ! safe->moreLayouts.isShowing() || id == 0) return;
            safe->settings.layout = static_cast<Layout> (id - 1);
            safe->publish();
        });
    };

    const auto percentage = [&] (ConsoleKnob& control, const char* id, float& parameter, const char* descriptionId)
    {
        knob (control, id, parameter, 100.f);
        I18n::bind (control, [&control, descriptionId] { control.setHelp (I18n::tr (descriptionId)); });
    };
    percentage (upmixAmount, "spatial.upmix.amount", settings.upmixAmount, "studio.overallStrengthOfTheSourceUpmix");
    percentage (upmixAmbience, "spatial.upmix.ambience", settings.upmixAmbience, "studio.diffusionOfTheAddedSurroundAndHeight");
    percentage (upmixCenter, "spatial.upmix.center", settings.upmixCenter, "studio.centerLevelDerivedFromSoundSharedBy");
    percentage (upmixSurround, "spatial.upmix.surround", settings.upmixSurround, "studio.levelOfTheAddedEarLevelSpeakers");
    percentage (upmixHeight, "spatial.upmix.height", settings.upmixHeight, "studio.levelOfTheAddedOverheadSpeakers");
    button (masterMix, "spatial.masterMix", "studio.showOrHideMasterSamplePeaksIn");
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
    const auto preset = [&] (juce::TextButton& key, Motion value, const char* id, const char* tipId)
    {
        key.setComponentID (id);
        key.setTitle (key.getButtonText());
        I18n::bind (key, [&key, tipId] { key.setTooltip (I18n::tr (tipId)); });
        key.setExplicitFocusOrder (motion.getNumChildComponents() + 1);
        motion.addAndMakeVisible (key);
        key.setRadioGroupId (1);
        key.onClick = [this, value] { selectMotion (value); };
    };
    preset (still, Motion::still, "spatial.motion.still", "studio.holdTheSourceInPlace");
    preset (orbit, Motion::orbit, "spatial.motion.orbit", "studio.circleTheListener");
    preset (flyBy, Motion::flyBy, "spatial.motion.flyBy", "studio.passTheListenerFromLeftToRight");
    preset (pendulum, Motion::pendulum, "spatial.motion.pendulum", "studio.swingAroundTheCentreAzimuth");
    button (custom, "spatial.motion.custom", "studio.loopTheSavedPath");
    custom.setToggleable (true);
    custom.onClick = [this] { selectMotion (Motion::custom); };
    button (paths, "spatial.paths", "studio.loadAndManageSavedPaths");
    JuceSkinAdapter::setButtonMark (paths, JuceSkinAdapter::ButtonMark::menu);
    paths.onClick = [this] { showPaths(); };
    add (pathName, "spatial.path.name");
    pathName.setInputRestrictions (256);
    pathName.setEscapeAndReturnKeysConsumed (true);
    pathName.setSelectAllWhenFocused (true);
    pathName.setVisible (false);
    pathName.onReturnKey = [this] { finishPathName (true); };
    pathName.onEscapeKey = [this] { finishPathName (false); };
    button (savePath, "spatial.path.save", "studio.saveTheCurrentPathAndPeriod");
    savePath.onClick = [this]
    {
        if (pathName.isVisible()) finishPathName (true);
        else editPathName ({}, {});
    };
    button (cancelName, "spatial.path.cancel", "studio.cancelEditingThePathName");
    cancelName.onClick = [this] { finishPathName (false); };
    add (draw, "spatial.draw");
    draw.setToggleable (true);
    draw.onClick = [this]
    {
        drawingPath = ! drawingPath;
        updateControls();
    };
    button (clear, "spatial.clear", "studio.clearTheCurrentDrawingAndKeepSaved");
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
    track.setTitle (I18n::tr ("studio.headTracking"));
    track.setToggleable (true);
    track.onClick = [this] { if (onTrack) onTrack (pose.state == TrackingState::off); };
   #endif
    button (recenter, "spatial.recenter", "studio.faceForwardAndLevelTheListenerS");
    recenter.onClick = [this]
    {
        if (pose.live() && onRecenter) onRecenter();
        else { settings.yaw = settings.pitch = 0; publish(); }
    };
    button (hrtf, "spatial.hrtf", "studio.chooseTheHeadphoneResponseOrImportA");
    hrtf.onClick = [this] { showHrtfs(); };
    knob (yaw, "spatial.yaw", settings.yaw);
    knob (pitch, "spatial.pitch", settings.pitch);
    I18n::bind (*this, [this]
    {
        const auto caption = [] (juce::TextButton& control, const juce::String& text)
        {
            control.setButtonText (text);
            control.setTitle (text);
        };
        caption (direct, I18n::tr ("studio.original"));
        caption (upmix, I18n::tr ("studio.upmix"));
        caption (spatial, I18n::tr ("studio.panner"));
        caption (fixed, I18n::tr ("studio.fixed"));
        caption (fieldButton, I18n::tr ("studio.soundfield"));
        caption (fieldTarget, I18n::tr ("studio.entireField"));
        caption (editPorts, I18n::tr ("studio.editPorts"));
        caption (editPositions, I18n::tr ("studio.editPositions"));
        caption (monitorBypass, I18n::tr ("studio.bypassMonitor"));
        caption (calibration, I18n::tr ("studio.calibration"));
        caption (point, I18n::tr ("studio.point"));
        caption (pair, I18n::tr ("studio.pair"));
        caption (reset, I18n::tr ("studio.resetSource"));
        caption (automatic, I18n::tr ("studio.auto"));
        caption (speakers, I18n::tr ("studio.speakers"));
        caption (native, I18n::tr ("studio.nativeObjects"));
        caption (source, I18n::tr ("studio.source"));
        caption (moreLayouts, I18n::tr ("studio.moreLayouts"));
        caption (masterMix, I18n::tr ("studio.masterMix"));
        caption (still, I18n::tr ("studio.still"));
        caption (orbit, I18n::tr ("studio.orbit"));
        caption (flyBy, I18n::tr ("studio.flyBy"));
        caption (pendulum, I18n::tr ("studio.pendulum"));
        caption (custom, I18n::tr ("studio.path"));
        caption (draw, I18n::tr ("studio.drawPath"));
        caption (clear, I18n::tr ("studio.clear"));
        caption (paths, I18n::tr ("studio.savedPaths"));
        caption (savePath, I18n::tr ("studio.save"));
        caption (cancelName, I18n::tr ("studio.cancel"));
        caption (track, I18n::tr ("studio.headTracking"));
        caption (recenter, I18n::tr ("studio.recenter"));
        setTitle (I18n::tr ("studio.spatialAudio"));
        directOut.setButtonText (monitoringChoiceName (MonitorMode::speakers));
        before.setButtonText (monitoringChoiceName (MonitorMode::before));
        directOut.setTitle (I18n::tr ("studio.speakersDirectOutput"));
        directOut.setTooltip (monitoringDescription (MonitorMode::speakers));
        before.setTitle (I18n::tr ("studio.headphonesRenderBeforeStereoMixing"));
        angle.setHelp (I18n::tr ("studio.angleFromTheFrontForEachSpeaker"));
        motion.setTitle (I18n::tr ("studio.motion"));
        custom.setTitle (I18n::tr ("studio.followCustomPath"));
        pathName.setTitle (I18n::tr ("studio.pathName"));
        clear.setTitle (I18n::tr ("studio.clearCustomPath"));
        recenter.setTitle (I18n::tr ("studio.recenterListener"));
        updateControls();
        repaint();
    });
}

void SpatialControls::showHrtfs()
{
    const auto ids = Spatial::HrtfProfile::installed (ProductPaths::applicationDataRoot());
    juce::PopupMenu menu;
    menu.addSectionHeader (I18n::tr ("studio.headphoneResponse"));
    menu.addItem (1, "MIT KEMAR", true, settings.hrtfId.isEmpty());
    for (int i = 0; i < ids.size(); ++i)
        menu.addItem (i + 3, Spatial::HrtfProfile::name (ids[i]), true, settings.hrtfId == ids[i]);
    menu.addSeparator();
    SkinMenu::add (menu, "import", 2, I18n::tr ("studio.importSofa"));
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
            I18n::tr ("studio.importASimplefreefieldhrirProfile"), juce::File {}, "*.sofa");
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
    menu.addItem (1, description (I18n::tr ("studio.entireField"), &settings), true, selectedSource < 0);
    menu.addSeparator();
    for (int i = 0; i < channels.size(); ++i)
    {
        const auto type = channels.getTypeOfChannel (i);
        if (type != juce::AudioChannelSet::LFE)
            menu.addItem (i + 2, description (localisedSpeakerName (type),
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
        SkinMenu::add (menu, "save", I18n::tr ("studio.savePathAs"), [safe, selected]
        {
            if (safe && safe->paths.isShowing() && safe->motionTarget() == selected) safe->editPathName ({}, {});
        });
    if (replace.getNumItems() > 0) SkinMenu::subMenu (menu, "replace", I18n::tr ("studio.replaceSavedPath"), std::move (replace));
    SkinMenu::subMenu (menu, "edit", I18n::tr ("studio.renamePath"), std::move (rename));
    SkinMenu::subMenu (menu, "remove", I18n::tr ("studio.deleteSavedPath"), std::move (remove));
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
    const auto next = (settings.bypassed ? I18n::tr ("studio.previewPrefix") : I18n::tr ("studio.nowPrefix")) + formatAzimuth (position.azimuth) + " / " + formatAzimuth (position.elevation);
    if (next == livePosition) return;
    livePosition = next;
    repaint (positionHeader);
}

juce::String SpatialControls::upmixGuidance() const
{
    if (input == Input::none)
        return mixer.isLiveInputSelected() ? I18n::tr ("studio.upmixLive") : I18n::tr ("studio.upmixDetect");
    if (input != Input::stereo && input != Input::surround)
        return I18n::tr ("studio.upmixFormat");
    bool supported = false;
    for (const auto& layout : outputLayouts())
        if (Spatial::canUpmix (sourceLayout, layout.layout))
        {
            supported = true;
            if (layout.channels.size() <= outputCapacity && monitor == MonitorMode::speakers)
                return I18n::tr ("studio.upmixLarger");
        }
    if (! supported) return I18n::tr ("studio.upmixFormat");
    if (outputCapacity < 2) return I18n::tr ("studio.upmixTwo");
    if (isPostMonitor (monitor)) return I18n::tr ("studio.upmixLarger");
    return I18n::tr ("studio.upmixHrtf");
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
    fieldButton.setButtonText (stereoSource ? I18n::tr ("studio.field") : I18n::tr ("studio.soundfield"));
    fieldButton.setEnabled (canField());
    fieldTarget.setVisible (fieldMode() && input != Input::objects);
    reset.setTooltip (fieldChannel() ? I18n::tr ("studio.resetThisChannelSPositionAndMotion")
                      : fieldMode() && input != Input::objects ? I18n::tr ("studio.resetTheFieldAndAllChannelPositions")
                      : fieldMode() ? I18n::tr ("studio.resetFieldMotionAndTransform")
                                    : I18n::tr ("studio.resetSourcePlacementAndStopMotion"));
    reset.setTitle (reset.getTooltip());
    if (fieldTarget.isVisible())
    {
        auto name = I18n::tr ("studio.entireField");
        if (fieldChannel())
        {
            const auto role = toAudioChannelSet (fieldLayout).getTypeOfChannel (selectedSource);
            name = localisedSpeakerName (role);
        }
        fieldTarget.setButtonText (name);
        fieldTarget.setTitle (I18n::tr ("studio.motionAndPositionFor") + name);
    }
    upmix.setEnabled (upmixAvailable);
    upmix.setTooltip (upmixAvailable ? I18n::tr ("studio.deriveAdditionalSpeakerChannelsFromTheSource")
                                     : upmixGuidance());
    upmix.setDescription (upmix.getTooltip());
    spatial.setButtonText (input == Input::mono ? I18n::tr ("studio.point") : I18n::tr ("studio.panner"));
    spatial.setTitle (spatial.getButtonText());
    spatial.setTooltip (input == Input::mono ? I18n::tr ("studio.moveAMonoSource") : lastMovable == Mode::pair
                        ? I18n::tr ("studio.moveLeftAndRightTogetherAsA") : I18n::tr ("studio.sumLeftAndRightToASingle"));
    select (directOut, monitoring, monitor == MonitorMode::speakers);
    select (before, monitoring, monitor == MonitorMode::before);
    const auto hardware = mixer.isLiveInputSelected() && input == Input::none;
    before.setEnabled (! hardware);
    before.setTooltip (hardware ? I18n::tr ("studio.hardwareInputsMustBeMixedFirstLabel") : monitoringDescription (MonitorMode::before));
    select (after, monitoring, isPostMonitor (monitor));
    after.setButtonText (monitoringChoiceName (afterEngine));
    after.setTitle (I18n::tr ("studio.headphonesMixFirstThenRenderWith") + monitorModeDisplayName (afterEngine));
    after.setTooltip (monitoringDescription (afterEngine));
    select (moonwake, monitoring && isPostMonitor (monitor), monitor == MonitorMode::binaural);
    select (apple, monitoring && isPostMonitor (monitor), monitor == MonitorMode::apple);
    const bool listening = monitoring && monitor != MonitorMode::speakers;
    monitorBypass.setVisible (listening);
    EqControls::setPower (monitorBypass, ! settings.monitorBypassed);
    monitorBypass.setTitle (settings.monitorBypassed ? I18n::tr ("studio.resumeMonitor") : I18n::tr ("studio.bypassMonitor"));
    monitorBypass.setTooltip (monitorBypass.getTitle() + I18n::tr ("studio.thisSwitchesHeadphoneRenderingOnlySceneSettings"));
    calibration.setVisible (monitoring);
    calibration.setButtonText (listening ? I18n::tr ("studio.headphoneEq") : I18n::tr ("studio.speakerCalibration"));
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
    moreLayouts.setButtonText (other ? localisedOutputLayoutName (Spatial::virtualLayout (OutputLayout::stereo, settings.layout))
                                    : I18n::tr ("studio.more"));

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
    masterMix.setDescription (masterMix.getToggleState() ? I18n::tr ("studio.hideMasterSamplePeaksInDbfs") : I18n::tr ("studio.showMasterSamplePeaksInDbfs"));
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
        side.setTitle (side.getTooltip() + I18n::tr ("studio.azimuthSuffix") + az + I18n::tr ("studio.elevationSuffix") + formatAzimuth (position.elevation));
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
    custom.setTooltip (saved ? I18n::tr ("studio.loopTheSavedPath") : I18n::tr ("studio.drawAPathToEnableCustomMotion"));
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
        if (name.isEmpty() && saved) name = I18n::tr ("studio.paths");
        paths.setButtonText (name.isEmpty() ? I18n::tr ("studio.savedPaths") : name);
        paths.setTooltip (name.isNotEmpty() ? name : I18n::tr ("studio.loadAndManageSavedPaths"));
    }
    savePath.setVisible (naming || (editing && trajectory.pathSize >= 2 && presetId.isEmpty()));
    savePath.setButtonText (naming && renameId.isNotEmpty() ? I18n::tr ("studio.rename") : I18n::tr ("studio.save"));
    savePath.setTitle (savePath.getButtonText() + I18n::tr ("studio.pathSuffix"));
    savePath.setTooltip (savePath.getTitle());
    setActionGlyph (savePath, naming && renameId.isNotEmpty() ? "edit" : "save");
    cancelName.setVisible (naming);
    draw.setButtonText (drawing() ? I18n::tr ("studio.cancelDrawing") : saved ? I18n::tr ("studio.redraw") : I18n::tr ("studio.drawPath"));
    draw.setTitle (drawing() ? I18n::tr ("studio.cancelPathDrawing") : saved ? I18n::tr ("studio.redrawCustomPath") : I18n::tr ("studio.drawCustomPath"));
    draw.setTooltip (drawing() ? I18n::tr ("studio.cancelDrawing") : I18n::tr ("studio.dragInTheRoomToDrawA"));
    setActionGlyph (draw, drawing() ? "close" : "drawPath");
    hrtf.setVisible (listening && monitor != MonitorMode::apple);
    const auto profile = Spatial::HrtfProfile::name (settings.hrtfId);
    hrtf.setButtonText (! hrtf.isEnabled() ? I18n::tr ("studio.loading") : profile);
    JuceSkinAdapter::setButtonMark (hrtf, hrtf.isEnabled() ? JuceSkinAdapter::ButtonMark::menu
                                                          : JuceSkinAdapter::ButtonMark::none);
    const auto response = "HRTF " + profile;
    hrtf.setTitle (response);
    hrtf.setTooltip (response + I18n::tr ("studio.chooseAProfileOrImportASofa"));
    recenter.setVisible (listening);
   #if JUCE_MAC
    track.setVisible (listening);
    track.setToggleState (pose.state != TrackingState::off, juce::dontSendNotification);
    track.setButtonText (pose.state == TrackingState::off ? I18n::tr ("studio.trackHead") : I18n::tr ("studio.stopTracking"));
    const auto trackingTip = trackingHint();
    track.setTitle (pose.state == TrackingState::off ? I18n::tr ("studio.startHeadTracking") : I18n::tr ("studio.stopHeadTracking"));
    track.setDescription (trackingTip);
    track.setTooltip (track.getTitle() + ". " + trackingTip);
   #endif
    recenter.setTooltip (pose.live() ? I18n::tr ("studio.setTheCurrentHeadPoseAsForward") : I18n::tr ("studio.faceForwardAndLevelTheListenerS"));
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
        case TrackingState::noSensor: return I18n::tr ("studio.noMotionSensorReconnectTheHeadphones");
        case TrackingState::permission: return I18n::tr ("studio.allowMotionFitnessAccessForMoonwake");
        case TrackingState::denied: return I18n::tr ("studio.motionAccessDeniedCheckPrivacySecurity");
        case TrackingState::hidDenied: return I18n::tr ("studio.checkInputMonitoringInPrivacySecurity");
        case TrackingState::waiting: return I18n::tr ("studio.waitingForHeadphoneMotionData");
        case TrackingState::unavailable: return I18n::tr ("studio.headTrackingRequiresMacos14OrLater");
        case TrackingState::failed: return I18n::tr ("studio.motionStoppedCheckHeadphonesAndRetry");
        case TrackingState::tracking: return I18n::tr ("studio.tracking");
        case TrackingState::off: return I18n::tr ("studio.selectHeadphonesWithMotionTrackingAsYour");
    }
    return {};
}

juce::String SpatialControls::hint() const
{
    if (drawing()) return I18n::tr ("studio.dragInTheRoomToDrawALabel");
    if (monitoring)
    {
        if (hrtf.isVisible() && hrtfError.isNotEmpty()) return I18n::diagnostic (hrtfError);
        if (monitor == MonitorMode::speakers) return I18n::tr ("studio.usePlacementToEditSpeakerAnglesOr");
        if (settings.monitorBypassed) return I18n::tr ("studio.resumeMonitoringToHearTheHeadphoneRender");
        if (pose.live()) return I18n::tr ("studio.faceForwardAndUseRecenterToCalibrate");
        if (pose.state != TrackingState::off) return trackingHint();
        if (monitor == MonitorMode::apple) return I18n::tr ("studio.chooseMoonwakeForAdjustableVirtualSpeakers");
        if (virtualPair())
        {
            const auto& edits = settings.map (OutputLayout::stereo, true).slots;
            return edits[0].moved || edits[1].moved ? I18n::tr ("studio.turnTheDialToRestoreSymmetry")
                                                   : I18n::tr ("studio.selectLOrRToEditOne");
        }
        if (source.isVisible() || isPostMonitor (monitor)) return I18n::tr ("studio.selectPlacementToPositionVirtualSpeakers");
        return I18n::tr ("studio.dragTheListenerToTurnShiftDrag");
    }
    if (settings.bypassed) return I18n::tr ("studio.editThePreviewResumeTheSceneTo");
    if (fieldMode())
    {
        if (input == Input::objects) return I18n::tr ("studio.objectsMoveWithTheFieldSelectAn");
        if (fieldChannel()) return I18n::tr ("studio.thisSourceMovesWithinTheFieldShift");
        return I18n::tr ("studio.dragASourceToMoveItShift");
    }
    if (upmix.getToggleState())
        return settings.upmixAmount > 0 ? I18n::tr ("studio.doubleClickADialToResetIt") : I18n::tr ("studio.at0TheOriginalChannelsPassThrough");
    if (showingPorts() && ! panning()) return I18n::tr ("studio.usePlacementToEditSpeakerAnglesOr");
    if (panning())
    {
        if (trajectory.motion == Motion::custom && trajectory.pathSize > 0)
            return I18n::tr ("studio.dragPathPointsShiftDragForHeight");
        if (trajectory.motion != Motion::still) return I18n::tr ("studio.dragTheSourceToStopMotionAnd");
        if (settings.mode == Mode::pair) return I18n::tr ("studio.dragLRForWidthShiftDrag");
        return I18n::tr ("studio.dragToMoveShiftDragForHeight");
    }
    if (input == Input::none)
    {
        if (mixer.isLiveInputSelected()) return I18n::tr ("studio.levelsFollowTheMasterMix");
        if (! readings.available) return I18n::tr ("studio.playATrackToHearYourSettings");
        return {};
    }
    if (monitor == MonitorMode::before) return I18n::tr ("studio.headphonesRenderTheSourceBeforeTheMix");
    if (input == Input::mono) return I18n::tr ("studio.choosePointToPositionTheMonoSource");
    if (stereoSource) return I18n::tr ("studio.originalStereoFeedsTheFrontLR");
    if (upmixAvailable) return I18n::tr ("studio.originalChannelsFeedMatchingSpeakers");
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
    pathName.setTextToShowWhenEmpty (I18n::tr ("studio.pathName"), style.muted);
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
        g.drawText (localisedOutputLayoutName (layout) + (input == Input::objects ? I18n::tr ("studio.base") : I18n::tr ("studio.inputSuffix")),
                    title, juce::Justification::centredLeft);
    }
    g.setFont (style.font);
    g.setColour (style.muted);
    g.drawText (I18n::tr ("studio.samplePeakDbfs"), title, juce::Justification::centredRight);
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
        g.drawText (db <= -60 ? juce::String::fromUTF8 ("−∞") : I18n::decimal (db, 1),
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
        label (I18n::tr ("studio.speakers"), speakerGroup, style.heading, directMode ? style.bed : style.muted);
        label (I18n::tr ("studio.headphones"), headphoneGroup, style.heading, directMode ? style.muted : style.bed);
        if (isPostMonitor (monitor))
            label (I18n::tr ("studio.engine"), engineHeader, style.heading, style.ink);
        g.setColour (monitorBypass.getToggleState() && monitorBypass.isVisible() ? style.hold : style.bed);
        g.setFont (style.font);
        g.drawFittedText (status, header, juce::Justification::centredLeft, 2, .95f);
        if (angle.isVisible()) label (I18n::tr ("studio.virtualSpeakers"), sourceHeader, style.heading, style.ink);
        else if (editPositions.isVisible())
            label (I18n::tr ("studio.virtualSpeakers"), placementRow, style.heading, style.ink);
        else if (! directMode)
        {
            label (I18n::tr ("studio.positions"), placementRow, style.heading, style.ink);
            const auto placement = monitor == MonitorMode::apple ? I18n::tr ("studio.fixedByApple")
                                 : stereoSource && monitor == MonitorMode::before ? I18n::tr ("studio.scenePanner")
                                 : I18n::tr ("studio.fromSource");
            label (placement, placementRow.withTrimmedLeft (placementRow.getWidth() / 3), style.font, style.muted,
                   juce::Justification::centredRight);
        }
        if (automatic.isVisible()) label (I18n::tr ("studio.objectRenderer"), sourceHeader, style.heading, style.ink);
        if (source.isVisible()) label (I18n::tr ("studio.virtualLayout"), layoutHeader, style.heading, style.ink);
    }
    else
    {
        label (I18n::tr ("studio.source"), header, style.heading, style.ink);
        label (I18n::tr ("studio.position"), positionMode, style.heading, style.ink);
        if (! panning())
        {
            if (upmixAvailable) label (status, footer, style.font, style.muted, juce::Justification::centred);
            if (showsLevels()) rule (guide);
            if (upmix.getToggleState()) rule (sourceHeader);
        }
    }
    if (panning())
    {
        label (fieldMode() ? (input == Input::objects ? I18n::tr ("studio.objectScene") : I18n::tr ("studio.target"))
                           : input == Input::mono ? I18n::tr ("studio.monoSource") : I18n::tr ("studio.shape"), shapeRow, style.heading, style.ink);
        if (! paths.isVisible() && ! pathName.isVisible())
            label (drawing() ? I18n::tr ("studio.drawing") : I18n::tr ("studio.customPath"), draw.getBounds().withLeft (header.getX()).withWidth (120),
                   style.font, drawing() ? style.bed : style.muted);
        rule (motionHeader);
        label (I18n::tr ("studio.motion"), motionHeader.withRight (period.getX()), style.heading, style.ink);
        rule (positionHeader);

        juce::String heading = I18n::tr ("studio.position");
        switch (trajectory.motion)
        {
            case Motion::still: break;
            case Motion::orbit: heading = I18n::tr ("studio.orbitOrigin"); break;
            case Motion::flyBy: heading = I18n::tr ("studio.flyByCentre"); break;
            case Motion::pendulum: heading = I18n::tr ("studio.swingCentre"); break;
            case Motion::custom: heading = juce::String (trajectory.pathSize) + I18n::tr ("studio.pathPoints"); break;
        }
        if (fieldChannel() && trajectory.motion == Motion::still) heading = I18n::tr ("studio.localPosition");
        if (fieldMode() && ! fieldChannel()) heading = I18n::tr ("studio.fieldTransform");
        label (heading, positionHeader, style.heading, style.ink);
        if (fieldChannel() && settings.motion != Motion::still)
        {
            rule (fieldContext);
            label (I18n::tr ("studio.entireField"), fieldContext, style.font, style.muted);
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
        label (moved ? I18n::tr ("studio.customAngles") : juce::String (settings.speakerAngle * 2, 1) + I18n::tr ("studio.angleApart"),
               placementRow, style.heading, style.bed);
        for (size_t i = 0; i < pairPositions.size(); ++i)
        {
            const auto channel = edits[i].input (static_cast<int> (i));
            auto row = pairPositions[i].getBounds().withRight (guide.getRight());
            const auto feed = monitor == MonitorMode::before ? I18n::tr ("studio.inputSuffix") : I18n::tr ("studio.mixSuffix");
            label (channel < 0 ? I18n::tr ("studio.muted") : juce::String (channel == 0 ? "L" : "R") + feed,
                   row.withLeft (pairPositions[i].getRight() + 4), style.font, channel < 0 ? style.bass : style.muted,
                   juce::Justification::centredRight);
        }
    }
    else if (showingPorts())
    {
        rule (sourceHeader);
        label (I18n::tr ("studio.outputPorts"), sourceHeader, style.heading, style.ink);
        auto rows = guide;
        const auto channels = toAudioChannelSet (mixLayout).getChannelTypes();
        const int height = std::min (34, rows.getHeight() / channels.size());
        for (int i = 0; i < channels.size(); ++i)
        {
            auto row = rows.removeFromTop (height);
            const auto name = localisedSpeakerName (channels[i]);
            const auto abbreviation = juce::AudioChannelSet::getAbbreviatedChannelTypeName (channels[i]);
            label (abbreviation, row.removeFromLeft (40), style.heading, style.bed);
            if (name != abbreviation && juce::GlyphArrangement::getStringWidthInt (style.font, name) < 88)
                label (name, row.removeFromLeft (92), style.font, style.ink);
            label (outputPorts[i].isEmpty() ? I18n::tr ("studio.unavailableLabel") : outputPorts[i],
                   row, style.font, style.muted, juce::Justification::centredRight);
        }
    }

    if (recenter.isVisible())
    {
        rule (listenerHeader);
        label (I18n::tr ("studio.listener"), listenerHeader, style.heading, style.ink);
        if (track.isVisible() && isIconOnlyAction (track) && pose.state != TrackingState::off)
        {
            const auto state = pose.live() ? I18n::tr ("studio.tracking") : pose.state == TrackingState::noSensor ? I18n::tr ("studio.searching")
                               : pose.state == TrackingState::permission || pose.state == TrackingState::waiting ? I18n::tr ("studio.waiting") : I18n::tr ("studio.unavailableLabel");
            label (state, listenerHeader.withTrimmedLeft (78).withRight (track.getX() - 6),
                   style.font, pose.live() ? style.bed : style.muted, juce::Justification::centredRight);
        }
        label (I18n::tr ("studio.hrtfProfile"), profileRow, style.font, style.muted);
        if (monitor == MonitorMode::apple)
            label (I18n::tr ("studio.appleDefault"), profileRow, style.font, style.muted, juce::Justification::centredRight);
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
            ? (getChannelCount (mixLayout) > 2 ? I18n::tr ("studio.masterIsDownmixedToStereo") : I18n::tr ("studio.headphoneRenderingIsOffLabel"))
            : monitor == MonitorMode::before ? I18n::tr ("studio.headphoneRenderingPrecedesTheMixer")
                                             : I18n::tr ("studio.headphoneRenderingFollowsMaster");
        label (hintText, footer, style.font, style.muted, juce::Justification::centred);
    }
}
