#pragma once
#include <juce_events/juce_events.h>
#include <optional>
#include <mutex>

class UpdateService
{
public:
    enum class Status { idle, checking, update, current, network, unpublished, missingAsset };
    struct Result
    {
        Status status = Status::idle;
        juce::String version{}, notes{}, releaseUrl{}, assetUrl{};
        juce::String description() const;
    };
    struct Response { int status; juce::String json; };
    using Transport = std::function<Response()>;
    explicit UpdateService (juce::String installed, Transport transport = {});
    ~UpdateService();
    void check (std::function<void(Result)>);
    const juce::String& installedVersion() const { return installed; }
    static Result evaluate (const juce::String& installed, const Response&);
    static std::optional<int> compareVersions (juce::String, juce::String);
private:
    juce::String installed;
    Transport transport;
    struct Lifetime
    {
        std::mutex mutex;
        bool alive = true;
    };
    std::shared_ptr<Lifetime> lifetime = std::make_shared<Lifetime>();
    bool checking = false;
};
