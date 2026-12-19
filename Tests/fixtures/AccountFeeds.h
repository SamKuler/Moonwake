#pragma once

#include "AccountService.h"

namespace accountFixture
{
// The fixture serves the provider's wire format. The installed example runs
// in MoonwakeSourceRunner and must translate both the requests and the data.
struct FeedService
{
    std::atomic_bool secondAccount { false }, updated { false }, profileOffline { false }, playlistsOffline { false },
                     dailyOffline { false }, duplicateId { false };
    std::atomic_int personalReads { 0 }, profileReads { 0 };
    juce::int64 now = 0;

    SourceHttpResponse request (const SourceHttpRequest& req)
    {
        const auto reply = [&] (const juce::String& json, int status = 200)
        {
            SourceHttpResponse response;
            response.status = status;
            response.headers.set ("Content-Type", "application/json");
            response.bytes.append (json.toRawUTF8(), json.getNumBytesAsUTF8());
            response.representationUrl = req.url;
            return response;
        };
        const auto url = req.url.toString (true);
        if (! url.startsWith ("https://music.example/api/") || ! req.rejectRedirects || req.allowInsecureHttp)
            return reply ("{}", 403);
        const auto path = url.fromFirstOccurrenceOf ("https://music.example/api", false, false);
        const juce::String token = secondAccount ? "fixture-second-access" : "fixture-first-access";
        if (req.method == "POST")
        {
            const auto json = juce::JSON::parse (req.body.toString());
            if (path == "/link/new" && json["permission"].toString() == "library.read")
                return reply (R"({"link":{"ticket":"fixture-approval","scan":"https://music.example/pair?user=sample",
                                           "seconds":120,"pollEvery":2}})");
            if (path == "/link/check" && json["ticket"].toString() == "fixture-approval")
                return reply (R"({"phase":"ready","grant":{"access":")" + token + R"(","seconds":3600}})");
            return reply ("{}", 400);
        }

        ++personalReads;
        if (req.method != "GET" || req.headers["Authorization"] != "Bearer " + token)
            return reply ("{}", 401);
        if (path == "/me/profile")
        {
            ++profileReads;
            if (profileOffline) return reply ("{}", 503);
            return reply (secondAccount ? R"({"user":{"key":"cloud-b","nickname":"Joss"}})"
                                        : R"({"user":{"key":"cloud-a","nickname":"Skye"}})");
        }
        if (playlistsOffline && path.upToFirstOccurrenceOf ("?", false, false) == "/me/sets")
            return reply ("{}", 503);
        if (path == "/me/sets?size=50")
            return reply (R"({"sets":[{"key":"mine","title":"Night walk","group":"Created"}],"after":"set&2","count":2})");
        if (path == "/me/sets?size=50&after=set%262")
            return reply (duplicateId ? R"({"sets":[{"key":"mw.account.liked","title":"Overlap","group":"Saved"}]})"
                                      : R"({"sets":[{"key":"shared","title":"Morning mist","group":"Saved"}],"count":2})");

        const auto song = [&] (const juce::String& id, const juce::String& title, const juce::String& extra = {})
        {
            return reply (R"({"songs":[{"key":")" + id + R"(","title":")" + title
                          + R"(","artist":"Isla","album":"Harbour","ms":91500}])" + extra + "}");
        };
        if (path == "/sets/mine/songs?size=50") return song ("owned", "Night Drive", R"(,"key":"mine","title":"Night walk")");
        if (path == "/me/favourites?size=50") return song ("favourite", "Glow");
        if (path == "/me/for-you?size=50") return song ("discovery", "Turning Point");
        if (path == "/me/today?size=50")
        {
            if (dailyOffline) return reply ("{}", 503);
            return updated ? song ("tomorrow", "New Light", R"(,"after":"track&2")")
                           : song ("today", "Tide Lines", R"(,"after":"track&2")");
        }
        if (path == "/me/today?size=50&after=track%262") return song ("encore", "Encore");
        return reply ("{}", 404);
    }
};

inline std::shared_ptr<MusicAccountClient::Transport> transportFor (const std::shared_ptr<FeedService>& service)
{
    auto transport = std::make_shared<MusicAccountClient::Transport>();
    transport->request = [service] (const auto& req, const auto&) { return service->request (req); };
    transport->now = [service] { return service->now; };
    transport->waitUntil = [service] (juce::int64 deadline, const auto&) { service->now = deadline; };
    return transport;
}
}
