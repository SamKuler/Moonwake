#include "RemotePlaybackService.h"
#include "audio/PlaybackFormats.h"
#include "app/ProductPaths.h"
#include "audio/AudioFormatName.h"
#include "audio/OutputLayout.h"
#include "audio/ObjectAudioReader.h"
#include "sources/MusicSourceStore.h"
#include "sources/RemoteAudioInputStream.h"
#include "sources/WebDavOfflineStore.h"
#include <juce_events/juce_events.h>
#include <condition_variable>
#include <thread>


namespace
{
using Resolver = RemotePlaybackService::Resolver;
using Callback = RemotePlaybackService::Callback;
using Update = RemotePlaybackService::Update;
juce::Result resolveWebDav (const MusicSourceStore& store, const TrackSource& source, ResolvedMusicResource& resource)
{
    MusicSourceConfiguration config;
    if (auto loaded = store.load (config); loaded.failed()) return loaded;
    const auto found = std::find_if (config.webDavConnections.begin(), config.webDavConnections.end(),
        [&] (const auto& connection) { return connection.id == source.connectionId; });
    if (found == config.webDavConnections.end()) return juce::Result::fail ("The WebDAV connection is unavailable.");
    resource.url = WebDavClient::resourceUrl (*found, source.path);
    resource.identity = source.identity();
    resource.cacheScope = WebDavOfflineStore::accountKey (*found);
    resource.sizeBytes = source.sizeBytes;
    resource.version = source.etag;
    return WebDavClient::addAuthorization (*found, SourceCredentials {}, resource.headers);
}

struct AddressRenewals
{
    std::atomic_int attempts {};
    // Only the PCM decoding thread observes block boundaries, including its read-ahead blocks.
    juce::int64 blockedThrough = 0;
};

class CheckedReader final : public juce::AudioFormatReader
{
public:
    CheckedReader (std::unique_ptr<juce::AudioFormatReader> r, std::shared_ptr<RemoteStreamStatus> s, AddressRenewals& retries)
        : AudioFormatReader (nullptr, r->getFormatName()), decoder (std::move (r)), status (std::move (s)), renewals (retries)
    {
        numChannels = decoder->numChannels;
        bitsPerSample = decoder->bitsPerSample;
        usesFloatingPointData = decoder->usesFloatingPointData;
        sampleRate = decoder->sampleRate;
        lengthInSamples = decoder->lengthInSamples;
    }
    bool readSamples (int* const* dest, int channels, int offset, juce::int64 start, int count) override
    {
        if (! decoder->readSamples (dest, channels, offset, start, count))
            status->fail ("Could not decode the remote audio.");
        const auto end = juce::jmin (start + count, lengthInSamples);
        if (status->getError().isNotEmpty())
        {
            if (renewals.blockedThrough == 0 && status->authorizationExpired()) renewals.blockedThrough = end;
            return false;
        }
        if (renewals.blockedThrough > 0 && end >= renewals.blockedThrough)
        {
            renewals.attempts.store (0);
            renewals.blockedThrough = 0;
        }
        return true;
    }
private:
    std::unique_ptr<juce::AudioFormatReader> decoder;
    std::shared_ptr<RemoteStreamStatus> status;
    AddressRenewals& renewals;
};

struct Metadata
{
    std::mutex mutex;
    PreparedAudioFormat format;
    bool requested = false;
};
struct ResourceRequest
{
    TrackSource source;
    RemotePlaybackService::PlaybackSources playbackSources;
    juce::String resolverInstance;
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool> (false);
    size_t sourceIndex = 0;
};
struct Operation : ResourceRequest
{
    juce::AudioChannelSet layout;
    std::shared_ptr<Metadata> metadata;
    std::mutex mutex;
    std::shared_ptr<RemoteStreamStatus> status = std::make_shared<RemoteStreamStatus>();
    AddressRenewals renewals;
    std::unique_ptr<juce::TimeSliceThread> objectDecoding;
    std::shared_ptr<const ObjectAudio::SceneTimeline> timeline;
    std::unique_ptr<juce::BufferingAudioReader> pcm;
    std::shared_ptr<RemoteAudioDownload> bytes;
    bool systemMedia = false;
    juce::String systemMime, systemExtension;
    std::unique_ptr<juce::InputStream> systemInput;
    std::condition_variable inputChanged;
    Callback callback;
    double target = 0;
    bool ratio = false, started = false;
    std::optional<RemoteAudioCache::Representation> representation;
    bool needsRenewal() const
    {
        return source.kind == TrackSource::Kind::catalog && representation && renewals.attempts.load() < 2
            && status->authorizationExpired();
    }
    std::atomic_bool published { false };

