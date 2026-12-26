#include "audio/ObjectAudioInput.h"
#include <juce_cryptography/juce_cryptography.h>
#include <container/edit_window.hpp>
#include <container/iso_audio.hpp>
#include <container/matroska_audio.hpp>
#include <container/sample_time.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>
#if JUCE_MAC
 #include <sys/stat.h>
#endif

namespace ObjectAudio
{
const ooa_api_v1& api()
{
    static const auto table = []
    {
        ooa_api_v1 api {};
        if (ooa_get_api (OOA_ABI_MAJOR, OOA_ABI_MINOR, sizeof (api), &api) != OOA_OK || api.written_size < sizeof (api))
            throw std::runtime_error ("OpenObjectAudio 0.3.0 ABI is unavailable.");
        return api;
    }();
    return table;
}

juce::AudioChannelSet::ChannelType channelType (uint32_t role)
{
    switch (role)
    {
        case OOA_FRONT_LEFT: return juce::AudioChannelSet::left;
        case OOA_FRONT_RIGHT: return juce::AudioChannelSet::right;
        case OOA_CENTRE: return juce::AudioChannelSet::centre;
        case OOA_LFE: return juce::AudioChannelSet::LFE;
        case OOA_SURROUND_LEFT: return juce::AudioChannelSet::leftSurround;
        case OOA_SURROUND_RIGHT: return juce::AudioChannelSet::rightSurround;
        case OOA_SIDE_LEFT: return juce::AudioChannelSet::leftSurroundSide;
        case OOA_SIDE_RIGHT: return juce::AudioChannelSet::rightSurroundSide;
        case OOA_REAR_LEFT: return juce::AudioChannelSet::leftSurroundRear;
        case OOA_REAR_RIGHT: return juce::AudioChannelSet::rightSurroundRear;
        case OOA_WIDE_LEFT: return juce::AudioChannelSet::wideLeft;
        case OOA_WIDE_RIGHT: return juce::AudioChannelSet::wideRight;
        case OOA_TOP_SIDE_LEFT: return juce::AudioChannelSet::topSideLeft;
        case OOA_TOP_SIDE_RIGHT: return juce::AudioChannelSet::topSideRight;
        case OOA_TOP_FRONT_LEFT: return juce::AudioChannelSet::topFrontLeft;
        case OOA_TOP_FRONT_RIGHT: return juce::AudioChannelSet::topFrontRight;
        case OOA_TOP_REAR_LEFT: return juce::AudioChannelSet::topRearLeft;
        case OOA_TOP_REAR_RIGHT: return juce::AudioChannelSet::topRearRight;
        case OOA_BACK_CENTRE: return juce::AudioChannelSet::centreSurround;
        default: throw std::runtime_error ("Unmapped object-audio speaker role " + std::to_string (role));
    }
}

namespace
{
namespace media = ooa::container;
using media::Codec;
using ooa::time::rescale;
using ooa::time::Round;
struct Interval { int64_t first, last; };

const char* label (Codec codec)
{
    switch (codec)
    {
        case Codec::ac3: return "AC-3";
        case Codec::eac3: return "E-AC-3";
        case Codec::truehd: return "TrueHD";
        case Codec::unknown:
        case Codec::dts: return nullptr;
    }
}

juce::String fileVersion (const juce::File& file)
{
#if JUCE_MAC
    struct stat st {};
    if (::stat (file.getFullPathName().toRawUTF8(), &st) == 0)
        return juce::String (st.st_dev) + ":" + juce::String (st.st_ino) + ":" + juce::String (st.st_size)
               + ":" + juce::String (st.st_mtimespec.tv_sec) + ":" + juce::String (st.st_mtimespec.tv_nsec)
               + ":" + juce::String (st.st_ctimespec.tv_sec) + ":" + juce::String (st.st_ctimespec.tv_nsec);
#else
    juce::ignoreUnused (file);
#endif
    return {};
}

struct Entry
{
    uint64_t offset;
    size_t bytes;
    juce::SHA256 digest;
    std::optional<uint64_t> anchor;
    int64_t frames = 0;
};

// WAVEFORMATEX and WAVEFORMATEXTENSIBLE can carry a continuous AC-3 family stream.
// Leave PCM and all other format tags to the registered JUCE readers.
Codec waveCodec (std::span<const uint8_t> fmt)
{
    using namespace std::string_view_literals;
    if (fmt.size() < 16) return Codec::unknown;
    const auto tag = juce::ByteOrder::littleEndianShort (fmt.data());
    if (tag == 0x2000) return Codec::ac3;
    if (tag != 0xfffe || fmt.size() < 40) return Codec::unknown;
    const std::string_view guid (reinterpret_cast<const char*> (fmt.data() + 24), 16);
    if (guid == "\xaf\x87\xfb\xa7\x02\x2d\xfb\x42\xa4\xd4\x05\xcd\x93\x84\x3b\xdd"sv) return Codec::eac3;
    if (guid == "\x2c\x80\x6d\xe0\x46\xdb\xcf\x11\xb4\xd1\x00\x80\x5f\x6c\xbb\xea"sv
        || guid == "\x00\x20\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71"sv) return Codec::ac3;
    return Codec::unknown;
}

ooa::mp4::SampleTime sampleTime (uint64_t ticks, uint32_t clock, unsigned rate)
{
    if (! clock || ticks > INT64_MAX) throw std::runtime_error ("Invalid movie sample clock.");
    return { rescale (static_cast<int64_t> (ticks), rate, clock, Round::up), (ticks % clock) * rate % clock, clock };
}
}

struct Input::Impl
{
    juce::InputStream& stream;
    std::function<bool()> cancelled;
    juce::File file;
    juce::String version, programme;
    std::vector<AudioTrack> tracks;
    std::optional<media::AudioTrack> selected;
    uint64_t videoId = 0, length = 0, scale = 0, byteOffset = 0;
    uint32_t movieScale = 0;
    bool isMov = false, isMatroska = false, indexed = false;
    int64_t movieFrames = 0;
    size_t cursor = 0;
    std::vector<uint8_t> bytes;
    std::vector<Entry> index;
    std::vector<Interval> cuts;
    juce::SHA256 directoryId;

