// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ooa::mp4 {

constexpr std::uint32_t code(const char (&s)[5]) {
    return std::uint32_t(std::uint8_t(s[0])) << 24 | std::uint32_t(std::uint8_t(s[1])) << 16 |
           std::uint32_t(std::uint8_t(s[2])) << 8 | std::uint32_t(std::uint8_t(s[3]));
}

enum class Issue { invalid_data, unsupported, encrypted, read_error, not_mp4 };

struct Failure {
    Issue status;
    std::uint64_t offset;
    std::string message;

    template<class Result> void report(Result& result) const {
        using Status = decltype(result.status);
        switch (status) {
        case Issue::invalid_data: result.status = Status::invalid_data; break;
        case Issue::encrypted:
            if constexpr (requires { result.encrypted; }) result.encrypted = true;
            [[fallthrough]];
        case Issue::unsupported: result.status = Status::unsupported; break;
        case Issue::read_error: result.status = Status::read_error; break;
        case Issue::not_mp4: result.status = Status::not_mp4; break;
        }
        result.error_offset = offset;
        result.message = message;
    }
};
[[noreturn]] inline void fail(Issue status, std::uint64_t offset, std::string message) {
    throw Failure{status, offset, std::move(message)};
}
[[noreturn]] inline void invalid(std::uint64_t offset, std::string message) {
    fail(Issue::invalid_data, offset, std::move(message));
}

// Big-endian fields of one box body; `base` is the body's file offset.
class Cursor {
public:
    Cursor(std::span<const std::uint8_t> bytes, std::uint64_t base) : bytes_(bytes), base_(base) {}
    std::uint64_t uint(unsigned n) {
        need(n);
        std::uint64_t value = 0;
        for (unsigned i = 0; i < n; ++i) value = value << 8 | bytes_[at_ + i];
        at_ += n;
        return value;
    }
    std::uint32_t u32() { return static_cast<std::uint32_t>(uint(4)); }
    std::uint64_t u64() { return uint(8); }
    std::int16_t s16() { return static_cast<std::int16_t>(static_cast<std::uint16_t>(uint(2))); }
    void skip(std::size_t n) {
        need(n);
        at_ += n;
    }
    std::span<const std::uint8_t> take(std::size_t n) {
        need(n);
        const auto out = bytes_.subspan(at_, n);
        at_ += n;
        return out;
    }
    std::uint64_t leb128() {
        std::uint64_t value = 0;
        for (unsigned i = 0; i < 8; ++i) {
            const auto byte = static_cast<std::uint8_t>(uint(1));
            value |= std::uint64_t(byte & 0x7f) << (7 * i);
            if (!(byte & 0x80)) return value;
        }
        invalid(offset(), "leb128 longer than 8 bytes");
    }
    std::size_t remaining() const noexcept { return bytes_.size() - at_; }
    std::uint64_t offset() const noexcept { return base_ + at_; }

private:
    void need(std::size_t n) const {
        if (n > bytes_.size() - at_) invalid(offset(), "box field past the end of its box");
    }
    std::span<const std::uint8_t> bytes_;
    std::uint64_t base_;
    std::size_t at_{};
};

struct Box {
    std::uint32_t type{};
    std::span<const std::uint8_t> body;
    std::uint64_t offset{};      // Of the box header.
    std::uint64_t body_offset{}; // Of the body.
    Cursor cursor() const { return {body, body_offset}; }
};

inline std::vector<Box> children(std::span<const std::uint8_t> data, std::uint64_t offset) {
    std::vector<Box> out;
    std::size_t at = 0;
    while (at < data.size()) {
        Cursor c(data.subspan(at), offset + at);
        if (c.remaining() < 8) invalid(offset + at, "truncated box header");
        std::uint64_t size = c.u32();
        const auto type = c.u32();
        std::size_t header = 8;
        if (size == 1) {
            if (c.remaining() < 8) invalid(offset + at, "truncated box header");
            size = c.u64();
            header = 16;
        } else if (size == 0) {
            size = data.size() - at;
        }
        if (size < header || size > data.size() - at) invalid(offset + at, "box size exceeds its container");
        if (out.size() == 65536) fail(Issue::unsupported, offset + at, "too many child boxes");
        out.push_back({type, data.subspan(at + header, static_cast<std::size_t>(size) - header), offset + at,
                       offset + at + header});
        at += static_cast<std::size_t>(size);
    }
    return out;
}

