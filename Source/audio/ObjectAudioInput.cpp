#include "audio/ObjectAudioInput.h"
#include <juce_cryptography/juce_cryptography.h>

extern "C" {
#include <libavcodec/codec.h>
#include <libavformat/avformat.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/sha.h>
}

#include <charconv>
#include <stdexcept>
#include <string_view>
#include <utility>
#if JUCE_MAC
 #include <sys/stat.h>
#endif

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

juce::String trackTag (const AVStream& source, const char* key)
{
    if (const auto* entry = av_dict_get (source.metadata, key, nullptr, 0))
        return juce::String::fromUTF8 (entry->value).trim();
    return {};
}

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

struct MovieClock
{
    int64_t origin, ticks, samples;
    int64_t end = 0, expected = 0;
    bool locating = false;

    bool accepts (const PacketIdentity& row) const
    {
        return row.pts >= origin && (row.pts - origin) % ticks == 0
            && (row.duration == 0 || row.duration == ticks)
            && ! row.skip && ! row.discardPadding && ! row.blockPadding && ! row.discard;
    }
};
}

const char* audioTrackCodec (const AVStream& source)
{
    if (source.codecpar->codec_type != AVMEDIA_TYPE_AUDIO) return nullptr;
    const auto codec = source.codecpar->codec_id;
    if (codec == AV_CODEC_ID_AC3) return "AC-3";
    if (codec == AV_CODEC_ID_EAC3) return "E-AC-3";
    if (codec == AV_CODEC_ID_TRUEHD) return "TrueHD";
    return nullptr;
}

