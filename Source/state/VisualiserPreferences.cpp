#include "VisualiserPreferences.h"

namespace
{
template<class T>
T choice (const juce::ValueTree& tree, const char* key, T fallback, std::initializer_list<T> valid)
{
    if (! tree.hasProperty (key)) return fallback;
    const auto text = tree.getProperty (key).toString();
    for (auto x : valid)
        if (text == juce::String (x)) return x;
    return fallback;
}
template<class Enum>
Enum enumChoice (const juce::ValueTree& tree, const juce::Identifier& key, Enum fallback, int count)
{
    const auto text = tree.getProperty (key).toString();
    for (int i = 0; i < count; ++i)
        if (text == juce::String (i)) return static_cast<Enum> (i);
    return fallback;
}
}
juce::ValueTree storeVisualiserPreferences (const VisualiserOptions& o)
{
    juce::ValueTree t ("Visualiser");
    auto write = [&] (auto key, auto value) { t.setProperty (key, value, nullptr); };
    write ("spectrogram", static_cast<int> (o.spectrogram));
    write ("spectrum", static_cast<int> (o.spectrum));
    write ("waveform", static_cast<int> (o.waveform));
    write ("stereo", static_cast<int> (o.stereo));
    write ("history", o.historySeconds);
    write ("bands", o.bands);
    write ("overview", o.overviewSeconds);
    write ("scope", o.scopeMs);
    write ("trail", o.trailMs);
    write ("amplitude", o.amplitude);
    write ("overlay", o.overlay);
    write ("peakHold", o.peakHold);
    for (size_t i = 0; i < o.palettes.size(); ++i)
        write ("palette" + juce::String (static_cast<int> (i)), static_cast<int> (o.palettes[i]));
    const auto frequency = [&] (const char* name, FrequencyOptions f)
    {
        juce::ValueTree child (name);
        child.setProperty ("scale", static_cast<int> (f.scale), nullptr);
        child.setProperty ("maximumHz", f.maximumHz, nullptr);
        child.setProperty ("levelRange", f.levelRange, nullptr);
        t.appendChild (child, nullptr);
    };
    frequency ("HistoryFrequency", o.historyFrequency);
    frequency ("SpectrumFrequency", o.spectrumFrequency);
    return t;
}

VisualiserOptions readVisualiserPreferences (const juce::ValueTree& t)
{
    VisualiserOptions o;
    o.spectrogram = enumChoice (t, "spectrogram", o.spectrogram, 2);
    o.spectrum = enumChoice (t, "spectrum", o.spectrum, 2);
    o.waveform = enumChoice (t, "waveform", o.waveform, 2);
    o.stereo = enumChoice (t, "stereo", o.stereo, 4);
    o.historySeconds = choice (t, "history", o.historySeconds, { 5, 15, 30, 60 });
    o.bands = choice (t, "bands", o.bands, { 32, 64, 128 });
    o.overviewSeconds = choice (t, "overview", o.overviewSeconds, { 1, 5, 15, 30, 60 });
    o.scopeMs = choice (t, "scope", o.scopeMs, { 5, 10, 20, 50, 100 });
    o.trailMs = choice (t, "trail", o.trailMs, { 100, 500, 1000, 2000 });
    const auto amplitude = t.getProperty ("amplitude", o.amplitude).toString();
    auto cursor = amplitude.getCharPointer();
    const auto parsed = juce::CharacterFunctions::readDoubleValue (cursor);
    if (cursor.isEmpty() && amplitude.isNotEmpty())
        for (float value : { 0.f, 0.25f, 0.5f, 1.f })
            if (parsed == value) o.amplitude = value;
    o.overlay = choice (t, "overlay", 0, { 0, 1 }) == 1;
    o.peakHold = choice (t, "peakHold", 0, { 0, 1 }) == 1;
    for (size_t i = 0; i < o.palettes.size(); ++i)
        o.palettes[i] = enumChoice (t, "palette" + juce::String (static_cast<int> (i)), o.palettes[i], 8);
    const auto frequency = [&] (const char* name, FrequencyOptions& f)
    {
        const auto child = t.getChildWithName (name);
        f.scale = enumChoice (child, "scale", f.scale, 3);
        f.maximumHz = choice (child, "maximumHz", f.maximumHz, { 2000, 10000, 20000 });
        f.levelRange = choice (child, "levelRange", f.levelRange, { 60, 90, 120 });
    };
    frequency ("HistoryFrequency", o.historyFrequency);
    frequency ("SpectrumFrequency", o.spectrumFrequency);
    return o;
}
