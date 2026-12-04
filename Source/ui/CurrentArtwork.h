#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

struct PreparedArtwork
{
    juce::Image cover, ambience;
    float ambienceBrightness = 1.0f;
};

// The window submits and receives artwork on the message thread. The worker
// keeps one pending input and one completed result, both superseded on a change.
class CurrentArtwork final : private juce::AsyncUpdater
{
public:
    using FileLoader = std::function<juce::Image (const juce::File&, bool&)>;
    explicit CurrentArtwork (FileLoader);
    ~CurrentArtwork() override;
    void setFile (juce::String identity, juce::String title, const juce::File&);
    void setImage (juce::String identity, juce::String title, juce::Image);
    std::function<void (const juce::String&, const juce::String&, const PreparedArtwork&)> onChange;
    std::function<void (const juce::File&)> onReadFailure;

private:
    struct Input
    {
        juce::String id;
        juce::File file;
        juce::Image image;
        bool operator== (const Input&) const = default;
    };
    struct Request { Input input; uint64_t generation; };
    struct Result { PreparedArtwork images; bool invalid; };
    void set (Input, juce::String);
    void run();
    void handleAsyncUpdate() override;
    void publish();

    FileLoader loadFile;
    Input selected;
    juce::String title;
    PreparedArtwork displayed;
    std::mutex mutex;
    std::condition_variable wake;
    uint64_t generation = 0, displayedGeneration = 0;
    bool stopping = false;
    std::optional<Request> pending;
    std::optional<Result> ready;
    std::thread worker;
};