    void post (Update update)
    {
        if (! callback || *cancelled || published) return;
        if (update.finished) published = true;
        juce::MessageManager::callAsync ([cancel = cancelled, cb = callback, snapshot = std::move (update)]
        {
            if (! *cancel) cb (snapshot);
        });
    }
    PreparedRead read (juce::AudioBuffer<float>& dest, juce::int64 frame, int count)
    {
        const std::lock_guard lock (mutex);
        if (*cancelled) return PreparedRead::failed;
        if (status->getError().isNotEmpty()) return needsRenewal() ? PreparedRead::pending : PreparedRead::failed;
        if (! pcm) return PreparedRead::pending;
        const bool ok = pcm->read (&dest, 0, count, frame, true, true);
        if (status->getError().isNotEmpty()) return needsRenewal() ? PreparedRead::pending : PreparedRead::failed;
        return ok ? PreparedRead::ready : PreparedRead::pending;
    }
};
class OriginalMediaStream final : public SystemMediaStream
{
public:
    OriginalMediaStream (std::shared_ptr<Operation> value, juce::int64 size, juce::String mime, juce::String extensionValue)
        : operation (std::move (value)), totalLength (size), contentType (std::move (mime)), extension (std::move (extensionValue)) {}
    juce::int64 length() const override { return totalLength; }
    juce::String mimeType() const override { return contentType; }
    juce::String fileExtension() const override { return extension; }
    juce::String error() const override
    {
        const std::lock_guard lock (operation->mutex);
        return *operation->cancelled ? "System playback cancelled." : operation->status->getError();
    }
    int readAt (juce::int64 offset, void* destination, int bytes, const std::atomic_bool* cancelled) override
    {
        std::unique_lock lock (operation->mutex);
        const char readIdentity {};
        juce::ScopeGuard releaseFailure { [&]
        {
            if (failedRange && failedRange->owner == &readIdentity) failedRange.reset();
        } };
        while (! *operation->cancelled && ! (cancelled && cancelled->load()))
        {
            if (operation->needsRenewal())
            {
                operation->inputChanged.wait_for (lock, std::chrono::milliseconds (25));
                continue;
            }
            if (operation->status->getError().isNotEmpty()) return -1;
            if (! operation->systemInput)
            {
                operation->inputChanged.wait_for (lock, std::chrono::milliseconds (25));
                continue;
            }
            const auto size = operation->bytes ? operation->systemInput->getTotalLength() : totalLength;
            if (offset < 0 || bytes < 0) return -1;
            if (offset >= size || bytes == 0) return 0;
            if (! operation->bytes)
            {
                auto& input = *operation->systemInput;
                if (! input.setPosition (offset)) return -1;
                return input.read (destination, static_cast<int> (juce::jmin (juce::int64 (bytes), size - offset)));
            }
            auto& input = static_cast<RemoteAudioInputStream&> (*operation->systemInput);
            const auto count = input.readAt (offset, destination, bytes, cancelled);
            if (cancelled && cancelled->load()) return -1;
            if (operation->status->authorizationExpired() && ! failedRange)
                failedRange = FailedRange { offset, offset + juce::jmin (juce::int64 (bytes), size - offset), &readIdentity };
            if (operation->needsRenewal()) continue;
            if (operation->status->getError().isNotEmpty()) return -1;
            if (! failedRange || (offset <= failedRange->start && offset + count >= failedRange->end))
            {
                operation->renewals.attempts.store (0);
                failedRange.reset();
            }
            return count;
        }
        return -1;
    }
private:
    std::shared_ptr<Operation> operation;
    struct FailedRange { juce::int64 start, end; const void* owner; };
    std::optional<FailedRange> failedRange;
    const juce::int64 totalLength;
    const juce::String contentType, extension;
};
class SystemMediaLease final : public PreparedSystemMedia
{
public:
    explicit SystemMediaLease (std::shared_ptr<Operation> value)
        : operation (std::move (value)) {}
    ~SystemMediaLease() override { *operation->cancelled = true; operation->inputChanged.notify_all(); }
    PreparedSystemMediaStatus poll() const override
    {
        const std::lock_guard lock (operation->mutex);
        if (*operation->cancelled) return { false, {}, "System playback preparation cancelled." };
        if (operation->needsRenewal()) return {};
        if (operation->systemInput && ! stream)
            stream = std::make_shared<OriginalMediaStream> (operation, operation->representation->length, operation->systemMime, operation->systemExtension);
        return { operation->systemInput != nullptr, { {}, stream }, operation->status->getError() };
    }
private:
    std::shared_ptr<Operation> operation;
    mutable std::shared_ptr<SystemMediaStream> stream;
};
class Lease final : public PreparedAudioReader
{
public:
    explicit Lease (std::shared_ptr<Operation> o) : operation (std::move (o)) {}
    ~Lease() override { *operation->cancelled = true; }
    std::shared_ptr<const ObjectAudio::SceneTimeline> objectTimeline() const override
    {
        const std::lock_guard lock (operation->mutex);
        return operation->timeline;
    }
    PreparedAudioFormat format() const override
    {
        const std::lock_guard lock (operation->metadata->mutex);
        auto value = operation->metadata->format;
        if (value.targetSpecific) value.layout = operation->layout;
        return value;
    }
    juce::String error() const override
    {
        const std::lock_guard lock (operation->mutex);
        return *operation->cancelled ? "Remote playback cancelled." : operation->needsRenewal() ? juce::String {} : operation->status->getError();
    }
    PreparedRead read (juce::AudioBuffer<float>& dest, juce::int64 frame, int count) override
    { return operation->read (dest, frame, count); }
private:
    std::shared_ptr<Operation> operation;
};
}

namespace
{
class ReaderCleanup
{
public:
    static ReaderCleanup& instance() { static ReaderCleanup cleanup; return cleanup; }

    ~ReaderCleanup()
    {
        std::unique_lock lock (mutex);
        idle.wait (lock, [&] { return outstanding == 0; });
    }

    void retire (std::function<void()> join)
    {
        {
            const std::lock_guard lock (mutex);
            ++outstanding;
        }
        pool.addJob ([this, work = std::move (join)] () mutable
        {
            work();
            work = {}; // Release the worker and its resolver before reporting a completed join.
            const std::lock_guard lock (mutex);
            if (--outstanding == 0)
            {
                for (auto& callback : waiters) juce::MessageManager::callAsync (std::move (callback));
                waiters.clear();
                idle.notify_all();
            }
        });
    }

    void afterRetirement (std::function<void()> callback)
    {
        const std::lock_guard lock (mutex);
        if (outstanding == 0) juce::MessageManager::callAsync (std::move (callback));
        else waiters.push_back (std::move (callback));
    }
private:
    std::mutex mutex;
    std::condition_variable idle;
    unsigned outstanding = 0;
    std::vector<std::function<void()>> waiters;
    juce::ThreadPool pool { 1 };
};
}

struct RemotePlaybackService::Worker
{
    Worker (juce::File root, MusicSourceStore store)
        : cache (std::move (root)), sources (std::move (store)), offline (sources) {}

