#include "sources/MusicSourceRuntime.h"
#include "sources/SourceScriptResult.h"
#include <juce_events/juce_events.h>
#include <future>
#include "fixtures/LoopbackHttp.h"
#if JUCE_MAC
 #include <Security/Security.h>
#endif

#if JUCE_MAC
namespace
{
template <typename T>
auto ownedCF (T* value)
{
    return std::unique_ptr<T, decltype (&CFRelease)> (value, &CFRelease);
}

class SourceRuntimeTests final : public juce::UnitTest
{
public:
    SourceRuntimeTests() : UnitTest ("MusicSourceRuntime", "Sources") {}
    void runTest() override
    {
        std::async (std::launch::async, [this] { runBackground(); }).get();
    }
private:
    void runBackground()
    {
        resultReader();
        const auto fixtures = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/sources");
        MusicSourceRuntime runtime (juce::File { MOONWAKE_RUNNER_PATH });
        std::atomic_bool cancelled { false };
        beginTest ("Native catalogue actions preserve IDs, duplicate playlist entries and errors");
        auto native = runtime.inspect (fixtures.getChildFile ("catalogue.js"), cancelled);
        expect (native.status.wasOk(), native.status.getErrorMessage());
        if (native.status.failed()) return;
        expect (! native.value.enabled);
        native.value.enabled = true;
        const auto catalogue = [&] (const char* action, const char* json)
        {
            auto result = runtime.invoke (native.value, "evening", action, juce::JSON::parse (json), cancelled);
            expect (result.status.wasOk(), result.status.getErrorMessage());
            return result.value;
        };
        const auto page = catalogue ("search", R"({"query":"session","limit":1})");
        expectEquals (page["items"][0]["id"].toString(), juce::String ("07"));
        expectEquals (page["nextCursor"].toString(), juce::String ("08"));
        const auto next = catalogue ("search", R"({"query":"session","limit":1,"cursor":"08"})");
        expectEquals (next["items"][0]["id"].toString(), juce::String ("08"));
        expect (next["nextCursor"].isVoid());
        const auto playlist = catalogue ("playlist", R"({"input":"show","limit":10})");
        expectEquals (playlist["id"].toString(), juce::String ("show"));
        expectEquals (playlist["items"].size(), 2);
        expectEquals (playlist["items"][0]["id"].toString(), playlist["items"][1]["id"].toString());
        const auto details = catalogue ("details", R"({"ids":["0008","0007"]})");
        expectEquals (details["items"][1]["id"].toString(), juce::String ("0007"));
        expectEquals (catalogue ("lyrics", R"({"id":"07"})")["lyric"].toString(), juce::String ("Under the trees"));
        expectEquals (catalogue ("artwork", R"({"id":"07"})")["url"].toString(), juce::String ("https://example.test/cover"));
        auto failed = runtime.invoke (native.value, "evening", "search",
            juce::JSON::parse (R"({"query":"reject"})"), cancelled);
        expect (failed.status.getErrorMessage().contains ("Recording unavailable"));
        TrackSource track;
        track.kind = TrackSource::Kind::catalog;
        track.provider = "evening";
        track.itemId = "07";
        const auto resolved = runtime.resolve (native.value, track, "wav", {}, cancelled);
        expect (resolved.status.wasOk(), resolved.status.getErrorMessage());
        expectEquals (resolved.value.identity, track.identity());
        expectEquals (resolved.value.headers["X-Session"], juce::String ("fixture"));
        expectEquals (resolved.value.sizeBytes, juce::int64 (2048));
        track.itemId = "private";
        expect (runtime.resolve (native.value, track, "wav", {}, cancelled).status.failed());
        beginTest ("LX receives its declared source key, exact musicInfo and local action shape");
        auto legacy = runtime.inspect (fixtures.getChildFile ("legacy.js"), cancelled);
        expect (legacy.status.wasOk(), legacy.status.getErrorMessage());
        if (legacy.status.failed()) return;
        legacy.value.enabled = true;
        expectEquals (legacy.updateLog, juce::String ("Updated recording notes"));
        track.provider = "performances";
        track.itemId = "00Mir";
        const auto info = juce::JSON::parse (R"({"songmid":"00Mir","songid":11})");
        auto url = runtime.resolve (legacy.value, track, "320k", info, cancelled);
        expect (url.status.wasOk(), url.status.getErrorMessage());
        expectEquals (url.value.url.toString (true), juce::String ("https://example.test/00Mir"));
        expect (runtime.resolve (legacy.value, track, "flac", info, cancelled).status.failed());
        expect (runtime.resolve (legacy.value, track, "320k", {}, cancelled).status.failed());
        track.provider = "sessions";
        track.itemId = "00017";
        url = runtime.resolve (legacy.value, track, "320k", juce::JSON::parse (R"({"id":"00017"})"), cancelled);
        expect (url.status.wasOk(), url.status.getErrorMessage());
        expectEquals (url.value.identity, track.identity());
        expectEquals (url.value.url.toString (true), juce::String ("https://example.test/00017"));
        track.provider = "undeclared";
        expect (runtime.resolve (legacy.value, track, "320k", info, cancelled).status.failed());
        track.provider = "local";
        track.itemId = "local1";
        url = runtime.resolve (legacy.value, track, {}, juce::JSON::parse (R"({"id":"local1"})"), cancelled);
        expectEquals (url.value.url.toString (true), juce::String ("https://example.test/local1"));
        auto params = juce::JSON::parse (R"({"publicMusicInfo":{"title":"Field take"}})");
        expectEquals (runtime.invoke (legacy.value, "local", "lyrics", params, cancelled).value["lyric"].toString(),
                      juce::String ("Field take"));
        expectEquals (runtime.invoke (legacy.value, "local", "artwork", params, cancelled).value["url"].toString(),
                      juce::String ("https://example.test/photo"));
        utilities (runtime, fixtures, cancelled);
        network (runtime, fixtures, cancelled);
        lifecycle (runtime, fixtures, cancelled);
        logMessage ("Healthy helper: peak RSS " + juce::String (native.peakResidentBytes)
            + " bytes, peak physical footprint " + juce::String (native.peakPhysicalFootprintBytes) + " bytes");
    }
    static juce::var object() { return juce::var (new juce::DynamicObject); }

