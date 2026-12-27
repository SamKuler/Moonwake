#include "ArtworkStore.h"

#include "ArtworkExtractor.h"
#include "platform/FilesystemPath.h"
#include "playlist/TrackFileIdentity.h"

#include <juce_cryptography/juce_cryptography.h>
#include <map>
#include <mutex>
#include <unordered_map>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

namespace
{
constexpr int maximumEncodedDimension = 16384;

struct EncodedImageDimensions
{
    std::uint64_t width = 0;
    std::uint64_t height = 0;
};

std::uint32_t readBigEndian32 (const std::uint8_t* bytes)
{
    return (static_cast<std::uint32_t> (bytes[0]) << 24)
         | (static_cast<std::uint32_t> (bytes[1]) << 16)
         | (static_cast<std::uint32_t> (bytes[2]) << 8)
         | static_cast<std::uint32_t> (bytes[3]);
}

std::optional<EncodedImageDimensions> inspectEncodedDimensions (
    const void* data, size_t size)
{
    const auto* bytes = static_cast<const std::uint8_t*> (data);
    constexpr std::uint8_t pngSignature[] {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a
    };
    if (size >= 24 && std::equal (std::begin (pngSignature),
                                  std::end (pngSignature), bytes)
        && readBigEndian32 (bytes + 8) == 13
        && std::equal (bytes + 12, bytes + 16,
                       reinterpret_cast<const std::uint8_t*> ("IHDR")))
        return EncodedImageDimensions { readBigEndian32 (bytes + 16),
                                        readBigEndian32 (bytes + 20) };

    if (size < 4 || bytes[0] != 0xff || bytes[1] != 0xd8)
        return std::nullopt;

    size_t offset = 2;
    while (offset < size)
    {
        while (offset < size && bytes[offset] == 0xff) ++offset;
        if (offset >= size) break;
        const auto marker = bytes[offset++];
        if (marker == 0x00 || marker == 0xd8
            || marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7))
            continue;
        if (marker == 0xd9 || marker == 0xda || offset + 2 > size)
            break;

        const auto segmentLength = static_cast<size_t> (
            (static_cast<unsigned int> (bytes[offset]) << 8)
            | bytes[offset + 1]);
        if (segmentLength < 2 || segmentLength > size - offset)
            return std::nullopt;

        const auto isStartOfFrame = marker >= 0xc0 && marker <= 0xcf
                                 && marker != 0xc4 && marker != 0xc8
                                 && marker != 0xcc;
        if (isStartOfFrame)
        {
            if (segmentLength < 7) return std::nullopt;
            return EncodedImageDimensions {
                static_cast<std::uint64_t> (
                    (static_cast<unsigned int> (bytes[offset + 5]) << 8)
                    | bytes[offset + 6]),
                static_cast<std::uint64_t> (
                    (static_cast<unsigned int> (bytes[offset + 3]) << 8)
                    | bytes[offset + 4])
            };
        }
        offset += segmentLength;
    }
    return std::nullopt;
}

bool dimensionsAreSafe (const EncodedImageDimensions& dimensions,
                        juce::String& errorMessage)
{
    constexpr std::uint64_t maximumDecodedPixels = 32ULL * 1024ULL * 1024ULL;
    if (dimensions.width == 0 || dimensions.height == 0)
    {
        errorMessage = "Artwork has invalid dimensions.";
        return false;
    }
    if (dimensions.width > maximumEncodedDimension
        || dimensions.height > maximumEncodedDimension
        || dimensions.width > maximumDecodedPixels / dimensions.height)
    {
        errorMessage = "Artwork dimensions exceed the safe decoded-pixel limit.";
        return false;
    }
    return true;
}

bool digestKey (const juce::String& key, int length)
{
    return key.length() == length && key.containsOnly ("0123456789abcdef");
}

bool onlineCover (const juce::String& key)
{
    return key.startsWith ("source-") && digestKey (key.substring (7), 64);
}

