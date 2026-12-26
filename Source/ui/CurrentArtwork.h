#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

struct PreparedArtwork
{
    juce::Image cover, ambience;
    float ambienceBrightness = 1.0f;
};

// A single worker decodes the visible cover first, then the published queue.
class CurrentArtwork final : private juce::AsyncUpdater
{
public:
    using FileLoader = std::function<juce::Image (const juce::File&, bool&)>;
    explicit CurrentArtwork (FileLoader);
    ~CurrentArtwork() override;
    void setFile (juce::String identity, juce::String title, const juce::File&, juce::Image preview = {});
    void setImage (juce::String identity, juce::String title, juce::Image);
    void preload (std::vector<juce::File>);
    [[nodiscard]] PreparedArtwork prepared (const juce::File&) const;
    // Cover views can paint the selection immediately. Backdrops wait for the
    // complete image pair so they can crossfade directly between tracks.
    std::function<void (const juce::String&, const juce::String&, const PreparedArtwork&)> onPreview, onChange;
    std::function<void (const juce::File&)> onReadFailure;

private:
    struct Input
    {
        juce::File file;
        juce::Image image;
        bool operator== (const Input&) const = default;
    };
    struct Request { Input input; uint64_t generation; };
    struct Result { PreparedArtwork images; bool invalid; bool preview = false; };
    void set (Input, juce::String, juce::String, juce::Image preview);
    void run();
    void handleAsyncUpdate() override;
    void publish();

    FileLoader loadFile;
    Input selected;
    juce::String identity, title;
    PreparedArtwork displayed;
    bool preparing = false;
    mutable std::mutex mutex;
    std::condition_variable wake;
    uint64_t generation = 0;
    bool stopping = false;
    std::optional<Request> pending;
    std::optional<Result> ready;
    std::vector<juce::File> upcoming;
    std::map<juce::File, PreparedArtwork> warm;
    std::thread worker;
};
