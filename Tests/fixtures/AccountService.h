#pragma once

#include "sources/MusicAccountClient.h"

#include <map>
#include <mutex>

namespace accountFixture
{
class MemoryCredentials final : public SourceCredentials
{
public:
    juce::Result read (const juce::String& id, juce::String& value) const override
    {
        const std::lock_guard guard (lock);
        const auto it = values.find (id);
        if (it == values.end()) return juce::Result::fail ("No account connected.");
        value = it->second;
        return juce::Result::ok();
    }
    juce::Result write (const juce::String& id, const juce::String& value) const override
    {
        const std::lock_guard guard (lock);
        values[id] = value;
        return juce::Result::ok();
    }
    juce::Result remove (const juce::String& id) const override
    {
        const std::lock_guard guard (lock);
        values.erase (id);
        return juce::Result::ok();
    }
    bool empty() const
    {
        const std::lock_guard guard (lock);
        return values.empty();
    }
private:
    mutable std::mutex lock;
    mutable std::map<juce::String, juce::String> values;
};

struct AccountService
{
    juce::WaitableEvent tokenRequested, allowToken, directoryRequested, allowDirectory;
    juce::WaitableEvent allowScan;
    int polls = 0, renewals = 0;
    std::atomic_bool nextAccount { false }, revised { false }, holdDirectory { false };
    juce::int64 now = 0;

    SourceHttpResponse request (const SourceHttpRequest& req)
    {
        const auto reply = [&] (const juce::String& body, int status = 200)
        {
            SourceHttpResponse res;
            res.status = status;
            res.representationUrl = req.url;
            res.headers.set ("Content-Type", "application/json");
            res.bytes.append (body.toRawUTF8(), body.getNumBytesAsUTF8());
            return res;
        };
        const auto url = req.url.toString (true);
        if (url.startsWith ("https://music.example/api/"))
        {
            if (! req.rejectRedirects || req.allowInsecureHttp) return reply ("{}", 403);
            const auto path = url.fromFirstOccurrenceOf ("https://music.example/api", false, false);
            if (req.method == "POST")
            {
                const auto body = juce::JSON::parse (req.body.toString());
                if (path == "/link/new" && body["permission"].toString() == "library.read")
                    return reply (R"({"link":{"ticket":"private-device","scan":"https://music.example/pair?user=demo","seconds":90,"pollEvery":2}})");
                if (path == "/link/check" && body["ticket"].toString() == "private-device")
                {
                    ++polls;
                    if (polls == 1) return reply (R"({"phase":"waiting"})");
                    if (polls == 2 && allowScan.wait (10000)) return reply (R"({"phase":"seen"})");
                    if (polls == 3 && allowToken.wait (10000))
                        return reply (R"({"phase":"ready","grant":{"access":"initial-access","renew":"fixture+renew","seconds":3600}})");
                }
                if (path == "/link/renew" && req.body.toString() == "renew=fixture%2Brenew")
                {
                    ++renewals;
                    return reply (R"({"grant":{"access":"renewed-access","renew":"next-renew"}})");
                }
            }
            if (req.method != "GET" || req.headers["Authorization"] != "Bearer renewed-access") return reply ("{}", 401);
            if (path == "/me/sets?size=50")
                return reply (R"({"sets":[{"key":"daily","title":"Daily selections","group":"Recommended"}],"after":"a&b"})");
            if (path == "/me/sets?size=50&after=a%26b")
                return reply (R"({"sets":[{"key":"mine","title":"Night walk","group":"Created"}]})");
            if (path == "/sets/daily/songs?size=50")
                return reply (R"({"key":"daily","title":"Daily selections","songs":[{"key":"t9","title":"Wake","artist":"Isla","album":"Sea","ms":91500}]})");
            return reply ("{}", 404);
        }
        if (req.method == "POST" && url == "https://library.example/v1/device/code")
            return reply (R"({"device_code":"fixture-device-001","user_code":"ABCD-EFGH",
                "verification_uri":"https://library.example/activate",
                "verification_uri_complete":"https://library.example/activate?code=ABCD-EFGH",
                "interval":1,"expires_in":300})");
        const juce::String token = nextAccount ? "fixture-account-token-002" : "fixture-account-token-001";
        if (req.method == "POST" && url == "https://library.example/v1/token")
        {
            tokenRequested.signal();
            if (! allowToken.wait (10000)) return reply ("{}", 408);
            return reply (R"({"token_type":"Bearer","expires_in":3600,"access_token":")" + token + R"("})");
        }
        if (req.method != "GET" || req.headers["Authorization"] != "Bearer " + token)
            return reply ("{}", 401);
        const auto path = url.upToFirstOccurrenceOf ("?", false, false);
        const auto first = ! url.contains ("cursor=");
        if (path == "https://library.example/v1/playlists")
        {
            if (holdDirectory.exchange (false))
            {
                directoryRequested.signal();
                if (! allowDirectory.wait (10000)) return reply ("{}", 408);
            }
            if (first)
                return reply (R"({"items":[{"id":"weekly","kind":"playlist","name":"Weekly","category":"Created"}],
                                   "nextCursor":"follows","total":2})");
            if (url.contains ("cursor=follows"))
                return reply (R"({"items":[{"id":"shared","kind":"playlist","name":"Shared","category":"Saved"}],
                                   "nextCursor":null,"total":2})");
        }
        if (path == "https://library.example/v1/playlists/weekly")
        {
            if (! first && ! url.contains ("cursor=last")) return reply ("{}", 400);
            const juce::String a = R"({"id":"01","title":"Ember","artists":["Solo"],"album":"Dawn","durationSeconds":90})";
            const juce::String b = R"({"id":"02","title":"Glow","artists":["Solo"],"album":"Dawn","durationSeconds":96})";
            const auto items = first ? (revised ? b : a) + "," + a : (revised ? a : b);
            return reply (R"({"id":"weekly","name":"Weekly","items":[)" + items
                          + R"(],"total":3,"nextCursor":)" + (first ? "\"last\"" : "null") + "}");
        }
        return reply ("{}", 404);
    }
};

inline std::shared_ptr<MusicAccountClient::Transport> transportFor (const std::shared_ptr<AccountService>& service)
{
    auto transport = std::make_shared<MusicAccountClient::Transport>();
    transport->request = [service] (const auto& req, const auto&) { return service->request (req); };
    transport->now = [service] { return service->now; };
    transport->waitUntil = [service] (juce::int64 deadline, const auto&) { service->now = deadline; };
    return transport;
}
}
