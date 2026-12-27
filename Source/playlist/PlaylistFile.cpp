#include "PlaylistFile.h"
#include "SpotifyPlaylistFile.h"
#include "library/TrackMetadataText.h"
#include "platform/FilesystemPath.h"
#include "platform/StrictUtf8.h"
#include "state/AtomicTextFile.h"

#include <csv_parser.h>

#include <array>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

namespace
{
constexpr auto m3uExtensions = "m3u;m3u8";
constexpr auto csvExtension = "csv";
constexpr auto textExtension = "txt";
constexpr auto appleExtension = "xml";
constexpr auto spotifyExtension = "json";
constexpr auto entryLimitError = "Playlist exceeds the 100,000 file reference limit.";

PlaylistFileReadResult failedPlaylist (juce::String error, juce::StringArray warnings = {})
{
    return { {}, std::move (warnings), std::move (error), {} };
}

bool isPlaylistTextCharacter (unsigned int character)
{
    return (character >= 0x20 && character != 0x7f) || character == '\t' || character == '\r' || character == '\n';
}

bool isValidUtf8Text (const juce::MemoryBlock& bytes)
{
    const auto* data = static_cast<const char*> (bytes.getData());
    const auto size = bytes.getSize();
    if (! moonwake::isStrictUtf8 ({ data, size })) return false;
    for (size_t i = 0; i < size; ++i)
    {
        if (! isPlaylistTextCharacter (static_cast<unsigned char> (data[i])))
            return false;
    }
    return true;
}

std::optional<juce::String> decodeUtf16Text (std::string_view text, bool littleEndian)
{
    if (text.size() % 2 != 0) return std::nullopt;
    using Unit = juce::CharPointer_UTF16::CharType;
    std::vector<Unit> units;
    units.reserve (text.size() / 2);
    for (size_t offset = 2; offset < text.size(); offset += 2)
    {
        const auto first = static_cast<unsigned char> (text[offset]);
        const auto second = static_cast<unsigned char> (text[offset + 1]);
        const auto unit = static_cast<unsigned int> (littleEndian ? first | (second << 8) : (first << 8) | second);
        if (! isPlaylistTextCharacter (unit)) return std::nullopt;
        units.push_back (static_cast<Unit> (unit));
    }
    units.push_back (0);
    if (! juce::CharPointer_UTF16::isValidString (units.data(), static_cast<int> (units.size() * sizeof (Unit))))
        return std::nullopt;
    return juce::String (juce::CharPointer_UTF16 (units.data()));
}

bool isUrlOrNetworkPath (const juce::String& path)
{
    if (path.startsWith ("//") || path.startsWith ("\\\\"))
        return true;
    if (juce::File::isAbsolutePath (path))
        return false;

    const auto colon = path.indexOfChar (':');
    if (colon <= 0)
        return false;

    const auto scheme = path.substring (0, colon);
    return scheme.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+.-")
        && juce::CharacterFunctions::isLetter (scheme[0]);
}

bool parseDuration (const juce::String& text, double& duration)
{
    const auto value = text.trim().toStdString();
    if (value.empty() || value.find_first_of ("xX") != std::string::npos || value.front() == '+')
        return false;
    char* end = nullptr;
    errno = 0;
    duration = std::strtod (value.c_str(), &end);
    return errno != ERANGE && end == value.c_str() + value.size()
        && std::isfinite (duration) && (duration >= 0.0 || juce::exactlyEqual (duration, -1.0));
}

bool readLocalFileUrl (const juce::String& reference, juce::File& file, juce::String& warning)
{
    const auto pathStart = reference.indexOfChar (7, '/');
    const auto authority = reference.substring (7, pathStart < 0 ? reference.length() : pathStart);
    if (authority.isNotEmpty() && ! authority.equalsIgnoreCase ("localhost"))
    {
        warning = "Remote file URL hosts are not supported.";
        return false;
    }
    if (pathStart < 0 || reference.containsAnyOf ("?#"))
    {
        warning = "Invalid local file URL. Use an absolute path and percent-encode ? and #.";
        return false;
    }

    const auto path = reference.substring (pathStart);
    const auto encoded = path.toStdString();
    juce::MemoryOutputStream decoded;
    for (size_t i = 0; i < encoded.size(); ++i)
    {
        auto byte = encoded[i];
        if (byte == '%')
        {
            const auto high = i + 1 < encoded.size() ? juce::CharacterFunctions::getHexDigitValue (encoded[i + 1]) : -1;
            const auto low = i + 2 < encoded.size() ? juce::CharacterFunctions::getHexDigitValue (encoded[i + 2]) : -1;
            if (high < 0 || low < 0)
            {
                warning = "Invalid percent encoding in local file URL: " + reference;
                return false;
            }
            byte = static_cast<char> ((high << 4) | low);
            i += 2;
        }
        decoded.writeByte (byte);
    }
    if (! isValidUtf8Text (decoded.getMemoryBlock()))
    {
        warning = "Invalid UTF-8 or control character in local file URL: " + reference;
        return false;
    }
    if (isUrlOrNetworkPath (decoded.toUTF8()))
    {
        warning = "Network file URLs are not supported: " + reference;
        return false;
    }

    // JUCE treats localhost as a path component on POSIX, so normalize the
    // permitted local authority before decoding the file URL.
    file = juce::URL ("file://" + path).getLocalFile();
    return true;
}

void warn (PlaylistFileReadResult& result, const juce::String& location, const juce::String& message)
{
    constexpr int maximumWarnings = 100;
    if (result.warnings.size() < maximumWarnings)
        result.warnings.add (location + ": " + message);
    else if (result.warnings.size() == maximumWarnings)
        result.warnings.add ("Further playlist warnings omitted.");
}

juce::File localReference (const juce::File& directory, const juce::String& path, juce::String& warning)
{
    const auto reference = path.trim();
    if (reference.startsWithIgnoreCase ("file://"))
    {
        juce::File file;
        if (! readLocalFileUrl (reference, file, warning)) return {};
        return file;
    }
    if (isUrlOrNetworkPath (reference))
    {
        warning = "Unsupported URL or network reference.";
        return {};
    }
    // Keep a leading tilde literal in relative file references.
    return directory.getChildFile (juce::File::isAbsolutePath (path) ? path : "./" + path);
}

void appendLocalEntry (PlaylistFileReadResult& result, const juce::String& location, PlaylistFileEntry entry)
{
    const auto status = nativeFilesystem::fileStatus (entry.file);
    if (std::filesystem::exists (status) && ! std::filesystem::is_regular_file (status))
    {
        warn (result, location, "Skipping a path that is not a regular file: " + entry.file.getFullPathName());
        return;
    }
    if (! std::filesystem::exists (status))
        warn (result, location, "Local file is missing or is not a regular file: " + entry.file.getFullPathName());
    result.entries.push_back (std::move (entry));
}

void appendPath (PlaylistFileReadResult& result, const juce::File& directory,
                 const juce::String& location, const juce::String& path, PlaylistFileEntry entry = {})
{
    juce::String warning;
    entry.file = localReference (directory, path, warning);
    if (entry.file == juce::File())
        warn (result, location, warning);
    else
        appendLocalEntry (result, location, std::move (entry));
}

using TrackKey = std::array<juce::String, 3>;

juce::String normalizedMetadata (const juce::String& value)
{
    auto key = moonwake::compactTrackMetadataWhitespace (value);
   #if JUCE_MAC
    key = key.convertToPrecomposedUnicode();
   #endif
    return key.toLowerCase();
}

class PlaylistLibraryMatcher
{
public:
    explicit PlaylistLibraryMatcher (std::span<const TrackItem> snapshot) : library (snapshot)
    {
        for (size_t index = 0; index < library.size(); ++index)
        {
            const auto& track = library[index];
            if (! track.inLibrary || (track.source.isRemote() ? track.source.identity().isEmpty() : track.file == juce::File()))
                continue;
            const auto title = normalizedMetadata (track.title);
            const auto album = normalizedMetadata (track.album);
            if (title.isEmpty()) continue;
            add ({ title, {}, {} }, index);
            const auto addArtist = [&] (const juce::String& name)
            {
                const auto artist = normalizedMetadata (name);
                if (artist.isEmpty()) return;
                add ({ title, artist, {} }, index);
                if (album.isNotEmpty()) add ({ title, artist, album }, index);
            };
            addArtist (track.artist);

            // Some CSV exports represent artist lists with commas escaped inside each name.
            auto artistNames = track.artistNames();
            for (int i = 0; i < artistNames.size(); ++i)
                artistNames.set (i, artistNames[i].replace (",", "\\,"));
            addArtist (artistNames.joinIntoString (", "));
        }
    }

