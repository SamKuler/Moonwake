#pragma once

#include "audio/LiveAudioCapture.h"
#include <cmath>

// Exercises the real capture ring, clock correction and input tap without opening a device.
class SystemAudioFeed
{
    using Capture = moonwake::live::LiveAudioCapture;
    struct Input final : Capture
    {
        explicit Input (moonwake::live::CaptureSink& sink) { destination = &sink; }
        ~Input() override { destination = nullptr; }
        const moonwake::live::CaptureFormat& format() const noexcept override { return spec; }
        juce::String displayName() const override { return "System audio"; }
        juce::String start() override { return {}; }
        juce::String stop() override
        {
            if (stopFailure.isNotEmpty()) destination->failed (moonwake::live::CaptureFailure::cleanupFailed);
            return stopFailure;
        }
        moonwake::live::CaptureFormat spec { 48000, 2, 256, juce::AudioChannelSet::stereo() };
    };
    static inline moonwake::live::CaptureSink* destination = nullptr;
    static inline juce::String stopFailure;

public:
    SystemAudioFeed()
    {
        moonwake::live::systemCaptureFixture = [] (moonwake::live::CaptureSink& sink) -> std::unique_ptr<Capture>
        {
            return std::make_unique<Input> (sink);
        };
    }
    ~SystemAudioFeed() { moonwake::live::systemCaptureFixture = nullptr; stopFailure.clear(); }

    void failOnStop (const juce::String& failure) { stopFailure = failure; }

    void push (int count = 1)
    {
        std::array<float, 256> left, right;
        for (size_t n = 0; n < left.size(); ++n)
        {
            const auto phase = static_cast<float> (n) * juce::MathConstants<float>::twoPi / 64.f;
            left[n] = .4f * std::sin (phase);
            right[n] = .15f * std::sin (phase * .5f);
        }
        const float* samples[] { left.data(), right.data() };
        const int strides[] { 1, 1 };
        for (int i = 0; i < count; ++i)
            destination->push (samples, strides, 2, 256);
    }
};
