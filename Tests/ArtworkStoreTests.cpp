#include <juce_graphics/juce_graphics.h>

#include "library/ArtworkStore.h"
#include "platform/FilesystemPath.h"
#include <array>
#include <thread>

namespace
{
juce::MemoryBlock makeLargePng()
{
    juce::Image image (juce::Image::ARGB, 2000, 1000, true);
    { juce::Graphics graphics (image); graphics.fillAll (juce::Colours::darkorange); }
    juce::MemoryOutputStream output;
    juce::PNGImageFormat png;
    if (! png.writeImageToStream (image, output))
        return {};
    return output.getMemoryBlock();
}

juce::MemoryBlock makeCover (juce::Colour colour)
{
    juce::Image image (juce::Image::RGB, 32, 32, true);
    image.clear (image.getBounds(), colour);
    juce::MemoryOutputStream output;
    juce::PNGImageFormat png;
    return png.writeImageToStream (image, output) ? output.getMemoryBlock() : juce::MemoryBlock {};
}

juce::MemoryBlock makeOversizedPngHeader()
{
    const unsigned char bytes[] {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
        0x00, 0x00, 0x00, 0x0d, 'I', 'H', 'D', 'R',
        0x00, 0x01, 0x86, 0xa0, 0x00, 0x01, 0x86, 0xa0
    };
    return { bytes, sizeof (bytes) };
}

class ArtworkStoreTests final : public juce::UnitTest
{
public:
    ArtworkStoreTests() : UnitTest ("ArtworkStore", "library") {}

    void runTest() override
    {
        beginTest ("Parallel first imports publish every cover into a new cache directory");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getChildFile (juce::Uuid().toString());
            const juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
            const auto image = makeCover (juce::Colours::red);
            ArtworkStore store (root.getChildFile ("covers"));
            juce::WaitableEvent start (true);
            std::array<std::thread, 8> workers;
            std::array<juce::String, 8> keys, errors;
            for (size_t i = 0; i < workers.size(); ++i)
                workers[i] = std::thread ([&, i]
                {
                    ArtworkStore worker (store.root());
                    start.wait();
                    keys[i] = worker.store (juce::String (static_cast<int> (i)), image, errors[i]);
                });
            start.signal();
            for (auto& worker : workers) worker.join();
            for (size_t i = 0; i < keys.size(); ++i) expect (store.isValid (keys[i]), errors[i]);
        }

        beginTest ("stores a bounded PNG atomically using a safe key");
        {
            const auto root = juce::File::getSpecialLocation (
                juce::File::tempDirectory).getNonexistentChildFile (
                    "moonwake-artwork-store", {}, true);
            ArtworkStore store (root);
            juce::String error;
            const auto key = store.store ("track/../../one", makeLargePng(), error);
            expect (error.isEmpty(), error);
            expect (key.isNotEmpty());
            expect (! key.containsAnyOf ("/\\."));
            const auto file = store.resolve (key);
            expect (file.existsAsFile());
            expect (store.isValid (key));
            expect (store.hasReadableHeader (key));
            const auto image = juce::ImageFileFormat::loadFrom (file);
            expect (image.isValid());
            expectEquals (image.getWidth(), 1600);
            expectEquals (image.getHeight(), 800);
            expect (store.remove (key));
            expect (! file.existsAsFile());
            expect (root.deleteRecursively());
        }

        beginTest ("reuses a batch cover while preserving per-track ownership and image validation");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getNonexistentChildFile ("moonwake-artwork-batch", {}, true);
            ArtworkStore store (root);
            ArtworkStore::EncodingCache cache;
            const auto source = makeLargePng();
            juce::String error;
            const auto first = store.store ("first", source, error, &cache);
            const auto second = store.store ("second", source, error, &cache);
            expect (first.isNotEmpty() && second.isNotEmpty() && first != second, error);
            expect (store.isValid (first) && store.isValid (second));
            expect (store.resolve (first).hasIdenticalContentTo (store.resolve (second)));
            expect (store.remove (first));
            expect (store.isValid (second));
            const auto image = juce::ImageFileFormat::loadFrom (store.resolve (second));
            expectEquals (image.getWidth(), 1600);
            expect (image.getPixelAt (800, 400) == juce::Colours::darkorange);
            expect (store.store ("invalid", makeOversizedPngHeader(), error, &cache).isEmpty());
            expect (error.isNotEmpty());
            expect (root.deleteRecursively());
        }