    void append (PlaylistFileReadResult& result, const juce::String& location,
                 const juce::String& title, const juce::String& artist, const juce::String& album) const
    {
        TrackKey key { normalizedMetadata (title), normalizedMetadata (artist), normalizedMetadata (album) };
        auto found = key[1].isEmpty() ? tracks.end() : tracks.find (key);
        const auto exact = found != tracks.end();
        if (exact && found->second->size() == 1)
        {
            const auto index = found->second->front();
            const auto& track = library[index];
            PlaylistFileEntry entry { track.file, track.title, track.durationSeconds, index };
            if (track.source.isRemote()) result.entries.push_back (std::move (entry));
            else appendLocalEntry (result, location, std::move (entry));
            return;
        }

        if (! exact && key[1].isNotEmpty() && key[2].isNotEmpty())
        {
            key[2].clear();
            found = tracks.find (key);
        }
        if (found == tracks.end()) found = tracks.find ({ key[0], {}, {} });
        const auto group = result.groups.empty() ? size_t {} : result.groups.size() - 1;
        result.reviewRows.push_back ({ result.entries.size(), group, location, title, artist, album,
                                       exact, found == tracks.end() ? nullptr : found->second });
    }

private:
    void add (TrackKey key, size_t index)
    {
        auto& matches = tracks[std::move (key)];
        if (! matches) matches = std::make_shared<std::vector<size_t>>();
        if (matches->empty() || matches->back() != index) matches->push_back (index);
    }