    Impl (juce::InputStream& s, std::function<bool()> cancel, const juce::File* local)
        : stream (s), cancelled (std::move (cancel)), file (local ? *local : juce::File {}) {}

    void checkCancellation() const
    {
        if (cancelled && cancelled()) throw std::runtime_error ("Audio preparation cancelled.");
    }
    void checkFile() const
    {
        if (version.isNotEmpty() && version != fileVersion (file))
            throw std::runtime_error ("The movie changed during audio playback.");
    }
    bool read (uint64_t pos, std::span<uint8_t> buffer)
    {
        checkCancellation();
        if (pos > length || buffer.size() > length - pos || ! stream.setPosition (static_cast<int64_t> (pos))) return false;
        while (! buffer.empty())
        {
            const int n = stream.read (buffer.data(), static_cast<int> (std::min<size_t> (buffer.size(), 65536)));
            if (n <= 0) return false;
            buffer = buffer.subspan (static_cast<size_t> (n));
            checkCancellation();
        }
        return true;
    }
    void requireRead (uint64_t pos, std::span<uint8_t> buffer)
    {
        if (! read (pos, buffer)) throw std::runtime_error ("Truncated compressed audio input.");
    }
    media::AudioFile directory()
    {
        const media::ReadAt readAt = [this] (uint64_t pos, std::span<uint8_t> dest) { return read (pos, dest); };
        std::array<uint8_t, 12> header {};
        if (length < 6) return {};
        requireRead (0, std::span (header).first (static_cast<size_t> (std::min<uint64_t> (length, header.size()))));
        isMatroska = media::recognizes_matroska (header);
        isMov = media::recognizes_iso_audio (header);
        if (isMatroska) return media::read_matroska_audio (length, readAt);
        if (isMov) return media::read_iso_audio (length, readAt);

        media::AudioFile result;
        Codec codec = Codec::unknown;
        uint64_t begin = 0, end = length;
        if (header[0] == 0x0b && header[1] == 0x77 && (header[5] >> 3) <= 16)
            codec = (header[5] >> 3) <= 10 ? Codec::ac3 : Codec::eac3;
        else if (! std::memcmp (header.data(), "RIFF", 4) && ! std::memcmp (header.data() + 8, "WAVE", 4))
        {
            for (uint64_t pos = 12; pos + 8 <= length;)
            {
                std::array<uint8_t, 8> chunk {};
                requireRead (pos, chunk);
                pos += 8;
                const auto size = juce::ByteOrder::littleEndianInt (chunk.data() + 4);
                if (! std::memcmp (chunk.data(), "fmt ", 4))
                {
                    std::array<uint8_t, 40> fmt {};
                    auto fields = std::span (fmt).first (std::min<size_t> (size, fmt.size()));
                    requireRead (pos, fields);
                    codec = waveCodec (fields);
                    if (codec == Codec::unknown) return {};
                }
                if (! std::memcmp (chunk.data(), "data", 4))
                {
                    begin = pos;
                    end = pos + size;
                    break;
                }
                pos += uint64_t { size } + (size & 1u);
            }
            if (codec != Codec::unknown && (! begin || end > length)) throw std::runtime_error ("Incomplete WAVE audio data.");
        }
        if (codec == Codec::unknown) return {};
        auto& track = result.tracks.emplace_back();
        track.codec = codec;
        for (auto pos = begin; pos < end; pos += 32768)
        {
            auto& p = track.packets.emplace_back();
            p.offset = pos;
            p.size = static_cast<uint32_t> (std::min<uint64_t> (32768, end - pos));
        }
        return result;
    }

