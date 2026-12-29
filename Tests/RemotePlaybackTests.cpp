#include "app/PlayerController.h"
#include "app/PlayerMusicSources.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/LoopbackHttp.h"
#include "fixtures/TrackMetadataFixtures.h"
#include "fixtures/WavServer.h"
#include "i18n/TranslationManager.h"
#include "sources/RemoteAudioCache.h"
#include "sources/RemoteAudioInputStream.h"
#include "sources/WebDavOfflineStore.h"
#if JUCE_MAC
 #include <sys/socket.h>
#endif
#include "fixtures/TemporaryDirectoryCleanup.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <future>
#include <filesystem>
#include <thread>

namespace
{
#if JUCE_MAC
class OfflinePlayer final : public PlayerController
{
public:
    using PlayerController::PlayerController;
    std::vector<LiveInputDevice> getAudioInputDevices() const override { return { { "fixture-input", "Fixture", 2, false } }; }
};

bool pumpUntil (const std::function<bool()>& finished)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 4000;
    while (! finished() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return finished();
}

class GatedPcm final : public PreparedAudioReader
{
public:
    GatedPcm (int n, float level, bool gate = false) : frames (n), value (level), blocked (gate) {}
    PreparedAudioFormat format() const override { return { juce::AudioChannelSet::stereo(), 48000, frames }; }
    juce::String error() const override { return failed ? "Retired source failed." : juce::String(); }
    PreparedRead read (juce::AudioBuffer<float>& pcm, juce::int64, int count) override
    {
        requested.signal();
        if (failed) return PreparedRead::failed;
        if (blocked) return PreparedRead::pending;
        for (int ch = 0; ch < pcm.getNumChannels(); ++ch)
            std::fill_n (pcm.getWritePointer (ch), count, value);
        return PreparedRead::ready;
    }
    AudioPlaybackItem item (uint64_t token, const std::shared_ptr<GatedPcm>& self)
    {
        AudioPlaybackItem result { {}, token };
        result.openRemote = [self] (juce::AudioChannelSet) { return self; };
        return result;
    }
    int frames;
    float value;
    std::atomic_bool blocked, failed {};
    juce::WaitableEvent requested;
};

struct ProbeFormat final : juce::WavAudioFormat
{
    struct Reader final : juce::AudioFormatReader
    {
        Reader (juce::InputStream* in, ProbeFormat& p) : AudioFormatReader (in, "Thread probe"), probe (p)
        {
            sampleRate = 48000; numChannels = 2; lengthInSamples = 480000; bitsPerSample = 32; usesFloatingPointData = true;
        }
        bool readSamples (int* const* dest, int channels, int offset, juce::int64, int n) override
        {
            if (probe.observe)
            {
                if (std::this_thread::get_id() == probe.control) probe.controlRead = true;
                else probe.produced.signal();
            }
            for (int ch = 0; ch < channels; ++ch)
                if (dest[ch]) std::fill_n (reinterpret_cast<float*> (dest[ch]) + offset, n, 0.25f);
            return true;
        }
        ProbeFormat& probe;
    };
    juce::AudioFormatReader* createReaderFor (juce::InputStream* in, bool) override { return new Reader (in, *this); }
    std::thread::id control = std::this_thread::get_id();
    std::atomic_bool observe {}, controlRead {};
    juce::WaitableEvent produced;
};

class WebDavOfflineValidatorTests final : public juce::UnitTest
{
public:
    WebDavOfflineValidatorTests() : UnitTest ("WebDAV offline validators", "sources") {}

    void runTest() override
    {
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        const juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        const MusicSourceStore store (root.getChildFile ("sources.xml"));
        const WebDavOfflineStore offline (store);
        const WavServer original (4096);
        constexpr auto lastModified = "Wed, 21 Oct 2015 07:28:00 GMT";
        const auto recordedDate = WebDavClient::lastModified (lastModified);
        const std::atomic_bool live {};

        struct Case
        {
            const char* name;
            const char* expectedTag;
            juce::int64 expectedDate;
            const char* headers;
            bool sendPrecondition, succeeds;
            bool responseHasLength = true;
        };
        const std::array cases {
            Case { "An ignored strong precondition cannot label unverified audio", "\"v2\"", 0, "", true, false },
            Case { "A recording registered with a weak tag needs a matching response tag", "W/\"v2\"", 0, "", false, false },
            Case { "A recording registered with a modification date needs response evidence", "", recordedDate, "", false, false },
            Case { "A matching weak response tag can verify the saved library tag", "W/\"v2\"", 0, "ETag: W/\"v2\"\r\n", false, true },
            Case { "A matching response date verifies date-only records", "", recordedDate,
                   "Last-Modified: Wed, 21 Oct 2015 07:28:00 GMT\r\n", false, true },
            Case { "A strong response tag verifies the audio when only the date is omitted", "\"v2\"", recordedDate,
                   "ETag: \"v2\"\r\n", true, true },
            Case { "A recording with no previously known validators still downloads", "", 0, "", false, true },
            Case { "A known WebDAV size verifies a response without Content-Length", "", 0, "", false, true, false },
        };
        for (const auto& item : cases)
        {
            beginTest (item.name);
            LoopbackHttp response ([&] (juce::StreamingSocket& socket)
            {
                const int yes = 1;
                setsockopt (socket.getRawSocketHandle(), SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof (yes));
                auto headers = juce::String ("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: audio/wav\r\n");
                if (item.responseHasLength)
                    headers += "Content-Length: " + juce::String (original.alternate.getSize()) + "\r\n";
                headers += juce::String (item.headers) + "\r\n";
                socket.write (headers.toRawUTF8(), static_cast<int> (headers.getNumBytesAsUTF8()));
                socket.write (original.alternate.getData(), static_cast<int> (original.alternate.getSize()));
            });
            const WebDavConnection connection { "versioned", "Fixture", response.address() };
            MusicSourceConfiguration configuration;
            configuration.webDavConnections.push_back (connection);
            expect (store.save (configuration).wasOk());
            TrackSource source;
            source.kind = TrackSource::Kind::webdav;
            source.connectionId = connection.id;
            source.path = "music.wav";
            source.etag = item.expectedTag;
            source.modifiedAtMs = item.expectedDate;
            source.sizeBytes = static_cast<juce::int64> (original.wav.getDataSize());
            const auto result = std::async (std::launch::async, [&]
            {
                return offline.save (connection, source, "track", "Recording", SourceCredentials {}, live);
            }).get();
            expect (result.wasOk() == item.succeeds, result.getErrorMessage());
            const auto sent = response.waitForRequest();
            expect (sent.startsWith ("GET /music.wav "));
            expect (sent.containsIgnoreCase ("\r\nIf-Match: \"v2\"\r\n") == item.sendPrecondition);
            auto saved = offline.open (source);
            expect ((saved.stream != nullptr) == item.succeeds);
            if (saved.stream)
            {
                expect (saved.stream->setPosition (44));
                expectEquals (saved.stream->readShort(), static_cast<short> (WavServer::sample (0) + 333));
                saved.stream.reset();
                expect (offline.remove (WebDavOfflineStore::trackKey (connection, source)).wasOk());
            }
        }

        beginTest ("A close-delimited truncated FLAC cannot publish without a known length");
        juce::MemoryBlock audio;
        juce::FlacAudioFormat format;
        std::unique_ptr<juce::OutputStream> output = std::make_unique<juce::MemoryOutputStream> (audio, false);
        auto writer = format.createWriterFor (output, juce::AudioFormatWriterOptions {}
            .withSampleRate (48000).withNumChannels (1).withBitsPerSample (16));
        expect (writer != nullptr);
        if (! writer) return;
        juce::AudioBuffer<float> samples (1, 24000);
        for (int frame = 0; frame < samples.getNumSamples(); ++frame)
            samples.setSample (0, frame, WavServer::sample (frame) / 32768.0f);
        expect (writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples()));
        writer.reset();
        expect (audio.getSize() > 64);
        if (audio.getSize() <= 64) return;

        LoopbackHttp truncated ([&] (juce::StreamingSocket& socket)
        {
            const int yes = 1;
            setsockopt (socket.getRawSocketHandle(), SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof (yes));
            constexpr auto headers = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: audio/flac\r\n\r\n";
            socket.write (headers, static_cast<int> (std::strlen (headers)));
            socket.write (audio.getData(), static_cast<int> (audio.getSize() - 32));
        });
        const WebDavConnection connection { "versioned", "Fixture", truncated.address() };
        TrackSource source;
        source.kind = TrackSource::Kind::webdav;
        source.connectionId = connection.id;
        source.path = "music.flac";
        const auto result = std::async (std::launch::async, [&]
        {
            return offline.save (connection, source, "track", "Recording", SourceCredentials {}, live);
        }).get();
        expect (result.failed());
        expect (offline.entries().empty());
    }
} webDavOfflineValidatorTests;

// Wait for the sink before closing the socket. URLSession may otherwise report
// the disconnect without delivering any of the bytes already sent by the peer.
void interruptWebDavTransfer (juce::UnitTest& test, WavServer& server, const WebDavOfflineStore& archive,
                               const WebDavConnection& connection, const TrackSource& source, const TrackItem& track)
{
    const auto prefix = static_cast<int> (server.wav.getDataSize() / 2);
    server.truncated = true;
    server.gateAfterBytes = prefix;
    server.gateBody = true;
    juce::WaitableEvent received;
    auto transfer = std::async (std::launch::async, [&]
    {
        const std::atomic_bool live {};
        return archive.save (connection, source, track.libraryId, track.title, SourceCredentials {}, live,
            [&] (juce::int64 written, juce::int64) { if (written == prefix) received.signal(); });
    });
    const auto delivered = received.wait (3000);
    server.gateBody = false;
    const auto result = transfer.get();
    server.gateAfterBytes = 0;
    server.truncated = false;
    test.expect (delivered, result.getErrorMessage());
    test.expect (result.failed());
}

class WebDavOfflineQueueTests final : public juce::UnitTest
{
public:
    WebDavOfflineQueueTests() : UnitTest ("WebDAV offline download queue", "sources") {}
    void runTest() override
    {
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        const juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        const MusicSourceStore store (root.getChildFile ("sources.xml"));
        beginTest ("A cold retry fetches only the missing suffix and preserves every audio byte");
        WavServer server (120000);
        const WebDavConnection connection { "offline", "Fixture", server.resource().url.toString (true).upToLastOccurrenceOf ("/", false, false) };
        MusicSourceConfiguration config;
        config.webDavConnections.push_back (connection);
        expect (store.save (config).wasOk());
        TrackItem track;
        track.id = track.libraryId = track.title = "first";
        track.source.kind = TrackSource::Kind::webdav;
        track.source.connectionId = connection.id;
        track.source.path = "first.wav";
        track.source.etag = "\"v1\"";
        track.source.sizeBytes = static_cast<juce::int64> (server.wav.getDataSize());
        const auto key = WebDavOfflineStore::trackKey (connection, track.source);
        const WebDavOfflineStore archive (store);
        const auto save = [&]
        {
            return std::async (std::launch::async, [&]
            {
                const std::atomic_bool live {};
                return WebDavOfflineStore (store).save (connection, track.source, track.libraryId, track.title, SourceCredentials {}, live);
            }).get();
        };
        const auto interrupt = [&]
        {
            interruptWebDavTransfer (*this, server, archive, connection, track.source, track);
            expect (! archive.open (track.source).stream);
            expect (archive.recoverInterruptedWrites().wasOk());
            expect (archive.partial (key).has_value());
        };
        interrupt();
        const auto received = server.bytes.load();
        expect (received > 0 && received < track.source.sizeBytes);
        {
            OfflinePlayer cold (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"), root.getChildFile ("cache"), store);
            cold.importPreparedTracks ({ { true, track, {}, {} } }, "all");
            auto& actions = cold.musicSources();
            expect (pumpUntil ([&] { return ! actions.view().offlineBusy; }));
            expectEquals (static_cast<int> (actions.view().offlineDownloads.size()), 1);
            actions.retryOffline (key);
            expect (pumpUntil ([&] { return ! actions.view().offlineBusy; }));
            expect (actions.canPlayOffline (key), actions.view().offlineStatus);
        }
        expectEquals (server.farRequests.load(), 1);
        expectEquals (server.bytes.load(), static_cast<int> (server.wav.getDataSize()));
        expect (! archive.partial (key));
        const auto checkAudio = [&]
        {
            auto saved = archive.open (track.source);
            expect (saved.stream != nullptr);
            if (! saved.stream) return;
            juce::MemoryBlock data;
            saved.stream->readIntoMemoryBlock (data);
            expect (data.matches (server.wav.getData(), server.wav.getDataSize()));
        };
        checkAudio();
        expect (archive.remove (key).wasOk());

        beginTest ("Malformed ranges, changed representations and mismatched validators cannot publish a splice");
        for (auto* toggle : { &server.malformed, &server.changed, &server.canonical })
        {
            interrupt();
            *toggle = true;
            expect (save().failed());
            *toggle = false;
            expect (! archive.open (track.source).stream);
            expect (! archive.partial (key));
        }
        beginTest ("A full response to a range request replaces the staged prefix");
        interrupt();
        server.ignore = true;
        expect (save().wasOk());
        server.ignore = false;
        checkAudio();
        expect (archive.remove (key).wasOk());

        beginTest ("Local prefix corruption forces a full download");
        interrupt();
        {
            const auto partialFile = store.offlineAudioDirectory().getChildFile ("partial-" + key).getChildFile ("audio.wav");
            juce::FileOutputStream damage (partialFile);
            expect (damage.setPosition (100) && damage.writeInt (0));
        }
        const auto requests = server.initialRequests.load();
        expect (save().wasOk());
        expectEquals (server.initialRequests.load(), requests + 1);
        checkAudio();
        expect (archive.remove (key).wasOk());

        beginTest ("Weak versions cannot authorize partial downloads");
        server.weak = true;
        track.source.etag = "W/\"v1\"";
        interruptWebDavTransfer (*this, server, archive, connection, track.source, track);
        expect (! archive.partial (key));
        server.weak = false;
        track.source.etag = "\"v1\"";

        beginTest ("Append and deduplicate batches, cancel the active item, continue past failure, and retry both");
        OfflinePlayer player (std::make_unique<LibraryAudioBackend>(), {}, root.getChildFile ("covers"), root.getChildFile ("cache"), store);
        auto& sources = player.musicSources();
        auto second = track, third = track;
        second.id = second.title = second.libraryId = "second";
        second.source.path = "second.wav";
        second.source.etag = "\"v2\"";
        third.id = third.title = third.libraryId = "third";
        third.source.path = "third.wav";
        const auto secondKey = WebDavOfflineStore::trackKey (connection, second.source);
        const auto before = server.requests.load();
        server.gateAfterBytes = 64 * 1024;
        server.gateBody = true;
        int completed = 0;
        sources.saveOffline ({ track }, [&] (const auto&, bool failed) { expect (! failed); ++completed; });
        expect (pumpUntil ([&] { return sources.view().offlineProgress > 0; }));
        sources.saveOffline ({ track, second, third, third }, [&] (const auto&, bool failed) { expect (failed); ++completed; });
        expectEquals (static_cast<int> (sources.view().offlineDownloads.size()), 3);
        expect (! sources.canSaveOffline (third));
        sources.cancelOffline (key);
        expect (pumpUntil ([&] { return completed == 1; }));
        server.gateBody = false;
        expect (pumpUntil ([&] { return completed == 2 && ! sources.view().offlineBusy; }));
        expectEquals (server.requests.load(), before + 3);
        expectEquals (static_cast<int> (sources.view().offlineRecordings.size()), 1);
        expect (sources.savedOfflineKey (third).isNotEmpty());
        expect (archive.partial (key).has_value());
        expectEquals (static_cast<int> (sources.view().offlineDownloads.size()), 2);
        sources.retryOffline (key);
        expect (pumpUntil ([&] { return ! sources.view().offlineBusy; }));
        checkAudio();
        server.changed = true;
        sources.retryOffline (secondKey);
        expect (pumpUntil ([&] { return ! sources.view().offlineBusy; }));
        expect (sources.view().offlineDownloads.empty());
        expectEquals (static_cast<int> (sources.view().offlineRecordings.size()), 3);
        expectEquals (completed, 2);

        beginTest ("Cancel all stops waiting requests and discarding a partial update preserves the published copy");
        auto replacement = track, waiting = second;
        replacement.source.etag = "\"v2\"";
        waiting.id = waiting.libraryId = "waiting";
        waiting.source.path = "waiting.wav";
        const auto prior = server.requests.load();
        server.gateBody = true;
        sources.saveOffline ({ replacement, waiting });
        expect (pumpUntil ([&] { return sources.view().offlineProgress > 0; }));
        sources.cancelOffline();
        expect (pumpUntil ([&] { return ! sources.view().offlineBusy; }));
        server.gateBody = false;
        expectEquals (server.requests.load(), prior + 1);
        expectEquals (static_cast<int> (sources.view().offlineDownloads.size()), 2);
        expect (archive.partial (key).has_value());
        sources.discardOfflineDownload (key);
        expect (pumpUntil ([&] { return ! sources.view().offlineBusy; }));
        expect (! archive.partial (key));
        expectEquals (static_cast<int> (sources.view().offlineDownloads.size()), 1);
        checkAudio();
    }
} webDavOfflineQueueTests;

class RemoteTaggedPlaybackTests final : public juce::UnitTest
{
    static void serveTaggedMp3 (WavServer& server)
    {
        auto& out = server.wav;
        out.reset();
        server.genericMime = true;
        // Leave two complete cache pages inside an APIC frame. A range reader
        // can reach the MPEG frames without ever requesting these pages.
        constexpr int picture = 3 * RemoteAudioDownload::blockSize;
        out.write ("ID3", 3);
        out.writeByte (3);
        out.writeShort (0);
        for (int shift : { 21, 14, 7, 0 })
            out.writeByte (static_cast<char> (((picture + 10) >> shift) & 0x7f));
        out.write ("APIC", 4);
        out.writeIntBigEndian (picture);
        out.writeShort (0);
        out.write ("\0image/jpeg\0\3\0", 14);
        out.writeRepeatedByte (0x55, picture - 14);
        const auto mp3 = trackMetadataFixtures::mp3();
        out.write (mp3.getData(), mp3.getSize());
    }

public:
    RemoteTaggedPlaybackTests() : UnitTest ("RemotePlayback ID3", "sources") {}