    void resultReader()
    {
        using namespace std::chrono;
        using namespace sourceScriptResult;
        std::atomic_bool cancelled { false };
        const auto parse = [&] (const std::string& text, size_t nodes, juce::var& value)
        {
            std::unique_ptr<FILE, decltype (&std::fclose)> input (std::tmpfile(), std::fclose);
            if (! input || std::fwrite (text.data(), 1, text.size(), input.get()) != text.size())
                return juce::Result::fail ("Could not prepare JSON fixture.");
            std::rewind (input.get());
            return read (input.get(), text.size(), { cancelled }, value, nodes);
        };
        beginTest ("JSON work charges containers, keys and scalar values before decoding");
        juce::var value;
        const std::string small = R"({"items":[[[]],[0]]})";
        expect (parse (small, 7, value).wasOk());
        expect (value["items"].size() == 2 && value["items"][0][0].isArray());
        expect (parse (small, 6, value).failed());

        beginTest ("JSON preserves signed integer boundaries, lexical strings and finite floating values");
        const auto numeric = parse (R"({"min":-9223372036854775808,"max":9223372036854775807,"label":"00017","decimal":-3.125,"exponent":1.25e+2,"largeFloat":9223372036854775808.0})", 32, value);
        expect (numeric.wasOk(), numeric.getErrorMessage());
        if (numeric.wasOk())
        {
            expect (value["min"].isInt64() && static_cast<juce::int64> (value["min"]) == INT64_MIN);
            expect (value["max"].isInt64() && static_cast<juce::int64> (value["max"]) == INT64_MAX);
            expectEquals (value["label"].toString(), juce::String ("00017"));
            expect (value["decimal"].isDouble() && juce::exactlyEqual (static_cast<double> (value["decimal"]), -3.125));
            expect (value["exponent"].isDouble() && juce::exactlyEqual (static_cast<double> (value["exponent"]), 125.0));
            expect (value["largeFloat"].isDouble() && juce::exactlyEqual (static_cast<double> (value["largeFloat"]), 0x1p63));
        }
        expect (parse ("[9223372036854775808]", 4, value).failed());
        expect (parse ("[-9223372036854775809]", 4, value).failed());

        beginTest ("Cancellation and deadline during result reads preserve the previous output");
        for (bool expire : { false, true })
        {
            struct ReadState { std::atomic_bool& stop; bool expire; std::chrono::steady_clock::time_point until; int reads = 0; };
            ReadState state { cancelled, expire, steady_clock::now() + seconds (1) };
            auto onRead = [] (void* opaque, char* data, int capacity)
            {
                auto& context = *static_cast<ReadState*> (opaque);
                if (capacity < 2) return -1;
                ++context.reads;
                std::memcpy (data, "{}", 2);
                if (context.expire) std::this_thread::sleep_until (context.until);
                else context.stop.store (true);
                return 2;
            };
            std::unique_ptr<FILE, decltype (&std::fclose)> stream (funopen (&state, onRead, nullptr, nullptr, nullptr), std::fclose);
            expect (stream != nullptr);
            if (! stream) return;
            value = "previous";
            const auto status = read (stream.get(), 2, { cancelled, state.until }, value);
            expectEquals (state.reads, 1);
            expect (status.getErrorMessage().contains (expire ? "deadline" : "cancel"), status.getErrorMessage());
            expectEquals (value.toString(), juce::String ("previous"));
            cancelled.store (false);
        }
    }


