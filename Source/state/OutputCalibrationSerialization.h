#pragma once

#include "audio/OutputCalibration.h"

#include <juce_data_structures/juce_data_structures.h>

#include <charconv>
#include <cmath>
#include <cstdlib>

namespace OutputCalibrationSerialization
{
inline bool number (const juce::var& property, double& result)
{
    const auto text = property.toString();
    const auto* start = text.toRawUTF8();
    char* end = nullptr;
    result = std::strtod (start, &end);
    return start != end && *end == '\0' && std::isfinite (result);
}

inline bool integer (const juce::var& property, int& result)
{
    const auto text = property.toString().toStdString();
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars (text.data(), end, result);
    return parsed.ec == std::errc {} && parsed.ptr == end;
}

inline bool boolean (const juce::var& property, bool& result)
{
    const auto text = property.toString();
    if (text != "0" && text != "1" && text != "false" && text != "true") return false;
    result = text == "1" || text == "true";
    return true;
}

inline juce::ValueTree equalizerToValueTree (const OutputEqualizer& settings)
{
    juce::ValueTree equalizer ("Equalizer");
    equalizer.setProperty ("bypassed", settings.bypassed, nullptr);
    constexpr OutputEqualizer defaults;
    for (size_t i = 0; i < settings.bands.size(); ++i)
    {
        const auto& value = settings.bands[i];
        juce::ValueTree band ("Band", { { "frequencyHz", value.frequencyHz }, { "gainDb", value.gainDb }, { "q", value.q } });
        if (value.type != defaults.bands[i].type)
            band.setProperty ("type", static_cast<int> (value.type), nullptr);
        if (value.slopeDbPerOctave != defaults.bands[i].slopeDbPerOctave)
            band.setProperty ("slopeDbPerOctave", value.slopeDbPerOctave, nullptr);
        if (value.bypassed) band.setProperty ("bypassed", true, nullptr);
        equalizer.appendChild (band, nullptr);
    }
    return equalizer;
}

inline bool readEqualizer (const juce::ValueTree& equalizer, OutputEqualizer& settings)
{
    OutputEqualizer parsed;
    const auto count = equalizer.getNumChildren();
    const bool legacy = count == 5;
    if (! equalizer.hasType ("Equalizer") || equalizer.getNumProperties() != 1
        || (!legacy && count != outputEqBandCount)
        || ! boolean (equalizer["bypassed"], parsed.bypassed)) return false;
    // Five-band records omit default types. Keep their original slots and add three flat bells.
    constexpr std::array<OutputEqBand, 5> oldDefaults {{
        { 100.0, 0.0, 0.707, OutputEqType::lowShelf }, { 250.0 }, { 1000.0 }, { 4000.0 },
        { 8000.0, 0.0, 0.707, OutputEqType::highShelf }
    }};
    if (legacy)
    {
        std::ranges::copy (oldDefaults, parsed.bands.begin());
        parsed.bands[5] = { 500.0 };
        parsed.bands[6] = { 2000.0 };
        parsed.bands[7] = { 12000.0 };
    }
    for (size_t i = 0; i < static_cast<size_t> (count); ++i)
    {
        const auto band = equalizer.getChild (static_cast<int> (i));
        auto& value = parsed.bands[i];
        const bool hasType = band.hasProperty ("type"), hasBypass = band.hasProperty ("bypassed");
        const bool hasSlope = band.hasProperty ("slopeDbPerOctave");
        if (! band.hasType ("Band") || band.getNumProperties() != 3 + hasType + hasBypass + hasSlope || band.getNumChildren() != 0
            || (hasSlope && ! integer (band["slopeDbPerOctave"], value.slopeDbPerOctave))
            || ! number (band["frequencyHz"], value.frequencyHz)
            || ! number (band["gainDb"], value.gainDb) || ! number (band["q"], value.q)
            || (hasBypass && ! boolean (band["bypassed"], value.bypassed)))
            return false;
        if (hasType)
        {
            int type = 0;
            if (! integer (band["type"], type)) return false;
            value.type = static_cast<OutputEqType> (type);
        }
    }
    if (legacy && std::equal (oldDefaults.begin(), oldDefaults.end(), parsed.bands.begin()))
        parsed.bands = OutputEqualizer {}.bands;
    settings = parsed;
    return true;
}

inline juce::ValueTree toValueTree (const OutputChannelCalibration& value)
{
    juce::ValueTree channel ("Channel");
    channel.setProperty ("type", static_cast<int> (value.channel), nullptr);
    channel.setProperty ("trimDb", value.trimDb, nullptr);
    channel.setProperty ("delayMs", value.delayMs, nullptr);
    channel.setProperty ("inverted", value.inverted, nullptr);

    if (value.equalizer != OutputEqualizer {})
        channel.appendChild (equalizerToValueTree (value.equalizer), nullptr);
    return channel;
}

inline bool fromValueTree (const juce::ValueTree& channel, OutputChannelCalibration& value)
{
    if (! channel.hasType ("Channel") || channel.getNumProperties() != 4 || channel.getNumChildren() > 1)
        return false;
    int speaker = 0;
    if (! integer (channel["type"], speaker) || speaker < 1 || speaker > 1024) return false;
    OutputChannelCalibration parsedChannel { static_cast<juce::AudioChannelSet::ChannelType> (speaker) };
    double trim = 0.0;
    if (! number (channel["trimDb"], trim) || trim < minimumCalibrationTrimDb || trim > maximumCalibrationTrimDb
        || ! number (channel["delayMs"], parsedChannel.delayMs) || ! boolean (channel["inverted"], parsedChannel.inverted))
        return false;
    parsedChannel.trimDb = static_cast<float> (trim);

    // Channel records saved before equalizers were added carry the flat defaults.
    if (channel.getNumChildren() == 1 && ! readEqualizer (channel.getChild (0), parsedChannel.equalizer))
        return false;

    if (! isValidOutputCalibration (parsedChannel)) return false;
    value = parsedChannel;
    return true;
}
}