    void runTest() override
    {
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        MusicSourceStore store (root.getChildFile ("sources.xml"));
        TrackSource track;
        track.kind = TrackSource::Kind::catalog;
        track.provider = "fixture";
        track.itemId = "tagged";
        const auto stereo = juce::AudioChannelSet::stereo();
        juce::AudioBuffer<float> pcm (2, 512);

        beginTest ("Decoding tagged MP3 over HTTP skips cover-only ranges and leaves original media intact");
        WavServer tagged (0);
        serveTaggedMp3 (tagged);
        const auto resolve = [&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            resource = tagged.resource();
            resource.url = juce::URL ("http://127.0.0.1:" + juce::String (tagged.listener.getBoundPort()) + "/stream");
            return juce::Result::ok();
        };
        {
            RemotePlaybackService service (root.getChildFile ("playing"), store);
            service.setResolver (resolve);
            auto reader = service.reference (track) (stereo);
            expect (pumpUntil ([&] { return reader->format().frames > 0 || reader->error().isNotEmpty(); }));
            expectEquals (reader->format().sourceFormatName, juce::String ("MP3"));
            // The short 32 kbps stream includes a VBR header. Counting the picture
            // would put it orders of magnitude above the encoded audio.
            const auto rate = reader->format().estimatedKbps;
            expect (rate > 0 && rate < 64);
            expect (pumpUntil ([&] { return reader->read (pcm, 2048, 512) == PreparedRead::ready; }), reader->error());
            expectWithinAbsoluteError (reader->format().sampleRate, 44100.0, .01);
            expect (tagged.bytes.load() < 2 * RemoteAudioDownload::blockSize,
                    "Playback unnecessarily read the cover: " + juce::String (tagged.bytes.load()) + " bytes");
            auto original = service.systemReference (track)();
            expect (pumpUntil ([&] { return original->poll().ready || original->poll().error.isNotEmpty(); }));
            auto media = original->poll().media.stream;
            expect (media != nullptr);
            if (media)
            {
                std::array<char, 10> first {};
                expectEquals (media->readAt (0, first.data(), static_cast<int> (first.size()), nullptr), 10);
                expect (std::memcmp (first.data(), tagged.wav.getData(), first.size()) == 0);
            }
        }

        beginTest ("Next can decode another track while the tagged source withholds its audio range");
        WavServer next (8192);
        tagged.holdFar = true;
        tagged.farBlocked.reset();
        {
            RemotePlaybackService service (root.getChildFile ("switching"), store);
            service.setResolver ([&] (const TrackSource& item, const std::atomic_bool& cancel, ResolvedMusicResource& resource)
            {
                if (item.itemId == track.itemId) return resolve (item, cancel, resource);
                resource = next.resource ("next");
                return juce::Result::ok();
            });
            auto reader = service.reference (track) (stereo);
            expect (tagged.farBlocked.wait (3000));
            reader.reset();
            auto following = track;
            following.itemId = "next";
            reader = service.reference (following) (stereo);
            expect (pumpUntil ([&] { return reader->read (pcm, 512, 512) == PreparedRead::ready; }));
            expectWithinAbsoluteError (pcm.getSample (0, 0), WavServer::sample (512) / 32768.0f, .0001f);
        }

        beginTest ("Closing while the first post-tag range is stalled drains the remote reader");
        tagged.farBlocked.reset();
        {
            RemotePlaybackService service (root.getChildFile ("stopping"), store);
            service.setResolver (resolve);
            auto reader = service.reference (track) (stereo);
            expect (tagged.farBlocked.wait (3000));
        }
        auto drained = std::make_shared<bool> (false);
        RemotePlaybackService::afterPendingCleanup ([drained] { *drained = true; });
        expect (pumpUntil ([&] { return *drained; }), "The HTTP server was still waiting when cleanup was requested");
        tagged.holdFar = false;
    }
} remoteTaggedPlaybackTests;

class RemoteResponseTests final : public juce::UnitTest
{
public:
    RemoteResponseTests() : UnitTest ("Remote audio response validation", "sources") {}
    void runTest() override
    {
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (root); } };
        RemoteAudioCache cache (root);
        const auto cancel = std::make_shared<std::atomic_bool> (false);
        const auto open = [&] (LoopbackHttp& server)
        {
            ResolvedMusicResource resource;
            resource.url = juce::URL (server.address() + "/song.mp3");
            resource.identity = "test";
            resource.mimeType = "audio/mpeg";
            return cache.open (resource, cancel);
        };
        beginTest ("A successful HTTP response containing a web page never enters playback or the disk cache");
        {
            LoopbackHttp html (LoopbackHttp::reply ("200 OK", "<!DOCTYPE html><html>Unavailable</html>",
                                                    "Content-Type: text/html; charset=UTF-8\r\n"));
            const auto result = open (html);
            expect (! result.stream && result.error.isNotEmpty());
        }
        beginTest ("Error documents disguised as audio are rejected even across fragmented writes");
        {
            LoopbackHttp split ([] (juce::StreamingSocket& socket)
            {
                const juce::String body = " \r\n  {\"error\":\"missing\"}";
                const auto head = "HTTP/1.1 200 OK\r\nContent-Type: audio/mpeg\r\nConnection: close\r\nContent-Length: "
                                + juce::String (body.getNumBytesAsUTF8()) + "\r\n\r\n";
                socket.write (head.toRawUTF8(), static_cast<int> (head.getNumBytesAsUTF8()));
                socket.write (body.toRawUTF8(), 6);
                juce::Thread::sleep (10);
                socket.write (body.toRawUTF8() + 6, static_cast<int> (body.getNumBytesAsUTF8()) - 6);
            });
            const auto result = open (split);
            expect (! result.stream && result.error.isNotEmpty());
        }
        RemoteAudioCache::Usage usage;
        expect (cache.inspectUsage (false, *cancel, usage).wasOk() && usage.used == 0);
        expect (root.findChildFiles (juce::File::findFiles, false).isEmpty());

        beginTest ("A plain error message with no MIME or length stays out of the cache");
        {
            LoopbackHttp text ([] (juce::StreamingSocket& socket)
            {
                const auto reply = juce::String ("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nRecording unavailable");
                socket.write (reply.toRawUTF8(), static_cast<int> (reply.getNumBytesAsUTF8()));
            });
            const auto result = open (text);
            expect (! result.stream && result.status && result.status->failure() == RemoteStreamStatus::Failure::nonAudio);
            expect (cache.inspectUsage (false, *cancel, usage).wasOk() && usage.used == 0);
        }

        beginTest ("A preload and system playback share the successful alternate without renewing the failed source");
        TrackSource track;
        track.kind = TrackSource::Kind::catalog;
        track.provider = "fixture";
        track.itemId = "song";
        using Choice = RemotePlaybackService::PlaybackSource;
        const auto candidate = [] (ResolvedMusicResource resource, std::atomic_int& calls, juce::String name = {}) -> Choice
        {
            return { name, [resource, &calls] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& out)
            {
                ++calls;
                out = resource;
                return juce::Result::ok();
            } };
        };
        {
            LoopbackHttp error (LoopbackHttp::reply ("200 OK", "{}", "Content-Type: application/json\r\n"));
            WavServer server (8192);
            std::atomic_int primary {}, backup {};
            ResolvedMusicResource page;
            page.url = juce::URL (error.address());
            RemotePlaybackService playback (root.getChildFile ("preloaded"));
            playback.setPlaybackSources ([choices = std::vector { candidate (page, primary), candidate (server.resource(), backup) }]
                                         (const juce::String&) { return choices; });
            playback.setPreloadTargets ({ track });
            expect (pumpUntil ([&] { return playback.preloadStatus().completed == 1; }));
            const auto requests = server.requests.load();
            auto lease = playback.systemReference (track)();
            expect (pumpUntil ([&] { return lease->poll().ready || lease->poll().error.isNotEmpty(); }));
            const auto media = lease->poll().media.stream;
            std::array<char, 128> bytes {};
            expect (media && media->readAt (0, bytes.data(), 128, nullptr) == 128
                    && std::memcmp (bytes.data(), server.wav.getData(), bytes.size()) == 0);
            expect (primary == 1 && backup == 1 && server.requests == requests);
        }

        beginTest ("HTTP failures and undecodable binary data advance to a playable source without notifying the listener");
        {
            LoopbackHttp missing (LoopbackHttp::reply ("404 Not Found", "missing"));
            LoopbackHttp busy (LoopbackHttp::reply ("503 Service Unavailable", "busy"));
            LoopbackHttp invalid (LoopbackHttp::reply ("200 OK", juce::String::charToString (1) + "broken", "Content-Type: audio/wav\r\n"));
            WavServer backup (8192);
            std::atomic_int a {}, b {}, c {}, d {};
            const auto resource = [] (LoopbackHttp& host)
            {
                ResolvedMusicResource r;
                r.url = juce::URL (host.address());
                return r;
            };
            RemotePlaybackService playback (root.getChildFile ("unavailable"));
            playback.setPlaybackSources ([choices = std::vector { candidate (resource (missing), a), candidate (resource (busy), b),
                candidate (resource (invalid), c), candidate (backup.resource(), d) }] (const juce::String&) { return choices; });
            std::vector<RemotePlaybackService::Update> finished;
            auto reader = playback.prepare (track, 0, false, [&] (auto update) { if (update.finished) finished.push_back (update); });
            expect (pumpUntil ([&] { return ! finished.empty(); }));
            expect (finished.size() == 1 && finished.front().error.isEmpty(), reader->error());
            expect (a == 1 && b == 1 && c == 1 && d == 1 && reader->format().frames == 8192);
        }

        for (const int rate : { 48000, 32000 })
        {
            beginTest (rate == 48000 ? "A failed range switches decoders and continues at the requested PCM frame"
                                     : "A replacement with a different sample rate resumes at the same playback time");
            WavServer first, backup (static_cast<int> (std::ceil (WavServer::frames * (rate / 48000.0))), rate, 123);
            std::atomic_int a {}, b {};
            RemotePlaybackService playback (root.getChildFile ("late-failure-" + juce::String (rate)));
            playback.setPlaybackSources ([choices = std::vector { candidate (first.resource(), a), candidate (backup.resource(), b) }]
                                         (const juce::String&) { return choices; });
            auto reader = playback.reference (track) (juce::AudioChannelSet::stereo());
            juce::AudioBuffer<float> pcm (1, 1);
            expect (pumpUntil ([&] { return reader->read (pcm, 10, 1) == PreparedRead::ready; }));
            first.failFar = 502;
            constexpr int frame = 691200;
            PreparedRead state = PreparedRead::pending;
            expect (pumpUntil ([&] { state = reader->read (pcm, frame, 1); return state != PreparedRead::pending; }));
            expect (state == PreparedRead::ready && a == 1 && b == 1, reader->error());
            const auto expected = (WavServer::sample (juce::roundToInt (frame * (rate / 48000.0))) + 123) / 32768.0f;
            expectWithinAbsoluteError (pcm.getSample (0, 0), expected, rate == 48000 ? 0.00001f : 0.001f);
            expect (reader->format().frames == WavServer::frames);
        }

        beginTest ("Exhausted sources stop once and a fresh play can resolve the preferred source again");
        {
            LoopbackHttp page (LoopbackHttp::reply ("200 OK", "<html>missing</html>", "Content-Type: text/html\r\n"));
            LoopbackHttp json (LoopbackHttp::reply ("200 OK", "{\"error\":\"missing\"}", "Content-Type: application/json\r\n"));
            WavServer recovered (8192);
            std::atomic_int primary {}, backup {};
            ResolvedMusicResource bad;
            bad.url = juce::URL (json.address());
            RemotePlaybackService playback (root.getChildFile ("retry"));
            RemotePlaybackService::Resolver preferred = [&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& out)
            {
                if (++primary == 1) out.url = juce::URL (page.address());
                else out = recovered.resource();
                return juce::Result::ok();
            };
            playback.setPlaybackSources ([choices = std::vector { Choice { "Station A", preferred }, candidate (bad, backup, "Station B") }]
                                         (const juce::String&) { return choices; });
            auto failed = playback.reference (track) (juce::AudioChannelSet::stereo());
            expect (pumpUntil ([&] { return failed->error().isNotEmpty(); }));
            expect (primary == 1 && backup == 1);
            auto retried = playback.reference (track) (juce::AudioChannelSet::stereo());
            expect (pumpUntil ([&] { return retried->format().frames > 0 || retried->error().isNotEmpty(); }));
            expect (primary == 2 && backup == 1 && retried->format().frames == 8192, retried->error());
        }
        beginTest ("A signed range on the alternate renews at the same source and keeps the recording intact");
        {
            LoopbackHttp page (LoopbackHttp::reply ("200 OK", "<html>Unavailable</html>"));
            WavServer server;
            server.canonical = true;
            server.expiredStatus = 403;
            std::atomic_int primary {}, backup {};
            ResolvedMusicResource first;
            first.url = juce::URL (page.address());
            RemotePlaybackService::Resolver alternate = [&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& out)
            {
                out = server.resource();
                out.url = out.url.withParameter ("generation", juce::String (++backup));
                return juce::Result::ok();
            };
            RemotePlaybackService playback (root.getChildFile ("renew"));
            playback.setPlaybackSources ([choices = std::vector { candidate (first, primary), Choice { "Backup", alternate } }]
                                         (const juce::String&) { return choices; });
            auto lease = playback.systemReference (track)();
            expect (pumpUntil ([&] { return lease->poll().ready || lease->poll().error.isNotEmpty(); }));
            const auto media = lease->poll().media.stream;
            server.minimumGeneration = 2;
            std::array<char, 128> bytes {};
            expect (media && media->readAt (900000, bytes.data(), 128, nullptr) == 128
                    && std::memcmp (bytes.data(), static_cast<const char*> (server.wav.getData()) + 900000, bytes.size()) == 0);
            expect (primary == 1 && backup == 2);
        }

        beginTest ("A failed preloaded range falls through and keeps the earlier cause if the chosen file cannot decode");
        {
            WavServer partial;
            partial.failFar = 500;
            LoopbackHttp garbage (LoopbackHttp::reply ("200 OK", juce::String::charToString (1) + "broken",
                                                       "Content-Type: audio/wav\r\n"));
            ResolvedMusicResource invalid;
            invalid.url = juce::URL (garbage.address());
            std::atomic_int a {}, b {};
            RemotePlaybackService playback (root.getChildFile ("preload-failure"));
            playback.setPlaybackSources ([choices = std::vector { candidate (partial.resource(), a, "Partial"),
                                                                   candidate (invalid, b, "Invalid") }]
                                         (const juce::String&) { return choices; });
            playback.setPreloadTargets ({ track });
            expect (pumpUntil ([&] { return playback.preloadStatus().completed == 1; }), playback.preloadStatus().error);
            auto reader = playback.reference (track) (juce::AudioChannelSet::stereo());
            expect (pumpUntil ([&] { return reader->error().isNotEmpty(); }));
            const auto errors = juce::StringArray::fromLines (reader->error());
            expect (a == 1 && b == 1 && errors.size() == 2 && errors[0].contains ("Partial") && errors[0].contains ("500")
                    && errors[1].contains ("Invalid"), reader->error());
        }

        beginTest ("Switching language between retries translates the whole report and preserves source names and provider details");
        {
            const auto initial = I18n::currentLanguage();
            juce::ScopeGuard restore { [initial] { I18n::setLanguage (initial); } };
            I18n::setLanguage (I18n::Language::french);
            RemotePlaybackService playback (root.getChildFile ("diagnostics"));
            const auto entered = std::make_shared<juce::WaitableEvent>();
            const auto resume = std::make_shared<juce::WaitableEvent> (true);
            const auto label = juce::String::fromUTF8 ("Source A — {number}\nThe source request timed out.");
            Choice first { label, [] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)
            {
                return juce::Result::fail ("Playback source: The source request timed out.\nCatalogue details: The catalogue is busy. Try again shortly.");
            } };
            Choice last { "Source B", [entered, resume] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)
            {
                entered->signal();
                resume->wait (4000);
                return juce::Result::fail ("Provider {code} Last failed source response: HTTP 503.");
            } };
            playback.setPlaybackSources ([choices = std::vector { first, Choice {}, last }] (const juce::String&) { return choices; });
            const auto expected = [&]
            {
                const auto both = I18n::format ("status.remote.playbackAndDetails",
                    {{ "playback", I18n::tr ("status.source.timedOut") }, { "details", I18n::tr ("status.diag.remoteCatalogBusy") }});
                const auto number = I18n::format ("status.remote.numberedSource", {{ "number", "2" }});
                const auto provider = I18n::format ("status.diag.remoteLastHttp", {{ "detail", "Provider {code}" }, { "code", "503" }});
                return label + " — " + both + "\n" + number + " — " + I18n::tr ("status.remote.sourceUnavailable")
                     + "\nSource B — " + provider;
            };
            RemotePlaybackService::Update received;
            auto reader = playback.prepare (track, 0, false, [&] (auto update) { received = std::move (update); });
            expect (entered->wait (3000));
            I18n::setLanguage (I18n::Language::japanese);
            resume->signal();
            expect (pumpUntil ([&] { return received.finished; }));
            expectEquals (received.error, expected());
            expectEquals (reader->error(), expected());
            expect (reader->error().contains ("Provider {code}"));
            // A foreground retry retires the preload for that recording. Use a
            // different item so both failure reports remain available to read.
            auto queuedTrack = track;
            queuedTrack.itemId = "queued-song";
            playback.setPreloadTargets ({ queuedTrack });
            expect (pumpUntil ([&] { return playback.preloadStatus().error.isNotEmpty(); }));
            expectEquals (playback.preloadStatus().error, expected());
            auto lease = playback.systemReference (track)();
            expect (pumpUntil ([&] { return lease->poll().error.isNotEmpty(); }));
            expectEquals (playback.preloadStatus().total, 1);
            for (const auto language : { I18n::Language::english, I18n::Language::korean, I18n::Language::french })
            {
                I18n::setLanguage (language);
                expectEquals (reader->error(), expected());
                expectEquals (lease->poll().error, expected());
                expectEquals (playback.preloadStatus().error, expected());
                expect (received.describeError && received.describeError() == expected());
            }
        }

        beginTest ("Cancelling during a source request stops the chain before the next source");
        {
            juce::WaitableEvent entered, left;
            WavServer server;
            std::atomic_int backup {};
            RemotePlaybackService playback (root.getChildFile ("cancel-chain"));
            Choice blocked { "Waiting", [&] (const TrackSource&, const std::atomic_bool& cancelled, ResolvedMusicResource&)
            {
                entered.signal();
                while (! cancelled) juce::Thread::sleep (2);
                left.signal();
                return juce::Result::fail ("Cancelled");
            } };
            playback.setPlaybackSources ([choices = std::vector { blocked, candidate (server.resource(), backup) }]
                                         (const juce::String&) { return choices; });
            auto reader = playback.reference (track) (juce::AudioChannelSet::stereo());
            expect (entered.wait (2000));
            reader.reset();
            expect (left.wait (2000));
            expect (backup == 0 && server.requests == 0);
        }

        beginTest ("An undecodable preloaded file releases its cache space before the next source opens");
        {
            LoopbackHttp garbage (LoopbackHttp::reply ("200 OK", juce::String::charToString (1) + "not a recording",
                                                       "Content-Type: audio/wav\r\n"));
            ResolvedMusicResource invalid;
            invalid.url = juce::URL (garbage.address());
            WavServer backup (8192);
            std::atomic_int a {}, b {};
            RemotePlaybackService playback (root.getChildFile ("preload-pressure"));
            playback.cacheForMaintenance().setBudget (backup.resource().sizeBytes);
            playback.setPlaybackSources ([choices = std::vector { candidate (invalid, a), candidate (backup.resource(), b) }]
                                         (const juce::String&) { return choices; });
            playback.setPreloadTargets ({ track });
            expect (pumpUntil ([&] { return playback.preloadStatus().completed == 1; }));
            auto reader = playback.reference (track) (juce::AudioChannelSet::stereo());
            expect (pumpUntil ([&] { return reader->format().frames > 0 || reader->error().isNotEmpty(); }));
            expect (a == 1 && b == 1 && reader->format().frames == 8192 && reader->error().isEmpty(), reader->error());
        }
    }
} remoteResponseTests;

