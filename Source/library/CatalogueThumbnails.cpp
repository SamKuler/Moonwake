#include "CatalogueThumbnails.h"
#include "ArtworkStore.h"

#include <juce_events/juce_events.h>
#include <algorithm>
#include <chrono>
#include <list>
#include <optional>
#include <set>
#include <tuple>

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
    using Key = std::tuple<juce::String, Size, juce::String>;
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
    std::set<Key> previews;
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
    cache->previews.clear();
}

void CatalogueThumbnails::prefetchPreview (const juce::String& url, const juce::File& file)
{
    if (! url.startsWithIgnoreCase ("https://") || file == juce::File()) return;
    Cache::Key key { url, Size::row, file.getFullPathName() };
    if (cache->active.contains (key) || std::ranges::find (cache->queued, key) != cache->queued.end()
        || std::ranges::find (cache->recent, key, &Cache::Entry::key) != cache->recent.end()) return;
    cache->previews.insert (std::move (key));
    startNext();
}

juce::Image CatalogueThumbnails::get (const juce::String& url, Size size, const juce::File& previewFile)
{
    if (! url.startsWithIgnoreCase ("https://"))
        return previewFile == juce::File() ? juce::Image() : getLocal (previewFile, {}, size);
    return request (url, size, {}, previewFile);
}

juce::Image CatalogueThumbnails::getLocal (const juce::File& file, const juce::String& fallbackUrl, Size size)
{
    if (file == juce::File()) return get (fallbackUrl, size);
    // A freshly downloaded playlist cover supersedes an older disk read or miss.
    if (size == Size::row)
        if (auto image = cached (file.getFullPathName()); image.isValid()) return image;
    return request (file.getFullPathName(), size, fallbackUrl);
}

juce::Image CatalogueThumbnails::cached (const juce::String& pathOrUrl) const
{
    juce::Image result;
    for (const auto& entry : cache->recent)
    {
        const auto& [location, size, preview] = entry.key;
        if (preview.isNotEmpty() && preview == pathOrUrl && entry.image.isValid()) return entry.image;
        if (location == pathOrUrl && entry.image.getWidth() > result.getWidth())
            result = entry.image;
    }
    return result;
}

juce::Image CatalogueThumbnails::request (const juce::String& url, Size size, const juce::String& fallbackUrl,
                                           const juce::File& previewFile)
{
    auto& recent = cache->recent;
    const Cache::Key key { url, size, previewFile.getFullPathName() };
    const auto hit = std::find_if (recent.begin(), recent.end(), [&] (const auto& entry)
    {
        return entry.key == key || (size == Size::row && entry.image.isValid() && std::get<0> (entry.key) == url
                                     && std::get<2> (entry.key) == std::get<2> (key));
    });
    if (hit != recent.end())
    {
        if (hit->image.isValid() || Clock::now() < hit->retryAfter)
        {
            recent.splice (recent.begin(), recent, hit);
            if (hit->image.isNull() && fallbackUrl.isNotEmpty()) return get (fallbackUrl, size);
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
        if (previewFile != juce::File()) cache->previews.erase (key);
        queued.push_front (key);
        if (queued.size() > maxQueued)
        {
            if (std::get<2> (queued.back()).isNotEmpty())
                cache->previews.insert (std::move (queued.back()));
            queued.pop_back();
        }
        startNext();
    }
    return {};
}

void CatalogueThumbnails::startNext()
{
    if (cache->active.size() >= workerCount) return;
    auto& queue = cache->queued;
    if (queue.empty())
    {
        if (cache->previews.empty()) return;
        queue.push_back (std::move (cache->previews.extract (cache->previews.begin()).value()));
    }
    if (! cache->pool)
        cache->pool.emplace (juce::ThreadPool::Options().withThreadName ("Moonwake Thumbnails")
            .withNumberOfThreads (workerCount).withDesiredThreadPriority (juce::Thread::Priority::low));
    const auto key = queue.front();
    queue.pop_front();
    cache->active.insert (key);
    cache->pool->addJob ([this, key, transport = cache->transport, cancelled = cache->cancelled]
    {
        const auto& [location, size, preview] = key;
        const auto dimension = static_cast<int> (size);
        auto image = juce::File::isAbsolutePath (location)
            ? ArtworkStore::loadThumbnail (juce::File (location), dimension)
            : download (location, dimension, transport, *cancelled);
        if (! *cancelled && preview.isNotEmpty())
        {
            const juce::File file (preview);
            if (image.isNull()) image = ArtworkStore::loadThumbnail (file, dimension);
            else
            {
                juce::String error;
                const ArtworkStore store (file.getParentDirectory());
                static_cast<void> (store.storeThumbnail (file.getFileNameWithoutExtension(), image, error));
                if (error.isNotEmpty()) juce::Logger::writeToLog (error);
            }
        }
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
            if (image.isValid())
            {
                if (onChange) onChange();
            }
            else if (onLocalMiss && juce::File::isAbsolutePath (std::get<0> (key)))
            {
                const juce::File file (std::get<0> (key));
                if (! file.getFileName().startsWith ("source-")) onLocalMiss (file);
            }
        });
    });
}
