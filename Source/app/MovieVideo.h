#pragma once

#include <CoreVideo/CVPixelBuffer.h>
#include <memory>
#include <string>

// Synchronous, single-threaded reader. All times are seconds on the container clock.
class MovieVideo
{
public:
    // Use the absolute container stream index, or -1 for the audio player's default.
    explicit MovieVideo (const std::string& path, int audioStream = -1);
    ~MovieVideo();

    bool hasVideo() const;
    double audioStart() const;
    double videoStart() const;
    double frameDuration() const;

    // The returned buffer is borrowed until the next call or destruction.
    CVPixelBufferRef frameAt (double absolutePtsSeconds);
    double framePTS() const;
    double nextFramePTS() const; // Positive infinity after the last picture.

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
