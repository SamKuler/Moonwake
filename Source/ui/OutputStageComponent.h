#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

#include "app/WorkspaceMode.h"
#include "app/PlayerViewMode.h"
#include "audio/MonitorMode.h"
#include "audio/OutputLayout.h"
#include "audio/OutputMeter.h"
#include "skin/SpeakerMeterLayout.h"

#include <array>

struct PlayerViewState;
namespace Spatial { struct Monitor; struct Parameters; }

class OutputStageComponent final : public juce::Component
{
public:
    enum class SpeakerView { standard, spatial, grouped };
    void setSpeakerView (SpeakerView next) { if (speakerView != next) { speakerView = next; repaint(); } }
    enum class MeterMode { peak, rms, loudness };
    void setMeterMode (MeterMode modeToUse) { if (mode != modeToUse) { mode = modeToUse; repaint(); } }
    void setVuReferenceDb (int value)
    {
        value = normaliseVuReferenceDb (value);
        if (vuReferenceDb != value) { vuReferenceDb = value; repaint(); }
    }
    bool setMeterReadings (OutputMeterReadings);
    [[nodiscard]] OutputLayout outputLayout() const { return layout; }
    [[nodiscard]] const SpeakerMeterLayout& speakerLayout() const { return speakers; }
    [[nodiscard]] const OutputMeterReadings& meterReadings() const { return readings; }
    [[nodiscard]] bool showTruePeak() const { return mode == MeterMode::rms && readings.available; }
    [[nodiscard]] float samplePeak (size_t i) const { return (readings.available ? readings.samplePeak : outputPeakLevels)[i]; }
    struct Rendering
    {
        juce::String transform, monitor;
        bool binaural = false;
    };
    static Rendering rendering (const PlayerViewState&, const Spatial::Monitor&, const Spatial::Parameters&);
    static Rendering rendering (MonitorMode, OutputLayout mix, bool playing, const Spatial::Monitor&, const Spatial::Parameters&);
    static juce::String monitorDescription (const PlayerViewState&, bool monitorBypassed);
    static juce::String deviceFormat (const PlayerViewState&);
    void setState (OutputLayout layoutToUse,
                   WorkspaceMode workspaceModeToUse,
                   bool isPlaying,
                   juce::String trackTitleToUse,
                   juce::String deviceNameToUse,
                   int availableChannelsToUse,
                   std::array<float, maximumOutputChannels> outputPeakLevelsToUse,
                   juce::String outputFormatToUse = {});

    [[nodiscard]] int availableOutputChannels() const noexcept { return availableChannels; }
    void paint (juce::Graphics&) override;

private:
    OutputLayout layout = OutputLayout::stereo;
    SpeakerMeterLayout speakers { juce::AudioChannelSet::stereo().getChannelTypes() };
    SpeakerView speakerView = SpeakerView::standard;
    WorkspaceMode workspaceMode = WorkspaceMode::listening;
    bool playing = false;
    juce::String trackTitle;
    juce::String deviceName;
    juce::String outputFormat;
    int availableChannels = 0;
    std::array<float, maximumOutputChannels> outputPeakLevels {};
    MeterMode mode = MeterMode::rms;
    int vuReferenceDb = defaultVuReferenceDb;
    OutputMeterReadings readings;
};
