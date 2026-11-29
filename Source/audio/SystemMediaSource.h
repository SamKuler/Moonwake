#pragma once
#include <juce_core/juce_core.h>
#include <functional>
#include <memory>

struct PreparedSystemMediaStatus
{
    bool ready = false;
    juce::File file;
    juce::String error;
};

// The lease retains an original-media file until the native player releases it.
class PreparedSystemMedia
{
public:
    virtual ~PreparedSystemMedia() = default;
    virtual PreparedSystemMediaStatus poll() const = 0;
};

using SystemMediaFactory = std::function<std::shared_ptr<PreparedSystemMedia>()>;