class RemotePlaybackTests final : public juce::UnitTest
{
public:
    RemotePlaybackTests() : UnitTest ("RemotePlayback", "sources") {}
    void runTest() override
    {
        WavServer server;
        const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (directory); } };
        auto cancelled = std::make_shared<std::atomic_bool> (false);
        RemoteAudioCache cache (directory, 2 * 1024 * 1024);
        beginTest ("A full response publishes playable bytes before completion and shares its live download");
        {
            WavServer progressive;
            progressive.ignore = true;
            progressive.gateAfterBytes = 320 * 1024;
            progressive.gateBody = true;
            RemoteAudioCache progressiveCache (directory.getChildFile ("progressive"), 4 * 1024 * 1024);
            auto firstCancel = std::make_shared<std::atomic_bool> (false);
            auto first = std::async (std::launch::async, [&] { return progressiveCache.open (progressive.resource(), firstCancel); });
            expect (progressive.bodyGated.wait (2000));
            const bool playable = first.wait_for (std::chrono::milliseconds (500)) == std::future_status::ready;
            expect (playable, "Opening must finish while the rest of the HTTP body is gated.");
            if (! playable) progressive.gateBody = false;
            auto a = first.get();
            expect (a.stream != nullptr, a.error);
            if (playable && a.stream)
            {
                auto b = progressiveCache.open (progressive.resource(), cancelled);
                expect (b.stream != nullptr, b.error);
                *firstCancel = true;
                expect (a.stream->isExhausted());
                a.stream.reset();
                if (b.stream)
                {
                    b.stream->setPosition (44 + 123 * 2);
                    expectEquals (static_cast<int> (b.stream->readShort()), static_cast<int> (WavServer::sample (123)));
                    expectEquals (progressive.requests.load(), 1);
                    progressive.gateBody = false;
                    b.stream->setPosition (44 + 690123 * 2);
                    expectEquals (static_cast<int> (b.stream->readShort()), static_cast<int> (WavServer::sample (690123)));
                }
            }
            progressive.gateBody = false;
        }

        beginTest ("HTTP permissions isolate live downloads and cached bytes for the same resource");
        {
            WavServer permissionServer;
            RemoteAudioCache isolated (directory.getChildFile ("http-permission"));
            auto resource = permissionServer.resource();
            resource.allowInsecureHttp = true;
            auto allowed = isolated.open (resource, cancelled);
            expect (allowed.stream != nullptr, allowed.error);
            if (allowed.stream)
            {
                allowed.stream->setPosition (44 + 123 * 2);
                expectEquals (static_cast<int> (allowed.stream->readShort()), static_cast<int> (WavServer::sample (123)));
                const auto requests = permissionServer.requests.load();
                permissionServer.alternateAudio = true;
                resource.allowInsecureHttp = false;
                auto restricted = isolated.open (resource, cancelled);
                expect (restricted.stream != nullptr, restricted.error);
                if (restricted.stream)
                {
                    restricted.stream->setPosition (44 + 123 * 2);
                    expectEquals (static_cast<int> (restricted.stream->readShort()), static_cast<int> (WavServer::sample (123)) + 333);
                    expect (permissionServer.requests.load() > requests);
                }
            }
        }

        beginTest ("Optional cache exhaustion leaves the playing stream readable");
        {
            WavServer limited;
            RemoteAudioCache small (directory.getChildFile ("optional-budget"), 512 * 1024);
            auto active = small.open (limited.resource(), cancelled);
            auto background = small.open (limited.resource(), cancelled);
            expect (active.stream && background.stream);
            if (active.stream && background.stream)
            {
                auto& input = static_cast<RemoteAudioInputStream&> (*background.stream);
                std::array<char, 256 * 1024> bytes;
                expect (input.readForPreload (bytes.data(), static_cast<int> (bytes.size())) > 0);
                expect (input.readForPreload (bytes.data(), static_cast<int> (bytes.size())) > 0);
                expectEquals (input.readForPreload (bytes.data(), static_cast<int> (bytes.size())), 0);
                expect (input.preloadError().isNotEmpty());
                expect (active.status->getError().isEmpty());
                active.stream->setPosition (44 + 123 * 2);
                expectEquals (static_cast<int> (active.stream->readShort()), static_cast<int> (WavServer::sample (123)));
            }
        }

        beginTest ("Optional server failures and decoder-local errors preserve other consumers");
        {
            WavServer transient;
            RemoteAudioCache shared (directory.getChildFile ("transient-preload"));
            auto active = shared.open (transient.resource(), cancelled);
            auto optional = shared.open (transient.resource(), cancelled, {}, true);
            expect (active.stream && optional.stream);
            if (active.stream && optional.stream)
            {
                std::array<char, 256 * 1024> bytes;
                auto& background = static_cast<RemoteAudioInputStream&> (*optional.stream);
                transient.failFar = 503;
                background.setPosition (256 * 1024);
                expectEquals (background.readForPreload (bytes.data(), 32), 0);
                expect (background.preloadError().isNotEmpty());
                expect (active.status->getError().isEmpty());
                optional.status->fail ("Audio preparation cancelled.");
                expect (active.status->getError().isEmpty());
                active.stream->setPosition (44 + 123 * 2);
                expectEquals (static_cast<int> (active.stream->readShort()), static_cast<int> (WavServer::sample (123)));
                transient.failFar = 0;
                active.stream->setPosition (44 + 400000 * 2);
                expectEquals (static_cast<int> (active.stream->readShort()), static_cast<int> (WavServer::sample (400000)));
            }
        }
        beginTest ("A failed progressive preload remains retryable for the playing consumer");
        {
            WavServer fullResponse;
            fullResponse.ignore = true; fullResponse.truncated = true;
            fullResponse.gateAfterBytes = 320 * 1024; fullResponse.gateBody = true;
            RemoteAudioCache shared (directory.getChildFile ("retry-progressive"));
            auto optional = shared.open (fullResponse.resource(), cancelled, {}, true);
            auto active = shared.open (fullResponse.resource(), cancelled);
            expect (optional.stream && active.stream);
            fullResponse.gateBody = false;
            if (optional.stream && active.stream)
            {
                auto& background = static_cast<RemoteAudioInputStream&> (*optional.stream);
                background.setPosition (44 + 600000 * 2);
                char bytes[32];
                expectEquals (background.readForPreload (bytes, 32), 0);
                expect (active.status->getError().isEmpty());
                fullResponse.truncated = false;
                active.stream->setPosition (44 + 600000 * 2);
                expectEquals (static_cast<int> (active.stream->readShort()), static_cast<int> (WavServer::sample (600000)));
            }
        }
        beginTest ("Cancelling an optional range releases its reservation while the playing consumer stays open");
        {
            WavServer gated;
            RemoteAudioCache shared (directory.getChildFile ("cancel-preload"));
            auto active = shared.open (gated.resource(), cancelled);
            auto stop = std::make_shared<std::atomic_bool> (false);
            auto optional = shared.open (gated.resource(), stop, {}, true);
            expect (active.stream && optional.stream);
            if (active.stream && optional.stream)
            {
                gated.holdFar = true;
                auto& background = static_cast<RemoteAudioInputStream&> (*optional.stream);
                background.setPosition (256 * 1024);
                auto reading = std::async (std::launch::async, [&] { char bytes[32]; return background.readForPreload (bytes, 32); });
                expect (gated.farBlocked.wait (2000));
                *stop = true;
                expect (reading.wait_for (std::chrono::seconds (2)) == std::future_status::ready);
                gated.holdFar = false;
                expectEquals (reading.get(), 0);
                optional.stream.reset();
                RemoteAudioCache::Usage usage;
                expect (shared.inspectUsage (false, *cancelled, usage).wasOk());
                expectEquals (usage.used, juce::int64 (256 * 1024));
                expect (active.status->getError().isEmpty());
            }
        }
        beginTest ("A new declared size is verified even with a live cached session");
        {
            WavServer sized;
            auto existing = cache.open (sized.resource ("size-check"), cancelled);
            auto changedSize = sized.resource ("size-check"); ++changedSize.sizeBytes;
            auto changed = cache.open (changedSize, cancelled);
            expect (existing.stream != nullptr);
            expect (! changed.stream && changed.error.containsIgnoreCase ("length"));
        }

        beginTest ("A WAV decoder seeks to a distant sample without transferring the intervening bytes");
        auto opened = cache.open (server.resource(), cancelled);
        expect (opened.stream != nullptr, opened.error);
        if (! opened.stream) return;
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (opened.stream.release(), true));
        expect (reader != nullptr);
        if (! reader) return;
        juce::AudioBuffer<float> sample (1, 1);
        constexpr int frame = 690123;
        expect (reader->read (&sample, 0, 1, frame, true, true));
        expectWithinAbsoluteError (sample.getSample (0, 0), WavServer::sample (frame) / 32768.0f, 0.00001f);
        expect (server.bytes < static_cast<int> (server.wav.getDataSize()) / 2);

        beginTest ("Equal validators and lengths on different URLs keep their own audio samples");
        {
            WavServer another (WavServer::frames, 48000, 777);
            auto distinct = cache.open (another.resource(), cancelled);
            expect (distinct.stream != nullptr, distinct.error);
            if (distinct.stream)
            {
                distinct.stream->setPosition (44 + frame * 2);
                expectEquals (static_cast<int> (distinct.stream->readShort()), WavServer::sample (frame) + 777);
            }
            auto variant = server.resource();
            variant.url = juce::URL::createWithoutParsing (variant.url.toString (true) + "?variant=alternate");
            auto queried = cache.open (variant, cancelled);
            expect (queried.stream != nullptr, queried.error);
            if (queried.stream)
            {
                queried.stream->setPosition (44 + frame * 2);
                expectEquals (static_cast<int> (queried.stream->readShort()), WavServer::sample (frame) + 333);
            }
        }
        beginTest ("A redirect target change cannot splice equal-tag ranges from two origins");
        {
            WavServer gateway, other (WavServer::frames, 48000, 777);
            gateway.redirectPort = server.listener.getBoundPort();
            auto redirected = cache.open (gateway.resource ("redirected"), cancelled);
            expect (redirected.stream != nullptr, redirected.error);
            if (redirected.stream)
            {
                gateway.redirectPort = other.listener.getBoundPort();
                redirected.stream->setPosition (44 + frame * 2);
                char raw[2] {};
                expectEquals (redirected.stream->read (raw, 2), 0);
                expect (redirected.status->getError().isNotEmpty());
            }
        }
        beginTest ("Request representation headers isolate otherwise identical resources");
        {
            auto resource = server.resource();
            resource.headers.set ("X-Variant", "alternate");
            auto alternate = cache.open (resource, cancelled);
            expect (alternate.stream != nullptr, alternate.error);
            if (alternate.stream)
            {
                alternate.stream->setPosition (44 + frame * 2);
                expectEquals (static_cast<int> (alternate.stream->readShort()), WavServer::sample (frame) + 333);
            }
        }
        beginTest ("A verified Content-Location reuses a distant page after signed query rotation");
        {
            server.canonical = true;
            const auto signedResource = [&] (const juce::String& token)
            {
                auto r = server.resource ("signed");
                r.url = juce::URL::createWithoutParsing (r.url.toString (true) + "?signature=" + token);
                return r;
            };
            auto first = cache.open (signedResource ("first"), cancelled);
            expect (first.stream != nullptr, first.error);
            if (first.stream)
            {
                first.stream->setPosition (44 + frame * 2);
                expectEquals (static_cast<int> (first.stream->readShort()), static_cast<int> (WavServer::sample (frame)));
            }
            const auto before = server.farRequests.load();
            auto second = cache.open (signedResource ("second"), cancelled);
            expect (second.stream != nullptr, second.error);
            if (second.stream)
            {
                second.stream->setPosition (44 + frame * 2);
                expectEquals (static_cast<int> (second.stream->readShort()), static_cast<int> (WavServer::sample (frame)));
            }
            expectEquals (server.farRequests.load(), before);
            server.canonical = false;
        }
        beginTest ("Different quality selections isolate identical URLs and validators while a previous selection remains cached");
        {
            WavServer qualityServer;
            auto lowResource = qualityServer.resource ("quality"); lowResource.cacheScope = "source-digest:160k";
            auto low = cache.open (lowResource, cancelled);
            expect (low.stream != nullptr);
            qualityServer.alternateAudio = true;
            auto highResource = lowResource; highResource.cacheScope = "source-digest:320k";
            auto high = cache.open (highResource, cancelled);
            expect (high.stream != nullptr);
            if (high.stream)
            {
                high.stream->setPosition (44 + 321 * 2);
                expectEquals (static_cast<int> (high.stream->readShort()), static_cast<int> (WavServer::sample (321)) + 333);
            }
            auto again = cache.open (lowResource, cancelled);
            expect (again.stream != nullptr);
            if (again.stream)
            {
                again.stream->setPosition (44 + 321 * 2);
                expectEquals (static_cast<int> (again.stream->readShort()), static_cast<int> (WavServer::sample (321)));
            }
        }

        beginTest ("A changed validator leaves a sticky stream error at the missing page");
        server.changed = true;
        reader->read (&sample, 0, 1, 320000, true, true);
        expect (opened.status->getError().isNotEmpty());
        reader.reset();
        server.changed = false;

        beginTest ("Invalid Content-Range and truncated bodies fail before publication");
        server.malformed = true;
        expect (! cache.open (server.resource ("bad range"), cancelled).stream);
        server.malformed = false;
        server.truncated = true;
        expect (! cache.open (server.resource ("short"), cancelled).stream);
        server.truncated = false;

        beginTest ("Ignored Range streams to disk and a live lease protects its data from eviction");
        server.ignore = true;
        auto full = cache.open (server.resource ("full"), cancelled);
        expect (full.stream != nullptr, full.error);
        expect (! cache.open (server.resource ("other"), cancelled).stream);
        if (full.stream)
        {
            full.stream->setPosition (44 + frame * 2);
            expectEquals (static_cast<int> (full.stream->readShort()), static_cast<int> (WavServer::sample (frame)));
        }
        full.stream.reset();
        expect (cache.open (server.resource ("other"), cancelled).stream != nullptr);

        beginTest ("Weak validators fetch one complete representation");
        server.ignore = false; server.weak = true;
        auto weak = cache.open (server.resource ("weak"), cancelled);
        expect (weak.stream != nullptr, weak.error);
        if (weak.stream)
        {
            weak.stream->setPosition (44 + frame * 2);
            expectEquals (static_cast<int> (weak.stream->readShort()), static_cast<int> (WavServer::sample (frame)));
            weak.stream.reset();
        }
        server.ignore = true; server.weak = false;
        beginTest ("Cancelling a blocked full download releases the worker before the server replies");
        server.hold = true;
        server.arrived.reset();
        auto future = std::async (std::launch::async, [&] { return cache.open (server.resource ("blocked"), cancelled); });
        expect (server.arrived.wait (3000));
        *cancelled = true;
        expect (future.wait_for (std::chrono::seconds (2)) == std::future_status::ready);
        server.hold = false;
        expect (! future.get().stream);
        beginTest ("WebDAV leases use the configured connection and release bounded decoder slots");
        server.ignore = false;
        MusicSourceStore store (directory.getChildFile ("sources.xml"));
        MusicSourceConfiguration config;
        config.webDavConnections.push_back ({ "fixture", "Fixture", server.resource().url.toString (true).upToLastOccurrenceOf ("/", false, false), {}, {}, {} });
        expect (store.save (config).wasOk());
        RemotePlaybackService service (directory.getChildFile ("webdav"), store);
        service.setResolver ([] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)
        { return juce::Result::fail ("Only imported sources use this resolver."); });
        TrackSource webdav;
        webdav.kind = TrackSource::Kind::webdav;
        webdav.connectionId = "fixture";
        webdav.path = "music.wav";
        std::vector<std::shared_ptr<PreparedAudioReader>> leases;
        for (int i = 0; i <= RemotePlaybackService::maximumActiveReaders; ++i)
            leases.push_back (service.reference (webdav)(juce::AudioChannelSet::stereo()));
        expect (pumpUntil ([&] { return leases[RemotePlaybackService::maximumActiveReaders - 1]->format().frames > 0; }));
        expectEquals (leases.back()->format().frames, juce::int64 {});
        leases.front().reset();
        expect (pumpUntil ([&] { return leases.back()->format().frames > 0; }));
        expect (pumpUntil ([&] { return leases.back()->read (sample, frame, 1) == PreparedRead::ready; }));
        expectWithinAbsoluteError (sample.getSample (0, 0), WavServer::sample (frame) / 32768.0f, 0.00001f);
        leases.clear();
        beginTest ("Replacing an imported resolver isolates the same item, URL, headers and ETag");
        TrackSource imported;
        imported.kind = TrackSource::Kind::catalog;
        imported.provider = "fixture";
        imported.itemId = "recording";
        const auto extension = [&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& r)
        {
            r = server.resource();
            return juce::Result::ok();
        };
        for (bool alternate : { false, true })
        {
            server.alternateAudio = alternate;
            service.setResolver (extension);
            auto lease = service.reference (imported)(juce::AudioChannelSet::stereo());
            expect (pumpUntil ([&] { return lease->read (sample, frame, 1) == PreparedRead::ready; }));
            expectWithinAbsoluteError (sample.getSample (0, 0), (WavServer::sample (frame) + (alternate ? 333 : 0)) / 32768.0f, 0.00001f);
            expectEquals (lease->format().sourceFormatName, juce::String ("WAV"));
        }
        beginTest ("Resolves real container format instead of generic CoreAudio label over remote HTTP");
        {
            WavServer cafServer;
            cafServer.genericMime = true;
            cafServer.wav.reset();
            cafServer.wav.write ("caff", 4);
            cafServer.wav.writeShortBigEndian (1);
            cafServer.wav.writeShortBigEndian (0);
            cafServer.wav.write ("desc", 4);
            cafServer.wav.writeInt64BigEndian (32);
            cafServer.wav.writeDoubleBigEndian (48000.0);
            cafServer.wav.write ("lpcm", 4);
            cafServer.wav.writeIntBigEndian (2);
            cafServer.wav.writeIntBigEndian (2);
            cafServer.wav.writeIntBigEndian (1);
            cafServer.wav.writeIntBigEndian (1);
            cafServer.wav.writeIntBigEndian (16);
            constexpr int cafSamples = 4800;
            cafServer.wav.write ("data", 4);
            cafServer.wav.writeInt64BigEndian (4 + cafSamples * 2);
            cafServer.wav.writeIntBigEndian (0);
            for (int i = 0; i < cafSamples; ++i)
                cafServer.wav.writeShort (static_cast<short> ((i % 64) * 200));
            RemotePlaybackService cafService (directory.getChildFile ("caf-remote"), store);
            cafService.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& r)
            {
                r.url = juce::URL ("http://127.0.0.1:" + juce::String (cafServer.listener.getBoundPort()) + "/stream");
                r.identity = "caf-stream";
                r.sizeBytes = static_cast<juce::int64> (cafServer.wav.getDataSize());
                return juce::Result::ok();
            });
            TrackSource cafSource;
            cafSource.kind = TrackSource::Kind::catalog;
            cafSource.provider = "fixture";
            cafSource.itemId = "caf-item";
            auto cafLease = cafService.reference (cafSource)(juce::AudioChannelSet::stereo());
            expect (pumpUntil ([&] { return cafLease->format().frames > 0; }));
            expectEquals (cafLease->format().sourceFormatName, juce::String ("CAF"));
        }
        testSavedWebDav (directory.getChildFile ("offline"));
        testPreload (directory);
        testPreloadQueue (directory);
        testRecentPlayback (directory);
        testStalledSeek (directory);
        testBudget (directory);
        testExpiredAddress (directory, imported);
        testRepeatedRotations (directory, imported);
        testInvalidRenewal (directory, imported);
        testRenewalTransport (directory);
        testTransport (directory);
        testSkippedQueue (directory);
        testRestoredPlayRequest (directory);
        testRecoveredCopy (directory);
        testBufferedRepeat (directory);
        testContinuous (directory);
        testPublication (directory);
        testPendingEdits (directory);
        testResolverTransition (directory);
        testWebDavResolverChange (directory);
        testClose (directory);
        testPrevious (directory);
        beginTest ("Final shutdown executes a running join and a queued join before the message loop stops");
        juce::ChildProcess child;
        expect (child.start (juce::StringArray { juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                                                    .getFullPathName(), "--remote-retirement-fixture" }));
        const bool exited = child.waitForProcessToFinish (8000);
        if (! exited) child.kill();
        expect (exited);
        expectEquals (static_cast<int> (child.getExitCode()), 0);
    }
