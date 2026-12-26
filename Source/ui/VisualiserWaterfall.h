#pragma once

#include "app/VisualiserOptions.h"
#include <juce_graphics/juce_graphics.h>

// A height field on the frequency/time plane. Maximum pooling retains short
// events even when the selected history is longer than the mesh.
struct VisualiserWaterfall
{
    static constexpr int bands = AudioVisualiserSnapshot::curveBands, maxLayers = 512;
    using Row = std::array<uint8_t, bands>;
    std::vector<Row> rows;
    float firstTime = -1;

    void load (std::span<const uint8_t> ring, int nextColumn, int columns)
    {
        const auto width = static_cast<int> (ring.size() / bands);
        const auto count = std::min (columns, maxLayers);
        firstTime = 1 - 2.f * static_cast<float> (columns) / static_cast<float> (width);
        rows.resize (static_cast<size_t> (count));
        for (int i = 0; i < count; ++i)
        {
            const int first = i * columns / count, end = (i + 1) * columns / count;
            auto& row = rows[static_cast<size_t> (i)];
            for (int k = first; k < end; ++k)
            {
                const auto column = (nextColumn + width - columns + k) % width;
                const auto* source = ring.data() + static_cast<size_t> (column * bands);
                if (k == first) std::copy_n (source, bands, row.begin());
                else for (size_t b = 0; b < row.size(); ++b) row[b] = std::max (row[b], source[b]);
            }
        }
    }

    // Smooth the normals for lighting. Height always comes from the measured
    // levels, so a narrow peak reaches the same dBFS mark as a broad one.
    using Profile = std::array<float, bands>;
    std::vector<Profile> lightingProfiles() const
    {
        std::vector<Profile> mesh (rows.size());
        for (size_t t = 0; t < rows.size(); ++t)
        {
            if (std::ranges::max (rows[t]) == 0) continue;
            const auto& prev = rows[t == 0 ? t : t - 1];
            const auto& next = rows[std::min (t + 1, rows.size() - 1)];
            const auto& before = rows[t < 2 ? 0 : t - 2];
            const auto& after = rows[std::min (t + 2, rows.size() - 1)];
            Profile temporal;
            for (size_t i = 0; i < bands; ++i)
                temporal[i] = (before[i] + 4.f * prev[i] + 6.f * rows[t][i] + 4.f * next[i] + after[i]) / 16;
            auto& profile = mesh[t];
            for (int i = 0; i < bands; ++i)
            {
                const auto at = [&] (int offset) { return temporal[static_cast<size_t> (std::clamp (i + offset, 0, bands - 1))]; };
                profile[static_cast<size_t> (i)] = (at (-3) + 6 * at (-2) + 15 * at (-1) + 20 * at (0)
                                                       + 15 * at (1) + 6 * at (2) + at (3)) / 64;
            }
        }
        return mesh;
    }

    struct View
    {
        explicit View (juce::Rectangle<float> area, PlotCamera camera)
            : centre (area.getCentre()), c (std::cos (camera.yaw)), s (std::sin (camera.yaw)),
              tilt (std::sin (camera.pitch)), rise (0.60f * std::cos (camera.pitch))
        {
            const auto span = std::abs (s) + std::abs (c);
            width = area.getWidth() * 0.39f * camera.zoom / span;
            height = area.getHeight() * 0.38f * camera.zoom / (std::abs (tilt) * span + rise * 0.5f);
            centre.y -= area.getHeight() * 0.035f;
        }

        juce::Point<float> project (float x, float level, float time) const
        {
            const auto depth = s * x + c * time;
            return { centre.x + width * (c * x - s * time) / (1 - perspective * depth),
                     centre.y + height * (tilt * depth - rise * (level - 0.5f)) / (1 - perspective * depth) };
        }

        static constexpr float perspective = 0.12f;
        juce::Point<float> centre;
        float c, s, tilt, rise, width, height;
    };

