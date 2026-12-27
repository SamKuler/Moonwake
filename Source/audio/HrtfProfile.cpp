#include "HrtfProfile.h"
#include "SpatialBinaural.h"
#include <juce_cryptography/juce_cryptography.h>
#include <mysofa.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

namespace Spatial
{
namespace
{
using juce::Result;
constexpr int hashLength = 64;
constexpr auto maxFileSize = 64 * 1024 * 1024;

juce::File directory (const juce::File& root) { return root.getChildFile ("HRTFs"); }

bool validId (const juce::String& id)
{
    const int separator = id.length() - hashLength - 1;
    return separator > 0 && id[separator] == '-'
        && ! id.containsAnyOf ("/\\:") && ! id.startsWithChar ('.') && ! id.contains ("..")
        && id.substring (separator + 1).containsOnly ("0123456789abcdef");
}

bool attribute (const MYSOFA_ARRAY& array, const char* key, const char* value)
{
    for (auto* a = array.attributes; a; a = a->next)
        if (a->name && a->value && std::strcmp (a->name, key) == 0)
            return std::strcmp (a->value, value) == 0;
    return false;
}

bool finite (const MYSOFA_ARRAY& array)
{
    return array.values && std::all_of (array.values, array.values + array.elements,
                                       [] (float v) { return std::isfinite (v); });
}

// The same 10% onset definition as the built-in measurements.
double onset (const float* samples, unsigned count)
{
    const auto range = juce::FloatVectorOperations::findMinAndMax (samples, static_cast<int> (count));
    const float threshold = 0.1f * std::max (std::abs (range.getStart()), std::abs (range.getEnd()));
    if (threshold <= 0) return -1;
    for (unsigned i = 0; i < count; ++i)
        if (const float current = std::abs (samples[i]); current >= threshold)
        {
            if (i == 0) return 0;
            const float previous = std::abs (samples[i - 1]);
            return i - 1.0 + (threshold - previous) / (current - previous);
        }
    return -1;
}
}

juce::String HrtfProfile::name (const juce::String& id)
{
    return id.isEmpty() ? "MIT KEMAR" : id.dropLastCharacters (hashLength + 1);
}

juce::StringArray HrtfProfile::installed (const juce::File& root)
{
    juce::StringArray choices;
    for (const auto& file : directory (root).findChildFiles (juce::File::findFiles, false, "*.sofa"))
        if (const auto id = file.getFileNameWithoutExtension(); validId (id)) choices.add (id);
    choices.sortNatural();
    return choices;
}

Result HrtfProfile::restore (const juce::File& root, Settings& settings)
{
    if (settings.hrtfId.isNotEmpty())
    {
        if (validId (settings.hrtfId))
        {
            const auto file = directory (root).getChildFile (settings.hrtfId + ".sofa");
            if (auto result = load (root, file, false, settings); result.wasOk()) return result;
        }
        settings.hrtfId.clear();
        settings.hrtf.reset();
        return Result::fail ("Could not load the saved HRTF. Import the SOFA file again.");
    }
    settings.hrtf.reset();
    return Result::ok();
}

Result HrtfProfile::install (const juce::File& root, const juce::File& source, Settings& settings)
{
    return load (root, source, true, settings);
}

Result HrtfProfile::load (const juce::File& root, const juce::File& source, bool importing, Settings& settings)
{
    juce::FileInputStream input (source);
    if (! input.openedOk()) return Result::fail ("Could not open the SOFA file.");
    const auto size = input.getTotalLength();
    if (size <= 0) return Result::fail ("The SOFA file is empty.");
    if (size > maxFileSize) return Result::fail ("Choose a SOFA file up to 64 MiB.");
    juce::MemoryBlock data;
    if (input.readIntoMemoryBlock (data, size) != static_cast<size_t> (size))
        return Result::fail ("Could not read the entire SOFA file.");

    const auto hash = juce::SHA256 (data).toHexString();
    if (! importing && ! settings.hrtfId.endsWith (hash))
        return Result::fail ("The stored HRTF has changed.");

    auto profile = std::shared_ptr<HrtfProfile> (new HrtfProfile);
    if (auto result = profile->decode (data); result.failed()) return result;
    if (importing)
    {
        auto title = juce::File::createLegalFileName (source.getFileNameWithoutExtension()).substring (0, 42).replace ("..", "_").trim();
        if (title.isEmpty() || title.startsWithChar ('.')) title = "Personal";
        const auto id = title + "-" + hash;
        const auto folder = directory (root);
        if (auto result = folder.createDirectory(); result.failed()) return result;
        juce::TemporaryFile pending (folder.getChildFile (id + ".sofa"), juce::TemporaryFile::useHiddenFile);
        if (! pending.getFile().appendData (data.getData(), data.getSize())
            || pending.getFile().getSize() != size || ! pending.overwriteTargetFileWithTemporary())
            return Result::fail ("Could not save the HRTF in Application Support.");
        settings.hrtfId = id;
    }
    static std::atomic<std::uint64_t> next { 1 };
    profile->generation = next.fetch_add (1, std::memory_order_relaxed);
    settings.hrtf = std::move (profile);
    return Result::ok();
}

Result HrtfProfile::decode (const juce::MemoryBlock& data)
{
    int error = 0;
    const std::unique_ptr<MYSOFA_HRTF, decltype (&mysofa_free)> file (
        mysofa_load_data (static_cast<const char*> (data.getData()), data.getSize(), &error), mysofa_free);
    if (! file || error != MYSOFA_OK || file->M < 2 || file->M > 16384 || file->N < 1 || file->N > 4096
        || file->R != 2 || mysofa_check (file.get()) != MYSOFA_OK)
        return Result::fail ("Choose a two-ear SimpleFreeFieldHRIR SOFA file.");

    const auto& h = *file;
    const auto channels = h.M * 2;
    if (h.DataIR.elements != channels * h.N || ! attribute (h.DataIR, "DIMENSION_LIST", "M,R,N")
        || ! finite (h.DataIR) || h.SourcePosition.elements != h.M * 3 || ! finite (h.SourcePosition)
        || h.DataSamplingRate.elements != 1 || ! finite (h.DataSamplingRate)
        || (h.DataDelay.elements != 0 && ((h.DataDelay.elements != channels && h.DataDelay.elements != 2)
                                          || ! finite (h.DataDelay))))
        return Result::fail ("Invalid SOFA impulses, directions, sample rate or delays.");
    const double sourceRate = h.DataSamplingRate.values[0];
    if (sourceRate < 22050 || sourceRate > 192000)
        return Result::fail ("Supported SOFA rates range from 22.05 to 192 kHz.");

    const auto matches = [] (const MYSOFA_ARRAY& positions, std::array<float, 3> reference)
    {
        if (! positions.elements) return true;
        if (! finite (positions) || positions.elements % 3 != 0) return false;
        for (unsigned i = 0; i < positions.elements; ++i)
            if (std::abs (positions.values[i] - reference[i % 3]) > 1.e-5f) return false;
        return true;
    };
    if (! matches (h.ListenerPosition, { 0, 0, 0 }) || ! matches (h.ListenerUp, { 0, 0, 1 }))
        return Result::fail ("Choose a SOFA profile with a centred, upright listener.");

    const bool spherical = attribute (h.SourcePosition, "Type", "spherical");
    if (! spherical && ! attribute (h.SourcePosition, "Type", "cartesian"))
        return Result::fail ("SOFA sources require spherical or Cartesian coordinates.");
    float radius = 0;
    directions.resize (h.M);
    for (unsigned m = 0; m < h.M; ++m)
    {
        auto* point = h.SourcePosition.values + 3 * m;
        if (spherical)
        {
            if (point[2] <= 0 || std::abs (point[1]) > 90)
                return Result::fail ("Invalid SOFA source direction.");
            mysofa_s2c (point);
        }
        const float distance = std::hypot (point[0], point[1], point[2]);
        if (! std::isfinite (distance) || distance <= 0) return Result::fail ("Invalid SOFA source distance.");
        if (m == 0) radius = distance;
        if (std::abs (distance - radius) > 0.01f * radius)
            return Result::fail ("Choose a SOFA profile measured at a single distance.");
        // SOFA axes are front, left, up. Moonwake uses right, up, back.
        directions[m] = { -point[1] / distance, point[2] / distance, -point[0] / distance };
    }

    // Remove one common propagation delay. Per-ear arrival differences include
    // both the measured impulse onset and SOFA's additional delay in samples.
    const double ratio = sourceRate / rate;
    const auto delay = [&] (unsigned i) -> double
    {
        return h.DataDelay.elements ? h.DataDelay.values[i % h.DataDelay.elements] : 0;
    };
    std::vector<double> arrivals (channels);
    for (unsigned i = 0; i < channels; ++i)
    {
        const auto first = onset (h.DataIR.values + i * h.N, h.N);
        if (first < 0 || std::abs (delay (i)) > sourceRate)
            return Result::fail ("A SOFA response is silent or has an invalid delay.");
        arrivals[i] = first + delay (i);
    }
    const double start = *std::min_element (arrivals.begin(), arrivals.end()) - 6 * ratio;
    const auto kernel = HrtfKernel::create (sourceRate, rate, 1.0);
    constexpr auto width = HrtfKernel::width;
    std::vector<float> padded (h.N + 2 * width);
    std::vector<std::array<float, length>> converted (channels);
    float peak = 0;
    double energy = 0;
    measurements.resize (h.M);
    for (unsigned i = 0; i < channels; ++i)
    {
        auto& ear = measurements[i / 2].ears[i % 2];
        ear.arrival = static_cast<float> ((arrivals[i] - start) / ratio);
        if (ear.arrival >= length - 16) return Result::fail ("SOFA arrivals exceed the 128-tap HRTF window.");
        std::copy_n (h.DataIR.values + i * h.N, h.N, padded.data() + width);
        auto position = start - delay (i) + width / 2 + 1;
        for (size_t n = 0; n < length; ++n, position += ratio)
        {
            if (position < 0 || position >= h.N + width) continue;
            const auto index = static_cast<size_t> (position * HrtfKernel::phaseCount + 0.5);
            const auto& coefficients = kernel[index % HrtfKernel::phaseCount];
            auto value = std::inner_product (coefficients.begin(), coefficients.end(),
                                             padded.data() + index / HrtfKernel::phaseCount, 0.f);
            if (n >= length - 16) value *= static_cast<float> (length - n - 1) / 16.f;
            converted[i][n] = value;
            peak = std::max (peak, std::abs (value));
            energy += static_cast<double> (value) * value;
        }
    }
    if (peak <= 0 || ! std::isfinite (energy)) return Result::fail ("Invalid SOFA response levels.");
    const double gain = std::min (31000.0 / peak, 32768.0 * std::sqrt (channels / energy));
    for (unsigned i = 0; i < channels; ++i)
    {
        auto& ear = measurements[i / 2].ears[i % 2];
        std::transform (converted[i].begin(), converted[i].end(), ear.samples,
                        [gain] (float v) { return static_cast<std::int16_t> (std::lround (v * gain)); });
    }

    // Preselect a local neighbourhood for each cell. Weights use the exact
    // listener direction, so sparse measurements still move between samples.
    for (int row = 0; row < rows; ++row)
        for (int col = 0; col < columns; ++col)
        {
            const auto v = toCartesian ({ static_cast<float> (row == 0 || row == rows - 1 ? 0 : col * step),
                                          static_cast<float> (row * step - 90) });
            auto& indices = grid[static_cast<size_t> (row * columns + col)];
            std::array<float, 4> best { -2, -2, -2, -2 };
            for (unsigned m = 0; m < h.M; ++m)
            {
                const auto p = directions[m];
                const float dot = p.x * v.x + p.y * v.y + p.z * v.z;
                if (dot <= best.back()) continue;
                size_t n = best.size() - 1;
                while (n > 0 && dot > best[n - 1])
                {
                    best[n] = best[n - 1];
                    indices[n] = indices[n - 1];
                    --n;
                }
                best[n] = dot;
                indices[n] = static_cast<std::uint16_t> (m);
            }
        }
    return Result::ok();
}

std::array<HrtfProfile::Neighbour, 4> HrtfProfile::neighbours (float azimuth, float elevation) const noexcept
{
    const int col = juce::roundToInt ((std::remainder (azimuth, 360.f) + 360.f) / step) % columns;
    const int row = juce::roundToInt ((elevation + 90.f) / step);
    const auto& indices = grid[static_cast<size_t> (row * columns + col)];
    const auto v = toCartesian ({ azimuth, elevation });
    std::array<Neighbour, 4> result {};
    float sum = 0;
    for (size_t i = 0; i < result.size(); ++i)
    {
        const auto m = indices[i];
        const auto p = directions[m];
        const float x = p.x - v.x, y = p.y - v.y, z = p.z - v.z;
        const float squared = x * x + y * y + z * z;
        if (squared < 1.e-12f)
        {
            result.fill ({ measurements[m].ears, 0, 0 });
            result.front().weight = 1;
            return result;
        }
        const float weight = i < measurements.size() ? 1.f / squared : 0.f;
        result[i] = { measurements[m].ears, 0, weight };
        sum += weight;
    }
    for (auto& point : result) point.weight /= sum;
    return result;
}
}