    std::span<const TrackItem> library;
    std::map<TrackKey, std::shared_ptr<std::vector<size_t>>> tracks;
};

void appendTrackReference (PlaylistFileReadResult& result, const juce::File& directory, const juce::String& location,
                           const juce::String& path, const juce::String& title, const juce::String& artist,
                           const juce::String& album, const PlaylistLibraryMatcher* matcher, double duration = -1.0)
{
    if (path.trim().isEmpty())
    {
        if (matcher != nullptr) matcher->append (result, location, title, artist, album);
        else warn (result, location, "Missing file path.");
        return;
    }

    juce::String pathWarning;
    const auto local = localReference (directory, path, pathWarning);
    if (matcher != nullptr && ! nativeFilesystem::isRegularFile (local)
        && title.trim().isNotEmpty() && artist.trim().isNotEmpty())
    {
        matcher->append (result, location, title, artist, album);
        return;
    }

    if (local != juce::File()) appendLocalEntry (result, location, { local, title, duration });
    else warn (result, location, pathWarning);
}

enum TableColumn : size_t { pathColumn, titleColumn, artistColumn, albumColumn, tableColumnCount };
using RowValues = std::array<juce::String, tableColumnCount>;
using ColumnIndices = std::array<std::optional<size_t>, tableColumnCount>;

std::optional<size_t> playlistTableColumn (const juce::String& text)
{
    const auto header = normalizedMetadata (text).removeCharacters (" _-()");
    static const std::array<juce::StringArray, tableColumnCount> aliases {{
        { "path", "filepath", "filename", "file", "location", "emplacement", "chemin", "ruta", "ubicacion",
          juce::String::fromUTF8 (u8"ubicación"), juce::String::fromUTF8 (u8"パス"),
          juce::String::fromUTF8 (u8"ファイルパス"), juce::String::fromUTF8 (u8"場所"),
          juce::String::fromUTF8 (u8"경로"), juce::String::fromUTF8 (u8"파일경로"), juce::String::fromUTF8 (u8"위치"),
          juce::String::fromUTF8 (u8"路径"), juce::String::fromUTF8 (u8"位置"), juce::String::fromUTF8 (u8"文件路径"), juce::String::fromUTF8 (u8"檔案路徑") },
        { "title", "trackname", "songname", "name", "tracktitle", "nom", "titre", "nombre", "titulo",
          juce::String::fromUTF8 (u8"título"), juce::String::fromUTF8 (u8"曲名"),
          juce::String::fromUTF8 (u8"タイトル"), juce::String::fromUTF8 (u8"名前"),
          juce::String::fromUTF8 (u8"제목"), juce::String::fromUTF8 (u8"곡명"), juce::String::fromUTF8 (u8"노래제목"),
          juce::String::fromUTF8 (u8"名称"), juce::String::fromUTF8 (u8"名稱"),
          juce::String::fromUTF8 (u8"标题"), juce::String::fromUTF8 (u8"標題") },
        { "artist", "artists", "artistname", "artistnames", "singer", "artiste", "artistes", "artista", "artistas",
          juce::String::fromUTF8 (u8"アーティスト"), juce::String::fromUTF8 (u8"アーティスト名"),
          juce::String::fromUTF8 (u8"아티스트"), juce::String::fromUTF8 (u8"가수"),
          juce::String::fromUTF8 (u8"艺术家"), juce::String::fromUTF8 (u8"藝術家"),
          juce::String::fromUTF8 (u8"艺人"), juce::String::fromUTF8 (u8"藝人"),
          juce::String::fromUTF8 (u8"歌手"), juce::String::fromUTF8 (u8"演出者") },
        { "album", "albumname", juce::String::fromUTF8 (u8"álbum"), juce::String::fromUTF8 (u8"アルバム"),
          juce::String::fromUTF8 (u8"앨범"), juce::String::fromUTF8 (u8"专辑"), juce::String::fromUTF8 (u8"專輯") }
    }};
    for (size_t index = 0; index < aliases.size(); ++index)
        if (aliases[index].contains (header)) return index;
    return std::nullopt;
}

void addTableColumn (ColumnIndices& columns, size_t index, const juce::String& label)
{
    if (const auto kind = playlistTableColumn (label); kind && ! columns[*kind])
        columns[*kind] = index;
}

void appendTableRow (PlaylistFileReadResult& result, const juce::File& directory, const juce::String& location,
                     const RowValues& row, const std::optional<PlaylistLibraryMatcher>& matcher)
{
    appendTrackReference (result, directory, location, row[pathColumn], row[titleColumn],
                          row[artistColumn], row[albumColumn], matcher ? &*matcher : nullptr);
}

PlaylistFileReadResult readText (const juce::File& source, std::string_view text, std::span<const TrackItem> library)
{
    PlaylistFileReadResult result;
    const auto directory = source.getParentDirectory();
    juce::MemoryInputStream lines (text.data(), text.size(), false);
    std::optional<PlaylistLibraryMatcher> matcher;
    ColumnIndices columns;
    bool isTabular = false;
    bool first = true;
    size_t references = 0;
    int lineNumber = 0;
    while (! lines.isExhausted())
    {
        const auto line = lines.readNextLine();
        ++lineNumber;
        if (line.trim().isEmpty()) continue;
        if (std::exchange (first, false) && line.containsChar ('\t'))
        {
            juce::String pathWarning;
            const auto literal = localReference (directory, line, pathWarning);
            if (! nativeFilesystem::isRegularFile (literal))
            {
                const auto header = juce::StringArray::fromTokens (line, "\t", "");
                for (int column = 0; column < header.size(); ++column)
                    addTableColumn (columns, static_cast<size_t> (column), header[column]);
                isTabular = columns[pathColumn].has_value() || (columns[titleColumn] && columns[artistColumn]);
                if (isTabular)
                {
                    if (columns[titleColumn] && columns[artistColumn]) matcher.emplace (library);
                    continue;
                }

                if (! juce::File::isAbsolutePath (line) && ! isUrlOrNetworkPath (line.trim())
                    && ! line.startsWith ("./") && ! line.startsWith ("../")
                    && ! line.startsWith (".\\") && ! line.startsWith ("..\\"))
                    return failedPlaylist ("Unrecognized tab-separated playlist header. Export as XML, or use Path or Title and Artist columns.");
            }
        }
        if (++references > PlaylistFile::maximumEntries) return failedPlaylist (entryLimitError);
        const auto location = "Line " + juce::String (lineNumber);
        if (isTabular)
        {
            const auto fields = juce::StringArray::fromTokens (line, "\t", "");
            RowValues row;
            for (size_t index = 0; index < columns.size(); ++index)
                if (columns[index]) row[index] = fields[static_cast<int> (*columns[index])];
            appendTableRow (result, directory, location, row, matcher);
        }
        else
            appendPath (result, directory, location, line);
    }
    return result;
}

const juce::XmlElement* plistValue (const juce::XmlElement& dictionary, const juce::String& name)
{
    for (auto* key = dictionary.getFirstChildElement(); key != nullptr;)
    {
        auto* value = key->getNextElement();
        if (value == nullptr) break;
        if (key->hasTagName ("key") && key->getAllSubText() == name) return value;
        key = value->getNextElement();
    }
    return nullptr;
}

juce::String plistText (const juce::XmlElement& dictionary, const juce::String& name)
{
    if (const auto* value = plistValue (dictionary, name))
        return value->getAllSubText();
    return {};
}

bool builtInApplePlaylist (const juce::XmlElement& playlist)
{
    const auto isFlagged = [&] (const char* key)
    {
        const auto* value = plistValue (playlist, key);
        return value != nullptr && value->hasTagName ("true");
    };
    return isFlagged ("Master") || isFlagged ("Folder")
        || plistText (playlist, "Distinguished Kind").getIntValue() > 0;
}

PlaylistFileReadResult readAppleXml (const juce::File& source, std::string_view text, std::span<const TrackItem> library)
{
    const auto xml = juce::XmlDocument::parse (juce::String::fromUTF8 (text.data(), static_cast<int> (text.size())));
    const auto* dictionary = xml != nullptr && xml->hasTagName ("plist") ? xml->getChildByName ("dict") : nullptr;
    const auto* tracks = dictionary == nullptr ? nullptr : plistValue (*dictionary, "Tracks");
    const auto* playlists = dictionary == nullptr ? nullptr : plistValue (*dictionary, "Playlists");
    if (tracks == nullptr || ! tracks->hasTagName ("dict") || playlists == nullptr || ! playlists->hasTagName ("array"))
        return failedPlaylist ("Expected an Apple Music playlist or library XML export.");

    std::map<juce::String, const juce::XmlElement*> trackById;
    for (auto* key = tracks->getFirstChildElement(); key != nullptr;)
    {
        auto* track = key->getNextElement();
        if (track == nullptr || ! key->hasTagName ("key") || ! track->hasTagName ("dict"))
            return failedPlaylist ("Apple Music XML contains an invalid track dictionary.");
        trackById.emplace (key->getAllSubText(), track);
        key = track->getNextElement();
    }

    PlaylistFileReadResult result;
    const PlaylistLibraryMatcher matcher (library);
    const auto directory = source.getParentDirectory();
    size_t references = 0;
    for (auto* playlist : playlists->getChildIterator())
    {
        if (! playlist->hasTagName ("dict"))
            return failedPlaylist ("Apple Music XML contains an invalid playlist dictionary.");
        if (builtInApplePlaylist (*playlist)) continue;
        if (result.groups.size() >= PlaylistFile::maximumEntries)
            return failedPlaylist ("Apple Music XML exceeds the 100,000 playlist limit.");
        auto name = plistText (*playlist, "Name").trim();
        if (name.isEmpty()) return failedPlaylist ("Apple Music XML contains a playlist without a name.");
        const auto* items = plistValue (*playlist, "Playlist Items");
        const auto first = result.entries.size();
        result.groups.push_back ({ name, first, 0 });
        if (items != nullptr)
        {
            if (! items->hasTagName ("array")) return failedPlaylist ("Apple Music XML has invalid playlist items.");
            size_t row = 0;
            for (const auto* item : items->getChildIterator())
            {
                if (++references > PlaylistFile::maximumEntries) return failedPlaylist (entryLimitError);
                const auto location = name + ", row " + juce::String (++row);
                const auto found = trackById.find (plistText (*item, "Track ID"));
                if (found == trackById.end())
                {
                    warn (result, location, "The playlist item does not reference an exported track.");
                    continue;
                }
                const auto& track = *found->second;
                const auto millis = plistText (track, "Total Time").getLargeIntValue();
                appendTrackReference (result, directory, location, plistText (track, "Location"),
                    plistText (track, "Name"), plistText (track, "Artist"), plistText (track, "Album"),
                    &matcher, millis > 0 ? static_cast<double> (millis) / 1000.0 : -1.0);
            }
        }
        result.groups.back().count = result.entries.size() - first;
    }
    if (result.groups.empty()) return failedPlaylist ("Apple Music XML contains no user playlists.");
    return result;
}

PlaylistFileReadResult readSpotifyJson (std::string_view text, std::span<const TrackItem> library)
{
    PlaylistFileReadResult result;
    const PlaylistLibraryMatcher matcher (library);
    const auto error = readSpotifyPlaylistRows (text,
        [&] (const juce::String& name) { result.groups.push_back ({ name, result.entries.size(), 0 }); },
        [&] (size_t row, const juce::String& title, const juce::String& artist, const juce::String& album)
        {
            auto& group = result.groups.back();
            matcher.append (result, group.name + ", row " + juce::String (row), title, artist, album);
            group.count = result.entries.size() - group.firstEntry;
        });
    if (error.isNotEmpty()) return failedPlaylist (error);
    if (result.groups.empty()) return failedPlaylist ("Spotify JSON contains no playlists.");
    return result;
}

PlaylistFileReadResult readCsv (const juce::File& source, std::string_view text, std::span<const TrackItem> library)
{
    PlaylistFileReadResult result;
    const auto directory = source.getParentDirectory();
    ColumnIndices columns;
    RowValues values;
    bool readingFirstRecord = true;
    bool singleColumn = false;
    bool nonEmpty = false;
    size_t width = 0;
    size_t record = 0;
    size_t references = 0;
    std::optional<PlaylistLibraryMatcher> matcher;
    struct CsvImportError { juce::String message; };
    const auto processRow = [&]
    {
        if (! nonEmpty) return;
        if (readingFirstRecord)
        {
            readingFirstRecord = false;
            if (columns[titleColumn] && columns[artistColumn]) matcher.emplace (library);
            if (columns[pathColumn] || matcher) return;
            if (width != 1 || columns[titleColumn] || columns[artistColumn] || columns[albumColumn])
            {
                throw CsvImportError { "CSV needs a path column or both title and artist columns." };
            }

            columns[pathColumn] = 0;
            singleColumn = true;
        }
        if (++references > PlaylistFile::maximumEntries) throw CsvImportError { entryLimitError };
        const auto location = "Row " + juce::String (record + 1);
        if (singleColumn && width != 1)
            warn (result, location, "Expected a single path.");
        else
            appendTableRow (result, directory, location, values, matcher);
    };

    const auto readCell = [] (std::string_view field, Csv::CellTypeHint hint)
    {
        if (field.empty()) return juce::String{};
        auto cell = Csv::CellStringReference (field, hint, Csv::LocaleUnawareBehaviorPolicy{});
        const auto clean = cell.getCleanString();
        return juce::String::fromUTF8 (clean.data(), static_cast<int> (clean.size()));
    };

    try
    {
        Csv::Parser<Csv::LocaleUnawareBehaviorPolicy>().parse (text,
            [&] (size_t row, size_t column, std::string_view field, Csv::CellTypeHint hint)
            {
                if (row != record)
                {
                    processRow();
                    values = {};
                    nonEmpty = false;
                    record = row;
                }
                width = column + 1;
                const auto hasContent = field.find_first_not_of (" \t\r\n") != std::string_view::npos;
                nonEmpty |= hasContent;
                if (readingFirstRecord)
                {
                    if (! hasContent) return;
                    auto header = readCell (field, hint);
                    addTableColumn (columns, column, header);
                    if (column == 0) values[pathColumn] = std::move (header);
                }
                else
                    for (size_t index = 0; index < columns.size(); ++index)
                        if (columns[index] == column)
                            values[index] = readCell (field, hint);
            });
        processRow();
    }
    catch (const Csv::ParseError& error)
    {
        return failedPlaylist ("Invalid CSV playlist. " + juce::String (error.what()));
    }
    catch (const CsvImportError& error)
    {
        return failedPlaylist (error.message);
    }
    return result;
}

bool containsUnrepresentablePathCharacter (const juce::String& path)
{
    for (auto character : path)
        if ((character < 0x20 && character != '\t') || character == 0x7f)
            return true;

    return false;
}

juce::String singleLineTitle (const juce::String& title)
{
    auto clean = title.toStdString();
    for (auto& character : clean)
        if (static_cast<unsigned char> (character) < 0x20 || character == 0x7f)
            character = ' ';
    return juce::String::fromUTF8 (clean.data(), static_cast<int> (clean.size()))
        .replaceCharacter (0x2028, ' ').replaceCharacter (0x2029, ' ');
}
} // namespace

