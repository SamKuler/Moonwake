#include "UpdateService.h"
#include "i18n/TranslationManager.h"
#include "platform/StrictUtf8.h"
#include "sources/SourceHttp.h"
#include <regex>
#include <utility>

namespace
{
struct Version { std::array<std::string, 3> core; std::vector<std::string> pre; };
bool numeric (const std::string& s) { return s.find_first_not_of ("0123456789") == s.npos; }
int lexical (const std::string& a, const std::string& b) { return a < b ? -1 : a > b ? 1 : 0; }
int number (const std::string& a, const std::string& b)
{
    if (a.size() == b.size()) return lexical (a, b);
    return a.size() < b.size() ? -1 : 1;
}
std::optional<Version> parse (const juce::String& value)
{
    if (value.getNumBytesAsUTF8() > 255) return {};
    static const std::regex pattern (R"(^v?(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?$)");
    auto s = value.toStdString();
    std::smatch m;
    if (! std::regex_match (s, m, pattern)) return {};
    Version v {{m[1], m[2], m[3]}, {}};
    for (auto id : juce::StringArray::fromTokens (juce::String (m[4].str()), ".", ""))
    {
        if (id.isEmpty()) continue;
        auto part = id.toStdString();
        if (numeric (part) && part.size() > 1 && part.front() == '0') return {};
        v.pre.push_back (part);
    }
    return v;
}

int compare (const Version& x, const Version& y)
{
    for (size_t i = 0; i < 3; ++i)
        if (auto n = number (x.core[i], y.core[i]); n != 0) return n;
    if (x.pre.empty() != y.pre.empty()) return x.pre.empty() ? 1 : -1;
    for (size_t i = 0; i < std::min (x.pre.size(), y.pre.size()); ++i)
    {
        const auto& p = x.pre[i];
        const auto& q = y.pre[i];
        if (numeric (p) != numeric (q)) return numeric (p) ? -1 : 1;
        if (int n = numeric (p) ? number (p, q) : lexical (p, q); n != 0) return n;
    }
    return x.pre.size() < y.pre.size() ? -1 : x.pre.size() > y.pre.size() ? 1 : 0;
}

constexpr auto feed = "https://api.github.com/repos/SamKuler/Moonwake/releases?per_page=100";
constexpr int timeoutMs = 8000;
constexpr int maxFeedBytes = 4 * 1024 * 1024;

juce::String releaseLink (const juce::var& link, const juce::String& path)
{
    const auto expected = "https://github.com/SamKuler/Moonwake/releases/" + path;
    const auto url = link.toString();
    if (url == expected || url == expected.replace ("+", "%2B")) return url;
    return {};
}

#if JUCE_MAC
juce::String installerUrl (const juce::var& release, const juce::String& tag)
{
    const auto* assets = release["assets"].getArray();
    if (assets == nullptr) return {};
    const auto version = tag.startsWithChar ('v') ? tag.substring (1) : tag;
    // package-macos.sh uses the numeric CFBundleShortVersionString even for a preview tag.
    const auto bundleVersion = version.upToFirstOccurrenceOf ("-", false, false)
                                      .upToFirstOccurrenceOf ("+", false, false);
    for (const auto& asset : *assets)
    {
        const auto name = asset["name"].toString();
        if (name != "Moonwake-" + version + "-macOS.dmg" && name != "Moonwake-" + bundleVersion + "-macOS.dmg") continue;
        if (asset.hasProperty ("state") && asset["state"].toString() != "uploaded") continue;
        auto url = releaseLink (asset["browser_download_url"], "download/" + tag + "/" + name);
        if (url.isNotEmpty()) return url;
    }
    return {};
}
#endif
}

