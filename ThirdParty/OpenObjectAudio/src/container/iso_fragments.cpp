// SPDX-License-Identifier: Apache-2.0
#include "iso_fragments.hpp"

namespace ooa::mp4 {

void IsoFragments::initialize(const std::map<std::uint32_t, Defaults>& defaults,
                              const std::set<std::uint32_t>& ids, std::uint64_t where) {
    for (const auto& [id, value] : defaults) {
        if (!ids.contains(id)) invalid(where, "fragment defaults without a movie track");
        tracks_.try_emplace(id);
    }
}

IsoFragments::Track& IsoFragments::lookup(std::uint32_t id, std::uint64_t where) {
    auto it = tracks_.find(id);
    if (it == tracks_.end()) invalid(where, "missing MP4 fragment track defaults");
    return it->second;
}

void IsoFragments::index(const Box& box, std::uint64_t file_size) {
    if (box.type == code("mfra")) {
        if (pending_ || box.body_offset + box.body.size() != file_size)
            invalid(box.offset, "misplaced fragment index");
        random_access(box);
        trailer_ = true;
        return;
    }
    if (box.type == code("styp")) {
        if (pending_ || box.body.size() < 8 || box.body.size() % 4)
            invalid(box.offset, "invalid MP4 segment type");
    } else {
        segment_index(box, file_size);
    }
    pending_ = true;
}

void IsoFragments::segment_index(const Box& box, std::uint64_t file_size) {
    auto c = box.cursor();
    const auto header = full_box(c);
    if (header.version > 1 || header.flags) invalid(box.offset, "invalid sidx header");
    auto& track = lookup(c.u32(), box.offset);
    const auto scale = c.u32();
    const auto time = header.version ? c.u64() : c.u32();
    const auto skip = header.version ? c.u64() : c.u32();
    const auto count = c.u32(); // 16 reserved bits followed by reference_count.
    auto offset = box.body_offset + box.body.size();
    if (!scale || !count || count > UINT16_MAX || c.remaining() != 12ULL * count ||
        skip > file_size - offset || track.next != track.references.size())
        invalid(box.offset, "invalid MP4 segment index");
    if (track.scale && track.scale != scale) track.mismatch = box.offset;
    track.scale = scale;
    track.expected_time = time;
    track.references.clear();
    track.next = 0;
    offset += skip;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto size = c.u32();
        const auto duration = c.u32();
        c.skip(4); // SAP properties.
        if (size & 0x80000000u) fail(Issue::unsupported, box.offset, "hierarchical segment index");
        if (!size || size > file_size - offset) invalid(box.offset, "segment index outside file");
        track.references.push_back({offset, size, duration});
        offset += size;
    }
}

void IsoFragments::random_access(const Box& index) {
    const auto children = mp4::children(index.body, index.body_offset);
    const auto size = index.body_offset + index.body.size() - index.offset;
    if (children.empty() || children.back().type != code("mfro"))
        invalid(index.offset, "missing fragment index footer");
    auto footer = children.back().cursor();
    if (footer.u32() || footer.u32() != size || footer.remaining())
        invalid(children.back().offset, "invalid fragment index footer");
    for (const auto& box : std::span(children).first(children.size() - 1)) {
        if (box.type != code("tfra")) invalid(box.offset, "expected track fragment index");
        auto c = box.cursor();
        const auto header = full_box(c);
        auto& track = lookup(c.u32(), box.offset);
        const auto widths = c.u32();
        const auto count = c.u32();
        const unsigned traf = 1 + ((widths >> 4) & 3);
        const unsigned trun = 1 + ((widths >> 2) & 3);
        const unsigned sample = 1 + (widths & 3);
        const unsigned width = header.version ? 8 : 4;
        const unsigned stride = 2 * width + traf + trun + sample;
        if (track.indexed || header.version > 1 || header.flags || widths > 63 ||
            count != track.points.size() || c.remaining() != std::uint64_t(count) * stride)
            invalid(box.offset, "invalid track fragment index");
        track.indexed = true;
        for (const auto& point : track.points) {
            const auto time = c.uint(width);
            const auto moof = c.uint(width);
            const auto number = c.uint(traf);
            // Some muxers number the first traf of each track as 1.
            if (time != point.time) track.mismatch = box.offset;
            if (moof != point.moof || (number != 1 && number != point.number) ||
                c.uint(trun) != 1 || c.uint(sample) != 1)
                invalid(box.offset, "fragment index disagrees with media");
        }
    }
}

