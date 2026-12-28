#pragma once

#include "ConsoleKnob.h"
#include "PointerTooltipClient.h"
#include "audio/HeadTracking.h"
#include "audio/MonitorMode.h"
#include "audio/SourceMonitor.h"
#include <optional>

class ConsoleMixerComponent;
class JuceSkinAdapter;
namespace Spatial { struct Monitor; }
namespace SpatialRoom { struct Style; }

class SpatialControls final : public juce::Component, public PointerTooltipClient
{
public:
    SpatialControls (ConsoleMixerComponent&, const SpatialRoom::Style&);
    juce::Rectangle<int> tooltipArea() const override { return getLocalBounds(); }
    static juce::String formatAzimuth (float degrees);
    void sync (const Spatial::Settings&, bool canPan, bool canUpmix, const Spatial::Monitor&, const juce::String& status,
               const SourceMonitorReadings&, MonitorMode, bool monitorPage, bool canPlaceSpeakers);
    [[nodiscard]] bool drawing() const { return drawingPath; }
    void finishDrawing();
    void selectSource (int);
    int fieldSelection() const { return fieldChannel() ? selectedSource : -1; }
    OutputLayout sourceBed() const { return fieldLayout; }
    Spatial::MotionTarget motionTarget() const
    {
        return { fieldLayout, fieldSelection(), monitor == MonitorMode::before };
    }
    void setTracking (Spatial::HeadPose);
    void setOutputPorts (juce::StringArray);
    std::function<void (bool)> onTrack;
    std::function<void()> onRecenter;
    std::function<void()> onLayoutChange;
    std::function<void (std::optional<int>)> onPlacement;
    std::function<void()> onOutputPorts;
    [[nodiscard]] int minimumHeight() const;
    void resized() override;
    void paint (juce::Graphics&) override;
    void applySkin (JuceSkinAdapter&);

    std::function<void (Spatial::Settings)> onChange;

private:
    bool stereoSource = true;
    bool upmixAvailable = false;
    int outputCapacity = 0;
    [[nodiscard]] juce::String upmixGuidance() const;
    bool canField() const
    {
        return (input != Spatial::Input::none || stereoSource) && input != Spatial::Input::mono
            && mixLayout != OutputLayout::mono && mixLayout != OutputLayout::dualMono;
    }
    bool fieldMode() const { return ! monitoring && canField() && settings.mode == Spatial::Mode::soundfield; }
    bool panning() const { return fieldMode() || (! monitoring && stereoSource && Spatial::canPanSource (input, settings.mode)); }
    bool fieldChannel() const { return fieldMode() && selectedSource >= 0; }
    void showFieldTargets();
    void publishTrajectory();
    void setSourceCoordinate (float Spatial::Position::*, double);
    bool showingPorts() const { return monitor == MonitorMode::speakers && (monitoring || (mixLayout == OutputLayout::stereo && stereoSource)); }
    bool virtualPair() const;
    void publish();
    void selectMotion (Spatial::Motion);
    void chooseMonitor (MonitorMode);
    void showPaths();
    void editPathName (juce::String id, const juce::String& name);
    void finishPathName (bool save);
    void pathResult (const juce::Result&);
    void updateLivePosition();
    void updateControls();
    void showHrtfs();
    void loadHrtf (juce::String id, juce::File sourceFile = {});
    bool showsLevels() const { return ! monitoring && ! panning() && ! showingPorts(); }
    bool showsInputLevels() const { return mixLayout == OutputLayout::stereo && readings.available && readings.discreteChannels == 0; }
    int masterExpansionHeight() const;
    void layoutMonitor();
    void drawSpeakerLevels (juce::Graphics&, juce::Rectangle<int>, bool fromSource) const;
    juce::String trackingHint() const;
    juce::String hint() const;

