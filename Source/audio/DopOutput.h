#pragma once

#include <juce_core/juce_core.h>

class DopOutput final
{
public:
    struct Device { juce::String uid, name; int carrierRate = 0; };
    struct Progress
    {
        bool playing = false, finished = false;
        double positionSeconds = 0.0, lengthSeconds = 0.0;
        int carrierRate = 0;
    };

    DopOutput();
    ~DopOutput();
    static std::vector<Device> availableDevices();
    juce::String start (const juce::File&, const juce::String& deviceUid,
                        const juce::String& confirmedDopUid, double startSeconds = 0.0);
    juce::String pause();
    juce::String resume();
    juce::String stop();
    juce::String seek (double seconds);
    juce::String poll();
    [[nodiscard]] Progress progress() const;

private:
    struct Session;
    std::unique_ptr<Session> session;
};
