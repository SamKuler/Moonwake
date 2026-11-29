#include "audio/ObjectAudioInput.h"
#include <juce_cryptography/juce_cryptography.h>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/sha.h>
}

#include <charconv>
#include <stdexcept>
#include <string_view>

namespace ObjectAudio
{
namespace
{
void checkAv (int status, const char* operation)
{
    if (status >= 0) return;
    char message[AV_ERROR_MAX_STRING_SIZE] {};
    av_strerror (status, message, sizeof (message));
    throw std::runtime_error (std::string (operation) + ": " + message);
}

struct Dictionary
{
    AVDictionary* values = nullptr;
    ~Dictionary() { av_dict_free (&values); }
};

int64_t blockPaddingNs (const AVPacket& packet)
{
    size_t size = 0;
    const auto* data = av_packet_get_side_data (&packet, AV_PKT_DATA_STRINGS_METADATA, &size);
    if (! data) return 0;
    Dictionary fields;
    checkAv (av_packet_unpack_dictionary (data, size, &fields.values), "Read Matroska Block metadata");
    const auto* field = av_dict_get (fields.values, "ooa_discard_padding_ns", nullptr, 0);
    if (! field) return 0;
    const std::string_view value (field->value);
    int64_t result = 0;
    const auto parsed = std::from_chars (value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc {} || parsed.ptr != value.data() + value.size())
        throw std::runtime_error ("Invalid Matroska DiscardPadding.");
    return result;
}

struct PacketIdentity
{
    uint64_t offset;
    int64_t filePosition, blockPadding;
    int bytes;
    int64_t pts, dts, duration;
    uint32_t skip, discardPadding;
    bool discard;
    juce::SHA256 digest;
    bool operator== (const PacketIdentity&) const = default;
};
struct Entry : PacketIdentity
{
    std::optional<uint64_t> anchor;
    int64_t frames = 0;
};
struct Interval { int64_t first, last; };
}

struct Input::Impl
{
    juce::InputStream& stream;
    std::function<bool()> cancelled;
    AVFormatContext* context = nullptr;
    AVIOContext* io = nullptr;
    AVPacket* packet = nullptr;
    AVSHA* hash = nullptr;
    juce::String programme;
    int track = -1;
    AVRational sourceTimeBase {};
    int64_t sourceStart = 0, sourceDuration = 0;
    bool raw = false, isMov = false, isMatroska = false, indexed = false;
    size_t cursor = 0;
    uint64_t nextOffset = 0;
    std::vector<Entry> index;
    std::vector<Interval> cuts;
    Impl (juce::InputStream& s, std::function<bool()> cancel)
        : stream (s), cancelled (std::move (cancel)) {}
    ~Impl() { close(); av_freep (&hash); }
    void close()
    {
        av_packet_free (&packet);
        avformat_close_input (&context);
        if (io) av_freep (&io->buffer);
        avio_context_free (&io);
    }
    static int read (void* opaque, uint8_t* dest, int count)
    {
        auto& s = *static_cast<Impl*> (opaque);
        if (s.cancelled && s.cancelled()) return AVERROR_EXIT;
        auto n = s.stream.read (dest, count);
        return n > 0 ? n : (n == 0 && s.stream.isExhausted() ? AVERROR_EOF : AVERROR (EIO));
    }
    static int64_t seek (void* opaque, int64_t pos, int whence)
    {
        auto& s = *static_cast<Impl*> (opaque);
        if (s.cancelled && s.cancelled()) return AVERROR_EXIT;
        const auto length = s.stream.getTotalLength();
        if (whence == AVSEEK_SIZE) return length >= 0 ? length : AVERROR (ENOSYS);
        switch (whence & ~AVSEEK_FORCE)
        {
            case SEEK_SET: break;
            case SEEK_CUR: pos = av_sat_add64 (s.stream.getPosition(), pos); break;
            case SEEK_END: if (length < 0) return AVERROR (ENOSYS); pos = av_sat_add64 (length, pos); break;
            default: return AVERROR (EINVAL);
        }
        return pos >= 0 && (length < 0 || pos <= length) && s.stream.setPosition (pos) ? pos : AVERROR (EIO);
    }
    void open()
    {
        close();
        if (! stream.setPosition (0)) throw std::runtime_error ("Could not seek to the beginning of the audio source.");
        int capacity = 32768;
        auto* bytes = static_cast<unsigned char*> (av_malloc (static_cast<size_t> (capacity)));
        if (! bytes) throw std::bad_alloc();
        io = avio_alloc_context (bytes, capacity, 0, this, read, nullptr, seek);
        if (! io) { av_free (bytes); throw std::bad_alloc(); }
        context = avformat_alloc_context();
        if (! context) throw std::bad_alloc();
        context->pb = io;
        context->io_open = [] (AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) { return AVERROR (EPERM); };
        context->flags |= AVFMT_FLAG_CUSTOM_IO | AVFMT_FLAG_NOPARSE | AVFMT_FLAG_NOFILLIN;
        // Only this seekable stream may supply media bytes (including MOV data references).
        Dictionary options;
        checkAv (av_dict_set (&options.values, "ooa_export_block_padding", "1", 0), "Set Matroska padding option");
        auto result = avformat_open_input (&context, nullptr, nullptr, &options.values);
        if (result == AVERROR_INVALIDDATA || result == AVERROR_EOF)
        {
            if (indexed) checkAv (result, "Reopen compressed source");
            return;
        }
        checkAv (result, "Probe compressed input");
        const std::string_view name (context->iformat->name);
        raw = name == "ac3" || name == "eac3";
        isMov = name.starts_with ("mov,");
        isMatroska = name.starts_with ("matroska");
        if (isMatroska && av_dict_get (options.values, "ooa_export_block_padding", nullptr, 0))
            throw std::runtime_error ("The FFmpeg build lacks Matroska Block padding support.");
        track = -1;
        bool trueHd = false;
        for (unsigned i = 0; i < context->nb_streams; ++i)
        {
            auto* par = context->streams[i]->codecpar;
            trueHd |= par->codec_id == AV_CODEC_ID_TRUEHD;
            if (par->codec_id != AV_CODEC_ID_AC3 && par->codec_id != AV_CODEC_ID_EAC3) continue;
            if (track >= 0) throw std::runtime_error ("Select one AC-3 or E-AC-3 programme before playback.");
            track = static_cast<int> (i);
        }
        if (track < 0)
        {
            if (indexed) throw std::runtime_error ("The source programme changed during playback.");
            if (trueHd) throw std::runtime_error ("Dolby TrueHD playback is unsupported.");
            return;
        }
        if (! raw && ! isMov && ! name.starts_with ("matroska") && name != "wav")
            throw std::runtime_error ("Unsupported compressed audio container.");
        const auto* par = context->streams[track]->codecpar;
        if (av_packet_side_data_get (par->coded_side_data, par->nb_coded_side_data, AV_PKT_DATA_ENCRYPTION_INIT_INFO))
            throw std::runtime_error ("Encrypted audio programme.");
        const auto& source = *context->streams[track];
        if (indexed && (av_cmp_q (source.time_base, sourceTimeBase) != 0
            || (isMov && (source.start_time != sourceStart || source.duration != sourceDuration))))
            throw std::runtime_error ("The container presentation clock changed during playback.");
        sourceTimeBase = source.time_base;
        sourceStart = source.start_time;
        sourceDuration = source.duration;
        packet = av_packet_alloc();
        if (! packet) throw std::bad_alloc();
        if (! indexed)
        {
            hash = av_sha_alloc();
            if (! hash) throw std::bad_alloc();
            checkAv (av_sha_init (hash, 256), "Initialize audio programme hash");
        }
        nextOffset = cursor = 0;
    }
};

Input::Input (juce::InputStream& stream, std::function<bool()> cancelled)
    : impl (std::make_unique<Impl> (stream, std::move (cancelled)))
{ impl->open(); }
Input::~Input() = default;
bool Input::supportedCodec() const { return impl->track >= 0; }
bool Input::mov() const { return impl->isMov; }
juce::String Input::codecName() const
{ return impl->context->streams[impl->track]->codecpar->codec_id == AV_CODEC_ID_AC3 ? "AC-3" : "E-AC-3"; }
void Input::checkCancellation() const
{
    if (impl->cancelled && impl->cancelled()) throw std::runtime_error ("Audio preparation cancelled.");
}
void Input::rewind() { impl->open(); }
juce::String Input::programme() const { return impl->programme; }
Packet Input::next()
{
    auto& s = *impl;
    auto& stream = *s.context->streams[s.track];
    for (;;)
    {
        checkCancellation();
        av_packet_unref (s.packet);
        const auto result = av_read_frame (s.context, s.packet);
        if (result == AVERROR_EOF)
        {
            checkAv (s.io->error, "Read audio stream");
            if (s.indexed && s.cursor != s.index.size()) throw std::runtime_error ("Audio source ended before its indexed packets.");
            if (s.isMov)
            {
                const auto length = s.stream.getTotalLength();
                for (int i = 0; i < avformat_index_get_entries_count (&stream); ++i)
                {
                    const auto* entry = avformat_index_get_entry (&stream, i);
                    if (entry->pos < 0 || entry->pos > length || entry->size > length - entry->pos)
                        throw std::runtime_error ("Truncated MOV audio sample.");
                }
            }
            return {};
        }
        checkAv (result, "Read compressed packet");
        const auto& p = *s.packet;
        if (p.stream_index != s.track || p.size == 0) continue;
        if ((p.flags & AV_PKT_FLAG_CORRUPT) || av_packet_get_side_data (&p, AV_PKT_DATA_ENCRYPTION_INFO, nullptr))
            throw std::runtime_error ("Corrupt or encrypted audio packet.");
        if ((s.raw || s.isMov) && p.pos < 0) throw std::runtime_error ("Missing compressed audio byte position.");
        const auto offset = s.raw || s.isMov ? static_cast<uint64_t> (p.pos) : s.nextOffset;
        s.nextOffset += static_cast<unsigned> (p.size);
        size_t sideSize = 0;
        const auto* side = av_packet_get_side_data (&p, AV_PKT_DATA_SKIP_SAMPLES, &sideSize);
        if (side && sideSize < 10) throw std::runtime_error ("Truncated packet trim metadata.");
        const PacketIdentity identity { offset, p.pos, s.isMatroska ? blockPaddingNs (p) : 0,
            p.size, p.pts, p.dts, p.duration,
            side ? AV_RL32 (side) : 0, side ? AV_RL32 (side + 4) : 0, (p.flags & AV_PKT_FLAG_DISCARD) != 0,
            juce::SHA256 (p.data, static_cast<size_t> (p.size)) };
        if (! s.indexed)
        {
            av_sha_update (s.hash, p.data, static_cast<size_t> (p.size));
            s.index.push_back ({ identity, {}, 0 });
        }
        if (s.cursor >= s.index.size() || ! (s.index[s.cursor] == identity))
            throw std::runtime_error ("Indexed audio representation changed during playback.");
        const auto& row = s.index[s.cursor++];
        const auto time = [&stream] (int64_t ticks) -> ooa_time
        { return { ticks, { stream.time_base.num, stream.time_base.den }, ticks != AV_NOPTS_VALUE, 0 }; };
        return { { p.data, static_cast<size_t> (p.size) }, offset, s.indexed ? row.anchor : std::nullopt,
                 time (p.pts), time (p.dts) };
    }
}

// The inspect decoder reports the source offset of every primary time group. Match its
// syncword to the owning demuxed packet, including WAVE reads split through a frame.
void Input::record (const ooa_frame_info& info)
{
    auto& rows = impl->index;
    // MOV supplies one complete access unit per sample, even when edits revisit file offsets.
    const auto first = impl->isMov ? rows.end()
        : std::upper_bound (rows.begin(), rows.end(), info.source_byte_offset,
            [] (uint64_t pos, const auto& row) { return pos < row.offset; });
    if (first == rows.begin()) throw std::runtime_error ("Decoded time group precedes the first audio packet.");
    auto& row = *std::prev (first);
    const auto relative = info.source_byte_offset - row.offset;
    if (relative >= static_cast<unsigned> (row.bytes)) throw std::runtime_error ("Decoded time group has no owning packet.");
    if (! row.anchor) row.anchor = relative;
    row.frames += info.sample_count;
}
int64_t Input::finishIndex (unsigned rate)
{
    if (rate == 0) throw std::runtime_error ("Audio sample rate is unavailable.");
    auto& s = *impl;
    const auto& stream = *s.context->streams[s.track];
    int64_t next = 0, valid = 0;
    uint64_t skip = 0;
    size_t blockEnd = 0;
    int64_t blockFrames = 0, blockOffset = 0, blockTrim = 0;
    for (size_t i = 0; i < s.index.size(); ++i)
    {
        auto& row = s.index[i];
        if (s.isMatroska && i == blockEnd)
        {
            blockEnd = i;
            blockFrames = blockOffset = 0;
            // All laces of a Block share the demuxer's original file position.
            do
            {
                const auto& lace = s.index[blockEnd];
                blockFrames += lace.frames;
                ++blockEnd;
            }
            while (blockEnd < s.index.size() && s.index[blockEnd].filePosition == row.filePosition);
            blockTrim = av_rescale_rnd (row.blockPadding, rate, 1000000000, AV_ROUND_NEAR_INF);
            if (blockTrim < -blockFrames || blockTrim > blockFrames)
                throw std::runtime_error ("Matroska DiscardPadding exceeds its Block sample span.");
        }
        if (! s.raw && ! row.anchor && (row.pts != AV_NOPTS_VALUE || row.dts != AV_NOPTS_VALUE || row.skip || row.discardPadding))
            throw std::runtime_error ("Timed audio packet has no primary frame start.");
        if (s.raw) row.anchor.reset();
        // FFmpeg 9.0.2 MOV reports leading skip in media ticks; other demuxers
        // and trailing discard use PCM samples.
        const auto leading = s.isMov
            ? static_cast<uint64_t> (av_rescale_q_rnd (row.skip, stream.time_base,
                                                      { 1, static_cast<int> (rate) }, AV_ROUND_UP))
            : row.skip;
        skip = std::max (skip, leading);
        int64_t begin = std::min<int64_t> (row.frames, static_cast<int64_t> (skip));
        skip -= static_cast<uint64_t> (begin);
        if (row.discardPadding > row.frames) throw std::runtime_error ("Packet discard exceeds its sample span.");
        auto end = row.frames - row.discardPadding;
        if (s.isMatroska)
        {
            // CodecDelay advances on its own clock; intersect it with the Block range.
            begin = std::max (begin, std::clamp (-blockTrim - blockOffset, int64_t { 0 }, row.frames));
            blockOffset += row.frames;
            end = std::min (end, row.frames - std::clamp (blockTrim - (blockFrames - blockOffset), int64_t { 0 }, row.frames));
        }
        if (s.isMov)
        {
            const auto bound = [&] (int64_t ticks) -> int64_t
            {
                if (ticks <= 0) return 0;
                if (av_compare_ts (ticks, stream.time_base, row.frames, { 1, static_cast<int> (rate) }) >= 0) return row.frames;
                return av_rescale_q_rnd (ticks, stream.time_base, { 1, static_cast<int> (rate) }, AV_ROUND_UP);
            };
            if (row.duration > 0) end = std::min (end, bound (row.duration));
            if (stream.start_time != AV_NOPTS_VALUE && row.pts != AV_NOPTS_VALUE)
            {
                const auto start = av_sat_sub64 (stream.start_time, row.pts);
                begin = std::max (begin, bound (start));
                if (stream.duration > 0) end = std::min (end, bound (av_sat_add64 (start, stream.duration)));
            }
        }
        if (row.frames > INT64_MAX - next) throw std::runtime_error ("Audio timeline exceeds the supported duration.");
        if (! row.discard && begin < end)
        {
            if (! s.cuts.empty() && s.cuts.back().last == next + begin) s.cuts.back().last = next + end;
            else s.cuts.push_back ({ next + begin, next + end });
            valid += end - begin;
        }
        next += row.frames;
    }
    // The packet payload, source timestamps and presentation cuts identify the programme
    // across independent cache leases, including servers that only return a weak ETag.
    const auto add = [&] (int64_t value)
    {
        uint8_t bytes[8];
        AV_WL64 (bytes, static_cast<uint64_t> (value));
        av_sha_update (s.hash, bytes, sizeof (bytes));
    };
    add (stream.time_base.num);
    add (stream.time_base.den);
    for (const auto& row : s.index) { add (row.bytes); add (row.pts); add (row.dts); }
    for (auto range : s.cuts) { add (range.first); add (range.last); }
    uint8_t digest[32];
    av_sha_final (s.hash, digest);
    s.programme = juce::String::toHexString (digest, sizeof (digest), 0);
    s.indexed = true;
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
