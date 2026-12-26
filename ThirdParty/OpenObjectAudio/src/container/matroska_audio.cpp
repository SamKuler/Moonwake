// SPDX-License-Identifier: Apache-2.0
#include "matroska_audio.hpp"
#include "sample_time.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <string_view>
#include <utility>

namespace ooa::container {
namespace {
namespace mkv = matroska;
using std::uint64_t;

[[noreturn]] void fail(uint64_t offset, const char* message, Status status = Status::invalid_data) {
    throw Result{status, offset, std::string("Matroska ") + message};
}

struct Element {
    std::uint32_t id{};
    uint64_t begin{}, end{};
    bool unknown{};
};

// The index stores only file ranges. Cache adjacent headers, skipping large
// media payloads and unrelated elements without materialising them.
class EbmlReader {
    uint64_t size_;
    const ReadAt& read_;
    std::array<std::uint8_t, 8192> buffer_;
    uint64_t begin_{}, end_{};

public:
    EbmlReader(uint64_t size, const ReadAt& read) : size_(size), read_(read) {}

    std::uint8_t byte(uint64_t& pos, uint64_t end) {
        if (pos >= end) fail(pos, "short field");
        if (pos < begin_ || pos >= end_) {
            const auto count = static_cast<std::size_t>(std::min<uint64_t>(buffer_.size(), size_ - pos));
            if (!read_(pos, std::span(buffer_).first(count))) fail(pos, "read failed", Status::read_error);
            begin_ = pos;
            end_ = pos + count;
        }
        return buffer_[pos++ - begin_];
    }

    mkv::Vint vint(uint64_t& pos, uint64_t end, bool id = false) {
        const auto n = mkv::read_vint([&] { return byte(pos, end); }, id);
        if (!n) fail(pos - 1, "invalid VINT");
        return *n;
    }

    Element take(uint64_t& pos, uint64_t end) {
        const auto start = pos;
        const auto tag = vint(pos, end, true);
        // RFC 9559 §27.1: IDs use the shortest valid width. An all-ones
        // payload is reserved, so 0x407f is the first two-octet ID.
        const auto marker = std::uint32_t{1} << tag.bits;
        const auto id = static_cast<std::uint32_t>(tag.value);
        if (id == 2 * marker - 1 || id - marker < (marker >> 7) - 1)
            fail(start, "invalid element ID");
        const auto size = vint(pos, end);
        const auto body = pos;
        if (size.all_ones()) {
            if (id != mkv::segment && id != mkv::cluster) fail(start, "unknown element size");
            pos = end;
        } else {
            if (size.value > end - pos) fail(start, "element exceeds parent");
            pos += size.value;
        }
        return {id, body, pos, size.all_ones()};
    }

    uint64_t number(Element e, bool sign = false) {
        const auto width = e.end - e.begin;
        if (width > 8) fail(e.begin, "oversized integer");
        return mkv::integer(static_cast<unsigned>(width), [&] { return byte(e.begin, e.end); }, sign);
    }

    double real(Element e, double fallback = 0) {
        switch (e.end - e.begin) {
        case 0: return fallback;
        case 4: return std::bit_cast<float>(static_cast<std::uint32_t>(number(e)));
        case 8: return std::bit_cast<double>(number(e));
        default: fail(e.begin, "invalid float width");
        }
    }

    bool flag(Element e) {
        if (e.begin == e.end) return true; // FlagDefault and FlagLacing default to 1
        const auto value = number(e);
        if (value > 1) fail(e.begin, "invalid track flag");
        return value != 0;
    }

    // An unusable optional label leaves the track accessible. Mandatory
    // identifiers are checked for an empty result by their callers.
    std::string text(Element e) {
        if (e.end - e.begin > 4096) return {};
        std::string value;
        while (e.begin < e.end) value += static_cast<char>(byte(e.begin, e.end));
        while (!value.empty() && value.back() == 0) value.pop_back();
        if (e.id == 0x536e) { // Name is UTF-8, the remaining fields are EBML Strings.
            if (!valid_utf8(value)) return {};
        } else if (!std::ranges::all_of(value, [](char c) { return c >= 0x20 && c <= 0x7e; })) return {};
        return value;
    }