    void utilities (MusicSourceRuntime& runtime, const juce::File& fixtures, std::atomic_bool& cancel)
    {
        beginTest ("Byte views, AES-CBC/ECB vectors, MD5, RSA decryption and bounded zlib streams");
        auto probe = runtime.inspect (fixtures.getChildFile ("utility.js"), cancel);
        expect (probe.status.wasOk(), probe.status.getErrorMessage());
        probe.value.enabled = true;
        const auto call = [&] (juce::var params) { return runtime.invoke (probe.value, "fixture", "details", params, cancel); };
        auto result = call (object());
        expect (result.status.wasOk(), result.status.getErrorMessage());
        expectEquals (result.value["view"].toString(), juce::String ("6163"));
        expectEquals (result.value["copy"].toString(), juce::String ("YmM="));
        expectEquals (result.value["roundTrip"].toString(), juce::String ("ac"));
        expectEquals (result.value["digest"].toString(), juce::String ("900150983cd24fb0d6963f7d28e17f72"));
        expectEquals (result.value["ecb"].toString(), juce::String ("1d25821c3e311eea2d4dd8633a25c1b5"));
        expectEquals (result.value["cbc"].toString(), juce::String ("a0e69686d97ad28fde5a4f3d3eeb455b"));
        expectEquals (static_cast<int> (result.value["random"]), 23);
        expect (static_cast<bool> (result.value["pure"]));

        const auto verifyRsa = [&]
        {
            const auto ready = [this] (bool ok, const juce::String& message = {})
            {
                expect (ok, message);
                return ok;
            };
            const int bits = 2048;
            const auto keySize = ownedCF (CFNumberCreate (nullptr, kCFNumberIntType, &bits));
            if (! ready (keySize != nullptr)) return;
            const void* keys[] { kSecAttrKeyType, kSecAttrKeySizeInBits };
            const void* values[] { kSecAttrKeyTypeRSA, keySize.get() };
            const auto attrs = ownedCF (CFDictionaryCreate (nullptr, keys, values, 2,
                &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
            if (! ready (attrs != nullptr)) return;
            const auto secret = ownedCF (SecKeyCreateRandomKey (attrs.get(), nullptr));
            if (! ready (secret != nullptr)) return;
            const auto publicKey = ownedCF (SecKeyCopyPublicKey (secret.get()));
            if (! ready (publicKey != nullptr)) return;
            const auto der = ownedCF (SecKeyCopyExternalRepresentation (publicKey.get(), nullptr));
            if (! ready (der != nullptr)) return;
            juce::var params = juce::JSON::parse (R"({"mode":"rsa"})");
            params.getDynamicObject()->setProperty ("pem", "-----BEGIN RSA PUBLIC KEY-----\n"
                + juce::Base64::toBase64 (CFDataGetBytePtr (der.get()), static_cast<size_t> (CFDataGetLength (der.get())))
                + "\n-----END RSA PUBLIC KEY-----");
            const auto encrypted = call (params);
            if (! ready (encrypted.status.wasOk(), encrypted.status.getErrorMessage())) return;
            juce::MemoryOutputStream decoded;
            if (! ready (juce::Base64::convertFromBase64 (decoded, encrypted.value["encrypted"].toString()))) return;
            const auto cipher = ownedCF (CFDataCreate (nullptr, static_cast<const UInt8*> (decoded.getData()),
                                                        static_cast<CFIndex> (decoded.getDataSize())));
            if (! ready (cipher != nullptr)) return;
            const auto clear = ownedCF (SecKeyCreateDecryptedData (secret.get(), kSecKeyAlgorithmRSAEncryptionPKCS1, cipher.get(), nullptr));
            if (! ready (clear != nullptr)) return;
            expect (CFDataGetLength (clear.get()) == 9 && std::memcmp (CFDataGetBytePtr (clear.get()), "recording", 9) == 0);
        };
        verifyRsa();
        juce::MemoryOutputStream packed;
        {
            juce::GZIPCompressorOutputStream compress (&packed, 6, false, 15);
            std::array<char, 65536> chunk {};
            for (int i = 0; i < 256; ++i) compress.write (chunk.data(), chunk.size());
            compress.writeByte (0);
        }
        auto overflow = juce::JSON::parse (R"({"mode":"inflate"})");
        overflow.getDynamicObject()->setProperty ("encoded", juce::Base64::toBase64 (packed.getData(), packed.getDataSize()));
        expect (call (overflow).status.getErrorMessage().contains ("16 MiB"));
        overflow.getDynamicObject()->setProperty ("encoded", "AAAA");
        expect (call (overflow).status.failed());
    }

    void network (MusicSourceRuntime& runtime, const juce::File& fixtures, std::atomic_bool& cancel)
    {
        beginTest ("Asynchronous HTTP registration uses a real loopback response");
        const juce::TemporaryFile initialisation (".js");
        LoopbackHttp bootstrap (LoopbackHttp::reply ("200 OK", R"({"name":"Live registration"})", "Content-Type: application/json\r\n"));
        expect (initialisation.getFile().replaceWithText ("moonwake.request('" + bootstrap.address()
            + "', {}, (err, resp, data) => { if (err) throw err; moonwake.register({ name:data.name, "
              "providers:[{ id:'fixture', name:'Fixture', actions:['details'] }] }, async () => ({})) })"));
        const auto registration = runtime.inspect (initialisation.getFile(), cancel);
        expect (registration.status.wasOk(), registration.status.getErrorMessage());
        expectEquals (registration.value.name, juce::String ("Live registration"));
        auto inspected = runtime.inspect (fixtures.getChildFile ("network.js"), cancel);
        expect (inspected.status.wasOk(), inspected.status.getErrorMessage());
        inspected.value.enabled = true;
        const auto call = [&] (const LoopbackHttp& server, juce::var params)
        {
            params.getDynamicObject()->setProperty ("url", server.address());
            return runtime.invoke (inspected.value, "fixture", "details", params, cancel);
        };

        beginTest ("Form encoding, multipart, response decoding, non-2xx responses and redirect header isolation");
        LoopbackHttp encoded (LoopbackHttp::reply ("418 Tea", R"({"ok":true})", "Content-Type: application/json\r\n"));
        auto result = call (encoded, juce::JSON::parse (R"({"options":{"method":"POST","form":{"name":"a b&c"}}})"));
        expect (result.status.wasOk(), result.status.getErrorMessage());
        expect (encoded.waitForRequest().endsWith ("name=a+b%26c"));
        expectEquals (static_cast<int> (result.value["status"]), 418);
        expect (static_cast<bool> (result.value["value"]["ok"]));
        LoopbackHttp multipart (LoopbackHttp::reply ("200 OK", "xy", "Content-Type: application/octet-stream\r\n"));
        result = call (multipart, juce::JSON::parse (R"({"options":{"method":"POST","formData":{"cover":{"value":"xyz","options":{"filename":"take.txt","contentType":"text/plain"}}}}})"));
        const auto sent = multipart.waitForRequest();
        expect (sent.contains ("filename=\"take.txt\"\r\nContent-Type: text/plain\r\n\r\nxyz\r\n"));
        expectEquals (result.value["value"].toString(), juce::String ("7879"));
        LoopbackHttp destination (LoopbackHttp::reply ("200 OK", "next", "Content-Type: text/plain\r\n"));
        LoopbackHttp redirect (LoopbackHttp::reply ("302 Found", {}, "Location: " + destination.address() + "\r\n"));
        result = call (redirect, juce::JSON::parse (R"({"options":{"headers":{"Authorization":"Bearer fixture"}}})"));
        expectEquals (result.value["value"].toString(), juce::String ("next"));
        expect (redirect.waitForRequest().containsIgnoreCase ("Authorization: Bearer fixture"));
        const auto forwarded = destination.waitForRequest();
        expect (forwarded.isNotEmpty() && ! forwarded.containsIgnoreCase ("Authorization:"));
        LoopbackHttp invalid (LoopbackHttp::reply ("200 OK", "{", "Content-Type: application/json\r\n"));
        expect (call (invalid, object()).value["error"].toString().isNotEmpty());

        beginTest ("HTTP cancellation, timeout, four-request limit and bounded incoming body");
        const auto slow = [] (juce::StreamingSocket&) { juce::Thread::sleep (180); };
        LoopbackHttp delayed (slow);
        result = call (delayed, juce::JSON::parse (R"({"options":{"timeout":40}})"));
        expect (result.value["error"].toString().containsIgnoreCase ("timed out"), result.value.toString());
        expectEquals (static_cast<int> (result.value["callbackCount"]), 1);
        LoopbackHttp cancelledServer (slow);
        result = call (cancelledServer, juce::JSON::parse (R"({"cancel":true})"));
        expect (result.value["error"].toString().containsIgnoreCase ("cancel"));
        expectEquals (static_cast<int> (result.value["callbackCount"]), 1);
        LoopbackHttp busy (slow);
        result = call (busy, juce::JSON::parse (R"({"limit":true})"));
        expectEquals (static_cast<int> (result.value["active"]), 4);
        expect (result.value["error"].toString().contains ("Four"));
        LoopbackHttp excess ([] (juce::StreamingSocket& socket)
        {
            const std::string head = "HTTP/1.1 200 OK\r\nContent-Length: 8388609\r\n\r\n";
            socket.write (head.data(), static_cast<int> (head.size()));
            std::array<char, 65536> block {};
            size_t left = 8388609;
            while (left > 0 && socket.waitUntilReady (false, 3000) == 1)
            {
                const auto count = socket.write (block.data(), static_cast<int> (std::min (left, block.size())));
                if (count <= 0) return;
                left -= static_cast<size_t> (count);
            }
        });
        const auto oversized = call (excess, object());
        expect (oversized.value["error"].toString().contains ("byte limit"),
                oversized.status.getErrorMessage() + " " + juce::JSON::toString (oversized.value, true));
    }

    void lifecycle (MusicSourceRuntime& runtime, const juce::File& fixtures, std::atomic_bool& cancel)
    {
        using namespace std::chrono;
        beginTest ("Registration errors, UTF-8 input, script digest, encoding and size limits");
        const juce::TemporaryFile temp (".js");
        const auto file = temp.getFile();
        const auto native = fixtures.getChildFile ("lifecycle.js").loadFileAsString();
        expect (file.replaceWithText (native + "\nmoonwake.register(manifest, async () => ({}));"));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("Duplicate"));
        expect (file.replaceWithText (native + "\nlx.send(lx.EVENT_NAMES.inited,{ sources:{} })"));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("ambiguous"));
        expect (file.replaceWithText ("throw Error('No registration today')"));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("No registration today"));
        const std::array<unsigned char, 3> malformed { 0xe1, 0x41, 0x80 };
        expect (file.replaceWithData (malformed.data(), malformed.size()));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("UTF-8"));
        std::string excess (2 * 1024 * 1024 + 1, ' ');
        expect (file.replaceWithData (excess.data(), excess.size()));
        expect (runtime.inspect (file, cancel).status.getErrorMessage().contains ("2 MiB"));
        expect (file.replaceWithText (native));
        auto job = runtime.inspect (file, cancel);
        expect (job.status.wasOk(), job.status.getErrorMessage());
        job.value.enabled = true;
        const auto call = [&] (juce::String mode, const std::atomic_bool& flag)
        {
            auto params = object();
            params.getDynamicObject()->setProperty ("mode", mode);
            return runtime.invoke (job.value, "fixture", "details", params, flag);
        };
        expect (call ("large", cancel).status.getErrorMessage().contains ("8 MiB"));
        expect (call ("wide", cancel).status.getErrorMessage().contains ("field count"));
        expect (call ("deep", cancel).status.getErrorMessage().contains ("nesting"));
        expect (file.replaceWithText (native + "\n// revision"));
        expect (call ("ready", cancel).status.getErrorMessage().contains ("changed"));
        expect (file.replaceWithText (native));

