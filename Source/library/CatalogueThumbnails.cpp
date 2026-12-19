#include "CatalogueThumbnails.h"
#include "ArtworkStore.h"

#include <juce_events/juce_events.h>
#include <algorithm>
#include <chrono>
#include <list>
#include <optional>
#include <set>

namespace
{
using Clock = std::chrono::steady_clock;
constexpr int workerCount = 2;
constexpr size_t maxQueued = 48;
constexpr size_t maxCached = 128;
constexpr int maxCachedPixels = 6 * 1024 * 1024;
constexpr auto retryDelay = std::chrono::minutes (1);

juce::Image download (const juce::String& url, int dimension, const CatalogueThumbnails::Transport& transport,
                      const std::atomic_bool& cancelled)
{
    SourceHttpRequest request;
    request.url = juce::URL::createWithoutParsing (url);
    if (! SourceHttp::isHttpUrl (request.url) || cancelled) return {};
    request.timeoutMs = 5000;
    request.headers.set ("Accept", "image/jpeg, image/png");
    const auto response = transport ? transport (request, cancelled) : SourceHttp::request (request, &cancelled);
    if (cancelled || response.error.isNotEmpty() || response.status != 200) return {};
    juce::String error;
    return ArtworkStore::decodeImage (response.bytes, dimension, error);
}
}

struct CatalogueThumbnails::Cache
{
    using Key = std::pair<juce::String, Size>;
    struct Entry
    {
        Key key;
        juce::Image image;
        Clock::time_point retryAfter;
    };

    Transport transport;
    std::list<Entry> recent;
    int cachedPixels = 0;
    std::set<Key> active;
    std::list<Key> queued;
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool> (false);
    std::optional<juce::ThreadPool> pool;
};

CatalogueThumbnails::CatalogueThumbnails() : CatalogueThumbnails (Transport {}) {}

CatalogueThumbnails::CatalogueThumbnails (Transport transport) : cache (std::make_unique<Cache>())
{
    cache->transport = std::move (transport);
}

CatalogueThumbnails::~CatalogueThumbnails()
{
    *cache->cancelled = true;
}

void CatalogueThumbnails::clear()
{
    *cache->cancelled = true;
    if (cache->pool) cache->pool->removeAllJobs (false, 0);
    cache->cancelled = std::make_shared<std::atomic_bool> (false);
    cache->recent.clear();
    cache->cachedPixels = 0;
    cache->active.clear();
    cache->queued.clear();
}

juce::Image CatalogueThumbnails::get (const juce::String& url, Size size)
{
    if (! url.startsWithIgnoreCase ("https://")) return {};
    return request (url, size);
}

juce::Image CatalogueThumbnails::getLocal (const juce::File& file, const juce::String& fallbackUrl)
{
    if (file == juce::File()) return get (fallbackUrl);
    return request (file.getFullPathName(), Size::row, fallbackUrl);
}

juce::Image CatalogueThumbnails::cached (const juce::String& pathOrUrl) const
{
    juce::Image result;
    for (const auto& entry : cache->recent)
        if (entry.key.first == pathOrUrl && entry.image.getWidth() > result.getWidth())
            result = entry.image;
    return result;
}

juce::Image CatalogueThumbnails::request (const juce::String& url, Size size, const juce::String& fallbackUrl)
{
    auto& recent = cache->recent;
    const Cache::Key key { url, size };
    const auto hit = std::find_if (recent.begin(), recent.end(), [&] (const auto& entry)
    {
        return entry.key == key || (size == Size::row && entry.image.isValid() && entry.key.first == url);
    });
    if (hit != recent.end())
    {
        if (hit->image.isValid() || Clock::now() < hit->retryAfter)
        {
            recent.splice (recent.begin(), recent, hit);
            if (hit->image.isNull() && fallbackUrl.isNotEmpty()) return get (fallbackUrl);
            return hit->image;
        }
        recent.erase (hit);
    }
    if (cache->active.contains (key)) return {};

    // During a fast scroll, prioritise the rows painted most recently.
    auto& queued = cache->queued;
    const auto pending = std::find (queued.begin(), queued.end(), key);
    if (pending != queued.end())
        queued.splice (queued.begin(), queued, pending);
    else
    {
        queued.push_front (key);
        if (queued.size() > maxQueued) queued.pop_back();
        startNext();
    }
    return {};
}

void CatalogueThumbnails::startNext()
{
    if (cache->queued.empty() || cache->active.size() >= workerCount) return;
    if (! cache->pool)
        cache->pool.emplace (juce::ThreadPool::Options().withThreadName ("Moonwake Thumbnails")
            .withNumberOfThreads (workerCount).withDesiredThreadPriority (juce::Thread::Priority::low));
    const auto key = cache->queued.front();
    cache->queued.pop_front();
    cache->active.insert (key);
    cache->pool->addJob ([this, key, transport = cache->transport, cancelled = cache->cancelled]
    {
        const auto dimension = static_cast<int> (key.second);
        const auto image = juce::File::isAbsolutePath (key.first)
            ? ArtworkStore::loadThumbnail (juce::File (key.first), dimension)
            : download (key.first, dimension, transport, *cancelled);
        if (*cancelled) return;
        juce::MessageManager::callAsync ([this, key, image, cancelled]
        {
            // The owner, cache and callback all live on the message thread.
            if (*cancelled) return;
            cache->active.erase (key);
            cache->recent.push_front ({ key, image, Clock::now() + retryDelay });
            cache->cachedPixels += image.getWidth() * image.getHeight();
            while (cache->recent.size() > maxCached || cache->cachedPixels > maxCachedPixels)
            {
                const auto& oldest = cache->recent.back().image;
                cache->cachedPixels -= oldest.getWidth() * oldest.getHeight();
                cache->recent.pop_back();
            }
            startNext();
            if (image.isValid() && onChange) onChange();
        });
    });
}