private:
    void testSavedWebDav (const juce::File& directory)
    {
        beginTest ("Explicit WebDAV saves survive cold playback and normal cache cleanup");
        MusicSourceStore store (directory.getChildFile ("sources.xml"));
        const auto cache = directory.getChildFile ("transient");
        auto server = std::make_unique<WavServer> (48000);
        const auto url = server->resource().url.toString (true);
        MusicSourceConfiguration configuration;
        configuration.webDavConnections.push_back ({ "offline", "Fixture", url.upToLastOccurrenceOf ("/", false, false) });
        expect (store.save (configuration).wasOk());

        TrackItem track;
        track.title = "Offline recording";
        track.libraryId = "library-track";
        track.source.kind = TrackSource::Kind::webdav;
        track.source.connectionId = "offline";
        track.source.path = "music.wav";
        track.source.etag = "\"v1\"";
        track.source.sizeBytes = static_cast<juce::int64> (server->wav.getDataSize());
        const auto identity = track.source.identity();

        {
            PlayerController player (std::make_unique<LibraryAudioBackend>(), {}, directory.getChildFile ("artwork"), cache, store);
            auto& actions = player.musicSources();
            auto completed = false;
            actions.saveOffline ({ track, track }, [&] (const auto& message, bool failed)
            {
                expect (! failed, message());
                completed = true;
            });
            expect (pumpUntil ([&] { return completed; }), actions.view().offlineStatus);
            expectEquals (static_cast<int> (actions.view().offlineRecordings.size()), 1);
            if (actions.view().offlineRecordings.size() != 1) return;
            expectEquals (server->requests.load(), 1);
            expectEquals (track.source.identity(), identity);
        }

        const std::atomic_bool live {};
        {
            auto temporary = RemoteAudioCache (cache).open (server->resource ("temporary"), std::make_shared<std::atomic_bool> (false));
            expect (temporary.stream != nullptr, temporary.error);
            if (temporary.stream) expectEquals (temporary.stream->readShort(), static_cast<short> (0x4952));
        }
        server.reset();
        const MusicSourceStore reopened (directory.getChildFile ("sources.xml"));
        WebDavOfflineStore offline (reopened);
        RemotePlaybackService cold (cache, reopened);
        RemoteAudioCache::Usage usage;
        expect (cold.cacheForMaintenance().inspectUsage (true, live, usage).wasOk());
        expect (usage.cleared > 0);
        auto savedFile = offline.open (track.source);
        expect (savedFile.stream != nullptr);
        expectEquals (savedFile.bytes, track.source.sizeBytes);
        auto changedSource = track.source;
        changedSource.etag = "\"v2\"";
        expectEquals (changedSource.identity(), track.source.identity());
        expect (offline.open (changedSource).stream == nullptr);

        cold.setPreloadTargets ({ track.source });
        expect (pumpUntil ([&] { return cold.preloadStatus().completed == 1; }));

        auto reader = cold.reference (track.source) (juce::AudioChannelSet::stereo());
        juce::AudioBuffer<float> sample (1, 1);
        constexpr int frame = 10023;
        expect (pumpUntil ([&] { return reader->read (sample, frame, 1) != PreparedRead::pending; }));
        expect (reader->error().isEmpty(), reader->error());
        expectWithinAbsoluteError (sample.getSample (0, 0), WavServer::sample (frame) / 32768.0f, 0.00001f);

        auto system = cold.systemReference (track.source)();
        expect (pumpUntil ([&] { return system->poll().ready || system->poll().error.isNotEmpty(); }));
        const auto media = system->poll();

        auto changedAccount = configuration;
        changedAccount.webDavConnections.front().username = "another-account";
        changedAccount.webDavConnections.front().credentialId = "reference-only";
        expect (reopened.save (changedAccount).wasOk());
        expect (offline.open (track.source).stream == nullptr);
        const auto entries = offline.entries();
        expectEquals (static_cast<int> (entries.size()), 1);
        if (entries.size() != 1) return;
        expect (offline.remove (entries.front().key).wasOk());
        expect (reopened.save (configuration).wasOk());
        expect (offline.open (track.source).stream == nullptr);

        expect (media.ready && media.media.stream != nullptr, media.error);
        if (media.media.stream)
        {
            juce::uint8 bytes[2] {};
            expectEquals (media.media.stream->readAt (44 + 2 * frame, bytes, 2), 2);
            expectEquals (static_cast<short> (juce::ByteOrder::littleEndianShort (bytes)), WavServer::sample (frame));
        }

        beginTest ("A failed revision leaves the old offline recording intact until replacement");
        WavServer versioned (48000);
        auto versionedConfig = configuration;
        versionedConfig.webDavConnections.front().baseUrl =
            versioned.resource().url.toString (true).upToLastOccurrenceOf ("/", false, false);
        expect (reopened.save (versionedConfig).wasOk());
        auto saveVersion = [&] (const TrackSource& source)
        {
            return std::async (std::launch::async, [&]
            {
                return offline.save (versionedConfig.webDavConnections.front(), source, track.libraryId,
                                     track.title, SourceCredentials {}, live);
            }).get();
        };
        expect (saveVersion (track.source).wasOk());
        versioned.changed = true;
        versioned.alternateAudio = true;
        interruptWebDavTransfer (*this, versioned, offline, versionedConfig.webDavConnections.front(), changedSource, track);
        expect (offline.open (changedSource).stream == nullptr);
        expect (offline.open (track.source).stream != nullptr);
        expect (saveVersion (changedSource).wasOk());
        expectEquals (versioned.farRequests.load(), 1);
        expect (offline.open (track.source).stream == nullptr);
        auto updated = offline.open (changedSource);
        expect (updated.stream != nullptr);
        if (updated.stream)
        {
            expect (updated.stream->setPosition (44 + 2 * frame));
            expectEquals (updated.stream->readShort(), static_cast<short> (WavServer::sample (frame) + 333));
        }
        const auto updatedKey = WebDavOfflineStore::trackKey (versionedConfig.webDavConnections.front(), changedSource);
        updated.stream.reset();
        const auto published = store.offlineAudioDirectory().getChildFile (updatedKey);
        const auto backup = published.getSiblingFile ("backup-" + updatedKey);
        expect (published.moveFileTo (backup));
        expect (offline.open (changedSource).stream != nullptr);
        expect (! backup.exists());
        expect (offline.recoverInterruptedWrites().wasOk());
        expect (offline.remove (updatedKey).wasOk());

        beginTest ("Invalid, truncated or cancelled audio never publishes an offline copy");
        {
            const juce::String json = R"({"error":"Sign in before downloading."})";
            LoopbackHttp junk (LoopbackHttp::reply ("200 OK", json, "Content-Type: application/octet-stream\r\n"));
            auto connection = configuration.webDavConnections.front();
            connection.baseUrl = junk.address();
            auto invalidSource = track.source;
            invalidSource.etag.clear();
            invalidSource.sizeBytes = static_cast<juce::int64> (json.getNumBytesAsUTF8());
            const auto invalid = std::async (std::launch::async, [&]
            {
                return offline.save (connection, invalidSource, track.libraryId, track.title, SourceCredentials {}, live);
            }).get();
            expect (invalid.failed());
            expect (offline.entries().empty());
        }
        WavServer broken;
        broken.truncated = true;
        auto connection = configuration.webDavConnections.front();
        connection.baseUrl = broken.resource().url.toString (true).upToLastOccurrenceOf ("/", false, false);
        track.source.sizeBytes = static_cast<juce::int64> (broken.wav.getDataSize());
        auto truncation = std::async (std::launch::async, [&]
        {
            return offline.save (connection, track.source, track.libraryId, track.title, SourceCredentials {}, live);
        }).get();
        expect (truncation.failed());
        expect (offline.entries().empty());

        broken.truncated = false;
        broken.gateAfterBytes = 64 * 1024;
        broken.gateBody = true;
        std::atomic_bool cancelled {};
        juce::WaitableEvent receivedBody;
        auto download = std::async (std::launch::async, [&]
        {
            return offline.save (connection, track.source, track.libraryId, track.title, SourceCredentials {}, cancelled,
                [&] (juce::int64 written, juce::int64) { if (written > 0) receivedBody.signal(); });
        });
        expect (receivedBody.wait (3000));
        cancelled = true;
        expect (download.wait_for (std::chrono::seconds (2)) == std::future_status::ready);
        broken.gateBody = false;
        expect (download.get().failed());
        expect (offline.entries().empty());
        const auto stoppedKey = WebDavOfflineStore::trackKey (connection, track.source);
        expect (offline.partial (stoppedKey).has_value());
        expect (offline.discardPartial (stoppedKey).wasOk());
        expect (store.offlineAudioDirectory().findChildFiles (juce::File::findDirectories, false).isEmpty());

        const auto interrupted = store.offlineAudioDirectory().getChildFile ("pending-" + juce::Uuid().toString());
        expect (interrupted.createDirectory().wasOk());
        expect (offline.recoverInterruptedWrites().wasOk());
        expect (! interrupted.exists());
    }

    void testPreload (const juce::File& directory)
    {
        beginTest ("A preloaded recording is adopted without another resolution or body download");
        WavServer server;
        RemotePlaybackService service (directory.getChildFile ("preload"));
        std::atomic_int resolutions {};
        service.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            ++resolutions;
            resource = server.resource();
            return juce::Result::ok();
        });
        TrackSource source;
        source.kind = TrackSource::Kind::catalog; source.provider = "fixture"; source.itemId = "preloaded";
        service.setPreloadTargets ({ source });
        expect (pumpUntil ([&] { return service.preloadStatus().completed == 1; }));
        const auto bytes = server.bytes.load();
        auto reader = service.reference (source)(juce::AudioChannelSet::stereo());
        expect (pumpUntil ([&] { return reader->format().frames > 0; }));
        juce::AudioBuffer<float> pcm (1, 64);
        expect (pumpUntil ([&] { return reader->read (pcm, 600000, 64) == PreparedRead::ready; }));
        expectEquals (resolutions.load(), 1);
        expectEquals (server.bytes.load(), bytes);
        expectWithinAbsoluteError (pcm.getSample (0, 0), WavServer::sample (600000) / 32768.0f, 0.00001f);
        service.clearPreloads();
        expect (pumpUntil ([&] { return reader->read (pcm, 700000, 64) == PreparedRead::ready; }));

        beginTest ("Foreground admission reclaims completed optional cache under a tight budget");
        {
            RemotePlaybackService small (directory.getChildFile ("preload-admission"));
            small.cacheForMaintenance().setBudget (static_cast<juce::int64> (server.wav.getDataSize()) + 128 * 1024);
            small.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            { resource = server.resource(); return juce::Result::ok(); });
            small.setPreloadTargets ({source});
            expect (pumpUntil ([&] { return small.preloadStatus().completed == 1; }));
            auto other = source; other.itemId = "foreground";
            auto foreground = small.reference (other)(juce::AudioChannelSet::stereo());
            expect (pumpUntil ([&] { return foreground->format().frames > 0 || foreground->error().isNotEmpty(); }));
            expect (foreground->error().isEmpty(), foreground->error());
            expect (pumpUntil ([&] { return foreground->read (pcm, 123, 64) == PreparedRead::ready; }));
        }
    }

    void testPreloadQueue (const juce::File& directory)
    {
        beginTest ("The default policy fills the current recording and the next two actual queue entries");
        WavServer cover (0);
        cover.wav.reset();
        juce::Image image (juce::Image::RGB, 32, 32, true);
        image.clear (image.getBounds(), juce::Colours::orange);
        expect (juce::PNGImageFormat().writeImageToStream (image, cover.wav));
        std::array<std::unique_ptr<WavServer>, 4> servers;
        for (auto& server : servers) server = std::make_unique<WavServer>();
        MusicSourceStore store (directory.getChildFile ("preload-queue.xml"));
        OfflinePlayer player (std::make_unique<LibraryAudioBackend>(), {}, directory.getChildFile ("covers"),
                              directory.getChildFile ("preload-queue"), store);
        player.setRemotePlaybackResolver ([&] (const TrackSource& source, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            resource = servers[static_cast<size_t> (source.itemId.getIntValue())]->resource();
            return juce::Result::ok();
        });
        std::vector<TrackMetadataResult> tracks;
        std::vector<juce::String> ids;
        for (int i = 0; i < 4; ++i)
        {
            auto track = importedTrack(); track.track.source.itemId = juce::String (i);
            if (i == 1) track.track.artworkUrl = cover.resource().url.toString (true);
            if (i == 2 || i == 3) track.artworkData = cover.wav.getMemoryBlock();
            ids.push_back (track.track.id); tracks.push_back (std::move (track));
        }
        player.importPreparedTracks (std::move (tracks), "all");
        expect (player.playLibraryTracks (ids));
        expect (pumpUntil ([&]
        {
            player.synchronizePlayback();
            const auto& files = player.musicSources().queuedArtwork();
            return servers[2]->bytes >= static_cast<int> (servers[2]->wav.getDataSize())
                && files.size() == 2 && files.front().file.existsAsFile();
        }));
        for (int i = 0; i < 3; ++i) expect (servers[static_cast<size_t> (i)]->bytes >= static_cast<int> (servers[static_cast<size_t> (i)]->wav.getDataSize()));
        expectEquals (servers[3]->requests.load(), 0);
        const auto& files = player.musicSources().queuedArtwork();
        const auto& entries = player.getPlaylist().getTracks();
        expect (entries.size() == 4 && files.size() == 2);
        if (entries.size() == 4 && files.size() == 2)
        {
            for (auto index : { 1u, 2u })
            {
                const auto& found = files[index - 1];
                expect (found.id == entries[index].id && found.file.existsAsFile()
                    && player.resolveArtworkFile (entries[index].artworkCacheKey) == found.file);
            }
        }
        expectEquals (cover.requests.load(), 1);
        expect (player.musicSources().setAudioCachePolicy (false, 0).wasOk());
        expect (files.empty());
        expect (player.getViewState().remotePlaybackError.isEmpty());
        expect (player.seekToSeconds (5));
        expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
    }

    void testRecentPlayback (const juce::File& directory)
    {
        beginTest ("Previous reuses played audio offline after next-track preload targets move on");
        std::array<std::unique_ptr<WavServer>, 3> servers;
        std::array<ResolvedMusicResource, 3> resources;
        for (size_t i = 0; i < servers.size(); ++i)
        {
            servers[i] = std::make_unique<WavServer>();
            resources[i] = servers[i]->resource();
        }
        std::atomic_int resolutions {};
        std::atomic_bool offline {};
        OfflinePlayer player (std::make_unique<LibraryAudioBackend>(), {}, directory.getChildFile ("covers"),
                              directory.getChildFile ("recent-queue"), MusicSourceStore (directory.getChildFile ("recent-queue.xml")));
        player.setRemotePlaybackResolver ([&] (const TrackSource& source, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            ++resolutions;
            if (offline) return juce::Result::fail ("The source is offline.");
            resource = resources[static_cast<size_t> (source.itemId.getIntValue())];
            return juce::Result::ok();
        });
        std::vector<TrackMetadataResult> tracks;
        std::vector<juce::String> ids;
        for (int i = 0; i < 3; ++i)
        {
            auto track = importedTrack(); track.track.source.itemId = juce::String (i);
            ids.push_back (track.track.id); tracks.push_back (std::move (track));
        }
        player.importPreparedTracks (std::move (tracks), "all");
        expect (player.playLibraryTracks (ids));
        expect (pumpUntil ([&]
        {
            player.synchronizePlayback();
            return ! player.getViewState().loading
                && player.musicSources().audioPreloadStatus() == I18n::format ("library.preloadProgress",
                    {{ "completed", "3" }, { "total", "3" }});
        }));
        expect (player.setPlaying (false));
        for (int i = 1; i < 3; ++i)
        {
            const auto before = player.displayPlayback().selectionRevision;
            expect (player.nextTrack());
            const auto selected = player.displayPlayback().selectionRevision;
            expect (selected != before);
            expect (pumpUntil ([&] { player.synchronizePlayback(); return ! player.getViewState().loading; }));
            expect (player.displayPlayback().selectionRevision == selected);
            expectEquals (player.getPlaylist().getSelectedTrack()->libraryId, ids[static_cast<size_t> (i)]);
        }
        const auto calls = resolutions.load();
        std::array<int, 3> requests;
        offline = true;
        for (size_t i = 0; i < servers.size(); ++i)
        {
            requests[i] = servers[i]->requests.load();
            servers[i]->stopping = true;
            servers[i]->listener.close();
            servers[i]->worker.join();
        }
        for (int i = 1; i >= 0; --i)
        {
            const auto before = player.displayPlayback().selectionRevision;
            expect (player.previousTrack());
            expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
            expect (player.displayPlayback().selectionRevision != before);
            expect (player.getViewState().remotePlaybackError.isEmpty(), player.getViewState().remotePlaybackError);
            expectEquals (player.getPlaylist().getSelectedTrack()->libraryId, ids[static_cast<size_t> (i)]);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 0.0, 0.001);
            expect (! player.isPlaying());
            expect (player.seekToSeconds (5.0));
            expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
            expect (player.previousTrack());
            expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
            expectEquals (player.getPlaylist().getSelectedTrack()->libraryId, ids[static_cast<size_t> (i)]);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 0.0, 0.001);
        }
        expectEquals (resolutions.load(), calls);
        for (size_t i = 0; i < servers.size(); ++i) expectEquals (servers[i]->requests.load(), requests[i]);

        beginTest ("Revoking HTTP permission discards recent audio and its resolved address");
        {
            WavServer permissionServer;
            RemotePlaybackService service (directory.getChildFile ("recent-http-permission"));
            std::atomic_int permissionResolutions {};
            const auto configure = [&] (bool allow)
            {
                service.setResolver ([&, allow] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
                {
                    ++permissionResolutions;
                    resource = permissionServer.resource();
                    resource.cacheScope = "same-extension";
                    resource.allowInsecureHttp = allow;
                    return juce::Result::ok();
                });
            };
            TrackSource source;
            source.kind = TrackSource::Kind::catalog; source.provider = "fixture"; source.itemId = "song";
            const auto read = [&] (float offset)
            {
                auto reader = service.reference (source)(juce::AudioChannelSet::stereo());
                juce::AudioBuffer<float> pcm (1, 1);
                expect (pumpUntil ([&] { return reader->read (pcm, 123, 1) != PreparedRead::pending; }));
                expect (reader->error().isEmpty(), reader->error());
                expectWithinAbsoluteError (pcm.getSample (0, 0), (WavServer::sample (123) + offset) / 32768.0f, 0.00001f);
                service.cancelAll();
                service.setPreloadTargets ({});
            };
            configure (true);
            read (0);
            const auto requestsBeforeRevocation = permissionServer.requests.load();
            permissionServer.alternateAudio = true;
            configure (false);
            read (333);
            expectEquals (permissionResolutions.load(), 2);
            expect (permissionServer.requests.load() > requestsBeforeRevocation);
        }

        beginTest ("Recent playback retention is bounded and yields its disk budget to foreground audio");
        WavServer media (6000);
        media.ignore = true;
        for (const bool tightBudget : { false, true })
        {
            RemotePlaybackService service (directory.getChildFile (tightBudget ? "recent-pressure" : "recent-limit"));
            const auto budget = static_cast<juce::int64> (media.wav.getDataSize()) * 2;
            if (tightBudget) service.cacheForMaintenance().setBudget (budget);
            std::atomic_int callsForSource {};
            service.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            { ++callsForSource; resource = media.resource(); return juce::Result::ok(); });
            juce::AudioBuffer<float> pcm (1, 1);
            TrackSource source;
            source.kind = TrackSource::Kind::catalog; source.provider = "fixture";
            const auto read = [&] (int index)
            {
                source.itemId = juce::String (index);
                auto lease = service.reference (source)(juce::AudioChannelSet::stereo());
                auto state = PreparedRead::pending;
                expect (pumpUntil ([&] { state = lease->read (pcm, 123, 1); return state != PreparedRead::pending; }));
                expect (state == PreparedRead::ready, lease->error());
                expect (lease->error().isEmpty(), lease->error());
                expectWithinAbsoluteError (pcm.getSample (0, 0), WavServer::sample (123) / 32768.0f, 0.00001f);
                service.cancelAll();
                service.setPreloadTargets ({});
            };
            for (int i = 0; i < 10; ++i) read (i);
            const auto recentCalls = callsForSource.load();
            const auto recentRequests = media.requests.load();
            read (9);
            expectEquals (callsForSource.load(), recentCalls);
            expectEquals (media.requests.load(), recentRequests);
            read (0);
            expectEquals (callsForSource.load(), recentCalls + 1);
            service.clearPreloads();
            const std::atomic_bool cancelled {};
            service.preloadCleanup() (cancelled);
            RemoteAudioCache::Usage usage;
            expect (service.cacheForMaintenance().inspectUsage (true, cancelled, usage).wasOk());
            if (tightBudget) expect (usage.used <= budget);
            const auto clearedCalls = callsForSource.load();
            read (0);
            expectEquals (callsForSource.load(), clearedCalls + 1);
        }

        beginTest ("Leaving an incomplete whole response releases its download and cache reservation");
        WavServer whole;
        whole.ignore = true;
        whole.gateAfterBytes = 512 * 1024;
        whole.gateBody = true;
        RemotePlaybackService partial (directory.getChildFile ("recent-incomplete"));
        partial.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        { resource = whole.resource(); return juce::Result::ok(); });
        TrackSource source;
        source.kind = TrackSource::Kind::catalog; source.provider = "fixture"; source.itemId = "partial-whole";
        auto lease = partial.reference (source)(juce::AudioChannelSet::stereo());
        juce::AudioBuffer<float> pcm (1, 1);
        expect (pumpUntil ([&] { return lease->read (pcm, 0, 1) == PreparedRead::ready; }));
        expect (whole.bodyGated.wait (2000));
        lease.reset();
        partial.cancelAll();
        const std::atomic_bool cancelled {};
        RemoteAudioCache::Usage usage;
        expect (pumpUntil ([&]
        {
            return partial.cacheForMaintenance().inspectUsage (false, cancelled, usage).wasOk() && usage.used == 0;
        }));
        expect (whole.bytes.load() < static_cast<int> (whole.wav.getDataSize()));
        whole.gateBody = false;
    }

    void testStalledSeek (const juce::File& directory)
    {
        beginTest ("A new seek releases a stalled decoder read and reuses the resolved address");
        WavServer server;
        MusicSourceStore store (directory.getChildFile ("stalled-seek.xml"));
        MusicSourceConfiguration config;
        config.cacheCurrentTrack = false; config.preloadTracks = 0;
        expect (store.save (config).wasOk());
        OfflinePlayer player (std::make_unique<LibraryAudioBackend>(), {}, directory.getChildFile ("covers"),
                              directory.getChildFile ("stalled-seek"), store);
        std::atomic_int resolves {};
        player.setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        { ++resolves; resource = server.resource(); return juce::Result::ok(); });
        auto track = importedTrack(); const auto id = track.track.id;
        player.importPreparedTracks ({track}, "all");
        expect (player.playLibraryTracks ({id}));
        expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
        expect (player.setPlaying (false));
        expect (player.seekToSeconds (3));
        expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
        expect (player.seekToSeconds (0));
        expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
        const auto before = resolves.load();
        server.holdFar = true;
        expect (player.seekToSeconds (10));
        expect (server.farBlocked.wait (2000));
        expect (player.seekToSeconds (3.0));
        const bool ready = pumpUntil ([&] { return ! player.getViewState().loading; });
        server.holdFar = false;
        expect (ready);
        expectEquals (resolves.load(), before);
        expectEquals (server.initialRequests.load(), 1, "Seek handoff keeps the active byte session.");
        expect (! player.isPlaying());
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 3.0, 0.001);
    }

    void testBudget (const juce::File& directory)
    {
        beginTest ("Budget changes account for in-flight whole files and reclaim them after the last lease");
        WavServer server (30000);
        server.ignore = true;
        const auto fileSize = static_cast<juce::int64> (server.wav.getDataSize());
        RemoteAudioCache cache (directory.getChildFile ("budget"), fileSize - 1);
        auto cancel = std::make_shared<std::atomic_bool> (false);
        auto resource = server.resource ("leased");
        expect (! cache.open (resource, cancel).stream);
        cache.setBudget (fileSize);
        juce::WaitableEvent hasBytes, proceed;
        std::atomic_bool first { true };
        auto downloading = std::async (std::launch::async, [&]
        {
            return cache.open (resource, cancel, [&] (auto, auto)
            {
                if (first.exchange (false)) { hasBytes.signal(); proceed.wait (3000); }
            });
        });
        expect (hasBytes.wait (2000));
        cache.setBudget (fileSize / 2);
        RemoteAudioCache::Usage usage;
        expect (cache.inspectUsage (true, *cancel, usage).wasOk());
        expectEquals (usage.used, fileSize);
        expectEquals (usage.limit, fileSize / 2);
        proceed.signal();
        auto lease = downloading.get();
        expect (lease.stream != nullptr, lease.error);
        if (lease.stream)
        {
            lease.stream->setPosition (44 + 1412 * 2);
            expectEquals (static_cast<int> (lease.stream->readShort()), static_cast<int> (WavServer::sample (1412)));
        }
        expect (cache.inspectUsage (true, *cancel, usage).wasOk());
        expectEquals (usage.used, fileSize);
        lease.stream.reset();
        expect (cache.inspectUsage (false, *cancel, usage).wasOk());
        expectEquals (usage.used, juce::int64 {});

        WavServer ranged;
        cache.setBudget (2 * 1024 * 1024);
        auto active = cache.open (ranged.resource(), cancel);
        expect (active.stream != nullptr);
        cache.setBudget (64 * 1024);
        if (active.stream)
        {
            active.stream->setPosition (44 + 2 * 510000);
            expectEquals (static_cast<int> (active.stream->readShort()), static_cast<int> (WavServer::sample (510000)));
        }
        expect (! cache.open (ranged.resource ("new-track"), cancel).stream);
        active.stream.reset();
        expect (cache.inspectUsage (false, *cancel, usage).wasOk());
        expect (usage.used <= usage.limit);
    }
    void testExpiredAddress (const juce::File& directory, const TrackSource& track)
    {
        beginTest ("Later 401 and 403 Range responses renew the decoder at the requested sample");
        for (const int code : { 401, 403 })
        {
            WavServer media;
            media.canonical = code == 401;
            RemotePlaybackService playback (directory.getChildFile (juce::Uuid().toString()));
            if (code == 403) playback.cacheForMaintenance().setBudget (2 * RemoteAudioDownload::blockSize);
            std::atomic_int calls {};
            playback.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& r)
            {
                r = media.resource();
                if (code == 403) r.version = "recording-edition";
                r.url = r.url.withParameter ("signature", ++calls == 1 ? "expired" : "renewed");
                return juce::Result::ok();
            });
            auto lease = playback.reference (track)(juce::AudioChannelSet::stereo());
            juce::AudioBuffer<float> sample (1, 1);
            expect (pumpUntil ([&] { return lease->read (sample, 0, 1) == PreparedRead::ready; }));
            if (code == 403)
                expect (pumpUntil ([&] { return lease->read (sample, 150000, 1) == PreparedRead::ready; }));
            media.expiredStatus = code;
            lease.reset();
            playback.cancelAll();
            playback.setPreloadTargets ({});
            lease = playback.reference (track)(juce::AudioChannelSet::stereo());
            expect (pumpUntil ([&] { return lease->read (sample, 0, 1) == PreparedRead::ready; }));
            expectEquals (calls.load(), 1);
            const int seek = code == 403 ? 300000 : 610125;
            expect (pumpUntil ([&] { return lease->read (sample, seek, 1) == PreparedRead::ready; }), lease->error());
            expectWithinAbsoluteError (sample.getSample (0, 0), WavServer::sample (seek) / 32768.0f, 0.00001f);
            expectEquals (calls.load(), 2);
        }
    }

    void testRepeatedRotations (const juce::File& directory, const TrackSource& track)
    {
        beginTest ("One lease renews through four successive address expirations after verified PCM progress");
        WavServer media (1200000);
        media.canonical = true;
        media.expiredStatus = 403;
        std::atomic_int resolutions {};
        RemotePlaybackService playback (directory.getChildFile (juce::Uuid().toString()));
        playback.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            resource = media.resource();
            resource.url = resource.url.withParameter ("generation", juce::String (resolutions++));
            return juce::Result::ok();
        });
        auto lease = playback.reference (track)(juce::AudioChannelSet::stereo());
        juce::AudioBuffer<float> pcm (1, 1);
        expect (pumpUntil ([&] { return lease->read (pcm, 0, 1) == PreparedRead::ready; }));
        for (auto frame : { 246812, 482713, 791024, 1081221 })
        {
            const auto generation = ++media.minimumGeneration;
            auto result = PreparedRead::pending;
            expect (pumpUntil ([&]
            {
                if (result == PreparedRead::pending) result = lease->read (pcm, frame, 1);
                return result != PreparedRead::pending;
            }));
            expect (result == PreparedRead::ready, lease->error());
            expectWithinAbsoluteError (pcm.getSample (0, 0), WavServer::sample (frame) / 32768.0f, 0.00001f);
            expectEquals (resolutions.load(), generation + 1);
        }
    }

    void testInvalidRenewal (const juce::File& directory, const TrackSource& track)
    {
        beginTest ("Unverified or changed representations and persistent denials terminate within the renewal budget");
        enum Change { tag, weak, version, length, unrelatedUrl, alwaysExpired, prefetchDenied };
        for (const auto change : { tag, weak, version, length, unrelatedUrl, alwaysExpired, prefetchDenied })
        {
            const bool permanent = change == alwaysExpired || change == prefetchDenied;
            WavServer media, shorter (700000);
            media.expiredStatus = 401;
            media.canonical = change != unrelatedUrl;
            std::atomic_int calls {};
            RemotePlaybackService playback (directory.getChildFile (juce::Uuid().toString()));
            playback.setResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& r)
            {
                bool renewed = ++calls > 1;
                r = renewed && change == length ? shorter.resource() : media.resource();
                r.version = change == unrelatedUrl ? "" : change == version && renewed ? "edition-two" : "edition-one";
                r.url = r.url.withParameter ("signature", renewed && ! permanent ? "renewed" : "expired");
                if (renewed && change == tag) media.changed = true;
                if (renewed && change == weak) media.weak = true;
                return juce::Result::ok();
            });
            auto lease = playback.reference (track)(juce::AudioChannelSet::stereo());
            juce::AudioBuffer<float> pcm (1, 1);
            expect (pumpUntil ([&] { return lease->read (pcm, 0, 1) == PreparedRead::ready; }));
            bool delivered = false;
            expect (pumpUntil ([&]
            {
                // At 85000 the demanded block is cached; the next PCM block reaches the denied range.
                const auto state = lease->read (pcm, change == prefetchDenied ? 85000 : 530000, 1);
                delivered |= state == PreparedRead::ready;
                return state == PreparedRead::failed || calls.load() > 3;
            }));
            expect (lease->error().isNotEmpty());
            if (change != prefetchDenied) expect (! delivered);
            expectEquals (calls.load(), permanent ? 3 : 2);
        }
    }

    void testRenewalTransport (const juce::File& directory)
    {
        beginTest ("Buffering holds the rendered position and renewal respects pause and manual Next");
        enum class Command { resume, next, clear };
        for (const auto command : { Command::resume, Command::next, Command::clear })
        {
            WavServer media;
            media.canonical = true;
            media.expiredStatus = 403;
            auto local = directory.getChildFile ("next.wav");
            expect (local.replaceWithData (media.wav.getData(), media.wav.getDataSize()));
            struct Gate { std::atomic_int calls {}; std::atomic_bool waiting {}, released {}, cancelled {}; };
            auto gate = std::make_shared<Gate>();
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            OfflinePlayer player (std::move (backend), {}, directory.getChildFile ("renew-art"),
                                  directory.getChildFile (juce::Uuid().toString()));
            player.setRemotePlaybackResolver ([gate, resource = media.resource()] (const TrackSource&, const std::atomic_bool& cancel,
                                                                                   ResolvedMusicResource& out)
            {
                const bool renew = ++gate->calls > 1;
                if (renew)
                {
                    gate->waiting = true;
                    while (! gate->released && ! cancel) juce::Thread::sleep (1);
                    gate->cancelled = cancel.load();
                }
                out = resource;
                out.url = resource.url.withParameter ("signature", renew ? "renewed" : "expired");
                return juce::Result::ok();
            });
            auto remote = importedTrack();
            player.importPreparedTracks ({ remote, TrackMetadataReader().read (local) }, "all");
            auto localId = player.getLibrary().findTrackByFile (local)->id;
            player.setVolume (1);
            expect (player.playLibraryTracks ({ remote.track.id, localId }));
            const auto occurrence = player.getLoadedTrackId();
            juce::AudioBuffer<float> pcm (2, 256);
            expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
            expect (pumpUntil ([&]
            {
                for (int n = 0; n < 16; ++n) device->render (pcm);
                return gate->waiting && player.getViewState().loading && player.getCurrentPositionSeconds() > 0 && pcm.getMagnitude (0, 256) == 0.0f;
            }));
            const auto position = player.getCurrentPositionSeconds();
            for (int n = 0; n < 48; ++n) device->render (pcm);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 0.000001);
            expectEquals (player.getLoadedTrackId(), occurrence);
            if (command != Command::resume)
            {
                if (command == Command::next) expect (player.nextTrack());
                else player.clearPlaylist();
                expect (pumpUntil ([&] { return gate->cancelled.load(); }));
                gate->released = true;
                if (command == Command::next) expectEquals (player.getPlaylist().getSelectedTrack()->libraryId, localId);
                else expect (player.getPlaylist().isEmpty() && ! player.isPlaying());
                expect (player.getLoadedTrackId() != occurrence);
            }
            else
            {
                expect (player.setPlaying (false));
                device->render (pcm); // Deliver the transport's final callback while the resolver is held.
                gate->released = true;
                expect (pumpUntil ([&] { return media.farRequests.load() > 0; }));
                device->render (pcm);
                expect (! player.isPlaying() && pcm.getMagnitude (0, 256) == 0.0f);
                expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 0.000001);
                expect (player.setPlaying (true));
                expect (pumpUntil ([&]
                {
                    if (player.getCurrentPositionSeconds() <= position) device->render (pcm);
                    return player.getCurrentPositionSeconds() > position;
                }));
                expectEquals (player.getLoadedTrackId(), occurrence);
                expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position + 256.0 / 48000, 0.000001);
                const auto frame = juce::roundToInt (position * 48000);
                expectWithinAbsoluteError (pcm.getSample (0, 32), WavServer::sample (frame + 32) / 32768.0f * 0.70710678f, 0.00015f);
            }
        }
    }

    void testPublication (const juce::File& directory)
    {
        beginTest ("Replacing a future decoder whose metadata is ready releases the old lookahead");
        juce::TimeSliceThread producer ("Publication test");
        producer.startThread();
        juce::AudioFormatManager formats;
        auto* probe = new ProbeFormat;
        formats.registerFormat (probe, true);
        GaplessAudioSource gapless (formats, producer);
        gapless.prepareToPlay (128, 48000);
        auto a = std::make_shared<GatedPcm> (4096, 0.25f);
        auto b = std::make_shared<GatedPcm> (4096, -0.75f, true);
        auto c = std::make_shared<GatedPcm> (8192, 0.5f);
        expect (gapless.loadPlan ({ { a->item (1, a), b->item (2, b) }, -1 }));
        expect (b->requested.wait (2000));
        expect (gapless.setUpcoming ({ c->item (3, c) }, -1));
        const bool replacementRequested = c->requested.wait (500);
        expect (replacementRequested);
        b->failed = true;
        juce::AudioBuffer<float> pcm (2, 128);
        bool heardC = false;
        expect (pumpUntil ([&]
        {
            gapless.getNextAudioBlock ({ &pcm, 0, 128 });
            if (gapless.progress().token == 3 && std::abs (pcm.getSample (0, 127) - 0.5f) < 0.00001f)
                heardC = true;
            return heardC || gapless.progress().finished;
        }));
        expect (heardC);
        expect (gapless.drainPreparationFailures().empty());

        beginTest ("Mixed-plan local PCM is decoded by the producer during output reconfiguration");
        const auto local = directory.getChildFile ("thread-probe.wav");
        expect (local.replaceWithText ("fixture"));
        expect (gapless.loadPlan ({ { {local, 4}, c->item (3, c) }, -1 }));
        probe->observe = true;
        expect (gapless.reconfigureOutput (juce::AudioChannelSet::create5point1(), 48000).wasOk());
        expect (probe->produced.wait (2000));
        expect (! probe->controlRead.load());
    }
    static TrackMetadataResult importedTrack()
    {
        TrackMetadataResult r;
        r.ok = true;
        r.track.title = "Gated";
        r.track.source.kind = TrackSource::Kind::catalog;
        r.track.source.provider = "fixture";
        r.track.source.itemId = "gated";
        return r;
    }
    void testPendingEdits (const juce::File& directory)
    {
        WavServer server;
        auto a = directory.getChildFile ("queue-a.wav"), c = directory.getChildFile ("queue-c.wav"), d = directory.getChildFile ("queue-d.wav");
        for (const auto& file : { a, c, d }) expect (file.replaceWithData (server.wav.getData(), server.wav.getDataSize()));
        for (bool fail : { true, false })
        {
            beginTest (fail ? "A failed manual Next follows the latest Play Next edit"
                            : "Successful direct selection retains a Play Next edit made during loading");
            juce::WaitableEvent entered, release;
            auto player = std::make_unique<OfflinePlayer> (std::make_unique<LibraryAudioBackend>(), PluginScannerConfiguration {},
                directory.getChildFile ("covers"), directory.getChildFile ("edits"), MusicSourceStore (directory.getChildFile ("edits-config.xml")));
            expect (player->musicSources().setAudioCachePolicy (false, 0).wasOk());
            player->setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool& cancelled, ResolvedMusicResource& r)
            {
                entered.signal();
                while (! cancelled && ! release.wait (10)) {}
                if (fail || cancelled) return juce::Result::fail ("Fixture unavailable.");
                r = server.resource();
                return juce::Result::ok();
            });
            auto b = importedTrack();
            const auto bid = b.track.id;
            TrackMetadataReader reader;
            player->importPreparedTracks ({ b, reader.read (a), reader.read (c), reader.read (d) }, "all");
            const auto id = [&] (const juce::File& f) { return player->getLibrary().findTrackByFile (f)->id; };
            expect (player->playLibraryTracks ({ id (a), bid, id (c) }));
            expect (fail ? player->nextTrack() : player->selectTrack (1));
            expect (entered.wait (2000));
            player->setShuffleEnabled (true);
            expect (player->enqueueLibraryTracks ({ id (d) }, true));
            release.signal();
            expect (pumpUntil ([&] { return ! player->getViewState().loading; }));
            if (! fail)
            {
                const auto priorities = player->getPlaylist().capturePendingNextTracks();
                expect (std::any_of (priorities.begin(), priorities.end(), [&] (const auto& next)
                {
                    const auto* entry = player->getPlaylist().getTrack (player->getPlaylist().indexOfId (next.id));
                    return entry && entry->libraryId == id (d);
                }));
                expect (player->nextTrack());
            }
            expectEquals (player->getPlaylist().getSelectedTrack()->libraryId, id (d));
        }
    }
    void testResolverTransition (const juce::File& directory)
    {
        beginTest ("Resolver changes use the actual published occurrence between UI polls");
        WavServer shortRemote (2048);
        const auto local = directory.getChildFile ("queue-a.wav");
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        OfflinePlayer player (std::move (backend), {}, directory.getChildFile ("covers"), directory.getChildFile ("resolver-transition"));
        player.setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& r)
        { r = shortRemote.resource(); return juce::Result::ok(); });
        auto remote = importedTrack();
        const auto rid = remote.track.id;
        player.importPreparedTracks ({ remote, TrackMetadataReader().read (local) }, "all");
        const auto lid = player.getLibrary().findTrackByFile (local)->id;
        expect (player.playLibraryTracks ({ rid, lid }));
        expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
        juce::AudioBuffer<float> pcm (2, 256);
        expect (pumpUntil ([&]
        {
            device->render (pcm);
            return player.getCurrentPositionSeconds() > 0.1;
        }));
        const auto position = player.getCurrentPositionSeconds();
        expectEquals (player.getPlaylist().getSelectedTrack()->libraryId, rid);
        player.setRemotePlaybackResolver ({});
        expect (! player.getViewState().loading);
        expectEquals (player.getPlaylist().getSelectedTrack()->libraryId, lid);
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 0.00001);
    }
    void testWebDavResolverChange (const juce::File& directory)
    {
        beginTest ("Replacing an extension keeps a pending WebDAV request and its playback generation");
        WavServer server;
        MusicSourceStore store (directory.getChildFile ("webdav-controller.xml"));
        MusicSourceConfiguration config;
        config.cacheCurrentTrack = false; config.preloadTracks = 0;
        config.webDavConnections.push_back ({ "fixture", "Fixture", server.resource().url.toString (true).upToLastOccurrenceOf ("/", false, false), {}, {}, {} });
        expect (store.save (config).wasOk());
        OfflinePlayer player (std::make_unique<LibraryAudioBackend>(), {}, directory.getChildFile ("covers"),
                              directory.getChildFile ("webdav-controller"), store);
        auto web = importedTrack(), extension = importedTrack();
        web.track.source.kind = TrackSource::Kind::webdav;
        web.track.source.connectionId = "fixture";
        web.track.source.path = "long.wav";
        const auto id = web.track.id, eid = extension.track.id;
        player.importPreparedTracks ({ web, extension }, "all");
        server.hold = true;
        expect (player.playLibraryTracks ({ id, eid }));
        expect (server.arrived.wait (2000));
        player.setRemotePlaybackResolver ({});
        server.hold = false;
        expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
        expectEquals (server.initialRequests.load(), 1);
        const auto published = player.getPlaybackQueueVersion();
        player.setRemotePlaybackResolver ({});
        expect (player.getPlaybackQueueVersion() == published);
        expect (! player.getViewState().loading);
    }
    void testPrevious (const juce::File& directory)
    {
        WavServer server;
        const auto a = directory.getChildFile ("queue-a.wav"), c = directory.getChildFile ("queue-c.wav");
        const auto d = directory.getChildFile ("queue-d.wav");
        for (const bool fail : { false, true })
        {
            beginTest (fail ? "Edited shuffle Previous skips a failed B from C and lands on A"
                            : "Edited shuffle Previous returns to B then A without adding a new history entry");
            struct Gates { juce::WaitableEvent entered, release; std::atomic_bool hold {}; };
            auto gates = std::make_shared<Gates>();
            OfflinePlayer player (std::make_unique<LibraryAudioBackend>(), {}, directory.getChildFile ("covers"),
                                  directory.getChildFile (fail ? "previous-failed" : "previous-ready"), MusicSourceStore (directory.getChildFile ("previous-config.xml")));
            expect (player.musicSources().setAudioCachePolicy (false, 0).wasOk());
            const RemotePlaybackService::Resolver resolver = [gates, fail, r = server.resource()] (const TrackSource&, const std::atomic_bool& cancelled,
                                                                                    ResolvedMusicResource& result)
            {
                if (gates->hold)
                {
                    gates->entered.signal();
                    while (! cancelled && ! gates->release.wait (10)) {}
                    if (fail) return juce::Result::fail ("Previous unavailable.");
                }
                result = r;
                return juce::Result::ok();
            };
            player.setRemotePlaybackResolver (resolver);
            auto b = importedTrack();
            const auto bid = b.track.id;
            TrackMetadataReader reader;
            player.importPreparedTracks ({ b, reader.read (a), reader.read (c), reader.read (d) }, "all");
            const auto id = [&] (const juce::File& file) { return player.getLibrary().findTrackByFile (file)->id; };
            expect (player.playLibraryTracks ({ id (a), bid, id (c) }));
            expect (player.setPlaying (false));
            player.setShuffleEnabled (true);
            expect (player.selectTrack (1));
            expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
            expect (player.selectTrack (2));
            player.setRemotePlaybackResolver (resolver);
            gates->hold = true;
            expect (player.previousTrack());
            expect (gates->entered.wait (2000));
            expect (player.enqueueLibraryTracks ({ id (d) }, true));
            PlayerAppState snapshot;
            juce::String snapshotError;
            expect (player.captureStateSnapshot (snapshot, snapshotError), snapshotError);
            snapshot.playlist.cancelPreview();
            expectEquals (snapshot.playlist.getSelectedTrack()->libraryId, bid);
            expect (snapshot.playlist.advanceToPreviousTrack());
            expectEquals (snapshot.playlist.getSelectedTrack()->libraryId, id (a));
            expect (player.getViewState().loading);
            gates->release.signal();
            expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
            if (! fail)
            {
                expectEquals (player.getPlaylist().getSelectedTrack()->libraryId, bid);
                expect (player.previousTrack());
            }
            expectEquals (player.getPlaylist().getSelectedTrack()->libraryId, id (a));
        }
    }
    void testClose (const juce::File& directory)
    {
        beginTest ("A slow resolver can release its resources after controller destruction returns to the message loop");
        struct Gates { juce::WaitableEvent entered, release, finished; std::atomic_bool messageReleased {}; };
        auto gates = std::make_shared<Gates>();
        auto player = std::make_unique<OfflinePlayer> (std::make_unique<LibraryAudioBackend>(), PluginScannerConfiguration {},
            directory.getChildFile ("covers"), directory.getChildFile ("close"));
        player->setRemotePlaybackResolver ([gates] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)
        {
            gates->entered.signal();
            gates->messageReleased = gates->release.wait (1500);
            gates->finished.signal();
            return juce::Result::fail ("Fixture closed.");
        });
        auto remote = importedTrack();
        const auto rid = remote.track.id;
        player->importPreparedTracks ({ remote }, "all");
        expect (player->playLibraryTracks ({ rid }));
        expect (gates->entered.wait (2000));
        player.reset();
        juce::MessageManager::callAsync ([gates] { gates->release.signal(); });
        expect (pumpUntil ([&] { return gates->finished.wait (0); }) || gates->messageReleased.load());
        expect (gates->messageReleased.load());
    }
    void testTransport (const juce::File& directory)
    {
        WavServer server;
        const auto local = directory.getChildFile ("local.wav");
        expect (local.replaceWithData (server.wav.getData(), server.wav.getDataSize()));
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        auto player = std::make_unique<OfflinePlayer> (std::move (backend), PluginScannerConfiguration {},
                                                      directory.getChildFile ("covers"), directory.getChildFile ("transport"));
        std::atomic_int resolveCount {};
        player->setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& r)
        {
            ++resolveCount;
            r = server.resource();
            r.allowInsecureHttp = true;
            return juce::Result::ok();
        });
        TrackMetadataResult remote;
        remote.ok = true;
        remote.track.title = "Remote";
        remote.track.source.kind = TrackSource::Kind::catalog;
        remote.track.source.provider = "fixture";
        remote.track.source.itemId = "music";
        const auto rid = remote.track.id;
        player->importPreparedTracks ({ remote, TrackMetadataReader().read (local) }, "all");
        const auto lid = player->getLibrary().findTrackByFile (local)->id;
        server.hold = true;
        beginTest ("Blocked opening preserves command delivery, latest seek and paused transport intent");
        expect (player->playLibraryTracks ({ rid, lid }));
        expect (server.arrived.wait (2000));
        const auto occurrence = player->getLoadedTrackId();
        expect (occurrence.isNotEmpty() && player->getViewState().loading);
        bool delivered = false;
        juce::MessageManager::callAsync ([&] { delivered = true; });
        expect (pumpUntil ([&] { return delivered; }));
        expect (player->setPlaying (false));
        expect (player->seekToRatio (0.8));
        expect (player->seekToSeconds (12, occurrence));
        expectWithinAbsoluteError (player->getCurrentPositionSeconds(), 12.0, 0.0001);
        juce::AudioBuffer<float> stereo (2, 256);
        device->render (stereo);
        expectWithinAbsoluteError (stereo.getMagnitude (0, 256), 0.0f, 0.00001f);
        PlayerAppState snapshot;
        juce::String error;
        expect (player->captureStateSnapshot (snapshot, error), error);
        expectWithinAbsoluteError (snapshot.playbackPositionSeconds, 12.0, 0.0001);
        server.hold = false;
        expect (pumpUntil ([&] { return ! player->getViewState().loading; }));
        expect (player->getViewState().remotePlaybackError.isEmpty(), player->getLastStatusMessage());
        expect (! player->isPlaying());
        expectWithinAbsoluteError (player->getCurrentPositionSeconds(), 12.0, 0.0001);

        beginTest ("Opt-in HTTP output routes real PCM through stereo, 5.1, 5.1.2 and 7.1.2");
        auto referenceBackend = std::make_unique<LibraryAudioBackend>();
        auto* referenceDevice = referenceBackend.get();
        OfflinePlayer reference (std::move (referenceBackend), {}, directory.getChildFile ("covers"), directory.getChildFile ("reference"));
        reference.addFiles ({ local });
        expect (reference.selectTrack (0));
        player->setVolume (1);
        reference.setVolume (1);
        for (const auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            expect (player->setOutputLayout (layout).isEmpty());
            expect (reference.setOutputLayout (layout).isEmpty());
            const auto seek = 3.0 + getChannelCount (layout);
            expect (reference.seekToSeconds (seek));
            const auto beforeSeek = resolveCount.load();
            expect (player->seekToSeconds (seek, occurrence));
            expect (pumpUntil ([&] { return ! player->getViewState().loading; }));
            expectEquals (resolveCount.load(), beforeSeek);
            expect (player->setPlaying (true));
            expect (reference.setPlaying (true));
            const auto count = getChannelCount (layout);
            juce::AudioBuffer<float> pcm (count, 256);
            juce::AudioBuffer<float> expected (count, 256);
            device->render (pcm);
            referenceDevice->render (expected);
            float delta = 0;
            for (int ch = 0; ch < count; ++ch)
                for (int n = 0; n < pcm.getNumSamples(); ++n)
                    delta = std::max (delta, std::abs (pcm.getSample (ch, n) - expected.getSample (ch, n)));
            expectWithinAbsoluteError (delta, 0.0f, 0.00001f);
            expect (reference.setPlaying (false));
            const int speaker = count == 2 ? 0 : toAudioChannelSet (layout).getChannelIndexForType (juce::AudioChannelSet::centre);
            expect (pcm.getMagnitude (speaker, 0, 256) > 0.02f);
            if (count > 2) expectWithinAbsoluteError (pcm.getMagnitude (0, 0, 256), 0.0f, 0.00001f);
            expect (player->setPlaying (false));
        }

        beginTest ("Next, deletion and Live cancel a blocked source and reject obsolete completions");
        server.hold = true;
        expect (player->playLibraryTracks ({ rid, lid }));
        expect (player->nextTrack());
        const auto localOccurrence = player->getLoadedTrackId();
        expectEquals (player->getPlaylist().getSelectedTrack()->libraryId, lid);
        expect (! player->getViewState().loading);
        server.hold = false;
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        expectEquals (player->getLoadedTrackId(), localOccurrence);
        server.hold = true;
        expect (player->selectTrack (0));
        expect (player->seekToSeconds (6));
        expect (player->selectAudioInput ("fixture-input").isEmpty());
        expect (player->isLiveInputSelected() && ! player->getViewState().loading);
        expect (player->selectAudioInput ({}).isEmpty());
        expect (player->getViewState().loading);
        expectWithinAbsoluteError (player->getCurrentPositionSeconds(), 6.0, 0.0001);
        expect (player->removeTrack (0));
        expect (! player->getViewState().loading);

        beginTest ("A Play Next priority is consumed when the remote occurrence is prepared");
        expect (player->playLibraryTracks ({ lid, lid }));
        player->setShuffleEnabled (true);
        expect (player->enqueueLibraryTracks ({ rid }, true));
        expect (! player->getPlaylist().capturePendingNextTracks().empty());
        expect (player->nextTrack());
        expect (player->getViewState().loading);
        expect (! player->getPlaylist().capturePendingNextTracks().empty());
        server.hold = false;
        expect (pumpUntil ([&] { return ! player->getViewState().loading; }));
        expect (player->getPlaylist().capturePendingNextTracks().empty());
        player->setShuffleEnabled (false);
        server.hold = true;

        beginTest ("Changing the source resolver discards a blocked preparation and permits a later retry");
        expect (player->playLibraryTracks ({ rid }));
        const auto replacementId = player->getLoadedTrackId();
        player->setRemotePlaybackResolver ([] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)
        { return juce::Result::fail ("Playback source: The source request timed out.\nCatalogue details: Fixture {code}"); });
        expect (pumpUntil ([&] { return ! player->getViewState().loading; }));
        expect (player->getLoadedTrackId().isEmpty() && player->getViewState().remotePlaybackError.isNotEmpty());
        expect (player->getLibrary().getTrack (rid)->available && replacementId.isNotEmpty());
        {
            const auto initial = I18n::currentLanguage();
            juce::ScopeGuard restore { [initial] { I18n::setLanguage (initial); } };
            for (const auto language : { I18n::Language::french, I18n::Language::english })
            {
                I18n::setLanguage (language);
                const auto expected = I18n::format ("status.remote.playbackAndDetails",
                    {{ "playback", I18n::tr ("status.source.timedOut") }, { "details", "Fixture {code}" }});
                const auto state = player->getViewState();
                expectEquals (state.remotePlaybackError, expected);
                expectEquals (state.statusMessage, expected);
                expectEquals (player->getLastStatusMessage(), expected);
            }
        }
        server.hold = false;
        player->setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& r)
        {
            ++resolveCount;
            r = server.resource();
            return juce::Result::ok();
        });
        server.hold = true;
        beginTest ("Restored remote positions prewarm while paused and shutdown cancels a blocked response");
        StateRestoreResult restored;
        restored.state = std::move (snapshot);
        expect (player->applyPreparedState (std::move (restored)));
        expect (player->getViewState().loading && ! player->isPlaying());
        expectWithinAbsoluteError (player->getCurrentPositionSeconds(), 12.0, 0.0001);
        server.hold = false;
        expect (pumpUntil ([&] { return ! player->getViewState().loading; }));
        server.arrived.reset();
        server.hold = true;
        expect (player->seekToSeconds (4));
        expect (server.arrived.wait (2000));
        const auto start = juce::Time::getMillisecondCounterHiRes();
        auto release = std::async (std::launch::async, [&]
        {
            for (int i = 0; i < 200 && server.hold; ++i) juce::Thread::sleep (10);
            server.hold = false;
        });
        player.reset();
        expect (juce::Time::getMillisecondCounterHiRes() - start < 1000);
        server.hold = false;
        release.get();
    }

    void testSkippedQueue (const juce::File& directory)
    {
        for (const bool remote : { false, true })
            for (const bool last : { false, true })
            {
                beginTest (juce::String ("Selecting an unavailable shuffle priority follows the displayed suffix / ")
                           + (remote ? "remote" : "local") + (last ? " final row" : " middle row"));
                WavServer clip (120000);
                const auto first = directory.getChildFile ("playing.wav"), local = directory.getChildFile ("unreachable.wav");
                expect (first.replaceWithData (clip.wav.getData(), clip.wav.getDataSize()) && first.copyFileTo (local));
                OfflinePlayer playback (std::make_unique<LibraryAudioBackend>(), {}, directory.getChildFile ("covers"),
                                        directory.getChildFile ("priority"), MusicSourceStore (directory.getChildFile ("priority.xml")));
                expect (playback.musicSources().setAudioCachePolicy (false, 0).wasOk());
                auto release = std::make_shared<juce::WaitableEvent> (true);
                playback.setRemotePlaybackResolver ([release] (const TrackSource&, const std::atomic_bool& cancelled, ResolvedMusicResource&)
                {
                    while (! cancelled && ! release->wait (10)) {}
                    return juce::Result::fail ("Source unavailable.");
                });
                const auto a = TrackMetadataReader().read (first);
                const auto x = remote ? importedTrack() : TrackMetadataReader().read (local);
                playback.importPreparedTracks ({ a, x }, "all");
                playback.setShuffleEnabled (true);
                expect (playback.playLibraryTracks ({ a.track.id }));
                std::vector<juce::String> ids { a.track.id, x.track.id };
                if (! last) ids.push_back (a.track.id);
                expect (playback.enqueueLibraryTracks (ids, true));
                const auto rows = playback.getPlaybackQueue();
                if (rows.size() != ids.size() + 1) { expect (false); return; }
                if (! remote) expect (local.deleteFile());
                const auto selected = rows[2].track.id;
                playback.selectTrack (playback.getPlaylist().indexOfId (selected), true);
                if (remote)
                {
                    if (! last) expect (playback.enqueueLibraryTracks ({ a.track.id }, false));
                    const auto loading = playback.getPlaybackQueue();
                    expect (loading.size() == (last ? 1 : 3) && loading.front().track.id == selected);
                    if (! last && loading.size() >= 2) expect (loading[1].track.id == rows[3].track.id);
                    release->signal();
                }
                expect (pumpUntil ([&] { playback.synchronizePlayback(); return ! playback.getViewState().loading; }));
                expect (playback.getPlaylist().playbackFailed (selected));
                expectEquals (playback.getLoadedTrackId(), last ? juce::String {} : rows[3].track.id);
                expect (playback.isPlaying() == ! last);
            }

        beginTest ("Each failed queue entry is skipped, with one notice per distinct cause and no error on the playing track");
        WavServer successor (4096);
        const auto path = directory.getChildFile ("current.wav");
        expect (path.replaceWithData (successor.wav.getData(), successor.wav.getDataSize()));
        OfflinePlayer player (std::make_unique<LibraryAudioBackend>(), {}, directory.getChildFile ("covers"),
                              directory.getChildFile ("skips"), MusicSourceStore (directory.getChildFile ("skips.xml")));
        expect (player.musicSources().setAudioCachePolicy (false, 0).wasOk());
        const juce::String denied = "Access denied.", missing = "Recording missing.";
        player.setRemotePlaybackResolver ([denied, missing, audio = successor.resource()]
            (const TrackSource& source, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            if (source.itemId == "denied") return juce::Result::fail (denied);
            if (source.itemId == "missing") return juce::Result::fail (missing);
            resource = audio;
            return juce::Result::ok();
        });
        auto a = importedTrack(), b = importedTrack(), next = importedTrack();
        a.track.source.itemId = "denied";
        b.track.source.itemId = "missing";
        player.importPreparedTracks ({ TrackMetadataReader().read (path), a, b, next }, "all");
        const auto current = player.getLibrary().findTrackByFile (path)->id;
        expect (player.playLibraryTracks ({ current, a.track.id, a.track.id, b.track.id, next.track.id }));
        // With preloading off, the successor is requested only after the producer skips all three entries.
        expect (successor.arrived.wait (2000));
        bool skipped = false;
        player.synchronizePlayback (true, &skipped);
        const auto queue = player.getPlaybackQueue();
        expect (skipped && queue.size() == 5 && queue.front().track.libraryId == current
                && queue.back().track.libraryId == next.track.id && ! queue.back().failed);
        expect (std::ranges::count_if (queue, [] (const auto& row) { return row.failed; }) == 3);
        const auto skippedNotice = player.takeQueueSkipNotice();
        expect (skippedNotice && ! player.takeQueueSkipNotice());
        if (skippedNotice)
        {
            const auto lines = juce::StringArray::fromLines (skippedNotice());
            expectEquals (lines[0], I18n::format ("player.queueSkippedMany", {{ "count", "3" }}));
            expect (lines.size() == 3 && lines.contains (denied) && lines.contains (missing), skippedNotice());
        }
        const auto notice = player.getLastStatusMessage();
        for (const auto& cause : { denied, missing })
            expect (notice.indexOf (cause) >= 0 && notice.indexOf (cause) == notice.lastIndexOf (cause), notice);
        expect (player.isPlaying() && player.getViewState().remotePlaybackError.isEmpty());
        player.synchronizePlayback (true, &skipped);
        expect (! skipped);

        beginTest ("Changing one remote source recovers its active and removed copies without retrying unrelated failures");
        if (queue.size() != 5) return;
        expect (player.removeUpcomingQueueEntries ({ queue[2].track.id, queue[3].track.id }));
        player.setRemotePlaybackResolver ([audio = successor.resource()] (const TrackSource&, const std::atomic_bool&,
                                                                         ResolvedMusicResource& resource)
        {
            resource = audio;
            return juce::Result::ok();
        }, [] (const TrackSource& source) { return source.itemId == "denied"; });
        expect (player.undoCollectionEdit ("queue"));
        const auto recovered = player.getPlaybackQueue();
        expect (recovered.size() == 5 && ! recovered[1].failed && ! recovered[2].failed && recovered[3].failed);
        for (const auto row : { 1u, 2u, 4u })
        {
            expect (player.nextTrack());
            expect (pumpUntil ([&] { player.synchronizePlayback(); return ! player.getViewState().loading; }));
            expect (player.isPlaying() && player.getLoadedTrackId() == queue[row].track.id);
        }

        for (const bool shuffle : { false, true })
        {
            beginTest (shuffle ? "Shuffle retains a failed Play Next occurrence after handoff and edits"
                               : "An appended failure stays in place through handoff and retry");
            std::atomic_bool online { false };
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            OfflinePlayer playback (std::move (backend), {}, directory.getChildFile ("covers"),
                                    directory.getChildFile ("retry"), MusicSourceStore (directory.getChildFile ("retry.xml")));
            expect (playback.musicSources().setAudioCachePolicy (false, 0).wasOk());
            playback.setRemotePlaybackResolver ([&online, audio = successor.resource()]
                (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            {
                if (! online) return juce::Result::fail ("Offline");
                resource = audio;
                return juce::Result::ok();
            });
            playback.importPreparedTracks ({ TrackMetadataReader().read (path), a }, "all");
            const auto local = playback.getLibrary().findTrackByFile (path)->id;
            playback.setShuffleEnabled (shuffle);
            expect (playback.playLibraryTracks ({ local }));
            std::vector<juce::String> added;
            expect (playback.enqueueLibraryTracks ({ a.track.id, local }, shuffle, {}, &added));
            if (added.size() != 2) return;
            expect (pumpUntil ([&] { playback.synchronizePlayback(); return playback.getPlaylist().playbackFailed (added[0]); }));
            expect (playback.getLibrary().getTrack (a.track.id)->available);
            juce::AudioBuffer<float> output (2, 256);
            expect (pumpUntil ([&]
            {
                device->render (output);
                playback.synchronizePlayback();
                return playback.getLoadedTrackId() == added[1];
            }));
            const auto retained = [&]
            {
                const auto rows = playback.getPlaybackQueue();
                return std::ranges::count_if (rows, [&] (const auto& row)
                    { return row.track.id == added[0] && row.failed && ! row.current; }) == 1;
            };
            expect (retained());
            expect (playback.enqueueLibraryTracks ({ local }, false));
            expect (retained());
            expect (playback.removeUpcomingQueueEntries ({ added[0] }));
            expect (playback.undoCollectionEdit ("queue"));
            expect (retained());
            const auto plan = playback.getPlaylist().continuousPlaybackPlan();
            expect (std::ranges::find (plan.trackIds, added[0]) == plan.trackIds.end());
            online = true;
            expect (playback.selectTrack (playback.getPlaylist().indexOfId (added[0])) && playback.setPlaying (true));
            expect (pumpUntil ([&] { return ! playback.getViewState().loading; }));
            expect (playback.isPlaying() && playback.getLoadedTrackId() == added[0]);
            const auto rows = playback.getPlaybackQueue();
            expect (std::ranges::any_of (rows, [&] (const auto& row)
                { return row.track.id == added[0] && row.current && ! row.failed; }));
        }

        beginTest ("Repeat all skips the failed occurrence across cycles and plays a separate copy of the same song");
        std::atomic_int requests { 0 };
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        OfflinePlayer looping (std::move (backend), {}, directory.getChildFile ("covers"),
                               directory.getChildFile ("loop"), MusicSourceStore (directory.getChildFile ("loop.xml")));
        expect (looping.musicSources().setAudioCachePolicy (false, 0).wasOk());
        looping.setRemotePlaybackResolver ([&requests, audio = successor.resource()]
            (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            if (++requests == 1) return juce::Result::fail ("Offline");
            resource = audio;
            return juce::Result::ok();
        });
        looping.importPreparedTracks ({ TrackMetadataReader().read (path), a }, "all");
        const auto local = looping.getLibrary().findTrackByFile (path)->id;
        looping.setRepeatMode (RepeatMode::all);
        expect (looping.playLibraryTracks ({ local, a.track.id, local, a.track.id }));
        const auto rows = looping.getPlaybackQueue();
        if (rows.size() != 4) { expect (false, "Expected four queue occurrences"); return; }
        juce::AudioBuffer<float> output (2, 256);
        auto previous = rows.front().track.id;
        for (const auto index : { 2, 3, 0, 2 })
        {
            expect (pumpUntil ([&]
            {
                device->render (output);
                looping.synchronizePlayback();
                return looping.getLoadedTrackId() != previous;
            }));
            previous = looping.getLoadedTrackId();
            expectEquals (previous, rows[static_cast<size_t> (index)].track.id);
        }
        expect (looping.getPlaylist().playbackFailed (rows[1].track.id));
        expect (! looping.getPlaylist().playbackFailed (rows[3].track.id));
    }

    void testRestoredPlayRequest (const juce::File& directory)
    {
        WavServer audio (8192);
        const auto file = directory.getChildFile ("after-restore.wav");
        expect (file.replaceWithData (audio.wav.getData(), audio.wav.getDataSize()));
        for (bool play : { false, true })
        {
            beginTest (play ? "Play during session restoration advances past a failed preload"
                            : "Restoring a paused session never starts the next track on its own");
            OfflinePlayer player (std::make_unique<LibraryAudioBackend>(), {}, directory.getChildFile ("covers"),
                                  directory.getChildFile ("restore-cache"), MusicSourceStore (directory.getChildFile ("restore.xml")));
            player.setRemotePlaybackResolver ([] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource&)
                { return juce::Result::fail ("Offline"); });
            const auto remote = importedTrack();
            player.importPreparedTracks ({ remote, TrackMetadataReader().read (file) }, "all");
            expect (player.enqueueLibraryTracks ({ remote.track.id, player.getLibrary().findTrackByFile (file)->id }, false));
            StateRestoreResult restored;
            juce::String error;
            expect (player.captureStateSnapshot (restored.state.emplace(), error), error);
            expect (player.applyPreparedState (std::move (restored)));
            expect (player.getViewState().loading && ! player.isPlaying());
            if (play) expect (player.setPlaying (true));
            expect (pumpUntil ([&] { return ! player.getViewState().loading; }));
            expect (player.isPlaying() == play);
            expect (player.getPlaylist().playbackFailed (player.getPlaylist().getTrack (0)->id) == play);
            if (play) expectEquals (player.getLoadedTrackId(), player.getPlaylist().getTrack (1)->id);
        }
    }

    void testRecoveredCopy (const juce::File& directory)
    {
        for (bool manual : { false, true })
        {
            beginTest (manual ? "Next reaches a recovered copy at the end of the queue"
                              : "A natural handoff to a recovered copy repairs file availability");
            WavServer gate (8192);
            gate.hold = true;
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            OfflinePlayer player (std::move (backend), {}, directory.getChildFile ("covers"),
                                  directory.getChildFile ("recovery"), MusicSourceStore (directory.getChildFile ("recovery.xml")));
            expect (player.musicSources().setAudioCachePolicy (false, 0).wasOk());
            player.setRemotePlaybackResolver ([audio = gate.resource()]
                (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            {
                resource = audio;
                return juce::Result::ok();
            });
            const auto first = directory.getChildFile ("first.wav"), copy = directory.getChildFile ("copy.wav");
            expect (first.replaceWithData (gate.wav.getData(), gate.wav.getDataSize()) && first.copyFileTo (copy));
            const auto middle = importedTrack();
            TrackMetadataReader reader;
            player.importPreparedTracks ({ reader.read (first), reader.read (copy), middle }, "all");
            const auto a = player.getLibrary().findTrackByFile (first)->id;
            const auto b = player.getLibrary().findTrackByFile (copy)->id;
            expect (copy.deleteFile() && player.playLibraryTracks ({ a, b, middle.track.id, b }));
            const auto rows = player.getPlaybackQueue();
            expect (gate.arrived.wait (3000));
            player.synchronizePlayback();
            expect (first.copyFileTo (copy));
            gate.hold = false;
            if (rows.size() != 4) { expect (false); return; }
            juce::AudioBuffer<float> output (2, 256);
            const auto reached = [&] (size_t row)
            {
                device->render (output);
                player.synchronizePlayback();
                return player.getLoadedTrackId() == rows[row].track.id && output.getMagnitude (0, 256) > 0.01f;
            };
            expect (pumpUntil ([&] { return reached (2); }));
            if (manual) expect (player.nextTrack());
            expect (pumpUntil ([&] { return reached (3); }));
            expect (player.getLibrary().getTrack (b)->available && player.getPlaylist().getSelectedTrack()->available);
            expect (player.getPlaylist().playbackFailed (rows[1].track.id));
            expect (! player.getPlaylist().playbackFailed (rows[3].track.id));
        }
    }

    void testBufferedRepeat (const juce::File& directory)
    {
        enum class Action { natural, next, append, seek, layout, duplicate };
        for (const auto& [action, label] : { std::pair { Action::natural, "natural handoff" },
                                             std::pair { Action::next, "manual Next" },
                                             std::pair { Action::append, "append" },
                                             std::pair { Action::seek, "seek within A" },
                                             std::pair { Action::layout, "switch to 5.1" },
                                             std::pair { Action::duplicate, "a later local duplicate fails before an edit" } })
        {
            const bool duplicate = action == Action::duplicate;
            const bool samePlan = action == Action::natural || action == Action::seek || action == Action::layout;
            beginTest (juce::String ("A later failure leaves the buffered first pass playable / ") + label);
            WavServer gate (8192);
            gate.hold = true;
            auto backend = std::make_unique<LibraryAudioBackend>();
            auto* device = backend.get();
            OfflinePlayer player (std::move (backend), {}, directory.getChildFile ("covers"),
                                  directory.getChildFile ("buffered"), MusicSourceStore (directory.getChildFile ("buffered.xml")));
            expect (player.musicSources().setAudioCachePolicy (false, 0).wasOk());
            player.setRemotePlaybackResolver ([audio = gate.resource()]
                (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
            {
                resource = audio;
                return juce::Result::ok();
            });
            const auto first = directory.getChildFile ("first.wav"), second = directory.getChildFile ("second.wav");
            expect (first.replaceWithData (gate.wav.getData(), gate.wav.getDataSize()));
            expect (first.copyFileTo (second));
            const auto third = importedTrack();
            TrackMetadataReader reader;
            player.importPreparedTracks ({ reader.read (first), reader.read (second), third }, "all");
            const auto a = player.getLibrary().findTrackByFile (first)->id;
            const auto b = player.getLibrary().findTrackByFile (second)->id;
            std::vector<juce::String> ids { a, b, third.track.id };
            if (duplicate) ids.push_back (b);
            else player.setRepeatMode (RepeatMode::all);
            expect (player.playLibraryTracks (ids));
            const auto rows = player.getPlaybackQueue();
            if (rows.size() != ids.size()) { gate.hold = false; expect (false, "Expected all queue entries"); return; }

            // Reaching C guarantees that only the later B needs to reopen the file.
            expect (gate.arrived.wait (3000));
            const auto before = player.getPlaybackQueueVersion();
            expect (second.deleteFile());
            gate.hold = false;
            bool reported = false;
            expect (pumpUntil ([&]
            {
                bool failed = false;
                player.synchronizePlayback (true, &failed);
                reported |= failed;
                return player.getPlaybackQueueVersion() != before;
            }));
            expect (reported == duplicate && static_cast<bool> (player.takeQueueSkipNotice()) == duplicate);
            const auto pending = player.getPlaybackQueue();
            expect (pending.size() == ids.size() && pending[1].track.id == rows[1].track.id && ! pending[1].failed);
            if (duplicate) expect (pending.back().track.id == rows.back().track.id && pending.back().failed);
            expect (first.copyFileTo (second));
            if (action == Action::next) expect (player.nextTrack());
            if (action == Action::append || duplicate) expect (player.enqueueLibraryTracks ({ a }, false));
            if (action == Action::seek) expect (player.seekToSeconds (0.075, rows[0].track.id));
            if (action == Action::layout) expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty());

            juce::AudioBuffer<float> output (action == Action::layout ? 6 : 2, 256);
            expect (pumpUntil ([&]
            {
                device->render (output);
                player.synchronizePlayback();
                return player.getLoadedTrackId() != rows[0].track.id && output.getMagnitude (0, 256) > 0.01f;
            }));
            expectEquals (player.getLoadedTrackId(), rows[1].track.id);
            expect (! player.takeQueueSkipNotice());
            const auto& history = player.getLibrary().getPlayHistory();
            expect (history.size() == 2 && history.front().trackId == b && history.back().trackId == a);
            auto previous = rows[1].track.id;
            const auto advance = [&] (juce::String expected)
            {
                expect (pumpUntil ([&]
                {
                    device->render (output);
                    player.synchronizePlayback();
                    return player.getLoadedTrackId() != previous;
                }));
                const auto notice = player.takeQueueSkipNotice();
                expect (static_cast<bool> (notice) == (samePlan && previous == rows[1].track.id));
                previous = player.getLoadedTrackId();
                expectEquals (previous, expected);
            };
            advance (rows[2].track.id);
            if (action == Action::append || duplicate) advance (player.getPlaylist().getTracks().back().id);
            if (duplicate) continue;
            advance (rows[0].track.id);
            // Manual Next and edits reopen the restored file in a new playback plan.
            advance (rows[samePlan ? 2 : 1].track.id);
            expect (player.getPlaylist().playbackFailed (rows[1].track.id) == samePlan);
        }
    }

    void testContinuous (const juce::File& directory)
    {
        beginTest ("A blocked future track retains the current clock through edits, occurrences and mixed-rate playback");
        WavServer remote (4096, 44100);
        WavServer localFile (4096);
        const auto path = directory.getChildFile ("short.wav");
        expect (path.replaceWithData (localFile.wav.getData(), localFile.wav.getDataSize()));
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        OfflinePlayer player (std::move (backend), {}, directory.getChildFile ("covers"), directory.getChildFile ("mixed"));
        player.setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& r)
        {
            r = remote.resource();
            return juce::Result::ok();
        });
        TrackMetadataResult track;
        track.ok = true;
        track.track.source.kind = TrackSource::Kind::catalog;
        track.track.source.provider = "fixture";
        track.track.source.itemId = "short";
        track.track.title = "Short remote";
        const auto rid = track.track.id;
        player.importPreparedTracks ({ track, TrackMetadataReader().read (path) }, "all");
        const auto lid = player.getLibrary().findTrackByFile (path)->id;
        remote.hold = true;
        expect (player.playLibraryTracks ({ lid, rid, rid, lid }));
        const auto& tracks = player.getPlaylist().getTracks();
        std::vector<juce::String> ids;
        for (const auto& t : tracks) ids.push_back (t.id);
        expectEquals (static_cast<int> (ids.size()), 4);
        if (ids.size() != 4) return;
        expect (remote.arrived.wait (2000));
        juce::AudioBuffer<float> pcm (2, 128);
        for (int i = 0; i < 100; ++i) device->render (pcm);
        const auto firstPosition = player.getCurrentPositionSeconds();
        device->render (pcm);
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), firstPosition, 0.00001);
        expectEquals (player.getLoadedTrackId(), ids[0]);
        expect (pumpUntil ([&] { return player.getViewState().loading; }));
        player.setRepeatMode (RepeatMode::all);
        expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty());
        pcm.setSize (6, 128);
        remote.hold = false;
        std::vector<juce::String> heard { ids[0] };
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 6000;
        while (heard.size() < 5 && juce::Time::getMillisecondCounterHiRes() < deadline)
        {
            device->render (pcm);
            player.synchronizePlayback();
            const auto id = player.getLoadedTrackId();
            if (heard.back() != id)
            {
                heard.push_back (id);
                expect (pcm.getMagnitude (0, 128) > 0.02f);
            }
            juce::Thread::sleep (1);
        }
        expect (heard == std::vector<juce::String> { ids[0], ids[1], ids[2], ids[3], ids[0] });

    }
};
class RemoteRecordingTransitionTests final : public juce::UnitTest
{
public:
    RemoteRecordingTransitionTests() : UnitTest ("RemoteRecordingTransition", "song-transition") {}