juce::MemoryBlock encodePng (const juce::Image& image, juce::String& error)
{
    juce::MemoryOutputStream stream;
    if (juce::PNGImageFormat().writeImageToStream (image, stream)) return stream.getMemoryBlock();
    error = "Could not encode artwork cache image.";
    return {};
}

bool previewCover (const juce::String& key)
{
    return key.startsWith ("source-preview-") && digestKey (key.substring (15), 64);
}

bool localCover (const juce::String& key)
{
    return digestKey (key.startsWith ("scan-") ? key.substring (5) : key, 32);
}

bool regularFile (const juce::File& file)
{
    std::error_code error;
    return std::filesystem::is_regular_file (std::filesystem::symlink_status (
        nativeFilesystem::toNativePath (file), error));
}

bool publishImage (const juce::File& target, const juce::MemoryBlock& png)
{
    juce::TemporaryFile temp (target);
    {
        juce::FileOutputStream stream (temp.getFile());
        if (! stream.openedOk() || ! stream.write (png.getData(), png.getSize())) return false;
        stream.flush();
        if (stream.getStatus().failed()) return false;
    }
    return temp.overwriteTargetFileWithTemporary();
}
}

// Import, restore and catalogue workers construct separate stores for the same directory.
struct ArtworkStore::Index
{
    std::mutex mutex;
    std::map<juce::String, juce::File> byDigest;
    std::unordered_set<std::string> staged;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> accessed;

    // Compare the bytes under the publication lock. A cached path may have been
    // replaced since it was indexed. Each link is published by atomic rename.
    bool linkDuplicate (const juce::File& target, const juce::MemoryBlock& png, const juce::String& digest)
    {
        // Keep online quota accounting independent of the local library.
        const auto name = target.getFileNameWithoutExtension();
        auto& original = byDigest[onlineCover (name) || previewCover (name) ? "online-" + digest : digest];
        if (original != juce::File() && original != target && regularFile (original)
            && original.getSize() == static_cast<juce::int64> (png.getSize()))
        {
            juce::MemoryBlock existing;
            if (original.loadFileAsData (existing) && existing == png)
            {
                juce::TemporaryFile link (target);
                std::error_code error;
                std::filesystem::create_hard_link (nativeFilesystem::toNativePath (original),
                                                   nativeFilesystem::toNativePath (link.getFile()), error);
                if (! error && link.overwriteTargetFileWithTemporary()) return true;
            }
        }
        original = target;
        return false;
    }
};

ArtworkStore::ArtworkStore (juce::File rootDirectoryToUse)
    : rootDirectory (std::move (rootDirectoryToUse))
{
    static std::mutex mutex;
    static std::map<juce::File, std::weak_ptr<Index>> indices;
    const std::lock_guard lock (mutex);
    auto& current = indices[rootDirectory];
    index = current.lock();
    if (index == nullptr)
    {
        index = std::make_shared<Index>();
        current = index;
    }
}

juce::Image ArtworkStore::decodeImage (const juce::MemoryBlock& encodedImage,
                                       int maximumDimension, juce::String& errorMessage)
{
    errorMessage.clear();
    if (encodedImage.isEmpty())
        return {};
    if (encodedImage.getSize() > ArtworkExtractor::maximumEncodedBytes)
    {
        errorMessage = "Artwork exceeds the 20 MiB encoded-size limit.";
        return {};
    }

    const auto dimensions = inspectEncodedDimensions (encodedImage.getData(), encodedImage.getSize());
    if (! dimensions)
    {
        errorMessage = "Artwork is not a supported PNG or JPEG image.";
        return {};
    }
    if (! dimensionsAreSafe (*dimensions, errorMessage))
        return {};

    auto image = juce::ImageFileFormat::loadFrom (encodedImage.getData(), encodedImage.getSize());
    if (image.isNull())
    {
        errorMessage = "Artwork is not a supported PNG or JPEG image.";
        return {};
    }
    if (image.getWidth() > maximumDimension || image.getHeight() > maximumDimension)
    {
        const auto scale = static_cast<double> (maximumDimension) / std::max (image.getWidth(), image.getHeight());
        image = image.rescaled (
            juce::jmax (1, static_cast<int> (std::round (image.getWidth() * scale))),
            juce::jmax (1, static_cast<int> (std::round (image.getHeight() * scale))),
            juce::Graphics::highResamplingQuality);
    }
    return image;
}

