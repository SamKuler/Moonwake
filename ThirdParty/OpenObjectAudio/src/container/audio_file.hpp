// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ooa::container {

using ReadAt = std::function<bool(std::uint64_t, std::span<std::uint8_t>)>;
enum class Codec { unknown, ac3, eac3, truehd, dts };
enum class Status { ok, not_mp4, not_matroska, invalid_data, unsupported, read_error };
struct Result {
    Status status{};
    std::uint64_t error_offset{};
    std::string message;
};

struct Edit {
    std::uint64_t segment_duration{}; // movie timescale
    std::int64_t media_time{};       // track timescale, -1 for silence
};

struct Packet {
    std::uint64_t offset{};
    std::uint32_t size{};
    std::optional<std::int64_t> pts; // track ticks, before edits, excludes CodecDelay in MKV
    std::uint64_t duration{};        // MP4 sample or first lace's BlockDuration; 0 if absent
    bool sync{true};
    std::uint16_t lace_index{}, lace_count{1};
    std::int64_t discard_padding_ns{}; // signed, once on the first packet of a Block
    std::uint64_t block_offset{};
};

struct AudioTrack : Result {
    std::uint32_t index{}; // absolute zero-based stream index, including other track types
    std::uint64_t track_id{};
    Codec codec{};
    std::uint32_t sample_rate{}, channels{}, timescale{}; // MKV timescale 1e9
    std::uint64_t codec_delay_ns{}, initial_padding{}; // MP4 padding in source samples, informational
    std::uint64_t media_duration{}; // MP4 track ticks, 0 for an unknown duration
    bool fragmented{};
    std::string language, name, sample_entry;
    std::vector<std::uint8_t> decoder_config, packet_prefix;
    std::uint64_t packet_prefix_offset{}; // Matroska ContentCompSettings payload
    std::vector<Packet> packets;
    std::vector<Edit> edits;
    bool is_default{}, encrypted{};
    std::uint64_t default_duration_ns{};
    std::uint32_t bit_depth{};
    std::optional<std::uint32_t> declared_channels;
    std::string codec_name, media_type{"audio"};
};

struct AudioFile : Result {
    std::uint32_t movie_timescale{}, track_count{};
    std::uint64_t timestamp_scale_ns{};
    std::vector<AudioTrack> tracks; // audio tracks only
    std::vector<AudioTrack> other_tracks; // directory metadata without packet indexes
};

inline std::string pcm_codec_name(unsigned storage_bits, bool floating, bool big_endian) {
    const auto bytes = storage_bits / 8 + (storage_bits % 8 != 0);
    if (floating && storage_bits != 32 && storage_bits != 64) return {};
    if (bytes == 1) return "pcm_u8";
    if (bytes != 2 && bytes != 3 && bytes != 4 && bytes != 8) return {};
    return (floating ? "pcm_f" : "pcm_s") + std::to_string(bytes * 8) + (big_endian ? "be" : "le");
}

const char* codec_name(const AudioTrack& track) noexcept;

AudioFile read_iso_audio(std::uint64_t size, const ReadAt& read);
AudioFile read_matroska_audio(std::uint64_t size, const ReadAt& read);

} // namespace ooa::container