    ConsoleMixerComponent& mixer;
    const SpatialRoom::Style& style;
    Spatial::Settings settings;
    Spatial::Trajectory trajectory;
    Spatial::Input input = Spatial::Input::none;
    OutputLayout sourceLayout = OutputLayout::stereo, mixLayout = OutputLayout::stereo;
    SourceMonitorReadings readings;
    juce::StringArray outputPorts;
    Spatial::Mode lastMovable = Spatial::Mode::pair;
    juce::String status;
    bool drawingPath = false;
    MonitorMode monitor = MonitorMode::speakers, afterEngine = MonitorMode::binaural;
    bool monitoring = false, speakerPlacement = false;
    juce::TextButton direct, upmix, spatial;
    juce::TextButton fixed, fieldButton, fieldTarget;
    juce::TextButton directOut, before, after;
    juce::Rectangle<int> positionMode, shapeRow, fieldContext;
    OutputLayout fieldLayout = OutputLayout::stereo;
    int selectedSource = -1;
    std::array<juce::TextButton, 2> pairPositions;
    juce::TextButton editPorts, editPositions;
    juce::TextButton moonwake { "Moonwake" }, apple { "Apple" };
    juce::TextButton monitorBypass, calibration;
    juce::TextButton point, pair;
    juce::TextButton reset;
    juce::TextButton automatic, speakers, native;
    juce::TextButton source, fiveOne { "5.1" }, sevenOneFour { "7.1.4" }, nineOneSix { "9.1.6" };
    juce::TextButton moreLayouts;
    juce::TextButton masterMix;
    juce::Component motion;
    juce::TextButton still, orbit, flyBy, pendulum;
    juce::TextButton custom, draw, clear;
    juce::TextButton paths, savePath, cancelName;
    juce::TextEditor pathName;
    juce::String renameId, livePosition;
    Spatial::HeadPose pose;
    juce::TextButton hrtf { "HRTF" };
    std::unique_ptr<juce::FileChooser> hrtfChooser;
    std::unique_ptr<juce::ThreadPool> hrtfLoader;
    juce::String hrtfError;
    juce::TextButton track;
    juce::TextButton recenter;

    using Scale = ConsoleKnob::Scale;
    ConsoleKnob upmixAmount { "studio.amount", 0, 100, Spatial::Parameters {}.upmixAmount * 100.f, Scale::linear, "%", 1 };
    ConsoleKnob upmixAmbience { "studio.ambience", 0, 100, Spatial::Parameters {}.upmixAmbience * 100.f, Scale::linear, "%", 1 };
    ConsoleKnob upmixCenter { "studio.center", 0, 100, Spatial::Parameters {}.upmixCenter * 100.f, Scale::linear, "%", 1 };
    ConsoleKnob upmixSurround { "studio.surround", 0, 100, Spatial::Parameters {}.upmixSurround * 100.f, Scale::linear, "%", 1 };
    ConsoleKnob upmixHeight { "studio.height", 0, 100, Spatial::Parameters {}.upmixHeight * 100.f, Scale::linear, "%", 1 };
    ConsoleKnob angle { "studio.perSide", 0, 90, 30, Scale::linear, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob azimuth { "studio.azimuth", -180, 180, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob elevation { "studio.elevation", -90, 90, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob distance { "studio.distance", 0.25, 4, 1, Scale::logarithmic, "m", 2 };
    ConsoleKnob offsetX { "studio.right", -2, 2, 0, Scale::bipolar, "m", 2 };
    ConsoleKnob offsetY { "studio.up", -2, 2, 0, Scale::bipolar, "m", 2 };
    ConsoleKnob offsetZ { "studio.back", -2, 2, 0, Scale::bipolar, "m", 2 };
    ConsoleKnob width { "studio.width", 0, 180, 60, Scale::linear, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob rotation { "studio.rotation", -180, 180, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob room { "studio.room", 0, 100, 0, Scale::linear, "%", 1 };
    ConsoleKnob period { "studio.period", 2, 120, 12, Scale::logarithmic, "s", 1 };
    ConsoleKnob yaw { "studio.yaw", -180, 180, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob pitch { "studio.pitch", -90, 90, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };

    juce::Rectangle<int> header, sourceHeader, layoutHeader, motionHeader, listenerHeader, profileRow, guide, footer,
                         speakerGroup, headphoneGroup, engineHeader, positionHeader, placementRow;
};