        beginTest ("separate workers share identical image data and replace one cover independently");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            juce::ScopeGuard cleanup { [&] { root.deleteRecursively(); } };
            ArtworkStore store (root), importWorker (root);
            juce::String error;
            const auto red = makeCover (juce::Colours::red);
            const auto first = store.store (juce::Uuid().toString(), red, error);
            const auto second = importWorker.store ("scan-" + juce::Uuid().toString(), red, error);
            expect (first.isNotEmpty() && second.isNotEmpty() && first != second, error);
            expect (std::filesystem::equivalent (nativeFilesystem::toNativePath (store.resolve (first)),
                                                nativeFilesystem::toNativePath (store.resolve (second))));
            ArtworkStore::References refs;
            refs.retained = { first.toStdString(), second.toStdString() };
            const auto before = store.inspect (ArtworkStore::Action::measure, refs);
            expectEquals (before.count, 2);
            expectEquals (before.bytes, store.resolve (first).getSize());
            expectEquals (store.store (first, makeCover (juce::Colours::blue), error), first);
            expect (store.loadImage (store.resolve (second)).getPixelAt (0, 0) == juce::Colours::red);
            expect (store.loadImage (store.resolve (first)).getPixelAt (0, 0) == juce::Colours::blue);
            const auto after = store.inspect (ArtworkStore::Action::measure, refs);
            expectEquals (after.bytes, store.resolve (first).getSize() + store.resolve (second).getSize());
        }

        beginTest ("cleaning shares existing covers and protects staged imports, symlinks and unrelated files");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            juce::ScopeGuard cleanup { [&] { root.deleteRecursively(); } };
            ArtworkStore store (root.getChildFile ("cache"));
            expect (store.root().createDirectory());
            const auto image = makeCover (juce::Colours::red);
            const auto first = juce::Uuid().toString(), second = "scan-" + juce::Uuid().toString();
            const auto orphan = juce::Uuid().toString();
            const auto external = root.getChildFile ("outside.png");
            const auto unrelated = store.resolve ("source-unrecognised");
            for (const auto& file : { store.resolve (first), store.resolve (second), store.resolve (orphan), external, unrelated })
                expect (file.replaceWithData (image.getData(), image.getSize()));
           #if ! JUCE_WINDOWS
            const auto symlink = store.resolve (juce::Uuid().toString());
            expect (external.createSymbolicLink (symlink, false));
            const auto alias = root.getChildFile ("linked-cache");
            expect (store.root().createSymbolicLink (alias, false));
            expect (ArtworkStore (alias).inspect (ArtworkStore::Action::cleanUnused, {}).error.isNotEmpty());
            expect (store.isValid (orphan));
           #endif
            ArtworkStore::References refs;
            refs.retained = { first.toStdString(), second.toStdString() };
            juce::String error;
            const auto staged = ArtworkStore (store.root()).store (juce::Uuid().toString(), makeCover (juce::Colours::blue), error);
            const auto before = store.inspect (ArtworkStore::Action::measure, refs);
            expectEquals (before.count, 4);
            expectEquals (before.unused, 1);
            expect (store.isValid (orphan));
            const auto result = store.inspect (ArtworkStore::Action::cleanUnused, refs);
            expect (result.error.isEmpty(), result.error);
            expectEquals (result.count, 3);
            expectEquals (result.freed, 2 * static_cast<juce::int64> (image.getSize()));
            expect (! store.resolve (orphan).exists());
            expect (store.isValid (first) && store.isValid (second) && store.isValid (staged));
            expect (external.existsAsFile() && unrelated.existsAsFile());
           #if ! JUCE_WINDOWS
            expect (symlink.isSymbolicLink());
           #endif
        }

        beginTest ("online limits retire older downloadable covers and keep active and unavailable sources");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::Uuid().toString());
            juce::ScopeGuard cleanup { [&] { root.deleteRecursively(); } };
            ArtworkStore store (root);
            juce::String error;
            const auto cache = [&] (juce::Colour colour)
            {
                const auto key = store.store ("source-" + juce::Uuid().toString() + juce::Uuid().toString(), makeCover (colour), error);
                expect (key.isNotEmpty(), error);
                return key;
            };
            const auto old = cache (juce::Colours::red), recent = cache (juce::Colours::green);
            const auto active = cache (juce::Colours::blue), offline = cache (juce::Colours::yellow);
            expect (store.resolve (old).setLastModificationTime (juce::Time (1000000)));
            ArtworkStore::References refs;
            refs.retained = { old.toStdString(), recent.toStdString(), active.toStdString(), offline.toStdString() };
            refs.refetchable = { old.toStdString(), recent.toStdString(), active.toStdString() };
            refs.pinned = { active.toStdString() };
            const auto unused = store.inspect (ArtworkStore::Action::cleanUnused, refs);
            expectEquals (unused.freed, juce::int64 (0));
            expect (store.inspect (ArtworkStore::Action::trim, refs).error.isEmpty());
            expect (store.isValid (old));
            refs.budget = store.resolve (recent).getSize() + store.resolve (active).getSize();
            const auto trimmed = store.inspect (ArtworkStore::Action::trim, refs);
            expectEquals (trimmed.onlineBytes, refs.budget);
            expect (! store.resolve (old).exists() && store.isValid (recent));
            const auto writing = cache (juce::Colours::orange);
            const auto cleared = store.inspect (ArtworkStore::Action::clearOnline, refs);
            expect (! store.resolve (recent).exists() && cleared.freed > 0);
            expect (store.isValid (active) && store.isValid (offline) && store.isValid (writing));
        }

        beginTest ("rejects unsafe dimensions before decoding pixel data");
        {
            const auto root = juce::File::getSpecialLocation (
                juce::File::tempDirectory).getNonexistentChildFile (
                    "moonwake-artwork-pixel-budget", {}, true);
            ArtworkStore store (root);
            juce::String error;
            expect (store.store ("bomb", makeOversizedPngHeader(), error).isEmpty());
            expect (error.containsIgnoreCase ("dimension"), error);
            expect (! root.exists());
        }

        beginTest ("detects a corrupt cache entry");
        {
            const auto root = juce::File::getSpecialLocation (
                juce::File::tempDirectory).getNonexistentChildFile (
                    "moonwake-artwork-corrupt-cache", {}, true);
            ArtworkStore store (root);
            root.createDirectory();
            store.resolve ("track").replaceWithText ("corrupt");
            expect (! store.isValid ("track"));
            expect (! store.hasReadableHeader ("track"));
            expect (! store.hasReadableHeader ("missing"));
            const auto oversized = makeOversizedPngHeader();
            juce::MemoryOutputStream padded;
            padded.write (oversized.getData(), oversized.getSize());
            padded.writeRepeatedByte (0, 32);
            expect (store.resolve ("oversized").replaceWithData (padded.getData(), padded.getDataSize()));
            expect (! store.hasReadableHeader ("oversized"));
            expect (root.deleteRecursively());
        }

        beginTest ("display decoding invalidates owned corrupt files and preserves files outside the cache");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getNonexistentChildFile ("moonwake-artwork-decode", {}, true);
            expect (root.createDirectory());
            ArtworkStore store (root.getChildFile ("cache"));
            expect (store.root().createDirectory());
            const auto owned = store.resolve ("broken");
            const auto external = root.getChildFile ("external.png");
            expect (owned.replaceWithText ("corrupt image"));
            expect (external.replaceWithText ("corrupt image"));
            expect (store.loadImage (owned).isNull());
            expect (! owned.existsAsFile());
            expect (store.loadImage (external).isNull());
            expect (external.existsAsFile());
            expect (root.deleteRecursively());
        }

       #if ! JUCE_WINDOWS
        beginTest ("temporary cache read failures retain the original file");
        {
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                .getNonexistentChildFile ("moonwake-artwork-read-failure", {}, true);
            ArtworkStore store (root);
            juce::String error;
            const auto key = store.store ("read-only-test", makeLargePng(), error);
            expect (key.isNotEmpty(), error);
            const auto file = store.resolve (key);
            const auto path = nativeFilesystem::toNativePath (file);
            std::error_code permissionError;
            const auto permissions = std::filesystem::status (path, permissionError).permissions();
            std::filesystem::permissions (path, std::filesystem::perms::none, permissionError);
            expect (! permissionError);
            if (juce::FileInputStream (file).failedToOpen())
            {
                expect (store.loadImage (file).isNull());
                expect (file.existsAsFile());
            }
            else logMessage ("Read denial unavailable for this account; permission fixture skipped.");
            std::filesystem::permissions (path, permissions, permissionError);
            expect (! permissionError);
            expect (store.isValid (key));
            expect (root.deleteRecursively());
        }
       #endif

        beginTest ("rejects corrupt artwork without leaving a cache file");
        {
            const auto root = juce::File::getSpecialLocation (
                juce::File::tempDirectory).getNonexistentChildFile (
                    "moonwake-artwork-invalid", {}, true);
            ArtworkStore store (root);
            juce::MemoryBlock invalid ("not an image", 12);
            juce::String error;
            expect (store.store ("track", invalid, error).isEmpty());
            expect (error.isNotEmpty());
            expect (! store.resolve ("track").existsAsFile());
            expect (store.remove ("track"));
            if (root.exists()) expect (root.deleteRecursively());
        }
    }
};

ArtworkStoreTests artworkStoreTests;
} // namespace