    void runTest() override
    {
        beginTest ("Distinct queue occurrences of one catalog recording retain its full duration");
        WavServer server (7 * 48000);
        const auto directory = juce::File (std::filesystem::temp_directory_path().string())
            .getNonexistentChildFile ("moonwake-recording-repeat", {}, false);
        expect (directory.createDirectory().wasOk());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (directory); } };
        auto backend = std::make_unique<LibraryAudioBackend>();
        auto* device = backend.get();
        const juce::ScopeGuard finishReaders { [&]
        {
            auto finished = std::make_shared<bool> (false);
            RemotePlaybackService::afterPendingCleanup ([finished] { *finished = true; });
            expect (pumpUntil ([&] { return *finished; }));
        } };
        OfflinePlayer player (std::move (backend), {}, directory.getChildFile ("covers"),
                              directory.getChildFile ("cache"), MusicSourceStore (directory.getChildFile ("sources.xml")));
        player.setRemotePlaybackResolver ([&] (const TrackSource&, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            resource = server.resource();
            return juce::Result::ok();
        });
        TrackMetadataResult first;
        first.ok = true;
        first.track.title = "Recording A";
        first.track.source.kind = TrackSource::Kind::catalog;
        first.track.source.provider = "fixture";
        first.track.source.itemId = "a";
        auto second = first;
        second.track.id = juce::Uuid().toString();
        second.track.title = "Recording B";
        second.track.album = "Incoming album";
        second.track.source.itemId = "b";
        player.importPreparedTracks ({first, second}, "all");
        player.setSongTransitionSettings ({SongTransitionMode::crossfade, 2., 0.});
        for (int pass = 0; pass < 3; ++pass)
        {
            const auto repeated = pass == 0;
            expect (player.playLibraryTracks ({first.track.id, repeated ? first.track.id : second.track.id}));
            const auto& occurrences = player.getPlaylist().getTracks();
            expectEquals (static_cast<int> (occurrences.size()), 2);
            if (occurrences.size() != 2) return;
            const auto current = occurrences[0].id, next = occurrences[1].id;
            expect (current != next);
            expect (pumpUntil ([&] { return player.isPlaying() && player.getLoadedTrackId() == current; }));
            const auto selection = player.displayPlayback().selectionRevision;
            juce::AudioBuffer<float> pcm (2, 256);
            bool switched = false;
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 12000.;
            while (player.getLoadedTrackId() == current && juce::Time::getMillisecondCounterHiRes() < deadline)
            {
                device->render (pcm);
                player.synchronizePlayback();
                const auto display = player.displayPlayback();
                if (! switched && display.track() && display.track()->id == next && player.getLoadedTrackId() == current)
                {
                    switched = true;
                    expect (display.track()->album == second.track.album);
                    expectWithinAbsoluteError (display.position, 1., .02);
                    expectWithinAbsoluteError (display.duration, 7., .02);
                    expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 6., .02);
                    if (pass == 2)
                    {
                        expect (player.seekDisplayedTrack (3., next));
                        expect (pumpUntil ([&] { return player.getLoadedTrackId() == next && ! player.getViewState().loading; }));
                        break;
                    }
                }
                juce::Thread::sleep (1);
            }
            expect (switched != repeated);
            expectEquals (player.getLoadedTrackId(), next);
            if (pass != 2) expect (player.displayPlayback().selectionRevision == selection);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds(), repeated ? 0. : pass == 2 ? 3. : 2., .02);
            expect (player.setPlaying (false));
        }
    }
} remoteRecordingTransitionTests;

