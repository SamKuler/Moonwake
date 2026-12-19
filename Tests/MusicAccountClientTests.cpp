#include "sources/MusicAccountClient.h"
#include "fixtures/LoopbackHttp.h"

namespace
{
using namespace MusicAccountClient;
using juce::Result;
using juce::String;

struct TestCredentials final : SourceCredentials
{
    mutable std::map<String, String> stored;
    mutable std::function<void()> duringNextWrite;
    Result read (const String& key, String& value) const override
    {
        if (! stored.contains (key)) return Result::fail ("Missing test credential");
        value = stored.at (key);
        return Result::ok();
    }
    Result write (const String& key, const String& value) const override
    {
        stored[key] = value;
        if (auto hook = std::exchange (duringNextWrite, {})) hook();
        return Result::ok();
    }
    Result remove (const String& key) const override
    {
        stored.erase (key);
        return Result::ok();
    }
};

constexpr auto challenge = R"({"device_code":"device+test","user_code":"ABCD-EFGH","expires_in":120,)"
                           R"("verification_uri":"https://accounts.example/verify",)"
                           R"("verification_uri_complete":"https://accounts.example/verify?code=ABCD-EFGH"})";
constexpr auto approved = R"({"token_type":"Bearer","access_token":"test-access","refresh_token":"test-refresh","expires_in":3600})";
constexpr auto directory = R"({"items":[{"id":"saved","name":"Saved","kind":"playlist"}],"nextCursor":null})";

struct DeviceFlow
{
    DeviceFlow()
    {
        source.enabled = true;
        source.id = "extension-1";
        source.digest = "revision-1";
        auto& provider = source.providers["example"];
        provider.actions = { "collections", "playlist" };
        provider.account = { "https://accounts.example/v1", "desktop", "playlists.read" };
    }

    void respond (int status, const String& body)
    {
        auto& response = answers.emplace_back();
        response.status = status;
        response.bytes.append (body.toRawUTF8(), body.getNumBytesAsUTF8());
    }

    Result login()
    {
        return MusicAccountClient::connect (source, "example", credentials, cancelled,
            [this] (Prompt p) { prompt = p; }, transport, runtime);
    }
    Result page (const String& id = {}, const String& cursor = {}, const String& action = {},
                 bool* temporarilyUnavailable = nullptr)
    {
        return fetch (source, "example", credentials, id, cursor, cancelled, data, binding, transport, runtime,
                      action, temporarilyUnavailable);
    }
    Result connection (String& current)
    {
        return MusicAccountClient::connected (source, "example", credentials, cancelled, current);
    }