bool preferAudioTrack (const AVStream& candidate, const AVStream* current)
{
    const auto priority = [] (const AVStream& source)
    {
        return std::pair { source.codecpar->codec_id != AV_CODEC_ID_TRUEHD,
                           (source.disposition & AV_DISPOSITION_DEFAULT) != 0 };
    };
    return ! current || priority (candidate) > priority (*current);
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
    std::vector<AudioTrack> tracks;
    AVCodecID codec = AV_CODEC_ID_NONE;
    int track = -1, video = -1;
    juce::File file;
    juce::String version;
    std::optional<MovieClock> movie;
    AVRational sourceTimeBase {};
    int64_t sourceStart = 0, sourceDuration = 0;
    bool raw = false, isMov = false, isMatroska = false, indexed = false;
    size_t cursor = 0;
    uint64_t nextOffset = 0;
    std::vector<Entry> index;
    std::vector<Interval> cuts;
    Impl (juce::InputStream& s, std::function<bool()> cancel, const juce::File* local)
        : stream (s), cancelled (std::move (cancel)), file (local ? *local : juce::File {}) {}
    ~Impl() { close(); av_freep (&hash); }
    void close()
    {
        av_packet_free (&packet);
        avformat_close_input (&context);
        if (io) av_freep (&io->buffer);
        avio_context_free (&io);
    }
    void checkFile() const
    {
        if (version != fileVersion (file))
            throw std::runtime_error ("The movie changed during audio playback.");
    }
    bool seekMovie (int64_t pts)
    {
        // MOV has a per-track sample table. Matroska Cues normally index
        // video, so seeking on the audio track could scan the entire file.
        const auto reference = isMov || video < 0 ? track : video;
        const auto ts = av_rescale_q (pts, sourceTimeBase, context->streams[reference]->time_base);
        return av_seek_frame (context, reference, ts, AVSEEK_FLAG_BACKWARD) >= 0;
    }
    void finishIdentity()
    {
        uint8_t digest[32];
        av_sha_final (hash, digest);
        programme = juce::String::toHexString (digest, sizeof (digest), 0);
        indexed = true;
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
    const char* unavailableReason (const AVCodecParameters& par) const
    {
        if (av_packet_side_data_get (par.coded_side_data, par.nb_coded_side_data, AV_PKT_DATA_ENCRYPTION_INIT_INFO))
            return "Encrypted audio programme.";
        if (par.codec_id == AV_CODEC_ID_TRUEHD)
        {
            if (! isMatroska || file == juce::File {}) return "TrueHD playback requires a local Matroska file.";
            if (! avcodec_find_decoder (AV_CODEC_ID_TRUEHD)) return "This build lacks the FFmpeg TrueHD decoder.";
        }
        return nullptr;
    }
    void selectTrack (int requested)
    {
        const AVStream* selected = nullptr;
        const char* failure = nullptr;
        video = -1;
        for (unsigned i = 0; i < context->nb_streams; ++i)
        {
            const auto& source = *context->streams[i];
            const auto& par = *source.codecpar;
            const bool isDefault = (source.disposition & AV_DISPOSITION_DEFAULT) != 0;
            if (par.codec_type == AVMEDIA_TYPE_VIDEO && (video < 0 || isDefault)
                && ! (source.disposition & (AV_DISPOSITION_ATTACHED_PIC
                    | AV_DISPOSITION_TIMED_THUMBNAILS | AV_DISPOSITION_STILL_IMAGE)))
                video = source.index;

            const auto* label = audioTrackCodec (source);
            if (! label) continue;
            if (const auto* reason = unavailableReason (par))
            {
                if (requested == -1 || requested == source.index) failure = reason;
                continue;
            }
            if (track < 0)
                tracks.push_back ({ source.index, label, trackTag (source, "language"), trackTag (source, "title"),
                                    par.ch_layout.nb_channels, isDefault });
            if (requested == source.index || (requested == -1 && preferAudioTrack (source, selected)))
                selected = &source;
        }
        if (! selected)
        {
            if (failure) throw std::runtime_error (failure);
            if (requested != -1) throw std::runtime_error ("The selected audio track is unavailable.");
            return;
        }
        if (track >= 0 && selected->codecpar->codec_id != codec)
            throw std::runtime_error ("The audio track codec changed during playback.");
        track = selected->index;
        codec = selected->codecpar->codec_id;
    }
    void open (int requested)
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
            if (requested != -1) checkAv (result, "Open selected audio track");
            return;
        }
        checkAv (result, "Probe compressed input");
        const std::string_view name (context->iformat->name);
        raw = name == "ac3" || name == "eac3";
        isMov = name.starts_with ("mov,");
        isMatroska = name.starts_with ("matroska");
        if (isMatroska && av_dict_get (options.values, "ooa_export_block_padding", nullptr, 0))
            throw std::runtime_error ("The FFmpeg build lacks Matroska Block padding support.");
        selectTrack (requested);
        if (track < 0) return;
        if (! raw && ! isMov && ! isMatroska && name != "wav")
            throw std::runtime_error ("Unsupported compressed audio container.");
        const auto& source = *context->streams[track];
        if (indexed && (av_cmp_q (source.time_base, sourceTimeBase) != 0
            || (isMov && (source.start_time != sourceStart || source.duration != sourceDuration))))
            throw std::runtime_error ("The container presentation clock changed during playback.");
        sourceTimeBase = source.time_base;
        sourceStart = source.start_time;
        sourceDuration = source.duration;
        packet = av_packet_alloc();
        if (! packet) throw std::bad_alloc();
        if (codec == AV_CODEC_ID_TRUEHD)
        {
            if (! indexed)
            {
                version = fileVersion (file);
                const auto identity = version + ":" + juce::String (track);
                programme = juce::SHA256 (identity.toRawUTF8(), identity.getNumBytesAsUTF8()).toHexString();
                indexed = true;
            }
            return;
        }
        if (! indexed)
        {
            if ((isMatroska || isMov) && video >= 0 && file != juce::File {}) version = fileVersion (file);
            index.clear();
            if (! hash) hash = av_sha_alloc();
            if (! hash) throw std::bad_alloc();
            checkAv (av_sha_init (hash, 256), "Initialize audio programme hash");
        }
        nextOffset = cursor = 0;
    }
};