bool PlaylistFile::supports (const juce::File& file)
{
    return file.hasFileExtension (m3uExtensions) || usesLibraryMetadata (file);
}

bool PlaylistFile::usesLibraryMetadata (const juce::File& file)
{
    return file.hasFileExtension (csvExtension) || file.hasFileExtension (textExtension)
        || file.hasFileExtension (appleExtension) || file.hasFileExtension (spotifyExtension);
}

juce::String PlaylistFile::importWildcard()
{
    return "*." + juce::String (m3uExtensions).replace (";", ";*.")
        + ";*." + csvExtension + ";*." + textExtension + ";*." + appleExtension + ";*." + spotifyExtension;
}

PlaylistFileReadResult PlaylistFile::read (const juce::File& source, std::span<const TrackItem> library,
                                           Unmatched unmatched)
{
    const auto finish = [unmatched] (PlaylistFileReadResult parsed)
    {
        if (unmatched == Unmatched::warn)
        {
            for (const auto& row : parsed.reviewRows)
                warn (parsed, row.location, (row.ambiguous ? "Multiple library matches: " : "No library match: ")
                    + row.title + " / " + row.artist + (row.album.isEmpty() ? juce::String() : " / " + row.album));
            parsed.reviewRows.clear();
        }
        return parsed;
    };

    if (! nativeFilesystem::isRegularFile (source))
        return failedPlaylist ("Playlist file is missing or is not a regular file: " + source.getFullPathName());

    if (source.getSize() > static_cast<juce::int64> (maximumFileBytes))
        return failedPlaylist ("Playlist exceeds the 16 MiB file limit.");

    auto input = source.createInputStream();
    if (input == nullptr)
        return failedPlaylist ("Could not open playlist: " + source.getFullPathName());

    juce::MemoryBlock bytes;
    input->readIntoMemoryBlock (bytes, static_cast<std::ptrdiff_t> (maximumFileBytes + 1));
    if (input->getStatus().failed())
        return failedPlaylist ("Could not read playlist: " + input->getStatus().getErrorMessage());
    if (bytes.getSize() > maximumFileBytes)
        return failedPlaylist ("Playlist exceeds the 16 MiB file limit.");
    auto text = bytes.isEmpty() ? std::string_view { "" }
        : std::string_view { static_cast<const char*> (bytes.getData()), bytes.getSize() };
    if (source.hasFileExtension (textExtension)
        && (text.starts_with ("\xff\xfe") || text.starts_with ("\xfe\xff")))
    {
        if (const auto decoded = decodeUtf16Text (text, text.starts_with ("\xff\xfe")))
            return finish (readText (source, { decoded->toRawUTF8(), decoded->getNumBytesAsUTF8() }, library));
        return failedPlaylist ("TXT playlist must contain valid UTF-16 text without binary control characters.");
    }
    if (! bytes.isEmpty() && ! isValidUtf8Text (bytes))
        return failedPlaylist ("Playlist must contain valid UTF-8 text without binary control characters.");

    if (text.starts_with ("\xef\xbb\xbf")) text.remove_prefix (3);
    if (source.hasFileExtension (csvExtension)) return finish (readCsv (source, text, library));
    if (source.hasFileExtension (textExtension)) return finish (readText (source, text, library));
    if (source.hasFileExtension (appleExtension)) return finish (readAppleXml (source, text, library));
    if (source.hasFileExtension (spotifyExtension)) return finish (readSpotifyJson (text, library));

    PlaylistFileReadResult result;
    const auto directory = source.getParentDirectory();
    juce::MemoryInputStream lines (text.data(), text.size(), false);
    PlaylistFileEntry metadata;
    bool hasMetadata = false;
    size_t referenceCount = 0;
    int lineNumber = 0;
    while (! lines.isExhausted())
    {
        const auto line = lines.readNextLine();
        const auto directive = line.trimStart();
        ++lineNumber;
        if (directive.isEmpty())
            continue;
        const auto location = "Line " + juce::String (lineNumber);

        if (directive.startsWithChar ('#'))
        {
            if (directive.startsWithIgnoreCase ("#EXT-X-"))
                return failedPlaylist ("HLS streaming playlists are not supported.", std::move (result.warnings));

            if (directive.startsWithIgnoreCase ("#EXTINF:"))
            {
                if (hasMetadata)
                    warn (result, location, "Previous EXTINF has no file reference.");
                metadata = {};
                hasMetadata = true;
                const auto comma = directive.indexOfChar (',');
                if (comma < 0)
                {
                    warn (result, location, "Malformed EXTINF; expected duration,title.");
                    continue;
                }
                metadata.title = directive.substring (comma + 1);
                if (! parseDuration (directive.substring (8, comma), metadata.durationSeconds))
                {
                    metadata.durationSeconds = -1.0;
                    warn (result, location, "Invalid EXTINF duration; using unknown duration.");
                }
            }
            continue;
        }

        if (++referenceCount > maximumEntries)
            return failedPlaylist (entryLimitError, std::move (result.warnings));

        appendPath (result, directory, location, line, std::move (metadata));
        metadata = {};
        hasMetadata = false;
    }

    if (hasMetadata)
        warn (result, "Line " + juce::String (lineNumber), "EXTINF has no file reference.");
    return result;
}

