#include "MusicAccountClient.h"
#include "MusicAccountAdapter.h"
#include "SourceScriptResult.h"
#include "TrackSource.h"
#include <juce_cryptography/juce_cryptography.h>

namespace MusicAccountClient
{
namespace
{
using namespace juce;
constexpr auto reconnect = "Sign in to load your playlists.";
constexpr auto stopped = "Account request cancelled.";
constexpr auto expired = "Sign-in code expired. Start sign-in again.";
constexpr auto invalid = "The music service returned invalid account data.";
constexpr int maximumWaitSeconds = 900;

const MusicSourceAccount* settings (const ImportedMusicSource& source, const String& provider)
{
    const auto it = source.providers.find (provider);
    if (source.id.isEmpty() || source.digest.isEmpty() || it == source.providers.end()
        || it->second.account.usesWebsite() || ! it->second.hasValidAccount (source.protocol)) return nullptr;
    return &it->second.account;
}

String credentialKey (const ImportedMusicSource& source, const String& provider, const MusicSourceAccount& account)
{
    // An edited service URL must never receive an existing provider's token.
    Array<var> parts { source.id, source.digest, provider, account.serviceUrl, account.clientId, account.scope };
    if (account.adapted) parts.add ("adapter");
    if (! account.capabilities.isEmpty())
    {
        auto capabilities = account.capabilities;
        capabilities.sort (false);
        parts.add (var (capabilities));
    }
    const auto json = JSON::toString (var (parts), true);
    return "music-account:" + SHA256 (json.toRawUTF8(), json.getNumBytesAsUTF8()).toHexString();
}

String field (const var& value, const char* name, int maxLength = 8192)
{
    const auto& item = value[name];
    if (! item.isString()) return {};
    const auto s = item.toString();
    if (s.length() > maxLength || s.containsAnyOf ("\r\n\t")) return {};
    return s;
}

int seconds (const var& value, const char* name, int fallback)
{
    if (! value.hasProperty (name)) return fallback;
    const auto& n = value[name];
    if ((! n.isInt() && ! n.isInt64()) || int64 (n) <= 0 || int64 (n) > INT_MAX) return -1;
    return int (n);
}

String encode (const String& value) { return URL::addEscapeChars (value, true); }

SourceHttpRequest form (const MusicSourceAccount& account, const String& path, const String& parameters)
{
    SourceHttpRequest request;
    request.url = URL::createWithoutParsing (account.serviceUrl + path);
    request.method = "POST";
    request.headers.set ("Content-Type", "application/x-www-form-urlencoded");
    const auto body = "client_id=" + encode (account.clientId) + parameters;
    request.body.append (body.toRawUTF8(), body.getNumBytesAsUTF8());
    request.maxResponseBytes = 64 * 1024;
    return request;
}

bool decode (std::string_view data, const std::atomic_bool& cancelled, var& object)
{
    return sourceScriptResult::decode (data, { cancelled }, object).wasOk() && object.isObject();
}

Result exchange (SourceHttpRequest request, const Transport& transport, const std::atomic_bool& cancelled,
                 int& status, var& response, bool allowList = false, bool* temporarilyUnavailable = nullptr)
{
    if (cancelled.load()) return Result::fail (stopped);
    request.rejectRedirects = true;
    request.headers.set ("Accept", "application/json");
    const auto received = transport.request (request, cancelled);
    if (cancelled.load()) return Result::fail (stopped);
    status = received.status;
    if (received.error.isNotEmpty() || status <= 0 || (status >= 300 && status < 400))
    {
        if (temporarilyUnavailable)
            *temporarilyUnavailable = received.transportUnavailable && (status == 0 || status == 200);
        return Result::fail ("The music service could not be reached securely.");
    }
    if (status == 401 || status == 403) return Result::ok();
    if (status != 200 && status != 400)
    {
        if (temporarilyUnavailable)
            *temporarilyUnavailable = status == 408 || status == 429 || status == 500
                                   || status == 502 || status == 503 || status == 504;
        return Result::fail ("The music service returned HTTP " + String (status) + ".");
    }
    if (received.bytes.isEmpty()
        || sourceScriptResult::decode ({ static_cast<const char*> (received.bytes.getData()), received.bytes.getSize() },
                                       { cancelled }, response).failed()
        || (! response.isObject() && ! (allowList && response.isArray())))
        return Result::fail (invalid);
    return Result::ok();
}

bool validBearer (const String& token)
{
    const auto body = token.trimCharactersAtEnd ("=");
    return body.isNotEmpty() && body.containsOnly ("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~+/");
}

struct Grant
{
    String access, refresh, binding;
    int64 expiresAt = 0;

