#include "MusicAccountAdapter.h"

namespace
{
using namespace juce;

Result invalid() { return Result::fail (String::fromUTF8 ("Invalid account adapter. Check the extension’s sign-in settings.")); }

bool endpoint (const MusicSourceAccount& account, const var& path, URL& url)
{
    if (! path.isString()) return false;
    const auto text = path.toString();
    if (! text.startsWithChar ('/') || text.startsWith ("//") || text.length() > 4096) return false;
    const auto route = text.upToFirstOccurrenceOf ("?", false, false);
    for (const auto& part : StringArray::fromTokens (route.substring (1), "/", {}))
        if (part == "." || part == ".." || part.containsChar ('%')) return false;
    url = URL::createWithoutParsing (account.serviceUrl + text);
    return SourceHttp::sameOrigin (URL::createWithoutParsing (account.serviceUrl), url);
}

var selectField (const var& data, const var& fields, const char* name)
{
    if (! fields.hasProperty (name)) return data[name];
    const auto path = fields[name].toString();
    if (path.isEmpty() || path.length() > 256) return {};
    var value = data;
    for (const auto& key : StringArray::fromTokens (path, ".", {}))
    {
        if (! value.isObject() || key.isEmpty()) return {};
        value = value.getProperty (Identifier (key), {});
    }
    return value;
}
}

MusicAccountAdapter::MusicAccountAdapter (const MusicSourceRuntime& runner, const ImportedMusicSource& installed,
                                          const String& id, const std::atomic_bool& flag)
    : runtime (runner), source (installed), provider (id), cancelled (flag), account (installed.providers.at (id).account) {}

Result MusicAccountAdapter::loadAuthorization()
{
    var params (new DynamicObject);
    params.getDynamicObject()->setProperty ("step", "authorization");
    auto job = runtime.accountAdapter (source, provider, params, cancelled);
    if (job.status.failed()) return job.status;
    authorization = std::move (job.value);
    if (! authorization.isObject() || JSON::toString (authorization, true).getNumBytesAsUTF8() > 65536) return invalid();
    for (const auto* step : { "start", "poll", "refresh" })
    {
        if (String (step) == "refresh" && ! authorization.hasProperty (step)) continue;
        const auto& spec = authorization[step];
        URL url;
        if (! spec.isObject() || ! endpoint (account, spec["path"], url)
            || (spec.hasProperty ("json") && spec.hasProperty ("form"))
            || (spec.hasProperty ("fields") && ! spec["fields"].isObject())
            || (spec.hasProperty ("states") && ! spec["states"].isObject())) return invalid();
    }
    return Result::ok();
}

Result MusicAccountAdapter::prepare (const char* step, const String& secret, SourceHttpRequest& req) const
{
    const auto& spec = authorization[step];
    if (! spec.isObject()) return Result::fail ("Sign in again to refresh your playlists.");
    if (! endpoint (account, spec["path"], req.url)) return invalid();
    req.method = "POST";
    req.maxResponseBytes = 64 * 1024;
    const bool json = spec.hasProperty ("json");
    auto body = spec.getProperty (json ? "json" : "form", var (new DynamicObject)).clone();
    auto* object = body.getDynamicObject();
    if (! object) return invalid();
    if (secret.isNotEmpty())
    {
        const auto key = spec["secretField"].toString();
        if (key.isEmpty() || key.length() > 128 || ! key.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")
            || body.hasProperty (Identifier (key))) return invalid();
        object->setProperty (Identifier (key), secret);
    }
    String encoded;
    if (json)
    {
        req.headers.set ("Content-Type", "application/json");
        encoded = JSON::toString (body, true);
    }
    else
    {
        req.headers.set ("Content-Type", "application/x-www-form-urlencoded");
        const auto& properties = object->getProperties();
        for (int i = 0; i < properties.size(); ++i)
        {
            const auto& value = properties.getValueAt (i);
            if (! value.isString()) return invalid();
            if (i > 0) encoded += "&";
            encoded += URL::addEscapeChars (properties.getName (i).toString(), true)
                     + "=" + URL::addEscapeChars (value.toString(), true);
        }
    }
    req.body.append (encoded.toRawUTF8(), encoded.getNumBytesAsUTF8());
    return Result::ok();
}

Result MusicAccountAdapter::unpack (const char* step, var& data) const
{
    const auto& spec = authorization[step];
    const auto& fields = spec["fields"];
    var result (new DynamicObject);
    auto* values = result.getDynamicObject();
    const auto copy = [&] (const char* key)
    {
        const auto value = selectField (data, fields, key);
        if (! value.isVoid()) values->setProperty (key, value);
    };
    if (String (step) == "start")
    {
        for (const auto* key : { "device_code", "user_code", "verification_uri", "verification_uri_complete", "interval", "expires_in" })
            copy (key);
    }
    else
    {
        for (const auto* key : { "access_token", "refresh_token", "token_type", "expires_in", "error" }) copy (key);
        if (! result.hasProperty ("token_type")) values->setProperty ("token_type", "Bearer");
        if (spec.hasProperty ("states"))
        {
            const auto state = selectField (data, fields, "status").toString();
            if (state.isEmpty() || state.length() > 128) return invalid();
            const auto mapped = spec["states"][Identifier (state)].toString();
            if (mapped.isEmpty()) return Result::fail ("The service returned an unknown sign-in status.");
            if (mapped != "approved") values->setProperty ("error", mapped);
        }
    }
    data = std::move (result);
    return Result::ok();
}

Result MusicAccountAdapter::request (const String& playlistId, const String& cursor, SourceHttpRequest& request,
                                     const String& action)
{
    query = var (new DynamicObject);
    auto* params = query.getDynamicObject();
    params->setProperty ("step", "request");
    const auto list = account.capabilities.isEmpty() ? "collections" : "playlists";
    params->setProperty ("action", action.isNotEmpty() ? action : String (playlistId.isEmpty() ? list : "playlist"));
    params->setProperty ("limit", 50);
    if (playlistId.isNotEmpty()) params->setProperty ("input", playlistId);
    if (cursor.isNotEmpty()) params->setProperty ("cursor", cursor);
    const auto job = runtime.accountAdapter (source, provider, query, cancelled);
    if (job.status.failed()) return job.status;
    if (! endpoint (account, job.value, request.url))
        return Result::fail ("The extension returned an invalid account request path.");
    return Result::ok();
}

Result MusicAccountAdapter::map (var& page) const
{
    auto params = query.clone();
    params.getDynamicObject()->setProperty ("step", "map");
    params.getDynamicObject()->setProperty ("data", page);
    auto job = runtime.accountAdapter (source, provider, params, cancelled);
    if (job.status.failed()) return job.status;
    if (! job.value.isObject()) return Result::fail ("The extension returned invalid account data.");
    page = std::move (job.value);
    return Result::ok();
}