    juce::SHA256 identity (const media::AudioTrack& t, const media::AudioFile& container) const
    {
        juce::MemoryOutputStream data;
        data.writeInt64 (t.index);
        data.writeInt64 (static_cast<int> (t.codec));
        data.writeInt64 (t.timescale);
        data.writeInt64 (container.movie_timescale);
        data.writeInt64 (static_cast<int64_t> (t.codec_delay_ns));
        data.writeInt64 (static_cast<int64_t> (t.packet_prefix.size()));
        if (! t.packet_prefix.empty()) data.write (t.packet_prefix.data(), t.packet_prefix.size());
        for (const auto& e : t.edits)
        {
            data.writeInt64 (e.media_time);
            data.writeInt64 (static_cast<int64_t> (e.segment_duration));
        }
        for (const auto& p : t.packets)
        {
            data.writeInt64 (static_cast<int64_t> (p.offset));
            data.writeInt64 (p.size);
            data.writeInt64 (p.pts.value_or (INT64_MIN));
            data.writeInt64 (static_cast<int64_t> (p.duration));
            data.writeInt64 (p.discard_padding_ns);
            data.writeInt (p.lace_count);
        }
        return juce::SHA256 (data.getData(), data.getDataSize());
    }

    void open (int requested)
    {
        auto size = stream.getTotalLength();
        if (size < 0)
        {
            if (requested >= 0) throw std::runtime_error ("Track selection requires a seekable source.");
            return;
        }
        length = static_cast<uint64_t> (size);
        if (file != juce::File {}) version = fileVersion (file);
        auto container = directory();
        if (container.status != media::Status::ok && (isMatroska || requested >= 0))
            throw std::runtime_error (container.message);
        scale = container.timestamp_scale_ns;
        movieScale = container.movie_timescale;
        for (const auto& t : container.other_tracks)
            if (t.media_type == "video" && (! videoId || t.is_default)) videoId = t.track_id;
        const auto priority = [] (const media::AudioTrack& t) { return std::pair { t.codec != Codec::truehd, t.is_default }; };
        std::string failure;
        for (auto& t : container.tracks)
        {
            const auto* name = label (t.codec);
            if (! name) continue;
            const int id = static_cast<int> (t.index);
            if (t.encrypted || t.status != media::Status::ok || (t.codec == Codec::truehd && (! isMatroska || file == juce::File {})))
            {
                if (requested == -1 || requested == id)
                    failure = t.encrypted ? "Encrypted audio programme." : t.status != media::Status::ok ? t.message
                                                                                                       : "TrueHD playback requires a local Matroska file.";
                continue;
            }
            tracks.push_back ({ id, name, juce::String::fromUTF8 (t.language.c_str()).trim(),
                                juce::String::fromUTF8 (t.name.c_str()).trim(), static_cast<int> (t.channels), t.is_default });
            if (requested == id || (requested == -1 && (! selected || priority (t) > priority (*selected))))
                selected = std::move (t);
        }
        if (! selected)
        {
            if (! failure.empty()) throw std::runtime_error (failure);
            if (requested >= 0) throw std::runtime_error ("The selected audio track is unavailable.");
            return;
        }
        if (container.status != media::Status::ok) throw std::runtime_error (container.message);
        if (selected->packets.empty()) throw std::runtime_error ("The selected track is empty.");
        if (selected->timescale > INT32_MAX) throw std::runtime_error ("Unsupported audio clock.");
        // A complete audio index must identify the same programme across a local
        // file, a memory cursor and a range cache. Fast movie seeks instead bind
        // the uninspected packets to the local file version.
        if (version.isEmpty() || (! videoId && selected->codec != Codec::truehd))
            directoryId = identity (*selected, container);
        if (selected->codec == Codec::truehd) finishIdentity();
    }