    WebDavOfflineStore::Audio savedAudio (const TrackSource& source) const
    {
        return source.kind == TrackSource::Kind::webdav ? offline.open (source) : WebDavOfflineStore::Audio {};
    }
    void stop()
    {
        {
            const std::lock_guard lock (mutex);
            stopping = true;
            for (auto& job : jobs) *job->cancelled = true;
            for (auto& job : preloads) *job->cancelled = true;
        }
        wake.notify_all();
    }
    std::shared_ptr<Operation> enqueue (const TrackSource& source, std::shared_ptr<Metadata> metadata,
                                                  juce::AudioChannelSet layout, Callback callback = {}, double target = 0, bool ratio = false, bool system = false)
    {
        auto job = std::make_shared<Operation>();
        job->source = source;
        job->systemMedia = system;
        job->layout = std::move (layout);
        job->metadata = std::move (metadata);
        job->callback = std::move (callback);
        job->target = target;
        job->ratio = ratio;
        {
            const std::lock_guard lock (mutex);
            if (stopping) return {};
            job->playbackSources = playbackSources;
            job->resolverInstance = resolverInstance;
            jobs.push_back (job);
            if (! thread.joinable()) thread = std::thread ([this] { run(); });
        }
        wake.notify_one();
        return job;
    }
    std::shared_ptr<PreparedAudioReader> schedule (const TrackSource& source, std::shared_ptr<Metadata> metadata,
                                                  juce::AudioChannelSet layout, Callback callback = {}, double target = 0, bool ratio = false)
    {
        auto job = enqueue (source, std::move (metadata), std::move (layout), std::move (callback), target, ratio);
        return job ? std::make_shared<Lease> (std::move (job)) : nullptr;
    }
    std::shared_ptr<PreparedSystemMedia> scheduleSystem (const TrackSource& source)
    {
        auto job = enqueue (source, {}, {}, {}, 0, false, true);
        return job ? std::make_shared<SystemMediaLease> (std::move (job)) : nullptr;
    }
    void run()
    {
        juce::AudioFormatManager formats;
        registerPlaybackFormats (formats);
        juce::TimeSliceThread decoding ("Remote PCM");
        decoding.startThread();
        for (;;)
        {
            std::shared_ptr<Operation> job;
            {
                std::unique_lock lock (mutex);
                const auto expired = std::find_if (jobs.begin(), jobs.end(), [] (const auto& op) { return op->cancelled->load(); });
                if (expired != jobs.end())
                {
                    job = *expired;
                    jobs.erase (expired);
                }
                else if (auto renew = std::find_if (jobs.begin(), jobs.end(), [] (const auto& op) { return op->needsRenewal(); });
                         renew != jobs.end())
                    job = *renew;
                else if (std::count_if (jobs.begin(), jobs.end(), [] (const auto& op) { return op->pcm != nullptr; })
                         < maximumActiveReaders)
                {
                    // Current decoder, adjacent decoder and an output-publication transaction.
                    const auto next = std::find_if (jobs.begin(), jobs.end(), [] (const auto& op) { return ! op->started; });
                    if (next != jobs.end()) { job = *next; job->started = true; }
                }
                if (! job)
                {
                    if (stopping) break;
                    wake.wait_for (lock, std::chrono::milliseconds (25));
                    continue;
                }
            }
            if (*job->cancelled)
            {
                rememberPrepared (job, true);
                std::shared_ptr<RemoteAudioDownload> retiredBytes;
                std::unique_ptr<juce::BufferingAudioReader> retired;
                { const std::lock_guard lock (job->mutex); retired = std::move (job->pcm); retiredBytes = std::move (job->bytes); }
                continue;
            }
            if (job->needsRenewal())
            {
                std::shared_ptr<RemoteAudioDownload> retiredBytes;
                std::unique_ptr<juce::BufferingAudioReader> retired;
                {
                    const std::lock_guard lock (job->mutex);
                    ++job->renewals.attempts;
                    retired = std::move (job->pcm);
                    retiredBytes = std::move (job->bytes);
                    job->status = std::make_shared<RemoteStreamStatus>();
                    job->systemInput.reset();
                }
            }
            open (job, formats, decoding);
        }
        decoding.stopThread (-1);
    }
    void open (const std::shared_ptr<Operation>& job, juce::AudioFormatManager& formats, juce::TimeSliceThread& decoding)
    {
        const auto handoff = [&] { const std::lock_guard lock (mutex); return handoffGeneration; }();
        juce::ScopeGuard releaseHandoff { [&]
        {
            std::shared_ptr<RemoteAudioDownload> retired;
            const std::lock_guard lock (mutex);
            if (handoffGeneration == handoff) { retired = std::move (handoffBytes); handoffKey.clear(); }
        } };
        auto failure = [&] (juce::String error)
        {
            { const std::lock_guard lock (job->mutex); job->status->fail (error); }
            job->inputChanged.notify_all();
            job->post ({ true, -1, 0, std::move (error) });
        };
        // Failed transports must release their pins before a replacement reserves its pages.
        std::vector<std::shared_ptr<RemoteAudioDownload>> failedAudio;
        {
            const std::lock_guard lock (mutex);
            const auto key = resourceKey (job->source, job->resolverInstance);
            std::erase_if (recentAudio, [&] (auto& item)
            {
                if (item.key != key || item.bytes->status->getError().isEmpty()) return false;
                failedAudio.push_back (std::move (item.bytes));
                return true;
            });
        }
        failedAudio.clear();
        RemoteAudioCache::OpenResult input;
        juce::String resolvedLocationHint;
        auto saved = savedAudio (job->source);
        const auto isLocalFile = job->source.kind == TrackSource::Kind::local;
        const auto localBytes = isLocalFile || saved.stream != nullptr;
        const juce::File file (isLocalFile ? job->source.path : saved.location);
        if (localBytes)
        {
            resolvedLocationHint = file.getFullPathName();
            input.status = std::make_shared<RemoteStreamStatus>();
            input.representation.url = file.getFullPathName();
            input.representation.length = isLocalFile ? file.getSize() : saved.bytes;
            input.representation.sourceVersion = file.getFullPathName();
            input.representation.strongTag = juce::String (file.getLastModificationTime().toMilliseconds());
            input.stream = std::move (saved.stream);
            if (job->systemMedia) job->systemExtension = file.getFileExtension().substring (1);
        }
        else
        {
            // Reopening an indexed programme must check the provider's current
            // resource against the original digest. Matching downloads can still be shared.
            bool refreshAddress = job->representation.has_value();
            if (! refreshAddress && job->metadata)
            {
                const std::lock_guard lock (job->metadata->mutex);
                refreshAddress = job->metadata->format.programme.isNotEmpty();
            }
            const auto openAddress = [&] (ResolvedMusicResource resource)
            {
                if (job->systemMedia)
                {
                    const std::lock_guard lock (job->mutex);
                    job->systemExtension = resource.url.getFileName().fromLastOccurrenceOf (".", false, false);
                }
                resolvedLocationHint = resource.url.toString (false);
                {
                    std::shared_ptr<RemoteAudioDownload> held;
                    { const std::lock_guard lock (mutex); if (handoffGeneration == handoff) held = handoffBytes; }
                    if (held && ! held->matchesRequest (resource))
                    {
                        const std::lock_guard lock (mutex);
                        if (handoffGeneration == handoff) { handoffBytes.reset(); handoffKey.clear(); }
                    }
                }
                // The compressed stream may outlive preparation and continues on the PCM thread.
                return cache.open (std::move (resource), job->cancelled,
                    [weak = std::weak_ptr (job), last = -1] (juce::int64 bytes, juce::int64 total) mutable
                    {
                        if (auto op = weak.lock(); op && op->callback && ! op->published && total > 0)
                        {
                            const int step = static_cast<int> (20.0 * static_cast<double> (bytes) / static_cast<double> (total));
                            if (step != last) { last = step; op->post ({ false, step / 20.0, 0, {} }); }
                        }
                    });
            };
            input = openRemote (*job, refreshAddress, ! job->representation, openAddress);
            if (! input.stream && input.status && input.status->authorizationExpired()
                && ! job->representation && job->source.kind == TrackSource::Kind::catalog && ! *job->cancelled)
                input = openRemote (*job, true, true, openAddress);
        }
        if (! localBytes && ! input.stream) { failure (input.error); return; }
        if (job->representation && ! job->representation->matches (input.representation))
        { failure ("The renewed address could not verify the original audio version and length."); return; }
        {
            const std::lock_guard lock (job->mutex);
            job->representation = input.representation;
            job->status = input.status;
            if (! localBytes) job->bytes = static_cast<RemoteAudioInputStream&> (*input.stream).session();
        }
        if (job->systemMedia)
        {
            if (! localBytes)
            {
                RemoteAudioCache::Usage usage;
                if (const auto result = cache.inspectUsage (false, *job->cancelled, usage); result.failed())
                { failure (result.getErrorMessage()); return; }
                // Active representations stay pinned until the playback lease is released.
                if (input.representation.length > usage.limit)
                { failure ("The original audio exceeds the configured cache budget for system playback."); return; }
            }
            {
                const std::lock_guard lock (job->mutex);
                job->systemMime = input.mimeType;
                job->systemInput = std::move (input.stream);
            }
            rememberPrepared (job);
            job->inputChanged.notify_all();
            return;
        }
        const auto cancel = [flag = job->cancelled] { return flag->load(); };
        const auto report = [status = input.status] (juce::String message) { status->fail (std::move (message)); };
        if (! localBytes)
        {
            // CoreAudio can retry a cancelled zero-byte ID3 read indefinitely.
            // Give the decoder a payload-relative stream and keep original offsets for the cache and system player.
            const auto result = skipLeadingID3Tags (input.stream);
            if (cancel() || job->needsRenewal()) return;
            if (const auto error = input.status->getError(); error.isNotEmpty()) { failure (error); return; }
            if (result.failed()) { failure (result.getErrorMessage()); return; }
        }
        const auto locationHint = input.representation.url.isNotEmpty() ? input.representation.url : resolvedLocationHint;
        const auto sniffedFormat = isLocalFile
            ? juce::String {}
            : identifyAudioFormatFromStream (input.stream.get(), input.mimeType, locationHint, {});
        if (cancel() || job->needsRenewal()) return;
        ObjectAudio::Selection selection;
        {
            const std::lock_guard lock (job->metadata->mutex);
            if (const auto& presentation = job->metadata->format.presentation)
                selection = presentation->selection;
        }
        auto opened = isLocalFile
            ? ObjectAudio::open (formats, file, job->layout, cancel, report, false, selection)
            : ObjectAudio::open (formats, std::move (input.stream), job->layout, cancel, report, false, selection);
        if (cancel() || job->needsRenewal()) return;
        if (opened.error.isNotEmpty()) { failure (opened.error); return; }
        auto raw = std::move (opened.reader);
        if (const auto e = input.status->getError(); e.isNotEmpty()) { failure (e); return; }
        if (! raw) { failure ("Moonwake could not decode the audio from this source."); return; }
        if (raw->numChannels == 0 || raw->numChannels > maximumOutputChannels)
        { failure ("The audio source has an unsupported channel count (" + juce::String (raw->numChannels) + ")."); return; }
        if (! std::isfinite (raw->sampleRate) || raw->sampleRate <= 0 || raw->lengthInSamples <= 0)
        { failure ("The audio source has an invalid sample rate or duration."); return; }
        const auto fallbackFormat = (isLocalFile && normaliseAudioFormatName (raw->getFormatName()).isEmpty())
            ? identifyAudioFormatFromFile (file, {})
            : sniffedFormat;
        const auto sourceFormat = resolvePlaybackFormatName (raw->getFormatName(), fallbackFormat);
        PreparedAudioFormat meta { ChannelMappedAudioSource::getUsableSourceLayout (*raw), raw->sampleRate, raw->lengthInSamples, opened.objectScene, opened.programme, sourceFormat, opened.sourceChannels };
        if (! opened.presentation.tracks.empty() || opened.presentation.hasObjects)
            meta.presentation = std::make_shared<ObjectAudio::Presentation> (std::move (opened.presentation));
        {
            const std::lock_guard lock (job->metadata->mutex);
            const auto& known = job->metadata->format;
            if (known.targetSpecific && ! meta.targetSpecific)
            { failure ("The declared object-audio presentation is unavailable in this source or build."); return; }
            if (known.frames > 0 && (known.frames != meta.frames || known.programme != meta.programme || known.targetSpecific != meta.targetSpecific || (! meta.targetSpecific && known.layout != meta.layout)
                || ! juce::approximatelyEqual (known.sampleRate, meta.sampleRate)))
            {
                failure ("The remote audio format changed during playback.");
                return;
            }
        }
        auto checked = std::make_unique<CheckedReader> (std::move (raw), input.status, job->renewals);
        // A long JOC replay on a replacement cursor must leave the current cursor able to refill its FIFO.
        if (opened.objectScene && ! job->objectDecoding)
        {
            job->objectDecoding = std::make_unique<juce::TimeSliceThread> ("Object audio presentation");
            if (! job->objectDecoding->startThread()) { failure ("Could not start the object-audio worker."); return; }
        }
        auto& pcmWorker = job->objectDecoding ? *job->objectDecoding : decoding;
        auto reader = std::make_unique<juce::BufferingAudioReader> (checked.release(), pcmWorker, 32768);
        reader->setReadTimeout (0);
        {
            const std::lock_guard lock (job->mutex);
            job->representation = std::move (input.representation);
            job->status = input.status;
            job->timeline = std::move (opened.timeline);
            job->pcm = std::move (reader);
        }
        rememberPrepared (job);
        { const std::lock_guard lock (job->metadata->mutex); job->metadata->format = meta; }
        if (! job->callback || job->published) return;
        const auto length = static_cast<double> (meta.frames) / meta.sampleRate;
        const auto seconds = juce::jlimit (0.0, length, job->ratio ? job->target * length : job->target);
        const auto frame = juce::jlimit (juce::int64 {}, meta.frames - 1, static_cast<juce::int64> (std::llround (seconds * meta.sampleRate)));
        const auto count = static_cast<int> (juce::jmin (juce::int64 (3072), meta.frames - frame));
        juce::AudioBuffer<float> scratch (meta.layout.size(), count);
        while (! *job->cancelled)
        {
            if (job->needsRenewal()) break;
            const auto state = job->read (scratch, frame, count);
            if (state == PreparedRead::ready) { job->post ({ true, 1, seconds, {} }); break; }
            if (state == PreparedRead::failed) { failure (input.status->getError()); break; }
            juce::Thread::sleep (2);
        }
    }
    struct Preload : ResourceRequest
    {
        std::unique_ptr<juce::InputStream> input;
        bool finished = false;
        std::atomic_bool holdingAudio {};
        juce::String error;
    };
    static juce::String resourceKey (const TrackSource& source, const juce::String& generation)
    {
        return (source.kind == TrackSource::Kind::catalog ? generation : juce::String {}) + "\n" + source.identity() + "\n" + source.etag + "\n" + juce::String (source.sizeBytes);
    }
    struct RecentAudio
    {
        TrackSource source;
        juce::String key;
        std::shared_ptr<RemoteAudioDownload> bytes;
    };
    void pruneResolutions()
    {
        std::erase_if (resolved, [&] (const auto& entry)
        {
            return std::none_of (recentAudio.begin(), recentAudio.end(), [&] (const auto& item) { return item.key == entry.first; })
                && entry.first != handoffKey
                && std::none_of (preloads.begin(), preloads.end(), [&] (const auto& job)
                       { return ! *job->cancelled && resourceKey (job->source, job->resolverInstance) == entry.first; })
                && std::none_of (jobs.begin(), jobs.end(), [&] (const auto& job)
                       { return ! *job->cancelled && resourceKey (job->source, job->resolverInstance) == entry.first; });
        });
    }
    void startPreloadWorker()
    {
        if (! preloadThread.joinable()) preloadThread = std::thread ([this] { runPreloads(); });
        wake.notify_all();
    }
    void rememberPrepared (const std::shared_ptr<Operation>& job, bool retiring = false)
    {
        const auto key = resourceKey (job->source, job->resolverInstance);
        std::shared_ptr<RemoteAudioDownload> bytes;
        { const std::lock_guard operationLock (job->mutex); bytes = job->bytes; }
        if (retiring && ! bytes)
        {
            // A queued successor can be cancelled before acquiring its predecessor's stream.
            const std::lock_guard lock (mutex);
            const auto previous = std::find_if (recentAudio.begin(), recentAudio.end(),
                [&] (const auto& item) { return item.key == key; });
            if (previous != recentAudio.end()) bytes = previous->bytes;
        }
        const bool retainable = bytes && (! retiring || bytes->canRetainAfterPlayback());
        const std::lock_guard lock (mutex);
        const std::lock_guard operationLock (job->mutex);
        if ((! retiring && *job->cancelled) || job->resolverInstance != resolverInstance) return;
        if (retiring && std::any_of (jobs.begin(), jobs.end(), [&] (const auto& other)
            { return ! *other->cancelled && resourceKey (other->source, other->resolverInstance) == key; })) return;
        if (! retainable || job->status->getError().isNotEmpty())
        {
            if (! retiring) return;
            std::erase_if (recentAudio, [&] (auto& item)
            {
                if (item.key != key || item.bytes != bytes) return false;
                retiredRecentAudio.push_back (std::move (item.bytes));
                return true;
            });
            pruneResolutions();
            if (! retiredRecentAudio.empty()) startPreloadWorker();
            return;
        }
        if (retiring) return;
        std::erase_if (recentAudio, [&] (auto& item)
        {
            if (item.key != key) return false;
            if (item.bytes != job->bytes) retiredRecentAudio.push_back (std::move (item.bytes));
            return true;
        });
        // Keep compressed sessions across navigation; PCM readers keep their existing lifetime.
        recentAudio.push_back ({ job->source, key, job->bytes });
        constexpr size_t maximumRecentAudio = 8;
        if (recentAudio.size() > maximumRecentAudio)
        {
            retiredRecentAudio.push_back (std::move (recentAudio.front().bytes));
            recentAudio.erase (recentAudio.begin());
        }
        pruneResolutions();
        if (! retiredRecentAudio.empty()) startPreloadWorker();
    }
    void yieldBackground (const juce::String& identity, const std::atomic_bool& cancelled)
    {
        std::vector<std::shared_ptr<Preload>> retired;
        std::vector<std::shared_ptr<RemoteAudioDownload>> retiredAudio;
        {
            const std::lock_guard lock (mutex);
            retiredAudio.swap (retiredRecentAudio);
            std::erase_if (recentAudio, [&] (auto& item)
            {
                if (identity == item.source.identity() || identity.startsWith (item.source.identity() + "\n")) return false;
                retiredAudio.push_back (std::move (item.bytes));
                return true;
            });
            std::erase_if (preloads, [&] (const auto& item)
            {
                if (identity == item->source.identity() || identity.startsWith (item->source.identity() + "\n")) return false;
                *item->cancelled = true;
                retired.push_back (item);
                return true;
            });
            pruneResolutions();
        }
        retiredAudio.clear();
        for (const auto& item : retired)
        {
            bool finished;
            { const std::lock_guard lock (mutex); finished = item->finished; }
            if (finished) { item->input.reset(); item->holdingAudio = false; }
        }
        wake.notify_all();
        std::unique_lock lock (mutex);
        while (! cancelled && std::any_of (retired.begin(), retired.end(), [] (const auto& item) { return item->holdingAudio.load(); }))
            wake.wait_for (lock, std::chrono::milliseconds (20));
    }
    struct Resolution
    {
        bool ready = false, cancelled = false;
        size_t sourceIndex = 0;
        ResolvedMusicResource resource;
        juce::Result result = juce::Result::ok();
    };
    std::shared_ptr<Resolution> resolve (ResourceRequest& job, const std::vector<Resolver>& choices, bool renew)
    {
        const auto& source = job.source;
        const auto& cancel = *job.cancelled;
        const auto id = resourceKey (source, job.resolverInstance);
        std::shared_ptr<Resolution> entry;
        {
            std::unique_lock lock (mutex);
            // A concurrent preload may already have advanced past the rejected address.
            if (const auto found = resolved.find (id); ! renew && found != resolved.end()
                && found->second->sourceIndex >= job.sourceIndex)
            {
                entry = found->second;
                while (! entry->ready && ! cancel && ! stopping) wake.wait_for (lock, std::chrono::milliseconds (20));
                if (cancel || stopping) return {};
                if (! entry->cancelled)
                {
                    job.sourceIndex = entry->sourceIndex;
                    return entry;
                }
            }
            entry = std::make_shared<Resolution>();
            entry->sourceIndex = job.sourceIndex;
            resolved[id] = entry;
        }
        const auto& selected = choices[job.sourceIndex];
        auto& resource = entry->resource;
        entry->result = selected ? selected (source, cancel, resource) : juce::Result::fail ("This music source is unavailable.");
        resource.identity = source.identity() + "\n" + (resource.cacheScope.isNotEmpty() ? resource.cacheScope : job.resolverInstance);
        {
            const std::lock_guard lock (mutex);
            entry->ready = true;
            entry->cancelled = cancel.load();
            if (entry->result.failed() || cancel)
                if (const auto found = resolved.find (id); found != resolved.end() && found->second == entry) resolved.erase (found);
        }
        wake.notify_all();
        return entry;
    }
    template <typename OpenAddress>
    RemoteAudioCache::OpenResult openRemote (ResourceRequest& job, bool renew, bool allowFallback, OpenAddress openAddress)
    {
        if (job.source.kind == TrackSource::Kind::webdav)
        {
            ResolvedMusicResource resource;
            if (auto result = resolveWebDav (sources, job.source, resource); result.failed())
                return { {}, {}, result.getErrorMessage(), {}, {} };
            return openAddress (std::move (resource));
        }
        const auto choices = job.playbackSources ? job.playbackSources (job.source.provider) : std::vector<Resolver> {};
        if (choices.empty()) return { {}, {}, "Choose an enabled playback source for " + job.source.provider + ".", {}, {} };
        while (! *job.cancelled)
        {
            auto entry = resolve (job, choices, renew);
            if (! entry || *job.cancelled) break;
            if (entry->result.failed()) return { {}, {}, entry->result.getErrorMessage(), {}, {} };
            auto opened = openAddress (entry->resource);
            if (! opened.status || opened.status->failure() != RemoteStreamStatus::Failure::nonAudio)
                return opened;
            if (! allowFallback || job.sourceIndex + 1 == choices.size() || *job.cancelled)
            {
                const std::lock_guard lock (mutex);
                const auto found = resolved.find (resourceKey (job.source, job.resolverInstance));
                if (found != resolved.end() && found->second == entry) resolved.erase (found);
                return opened;
            }
            ++job.sourceIndex;
            renew = false;
        }
        return { {}, {}, "Remote playback cancelled.", {}, {} };
    }
    void preload (std::vector<TrackSource> targets)
    {
        const std::lock_guard lock (mutex);
        std::vector<std::shared_ptr<Preload>> next;
        for (const auto& source : targets)
        {
            if (! source.isRemote()) continue;
            const auto id = resourceKey (source, resolverInstance);
            if (std::any_of (next.begin(), next.end(), [&] (const auto& job)
                { return resourceKey (job->source, job->resolverInstance) == id; })) continue;
            const auto existing = std::find_if (preloads.begin(), preloads.end(), [&] (const auto& job)
                { return resourceKey (job->source, job->resolverInstance) == id && ! *job->cancelled; });
            if (existing != preloads.end()) next.push_back (*existing);
            else
            {
                auto job = std::make_shared<Preload>();
                job->source = source; job->playbackSources = playbackSources; job->resolverInstance = resolverInstance;
                next.push_back (std::move (job));
            }
        }
        for (auto& job : preloads)
            if (std::find (next.begin(), next.end(), job) == next.end())
            { *job->cancelled = true; retiredPreloads.push_back (job); }
        if (activePreload && ! activePreload->finished)
        {
            const auto first = std::find_if (next.begin(), next.end(), [] (const auto& item) { return ! item->finished; });
            if (first != next.end() && *first != activePreload)
            {
                const auto moved = std::find (next.begin(), next.end(), activePreload);
                if (moved != next.end())
                {
                    *activePreload->cancelled = true;
                    retiredPreloads.push_back (activePreload);
                    auto replacement = std::make_shared<Preload>();
                    replacement->source = activePreload->source;
                    replacement->playbackSources = playbackSources; replacement->resolverInstance = resolverInstance;
                    *moved = std::move (replacement);
                }
            }
        }
        preloads = std::move (next);
        pruneResolutions();
        if (! preloads.empty() || ! retiredPreloads.empty() || ! retiredRecentAudio.empty()) startPreloadWorker();
    }
    void runPreloads()
    {
        for (;;)
        {
            std::shared_ptr<Preload> job;
            std::vector<std::shared_ptr<Preload>> retired;
            std::vector<std::shared_ptr<RemoteAudioDownload>> retiredAudio;
            {
                std::unique_lock lock (mutex);
                retired.swap (retiredPreloads);
                retiredAudio.swap (retiredRecentAudio);
                if (stopping) { retired.insert (retired.end(), preloads.begin(), preloads.end()); preloads.clear(); }
                else
                    for (const auto& candidate : preloads)
                        if (! candidate->finished && ! *candidate->cancelled) { job = candidate; break; }
                activePreload = job;
                preloadBusy = job != nullptr || ! retired.empty() || ! retiredAudio.empty();
                if (! job && retired.empty() && retiredAudio.empty())
                {
                    if (stopping) break;
                    wake.wait_for (lock, std::chrono::milliseconds (50));
                    continue;
                }
            }
            retired.clear();
            retiredAudio.clear();
            if (! job)
            {
                const std::lock_guard lock (mutex);
                activePreload.reset();
                preloadBusy = false;
                wake.notify_all();
                continue;
            }
            const auto saved = savedAudio (job->source).stream != nullptr;
            auto opened = saved ? RemoteAudioCache::OpenResult {} : openRemote (*job, false, true, [&] (ResolvedMusicResource resource)
            {
                job->holdingAudio = true;
                auto input = cache.open (std::move (resource), job->cancelled, {}, true);
                job->holdingAudio = input.stream != nullptr;
                return input;
            });
            auto result = saved || opened.stream ? juce::Result::ok() : juce::Result::fail (opened.error);
            job->input = std::move (opened.stream);
            if (job->input)
            {
                std::array<char, 256 * 1024> bytes;
                auto& input = static_cast<RemoteAudioInputStream&> (*job->input);
                while (! *job->cancelled && ! input.isExhausted())
                    if (input.readForPreload (bytes.data(), static_cast<int> (bytes.size())) <= 0) break;
                if (const auto error = opened.status->getError(); error.isNotEmpty()) result = juce::Result::fail (error);
                else if (const auto optional = input.preloadError(); optional.isNotEmpty()) result = juce::Result::fail (optional);
            }
            {
                std::unique_lock lock (mutex);
                if (*job->cancelled)
                {
                    lock.unlock();
                    job->input.reset(); job->holdingAudio = false;
                    lock.lock();
                }
                job->finished = true;
                job->error = result.getErrorMessage();
                if (opened.status && opened.status->authorizationExpired()) resolved.erase (resourceKey (job->source, job->resolverInstance));
            }
            job.reset();
            {
                const std::lock_guard lock (mutex);
                activePreload.reset();
                preloadBusy = false;
                wake.notify_all();
            }
        }
    }
    std::shared_ptr<RemoteAudioDownload> handoffBytes;
    juce::String handoffKey;
    uint64_t handoffGeneration = 0;
    std::shared_ptr<Preload> activePreload;
    bool preloadBusy = false;
    std::vector<std::shared_ptr<Preload>> preloads, retiredPreloads;
    std::map<juce::String, std::shared_ptr<Resolution>> resolved;
    std::vector<RecentAudio> recentAudio;
    std::vector<std::shared_ptr<RemoteAudioDownload>> retiredRecentAudio;
    std::thread preloadThread;
    std::mutex mutex;
    std::condition_variable wake;
    std::vector<std::shared_ptr<Operation>> jobs;
    PlaybackSources playbackSources;
    juce::String resolverInstance;
    RemoteAudioCache cache;
    MusicSourceStore sources;
    WebDavOfflineStore offline;
    bool stopping = false;
    std::thread thread;
};

