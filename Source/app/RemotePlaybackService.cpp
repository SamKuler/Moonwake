#include "RemotePlaybackService.h"
#include "app/ProductPaths.h"
#include "audio/OutputLayout.h"
#include "audio/ObjectAudioReader.h"
#include "sources/MusicSourceStore.h"
#include <juce_events/juce_events.h>
#include <condition_variable>
#include <thread>
#include <array>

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
struct Operation
{
    TrackSource source;
    juce::AudioChannelSet layout;
    Resolver resolver;
    juce::String resolverInstance;
    std::shared_ptr<Metadata> metadata;
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool> (false);
    std::mutex mutex;
    std::shared_ptr<RemoteStreamStatus> status = std::make_shared<RemoteStreamStatus>();
    AddressRenewals renewals;
    std::unique_ptr<juce::TimeSliceThread> objectDecoding;
    std::unique_ptr<juce::BufferingAudioReader> pcm;
    bool systemMedia = false, systemReady = false;
    juce::String systemSuffix { ".audio" };
    juce::File systemFile;
    std::unique_ptr<juce::TemporaryFile> systemTemporary;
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
class SystemMediaLease final : public PreparedSystemMedia
{
public:
    explicit SystemMediaLease (std::shared_ptr<Operation> value) : operation (std::move (value)) {}
    ~SystemMediaLease() override { *operation->cancelled = true; }
    PreparedSystemMediaStatus poll() const override
    {
        const std::lock_guard lock (operation->mutex);
        if (*operation->cancelled) return { false, {}, "System playback preparation cancelled." };
        if (operation->needsRenewal()) return {};
        return { operation->systemReady, operation->systemFile, operation->status->getError() };
    }
private:
    std::shared_ptr<Operation> operation;
};
class Lease final : public PreparedAudioReader
{
public:
    explicit Lease (std::shared_ptr<Operation> o) : operation (std::move (o)) {}
    ~Lease() override { *operation->cancelled = true; }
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
    Worker (juce::File root, MusicSourceStore store) : cache (std::move (root)), sources (std::move (store)) {}
    void stop()
    {
        {
            const std::lock_guard lock (mutex);
            stopping = true;
            for (auto& job : jobs) *job->cancelled = true;
        }
        wake.notify_one();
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
            job->resolver = resolver;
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
        formats.registerBasicFormats();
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
                std::unique_ptr<juce::BufferingAudioReader> retired;
                { const std::lock_guard lock (job->mutex); retired = std::move (job->pcm); }
                continue;
            }
            if (job->needsRenewal())
            {
                std::unique_ptr<juce::BufferingAudioReader> retired;
                {
                    const std::lock_guard lock (job->mutex);
                    ++job->renewals.attempts;
                    retired = std::move (job->pcm);
                    job->status = std::make_shared<RemoteStreamStatus>();
                }
            }
            open (job, formats, decoding);
        }
        decoding.stopThread (-1);
    }
    void open (const std::shared_ptr<Operation>& job, juce::AudioFormatManager& formats, juce::TimeSliceThread& decoding)
    {
        auto failure = [&] (juce::String error)
        {
            { const std::lock_guard lock (job->mutex); job->status->fail (error); }
            job->post ({ true, -1, 0, std::move (error) });
        };
        RemoteAudioCache::OpenResult input;
        if (job->source.kind == TrackSource::Kind::local)
        {
            const juce::File file (job->source.path);
            input.status = std::make_shared<RemoteStreamStatus>();
            input.representation.url = file.getFullPathName();
            input.representation.length = file.getSize();
            input.representation.sourceVersion = file.getFullPathName();
            input.representation.strongTag = juce::String (file.getLastModificationTime().toMilliseconds());
        }
        else
        {
            ResolvedMusicResource resource;
            auto result = job->source.kind == TrackSource::Kind::webdav
                ? resolveWebDav (sources, job->source, resource)
                : (job->resolver ? job->resolver (job->source, *job->cancelled, resource)
                                 : juce::Result::fail ("This music source is unavailable."));
            if (result.failed()) { failure (result.getErrorMessage()); return; }
            if (*job->cancelled) return;
            resource.identity = job->source.identity();
            if (resource.identity.isNotEmpty() && job->source.kind == TrackSource::Kind::catalog)
                resource.identity += "\n" + job->resolverInstance;
            if (job->systemMedia)
            {
                const auto filename = juce::File::createLegalFileName (resource.url.getFileName());
                if (filename.containsChar ('.')) job->systemSuffix = filename.fromLastOccurrenceOf (".", true, false);
            }
            // The compressed stream may outlive preparation and continues on the PCM thread.
            input = cache.open (std::move (resource), job->cancelled,
                [weak = std::weak_ptr (job), last = -1] (juce::int64 bytes, juce::int64 total) mutable
                {
                    if (auto op = weak.lock(); op && op->callback && ! op->published && total > 0)
                    {
                        const int step = static_cast<int> (20.0 * static_cast<double> (bytes) / static_cast<double> (total));
                        if (step != last) { last = step; op->post ({ false, step / 20.0, 0, {} }); }
                    }
                });
        }
        if (job->source.isRemote() && ! input.stream) { failure (input.error); return; }
        if (job->representation && ! job->representation->matches (input.representation))
        { failure ("The renewed address could not verify the original audio version and length."); return; }
        {
            const std::lock_guard lock (job->mutex);
            job->representation = input.representation;
            job->status = input.status;
        }
        if (job->systemMedia)
        {
            RemoteAudioCache::Usage usage;
            const auto inspected = cache.inspectUsage (false, *job->cancelled, usage);
            if (inspected.failed()) { failure (inspected.getErrorMessage()); return; }
            const auto length = input.representation.length;
            if (length <= 0 || length > usage.limit)
            { failure ("The original audio exceeds the configured cache budget for system playback."); return; }
            auto temporary = std::make_unique<juce::TemporaryFile> (job->systemSuffix);
            auto output = temporary->getFile().createOutputStream();
            if (! output || output->failedToOpen())
            { failure ("Could not prepare the original media file for system playback."); return; }
            std::array<char, 65536> bytes;
            juce::int64 written = 0;
            while (! *job->cancelled && written < length)
            {
                const auto count = input.stream->read (bytes.data(), static_cast<int> (juce::jmin (length - written, juce::int64 (bytes.size()))));
                if (count <= 0 || ! output->write (bytes.data(), static_cast<size_t> (count)))
                {
                    const auto error = input.status->getError();
                    failure (error.isNotEmpty() ? error : "Could not copy the complete original audio for system playback.");
                    return;
                }
                written += count;
            }
            if (*job->cancelled) return;
            output->flush();
            if (output->getStatus().failed()) { failure (output->getStatus().getErrorMessage()); return; }
            output.reset();
            if (const auto error = input.status->getError(); error.isNotEmpty()) { failure (error); return; }
            const std::lock_guard lock (job->mutex);
            job->systemFile = temporary->getFile();
            job->systemTemporary = std::move (temporary);
            job->systemReady = true;
            return;
        }
        const auto cancel = [flag = job->cancelled] { return flag->load(); };
        const auto report = [status = input.status] (juce::String message) { status->fail (std::move (message)); };
        auto opened = job->source.kind == TrackSource::Kind::local
            ? ObjectAudio::open (formats, juce::File (job->source.path), job->layout, cancel, report)
            : ObjectAudio::open (formats, std::move (input.stream), job->layout, cancel, report);
        if (job->needsRenewal()) return;
        if (opened.error.isNotEmpty()) { failure (opened.error); return; }
        auto raw = std::move (opened.reader);
        if (const auto e = input.status->getError(); e.isNotEmpty()) { failure (e); return; }
        if (! raw || raw->numChannels == 0 || raw->numChannels > maximumOutputChannels
            || ! std::isfinite (raw->sampleRate) || raw->sampleRate <= 0 || raw->lengthInSamples <= 0)
        { failure ("The remote audio format or channel layout is unsupported."); return; }
        PreparedAudioFormat meta { ChannelMappedAudioSource::getUsableSourceLayout (*raw), raw->sampleRate, raw->lengthInSamples, opened.objectScene, opened.programme, raw->getFormatName(), opened.sourceChannels };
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
            job->pcm = std::move (reader);
        }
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
    std::mutex mutex;
    std::condition_variable wake;
    std::vector<std::shared_ptr<Operation>> jobs;
    Resolver resolver;
    juce::String resolverInstance;
    RemoteAudioCache cache;
    MusicSourceStore sources;
    bool stopping = false;
    std::thread thread;
};

RemotePlaybackService::RemotePlaybackService (juce::File root, MusicSourceStore sources)
    : worker (std::make_shared<Worker> (root == juce::File {} ? ProductPaths::musicSourcesRoot().getChildFile ("Audio Cache") : root, std::move (sources))) {}
RemotePlaybackService::~RemotePlaybackService()
{
    worker->stop();
    if (worker->thread.joinable())
        ReaderCleanup::instance().retire ([owner = std::move (worker)] { owner->thread.join(); });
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
    const std::lock_guard lock (worker->mutex);
    worker->resolver = std::move (resolver);
    worker->resolverInstance = juce::Uuid().toString();
}
void RemotePlaybackService::cancelAll()
{
    const std::lock_guard lock (worker->mutex);
    for (const auto& job : worker->jobs) *job->cancelled = true;
    worker->wake.notify_one();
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