    // Sweep strips from the camera towards the back. Project every measured
    // vertex before filling between neighbours, including those sharing a pixel.
    juce::Image render (int width, int height, PlotCamera camera, const std::array<juce::Colour, 256>& palette,
                        float farOpacity, float nearOpacity, float inset = 0) const
    {
        juce::Image image (juce::Image::ARGB, width, height, true, juce::SoftwareImageType());
        juce::Image::BitmapData pixels (image, juce::Image::BitmapData::writeOnly);
        const View view ({ inset, 0, static_cast<float> (width) - 2 * inset, static_cast<float> (height) }, camera);
        const auto lighting = lightingProfiles();
        const auto span = std::abs (view.s) + std::abs (view.c);
        const auto base = palette.front();
        struct Vertex { float x, y, depth, level, dx, dz; };
        struct Horizon { int top, bottom; };
        std::vector<Horizon> columns (static_cast<size_t> (width), { height + 1, -1 });
        const auto draw = [&] (int x, const Vertex& p)
        {
            if (x < 0 || x >= width) return;
            auto& [top, bottom] = columns[static_cast<size_t> (x)];
            const auto y = std::clamp (juce::roundToInt (p.y), -1, height);
            if (y >= top && y <= bottom) return;
            const bool wall = bottom < top;
            if (wall)
            {
                const float floorY = view.centre.y + view.height * (view.tilt * p.depth + view.rise * 0.5f)
                    / (1 - View::perspective * p.depth);
                bottom = top = std::clamp (juce::roundToInt (floorY), -1, height);
            }
            const auto start = std::max (0, std::min (y, bottom + 1));
            const auto stop = std::min (height - 1, std::max (y, top - 1));
            top = std::min (top, y);
            bottom = std::max (bottom, y);
            if (start > stop || p.level < 0.5f) return;
            const float light = (0.76f + 0.52f * p.dx - 0.39f * p.dz) / std::sqrt (1 + p.dx * p.dx + p.dz * p.dz);
            const auto distance = (1 + p.depth / span) * 0.5f;
            const float diffuse = 0.52f + 0.48f * light;
            const auto tint = palette[static_cast<size_t> (juce::roundToInt (p.level))];
            const auto shade = tint.interpolatedWith (palette.back(), 0.3f * diffuse * diffuse * p.level / 255.f);
            const float lightLevel = wall ? 0.38f : diffuse;
            const auto colour = base.interpolatedWith (shade, lightLevel * std::lerp (farOpacity, nearOpacity, std::sqrt (distance)));
            const auto pixel = colour.withAlpha (1.f).getPixelARGB();
            auto* dest = pixels.getPixelPointer (x, start);
            for (int row = start; row <= stop; ++row, dest += pixels.lineStride)
                *reinterpret_cast<juce::PixelARGB*> (dest) = pixel;
        };
        const auto connect = [&] (const Vertex& a, const Vertex& b)
        {
            const int from = static_cast<int> (std::floor (a.x)), to = static_cast<int> (std::floor (b.x));
            for (int x = std::min (from, to) + 1; x < std::max (from, to); ++x)
            {
                const float f = (static_cast<float> (x) + 0.5f - a.x) / (b.x - a.x);
                const auto mix = [f] (float l, float r) { return l + f * (r - l); };
                draw (x, { 0, mix (a.y, b.y), mix (a.depth, b.depth), mix (a.level, b.level),
                           mix (a.dx, b.dx), mix (a.dz, b.dz) });
            }
        };

        const auto last = static_cast<int> (rows.size()) - 1;
        const auto layers = std::max (last, 1);
        const auto vertex = [&] (int freq, int layer)
        {
            const auto i = static_cast<size_t> (freq), j = static_cast<size_t> (std::min (layer, last));
            const auto& profile = lighting[j];
            const auto dx = profile[std::min (i + 1, size_t { bands - 1 })] - profile[i == 0 ? i : i - 1];
            const auto dz = lighting[std::min (j + 1, rows.size() - 1)][i] - lighting[j == 0 ? j : j - 1][i];
            const float level = rows[j][i];
            const float x = 2.f * static_cast<float> (freq) / (bands - 1) - 1;
            const float z = firstTime + (1 - firstTime) * static_cast<float> (layer) / static_cast<float> (layers);
            const auto point = view.project (x, level / 255.f, z);
            const float tint = level > 0 ? 0.5f * (level + profile[i]) : 0;
            return Vertex { point.x, point.y, view.s * x + view.c * z, tint, dx * 0.09f, dz * 0.05f };
        };
        const bool acrossTime = std::abs (view.s) > std::abs (view.c);
        const int strips = acrossTime ? bands - 1 : layers;
        const int length = acrossTime ? layers : bands - 1;
        const bool reverse = (acrossTime ? view.s : view.c) > 0;
        Vertex left {}, right {};
        for (int k = 0; k <= strips; ++k)
        {
            const auto depth = reverse ? strips - k : k;
            Vertex previous {};
            for (int i = 0; i <= length; ++i)
            {
                const auto p = acrossTime ? vertex (depth, i) : vertex (i, depth);
                if (i > 0) connect (previous, p);
                if (i == 0 || i == length)
                {
                    auto& edge = i == 0 ? left : right;
                    if (k > 0) connect (edge, p);
                    edge = p;
                }
                draw (static_cast<int> (std::floor (p.x)), p);
                previous = p;
            }
        }
        return image;
    }
};