inline const Box* find(const std::vector<Box>& boxes, std::uint32_t type) {
    const auto it = std::ranges::find(boxes, type, &Box::type);
    return it == boxes.end() ? nullptr : &*it;
}

// Structural boxes that establish ownership or indexing have a single value.
inline const Box* unique_box(const std::vector<Box>& boxes, std::uint32_t type) {
    const auto* box = find(boxes, type);
    if (box && std::ranges::count(boxes, type, &Box::type) != 1) invalid(box->offset, "duplicate MP4 box");
    return box;
}

struct FullBox {
    unsigned version;
    std::uint32_t flags;
};
inline FullBox full_box(Cursor& c) {
    const auto word = c.u32();
    return {word >> 24, word & 0xffffff};
}

inline void version_zero(Cursor& c) {
    if (c.u32()) fail(Issue::unsupported, c.offset() - 4, "unknown MP4 box version or flags");
}

inline FullBox time_header(Cursor& c) {
    const auto header = full_box(c);
    if (header.version > 1) fail(Issue::unsupported, c.offset() - 4, "unknown MP4 time field version");
    return header;
}

// The child boxes in the rest of a body.
inline std::vector<Box> rest(Cursor& c) {
    const auto offset = c.offset();
    return children(c.take(c.remaining()), offset);
}

inline void local_media(const std::vector<Box>& info, unsigned index, std::uint64_t where, std::string_view format) {
    const auto* dinf = unique_box(info, code("dinf"));
    if (!dinf) invalid(where, "missing " + std::string(format) + " data information");
    const auto data = children(dinf->body, dinf->body_offset);
    const auto* dref = unique_box(data, code("dref"));
    if (!dref) invalid(dinf->offset, "missing " + std::string(format) + " data reference");
    auto c = dref->cursor();
    version_zero(c);
    const auto count = c.u32();
    const auto refs = rest(c);
    if (refs.size() != count || !index || index > count) invalid(dref->offset, "invalid " + std::string(format) + " data reference");
    const auto& ref = refs[index - 1];
    auto body = ref.cursor();
    if (ref.type != code("url ") || body.u32() != 1 || body.remaining())
        fail(Issue::unsupported, ref.offset, "external " + std::string(format) + " media");
}

inline void apply_sync_samples(auto& track, const std::vector<Box>& table) {
    if (const auto* stss = unique_box(table, code("stss"))) {
        auto c = stss->cursor();
        version_zero(c);
        const auto count = c.u32();
        if (c.remaining() != 4ULL * count) invalid(stss->offset, "invalid stss size");
        for (auto& sample : track.samples) sample.sync = false;
        std::uint32_t last{};
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto n = c.u32();
            if (n <= last || n > track.samples.size()) invalid(stss->offset, "invalid stss sample number");
            track.samples[n - 1].sync = true;
            last = n;
        }
    }
}

struct MediaExtent { std::uint64_t begin, end; };

// The index has checked the file bounds. Each sample must additionally
// fit inside a single mdat payload, excluding its header.
inline const MediaExtent* media_extent(const std::vector<MediaExtent>& media, const auto& sample,
                                       std::string_view format) {
    const auto it = std::ranges::upper_bound(media, sample.offset, {}, &MediaExtent::begin);
    if (it == media.begin() || sample.offset + sample.size > (it - 1)->end)
        invalid(sample.offset, std::string(format) + " sample outside mdat");
    return &*(it - 1);
}

struct Defaults {
    std::uint32_t description{1}, duration{}, size{}, flags{};
};

inline std::string fourcc(std::uint32_t value) {
    std::string out(4, ' ');
    for (int i = 0; i < 4; ++i) out[std::size_t(i)] = static_cast<char>(value >> (24 - 8 * i));
    return out;
}

using ReadAt = std::function<bool(std::uint64_t, std::span<std::uint8_t>)>;