namespace
{
bool validateExport (const juce::File& target, std::span<const TrackItem> tracks, juce::String& error)
{
    error.clear();
    if (target == juce::File() || target.isDirectory())
    {
        error = "Choose a playlist file as the export destination.";
        return false;
    }
    if (tracks.size() > PlaylistFile::maximumEntries)
    {
        error = "Playlist exceeds the 100,000 file reference limit.";
        return false;
    }

    return true;
}

bool saveExport (const juce::File& target, const juce::MemoryOutputStream& contents, juce::String& error)
{
    const auto result = Moonwake::writeBytesAtomically (target, contents.getData(), contents.getDataSize());
    if (result.failed()) error = "Could not export the playlist. " + result.getErrorMessage();
    return result.wasOk();
}
}

bool PlaylistFile::writeTable (const juce::File& target, std::span<const TrackItem> tracks,
                               TableFormat format, juce::String& error)
{
    if (! validateExport (target, tracks, error)) return false;
    const auto csv = format == TableFormat::csv;
    const auto cell = [csv] (const juce::String& value)
    {
        const auto text = singleLineTitle (value);
        return csv ? "\"" + text.replace ("\"", "\"\"") + "\"" : text;
    };
    const auto separator = csv ? "," : "\t";
    juce::MemoryOutputStream contents;
    contents << "Title" << separator << "Artist" << separator << "Album\r\n";
    for (const auto& track : tracks)
    {
        const auto artist = track.artist.isNotEmpty() ? track.artist : track.artistNames().joinIntoString (", ");
        const auto line = cell (track.title) + separator + cell (artist) + separator + cell (track.album) + "\r\n";
        if (contents.getDataSize() + line.getNumBytesAsUTF8() > maximumFileBytes)
        {
            error = "Playlist exceeds the 16 MiB file limit.";
            return false;
        }
        contents << line;
    }
    return saveExport (target, contents, error);
}