RemotePlaybackService::RemotePlaybackService (juce::File root, MusicSourceStore sources)
    : worker (std::make_shared<Worker> (root == juce::File {} ? ProductPaths::musicSourcesRoot().getChildFile ("Audio Cache") : root, std::move (sources)))
{
    worker->cache.setPressureHandler ([weak = std::weak_ptr (worker)] (const auto& identity, const auto& cancelled)
    {
        if (auto owner = weak.lock()) owner->yieldBackground (identity, cancelled);
    });
}
RemotePlaybackService::~RemotePlaybackService()
{
    worker->stop();
    ReaderCleanup::instance().retire ([owner = std::move (worker)]
    {
        if (owner->thread.joinable()) owner->thread.join();
        if (owner->preloadThread.joinable()) owner->preloadThread.join();
    });
}
void RemotePlaybackService::retireBackgroundWork (std::function<void()> join)
{
    ReaderCleanup::instance().retire (std::move (join));
}
void RemotePlaybackService::afterPendingCleanup (std::function<void()> callback)
{
    ReaderCleanup::instance().afterRetirement (std::move (callback));
}
void RemotePlaybackService::setResolver (Resolver resolver)
{
    setPlaybackSources ([single = std::move (resolver)] (const juce::String&) { return std::vector<Resolver> { single }; });
}
void RemotePlaybackService::setPlaybackSources (PlaybackSources playbackSources)
{
    const std::lock_guard lock (worker->mutex);
    worker->playbackSources = std::move (playbackSources);
    worker->resolverInstance = juce::Uuid().toString();
    worker->resolved.clear();
    for (auto& item : worker->recentAudio) worker->retiredRecentAudio.push_back (std::move (item.bytes));
    worker->recentAudio.clear();
    if (! worker->retiredRecentAudio.empty()) worker->startPreloadWorker();
}
void RemotePlaybackService::cancelAll (const TrackSource* preserveAddress)
{
    std::shared_ptr<RemoteAudioDownload> retired;
    {
        const std::lock_guard lock (worker->mutex);
        ++worker->handoffGeneration;
        const auto key = preserveAddress ? Worker::resourceKey (*preserveAddress, worker->resolverInstance) : juce::String {};
        std::shared_ptr<RemoteAudioDownload> keep;
        for (const auto& job : worker->jobs)
        {
            if (preserveAddress && Worker::resourceKey (job->source, job->resolverInstance) == key)
            {
                const std::lock_guard operationLock (job->mutex);
                if (job->bytes && ! *job->cancelled) keep = job->bytes;
            }
            *job->cancelled = true;
        }
        if (! keep && preserveAddress && worker->handoffKey == key) keep = worker->handoffBytes;
        retired = std::exchange (worker->handoffBytes, std::move (keep));
        worker->handoffKey = key;
        worker->pruneResolutions();
        worker->wake.notify_all();
    }
    if (retired) ReaderCleanup::instance().retire ([bytes = std::move (retired)] () mutable { bytes.reset(); });
}
PreparedAudioFactory RemotePlaybackService::reference (const TrackSource& source, PreparedAudioFormat known, std::function<std::optional<PreparedAudioFormat>()>* observed)
{
    auto metadata = std::make_shared<Metadata>();
    metadata->format = std::move (known);
    if (observed)
        *observed = [metadata]() -> std::optional<PreparedAudioFormat>
        {
            const std::lock_guard lock (metadata->mutex);
            if (! metadata->requested && ! metadata->format.targetSpecific && metadata->format.frames == 0)
                return std::nullopt;
            return metadata->format;
        };
    return [weak = std::weak_ptr (worker), source, metadata] (juce::AudioChannelSet layout)
    {
        if (const auto service = weak.lock())
        {
            { const std::lock_guard lock (metadata->mutex); metadata->requested = true; }
            return service->schedule (source, metadata, std::move (layout));
        }
        return std::shared_ptr<PreparedAudioReader>();
    };
}
std::shared_ptr<PreparedAudioReader> RemotePlaybackService::prepare (const TrackSource& source, double position, bool ratio, Callback cb, juce::AudioChannelSet layout, PreparedAudioFormat expected)
{
    auto metadata = std::make_shared<Metadata>();
    metadata->format = std::move (expected);
    return worker->schedule (source, std::move (metadata), std::move (layout), std::move (cb), position, ratio);
}