juce::String ArtworkStore::store (const juce::String& trackId,
                                  const juce::MemoryBlock& encodedImage,
                                  juce::String& errorMessage,
                                  EncodingCache* encodingCache) const
{
    errorMessage.clear();
    if (rootDirectory == juce::File())
        return {};

    if (encodingCache && encodingCache->source == encodedImage && ! encodingCache->png.isEmpty())
        return publishPng (trackId, encodingCache->png, errorMessage);
    const auto image = decodeImage (encodedImage, 1600, errorMessage);
    if (image.isNull()) return {};
    auto png = encodePng (image, errorMessage);
    if (png.isEmpty()) return {};
    if (! encodingCache) return publishPng (trackId, png, errorMessage);
    encodingCache->source = encodedImage;
    encodingCache->png = std::move (png);
    return publishPng (trackId, encodingCache->png, errorMessage);
}

juce::String ArtworkStore::playlistCoverKey (const juce::String& profile, const juce::String& playlist)
{
    if (profile.isEmpty()) return {};
    const auto identity = "playlist:" + profile + ":" + playlist;
    return "source-" + juce::SHA256 (identity.toRawUTF8(), identity.getNumBytesAsUTF8()).toHexString();
}

juce::String ArtworkStore::storeThumbnail (const juce::String& key, const juce::Image& image, juce::String& error) const
{
    error.clear();
    if (rootDirectory == juce::File() || image.isNull()) return {};
    const auto png = encodePng (image, error);
    return png.isEmpty() ? juce::String() : publishPng (key, png, error);
}

juce::String ArtworkStore::publishPng (const juce::String& trackId, const juce::MemoryBlock& bytes,
                                      juce::String& errorMessage) const
{
    const auto key = safeKey (trackId);
    const auto target = resolve (key);
    const auto digest = juce::SHA256 (bytes).toHexString();
    const std::lock_guard lock (index->mutex);
    if (rootDirectory.isSymbolicLink() || target.isSymbolicLink())
    {
        errorMessage = "Cannot write a linked artwork cache path.";
        return {};
    }
    // First imports share the same directory and publication lock.
    if (! rootDirectory.createDirectory())
    {
        errorMessage = "Could not create artwork cache directory: " + rootDirectory.getFullPathName();
        return {};
    }
    if (! index->linkDuplicate (target, bytes, digest) && ! publishImage (target, bytes))
    {
        errorMessage = "Could not atomically update artwork cache image.";
        return {};
    }
    if (localCover (key)) index->staged.insert (key.toStdString());
    if (onlineCover (key) || previewCover (key)) index->accessed[key.toStdString()] = std::chrono::steady_clock::now();
    return key;
}

juce::File ArtworkStore::resolve (const juce::String& cacheKey) const
{
    if (rootDirectory == juce::File() || cacheKey.isEmpty())
        return {};
    return rootDirectory.getChildFile (safeKey (cacheKey) + ".png");
}

bool ArtworkStore::hasReadableHeader (const juce::String& cacheKey) const
{
    const auto file = resolve (cacheKey);
    if (rootDirectory.isSymbolicLink() || ! regularFile (file)) return false;
    if (onlineCover (cacheKey) || previewCover (cacheKey))
    {
        const std::lock_guard lock (index->mutex);
        index->accessed[cacheKey.toStdString()] = std::chrono::steady_clock::now();
    }
    const auto size = file.getSize();
    if (size < 33 || size > static_cast<juce::int64> (ArtworkExtractor::maximumEncodedBytes))
        return false;
    juce::FileInputStream input (file);
    std::uint8_t header[24] {};
    if (! input.openedOk() || input.read (header, sizeof (header)) != sizeof (header))
        return false;
    const auto dimensions = inspectEncodedDimensions (header, sizeof (header));
    juce::String ignoredError;
    return dimensions && dimensionsAreSafe (*dimensions, ignoredError);
}

