#include "library/CatalogueThumbnails.h"

#include <juce_events/juce_events.h>
#include <thread>

namespace
{
juce::MemoryBlock makeCover (juce::Colour colour, int width = 16)
{
    juce::Image image (juce::Image::RGB, width, width / 2, true, juce::SoftwareImageType());
    image.clear (image.getBounds(), colour);
    juce::MemoryOutputStream output;
    juce::PNGImageFormat().writeImageToStream (image, output);
    return output.getMemoryBlock();
}

SourceHttpResponse response (const juce::MemoryBlock& bytes, int status = 200)
{
    SourceHttpResponse result;
    result.status = status;
    result.bytes = bytes;
    return result;
}

bool dispatchUntil (const std::function<bool()>& done)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 3000;
    while (! done() && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    return done();
}

class CatalogueThumbnailsTests final : public juce::UnitTest
{
public:
    CatalogueThumbnailsTests() : UnitTest ("CatalogueThumbnails", "library") {}

    void runTest() override
    {
        beginTest ("A playlist preview survives reopening without its website URL and refreshes from a new image");
        {
            juce::TemporaryFile folder;
            const auto preview = folder.getFile().getChildFile ("cover.png");
            const auto other = folder.getFile().getChildFile ("other.png");
            const juce::String url = "https://art.example/cover.png";
            std::atomic_int downloads { 0 };
            const auto transport = [&] (const SourceHttpRequest&, const std::atomic_bool&)
            {
                ++downloads;
                return response (makeCover (downloads == 1 ? juce::Colours::orange : juce::Colours::green, 512));
            };
            {
                CatalogueThumbnails session (transport);
                expect (dispatchUntil ([&] { return session.get (url, CatalogueThumbnails::Size::row, preview).isValid(); }));
            }
            CatalogueThumbnails reopened (transport);
            expect (dispatchUntil ([&] { return reopened.get ({}, CatalogueThumbnails::Size::row, preview).isValid(); }));
            const auto cached = reopened.cached (preview.getFullPathName());
            expect (cached.getWidth() == 128 && cached.getPixelAt (1, 1) == juce::Colours::orange);
            expectEquals (downloads.load(), 1);
            expect (reopened.get ({}, CatalogueThumbnails::Size::row, other).isNull());
            expect (dispatchUntil ([&] { return reopened.get (url, CatalogueThumbnails::Size::row, preview).isValid(); }));
            expect (reopened.getLocal (preview).getPixelAt (1, 1) == juce::Colours::green);
            CatalogueThumbnails updated;
            expect (dispatchUntil ([&] { return updated.getLocal (preview).isValid(); }));
            expect (updated.cached (preview.getFullPathName()).getPixelAt (1, 1) == juce::Colours::green);
        }

        beginTest ("Off-screen playlist covers are saved once even when the visible queue would overflow");
        {
            juce::TemporaryFile folder;
            const auto png = makeCover (juce::Colours::green);
            std::atomic_int requests { 0 };
            CatalogueThumbnails covers ([&] (const SourceHttpRequest&, const std::atomic_bool&)
            {
                ++requests;
                return response (png);
            });
            for (int i = 0; i < 60; ++i)
            {
                auto file = folder.getFile().getChildFile (juce::String (i) + ".png");
                auto url = "https://art.example/" + file.getFileName();
                covers.prefetchPreview (url, file);
                covers.prefetchPreview (url, file);
                if (i == 59) static_cast<void> (covers.get (url, CatalogueThumbnails::Size::row, file));
            }
            expect (dispatchUntil ([&] { return folder.getFile().getNumberOfChildFiles (juce::File::findFiles, "*.png") == 60; }));
            expectEquals (requests.load(), 60);
        }

        beginTest ("Local artwork is scaled off-thread without sending a file path to the catalogue");
        {
            const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile (juce::Uuid().toString() + ".png");
            juce::ScopeGuard cleanup ([&] { file.deleteFile(); });
            const auto png = makeCover (juce::Colours::orange, 512);
            expect (file.replaceWithData (png.getData(), png.getSize()));
            std::atomic_int requests { 0 };
            CatalogueThumbnails covers ([&] (const SourceHttpRequest&, const std::atomic_bool&)
            {
                ++requests;
                return SourceHttpResponse {};
            });
            expect (covers.get (file.getFullPathName()).isNull());
            expect (covers.getLocal (file, "https://covers.example/unused.png").isNull());
            expect (dispatchUntil ([&] { return covers.getLocal (file, "https://covers.example/unused.png").isValid(); }));
            const auto image = covers.getLocal (file);
            expect (covers.cached (file.getFullPathName()) == image);
            expectEquals (image.getWidth(), 128);
            expectEquals (image.getHeight(), 64);
            const auto large = [&] { return covers.getLocal (file, {}, CatalogueThumbnails::Size::cover); };
            expect (dispatchUntil ([&] { return large().isValid(); }));
            expectEquals (large().getWidth(), 448);
            expectEquals (large().getHeight(), 224);
            expect (covers.getLocal (file) == large());
            covers.clear();
            expect (file.deleteFile());
            juce::File missing;
            covers.onLocalMiss = [&] (const auto& path) { missing = path; };
            expect (covers.getLocal (file).isNull());
            expect (dispatchUntil ([&] { return missing == file; }));
            expectEquals (requests.load(), 0);
        }

        beginTest ("An evicted cover uses its remote fallback only after the local lookup fails");
        {
            const auto missing = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile (juce::Uuid().toString() + ".png");
            const juce::String url = "https://covers.example/catalogue-song.png";
            std::atomic_int requests { 0 };
            const auto png = makeCover (juce::Colours::orange);
            CatalogueThumbnails covers ([&] (const SourceHttpRequest& request, const std::atomic_bool&)
            {
                ++requests;
                return request.url.toString (true) == url ? response (png) : SourceHttpResponse {};
            });
            expect (dispatchUntil ([&] { return covers.getLocal (missing, url).isValid(); }));
            expect (covers.getLocal (missing).isNull());
            expect (covers.getLocal (missing, url).isValid());
            expectEquals (requests.load(), 1);
        }

        beginTest ("Visible rows share an anonymous HTTPS request and receive a scaled image on the message thread");
        {
            const juce::String url = "https://covers.example/album%2Fone?size=large&key=a%2Bb&key=c";
            const auto png = makeCover (juce::Colours::orange, 512);
            const auto messageThread = std::this_thread::get_id();
            std::atomic_int requests { 0 };
            std::atomic_bool publicRequest { false };
            juce::WaitableEvent started, release;
            int repaints = 0;
            CatalogueThumbnails covers ([&] (const SourceHttpRequest& request, const std::atomic_bool&)
            {
                ++requests;
                publicRequest = std::this_thread::get_id() != messageThread && request.url.toString (true) == url
                    && request.method == "GET" && request.body.isEmpty() && ! request.allowInsecureHttp
                    && request.headers["Authorization"].isEmpty() && request.headers["Cookie"].isEmpty();
                started.signal();
                return release.wait (3000) ? response (png) : SourceHttpResponse {};
            });
            covers.onChange = [&] { expect (std::this_thread::get_id() == messageThread); ++repaints; };
            expect (covers.cached ("https://covers.example/not-visible").isNull());
            expect (covers.get (url).isNull());
            expect (started.wait (3000));
            expect (covers.get (url).isNull());
            release.signal();
            expect (dispatchUntil ([&] { return repaints == 1; }));
            const auto image = covers.get (url);
            expect (covers.cached (url) == image);
            expect (publicRequest);
            expectEquals (requests.load(), 1);
            expectEquals (image.getWidth(), 128);
            expectEquals (image.getHeight(), 64);
            if (image.isValid()) expect (image.getPixelAt (64, 32) == juce::Colours::orange);
            expect (covers.get (url, CatalogueThumbnails::Size::cover).isNull());
            release.signal();
            expect (dispatchUntil ([&] { return repaints == 2; }));
            const auto enlarged = covers.get (url, CatalogueThumbnails::Size::cover);
            expect (covers.cached (url) == enlarged);
            expectEquals (enlarged.getWidth(), 448);
            expectEquals (enlarged.getHeight(), 224);
            expect (covers.get (url).isValid());
            expectEquals (requests.load(), 2);
        }

        beginTest ("Unsupported URLs skip transport and repeated paints back off after HTTP and decode failures");
        {
            const auto png = makeCover (juce::Colours::orange);
            std::atomic_int requests { 0 };
            int repaints = 0;
            CatalogueThumbnails covers ([&] (const SourceHttpRequest& request, const std::atomic_bool&)
            {
                ++requests;
                const auto url = request.url.toString (true);
                if (url.endsWith ("/missing")) return response (png, 404);
                if (url.endsWith ("/invalid")) return response (juce::MemoryBlock ("bad", 3));
                return response (png);
            });
            covers.onChange = [&] { ++repaints; };
            for (const auto* url : { "", "file:///cover.png", "http://covers.example/a", "https://user@covers.example/a" })
                expect (covers.get (url).isNull());
            for (int pass = 1; pass <= 2; ++pass)
            {
                expect (covers.get ("https://covers.example/missing").isNull());
                expect (covers.get ("https://covers.example/invalid").isNull());
                expect (covers.get ("https://covers.example/ok-" + juce::String (pass)).isNull());
                expect (dispatchUntil ([&] { return repaints >= pass && requests >= pass + 2; }));
            }
            expectEquals (requests.load(), 4);
            expectEquals (repaints, 2);
        }

        beginTest ("A fast scroll drops older queued requests and keeps recently viewed covers in memory");
        {
            const auto png = makeCover (juce::Colours::green);
            std::atomic_int requests { 0 };
            int repaints = 0;
            CatalogueThumbnails covers ([&] (const SourceHttpRequest&, const std::atomic_bool&)
            {
                ++requests;
                return response (png);
            });
            covers.onChange = [&] { ++repaints; };
            const auto url = [] (int i) { return "https://covers.example/" + juce::String (i); };
            expect (covers.get (url (-1)).isNull());
            expect (dispatchUntil ([&] { return repaints == 1; }));
            for (int i = 0; i < 100; ++i)
                static_cast<void> (covers.get (url (i)));
            int expected = 1 + 2 + 48; // Warm cache, two in progress and the latest 48 queued.
            expect (dispatchUntil ([&] { return repaints >= expected; }));
            expectEquals (requests.load(), expected);
            expect (covers.get (url (99)).isValid());
            for (int page = 0; page < 3; ++page)
            {
                for (int i = 0; i < 40; ++i)
                    static_cast<void> (covers.get (url (100 + page * 40 + i)));
                expected += 40;
                expect (dispatchUntil ([&] { return repaints >= expected; }));
                expect (covers.get (url (99)).isValid());
            }
            expect (covers.get (url (-1)).isNull());
            expect (dispatchUntil ([&] { return repaints == expected + 1; }));
        }

        beginTest ("Clearing the catalogue cancels the old account and lets the same URL resolve again");
        {
            const juce::String url = "https://covers.example/shared";
            const auto first = makeCover (juce::Colours::red);
            const auto second = makeCover (juce::Colours::blue);
            juce::WaitableEvent started, release;
            std::atomic_int requests { 0 };
            std::atomic_bool cancelled { false };
            int repaints = 0;
            CatalogueThumbnails covers ([&] (const SourceHttpRequest&, const std::atomic_bool& stop)
            {
                if (++requests != 1) return response (second);
                started.signal();
                release.wait (3000);
                cancelled = stop.load();
                return response (first);
            });
            covers.onChange = [&] { ++repaints; };
            expect (covers.get (url).isNull());
            expect (started.wait (3000));
            covers.clear();
            expect (covers.get (url).isNull());
            release.signal();
            expect (dispatchUntil ([&] { return cancelled && repaints == 1; }));
            const auto result = covers.get (url);
            expect (result.isValid() && result.getPixelAt (1, 1) == juce::Colours::blue);
            covers.clear();
            expect (covers.cached (url).isNull());
            expect (covers.get (url).isNull());
            expect (dispatchUntil ([&] { return repaints == 2; }));
            expectEquals (requests.load(), 3);
        }
    }
};

CatalogueThumbnailsTests catalogueThumbnailsTests;
}