    // Read single-occurrence fields only. Repeated Void, ReferenceBlock and
    // extension elements do not grow the directory.
    std::map<std::uint32_t, Element> fields(Element parent, std::initializer_list<std::uint32_t> ids) {
        std::map<std::uint32_t, Element> out;
        while (parent.begin < parent.end) {
            const auto e = take(parent.begin, parent.end);
            if (std::ranges::find(ids, e.id) != ids.end() && !out.emplace(e.id, e).second)
                fail(e.begin, "duplicate field");
        }
        return out;
    }
};

Codec codec(std::string_view id) {
    if (id == "A_AC3" || id == "A_AC3/BSID9" || id == "A_AC3/BSID10") return Codec::ac3;
    if (id == "A_EAC3") return Codec::eac3;
    if (id == "A_TRUEHD") return Codec::truehd;
    if (id == "A_DTS" || id == "A_DTS/EXPRESS" || id == "A_DTS/LOSSLESS") return Codec::dts;
    return Codec::unknown;
}

// CodecID mappings for the directory only. Extraction is governed by Codec.
std::string directory_codec(std::string_view id, unsigned bits) {
    if (id == "A_PCM/INT/LIT" || id == "A_PCM/INT/BIG" || id == "A_PCM/FLOAT/IEEE")
        return bits < 8 ? std::string{} : pcm_codec_name(bits, id == "A_PCM/FLOAT/IEEE", id == "A_PCM/INT/BIG");
    if (id == "A_AAC" || id.starts_with("A_AAC/")) return "aac";
    static constexpr std::pair<std::string_view, const char*> names[] = {
        {"A_ALAC", "alac"}, {"A_FLAC", "flac"}, {"A_MLP", "mlp"}, {"A_OPUS", "opus"},
        {"A_MPEG/L1", "mp1"}, {"A_MPEG/L2", "mp2"}, {"A_MPEG/L3", "mp3"}, {"A_VORBIS", "vorbis"},
        {"V_AV1", "av1"}, {"V_VP8", "vp8"}, {"V_VP9", "vp9"}, {"V_MPEG2", "mpeg2video"},
        {"V_MPEG4/ISO/AVC", "h264"}, {"V_MPEGH/ISO/HEVC", "hevc"}, {"V_MPEGI/ISO/VVC", "vvc"},
        {"S_TEXT/UTF8", "subrip"}, {"S_TEXT/ASS", "ass"}, {"S_TEXT/SSA", "ass"},
        {"S_TEXT/WEBVTT", "webvtt"}, {"S_HDMV/PGS", "hdmv_pgs_subtitle"}, {"S_VOBSUB", "dvd_subtitle"}
    };
    for (const auto& [entry, name] : names)
        if (entry == id) return name;
    return {};
}

struct Stream {
    std::optional<std::size_t> audio;
    bool lacing{true};
};

class Index {
    EbmlReader io_;
    AudioFile file_;
    std::map<uint64_t, Stream> streams_;
    std::int64_t scale_{1'000'000};
    static constexpr std::size_t packet_limit = 1u << 24;
    std::size_t packets_{};

    // Only a single header stripping transform (ContentCompAlgo 3) has a
    // byte-for-byte stored suffix for each frame. The shared prefix and
    // each suffix have separate physical extents in the same file.
    bool header_stripping(Element encodings, AudioTrack& track) {
        Element transform;
        uint64_t count{};
        while (encodings.begin < encodings.end) {
            const auto e = io_.take(encodings.begin, encodings.end);
            if (e.id != 0x6240) continue;
            ++count;
            auto f = io_.fields(e, {0x5031, 0x5032, 0x5033, 0x5034, 0x5035});
            const auto type = io_.number(f[0x5033]);
            if (type == 1 || f.contains(0x5035)) track.encrypted = true;
            const auto scope = f[0x5032];
            if (!type && !io_.number(f[0x5031]) && (scope.begin == scope.end || io_.number(scope) == 1))
                transform = f[0x5034];
        }
        if (count != 1 || !transform.id || track.encrypted) return false;
        auto compression = io_.fields(transform, {0x4254, 0x4255});
        if (io_.number(compression[0x4254]) != 3) return false;
        auto prefix = compression[0x4255];
        if (prefix.begin == prefix.end || prefix.end - prefix.begin > mkv::prefix_byte_limit) return false;
        track.packet_prefix_offset = prefix.begin;
        while (prefix.begin < prefix.end) track.packet_prefix.push_back(io_.byte(prefix.begin, prefix.end));
        return true;
    }

