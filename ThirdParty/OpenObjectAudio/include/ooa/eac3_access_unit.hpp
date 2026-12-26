#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ooa {

// The first three values are transmitted E-AC-3 strmtyp codes. AC-3 uses
// separate header syntax and supplies independent substream zero.
enum class Eac3StreamType : std::uint8_t { independent, dependent, converted_from_ac3, ac3_core };
enum class Eac3ByteOrder : std::uint8_t { big_endian, word_swapped };

enum class Eac3Error : std::uint8_t {
    none,
    end_of_input,
    truncated_header,
    invalid_syncword,
    unsupported_bitstream_id,
    reserved_stream_type,
    reserved_sample_rate,
    invalid_frame_size,
    truncated_frame,
    invalid_substream_order,
    inconsistent_substream_configuration,
    invalid_block_count
};

struct Eac3SyncframeHeader {
    Eac3StreamType stream_type{};
    Eac3ByteOrder byte_order{};
    std::uint8_t substream_id{};
    std::uint8_t bitstream_id{};
    std::uint8_t audio_coding_mode{};
    bool lfe_on{};
    std::uint8_t audio_blocks{};
    std::uint16_t frame_bytes{};
    std::uint32_t sample_rate_hz{};

    // TS 102 366 Table 4.3. Counts the coded channels of this syncframe
    // only. A dependent substream may add or replace speaker locations.
    [[nodiscard]] constexpr unsigned channel_count() const noexcept {
        constexpr unsigned channels[]{2, 1, 2, 3, 3, 4, 4, 5};
        return channels[audio_coding_mode] + lfe_on;
    }

    [[nodiscard]] constexpr std::uint16_t sample_count() const noexcept {
        return static_cast<std::uint16_t>(audio_blocks * 256U);
    }
};

struct Eac3HeaderResult {
    Eac3Error error{};
    Eac3SyncframeHeader header{}; // Meaningful only when error == none.
};

// Reads through bsid for E-AC-3 (six bytes) or lfeon for AC-3 (seven bytes,
// eight in word-swapped order). AC-3 supplies independent substream zero.
// Accepts the 2008 reduced-rate syntax as well as the 2017 full-rate syntax.
// Success validates this prefix and its size bound, not the BSI, CRC or payload.
[[nodiscard]] Eac3HeaderResult parse_eac3_syncframe_header(
    std::span<const std::uint8_t> bytes) noexcept;

struct Eac3SyncframeView {
    Eac3SyncframeHeader header{};
    std::span<const std::uint8_t> bytes{}; // Original byte order, borrowed input.
};

struct Eac3SyncframeResult {
    Eac3Error error{};
    std::size_t byte_offset{};
    Eac3SyncframeView frame{}; // Meaningful only when error == none.
};

// Strict contiguous framing: starts at a syncword and advances by frame_bytes.
// Failure preserves position; end_of_input denotes an exact frame boundary.
class Eac3SyncframeReader {
public:
    explicit Eac3SyncframeReader(std::span<const std::uint8_t> bytes) noexcept;
    [[nodiscard]] Eac3SyncframeResult next() noexcept;
    [[nodiscard]] std::size_t position() const noexcept;

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t position_{};
};

// TS 102 366 F.2: at most six one-block time groups, each with eight
// independent streams of up to nine syncframes of up to 2048 words.
inline constexpr std::size_t eac3_max_access_unit_bytes = 6 * 8 * 9 * 4096;

struct Eac3ProgrammeInfo {
    Eac3StreamType stream_type{}; // independent, converted_from_ac3 or ac3_core.
    std::uint8_t dependent_substreams{};
};

struct Eac3AccessUnitInfo {
    std::size_t syncframe_count{};
    std::uint32_t sample_rate_hz{};
    std::uint16_t samples_per_substream{};
    std::uint8_t independent_substreams{};
    std::uint8_t dependent_substreams{}; // Total across all independent substreams.
    std::uint8_t time_groups{};          // Primary syncframe groups, 1 to 6; their
                                         // block counts may differ but total six.
    // Indexed by independent substream ID; the first independent_substreams entries
    // are valid. Every time group repeats this configuration.
    std::array<Eac3ProgrammeInfo, 8> programmes{};
};

struct Eac3AccessUnitResult {
    Eac3Error error{};
    std::size_t byte_offset{}; // Failing frame's offset, or EOF for incomplete groups.
    Eac3AccessUnitInfo info{}; // Meaningful only when error == none.
};

// Inspects one complete ISO BMFF E-AC-3 sample supplied by the caller (ETSI F.2).
// Checks prefix fields, substream ordering/configuration and six blocks per
// substream. Complete BSI/channel-map/CRC/audio validity remains unverified.
[[nodiscard]] Eac3AccessUnitResult inspect_eac3_access_unit(
    std::span<const std::uint8_t> sample) noexcept;

} // namespace ooa
