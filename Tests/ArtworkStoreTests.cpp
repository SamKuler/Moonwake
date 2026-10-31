#include <juce_graphics/juce_graphics.h>

#include "library/ArtworkStore.h"
#include "platform/FilesystemPath.h"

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