void IsoFragments::begin(const Box& moof, const std::vector<Box>& boxes,
                         std::span<const MediaExtent> media, std::uint64_t boundary) {
    if (boxes.empty() || boxes.front().type != code("mfhd") ||
        std::ranges::count(boxes, code("mfhd"), &Box::type) != 1)
        invalid(moof.offset, "expected one leading mfhd");
    auto c = boxes.front().cursor();
    if (c.u32() || c.u32() != ++sequence_ || c.remaining())
        invalid(boxes.front().offset, "discontinuous MP4 fragment sequence");
    const auto pending = media.subspan(consumed_);
    const auto last = std::ranges::lower_bound(pending, boundary, {}, &MediaExtent::begin);
    payloads_ = {pending.begin(), last};
    if (payloads_.empty() || payloads_.front().begin < moof.body_offset + moof.body.size())
        invalid(moof.offset, "missing or misplaced fragment payload");
    consumed_ += payloads_.size();
    pending_ = false;
    moof_ = moof.offset;
    number_ = 0;
    runs_.clear();
}

void IsoFragments::run(std::uint64_t where, std::uint64_t begin, std::uint64_t end, bool has_offset) {
    if (previous_end_ && !has_offset) invalid(where, "missing data offset after first run");
    if (begin < previous_end_ || end <= begin || end > payloads_.back().end)
        invalid(where, "empty, reversed or out-of-bounds fragment run");
    runs_.push_back({begin, end});
    previous_end_ = end;
}

void IsoFragments::track(std::uint32_t id, const Box& traf, std::uint64_t start, std::uint64_t end) {
    auto& track = lookup(id, traf.offset);
    if (!previous_end_) invalid(traf.offset, "missing fragment runs");
    previous_end_ = 0;
    if (!track.points.empty() && track.points.back().moof == moof_)
        invalid(traf.offset, "duplicate track in MP4 fragment");
    track.points.push_back({moof_, start, ++number_});

    // A sparse companion track's navigation data does not locate the
    // selected audio. Keep the mismatch with its own track.
    if (track.next < track.references.size()) {
        const auto& ref = track.references[track.next++];
        if (moof_ != ref.offset || payloads_.back().end - moof_ != ref.size ||
            start != track.expected_time || end - start != ref.duration)
            track.mismatch = traf.offset;
        track.expected_time = end;
    }
}

void IsoFragments::end() {
    // Disk order may interleave several runs of one track with other tracks.
    std::ranges::sort(runs_, {}, &MediaExtent::begin);
    auto run = runs_.begin();
    for (const auto& payload : payloads_) {
        auto next = payload.begin;
        while (run != runs_.end() && run->begin < payload.end) {
            if (run->begin != next || run->end > payload.end)
                invalid(run->begin, "gap or overlap in fragment payload");
            next = run->end;
            ++run;
        }
        if (next != payload.end) invalid(next, "unclaimed MP4 fragment payload");
    }
    if (!number_) invalid(moof_, "empty movie fragment");
}

void IsoFragments::verify(std::uint32_t id, std::uint32_t timescale) const {
    if (pending_) invalid(moof_, "missing MP4 media segment");
    if (!sequence_ && !trailer_ && tracks_.empty()) return;
    auto it = tracks_.find(id);
    if (it == tracks_.end() || it->second.points.empty()) invalid(moof_, "missing audio fragments");
    const auto& track = it->second;
    if (track.mismatch || (track.scale && track.scale != timescale) ||
        track.next != track.references.size() || (trailer_ && !track.indexed))
        invalid(track.mismatch.value_or(moof_), "fragment navigation disagrees with audio track");
}

} // namespace ooa::mp4
