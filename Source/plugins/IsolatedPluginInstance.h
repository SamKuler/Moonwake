#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#if JUCE_MAC
// Each insert owns one helper. The rack uses the mirrored parameters and the
// helper owns the native floating editor for the lifetime of the insert.
class IsolatedPluginInstance final : public juce::AudioPluginInstance, private juce::Timer
{
public:
    static std::unique_ptr<IsolatedPluginInstance> create (const juce::PluginDescription&,
                                                           double, int, juce::String& error);
    ~IsolatedPluginInstance() override;
    [[nodiscard]] juce::Result showEditor();
    [[nodiscard]] juce::String getFailure() const;
    [[nodiscard]] int getProcessId() const noexcept;
    void discardBufferedAudio() noexcept;

    void fillInPluginDescription (juce::PluginDescription& out) const override { out = description; }
    const juce::String getName() const override { return description.name; }
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    bool applyBusLayouts (const BusesLayout&) override;
    void prepareToPlay (double, int) override;
    void releaseResources() override;
    void reset() override;
    using AudioProcessor::processBlock;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return tailLength; }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    juce::AudioProcessorParameter* getBypassParameter() const override { return bypass; }
    int getNumPrograms() override { return numPrograms; }
    int getCurrentProgram() override;
    void setCurrentProgram (int) override;
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

private:
    struct Session;
    struct Pipeline;
    class MirroredParameter;
    IsolatedPluginInstance (const juce::PluginDescription&, const juce::AudioChannelSet&,
                            std::unique_ptr<Session>, const juce::var& info);
    void timerCallback() override;
    void syncLatency();
    void addParameterMirrors (const juce::var& info);

    const juce::PluginDescription description;
    const std::unique_ptr<Session> session;
    const std::unique_ptr<Pipeline> pipeline;
    const double tailLength;
    const int numPrograms;
    juce::AudioProcessorParameter* bypass = nullptr;
    uint64_t lastStateRevision = 0;
};
#endif
