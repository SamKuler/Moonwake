#pragma once

#include "SourceScriptLimits.h"
#include <juce_core/juce_core.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string_view>

namespace sourceScriptResult
{
struct Job
{
    const std::atomic_bool& cancelled;
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
        + std::chrono::seconds (sourceScriptLimits::seconds);
    std::atomic_bool* searchInterrupted = nullptr;
    bool playback = false;

    juce::Result check() const
    {
        if (cancelled.load()) return juce::Result::fail ("Source job cancelled.");
        if (searchInterrupted && searchInterrupted->load())
            return juce::Result::fail ("Search interrupted by playback. Search again.");
        if (std::chrono::steady_clock::now() >= deadline)
            return juce::Result::fail ("Source job exceeded its deadline.");
        return juce::Result::ok();
    }
};

#if JUCE_MAC
juce::Result decode (std::string_view, const Job&, juce::var&, size_t nodeLimit = 65536);
// The caller supplies an already measured, rewound helper output. Publish the
// decoded value only after the same job that supervised the helper is checked.
juce::Result read (FILE*, size_t bytes, const Job&, juce::var&, size_t nodeLimit = 65536);
#endif
}