namespace
{
struct CachedImageRead
{
    juce::Image image;
    bool invalid = false;
};

CachedImageRead readCachedImage (const juce::File& file)
{
    if (! file.existsAsFile()) return { {}, true };
    const auto size = file.getSize();
    if (size <= 0 || size > static_cast<juce::int64> (ArtworkExtractor::maximumEncodedBytes))
        return { {}, true };

    juce::MemoryBlock encoded;
    if (! file.loadFileAsData (encoded) || static_cast<juce::int64> (encoded.getSize()) != size)
        return {};
    juce::String ignoredError;
    auto image = ArtworkStore::decodeImage (encoded, maximumEncodedDimension, ignoredError);
    const auto invalid = image.isNull();
    return { std::move (image), invalid };
}
} // namespace

bool ArtworkStore::isValid (const juce::String& cacheKey) const
{
    return readCachedImage (resolve (cacheKey)).image.isValid();
}

juce::Image ArtworkStore::loadImage (const juce::File& file, bool* invalid) const
{
    const auto owned = file.getParentDirectory() == rootDirectory && file.hasFileExtension ("png");
    const auto stamp = owned ? trackFileStamp (file) : TrackFileStamp {};
    auto result = readCachedImage (file);
    if (invalid != nullptr) *invalid = result.invalid;
    if (result.invalid && owned)
    {
        const std::lock_guard lock (index->mutex);
        if (! rootDirectory.isSymbolicLink() && regularFile (file) && stamp.matches (file))
            static_cast<void> (file.deleteFile());
    }
    return std::move (result.image);
}

juce::Image ArtworkStore::loadThumbnail (const juce::File& file, int maximumDimension)
{
    const auto image = readCachedImage (file).image;
    if (image.isNull()) return {};
    const auto size = juce::jmax (image.getWidth(), image.getHeight());
    if (size <= maximumDimension) return image;
    const auto scale = static_cast<double> (maximumDimension) / size;
    return image.rescaled (juce::jmax (1, juce::roundToInt (image.getWidth() * scale)),
                           juce::jmax (1, juce::roundToInt (image.getHeight() * scale)),
                           juce::Graphics::highResamplingQuality);
}

bool ArtworkStore::remove (const juce::String& cacheKey) const
{
    const auto file = resolve (cacheKey);
    if (cacheKey.isEmpty() || safeKey (cacheKey) != cacheKey || rootDirectory.isSymbolicLink()) return false;
    const std::lock_guard lock (index->mutex);
    index->staged.erase (cacheKey.toStdString());
    index->accessed.erase (cacheKey.toStdString());
    return ! file.exists() || (regularFile (file) && file.deleteFile());
}