class RemotePlaybackRetentionTests final : public juce::UnitTest
{
public:
    RemotePlaybackRetentionTests() : UnitTest ("RemotePlaybackRetention", "sources") {}

    void runTest() override
    {
        testCancelledSuccessor();
        testRetiredBudget();
    }

private:
    struct ResolverGate
    {
        juce::WaitableEvent entered, release { true };
        void wait() { entered.signal(); release.wait(); }
    };

    static TrackSource source (const juce::String& id)
    {
        TrackSource value;
        value.kind = TrackSource::Kind::catalog;
        value.provider = "retention-fixture";
        value.itemId = id;
        return value;
    }

    void finishReaders()
    {
        auto finished = std::make_shared<bool> (false);
        RemotePlaybackService::afterPendingCleanup ([finished] { *finished = true; });
        expect (pumpUntil ([&] { return *finished; }), "Playback workers must finish before their fixtures are destroyed.");
    }

    void expectReady (const std::shared_ptr<PreparedAudioReader>& reader)
    {
        juce::AudioBuffer<float> pcm (1, 1);
        auto state = PreparedRead::pending;
        expect (pumpUntil ([&] { state = reader->read (pcm, 123, 1); return state != PreparedRead::pending; }));
        expect (state == PreparedRead::ready, reader->error());
        if (state == PreparedRead::ready)
            expectWithinAbsoluteError (pcm.getSample (0, 0), WavServer::sample (123) / 32768.0f, 0.00001f);
    }