Input::Input (juce::InputStream& stream, std::function<bool()> cancelled, const juce::File* file, int requested)
    : impl (std::make_unique<Impl> (stream, std::move (cancelled), file))
{ impl->open (requested); }
Input::~Input() = default;
bool Input::supportedCodec() const { return impl->track >= 0; }
const std::vector<AudioTrack>& Input::tracks() const { return impl->tracks; }
int Input::selectedTrack() const { return impl->track; }
bool Input::hasVideo() const { return impl->video >= 0; }
bool Input::mov() const { return impl->isMov; }
bool Input::trueHD() const { return impl->codec == AV_CODEC_ID_TRUEHD; }
AVRational Input::timeBase() const { return impl->sourceTimeBase; }
int64_t Input::durationTicks() const
{
    return impl->context->duration > 0 ? av_rescale_q (impl->context->duration, AV_TIME_BASE_Q, timeBase()) : 0;
}
void Input::checkFile() const { impl->checkFile(); }
bool Input::seekToPTS (int64_t pts)
{
    checkCancellation();
    return impl->seekMovie (pts);
}
juce::String Input::codecName() const
{
    return supportedCodec() ? audioTrackCodec (*impl->context->streams[impl->track]) : "";
}
void Input::checkCancellation() const
{
    if (impl->cancelled && impl->cancelled()) throw std::runtime_error ("Audio preparation cancelled.");
}
void Input::rewind()
{
    checkCancellation();
    // Reopen the resolved index even when the original choice was automatic.
    impl->open (impl->track);
}
juce::String Input::programme() const { return impl->programme; }
const AVPacket* Input::nextPacket()
{
    auto& s = *impl;
    auto& stream = *s.context->streams[s.track];
    if (s.movie) s.checkFile();
    for (;;)
    {
        checkCancellation();
        av_packet_unref (s.packet);
        const auto result = av_read_frame (s.context, s.packet);
        if (result == AVERROR_EOF)
        {
            checkAv (s.io->error, "Read audio stream");
            if (s.movie ? s.movie->expected != s.movie->end : s.indexed && s.cursor != s.index.size())
                throw std::runtime_error ("Audio source ended before its indexed packets.");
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
        if (trueHD() && (blockPaddingNs (p) || (p.flags & AV_PKT_FLAG_DISCARD)
                         || av_packet_get_side_data (&p, AV_PKT_DATA_SKIP_SAMPLES, nullptr)))
            throw std::runtime_error ("TrueHD playback requires an untrimmed Matroska track.");
        return &p;
    }
}

Packet Input::next()
{
    auto& s = *impl;
    auto& stream = *s.context->streams[s.track];
    while (const auto* packet = nextPacket())
    {
        const auto& p = *packet;
        if ((s.raw || s.isMov) && p.pos < 0) throw std::runtime_error ("Missing compressed audio byte position.");
        const auto offset = s.raw || s.isMov ? static_cast<uint64_t> (p.pos) : s.nextOffset;
        s.nextOffset += static_cast<unsigned> (p.size);
        size_t sideSize = 0;
        const auto* side = av_packet_get_side_data (&p, AV_PKT_DATA_SKIP_SAMPLES, &sideSize);
        if (side && sideSize < 10) throw std::runtime_error ("Truncated packet trim metadata.");
        const auto time = [&stream] (int64_t ticks) -> ooa_time
        { return { ticks, { stream.time_base.num, stream.time_base.den }, ticks != AV_NOPTS_VALUE, 0 }; };
        PacketIdentity identity { offset, p.pos, s.isMatroska ? blockPaddingNs (p) : 0,
            p.size, p.pts, p.dts, p.duration,
            side ? AV_RL32 (side) : 0, side ? AV_RL32 (side + 4) : 0, (p.flags & AV_PKT_FLAG_DISCARD) != 0, {} };
        if (s.movie)
        {
            auto& clock = *s.movie;
            if (clock.locating && p.pts != AV_NOPTS_VALUE && p.pts < clock.expected) continue;
            if (! clock.accepts (identity) || p.pts != clock.expected || p.pts >= clock.end)
                throw std::runtime_error ("Movie audio no longer follows its presentation clock.");
            clock.locating = false;
            clock.expected += clock.ticks;
            return { { p.data, static_cast<size_t> (p.size) }, offset, 0, time (p.pts), time (p.dts) };
        }
        identity.digest = juce::SHA256 (p.data, static_cast<size_t> (p.size));
        if (! s.indexed)
        {
            av_sha_update (s.hash, p.data, static_cast<size_t> (p.size));
            s.index.push_back ({ identity, {}, 0 });
        }
        if (s.cursor >= s.index.size() || ! (s.index[s.cursor] == identity))
            throw std::runtime_error ("Indexed audio representation changed during playback.");
        const auto& row = s.index[s.cursor++];
        return { { p.data, static_cast<size_t> (p.size) }, offset, s.indexed ? row.anchor : std::nullopt,
                 time (p.pts), time (p.dts) };
    }
    return {};
}

bool Input::canProbeMovie() const
{
    const auto& s = *impl;
    return s.version.isNotEmpty() && (s.isMov ? s.sourceDuration > 0 : s.context->duration > 0);
}

int64_t Input::finishMovie (unsigned rate, const ooa_api_v1& api)
{
#if OOA_ABI_MINOR >= 2
    auto& s = *impl;
    const auto& first = s.index.front();
    if (first.pts < 0 || first.frames <= 0 || ! rate) return 0;
    const AVRational samples { 1, static_cast<int> (rate) };
    const auto ticks = av_rescale_q (first.frames, samples, s.sourceTimeBase);
    if (ticks <= 0 || av_compare_ts (ticks, s.sourceTimeBase, first.frames, samples) != 0) return 0;
    MovieClock clock { first.pts, ticks, first.frames };
    int64_t expected = first.pts;
    for (const auto& row : s.index)
    {
        // The byte-stream decoder may already have requested the next packet.
        if (! clock.accepts (row) || row.pts != expected
            || (row.frames && (row.anchor != 0 || row.frames != clock.samples))) return 0;
        expected = av_sat_add64 (expected, ticks);
    }

    if (s.isMov && clock.origin != s.sourceStart) return 0;
    const auto end = s.isMov ? av_sat_add64 (s.sourceStart, s.sourceDuration)
                             : av_rescale_q (s.context->duration, AV_TIME_BASE_Q, s.sourceTimeBase);
    const auto second = av_rescale_q (1, { 1, 1 }, s.sourceTimeBase);
    if (end <= clock.origin || end - clock.origin <= second) return 0;
    // Credits and slates can extend past the audio track. Back up until the
    // demuxer can deliver at least the last access unit.
    auto lead = second;
    if (! s.seekMovie (end - lead)) return 0;
    for (;;)
    {
        auto packet = next();
        if (packet.bytes.empty())
        {
            if (clock.end) break;
            lead = av_sat_add64 (lead, lead);
            if (lead >= end - clock.origin || ! s.seekMovie (end - lead)) return 0;
            continue;
        }
        const auto& row = s.index.back();
        if (! clock.accepts (row) || (clock.end && row.pts != clock.end) || row.pts > INT64_MAX - ticks)
            return 0;
        ooa_probe_input probe {};
        probe.struct_size = sizeof (probe);
        probe.bytes = packet.bytes.data();
        probe.byte_count = packet.bytes.size();
        probe.at_end = 1;
        ooa_access_unit_info unit {};
        unit.struct_size = sizeof (unit);
        if (api.access_unit_probe (&probe, &unit) != OOA_OK || unit.byte_count != probe.byte_count
            || unit.sample_rate != rate || unit.sample_count != clock.samples) return 0;
        clock.end = row.pts + ticks;
    }
    if (clock.end <= expected || (s.isMov && clock.end != end)) return 0;
    const auto packets = (clock.end - clock.origin) / ticks;
    if (packets > INT64_MAX / clock.samples) return 0;

    // The local version binds the untouched middle of the file. The digest
    // already includes the packets probed at both ends of this presentation.
    s.checkFile();
    const auto identity = s.version + ":" + juce::String (s.track) + ":" + juce::String (clock.origin)
                        + ":" + juce::String (clock.end) + ":" + juce::String (ticks);
    av_sha_update (s.hash, reinterpret_cast<const uint8_t*> (identity.toRawUTF8()), identity.getNumBytesAsUTF8());
    s.finishIdentity();
    s.movie = clock;
    s.index.clear();
    s.cuts.push_back ({ 0, packets * clock.samples });
    return packets * clock.samples;
#else
    juce::ignoreUnused (rate, api);
    return 0;
#endif
}

bool Input::canSeek() const { return impl->movie.has_value(); }

int64_t Input::seek (int64_t target)
{
    auto& s = *impl;
    if (! s.movie) { rewind(); return 0; }
    checkCancellation();
    s.checkFile();
    auto& clock = *s.movie;
    const auto packet = target / clock.samples;
    clock.expected = clock.origin + packet * clock.ticks;
    clock.locating = packet > 0;
    // Seek before the required packet. A cue can fall inside a laced Block,
    // in which case FFmpeg starts with the following Block.
    const auto lead = s.isMatroska ? av_rescale_q (1, { 1, 2 }, s.sourceTimeBase) : 0;
    if (clock.expected - clock.origin <= lead) rewind();
    else
    {
        if (! s.seekMovie (clock.expected - lead))
            throw std::runtime_error ("Cannot seek to the requested movie audio position.");
        s.nextOffset = 0;
    }
    return packet * clock.samples;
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
    add (s.track);
    add (stream.time_base.num);
    add (stream.time_base.den);
    for (const auto& row : s.index) { add (row.bytes); add (row.pts); add (row.dts); }
    for (auto range : s.cuts) { add (range.first); add (range.last); }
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