    Result read (const String& key, const SourceCredentials& credentials, const std::atomic_bool& cancelled)
    {
        String stored;
        var data;
        if (credentials.read (key, stored).failed() || ! decode ({ stored.toRawUTF8(), stored.getNumBytesAsUTF8() }, cancelled, data))
            return Result::fail (reconnect);
        access = field (data, "access_token");
        refresh = field (data, "refresh_token");
        binding = field (data, "binding", 32);
        expiresAt = int64 (data["expiresAt"]);
        if (! validBearer (access) || binding.length() != 32 || Uuid (binding).isNull()
            || Uuid (binding).toString() != binding || expiresAt < 0)
            return Result::fail (reconnect);
        return Result::ok();
    }

    Result save (const var& data, const String& key, const SourceCredentials& credentials, const std::atomic_bool& cancelled)
    {
        access = field (data, "access_token");
        if (data.hasProperty ("refresh_token"))
        {
            refresh = field (data, "refresh_token");
            if (refresh.isEmpty()) return Result::fail (invalid);
        }
        const auto lifetime = seconds (data, "expires_in", 0);
        if (lifetime < 0 || ! validBearer (access) || ! field (data, "token_type").equalsIgnoreCase ("Bearer"))
            return Result::fail (invalid);

        expiresAt = lifetime ? Time::currentTimeMillis() + int64 (lifetime) * 1000 : 0;
        const auto signingIn = binding.isEmpty();
        if (signingIn) binding = Uuid().toString();
        var saved (new DynamicObject);
        auto* fields = saved.getDynamicObject();
        fields->setProperty ("access_token", access);
        fields->setProperty ("refresh_token", refresh);
        fields->setProperty ("binding", binding);
        fields->setProperty ("expiresAt", expiresAt);
        if (cancelled.load()) return Result::fail (stopped);
        const auto encoded = JSON::toString (saved, true);
        // A refresh may have invalidated the previous token on the server.
        if (! signingIn) return credentials.write (key, encoded);

        String previous;
        const auto hadPrevious = credentials.read (key, previous).wasOk();
        if (cancelled.load()) return Result::fail (stopped);
        const auto written = credentials.write (key, encoded);
        if (written.failed() || ! cancelled.load()) return written;

        // Only repair our own interrupted write. A newer credential or an
        // independent deletion in Keychain takes priority.
        String current;
        if (credentials.read (key, current).wasOk() && current == encoded)
        {
            const auto rolledBack = hadPrevious ? credentials.write (key, previous) : credentials.remove (key);
            if (rolledBack.failed()) return rolledBack;
        }
        return Result::fail (stopped);
    }
};

bool sensitiveName (const String& name)
{
    const auto key = name.toLowerCase().removeCharacters ("_-");
    return key.endsWith ("token") || key.endsWith ("secret") || key.endsWith ("cookie")
        || key == "authorization" || key == "password" || key == "devicecode" || key == "apikey";
}

bool exposesSecret (const String& text, const String& secret)
{
    return secret.isNotEmpty() && (text.contains (secret)
        || (text.containsChar ('%') && URL::removeEscapeChars (text).contains (secret)));
}

// Account metadata can be persisted and passed to a separately installed playback extension.
bool privateData (const var& data, const Grant& grant)
{
    if (const auto* obj = data.getDynamicObject())
    {
        const auto& properties = obj->getProperties();
        for (int i = 0; i < properties.size(); ++i)
        {
            const auto name = properties.getName (i).toString();
            if (sensitiveName (name) || exposesSecret (name, grant.access) || exposesSecret (name, grant.refresh)
                || privateData (properties.getValueAt (i), grant))
                return true;
        }
    }
    else if (const auto* array = data.getArray())
    {
        for (const auto& item : *array) if (privateData (item, grant)) return true;
    }
    else if (data.isString())
    {
        const auto text = data.toString();
        if (exposesSecret (text, grant.access) || exposesSecret (text, grant.refresh)) return true;
        if (text.containsChar ('='))
            for (const auto& part : StringArray::fromTokens (text, "?&#;", {}))
                if (sensitiveName (URL::removeEscapeChars (part.upToFirstOccurrenceOf ("=", false, false)))) return true;
    }
    return false;
}
}

const Transport& systemTransport()
{
    static const Transport transport {
        [] (const SourceHttpRequest& request, const std::atomic_bool& cancelled)
        {
            return SourceHttp::request (request, &cancelled);
        },
        [] { return static_cast<int64> (Time::getMillisecondCounterHiRes()); },
        [] (int64 deadline, const std::atomic_bool& cancelled)
        {
            while (! cancelled.load())
            {
                const auto left = deadline - static_cast<int64> (Time::getMillisecondCounterHiRes());
                if (left <= 0) return;
                Thread::sleep (static_cast<int> (jmin<int64> (left, 50)));
            }
        }
    };
    return transport;
}

Result connect (const ImportedMusicSource& source, const String& provider, const SourceCredentials& credentials,
                const std::atomic_bool& cancelled, std::function<void(Prompt)> emit, const Transport& transport,
                const MusicSourceRuntime& runtime)
{
    const auto* account = settings (source, provider);
    if (! account || ! source.enabled || ! emit) return Result::fail ("Choose an enabled source with account access.");
    MusicAccountAdapter adapter (runtime, source, provider, cancelled);
    SourceHttpRequest start;
    if (account->adapted)
    {
        if (auto result = adapter.loadAuthorization(); result.failed()) return result;
        if (auto result = adapter.prepare ("start", {}, start); result.failed()) return result;
    }
    else
    {
        const auto scope = account->scope.isNotEmpty() ? "&scope=" + encode (account->scope) : String {};
        start = form (*account, "/device/code", scope);
    }
    int status = 0;
    var challenge;
    if (auto result = exchange (std::move (start), transport, cancelled, status, challenge);
        result.failed()) return result;
    if (status != 200) return Result::fail ("The music service declined sign-in.");
    if (account->adapted)
        if (auto result = adapter.unpack ("start", challenge); result.failed()) return result;
    const auto device = field (challenge, "device_code");
    const auto code = field (challenge, "user_code", 64);
    auto url = field (challenge, "verification_uri", 2048);
    const auto qr = challenge.hasProperty ("verification_uri_complete")
        ? field (challenge, "verification_uri_complete", 2048) : url;
    const auto origin = URL::createWithoutParsing (account->serviceUrl);
    const auto lifetime = jmin (maximumWaitSeconds, seconds (challenge, "expires_in", -1));
    int interval = seconds (challenge, "interval", 5);
    const bool qrOnly = account->adapted && ! challenge.hasProperty ("verification_uri")
                     && challenge.hasProperty ("verification_uri_complete");
    if (qrOnly) url = qr;
    if (device.isEmpty() || ((! account->adapted || challenge.hasProperty ("user_code")) && code.trim().isEmpty())
        || lifetime <= 0 || interval <= 0 || (! qrOnly && url.containsChar ('?'))
        || ! SourceHttp::sameOrigin (origin, URL::createWithoutParsing (url))
        || ! SourceHttp::sameOrigin (origin, URL::createWithoutParsing (qr))
        || exposesSecret (code, device) || exposesSecret (qr, device) || exposesSecret (url, device))
        return Result::fail ("The music service returned an invalid sign-in code or verification address.");

    const auto deadline = transport.now() + int64 (lifetime) * 1000;
    if (cancelled.load()) return Result::fail (stopped);
    SourceHttpRequest poll;
    if (account->adapted)
    {
        if (auto result = adapter.prepare ("poll", device, poll); result.failed()) return result;
    }
    else poll = form (*account, "/token", "&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code&device_code=" + encode (device));
    Prompt prompt { qr, code, lifetime, url };
    emit (prompt);
    while (! cancelled.load())
    {
        const auto next = transport.now() + int64 (interval) * 1000;
        transport.waitUntil (jmin (next, deadline), cancelled);
        if (cancelled.load()) return Result::fail (stopped);
        const auto remaining = deadline - transport.now();
        if (remaining <= 0) return Result::fail (expired);
        poll.timeoutMs = static_cast<int> (jmin<int64> (10000, remaining));
        var token;
        if (auto result = exchange (poll, transport, cancelled, status, token); result.failed()) return result;
        if (transport.now() >= deadline) return Result::fail (expired);
        if (account->adapted && (status == 200 || status == 400))
            if (auto result = adapter.unpack ("poll", token); result.failed()) return result;
        if (status == 200 && ! token.hasProperty ("error"))
            return Grant {}.save (token, credentialKey (source, provider, *account), credentials, cancelled);
        const auto error = field (token, "error");
        if (account->adapted && error == "scanned")
        {
            if (! prompt.scanned)
            {
                prompt.scanned = true;
                emit (prompt);
            }
        }
        else if (error == "slow_down") interval = jmin (maximumWaitSeconds, interval) + 5;
        else if (error == "expired_token") return Result::fail (expired);
        else if (error != "authorization_pending") return Result::fail ("Sign-in was not approved.");
    }
    return Result::fail (stopped);
}

Result disconnect (const ImportedMusicSource& source, const String& provider, const SourceCredentials& credentials)
{
    const auto* account = settings (source, provider);
    if (! account) return Result::fail ("No account configuration exists for this source.");
    return credentials.remove (credentialKey (source, provider, *account));
}

Result connected (const ImportedMusicSource& source, const String& provider, const SourceCredentials& credentials,
                  const std::atomic_bool& cancelled, String& binding)
{
    binding.clear();
    const auto* account = settings (source, provider);
    if (! account || ! source.enabled) return Result::fail ("Choose an enabled source with account access.");
    if (cancelled.load()) return Result::fail (stopped);
    Grant grant;
    if (auto result = grant.read (credentialKey (source, provider, *account), credentials, cancelled); result.failed())
        return result;
    if (cancelled.load()) return Result::fail (stopped);
    if (grant.refresh.isEmpty() && grant.expiresAt > 0 && grant.expiresAt <= Time::currentTimeMillis())
        return Result::fail (reconnect);
    binding = grant.binding;
    return Result::ok();
}

Result fetch (const ImportedMusicSource& source, const String& provider, const SourceCredentials& credentials,
              const String& playlistId, const String& cursor, const std::atomic_bool& cancelled,
              var& out, String& binding, const Transport& transport, const MusicSourceRuntime& runtime, const String& action,
              bool* temporarilyUnavailable)
{
    out = var {};
    if (temporarilyUnavailable) *temporarilyUnavailable = false;
    const auto* account = settings (source, provider);
    if (! account || ! source.enabled) return Result::fail ("Choose an enabled source with account access.");
    if (action.isNotEmpty()
        && (playlistId.isNotEmpty() || ! account->adapted || ! account->capabilities.contains (action)
            || (action != "account" && action != "liked" && action != "daily" && action != "recommendations")))
        return Result::fail ("This music source does not support the requested account view.");
    if ((playlistId.isNotEmpty() && (! TrackSource::isValidIdentifier (playlistId)
        || playlistId == "." || playlistId == ".." || playlistId.length() > 256)) || cursor.length() > 1024)
        return Result::fail ("Invalid account playlist or cursor.");
    if (cancelled.load()) return Result::fail (stopped);
    const auto key = credentialKey (source, provider, *account);
    Grant grant;
    if (auto result = grant.read (key, credentials, cancelled); result.failed()) return result;
    if (binding.isNotEmpty() && binding != grant.binding)
        return Result::fail ("The connected account changed. Open My Playlists again.");

    MusicAccountAdapter adapter (runtime, source, provider, cancelled);
    SourceHttpRequest request;
    if (account->adapted)
    {
        if (auto result = adapter.request (playlistId, cursor, request, action); result.failed()) return result;
    }
    else
    {
        auto endpoint = account->serviceUrl + "/playlists";
        if (playlistId.isNotEmpty()) endpoint += "/" + playlistId;
        endpoint += "?limit=50";
        if (cursor.isNotEmpty()) endpoint += "&cursor=" + encode (cursor);
        request.url = URL::createWithoutParsing (endpoint);
    }
    bool needsRefresh = grant.expiresAt > 0 && grant.expiresAt <= Time::currentTimeMillis();
    bool refreshed = false;
    for (;;)
    {
        int status = 0;
        if (needsRefresh)
        {
            if (refreshed || grant.refresh.isEmpty()) return Result::fail (reconnect);
            SourceHttpRequest refresh;
            if (account->adapted)
            {
                if (auto result = adapter.loadAuthorization(); result.failed()) return result;
                if (auto result = adapter.prepare ("refresh", grant.refresh, refresh); result.failed()) return result;
            }
            else refresh = form (*account, "/token", "&grant_type=refresh_token&refresh_token=" + encode (grant.refresh));
            var token;
            if (auto result = exchange (refresh, transport, cancelled, status, token); result.failed()) return result;
            if (status != 200) return Result::fail (reconnect);
            if (account->adapted)
            {
                if (auto result = adapter.unpack ("refresh", token); result.failed()) return result;
                if (token.hasProperty ("error")) return Result::fail (reconnect);
            }
            Grant current;
            if (current.read (key, credentials, cancelled).failed() || current.binding != grant.binding)
                return Result::fail (reconnect);
            if (auto result = grant.save (token, key, credentials, cancelled); result.failed()) return result;
            refreshed = true;
        }
        request.headers.set ("Authorization", "Bearer " + grant.access);
        var data;
        if (auto result = exchange (request, transport, cancelled, status, data, account->adapted, temporarilyUnavailable);
            result.failed()) return result;
        if (status == 401) { needsRefresh = true; continue; }
        if (status != 200) return Result::fail ("Account access was denied.");
        if (privateData (data, grant)) return Result::fail ("The service returned private credentials.");
        if (account->adapted)
        {
            if (auto result = adapter.map (data); result.failed()) return result;
            if (privateData (data, grant)) return Result::fail ("The extension returned private credentials.");
        }
        if (cancelled.load()) return Result::fail (stopped);
        binding = grant.binding;
        out = std::move (data);
        return Result::ok();
    }
}
}