    void read_tracks(Element table) {
        for (auto pos = table.begin; pos < table.end;) {
            const auto entry = io_.take(pos, table.end);
            if (entry.id != 0xae) continue;
            if (file_.track_count >= 1024) fail(entry.begin, "track limit exceeded", Status::unsupported);
            auto f = io_.fields(entry, {0xd7, 0x83, 0x86, 0x88, 0x9c, 0xe1, 0x56aa, 0x536e, 0x22b59c,
                                        0x22b59d, 0x23314f, 0x23e383, 0x6d80, 0x63a2, 0xe2});
            const auto number = io_.number(f[0xd7]);
            const auto type = io_.number(f[0x83]);
            const auto id = io_.text(f[0x86]);
            if (!number || number >= (uint64_t{1} << 56) || !type || id.empty())
                fail(entry.begin, "invalid TrackEntry");
            auto [item, inserted] = streams_.try_emplace(number);
            if (!inserted) fail(entry.begin, "duplicate TrackNumber");
            auto& track = (type == 2 ? file_.tracks : file_.other_tracks).emplace_back();
            track.index = file_.track_count++;
            track.track_id = number;
            track.sample_entry = id;
            track.is_default = io_.flag(f[0x88]);
            track.name = io_.text(f[0x536e]);
            const auto language = f[0x22b59c];
            if (f.contains(0x22b59d)) track.language = io_.text(f[0x22b59d]); // LanguageBCP47 takes priority
            else track.language = language.begin == language.end ? "eng" : io_.text(language);
            if (track.language == "und") track.language.clear();
            track.codec_delay_ns = io_.number(f[0x56aa]);
            if (track.codec_delay_ns > INT64_MAX) fail(entry.begin, "CodecDelay out of range");
            if (f.contains(0x23e383)) {
                // DefaultDuration is per frame in ns. BlockDuration is per Block in track ticks.
                track.default_duration_ns = io_.number(f[0x23e383]);
                if (!track.default_duration_ns || track.default_duration_ns > INT64_MAX)
                    fail(entry.begin, "DefaultDuration out of range");
            }
            const auto track_scale = io_.real(f[0x23314f], 1);
            const bool unsupported_encoding = f.contains(0x6d80) && !header_stripping(f[0x6d80], track);
            if (type != 2) {
                switch (type) {
                case 1: track.media_type = "video"; break;
                case 17: track.media_type = "subtitle"; break;
                case 32: case 33: track.media_type = "data"; break;
                default: track.media_type = "unknown"; break;
                }
                track.codec_name = directory_codec(id, 0);
                continue;
            }

            item->second.audio = file_.tracks.size() - 1;
            item->second.lacing = io_.flag(f[0x9c]);
            track.codec = codec(id);
            track.timescale = 1'000'000'000;
            auto audio = io_.fields(f[0xe1], {0xb5, 0x78b5, 0x9f, 0x6264});
            const auto frequency = io_.real(audio[0xb5], 8000);
            const auto rate = io_.real(audio[0x78b5], frequency);
            const auto channels = audio[0x9f];
            const auto count = channels.begin == channels.end ? 1 : io_.number(channels);
            const auto depth = audio[0x6264];
            const auto bits = io_.number(depth);
            if (depth.id && (!bits || bits > UINT32_MAX)) fail(depth.begin, "invalid BitDepth");
            if (!(frequency > 0 && std::isfinite(frequency)) || !(rate > 0 && rate <= UINT32_MAX) ||
                !count || count > UINT32_MAX || !(track_scale > 0 && std::isfinite(track_scale)))
                fail(entry.begin, "invalid audio parameters");
            track.channels = static_cast<std::uint32_t>(count);
            track.bit_depth = static_cast<std::uint32_t>(bits);
            if (rate == std::trunc(rate)) track.sample_rate = static_cast<std::uint32_t>(rate);

            const auto unsupported = [&](const char* reason) {
                static_cast<Result&>(track) = {Status::unsupported, entry.begin, reason};
            };
            if (track.codec == Codec::unknown) {
                track.codec_name = directory_codec(id, track.bit_depth);
                unsupported("unsupported Matroska audio codec");
            } else if (f.contains(0xe2) || f[0x63a2].begin != f[0x63a2].end)
                unsupported("Matroska track requires plane or codec initialization processing");
            else if (unsupported_encoding)
                unsupported("unsupported Matroska content encoding");
            else if (track_scale != 1 || !track.sample_rate)
                unsupported("unsupported Matroska track clock");
        }
        if (!file_.track_count) fail(table.begin, "no TrackEntry");
    }