// The format supplies sample descriptions and sample-group semantics.
// Write into the consumer's index directly, including the published IAMF types.
template<class Format>
struct Parser {
    using File = typename Format::File;
    using Track = typename Format::Track;
    using Sample = typename Format::Sample;
    using Limits = typename Format::Limits;
    Format& format;
    std::uint64_t file_size;
    const Limits& limits;
    File& file;
    std::map<std::uint32_t, Defaults> trex;           // track_ID -> movie fragment defaults
    std::map<std::uint32_t, std::size_t> audio_tracks; // track_ID -> index in file.tracks
    std::map<std::uint32_t, std::uint64_t> next_time; // track_ID -> end of its samples so far
    std::set<std::uint32_t> dropped;                  // track_ID of audio tracks a fragment made unreadable

    Parser(Format& adapter, std::uint64_t size, const Limits& bounds, File& result)
        : format(adapter), file_size(size), limits(bounds), file(result) {}

    // An audio track whose fragment breaks a limit or a rule of its own is
    // dropped with the reason in its summary; the other tracks stay readable.
    void drop(std::uint32_t id, const Failure& failure) {
        const auto& track = file.tracks[audio_tracks.at(id)];
        failure.report(file.all_tracks[track.index]);
        dropped.insert(id);
    }
    void remove_dropped() {
        std::erase_if(file.tracks, [&](const Track& t) { return dropped.contains(t.track_id); });
    }

    void check_payload(std::uint64_t offset, std::uint64_t size, std::uint64_t where) const {
        if (offset > file_size || size > file_size - offset) invalid(where, "sample data past the end of the file");
    }
    void add_sample(Track& track, Sample sample, std::uint64_t where) {
        check_payload(sample.offset, sample.size, where);
        if constexpr (requires { format.validate(track, sample); }) format.validate(track, sample);
        if constexpr (requires { format.packet(sample); }) track.samples.push_back(format.packet(sample));
        else track.samples.push_back(sample);
    }

    void movie(const Box& moov) {
        const auto boxes = children(moov.body, moov.body_offset);
        const auto* mvhd = unique_box(boxes, code("mvhd"));
        if (!mvhd) invalid(moov.offset, "no mvhd box");
        auto c = mvhd->cursor();
        c.skip(time_header(c).version == 1 ? 16 : 8);
        file.movie_timescale = c.u32();
        if constexpr (requires { format.movie_metadata(boxes); }) format.movie_metadata(boxes);
        if (const auto* mvex = unique_box(boxes, code("mvex"))) {
            for (const auto& box : children(mvex->body, mvex->body_offset)) {
                if (box.type != code("trex")) continue;
                auto t = box.cursor();
                if (t.u32()) invalid(box.offset, "invalid trex header");
                const auto id = t.u32();
                Defaults d;
                d.description = t.u32();
                d.duration = t.u32();
                d.size = t.u32();
                d.flags = t.u32();
                if (!id || t.remaining() || !trex.emplace(id, d).second)
                    invalid(box.offset, "invalid fragment defaults");
            }
        }
        for (const auto& box : boxes) {
            if (box.type != code("trak")) continue;
            const auto index = file.track_count++;
            track(box, index);
        }
        std::set<std::uint32_t> ids;
        for (const auto& t : file.all_tracks) {
            const auto id = static_cast<std::uint32_t>(t.track_id); // tkhd is always a 32-bit field.
            if (id && !ids.insert(id).second) invalid(moov.offset, "duplicate MP4 track ID");
        }
        if constexpr (requires { format.fragments; }) format.fragments.initialize(trex, ids, moov.offset);
    }