    void testCancelledSuccessor()
    {
        beginTest ("Cancelling an unopened successor releases the abandoned whole response");
        WavServer whole, small (6000);
        whole.ignore = true;
        whole.gateAfterBytes = 512 * 1024;
        whole.gateBody = true;
        const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (directory); } };
        juce::ScopeGuard finish { [&] { finishReaders(); } };
        auto firstGate = std::make_shared<ResolverGate>();
        auto secondGate = std::make_shared<ResolverGate>();
        RemotePlaybackService service (directory);
        juce::ScopeGuard release { [&]
        {
            firstGate->release.signal();
            secondGate->release.signal();
            whole.gateBody = false;
        } };
        service.setResolver ([firstGate, secondGate, large = whole.resource(), tiny = small.resource()]
            (const TrackSource& track, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            if (track.itemId == "first-gate") firstGate->wait();
            if (track.itemId == "second-gate") secondGate->wait();
            resource = track.itemId == "whole" ? large : tiny;
            return juce::Result::ok();
        });
        auto original = service.reference (source ("whole")) (juce::AudioChannelSet::stereo());
        expectReady (original);
        expect (whole.bodyGated.wait (2000));
        auto first = service.reference (source ("first-gate")) (juce::AudioChannelSet::stereo());
        expect (firstGate->entered.wait (2000));
        auto second = service.reference (source ("second-gate")) (juce::AudioChannelSet::stereo());
        auto successor = service.reference (source ("whole")) (juce::AudioChannelSet::stereo());
        original.reset();
        firstGate->release.signal();
        expect (secondGate->entered.wait (2000));
        successor.reset();
        secondGate->release.signal();
        expectReady (second);
        const std::atomic_bool cancelled {};
        RemoteAudioCache::Usage usage;
        expect (pumpUntil ([&]
        {
            return service.cacheForMaintenance().inspectUsage (false, cancelled, usage).wasOk()
                && usage.used <= static_cast<juce::int64> (2 * small.wav.getDataSize());
        }), "The cancelled whole response still owns its cache reservation.");
    }

    void testRetiredBudget()
    {
        beginTest ("Foreground playback reclaims retired audio while a preload resolver is blocked");
        WavServer large, small (6000);
        large.ignore = true;
        const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
        juce::ScopeGuard cleanup { [&] { deleteTestDirectory (directory); } };
        juce::ScopeGuard finish { [&] { finishReaders(); } };
        auto gate = std::make_shared<ResolverGate>();
        RemotePlaybackService service (directory);
        juce::ScopeGuard release { [&] { gate->release.signal(); } };
        service.cacheForMaintenance().setBudget (static_cast<juce::int64> (large.wav.getDataSize() + 8 * small.wav.getDataSize()));
        service.setResolver ([gate, full = large.resource(), tiny = small.resource()]
            (const TrackSource& track, const std::atomic_bool&, ResolvedMusicResource& resource)
        {
            if (track.itemId == "preload") gate->wait();
            resource = track.itemId.startsWith ("large") ? full : tiny;
            return juce::Result::ok();
        });
        {
            auto reader = service.reference (source ("large-old")) (juce::AudioChannelSet::stereo());
            expectReady (reader);
            expect (pumpUntil ([&]
            {
                const auto published = directory.findChildFiles (juce::File::findFiles, false, "*.audio");
                return published.size() == 1 && published[0].getSize() == static_cast<juce::int64> (large.wav.getDataSize());
            }), "The oldest whole response must finish before it becomes recent audio.");
        }
        for (int index = 0; index < 7; ++index)
        {
            auto reader = service.reference (source ("small-" + juce::String (index))) (juce::AudioChannelSet::stereo());
            expectReady (reader);
        }
        service.setPreloadTargets ({ source ("preload") });
        expect (gate->entered.wait (2000));
        {
            auto reader = service.reference (source ("small-last")) (juce::AudioChannelSet::stereo());
            expectReady (reader);
        }
        auto foreground = service.reference (source ("large-new")) (juce::AudioChannelSet::stereo());
        expectReady (foreground);
    }
} remotePlaybackRetentionTests;

static RemotePlaybackTests remotePlaybackTests;
#endif
}
