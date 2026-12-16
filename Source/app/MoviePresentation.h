#pragma once

#include <memory>
#include <string>

@class AVSampleBufferDisplayLayer;

// Calls come from the message thread. Video decoding runs on a private serial queue.
class MoviePresentation
{
public:
    explicit MoviePresentation (std::string path, int audioStream = -1);
    ~MoviePresentation();
    MoviePresentation (const MoviePresentation&) = delete;
    MoviePresentation& operator= (const MoviePresentation&) = delete;
    AVSampleBufferDisplayLayer* layer() const;
    std::string update (double audioSeconds, double rate);

private:
    struct State;
    std::shared_ptr<State> state;
};