    MusicSourceRuntime runtime { juce::File (MOONWAKE_RUNNER_PATH) };
    ImportedMusicSource source;
    TestCredentials credentials;
    Prompt prompt;
    String binding;
    juce::var data;
    std::atomic_bool cancelled { false };
    std::vector<SourceHttpResponse> answers;
    std::vector<SourceHttpRequest> requests;
    std::vector<juce::int64> timestamps;
    juce::int64 clock = 0;
    bool cancelDuringWait = false;
    Transport transport {
        [this] (const SourceHttpRequest& request, const std::atomic_bool&)
        {
            requests.push_back (request);
            timestamps.push_back (clock);
            if (requests.size() > answers.size()) return SourceHttpResponse {};
            return answers[requests.size() - 1];
        },
        [this] { return clock; },
        [this] (juce::int64 until, const std::atomic_bool&) { clock = until; if (cancelDuringWait) cancelled = true; }
    };
};

class MusicAccountClientTests final : public juce::UnitTest
{
public:
    MusicAccountClientTests() : UnitTest ("MusicAccountClient", "sources") {}
    void runTest() override
    {
        std::async (std::launch::async, [this] { adaptedAccounts(); accountActions(); }).get();
        beginTest ("Device approval respects the polling interval and persists slow_down for later requests");
        DeviceFlow flow;
        flow.respond (200, challenge);
        flow.respond (400, R"({"error":"slow_down"})");
        flow.respond (400, R"({"error":"authorization_pending"})");
        flow.respond (200, approved);
        const auto login = flow.login();
        expect (login.wasOk(), login.getErrorMessage());
        expect (flow.prompt.url == "https://accounts.example/verify?code=ABCD-EFGH"
                && flow.prompt.textUrl == "https://accounts.example/verify" && flow.prompt.code == "ABCD-EFGH");
        expect (flow.timestamps == std::vector<juce::int64> { 0, 5000, 15000, 25000 });
        if (flow.requests.size() != 4 || login.failed()) return;
        expect (flow.requests[0].url.toString (true) == "https://accounts.example/v1/device/code"
                && flow.requests[0].method == "POST");
        expect (flow.requests[1].body.toString().contains ("device_code=device%2Btest"));
        expect (flow.credentials.stored.size() == 1);
        String existing;
        expect (flow.connection (existing).wasOk() && ! existing.isEmpty());
        expect (flow.page ({}, {}, "daily").failed() && flow.requests.size() == 4);

        beginTest ("Account pages refresh once on 401, rotate tokens, retain the binding and encode cursors");
        flow.respond (200, directory);
        expect (flow.page().wasOk() && flow.data["items"][0]["id"].toString() == "saved");
        const auto original = flow.binding;
        expect (! juce::Uuid (original).isNull());
        expect (original == existing);
        flow.respond (401, "{}");
        flow.respond (200, R"({"token_type":"Bearer","access_token":"new-access","refresh_token":"new-refresh"})");
        flow.respond (200, R"({"id":"saved","name":"Saved","items":[],"nextCursor":null})");
        expect (flow.page ("saved", "x&y=2").wasOk() && flow.binding == original && flow.data["id"].toString() == "saved");
        if (flow.requests.size() != 8) return;
        expect (flow.requests[4].headers["Authorization"] == "Bearer test-access");
        expect (flow.requests[6].body.toString().contains ("refresh_token=test-refresh"));
        expect (flow.requests[7].headers["Authorization"] == "Bearer new-access");
        expect (flow.requests[7].url.toString (true) == "https://accounts.example/v1/playlists/saved?limit=50&cursor=x%26y%3D2");
        for (const auto& request : flow.requests)
            expect (request.rejectRedirects && ! request.allowInsecureHttp);

        beginTest ("Unsafe IDs and mismatched origins, revisions or client IDs never send an account request");
        for (const auto* id : { "..", ".", "x?admin", "a/b" }) expect (flow.page (id).failed());
        const auto source = flow.source;
        flow.source.providers["example"].account.serviceUrl = "https://other.example";
        expect (flow.page().failed());
        flow.source = source;
        flow.source.providers["example"].account.clientId = "new-client";
        expect (flow.page().failed());
        flow.source = source;
        flow.source.digest = "revision-2";
        expect (flow.page().failed());
        flow.source = source;
        expect (flow.requests.size() == 8);

        beginTest ("Credentials echoed by a service cannot enter catalogue metadata or diagnostics");
        for (const auto* invalid : { R"({"items":[{"name":"new-access"}]})",
                                     R"({"items":[{"publicMusicInfo":{"new-refresh":1}}]})",
                                     R"({"items":[{"publicMusicInfo":{"headers":{"Set-Cookie":"other"}}}]})",
                                     R"({"items":[{"publicMusicInfo":{"access_token":"different"}}]})",
                                     R"({"items":[{"artworkUrl":"https://accounts.example/cover?key=new%2Drefresh"}]})",
                                     R"({"items":[{"externalUrl":"https://accounts.example/song?token=example"}]})" })
        {
            flow.respond (200, invalid);
            const auto result = flow.page();
            expect (result.failed() && ! result.getErrorMessage().contains ("new-access") && flow.data.isVoid());
        }

        beginTest ("Reconnect replaces the binding and disconnect discards local access");
        flow.respond (200, challenge);
        flow.respond (200, approved);
        expect (flow.login().wasOk());
        const auto requestCount = flow.requests.size();
        expect (flow.page().failed() && flow.requests.size() == requestCount);
        flow.binding.clear();
        flow.respond (200, directory);
        expect (flow.page().wasOk() && flow.binding != original);
        flow.source.enabled = false;
        expect (MusicAccountClient::disconnect (flow.source, "example", flow.credentials).wasOk());
        expect (flow.credentials.stored.empty());

        beginTest ("Both verification URLs must use the trusted HTTPS origin");
        for (const auto* invalid : { "https://another.example/verify", "http://accounts.example/verify",
                                     "https://accounts.example:8443/verify", "https://user@accounts.example/verify" })
        {
            DeviceFlow rejected;
            rejected.respond (200, String (challenge).replace ("https://accounts.example/verify?", String (invalid) + "?"));
            expect (rejected.login().failed() && rejected.prompt.url.isEmpty() && rejected.requests.size() == 1);
        }
        DeviceFlow privateCode;
        privateCode.respond (200, String (challenge).replace ("code=ABCD-EFGH", "code=device%2Btest"));
        expect (privateCode.login().failed() && privateCode.prompt.url.isEmpty());
        DeviceFlow manual;
        manual.respond (200, R"({"device_code":"manual-challenge","user_code":"READ-ONLY","verification_uri":"https://accounts.example/verify","expires_in":60,"interval":3})");
        manual.respond (200, approved);
        expect (manual.login().wasOk() && manual.prompt.url == manual.prompt.textUrl
                && manual.timestamps == std::vector<juce::int64> { 0, 3000 });

        beginTest ("Expiry, denial and cancellation stop polling and preserve empty credential storage");
        for (const auto* failure : { "expired_token", "access_denied", "other" })
        {
            DeviceFlow denied;
            denied.respond (200, challenge);
            denied.respond (400, "{\"error\":\"" + String (failure) + "\"}");
            expect (denied.login().failed() && denied.requests.size() == 2 && denied.credentials.stored.empty());
        }
        DeviceFlow expired;
        expired.respond (200, String (challenge).replace ("120", "2"));
        expect (expired.login().failed() && expired.requests.size() == 1 && expired.credentials.stored.empty());
        DeviceFlow cancelled;
        cancelled.respond (200, challenge);
        cancelled.cancelDuringWait = true;
        expect (cancelled.login().failed() && cancelled.requests.size() == 1 && cancelled.credentials.stored.empty());

        beginTest ("Cancelling during a credential write rolls back only the interrupted sign-in");
        DeviceFlow interrupted;
        interrupted.respond (200, challenge);
        interrupted.respond (200, approved);
        interrupted.credentials.duringNextWrite = [&] { interrupted.cancelled = true; };
        expect (interrupted.login().failed() && interrupted.credentials.stored.empty());
        for (const bool revoke : { false, true })
        {
            DeviceFlow reconnect;
            reconnect.respond (200, challenge);
            reconnect.respond (200, approved);
            expect (reconnect.login().wasOk());
            const auto previous = reconnect.credentials.stored;
            reconnect.respond (200, challenge);
            reconnect.respond (200, R"({"token_type":"Bearer","access_token":"replacement"})");
            reconnect.credentials.duringNextWrite = [&]
            {
                reconnect.cancelled = true;
                if (revoke) reconnect.credentials.stored.clear();
            };
            expect (reconnect.login().failed());
            expect (revoke ? reconnect.credentials.stored.empty() : reconnect.credentials.stored == previous);
        }

        beginTest ("A cancelled page retains an already rotated refresh grant");
        DeviceFlow rotating;
        rotating.respond (200, challenge);
        rotating.respond (200, approved);
        expect (rotating.login().wasOk());
        rotating.respond (401, "{}");
        rotating.respond (200, R"({"token_type":"Bearer","access_token":"rotated-access","refresh_token":"rotated-refresh"})");
        rotating.credentials.duringNextWrite = [&] { rotating.cancelled = true; };
        expect (rotating.page().failed() && rotating.data.isVoid());
        rotating.cancelled = false;
        rotating.respond (200, directory);
        expect (rotating.page().wasOk() && rotating.requests.back().headers["Authorization"] == "Bearer rotated-access");

        beginTest ("Local status keeps an expired grant eligible for refresh without contacting the service");
        for (const bool renewable : { false, true })
        {
            DeviceFlow cached;
            cached.respond (200, challenge);
            cached.respond (200, approved);
            expect (cached.login().wasOk());
            if (cached.credentials.stored.empty()) return;
            auto& saved = cached.credentials.stored.begin()->second;
            auto grant = juce::JSON::parse (saved);
            if (! grant.isObject()) { expect (false); return; }
            grant.getDynamicObject()->setProperty ("expiresAt", 1);
            if (! renewable) grant.getDynamicObject()->removeProperty ("refresh_token");
            saved = juce::JSON::toString (grant, true);
            String id = "stale";
            expect (cached.connection (id).wasOk() == renewable && id.isNotEmpty() == renewable);
            expect (cached.requests.size() == 2);
            if (renewable)
            {
                cached.respond (200, R"({"token_type":"Bearer","access_token":"replacement"})");
                cached.respond (200, directory);
                expect (cached.page().wasOk() && cached.binding == id
                        && cached.requests.back().headers["Authorization"] == "Bearer replacement");
            }
            else expect (cached.page().failed() && cached.requests.size() == 2);
            cached.cancelled = true;
            expect (cached.connection (id).failed() && id.isEmpty());
        }

        beginTest ("An interrupted directory load permits retry only for network or temporary service failures");
        DeviceFlow retry;
        const auto failedDirectory = [&] (bool temporary)
        {
            bool unavailable = ! temporary;
            const auto result = retry.page ({}, {}, {}, &unavailable);
            expect (result.failed() && unavailable == temporary && retry.data.isVoid());
        };
        failedDirectory (false);
        expect (retry.requests.empty());
        retry.respond (200, challenge);
        retry.respond (200, approved);
        expect (retry.login().wasOk());
        retry.respond (0, {});
        retry.answers.back().error = "No connection";
        retry.answers.back().transportUnavailable = true;
        failedDirectory (true);
        retry.respond (0, {});
        retry.answers.back().error = "Rejected connection";
        failedDirectory (false);
        for (const int status : { 408, 429, 500, 502, 503, 504 })
        {
            retry.respond (status, {});
            failedDirectory (true);
        }
        for (const int status : { 200, 302, 400, 403, 404, 501 })
        {
            retry.respond (status, "invalid");
            failedDirectory (false);
        }
        retry.respond (401, {});
        retry.respond (503, {});
        failedDirectory (false);
        retry.respond (200, directory);
        bool unavailable = true;
        expect (retry.page ({}, {}, {}, &unavailable).wasOk() && ! unavailable);
        const auto attempts = retry.requests.size();
        retry.binding = juce::Uuid().toString();
        failedDirectory (false);
        retry.binding.clear();
        retry.cancelled = true;
        failedDirectory (false);
        expect (retry.requests.size() == attempts);

        beginTest ("The native transport distinguishes timeouts from rejected redirects");
        {
            LoopbackHttp stalled ([] (juce::StreamingSocket&) { juce::Thread::sleep (250); });
            SourceHttpRequest request;
            request.url = juce::URL::createWithoutParsing (stalled.address());
            request.timeoutMs = 100;
            const auto result = SourceHttp::request (request);
            expect (result.error.isNotEmpty() && result.transportUnavailable);
        }
        beginTest ("Redirect refusal stops both HTTP transports before requesting a second resource");
        for (const bool curl : { true, false })
        {
            LoopbackHttp next (LoopbackHttp::reply ("200 OK", "unexpected"));
            LoopbackHttp redirect (LoopbackHttp::reply ("307 Temporary Redirect", {}, "Location: " + next.address() + "/new\r\n"));
            SourceHttpRequest request;
            request.url = juce::URL::createWithoutParsing (redirect.address());
            request.allowInsecureHttp = curl;
            request.rejectRedirects = true;
            const auto result = SourceHttp::request (request);
            expect (result.error.isNotEmpty() && ! result.transportUnavailable && redirect.waitForRequest().isNotEmpty());
        }
    }

private:
    void accountActions()
    {
        beginTest ("Personal views require a local grant and cannot be reached through the public script handler");
        DeviceFlow flow;
        juce::TemporaryFile file (".js");
        const String script = R"JS(
            const adapter = {
                authorization: {
                    start: {path:'/start'}, poll: {path:'/poll',secretField:'device'},
                    refresh: {path:'/refresh',secretField:'renew'}
                },
                request(params) {
                    if (Object.keys(params).some(k => !['action','input','cursor','limit'].includes(k))) throw Error();
                    const { action, input, cursor, limit } = params
                    if (action === 'playlist') return '/item/' + input
                    if (input !== undefined) throw Error()
                    return '/view/' + action + '?count=' + limit + (cursor ? '&next=' + encodeURIComponent(cursor) : '')
                },
                map(params) {
                    if (Object.keys(params).some(k => !['action','input','cursor','limit','data'].includes(k))) throw Error();
                    const {action, input, data} = params
                    if (data.testSecret) return {access_token:'private'}
                    if (action === 'account') return {id:data.key, name:data.label}
                    return {items:[{id:input || data.key,name:action}],nextCursor:data.after || null}
                }
            }
            moonwake.register({
                name:'Account views',providers:[{id:'example',name:'Gallery',actions:['collections','playlist'],
                    account:{serviceUrl:'https://accounts.example/v1',
                        capabilities:['login','account','playlists','liked','daily','recommendations','logout'], adapter}
                }]
            },async () => ({publicOnly:true}))
        )JS";
        const auto install = [&] (const String& code)
        {
            if (! file.getFile().replaceWithText (code)) return false;
            auto result = flow.runtime.inspect (file.getFile(), flow.cancelled);
            if (result.status.failed()) return false;
            flow.source = std::move (result.value);
            flow.source.id = "account-client-test";
            flow.source.enabled = true;
            return true;
        };
        if (! install (script)) { expect (false, "Account fixture could not be installed"); return; }
        String binding = "stale";
        expect (flow.connection (binding).failed() && binding.isEmpty());
        expect (flow.page ({}, {}, "account").failed() && flow.requests.empty());
        for (const auto* action : { "$account", "login", "account", "playlists", "liked", "daily", "recommendations", "logout" })
            expect (flow.runtime.invoke (flow.source, "example", action, juce::var (new juce::DynamicObject), flow.cancelled).status.failed());
        flow.respond (200, challenge);
        flow.respond (200, approved);
        const auto login = flow.login();
        expect (login.wasOk(), login.getErrorMessage());
        if (login.failed()) return;
        expect (flow.connection (binding).wasOk() && ! binding.isEmpty() && flow.requests.size() == 2);

        beginTest ("Declared views use the same account but keep distinct request, map and pagination parameters");
        flow.respond (200, R"({"key":"u1","label":"Listener"})");
        expect (flow.page ({}, {}, "account").wasOk() && flow.binding == binding
                && flow.data["id"].toString() == "u1" && flow.data["name"].toString() == "Listener");
        for (const String action : { "playlists", "liked", "daily", "recommendations" })
        {
            flow.respond (200, R"({"key":"s1","after":"next"})");
            const auto page = flow.page ({}, "one & two", action == "playlists" ? String {} : action);
            expect (page.wasOk(), page.getErrorMessage());
            if (page.failed()) return;
            const auto& request = flow.requests.back();
            expect (request.method == "GET" && request.rejectRedirects && request.headers["Authorization"] == "Bearer test-access");
            expect (request.url.toString (true) == "https://accounts.example/v1/view/" + action + "?count=50&next=one%20%26%20two");
            expect (flow.binding == binding && flow.data["items"][0]["name"].toString() == action
                    && flow.data["nextCursor"].toString() == "next");
        }
        flow.respond (200, "{}");
        expect (flow.page ("item1").wasOk() && flow.data["items"][0]["name"].toString() == "playlist"
                && flow.requests.back().url.toString (true) == "https://accounts.example/v1/item/item1");

        beginTest ("Account requests reject undeclared views, mixed playlist parameters, website sessions and stale bindings");
        const auto before = flow.requests.size();
        for (const auto* action : { "login", "logout", "playlist", "collections", "playlists", "profile" })
            expect (flow.page ({}, {}, action).failed() && flow.data.isVoid());
        expect (flow.page ("item1", {}, "daily").failed());
        flow.binding = juce::Uuid().toString();
        expect (flow.page ({}, {}, "liked").failed());
        flow.binding = binding;
        const auto source = flow.source;
        flow.source.providers["example"].account.website.page = "/login";
        String current;
        expect (flow.connection (current).failed() && flow.page ({}, {}, "account").failed());
        flow.source = source;
        flow.source.providers["example"].account.capabilities.removeString ("recommendations");
        expect (flow.connection (current).failed() && flow.page ({}, {}, "recommendations").failed());
        flow.source = source;
        flow.source.providers["example"].account.capabilities.sort (false);
        expect (flow.connection (current).wasOk() && binding == current && flow.requests.size() == before);

        beginTest ("A refresh for a personal view keeps its binding, and mapped data cannot carry credentials");
        flow.respond (401, "{}");
        flow.respond (200, R"({"access_token":"renewed-access","refresh_token":"renewed-refresh"})");
        flow.respond (200, R"({"key":"song"})");
        expect (flow.page ({}, {}, "liked").wasOk() && flow.binding == binding
                && flow.requests.back().headers["Authorization"] == "Bearer renewed-access");
        flow.respond (200, R"({"key":"hidden","nested":{"value":"renewed-refresh"}})");
        expect (flow.page ({}, {}, "daily").failed() && flow.data.isVoid());
        flow.respond (200, R"({"testSecret":true})");
        expect (flow.page ({}, {}, "account").failed() && flow.data.isVoid());
        const auto requests = flow.requests.size();
        expect (MusicAccountClient::disconnect (flow.source, "example", flow.credentials).wasOk());
        expect (flow.connection (current).failed() && current.isEmpty() && flow.requests.size() == requests);

        beginTest ("A signed-in adapter with playlist-only capabilities cannot fetch other personal views");
        if (! install (script.replace ("'liked','daily','recommendations',", "")))
        {
            expect (false, "Reduced capability fixture could not be installed");
            return;
        }
        flow.respond (200, challenge);
        flow.respond (200, approved);
        expect (flow.login().wasOk());
        flow.binding.clear();
        const auto count = flow.requests.size();
        expect (flow.page ({}, {}, "liked").failed() && flow.requests.size() == count);
    }

    void adaptedAccounts()
    {
        beginTest ("An adapter cannot redirect verification or mistake denial, expiry or unknown states for approval");
        DeviceFlow flow;
        const auto example = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("docs/examples/MoonwakeAccount.js");
        juce::TemporaryFile file (".js");
        auto script = example.loadFileAsString().replace ("id: 'harbour'", "id: 'example'");
        const auto install = [&] (const String& code)
        {
            if (! file.getFile().replaceWithText (code)) return false;
            auto inspected = flow.runtime.inspect (file.getFile(), flow.cancelled);
            flow.source = std::move (inspected.value);
            flow.source.enabled = true;
            flow.source.id = "local";
            return inspected.status.wasOk();
        };
        const bool inspected = install (script);
        expect (inspected);
        if (! inspected) return;
        const String link = R"({"link":{"ticket":"device-only","scan":"https://music.example/pair?code=abc","seconds":60,"pollEvery":2}})";
        flow.respond (200, link.replace ("music.example", "another.example"));
        expect (flow.login().failed() && flow.prompt.url.isEmpty() && flow.requests.size() == 1);
        for (const auto* phase : { "declined", "timeout", "unknown" })
        {
            flow.respond (200, link);
            flow.respond (200, String (R"({"phase":")") + phase + R"(","grant":{"access":"unused"}})");
            expect (flow.login().failed() && flow.credentials.stored.empty());
        }
        flow.respond (200, link);
        flow.respond (200, R"({"phase":"seen"})");
        flow.respond (200, R"({"phase":"seen"})");
        flow.respond (200, R"({"phase":"ready","grant":{"access":"accepted-access"}})");
        int prompts = 0;
        const auto start = flow.clock;
        const auto login = MusicAccountClient::connect (flow.source, "example", flow.credentials, flow.cancelled,
            [&] (Prompt p) { expect (p.scanned == (prompts > 0)); ++prompts; }, flow.transport, flow.runtime);
        expect (login.wasOk() && prompts == 2 && flow.clock - start == 6000, login.getErrorMessage());
        if (login.failed()) return;

        beginTest ("Private fields are rejected before mapping, and a replaced script cannot use the old grant");
        flow.respond (200, R"({"sets":[],"hidden":"accepted-access"})");
        expect (flow.page().failed() && flow.data.isVoid());
        flow.respond (200, R"({"sets":[]})");
        expect (flow.page().wasOk() && flow.data["items"].isArray());
        const auto requestCount = flow.requests.size();
        expect (file.getFile().appendText ("\n// changed"));
        expect (flow.page().failed() && flow.requests.size() == requestCount);
        flow.binding.clear();
        expect (install (script + "\n// changed"));
        expect (flow.page().failed() && flow.requests.size() == requestCount);

        beginTest ("Invalid request destinations are rejected before sending authorisation, even with public HTTP enabled");
        expect (install (script.replace ("'/me/sets'", "'//other.example/private'")));
        flow.source.allowInsecureHttp = true;
        flow.respond (200, link);
        flow.respond (200, R"({"phase":"ready","grant":{"access":"accepted-access"}})");
        expect (flow.login().wasOk());
        const auto before = flow.requests.size();
        expect (flow.page().failed() && flow.requests.size() == before);
        expect (! install (script.replace ("'/link/check'", "'https://another.example/check'")));
    }
};

MusicAccountClientTests musicAccountClientTests;
}