    void track(const Box& trak, std::uint32_t index) {
        auto& summary = file.all_tracks.emplace_back();
        summary.index = index;
        const auto boxes = children(trak.body, trak.body_offset);
        const auto* tkhd = unique_box(boxes, code("tkhd"));
        if (tkhd) {
            auto t = tkhd->cursor();
            const auto header = time_header(t);
            if constexpr (requires { summary.is_default; }) summary.is_default = (header.flags & 1) != 0;
            t.skip(header.version == 1 ? 16 : 8);
            summary.track_id = t.u32();
        }
        const auto* mdia = unique_box(boxes, code("mdia"));
        if (!mdia) return;
        const auto media = children(mdia->body, mdia->body_offset);
        if (const auto* hdlr = unique_box(media, code("hdlr"))) {
            auto h = hdlr->cursor();
            full_box(h);
            h.u32(); // pre_defined
            summary.handler = fourcc(h.u32());
        }
        const auto* minf = unique_box(media, code("minf"));
        if (!minf) return;
        const auto info = children(minf->body, minf->body_offset);
        const auto* stbl = unique_box(info, code("stbl"));
        if (!stbl) return;
        const auto table = children(stbl->body, stbl->body_offset);
        const auto* stsd = unique_box(table, code("stsd"));
        if (!stsd) return;
        auto c = stsd->cursor();
        const auto header = c.u32();
        const auto entry_count = c.u32();
        const auto entries = rest(c);
        if constexpr (requires { summary.sample_entries; }) {
            for (const auto& entry : entries) summary.sample_entries.push_back(fourcc(entry.type));
        }
        const bool selected = format.select(file, summary, entries);
        constexpr bool directory = requires { format.track_metadata(summary, boxes, media, c); };
        if (!selected && !directory) return;
        try {
            if (header) fail(Issue::unsupported, stsd->offset, "unsupported stsd version or flags");
            if (entry_count != entries.size()) invalid(stsd->offset, "stsd entry count differs from its entries");
            if (!tkhd) invalid(trak.offset, "no tkhd box");
            const auto* mdhd = unique_box(media, code("mdhd"));
            if (!mdhd) invalid(mdia->offset, "no mdhd box");
            auto m = mdhd->cursor();
            const auto wide = time_header(m).version == 1;
            m.skip(wide ? 16 : 8);
            const auto timescale = m.u32();
            if (!timescale) invalid(mdhd->offset, "zero media timescale");
            if constexpr (directory) {
                const auto duration = wide ? m.u64() : m.u32();
                summary.media_duration = duration == (wide ? UINT64_MAX : UINT32_MAX) ? 0 : duration;
                summary.timescale = timescale;
                format.track_metadata(summary, boxes, media, m);
            }
            if (selected) audio_track(index, timescale, info, *stbl, table, entries, boxes);
        } catch (const Failure& failure) {
            // The other tracks stay readable.
            failure.report(summary);
        }
    }

    void audio_track(std::uint32_t index, std::uint32_t timescale, const std::vector<Box>& info, const Box& stbl,
                     const std::vector<Box>& table, const std::vector<Box>& entries, const std::vector<Box>& trak) {
        auto& summary = file.all_tracks[index];
        Track out;
        out.index = index;
        out.track_id = static_cast<std::uint32_t>(summary.track_id);
        out.timescale = timescale;
        format.configure(out, summary, info, entries);
        edits(trak, out);
        const auto end_time = sample_table(table, out);
        format.initial(out, table, stbl.offset);
        next_time[out.track_id] = end_time;
        audio_tracks[out.track_id] = file.tracks.size();
        file.tracks.push_back(std::move(out));
    }

    static void edits(const std::vector<Box>& trak, Track& track) {
        const auto* edts = unique_box(trak, code("edts"));
        if (!edts) return;
        const auto boxes = children(edts->body, edts->body_offset);
        const auto* elst = unique_box(boxes, code("elst"));
        if (!elst) invalid(edts->offset, "missing MP4 edit list");
        auto c = elst->cursor();
        const auto header = full_box(c);
        const auto version = header.version;
        if (version > 1 || header.flags) fail(Issue::unsupported, elst->offset, "unknown elst version or flags");
        const auto count = c.u32();
        if (!count) invalid(elst->offset, "empty MP4 edit list");
        if (c.remaining() != count * (version == 1 ? 20ULL : 12ULL)) invalid(elst->offset, "elst entry count");
        for (std::uint32_t i = 0; i < count; ++i) {
            typename Format::Edit edit;
            if (version == 1) {
                edit.segment_duration = c.u64();
                edit.media_time = static_cast<std::int64_t>(c.u64());
            } else {
                edit.segment_duration = c.u32();
                edit.media_time = static_cast<std::int32_t>(c.u32());
            }
            const auto rate = c.s16();
            const auto fraction = c.s16();
            if (rate != 1 || fraction)
                fail(Issue::unsupported, elst->offset, "an edit with a media rate other than 1");
            track.edits.push_back(edit);
        }
    }