    void read_info(Element info) {
        auto f = io_.fields(info, {0x2ad7b1, 0x4489});
        const auto scale = f[0x2ad7b1];
        if (scale.begin != scale.end) {
            const auto value = io_.number(scale);
            if (!value || value > INT64_MAX) fail(scale.begin, "invalid TimestampScale");
            scale_ = static_cast<std::int64_t>(value);
        }
        if (f.contains(0x4489)) {
            const auto duration = io_.real(f[0x4489]);
            if (!(duration > 0 && std::isfinite(duration))) fail(info.begin, "invalid Duration");
        }
    }

    struct Block {
        Element data;
        uint64_t duration{};
        std::int64_t padding{};
        bool sync{true}, extra{};
    };

    Block read_group(Element group) {
        Block block;
        bool duration = false, padding = false;
        for (auto pos = group.begin; pos < group.end;) {
            const auto e = io_.take(pos, group.end);
            switch (e.id) {
            case 0xa1:
                if (block.data.id) fail(e.begin, "duplicate Block");
                block.data = e;
                break;
            case 0x75a2:
                if (padding) fail(e.begin, "duplicate DiscardPadding");
                block.padding = static_cast<std::int64_t>(io_.number(e, true));
                padding = true;
                break;
            case 0x9b:
                if (duration) fail(e.begin, "duplicate BlockDuration");
                block.duration = io_.number(e);
                duration = true;
                break;
            case 0xfb:
                io_.number(e, true); // ReferenceBlock
                block.sync = false;
                break;
            case 0x75a1: // BlockAdditions
            case 0xa4:   // CodecState
            case 0x8e:   // Slices
                block.extra = true;
                break;
            }
        }
        if (!block.data.id) fail(group.begin, "missing Block");
        return block;
    }

    // RFC 9559 §10.3. The final size consumes the residue after *all* lace
    // headers, including any Xiph continuations or signed EBML differences.
    using Sizes = std::array<std::uint32_t, 256>;
    unsigned read_sizes(uint64_t& pos, uint64_t end, unsigned mode, Sizes& sizes) {
        const auto count = mode ? io_.byte(pos, end) + 1u : 1u;
        if (mode && count == 1) fail(pos, "single-frame lace");
        if (mode == 4) {
            const auto length = (end - pos) / count;
            if (!length || length > UINT32_MAX || (end - pos) % count) fail(pos, "invalid fixed-size lace");
            std::fill_n(sizes.begin(), count, static_cast<std::uint32_t>(length));
            return count;
        }
        uint64_t total{};
        for (unsigned i = 0; i + 1 < count; ++i) {
            uint64_t n{};
            if (mode == 2) {
                std::uint8_t part;
                do {
                    part = io_.byte(pos, end);
                    n += part;
                    if (n > UINT32_MAX) fail(pos, "Xiph lace too large");
                } while (part == 255);
            } else {
                const auto raw = io_.vint(pos, end);
                if (!i) n = raw.value;
                else {
                    const auto bias = (std::int64_t{1} << (raw.bits - 1)) - 1;
                    const auto delta = static_cast<std::int64_t>(raw.value) - bias;
                    if (delta <= -std::int64_t{sizes[i - 1]}) fail(pos, "nonpositive EBML lace size");
                    n = static_cast<uint64_t>(sizes[i - 1] + delta);
                }
            }
            if (!n || n > UINT32_MAX) fail(pos, "invalid lace size");
            sizes[i] = static_cast<std::uint32_t>(n);
            total += n;
        }
        if (total >= end - pos || end - pos - total > UINT32_MAX) fail(pos, "invalid final frame size");
        sizes[count - 1] = static_cast<std::uint32_t>(end - pos - total);
        return count;
    }

