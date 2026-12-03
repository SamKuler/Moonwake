#pragma once

#include <juce_core/juce_core.h>
#if JUCE_MAC
#include <sys/socket.h>
#include <thread>

struct WavServer
{
    static constexpr int frames = 800000;
    static short sample (int frame) { return static_cast<short> (frame % 30001 - 15000); }

    explicit WavServer (int sampleCount = frames, int rate = 48000, short sampleOffset = 0)
    {
        wav.write ("RIFF", 4); wav.writeInt (36 + sampleCount * 2); wav.write ("WAVEfmt ", 8);
        wav.writeInt (16); wav.writeShort (1); wav.writeShort (1); wav.writeInt (rate);
        wav.writeInt (rate * 2); wav.writeShort (2); wav.writeShort (16);
        wav.write ("data", 4); wav.writeInt (sampleCount * 2);
        for (int i = 0; i < sampleCount; ++i) wav.writeShort (static_cast<short> (sample (i) + sampleOffset));
        alternate.append (wav.getData(), wav.getDataSize());
        for (int i = 0; i < sampleCount; ++i)
        {
            const auto value = static_cast<juce::uint16> (sample (i) + 333);
            auto* bytesOut = static_cast<juce::uint8*> (alternate.getData()) + 44 + i * 2;
            bytesOut[0] = static_cast<juce::uint8> (value);
            bytesOut[1] = static_cast<juce::uint8> (value >> 8);
        }
        if (! listener.createListener (0, "127.0.0.1")) return;
        worker = std::thread ([this]
        {
            while (! stopping)
            {
                std::unique_ptr<juce::StreamingSocket> peer (listener.waitForNextConnection());
                if (! peer) break;
                const int yes = 1;
                setsockopt (peer->getRawSocketHandle(), SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof (yes));
                juce::String headers;
                while (! headers.contains ("\r\n\r\n") && peer->waitUntilReady (true, 500) == 1)
                {
                    char chunk[4096];
                    const int n = peer->read (chunk, sizeof (chunk), false);
                    if (n <= 0) break;
                    headers += juce::String::fromUTF8 (chunk, n);
                }
                if (headers.startsWith ("PROPFIND ") && davListings)
                {
                    const bool child = headers.startsWith ("PROPFIND /album/");
                    const auto path = child ? juce::String ("/album/music.wav") : juce::String ("/album/");
                    if (holdDav) davBlocked.signal();
                    while (holdDav && ! stopping) juce::Thread::sleep (2);
                    auto xml = juce::String ("<multistatus xmlns='DAV:'><response><href>") + path
                        + "</href><propstat><prop><resourcetype>" + (child ? "" : "<collection/>")
                        + "</resourcetype></prop><status>HTTP/1.1 200 OK</status></propstat></response>";
                    for (int n = 0; n < davFiles; ++n)
                        xml += "<response><href>" + juce::String (child ? "/album/" : "/") + "song-" + juce::String (n)
                            + ".wav</href><propstat><prop><resourcetype/></prop><status>HTTP/1.1 200 OK</status></propstat></response>";
                    xml += "</multistatus>";
                    const auto message = "HTTP/1.1 207 Multi-Status\r\nConnection: close\r\nContent-Length: "
                        + juce::String (xml.getNumBytesAsUTF8()) + "\r\n\r\n" + xml;
                    peer->write (message.toRawUTF8(), static_cast<int> (message.getNumBytesAsUTF8()));
                    continue;
                }
                if (const auto port = redirectPort.load(); port > 0)
                {
                    const auto response = "HTTP/1.1 302 Found\r\nConnection: close\r\nContent-Length: 0\r\nLocation: http://127.0.0.1:"
                        + juce::String (port) + "/media.wav\r\n\r\n";
                    peer->write (response.toRawUTF8(), static_cast<int> (response.getNumBytesAsUTF8()));
                    continue;
                }
                const auto range = headers.toLowerCase().fromFirstOccurrenceOf ("\r\nrange: bytes=", false, false)
                                          .upToFirstOccurrenceOf ("\r\n", false, false);
                const int size = static_cast<int> (wav.getDataSize());
                const bool partial = ! ignore && range.isNotEmpty();
                const int start = partial ? range.getIntValue() : 0;
                const auto signedGeneration = headers.fromFirstOccurrenceOf ("generation=", false, false).getIntValue();
                if (start > 0 && expiredStatus && (headers.contains ("signature=expired") || signedGeneration < minimumGeneration))
                {
                    const auto denial = "HTTP/1.1 " + juce::String (expiredStatus.load()) + " Expired\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
                    peer->write (denial.toRawUTF8(), static_cast<int> (denial.getNumBytesAsUTF8()));
                    continue;
                }
                if (start > 0 && failFar > 0)
                {
                    const auto failure = "HTTP/1.1 " + juce::String (failFar.load()) + " Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
                    peer->write (failure.toRawUTF8(), static_cast<int> (failure.getNumBytesAsUTF8()));
                    continue;
                }
                const int end = partial ? juce::jmin (size - 1, range.fromFirstOccurrenceOf ("-",false,false).getIntValue()) : size - 1;
                const int count = end - start + 1;
                auto head = juce::String ("HTTP/1.1 ") + (partial ? "206 Partial Content" : "200 OK")
                    + "\r\nConnection: close\r\nETag: " + (weak ? "W/" : "") + (changed ? "\"v2\"" : "\"v1\"")
                    + "\r\nContent-Length: " + juce::String (count) + "\r\n";
                if (canonical) head += "Content-Location: /stable/recording.wav\r\n";
                if (start > 0) ++farRequests;
                else ++initialRequests;
                if (partial) head += "Content-Range: bytes " + juce::String (start + (malformed ? 1 : 0)) + "-" + juce::String (end)
                                        + "/" + juce::String (size) + "\r\n";
                if (mime) head += genericMime ? "Content-Type: application/octet-stream\r\n" : "Content-Type: audio/wav\r\n";
                head += "\r\n";
                peer->write (head.toRawUTF8(), static_cast<int> (head.getNumBytesAsUTF8()));
                ++requests;
                arrived.signal();
                while (hold && ! stopping) juce::Thread::sleep (2);
                if (start > 0 && holdFar)
                {
                    farBlocked.signal();
                    while (holdFar && ! stopping)
                    {
                        if (peer->waitUntilReady (true, 10) == 1)
                        {
                            char discarded;
                            if (peer->read (&discarded, 1, false) <= 0) break;
                        }
                    }
                }
                if (! stopping && start >= 0 && end < size && count > 0)
                {
                    const auto limit = truncated ? count / 2 : count;
                    for (int offset = 0; offset < limit;)
                    {
                        if (peer->waitUntilReady (false, 1000) != 1) break;
                        const auto sent = peer->write (static_cast<const char*> (
                            (alternateAudio || headers.contains ("variant=alternate") || headers.containsIgnoreCase ("X-Variant: alternate")) ? alternate.getData() : wav.getData()) + start + offset,
                                                       juce::jmin (8192, limit - offset));
                        if (sent <= 0) break;
                        bytes += sent;
                        offset += sent;
                        if (gateAfterBytes > 0 && offset >= gateAfterBytes)
                        {
                            bodyGated.signal();
                            while (gateBody && ! stopping) juce::Thread::sleep (2);
                        }
                    }
                }
            }
        });
    }
    ~WavServer() { stopping = true; listener.close(); if (worker.joinable()) worker.join(); }
    ResolvedMusicResource resource (juce::String identity = "test") const
    {
        ResolvedMusicResource r;
        r.url = juce::URL ("http://127.0.0.1:" + juce::String (listener.getBoundPort()) + "/music.wav");
        r.identity = identity;
        r.sizeBytes = static_cast<juce::int64> (wav.getDataSize());
        return r;
    }
    juce::StreamingSocket listener;
    juce::MemoryOutputStream wav;
    juce::MemoryBlock alternate;
    juce::WaitableEvent arrived;
    std::atomic_bool stopping {}, ignore {}, changed {}, weak {}, malformed {}, truncated {}, hold {};
    std::atomic_bool davListings {}, holdDav {};
    std::atomic_int davFiles {}, expiredStatus {}, minimumGeneration {};
    juce::WaitableEvent davBlocked;
    std::atomic_bool canonical {}, alternateAudio {}, mime { true }, genericMime {};
    std::atomic_int bytes {}, farRequests {}, initialRequests {}, redirectPort {}, requests {};
    std::atomic_int failFar {};
    std::atomic_bool holdFar {};
    juce::WaitableEvent farBlocked;
    std::atomic_int gateAfterBytes {};
    std::atomic_bool gateBody {};
    juce::WaitableEvent bodyGated;
    std::thread worker;
};

#endif