    std::uint64_t sample_table(const std::vector<Box>& table, Track& track) {
        // Sample sizes in 'stsz', or in 'stz2' with 4-, 8- or 16-bit fields (ISO/IEC 14496-12 8.7.3).
        const auto* stz2 = unique_box(table, code("stz2"));
        const auto* stsz = unique_box(table, code("stsz"));
        const auto* stts = unique_box(table, code("stts"));
        const auto* stsc = unique_box(table, code("stsc"));
        const auto* stco = unique_box(table, code("stco"));
        const auto* co64 = unique_box(table, code("co64"));
        if (stco && co64) invalid(co64->offset, "both stco and co64");
        if (stsz && stz2) invalid(stz2->offset, "both stsz and stz2");
        if (!stsz) stsz = stz2;
        if (!stsz || !stts || !stsc || (!stco && !co64)) invalid(0, "audio track without a complete sample table");

        auto sizes = stsz->cursor();
        version_zero(sizes);
        std::uint32_t uniform = 0, field = 32;
        if (stz2) {
            sizes.skip(3); // reserved
            field = static_cast<std::uint32_t>(sizes.uint(1));
            if (field != 4 && field != 8 && field != 16)
                invalid(stz2->offset, "stz2 field size " + std::to_string(field) + " is not 4, 8 or 16");
        } else {
            uniform = sizes.u32();
        }
        const auto count = sizes.u32();
        if (count > limits.max_samples) fail(Issue::unsupported, stsz->offset, "too many samples");
        if (sizes.remaining() != (uniform ? 0 : (std::uint64_t(count) * field + 7) / 8))
            invalid(stsz->offset, stz2 ? "stz2 entry count" : "stsz entry count");

        if (const auto* ctts = unique_box(table, code("ctts"))) {
            auto c = ctts->cursor();
            time_header(c);
            const auto runs = c.u32();
            if (c.remaining() != 8ULL * runs) invalid(ctts->offset, "ctts entry count");
            std::uint64_t timed = 0;
            for (std::uint32_t i = 0; i < runs; ++i) {
                timed += c.u32();
                if (c.u32()) invalid(ctts->offset, Format::composition_error);
            }
            if (timed != count) invalid(ctts->offset, "ctts and stsz sample counts differ");
        }
        std::uint32_t packed = 0; // The byte of two 4-bit sizes, the second still to come.
        std::uint64_t sized = 0;
        auto next_size = [&]() -> std::uint32_t {
            const auto i = sized++;
            if (uniform) return uniform;
            if (field == 4) {
                if (i % 2 == 0) packed = static_cast<std::uint32_t>(sizes.uint(1));
                return i % 2 == 0 ? packed >> 4 : packed & 0xf;
            }
            return static_cast<std::uint32_t>(sizes.uint(field / 8));
        };

        // Consume the three run tables in place. A constant stsz and a
        // single chunk can address millions of samples in a tiny movie.
        auto times = stts->cursor();
        version_zero(times);
        const auto runs = times.u32();
        if (times.remaining() != 8ULL * runs) invalid(stts->offset, "stts entry count");
        auto chunks = stsc->cursor();
        version_zero(chunks);
        const auto chunk_runs = chunks.u32();
        if (chunks.remaining() != 12ULL * chunk_runs) invalid(stsc->offset, "stsc entry count");
        auto offsets = (co64 ? co64 : stco)->cursor();
        version_zero(offsets);
        const auto chunk_count = offsets.u32();
        if (offsets.remaining() != chunk_count * (co64 ? 8ULL : 4ULL))
            invalid(offsets.offset(), "chunk offset count");
        if (chunk_runs ? chunks.u32() != 1 : chunk_count != 0)
            invalid(stsc->offset, "invalid first stsc run");

        std::uint32_t timed = 0, duration = 0;
        std::uint64_t decode_time = 0, sample = 0, chunk = 1;
        for (std::uint32_t run = 0; run < chunk_runs; ++run) {
            const auto samples = chunks.u32(), description = chunks.u32();
            if (!description || description > track.entries.size())
                invalid(stsc->offset, "sample description index " + std::to_string(description) + " without a sample entry");
            const auto next = chunks.remaining() ? chunks.u32() : std::uint64_t(chunk_count) + 1;
            // An empty track may retain its initial sample description.
            // The mapping starts at chunk 1 and consumes no offsets.
            if (!samples || (chunk_count && next <= chunk) || next > std::uint64_t(chunk_count) + 1 ||
                (!chunk_count && chunk_runs != 1))
                invalid(stsc->offset, "stsc runs out of order");
            if (samples * (next - chunk) > count - sample) invalid(stsc->offset, "chunks hold more samples than stsz");
            for (; chunk < next; ++chunk) {
                std::uint64_t offset = co64 ? offsets.u64() : offsets.u32();
                if (uniform) check_payload(offset, std::uint64_t(samples) * uniform, stsz->offset);
                for (std::uint32_t i = 0; i < samples; ++i, ++sample) {
                    if (!timed) {
                        if (!times.remaining()) invalid(stts->offset, "stts and stsz sample counts differ");
                        timed = times.u32();
                        duration = times.u32();
                        if (!timed || timed > count - sample) invalid(stts->offset, "stts and stsz sample counts differ");
                    }
                    --timed;
                    const auto size = next_size();
                    add_sample(track, {offset, size, duration, decode_time, description - 1}, stsz->offset);
                    offset += size; // add_sample checked the full sample against file_size.
                    decode_time += duration;
                }
            }
        }
        if (sample != count) invalid(stsc->offset, "chunks hold fewer samples than stsz");
        if (times.remaining()) invalid(stts->offset, "stts and stsz sample counts differ");
        return decode_time;
    }