    void append(AudioTrack& track, const Block& block, uint64_t pos, uint64_t timestamp, bool lacing) {
        const auto [id, begin, end, unknown] = block.data;
        const auto delta = static_cast<std::int16_t>(mkv::integer(2, [&] { return io_.byte(pos, end); }));
        const auto flags = io_.byte(pos, end);
        if (flags & (id == 0xa3 ? 0x70 : 0xf1)) fail(begin, "reserved Block flags");
        if (block.extra || (flags & 8)) fail(begin, "unsupported audio Block features", Status::unsupported);
        if (!lacing && (flags & 6)) fail(begin, "lacing disabled on track");

        // RFC 9559 §11.2. TrackTimestampScale is 1. CodecDelay is already in
        // nanoseconds and is subtracted exactly once from the signed PTS.
        if (timestamp > uint64_t{INT64_MAX} - static_cast<unsigned>(std::max<int>(0, delta)))
            fail(begin, "Block timestamp out of range");
        const auto ticks = static_cast<std::int64_t>(timestamp) + delta;
        const auto ns = time::rescale(ticks, scale_, 1, time::Round::nearest);
        const auto delay = static_cast<std::int64_t>(track.codec_delay_ns);
        const auto scale = static_cast<uint64_t>(scale_);
        if (ns <= INT64_MIN + delay || block.duration > UINT64_MAX / scale)
            fail(begin, "Block clock out of range");

        Sizes sizes;
        const auto count = read_sizes(pos, end, flags & 6, sizes);
        packets_ += count;
        if (packets_ > packet_limit) fail(begin, "packet limit exceeded", Status::unsupported);
        // Validate the complete Block before committing any of its laces.
        for (auto size : std::span(sizes).first(count))
            if (size > mkv::packet_byte_limit - track.packet_prefix.size())
                fail(pos, "audio packet exceeds 64 MiB", Status::unsupported);
        for (unsigned i = 0; i < count; ++i) {
            auto& packet = track.packets.emplace_back();
            packet.offset = pos;
            packet.size = sizes[i];
            packet.block_offset = begin;
            packet.sync = id == 0xa3 ? (flags & 0x80) != 0 : block.sync;
            packet.lace_index = static_cast<std::uint16_t>(i);
            packet.lace_count = static_cast<std::uint16_t>(count);
            // A Block has one time and one crop. Later frames advance by
            // their decoded lengths, which need not be equal (§10.3.5).
            if (!i) {
                packet.pts = ns - delay;
                packet.duration = block.duration * scale;
                packet.discard_padding_ns = block.padding;
            }
            pos += sizes[i];
        }
    }

    void read_block(Element e, uint64_t timestamp) {
        const auto block = e.id == 0xa0 ? read_group(e) : Block{e};
        auto pos = block.data.begin;
        const auto number = io_.vint(pos, block.data.end).value;
        const auto it = streams_.find(number);
        if (it == streams_.end()) fail(block.data.begin, "unknown Block track");
        if (block.data.end - pos < 3) fail(block.data.begin, "short Block");
        const auto& stream = it->second;
        if (!stream.audio) return;
        auto& track = file_.tracks[*stream.audio];
        if (track.status != Status::ok) return;
        try {
            append(track, block, pos, timestamp, stream.lacing);
        } catch (Result& error) {
            // Incremental readers can deliver preceding whole Blocks, then
            // report the failing Block's TrackNumber position. Never resume
            // indexing this track after a discontinuity.
            if (error.status == Status::read_error || packets_ > packet_limit) throw;
            error.error_offset = block.data.begin;
            static_cast<Result&>(track) = std::move(error);
        }
    }

