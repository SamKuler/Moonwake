#pragma once

#include "ConsoleKnob.h"
#include "audio/HeadTracking.h"
#include "audio/SourceMonitor.h"
#include <optional>

class ConsoleMixerComponent;
class JuceSkinAdapter;
namespace SpatialRoom { struct Style; }

class SpatialControls final : public juce::Component
{
public:
    SpatialControls (ConsoleMixerComponent&, const SpatialRoom::Style&);
    static juce::String formatAzimuth (float degrees);
    void sync (const Spatial::Settings&, bool canPan, Spatial::Input, const juce::String& status,
               const SourceMonitorReadings&);
    [[nodiscard]] bool drawing() const { return previousMotion.has_value(); }
    void finishDrawing();
    void setTracking (Spatial::HeadPose);
    void setStereoOutputs (std::array<juce::String, 2>);
    std::function<void (bool)> onTrack;
    std::function<void()> onRecenter;
    [[nodiscard]] int minimumHeight() const;
    void resized() override;
    void paint (juce::Graphics&) override;
    void applySkin (JuceSkinAdapter&);

    std::function<void (Spatial::Settings)> onChange;

private:
    bool stereoSource = true;
    bool panning() const { return stereoSource && Spatial::movable (settings.mode); }
    bool virtualPair() const { return stereoSource && stereo && settings.headphones && settings.mode == Spatial::Mode::virtualStereo; }
    void publish();
    void selectMotion (Spatial::Motion, bool startDrawing = false);
    void updateControls();
    bool showsLevels() const { return ! panning() && (! stereo || (! stereoSource && ! automatic.isVisible())); }
    void drawSpeakerLevels (juce::Graphics&, juce::Rectangle<int>, bool fromSource) const;
    juce::String hint() const;

    ConsoleMixerComponent& mixer;
    const SpatialRoom::Style& style;
    Spatial::Settings settings;
    Spatial::Input input = Spatial::Input::none;
    SourceMonitorReadings readings;
    std::array<juce::String, 2> outputPorts;
    Spatial::Mode lastMovable = Spatial::Mode::point;
    juce::String status;
    std::optional<Spatial::Motion> previousMotion;
    bool stereo = true;
    juce::TextButton direct { "Original" }, virtualStereo { "Virtual pair" }, spatial { "Panner" };
    juce::TextButton stereoMix { "Speakers" }, headphones { "Headphones" };
    juce::TextButton point { "Point" }, pair { "Stereo Pair" };
    juce::TextButton reset { "Reset source" };
    juce::TextButton automatic { "Auto" }, speakers { "Speakers" }, native { "Native objects" };
    juce::TextButton source { "Source" }, fiveOne { "5.1" }, sevenOneFour { "7.1.4" }, nineOneSix { "9.1.6" };
    juce::TextButton moreLayouts { "More layouts" };
    juce::Component motion;
    juce::TextButton still { "Still" }, orbit { "Orbit" }, flyBy { "Fly-by" }, pendulum { "Pendulum" };
    juce::TextButton custom { "Custom path" }, draw { "Draw path" }, clear { "Clear" };
    Spatial::HeadPose pose;
    juce::TextButton track { "Head tracking" };
    juce::TextButton recenter { "Recenter" };

    using Scale = ConsoleKnob::Scale;
    ConsoleKnob angle { "Per side", 0, 90, 30, Scale::linear, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob azimuth { "Azimuth", -180, 180, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob elevation { "Elevation", -90, 90, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob distance { "Distance", 0.25, 4, 1, Scale::logarithmic, "m", 2 };
    ConsoleKnob width { "Width", 0, 180, 60, Scale::linear, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob rotation { "Rotation", -180, 180, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob room { "Room", 0, 100, 0, Scale::linear, "%", 1 };
    ConsoleKnob period { "Period", 2, 120, 12, Scale::logarithmic, "s", 1 };
    ConsoleKnob yaw { "Yaw", -180, 180, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };
    ConsoleKnob pitch { "Pitch", -90, 90, 0, Scale::bipolar, juce::String::fromUTF8 ("°"), 1 };

    juce::Rectangle<int> header, sourceHeader, layoutHeader, motionHeader, listenerHeader, guide, footer;
};