    void fragment(const Box& moof, std::uint64_t boundary) {
        constexpr bool indexed = requires { format.fragments; };
        const auto parts = children(moof.body, moof.body_offset);
        if constexpr (indexed) format.fragments.begin(moof, parts, format.media, boundary);
        std::uint64_t previous_end = moof.offset; // Data end of the previous track fragment.
        for (const auto& traf : parts) {
            if (traf.type != code("traf")) continue;
            const auto boxes = children(traf.body, traf.body_offset);
            const auto* tfhd = unique_box(boxes, code("tfhd"));
            if (!tfhd) invalid(traf.offset, "traf without tfhd");
            if (indexed && tfhd != &boxes.front()) invalid(tfhd->offset, "expected leading tfhd");
            auto c = tfhd->cursor();
            const auto [version, flags] = full_box(c);
            constexpr unsigned allowed_flags = indexed ? 0x2003bu : 0x3003bu;
            if (version || (flags & ~allowed_flags)) invalid(tfhd->offset, "invalid tfhd header");
            const auto id = c.u32();
            Defaults d = trex.contains(id) ? trex[id] : Defaults{};
            std::uint64_t base = flags & 0x20000 ? moof.offset : previous_end;
            if (flags & 0x1) base = c.u64();
            if (flags & 0x2) d.description = c.u32();
            if (flags & 0x8) d.duration = c.u32();
            if (flags & 0x10) d.size = c.u32();
            if (flags & 0x20) d.flags = c.u32();
            if (c.remaining()) invalid(tfhd->offset, "invalid tfhd size");
            const auto it = audio_tracks.find(id);
            Track* track =
                it == audio_tracks.end() || dropped.contains(id) ? nullptr : &file.tracks[it->second];
            // A failure of the audio track's own samples drops that track; the fields
            // are still read to place the data of the track fragments that follow.
            const auto own = [&](auto&& step) {
                if (!track) return;
                try {
                    step();
                } catch (const Failure& failure) {
                    drop(id, failure);
                    track = nullptr;
                }
            };
            own([&] {
                if (flags & 0x10000) {
                    if (find(boxes, code("trun"))) invalid(tfhd->offset, "empty track fragment with sample runs");
                    fail(Issue::unsupported, tfhd->offset, "empty track fragment duration");
                }
                if (!d.description || d.description > track->entries.size())
                    invalid(tfhd->offset,
                            "sample description index " + std::to_string(d.description) + " without a sample entry");
            });
            std::uint64_t decode_time = next_time[id];
            const auto* tfdt = unique_box(boxes, code("tfdt"));
            if (tfdt) {
                auto t = tfdt->cursor();
                const auto header = full_box(t);
                decode_time = header.version == 1 ? t.u64() : t.u32();
                if (header.version > 1 || header.flags || t.remaining()) invalid(tfdt->offset, "invalid tfdt");
            }
            if constexpr (indexed) {
                if (!tfdt) invalid(traf.offset, "missing tfdt");
                own([&] {
                    if (!track->fragmented && !track->samples.empty())
                        fail(Issue::unsupported, traf.offset, "mixed initial and fragmented audio");
                    // The first tfdt establishes this track's media origin.
                    // Subsequent fragments must start at the previous end.
                    if (track->fragmented && decode_time != next_time[id])
                        invalid(tfdt->offset, "discontinuous MP4 decode time");
                });
            }
            const auto start = decode_time;
            std::uint64_t position = base;
            const std::size_t first_sample = track ? track->samples.size() : 0;
            for (const auto& box : boxes) {
                if (box.type != code("trun")) continue;
                auto r = box.cursor();
                const auto [trun_version, trun_flags] = full_box(r);
                if (trun_version > 1 || (trun_flags & ~0xf05u)) invalid(box.offset, "invalid trun header");
                const auto count = r.u32();
                if (trun_flags & 0x1) {
                    const auto delta = static_cast<std::int32_t>(r.u32());
                    if (delta < 0) {
                        const auto back = std::uint64_t(-std::int64_t(delta));
                        if (back > base) invalid(box.offset, "data offset");
                        position = base - back;
                    } else {
                        position = base + static_cast<unsigned>(delta);
                        if (position < base) invalid(box.offset, "data offset");
                    }
                }
                const auto first_flags = trun_flags & 0x4 ? r.u32() : d.flags;
                if ((trun_flags & 0x404) == 0x404)
                    own([&] { invalid(box.offset, "conflicting trun sample flags"); });
                const unsigned per_sample = 4 * (!!(trun_flags & 0x100) + !!(trun_flags & 0x200) +
                                                 !!(trun_flags & 0x400) + !!(trun_flags & 0x800));
                if (std::uint64_t(count) * per_sample != r.remaining()) invalid(box.offset, "trun sample count");
                const auto begin = position;
                own([&] {
                    if (count > limits.max_samples - track->samples.size())
                        fail(Issue::unsupported, box.offset, "too many samples");
                });
                // A default-only run may describe many samples in twelve bytes.
                if (!per_sample && !track) {
                    const auto extent = std::uint64_t(count) * d.size;
                    if (extent > std::numeric_limits<std::uint64_t>::max() - position) invalid(box.offset, "data offset");
                    position += extent;
                } else {
                    for (std::uint32_t i = 0; i < count; ++i) {
                        const auto duration = trun_flags & 0x100 ? r.u32() : d.duration;
                        const auto size = trun_flags & 0x200 ? r.u32() : d.size;
                        const auto sample_flags = trun_flags & 0x400 ? r.u32() : (i ? d.flags : first_flags);
                        const auto composition = trun_flags & 0x800 ? r.u32() : 0;
                        if constexpr (indexed) {
                            if (!size) invalid(box.offset, "empty fragment sample");
                        }
                        own([&] {
                            if (composition) invalid(box.offset, Format::composition_error);
                            track->fragmented = true;
                            if (duration > std::numeric_limits<std::uint64_t>::max() - decode_time)
                                invalid(box.offset, "decode time overflow");
                            Sample sample{position, size, duration, decode_time, d.description - 1};
                            if constexpr (requires { sample.sync; }) sample.sync = !(sample_flags & 0x10000);
                            add_sample(*track, sample, box.offset);
                        });
                        if (size > std::numeric_limits<std::uint64_t>::max() - position) invalid(box.offset, "data offset");
                        position += size;
                        decode_time += duration;
                    }
                }
                if constexpr (indexed) format.fragments.run(box.offset, begin, position, trun_flags & 1);
            }
            if constexpr (indexed) format.fragments.track(id, traf, start, decode_time);
            own([&] {
                format.fragment(*track, boxes, first_sample, traf.offset);
            });
            next_time[id] = decode_time;
            previous_end = position;
        }
        if constexpr (indexed) format.fragments.end();
    }
};