    uint64_t scan_cluster(Element cluster, bool index) {
        // A Timestamp should come first but can follow Blocks. Revisit just
        // that prefix once, after the clock is known, with no pending queue.
        std::optional<uint64_t> timestamp;
        uint64_t pending{};
        for (auto pos = cluster.begin; pos < cluster.end;) {
            const auto start = pos;
            const auto e = io_.take(pos, cluster.end);
            if (mkv::segment_child(e.id)) {
                if (!cluster.unknown) fail(start, "nested Segment child");
                cluster.end = start;
                break;
            }
            if (e.id == mkv::segment || e.id == 0x1a45dfa3) fail(start, "nested document");
            if (!index) continue;
            if (e.id == 0xe7) {
                if (timestamp) fail(start, "duplicate Cluster timestamp");
                timestamp = io_.number(e);
                while (pending && pending < start) {
                    const auto early = io_.take(pending, start);
                    if (early.id == 0xa0 || early.id == 0xa3) read_block(early, *timestamp);
                }
            } else if (e.id == 0xa0 || e.id == 0xa3) {
                if (timestamp) read_block(e, *timestamp);
                else if (!pending) pending = start;
            } else if (e.id == 0xaf || e.id == 0xa1 || e.id == 0x75a2)
                fail(start, "invalid or encrypted Cluster payload");
        }
        if (index && !timestamp) fail(cluster.begin, "missing Cluster timestamp");
        return cluster.end;
    }

    Element document(uint64_t size) {
        if (size < 4) fail(0, "missing EBML header", Status::not_matroska);
        uint64_t pos{};
        std::array<std::uint8_t, 4> prefix;
        for (auto& byte : prefix) byte = io_.byte(pos, size);
        if (!recognizes_matroska(prefix)) fail(0, "missing EBML header", Status::not_matroska);
        pos = 0;
        auto f = io_.fields(io_.take(pos, size), {0x4282, 0x4285, 0x42f7});
        if (!f.contains(0x4282)) fail(0, "missing DocType");
        if (io_.text(f[0x4282]) != "matroska") fail(0, "other EBML document", Status::not_matroska);
        if (io_.number(f[0x4285]) > 4 || io_.number(f[0x42f7]) > 1)
            fail(0, "unsupported document version", Status::unsupported);
        while (pos < size) {
            const auto body = io_.take(pos, size);
            if (body.id == 0xec || body.id == 0xbf) continue;
            if (body.id != mkv::segment) fail(body.begin, "missing Segment");
            if (body.end != size) fail(body.end, "bytes beyond Segment");
            return body;
        }
        fail(pos, "missing Segment");
    }

public:
    Index(uint64_t size, const ReadAt& read) : io_(size, read) {}

    AudioFile parse(uint64_t size) {
        const auto body = document(size);
        bool info = false, tracks = false;
        uint64_t first_cluster = body.end;
        // SeekHead is optional. Find late Info and Tracks by walking Segment
        // children. Known-sized Clusters are skipped in constant time.
        for (auto pos = body.begin; pos < body.end;) {
            const auto start = pos;
            const auto e = io_.take(pos, body.end);
            if (e.id == mkv::tracks) {
                if (tracks) fail(start, "duplicate Tracks");
                read_tracks(e);
                tracks = true;
            } else if (e.id == mkv::info) {
                if (info) fail(start, "duplicate Info");
                read_info(e);
                info = true;
            } else if (e.id == mkv::cluster) {
                first_cluster = std::min(first_cluster, start);
                if (e.unknown) pos = scan_cluster(e, false);
            } else if (e.id == mkv::segment || e.id == 0x1a45dfa3 || e.id == 0xa3 || e.id == 0xa0 ||
                       e.id == 0xa1 || e.id == 0xe7 || e.id == 0x75a2)
                fail(start, "unexpected Segment child");
        }
        if (!tracks || !info) fail(body.begin, "missing Tracks or Info");
        file_.timestamp_scale_ns = static_cast<uint64_t>(scale_);
        for (auto pos = first_cluster; pos < body.end;) {
            const auto e = io_.take(pos, body.end);
            if (e.id == mkv::cluster) pos = scan_cluster(e, true);
        }
        for (auto& track : file_.tracks) {
            if (track.status == Status::ok && track.packets.empty())
                static_cast<Result&>(track) = {Status::invalid_data, body.begin, "empty Matroska audio track"};
        }
        return std::move(file_);
    }
};
} // namespace

AudioFile read_matroska_audio(uint64_t size, const ReadAt& read) {
    try {
        return Index(size, read).parse(size);
    } catch (Result& error) {
        AudioFile file;
        static_cast<Result&>(file) = std::move(error);
        return file;
    }
}
} // namespace ooa::container