ArtworkStore::Usage ArtworkStore::inspect (Action action, const References& refs) const
{
    Usage usage;
    if (rootDirectory == juce::File() || (action == Action::trim && refs.budget == 0)) return usage;
    if (rootDirectory.isSymbolicLink() || (rootDirectory.exists() && ! rootDirectory.isDirectory()))
    {
        usage.error = "Cannot inspect this cover cache directory.";
        return usage;
    }
    if (! rootDirectory.exists()) return usage;

    struct Entry
    {
        juce::File file;
        TrackFileStamp stamp;
        std::string key;
        bool unused, online, clearable, pinned;
    };
    std::vector<Entry> entries;
    std::unordered_map<std::string, size_t> owners, onlineOwners;
    std::unordered_map<juce::int64, int> sizes;
    std::error_code error;
    for (std::filesystem::directory_iterator it (nativeFilesystem::toNativePath (rootDirectory), error), end;
         ! error && it != end; it.increment (error))
    {
        const auto file = nativeFilesystem::fromNativePath (it->path());
        if (! file.getFileName().endsWith (".png")) continue;
        const auto name = file.getFileNameWithoutExtension();
        const bool source = onlineCover (name) || previewCover (name);
        if (! source && (action == Action::trim || ! localCover (name))) continue;
        if (! regularFile (file)) continue;
        auto stamp = trackFileStamp (file);
        if (stamp.identity.isEmpty()) continue;
        const auto key = name.toStdString();
        const auto retained = refs.retained.contains (key);
        bool pinned = refs.pinned.contains (key);
        {
            const std::lock_guard lock (index->mutex);
            // A worker can finish writing before its import reaches the library.
            if (retained) index->staged.erase (key);
            pinned |= index->staged.contains (key);
            if (const auto access = index->accessed.find (key); access != index->accessed.end())
                pinned |= access->second >= refs.captured;
        }
        const auto unused = ! retained && ! pinned;
        const auto online = source && (unused || refs.refetchable.contains (key));
        const auto id = stamp.identity.toStdString();
        if (++owners[id] == 1) usage.bytes += stamp.size;
        if (online && ++onlineOwners[id] == 1) usage.onlineBytes += stamp.size;
        ++usage.count;
        if (unused) ++usage.unused;
        const auto clearable = ! pinned && (unused || refs.refetchable.contains (key));
        if (clearable) ++usage.clearable;
        ++sizes[stamp.size];
        entries.push_back ({ file, std::move (stamp), key, unused, online, clearable, pinned });
    }
    if (error)
    {
        usage.error = "Could not read the cover cache.";
        return usage;
    }
    if (action == Action::measure) return usage;
    if (action == Action::trim)
        std::sort (entries.begin(), entries.end(), [] (const Entry& a, const Entry& b)
            { return a.stamp.modifiedAtMs < b.stamp.modifiedAtMs; });

    bool compacted = false;
    for (const auto& entry : entries)
    {
        if (action == Action::trim && usage.onlineBytes <= refs.budget) break;
        if (entry.pinned) continue;
        const auto& file = entry.file;
        const auto& stamp = entry.stamp;
        const auto id = stamp.identity.toStdString();
        const bool removeEntry = action == Action::cleanUnused ? entry.unused
                               : action == Action::clearCache ? entry.clearable : entry.online;
        const bool compact = action == Action::cleanUnused && ! removeEntry && owners[id] == 1
            && sizes[stamp.size] > 1 && stamp.size > 0
            && stamp.size <= static_cast<juce::int64> (ArtworkExtractor::maximumEncodedBytes);
        if (! removeEntry && ! compact) continue;

        juce::MemoryBlock png;
        juce::String digest;
        if (compact)
        {
            if (! regularFile (file) || ! file.loadFileAsData (png)) continue;
            digest = juce::SHA256 (png).toHexString();
        }
        const std::lock_guard lock (index->mutex);
        if (rootDirectory.isSymbolicLink() || ! regularFile (file) || ! stamp.matches (file)) continue;
        if (const auto access = index->accessed.find (entry.key);
            access != index->accessed.end() && access->second >= refs.captured) continue;
        const auto links = std::filesystem::hard_link_count (nativeFilesystem::toNativePath (file), error);
        if (error || links != owners[id]) continue;
        if (compact)
        {
            if (index->linkDuplicate (file, png, digest))
            {
                compacted = true;
                usage.freed += stamp.size;
            }
            continue;
        }
        if (! file.deleteFile())
        {
            usage.error = "Some cover files could not be removed.";
            continue;
        }
        index->accessed.erase (entry.key);
        --usage.count;
        if (entry.unused) --usage.unused;
        if (entry.clearable) --usage.clearable;
        if (entry.online)
        {
            if (--onlineOwners[id] == 0) usage.onlineBytes -= stamp.size;
        }
        if (--owners[id] == 0)
        {
            usage.freed += stamp.size;
            usage.bytes -= stamp.size;
        }
    }
    if (compacted)
    {
        auto measured = inspect (Action::measure, refs);
        measured.freed = usage.freed;
        if (usage.error.isNotEmpty()) measured.error = usage.error;
        return measured;
    }
    return usage;
}

const juce::File& ArtworkStore::root() const noexcept
{
    return rootDirectory;
}

juce::String ArtworkStore::safeKey (const juce::String& value)
{
    auto result = value.retainCharacters (
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
    if (result.isEmpty())
        result = juce::String::toHexString (value.hashCode64());
    return result.substring (0, 128);
}