struct FileBox {
    std::uint64_t offset, body_offset, size;
    std::uint32_t type;
};

inline constexpr std::size_t max_file_boxes = 1u << 20;

// Walk only box headers. In a QuickTime file a large media atom may precede
// moov, and an unrecognized padding atom may precede the file type.
inline FileBox file_box(std::uint64_t file_size, const ReadAt& read, std::uint64_t at, bool require_ftyp) {
    std::array<std::uint8_t, 8> bytes;
    if (file_size - at < bytes.size()) {
        if (!at) fail(Issue::not_mp4, 0, "not an ISO base media file");
        invalid(at, "truncated box header");
    }
    if (!read(at, bytes)) fail(Issue::read_error, at, "read failed");
    Cursor c(bytes, at);
    std::uint64_t size = c.u32(), header = 8;
    const auto type = c.u32();
    if (require_ftyp && !at && type != code("ftyp")) fail(Issue::not_mp4, 0, "no ftyp box at the start");
    if (size == 1) {
        if (file_size - at < 16) invalid(at, "truncated box header");
        if (!read(at + 8, bytes)) fail(Issue::read_error, at + 8, "read failed");
        size = Cursor(bytes, at + 8).u64();
        header = 16;
    } else if (size == 0) {
        size = file_size - at;
    }
    if (size < header || size > file_size - at) invalid(at, "box extends past the end of the file");
    return {at, at + header, size - header, type};
}

