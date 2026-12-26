// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "mp4_index.hpp"

namespace ooa::mp4 {

struct AudioSample {
    std::uint64_t offset; // Absolute file offset of the coded sample.
    std::uint32_t size, duration;
    std::uint64_t decode_time;
    std::uint32_t entry;
    bool sync{true};
};

// Compare container duration with the cumulative coded sample count. Carry
// the division remainder across AUs, even at a non-integral media timescale.
class AudioClock {
    std::uint64_t next_time_{}, remainder_{};
    std::int64_t delta_{};
    unsigned rate_{};

public:
    std::int64_t advance(const AudioSample& sample, std::uint32_t timescale,
                         unsigned rate, unsigned samples) noexcept {
        if (rate != rate_ || sample.decode_time != next_time_) {
            rate_ = rate;
            remainder_ = rate / 2; // Round the cumulative end time to the nearest tick.
            delta_ = 0;
        }
        next_time_ = sample.decode_time + sample.duration;
        const auto ticks = std::uint64_t{samples} * timescale + remainder_;
        remainder_ = ticks % rate;
        delta_ += std::int64_t{sample.duration} - static_cast<std::int64_t>(ticks / rate);
        return delta_;
    }
};

struct AudioEdit {
    std::uint64_t segment_duration;
    std::int64_t media_time;
};

template<class Config>
struct AudioTrack {
    std::uint32_t index{}, track_id{}, timescale{};
    std::vector<Config> entries;
    std::vector<AudioSample> samples;
    std::vector<AudioEdit> edits;
    bool fragmented{};
};

struct AudioResult {
    enum class Status { ok, not_mp4, invalid_data, unsupported, read_error };
    Status status{};
    std::uint64_t error_offset{};
    std::string message;
};

struct AudioSummary : AudioResult {
    std::uint32_t index{}, track_id{};
    std::string handler;
    std::vector<std::string> sample_entries;
};

template<class Track, class Summary>
struct AudioFile : AudioResult {
    std::uint32_t movie_timescale{}, track_count{};
    std::vector<Summary> all_tracks;
    std::vector<Track> tracks;
};

// Single-description, self-contained tracks inspected in coded order.
struct CodedAudio {
    using Sample = AudioSample;
    using Edit = AudioEdit;
    struct Limits {
        static constexpr std::uint64_t max_box_bytes = 64u << 20;
        static constexpr std::uint64_t max_samples = 1u << 24;
    };
    std::vector<MediaExtent> media;

    static std::vector<Box> audio_boxes(const AudioSummary& summary, const std::vector<Box>& info,
                                        const std::vector<Box>& entries, std::string_view format) {
        const auto& entry = entries.front();
        if (!summary.track_id || summary.handler != "soun" || !find(info, code("smhd")))
            invalid(entry.offset, "invalid " + std::string(format) + " sound track");
        if (entries.size() != 1)
            fail(Issue::unsupported, entry.offset, "multiple " + std::string(format) + " sample descriptions");
        auto c = entry.cursor();
        c.skip(6);
        local_media(info, static_cast<unsigned>(c.uint(2)), entry.offset, format);
        if (c.uint(2)) fail(Issue::unsupported, entry.offset, "unsupported audio sample entry version");
        c.skip(6 + 2); // reserved fields and channel count
        if (c.uint(2) != 16) invalid(entry.offset, "invalid audio sample size field");
        c.skip(4 + 4); // reserved and sampling frequency
        return rest(c);
    }

    static void initial(auto& track, const std::vector<Box>& table, std::uint64_t) {
        apply_sync_samples(track, table);
    }

    static void fragment(const auto& track, const std::vector<Box>&, std::size_t first, std::uint64_t) {
        if (first < track.samples.size() && !track.samples[first].sync)
            invalid(track.samples[first].offset, "audio fragment must start with a sync sample");
    }
};

} // namespace ooa::mp4
