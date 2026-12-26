// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "mp4_index.hpp"

namespace ooa::mp4 {

// Local initialization segment plus media segments. Parser supplies the
// physical ranges of all runs, including runs from unselected tracks.
class IsoFragments {
public:
    void initialize(const std::map<std::uint32_t, Defaults>& defaults,
                    const std::set<std::uint32_t>& ids, std::uint64_t where);
    void index(const Box& box, std::uint64_t file_size);
    void begin(const Box& moof, const std::vector<Box>& boxes, std::span<const MediaExtent> media,
               std::uint64_t boundary);
    void track(std::uint32_t id, const Box& traf, std::uint64_t start, std::uint64_t end);
    void run(std::uint64_t where, std::uint64_t begin, std::uint64_t end, bool has_offset);
    void end();
    void verify(std::uint32_t id, std::uint32_t timescale) const;

private:
    struct Point {
        std::uint64_t moof, time;
        std::uint32_t number;
    };
    struct Reference {
        std::uint64_t offset;
        std::uint32_t size, duration;
    };
    struct Track {
        std::vector<Point> points;
        std::vector<Reference> references;
        std::size_t next{};
        std::uint32_t scale{};
        std::uint64_t expected_time{};
        std::optional<std::uint64_t> mismatch{};
        bool indexed{};
    };
    Track& lookup(std::uint32_t id, std::uint64_t where);
    void segment_index(const Box& index, std::uint64_t file_size);
    void random_access(const Box& index);

    std::map<std::uint32_t, Track> tracks_;
    std::vector<MediaExtent> runs_;
    std::span<const MediaExtent> payloads_;
    std::size_t consumed_{};
    std::uint64_t moof_{}, sequence_{}, previous_end_{};
    std::uint32_t number_{};
    bool trailer_{}, pending_{};
};

} // namespace ooa::mp4