RemoteAudioCache RemotePlaybackService::cacheForMaintenance() const { return worker->cache; }

SystemMediaFactory RemotePlaybackService::systemReference (const TrackSource& source)
{
    if (! source.isRemote()) return {};
    return [weak = std::weak_ptr (worker), source]() -> std::shared_ptr<PreparedSystemMedia>
    {
        if (const auto service = weak.lock()) return service->scheduleSystem (source);
        return {};
    };
}

void RemotePlaybackService::setPreloadTargets (std::vector<TrackSource> targets) { worker->preload (std::move (targets)); }
void RemotePlaybackService::clearPreloads (const std::function<bool(const TrackSource&)>& affected)
{
    const std::lock_guard lock (worker->mutex);
    std::erase_if (worker->preloads, [&] (const auto& job)
    {
        if (affected && ! affected (job->source)) return false;
        *job->cancelled = true;
        worker->resolved.erase (Worker::resourceKey (job->source, job->resolverInstance));
        worker->retiredPreloads.push_back (job);
        return true;
    });
    std::erase_if (worker->recentAudio, [&] (auto& item)
    {
        if (affected && ! affected (item.source)) return false;
        worker->resolved.erase (item.key);
        worker->retiredRecentAudio.push_back (std::move (item.bytes));
        return true;
    });
    if (! worker->retiredPreloads.empty() || ! worker->retiredRecentAudio.empty()) worker->startPreloadWorker();
    worker->wake.notify_all();
}
RemotePlaybackService::PreloadStatus RemotePlaybackService::preloadStatus() const
{
    const std::lock_guard lock (worker->mutex);
    PreloadStatus result;
    result.total = static_cast<int> (worker->preloads.size());
    for (const auto& job : worker->preloads)
    {
        if (job->finished && job->error.isEmpty()) ++result.completed;
        if (job->error.isNotEmpty()) result.error = job->error;
    }
    return result;
}

std::function<void(const std::atomic_bool&)> RemotePlaybackService::preloadCleanup() const
{
    return [owner = worker] (const std::atomic_bool& cancelled)
    {
        std::unique_lock lock (owner->mutex);
        while (! cancelled && (owner->preloadBusy || ! owner->retiredPreloads.empty() || ! owner->retiredRecentAudio.empty()))
            owner->wake.wait_for (lock, std::chrono::milliseconds (20));
    };
}
