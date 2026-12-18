#pragma once
#include <juce_events/juce_events.h>
#include <atomic>
#include <optional>
#include <thread>

class UpdateService : private juce::AsyncUpdater
{
public:
   #if MOONWAKE_DISTRIBUTION_APPSTORE
    static constexpr bool managedByStore = true;
   #else
    static constexpr bool managedByStore = false;
   #endif
    enum class Status { idle, checking, update, current, network, unpublished, missingAsset, appStore };
    struct Result
    {
        Status status = managedByStore ? Status::appStore : Status::idle;
        juce::String version{}, notes{}, releaseUrl{}, assetUrl{};
        juce::String description() const;
    };
    struct Response { int status; juce::String json; };
    using Transport = std::function<Response(const std::atomic_bool& cancelled)>;
    explicit UpdateService (juce::String installed, Transport transport = {});
    ~UpdateService() override;
    void check (std::function<void(Result)>);
    void cancel();
    const juce::String& installedVersion() const { return installed; }
    static Result evaluate (const juce::String& installed, const Response&);
    static std::optional<int> compareVersions (juce::String, juce::String);
private:
    Response fetch();
    void handleAsyncUpdate() override;
    juce::String installed;
    Transport transport;
   #if ! JUCE_MAC
    std::unique_ptr<juce::WebInputStream> stream;
   #endif
    std::thread worker;
    std::atomic_bool cancelled { false };
    std::function<void(Result)> completion;
    Result pending;
};