template<class Format>
typename Format::File read_index(std::uint64_t file_size, const ReadAt& read,
                                 const typename Format::Limits& limits, Format format = {}) {
    typename Format::File file;
    try {
        Parser<Format> parser{format, file_size, limits, file};
        auto load = [&](std::uint64_t offset, std::uint64_t size) {
            if (size > limits.max_box_bytes) fail(Issue::unsupported, offset, "box larger than the limit");
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
            if (!read(offset, bytes)) fail(Issue::read_error, offset, "read failed");
            return bytes;
        };
        constexpr bool indexed = requires { format.fragments; };
        std::optional<FileBox> moov;
        std::vector<FileBox> fragments;
        std::size_t top_level = 0;
        for (std::uint64_t at = 0; at < file_size;) {
            if (++top_level > max_file_boxes) fail(Issue::unsupported, at, "too many top-level boxes");
            const auto range = file_box(file_size, read, at, !requires { Format::quicktime; });
            const auto type = range.type;
            const auto end = range.body_offset + range.size;
            if (type == code("moov")) {
                if (moov) invalid(at, "two moov boxes");
                moov = range;
            } else if (type == code("moof") ||
                       (indexed && (type == code("sidx") || type == code("styp") || type == code("mfra")))) {
                if (indexed && !moov) invalid(at, "fragment before initialization");
                fragments.push_back(range);
            } else if (type == code("mdat")) {
                if constexpr (requires { parser.format.media; })
                    parser.format.media.push_back({range.body_offset, end});
            }
            at = end;
        }
        if (!moov) invalid(0, "no moov box");
        {
            const auto bytes = load(moov->body_offset, moov->size);
            parser.movie({code("moov"), bytes, moov->offset, moov->body_offset});
        }
        // Keep only one fragment in memory. Payload bytes stay with the caller.
        if (Format::selected(file)) {
            for (std::size_t i = 0; i < fragments.size(); ++i) {
                const auto& range = fragments[i];
                const auto bytes = load(range.body_offset, range.size);
                const Box box{range.type, bytes, range.offset, range.body_offset};
                if (box.type == code("moof"))
                    parser.fragment(box, i + 1 == fragments.size() ? file_size : fragments[i + 1].offset);
                else if constexpr (indexed)
                    format.fragments.index(box, file_size);
            }
        }
        parser.remove_dropped();
        parser.format.finish(file);
    } catch (const Failure& failure) {
        failure.report(file);
        file.tracks.clear();
        file.all_tracks.clear();
    }
    return file;
}

} // namespace ooa::mp4