UpdateService::Response UpdateService::fetch()
{
   #if JUCE_MAC
    SourceHttpRequest request;
    request.url = juce::URL (feed);
    request.headers.set ("Accept", "application/vnd.github+json");
    request.headers.set ("User-Agent", "Moonwake");
    request.timeoutMs = timeoutMs;
    request.maxResponseBytes = maxFeedBytes;
    const auto response = SourceHttp::request (request, &cancelled);
    if (response.error.isNotEmpty() || response.status != 200
        || ! SourceHttp::sameOrigin (request.url, response.representationUrl)) return {};
    const auto& bytes = response.bytes;
   #else
    stream->withConnectionTimeout (timeoutMs).withNumRedirectsToFollow (0)
        .withExtraHeaders ("Accept: application/vnd.github+json\r\nUser-Agent: Moonwake\r\n");
    if (! stream->connect (nullptr) || stream->getStatusCode() != 200) return {};
    juce::MemoryBlock bytes;
    if (stream->readIntoMemoryBlock (bytes, maxFeedBytes + 1) > maxFeedBytes || stream->isError()) return {};
   #endif
    const auto* data = static_cast<const char*> (bytes.getData());
    if (bytes.isEmpty() || ! moonwake::isStrictUtf8 ({ data, bytes.getSize() })) return {};
    return {200, juce::String::fromUTF8 (data, static_cast<int> (bytes.getSize()))};
}
std::optional<int> UpdateService::compareVersions (juce::String a, juce::String b)
{
    const auto x = parse (a), y = parse (b);
    if (! x || ! y) return {};
    return compare (*x, *y);
}
UpdateService::Result UpdateService::evaluate (const juce::String& installed, const Response& response)
{
    if (response.status != 200) return {Status::network};
    auto releases = juce::JSON::parse (response.json);
    auto local = parse (installed);
    if (! releases.isArray() || ! local) return {Status::network};
    Result result {Status::unpublished};
    std::optional<Version> selected;
    for (const auto& release : *releases.getArray())
    {
        auto tag = release["tag_name"].toString();
        auto version = parse (tag);
        if (! version || static_cast<bool> (release["draft"])) continue;
        if (local->pre.empty() && (! version->pre.empty() || static_cast<bool> (release["prerelease"]))) continue;
        Result candidate {Status::current, tag, release["body"].toString()};
        candidate.releaseUrl = releaseLink (release["html_url"], "tag/" + tag);
        if (compare (*version, *local) > 0)
        {
           #if JUCE_MAC
            candidate.assetUrl = installerUrl (release, tag);
            candidate.status = candidate.assetUrl.isEmpty() ? Status::missingAsset : Status::update;
           #else
            // Only macOS has a validated direct installer. Link to the release on other platforms.
            candidate.status = Status::update;
           #endif
        }
        // A release still being uploaded must not hide an available installer.
        if (result.status == Status::update && candidate.status != Status::update) continue;
        if (! selected || compare (*version, *selected) > 0
            || (result.status != Status::update && candidate.status == Status::update))
        {
            result = std::move (candidate);
            selected = std::move (version);
        }
    }
    return result;
}
juce::String UpdateService::Result::description() const
{
    switch (status)
    {
        case Status::idle: return I18n::tr ("help.updates.check");
        case Status::checking: return I18n::tr ("help.updates.checking");
        case Status::update:
           #if JUCE_MAC
            return I18n::format ("help.updates.available", {{"version", version}});
           #else
            return I18n::format ("help.updates.releaseAvailable", {{"version", version}});
           #endif
        case Status::current: return I18n::tr ("help.updates.upToDate");
        case Status::network: return I18n::tr ("help.updates.offline");
        case Status::unpublished: return I18n::tr ("help.updates.unpublished");
        case Status::missingAsset: return I18n::format ("help.updates.missing", {{"version", version}});
        case Status::appStore: return I18n::tr ("help.updates.store");
    }
    return {};
}
UpdateService::UpdateService (juce::String v, Transport t) : installed (std::move (v)), transport (std::move (t)) {}
UpdateService::~UpdateService() { cancel(); }

void UpdateService::cancel()
{
    cancelled = true;
   #if ! JUCE_MAC
    if (stream) stream->cancel();
   #endif
    if (worker.joinable()) worker.join();
    cancelPendingUpdate();
    completion = {};
}

void UpdateService::check (std::function<void(Result)> notify)
{
    if (managedByStore) { notify ({Status::appStore}); return; }
    if (worker.joinable()) return;
    cancelled = false;
    completion = notify;
   #if ! JUCE_MAC
    if (! transport) stream = std::make_unique<juce::WebInputStream> (juce::URL (feed), false);
   #endif
    try
    {
        worker = std::thread ([this]
        {
            try
            {
                const auto response = transport ? transport (cancelled) : fetch();
                if (cancelled) return;
                pending = evaluate (installed, response);
            }
            catch (const std::exception&) { pending = {Status::network}; }
            if (! cancelled) triggerAsyncUpdate();
        });
    }
    catch (const std::system_error&)
    {
        completion = {};
        notify ({Status::network});
        return;
    }
    notify ({Status::checking});
}

void UpdateService::handleAsyncUpdate()
{
    worker.join();
    auto deliver = std::exchange (completion, {});
    deliver (std::move (pending));
}
