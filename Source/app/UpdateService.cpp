#include "UpdateService.h"
#include <regex>
#include <thread>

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
UpdateService::Response fetch()
{
    int code = 0;
    auto stream = juce::URL ("https://api.github.com/repos/SamKuler/Moonwake/releases?per_page=100")
        .createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs (8000).withStatusCode (&code)
            .withExtraHeaders ("Accept: application/vnd.github+json\r\nUser-Agent: Moonwake\r\n"));
    return {code, stream ? stream->readEntireStreamAsString() : juce::String()};
}
}
std::optional<int> UpdateService::compareVersions (juce::String a, juce::String b)
{
    const auto x = parse (a), y = parse (b);
    if (! x || ! y) return {};
    for (size_t i = 0; i < 3; ++i)
        if (auto n = number (x->core[i], y->core[i]); n != 0) return n;
    if (x->pre.empty() != y->pre.empty()) return x->pre.empty() ? 1 : -1;
    for (size_t i = 0; i < std::min (x->pre.size(), y->pre.size()); ++i)
    {
        auto& p = x->pre[i]; auto& q = y->pre[i];
        if (numeric (p) != numeric (q)) return numeric (p) ? -1 : 1;
        if (int n = numeric (p) ? number (p,q) : lexical (p,q); n != 0) return n;
    }
    return x->pre.size() < y->pre.size() ? -1 : x->pre.size() > y->pre.size() ? 1 : 0;
}
UpdateService::Result UpdateService::evaluate (const juce::String& installed, const Response& response)
{
    auto releases = juce::JSON::parse (response.json);
    auto local = parse (installed);
    if (response.status != 200 || ! releases.isArray() || ! local) return {Status::network};
    Result result {Status::unpublished};
    for (const auto& release : *releases.getArray())
    {
        auto tag = release["tag_name"].toString();
        auto version = parse (tag);
        if (! version || static_cast<bool> (release["draft"])) continue;
        if (local->pre.empty() && (! version->pre.empty() || static_cast<bool> (release["prerelease"]))) continue;
        if (result.version.isNotEmpty() && compareVersions (tag, result.version).value() <= 0) continue;
        result = {Status::current, tag, release["body"].toString()};
        auto link = release["html_url"].toString();
        if (link.startsWith ("https://github.com/SamKuler/Moonwake/releases/tag/")) result.releaseUrl = link;
        if (compareVersions (tag, installed).value() <= 0) continue;
        result.status = Status::missingAsset;
        auto assets = release["assets"];
        if (auto* array = assets.getArray())
            for (auto& asset : *array)
            {
                auto name = asset["name"].toString().toLowerCase();
                auto url = asset["browser_download_url"].toString();
                if (name.startsWith ("moonwake-") && name.endsWith ("-macos.dmg")
                    && url.startsWith ("https://github.com/SamKuler/Moonwake/releases/download/"))
                {
                    result.assetUrl = url;
                    result.status = Status::update;
                    break;
                }
            }
    }
    return result;
}
juce::String UpdateService::Result::description() const
{
    switch (status)
    {
        case Status::idle: return "Check for Updates";
        case Status::checking: return "Checking for updates...";
        case Status::update: return "Update available: " + version;
        case Status::current: return "Moonwake is up to date";
        case Status::network: return "Could not read the GitHub releases feed";
        case Status::unpublished: return "No published release for this channel";
        case Status::missingAsset: return version + " has no macOS installer";
    }
    return {};
}
UpdateService::UpdateService (juce::String v, Transport t) : installed (std::move (v)), transport (t ? std::move (t) : fetch) {}
UpdateService::~UpdateService()
{
    std::lock_guard guard (lifetime->mutex);
    lifetime->alive = false;
}
void UpdateService::check (std::function<void(Result)> notify)
{
    if (checking) return;
    checking = true;
    notify ({Status::checking});
    std::thread ([this, life = lifetime, v = installed, get = transport, deliver = std::move (notify)] {
        Result result {Status::network};
        try { result = evaluate (v, get()); } catch (const std::exception&) {}
        std::lock_guard guard (life->mutex);
        if (! life->alive) return;
        juce::MessageManager::callAsync ([this, life, deliver, result] {
            if (! life->alive) return;
            checking = false;
            deliver (result);
        });
    }).detach();
}