bool PlaylistFile::writeM3u8 (const juce::File& target,
                              const std::vector<TrackItem>& tracks,
                              bool relativePaths,
                              juce::String& error)
{
    if (! validateExport (target, tracks, error)) return false;
    juce::MemoryOutputStream contents;
    contents << "#EXTM3U\n";
    for (const auto& track : tracks)
    {
        if (track.source.isRemote() || track.cueRange)
        {
            error = "Use CSV or TXT to export playlists containing remote tracks or CUE segments.";
            return false;
        }
        if (track.file == juce::File() || containsUnrepresentablePathCharacter (track.file.getFullPathName()))
        {
            error = "Track has an empty path or control characters that M3U8 cannot represent: " + track.title;
            return false;
        }

        auto path = relativePaths ? track.file.getRelativePathFrom (target.getParentDirectory())
                                  : track.file.getFullPathName();
        // Cross-volume paths remain absolute; relative names may themselves begin with '~'.
        if (relativePaths && path != track.file.getFullPathName())
            path = "./" + path;

        const auto duration = std::isfinite (track.durationSeconds) && track.durationSeconds >= 0.0
            ? juce::String (track.durationSeconds, 6) : juce::String ("-1");
        const auto entry = "#EXTINF:" + duration + "," + singleLineTitle (track.title) + "\n" + path + "\n";
        if (contents.getDataSize() + entry.getNumBytesAsUTF8() > maximumFileBytes)
        {
            error = "Playlist exceeds the 16 MiB file limit.";
            return false;
        }
        contents << entry;
    }

    return saveExport (target, contents, error);
}