        beginTest ("Busy helpers and queued requests cancel independently; pending work reaches its deadline");
        std::atomic_bool stopOne { false }, stopTwo { false }, stopQueue { false };
        auto first = std::async (std::launch::async, [&] { return call ("busy", stopOne); });
        auto second = std::async (std::launch::async, [&] { return call ("pending", stopTwo); });
        juce::Thread::sleep (180);
        auto queued = std::async (std::launch::async, [&] { return call ("ready", stopQueue); });
        expect (queued.wait_for (milliseconds (100)) == std::future_status::timeout);
        stopQueue = true;
        expect (queued.wait_for (seconds (1)) == std::future_status::ready);
        const auto waiting = queued.get();
        expect (waiting.status.getErrorMessage().contains ("cancel") && waiting.peakResidentBytes == 0);
        const auto start = steady_clock::now();
        const auto awakeStart = clock_gettime_nsec_np (CLOCK_UPTIME_RAW);
        stopOne = true;
        expect (first.wait_for (seconds (1)) == std::future_status::ready);
        expect (first.get().status.getErrorMessage().contains ("cancel"));
        const auto timed = second.get();
        const auto duration = duration_cast<milliseconds> (steady_clock::now() - start).count();
        expect (timed.status.getErrorMessage().contains ("deadline"), timed.status.getErrorMessage());
        const auto awakeMs = (clock_gettime_nsec_np (CLOCK_UPTIME_RAW) - awakeStart) / 1000000;
        expect (duration > 18000 && awakeMs < 24000);
        logMessage ("Pending helper after queue cancellation: " + juce::String (static_cast<juce::int64> (duration))
                    + " ms elapsed, " + juce::String (static_cast<juce::int64> (awakeMs)) + " ms awake");
        beginTest ("RSS supervision terminates an over-budget helper and the next job succeeds");
        const auto over = call ("memory", cancel);
        expect (over.status.getErrorMessage().contains ("256 MiB"), over.status.getErrorMessage());
        expect (std::max (over.peakResidentBytes, over.peakPhysicalFootprintBytes) > 256LL * 1024 * 1024);
        logMessage ("Budget termination: peak RSS " + juce::String (over.peakResidentBytes)
            + " bytes, peak physical footprint " + juce::String (over.peakPhysicalFootprintBytes) + " bytes");
        expect (static_cast<bool> (call ("ready", cancel).value["ready"]));
    }


};
static SourceRuntimeTests sourceRuntimeTests;
}
#endif