    void finishIdentity()
    {
        checkFile();
        juce::MemoryOutputStream data;
        data.writeInt64 (selected->index);
        if (version.isNotEmpty() && (videoId || selected->codec == Codec::truehd)) data.writeString (version);
        else data.write (directoryId.getRawData().getData(), 32);
        for (const auto& row : index) data.write (row.digest.getRawData().getData(), 32);
        for (const auto& cut : cuts) { data.writeInt64 (cut.first); data.writeInt64 (cut.last); }
        programme = juce::SHA256 (data.getData(), data.getDataSize()).toHexString();
        indexed = true;
    }

    std::span<const uint8_t> payload (const media::Packet& p)
    {
        const auto& prefix = selected->packet_prefix;
        if (prefix.size() + p.size > media::matroska::packet_byte_limit)
            throw std::runtime_error ("Oversized audio packet.");
        bytes.resize (prefix.size() + p.size);
        std::copy (prefix.begin(), prefix.end(), bytes.begin());
        requireRead (p.offset, std::span (bytes).subspan (prefix.size()));
        return bytes;
    }
};

Input::Input (juce::InputStream& stream, std::function<bool()> cancelled, const juce::File* file, int requested)
    : impl (std::make_unique<Impl> (stream, std::move (cancelled), file))
{ impl->open (requested); }
Input::~Input() = default;
bool Input::supportedCodec() const { return impl->selected.has_value(); }
const std::vector<AudioTrack>& Input::tracks() const { return impl->tracks; }
int Input::selectedTrack() const { return supportedCodec() ? static_cast<int> (impl->selected->index) : -1; }
bool Input::hasVideo() const { return impl->videoId != 0; }
uint64_t Input::videoTrackId() const { return impl->videoId; }
double Input::audioStart() const
{
    if (! supportedCodec() || ! impl->selected->timescale) return 0;
    if (mov() && ! impl->selected->edits.empty())
    {
        // Movie time starts with any empty edits before the first audible sample.
        uint64_t delay = 0;
        for (const auto& edit : impl->selected->edits)
        {
            if (edit.media_time >= 0) break;
            delay += edit.segment_duration;
        }
        return static_cast<double> (delay) / impl->movieScale;
    }
    return static_cast<double> (impl->selected->packets.front().pts.value_or (0)) / impl->selected->timescale;
}
bool Input::mov() const { return impl->isMov; }
bool Input::trueHD() const { return supportedCodec() && impl->selected->codec == Codec::truehd; }
juce::String Input::codecName() const { return supportedCodec() ? label (impl->selected->codec) : ""; }
void Input::checkFile() const { impl->checkFile(); }
void Input::checkCancellation() const { impl->checkCancellation(); }
juce::String Input::programme() const { return impl->programme; }

void Input::rewind()
{
    auto& s = *impl;
    checkCancellation();
    checkFile();
    if (s.indexed && s.cursor && s.version.isEmpty() && (s.isMov || s.isMatroska))
    {
        auto directory = s.directory();
        const auto track = std::ranges::find (directory.tracks, s.selected->index, &media::AudioTrack::index);
        if (directory.status != media::Status::ok || track == directory.tracks.end()
            || track->status != media::Status::ok || s.identity (*track, directory) != s.directoryId)
            throw std::runtime_error ("Indexed audio representation changed during playback.");
    }
    s.cursor = s.byteOffset = 0;
    if (! s.indexed) s.index.clear();
}

std::span<const uint8_t> Input::losslessUnit (size_t index)
{
    return impl->payload (impl->selected->packets.at (index));
}

int64_t Input::losslessLength (unsigned frames, unsigned rate) const
{
    const auto& track = *impl->selected;
    const auto& packets = track.packets;
    if (! packets.front().pts || track.codec_delay_ns)
        throw std::runtime_error ("TrueHD playback requires an untrimmed, timed Matroska track.");
    for (size_t i = 0; i < packets.size(); ++i)
    {
        const auto& p = packets[i];
        if (p.discard_padding_ns) throw std::runtime_error ("Unsupported TrueHD Block trimming.");
        if (! p.pts) continue;
        const auto expected = rescale (static_cast<int64_t> (i * frames), 1000000000, rate, Round::nearest);
        const auto actual = ooa::time::saturating_sub (*p.pts, *packets.front().pts);
        const auto tolerance = static_cast<int64_t> (impl->scale);
        if (actual < expected - tolerance || actual > ooa::time::saturating_add (expected, tolerance))
            throw std::runtime_error ("Discontinuous TrueHD presentation clock.");
    }
    return static_cast<int64_t> (packets.size() * frames);
}

Packet Input::next()
{
    auto& s = *impl;
    const auto& track = *s.selected;
    if (s.cursor == track.packets.size()) return {};
    if (s.movieFrames) checkFile();
    const auto& p = track.packets[s.cursor];
    const auto bytes = s.payload (p);
    const auto offset = s.byteOffset;
    s.byteOffset += bytes.size();
    const ooa_time time { p.pts.value_or (0), { 1, static_cast<int32_t> (track.timescale) }, p.pts.has_value(), 0 };
    if (s.movieFrames)
    {
        ++s.cursor;
        return { bytes, offset, 0, time, time };
    }
    const juce::SHA256 digest (bytes.data(), bytes.size());
    if (! s.indexed) s.index.push_back ({ offset, bytes.size(), digest, {}, 0 });
    const auto& row = s.index.at (s.cursor++);
    if (row.digest != digest) throw std::runtime_error ("Indexed audio representation changed during playback.");
    return { bytes, offset, s.indexed ? row.anchor : std::nullopt, time, time };
}

bool Input::canProbeMovie() const
{
    const auto& s = *impl;
    return hasVideo() && s.version.isNotEmpty() && ! s.selected->codec_delay_ns && s.selected->edits.empty();
}

int64_t Input::finishMovie (unsigned rate, const ooa_api_v1& api)
{
    auto& s = *impl;
    const auto& track = *s.selected;
    const auto& packets = track.packets;
    const auto frames = s.index.front().frames;
    if (! rate || ! track.timescale || ! packets.front().pts || frames <= 0) return 0;
    const auto ticks = rescale (frames, track.timescale, rate, Round::nearest);
    if (ticks <= 0 || ticks * rate != frames * track.timescale) return 0;
    for (size_t i = 0; i < packets.size(); ++i)
    {
        const auto& p = packets[i];
        if (! p.pts || p.discard_padding_ns || (p.duration && p.duration != static_cast<uint64_t> (ticks))
            || ooa::time::saturating_sub (*p.pts, *packets.front().pts) != static_cast<int64_t> (i) * ticks)
            return 0;
    }
    const auto last = s.payload (packets.back());
    ooa_probe_input probe {};
    probe.struct_size = sizeof (probe);
    probe.bytes = last.data();
    probe.byte_count = last.size();
    probe.at_end = 1;
    ooa_access_unit_info unit {};
    unit.struct_size = sizeof (unit);
    if (api.access_unit_probe (&probe, &unit) != OOA_OK || unit.byte_count != last.size()
        || unit.sample_rate != rate || unit.sample_count != frames) return 0;
    s.movieFrames = frames;
    const auto length = static_cast<int64_t> (packets.size()) * frames;
    s.cuts.push_back ({ 0, length });
    s.finishIdentity();
    s.index.clear();
    return length;
}

bool Input::canSeek() const { return impl->movieFrames > 0; }
int64_t Input::seek (int64_t target)
{
    rewind();
    if (! canSeek()) return 0;
    impl->cursor = static_cast<size_t> (target / impl->movieFrames);
    return static_cast<int64_t> (impl->cursor) * impl->movieFrames;
}

void Input::record (const ooa_frame_info& info)
{
    auto& rows = impl->index;
    const auto first = std::upper_bound (rows.begin(), rows.end(), info.source_byte_offset,
        [] (uint64_t pos, const auto& row) { return pos < row.offset; });
    if (first == rows.begin()) throw std::runtime_error ("Decoded time group precedes the first audio packet.");
    auto& row = *std::prev (first);
    const auto relative = info.source_byte_offset - row.offset;
    if (relative >= row.bytes) throw std::runtime_error ("Decoded time group has no owning packet.");
    if (! row.anchor) row.anchor = relative;
    row.frames += info.sample_count;
}

int64_t Input::finishIndex (unsigned rate)
{
    auto& s = *impl;
    const auto& track = *s.selected;
    if (! rate || s.index.size() != track.packets.size())
        throw std::runtime_error ("Incomplete audio presentation index.");
    int64_t frames = 0, valid = 0;
    const auto keep = [&] (int64_t first, int64_t last)
    {
        if (last <= first) return;
        if (! s.cuts.empty() && s.cuts.back().last > first)
            throw std::runtime_error ("Overlapping or repeated movie edits are unsupported.");
        if (! s.cuts.empty() && s.cuts.back().last == first) s.cuts.back().last = last;
        else s.cuts.push_back ({ first, last });
        valid += last - first;
    };
    const auto delay = rescale (static_cast<int64_t> (track.codec_delay_ns), rate, 1000000000, Round::nearest);
    for (size_t i = 0; i < s.index.size();)
    {
        const auto& packet = track.packets[i];
        const auto begin = frames;
        const size_t end = i + packet.lace_count;
        for (; i < end; ++i)
        {
            auto& row = s.index.at (i);
            if (! row.anchor && track.packets[i].pts)
                throw std::runtime_error ("Timed audio packet has no primary frame start.");
            if (! s.isMov && ! s.isMatroska) row.anchor.reset();
            if (row.frames > INT64_MAX - frames) throw std::runtime_error ("Audio timeline exceeds sample clock.");
            frames += row.frames;
        }
        if (s.isMatroska)
        {
            // DiscardPadding applies once to the entire Block, independently of CodecDelay.
            const auto trim = rescale (packet.discard_padding_ns, rate, 1000000000, Round::nearest);
            if (trim < begin - frames || trim > frames - begin)
                throw std::runtime_error ("Matroska DiscardPadding exceeds its Block sample span.");
            keep (std::max (delay, begin - std::min<int64_t> (trim, 0)), frames - std::max<int64_t> (trim, 0));
        }
    }
    if (s.isMov)
    {
        const auto& last = track.packets.back();
        const auto origin = track.packets.front().pts.value_or (0);
        if (last.duration && last.pts && *last.pts >= origin)
        {
            const auto duration = static_cast<uint64_t> (*last.pts - origin) + last.duration;
            frames = std::min (frames, sampleTime (duration, track.timescale, rate).ceiling);
        }
        if (track.edits.empty()) keep (0, frames);
        for (const auto& edit : track.edits)
        {
            if (edit.media_time < 0) continue;
            const auto start = sampleTime (static_cast<uint64_t> (std::max<int64_t> (0, edit.media_time - origin)),
                                           track.timescale, rate);
            const auto end = edit.segment_duration
                ? ooa::mp4::edit_interval (start, sampleTime (edit.segment_duration, s.movieScale, rate), rate).end
                : frames;
            keep (start.ceiling, std::min (end, frames));
        }
    }
    else if (! s.isMatroska) keep (0, frames);
    s.finishIdentity();
    return valid;
}

void Input::visit (int64_t begin, int64_t end, const std::function<void (int64_t, int64_t)>& visitor) const
{
    const auto& cuts = impl->cuts;
    auto it = std::lower_bound (cuts.begin(), cuts.end(), begin, [] (auto r, int64_t v) { return r.last <= v; });
    for (; it != cuts.end() && it->first < end; ++it)
        visitor (std::max (begin, it->first), std::min (end, it->last));
}
}
