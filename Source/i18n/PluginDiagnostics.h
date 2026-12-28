#pragma once

#include "AudioLabels.h"

namespace I18n
{
// Effect graphs run outside the UI and sessions can contain older diagnostics.
// Match only the graph's complete messages. Names and VST3 operation IDs are data.
inline juce::String pluginDiagnostic (const juce::String& message)
{
    // Previously persisted host errors used a plural even for mono layouts.
    if (message.startsWith ("Plug-in dry history exceeds the 128 MiB storage budget (")
        && message.contains (" channels, "))
    {
        const auto values = message.fromFirstOccurrenceOf ("budget (", false, false);
        const auto count = values.upToFirstOccurrenceOf (" channels, ", false, false);
        const auto tail = values.fromFirstOccurrenceOf (" channels, ", false, false);
        const auto frames = tail.upToFirstOccurrenceOf (" frames).", false, false);
        const auto numeric = [] (const juce::String& s) { return s.isNotEmpty() && s.containsOnly ("0123456789"); };
        if (! numeric (count) || ! numeric (frames) || ! tail.contains (" frames).")) return {};
        const auto rest = tail.fromFirstOccurrenceOf (" frames).", false, false);
        if (rest.isEmpty()) return format ("status.diag.pluginDryHistory", {{ "count", count }, { "frames", frames }});
        if (! rest.startsWith (" Retained ") || ! rest.endsWith (" bytes.")) return {};
        const auto bytes = rest.fromFirstOccurrenceOf (" Retained ", false, false);
        const auto retained = bytes.upToFirstOccurrenceOf (" bytes; replacement requires ", false, false);
        const auto needed = bytes.fromFirstOccurrenceOf (" bytes; replacement requires ", false, false)
                                 .upToLastOccurrenceOf (" bytes.", false, false);
        if (! numeric (retained) || ! numeric (needed)) return {};
        return format ("status.diag.pluginDryReplacement", {{ "count", count }, { "frames", frames },
                                                        { "retained", retained }, { "needed", needed }});
    }

    const auto layoutName = [] (const juce::String& name) -> juce::String
    {
        if (name.equalsIgnoreCase ("mono")) return tr ("studio.mono");
        if (name.equalsIgnoreCase ("stereo")) return tr ("studio.stereo");
        for (const auto& item : outputLayouts())
            if (name == item.channels.getDescription() || name == item.name)
                return localisedOutputLayoutName (item.layout);
        return {};
    };

    if (message.contains (" cannot process the requested "))
    {
        const juce::String marker = " cannot process the requested ";
        const auto text = message.fromLastOccurrenceOf (marker, false, false);
        const juce::String end = " effect scope.";
        const auto scope = text.upToFirstOccurrenceOf (end, false, false);
        const auto layout = layoutName (scope);
        if (layout.isEmpty() || ! text.contains (end)) return {};
        // Older non-master inserts could append a second, redundant hint.
        auto extra = text.fromFirstOccurrenceOf (end, false, false);
        const juce::String mono = " Choose a mono-compatible plug-in or insert this effect on a stereo bus.";
        if (extra.startsWith (mono)) extra = extra.substring (mono.length());
        if (extra.isNotEmpty() && extra != " Choose a plug-in supporting this channel width, or use a compatible bus."
            && extra != " Choose a plug-in supporting " + scope + " or a compatible bus.") return {};
        const auto plugin = message.upToLastOccurrenceOf (marker, false, false);
        if (plugin.isEmpty()) return {};
        return scope.equalsIgnoreCase ("mono")
            ? format ("status.pluginMonoUnsupported", {{ "plugin", plugin }})
            : format ("status.pluginLayoutUnsupported", {{ "plugin", plugin }, { "layout", layout }});
    }

    if (message.endsWith ("-channel) processing.") && message.contains (" does not support "))
    {
        const juce::String marker = " does not support ";
        const auto description = message.fromLastOccurrenceOf (marker, false, false);
        const auto layout = layoutName (description.upToLastOccurrenceOf (" (", false, false));
        const auto count = description.fromLastOccurrenceOf (" (", false, false)
                                      .upToLastOccurrenceOf ("-channel) processing.", false, false);
        if (layout.isNotEmpty() && count.isNotEmpty() && count.containsOnly ("0123456789"))
            return format ("status.pluginLayoutRejected", {{ "plugin", message.upToLastOccurrenceOf (marker, false, false) },
                                                           { "layout", layout }, { "count", count }});
    }

    if (message.startsWith ("Effect channel ") && message.endsWith (" output layout."))
    {
        const auto channel = message.fromFirstOccurrenceOf ("Effect channel ", false, false)
                                    .upToFirstOccurrenceOf (" is not present in the ", false, false);
        const auto layout = layoutName (message.fromFirstOccurrenceOf (" is not present in the ", false, false)
                                               .upToLastOccurrenceOf (" output layout.", false, false));
        if (channel.isNotEmpty() && layout.isNotEmpty())
            return format ("status.pluginMissingChannel", {{ "channel", channel }, { "layout", layout }});
    }
    if (message.startsWith ("The selected speaker for ") && message.endsWithChar ('.'))
    {
        const auto name = message.fromFirstOccurrenceOf ("The selected speaker for ", false, false)
                                 .upToLastOccurrenceOf (" is unavailable in ", false, false);
        const auto layout = layoutName (message.fromLastOccurrenceOf (" is unavailable in ", false, false).dropLastCharacters (1));
        if (name.isNotEmpty() && layout.isNotEmpty())
            return format ("status.routeSpeakerMissing", {{ "name", name }, { "layout", layout }});
    }

    const juce::String recovery = " Remove the effect, clear effects or replace the chain to restore processing.";
    const juce::String marker = " could not reconfigure (";
    if (! message.endsWith (recovery) || ! message.contains (marker)) return {};
    const auto plugin = message.upToLastOccurrenceOf (marker, false, false);
    const auto details = message.fromLastOccurrenceOf (marker, false, false).dropLastCharacters (recovery.length());
    const auto operation = details.upToFirstOccurrenceOf (").", false, false);
    if (plugin.isEmpty() || operation.isEmpty() || ! details.contains (").")) return {};
    auto result = format ("status.pluginReconfigureFailed", {{ "plugin", plugin }, { "operation", operation }});
    const auto bus = details.fromFirstOccurrenceOf (").", false, false);
    if (bus.isNotEmpty())
    {
        const bool input = bus.startsWith (" Input bus ");
        if (! input && ! bus.startsWith (" Output bus ")) return {};
        const auto number = bus.fromFirstOccurrenceOf (" bus ", false, false).upToFirstOccurrenceOf (" requested 0x", false, false);
        const auto requested = bus.fromFirstOccurrenceOf (" requested 0x", false, false).upToFirstOccurrenceOf (", received 0x", false, false);
        const auto received = bus.fromFirstOccurrenceOf (", received 0x", false, false).dropLastCharacters (1);
        const auto isMask = [] (const juce::String& mask)
        {
            return mask.isNotEmpty() && mask.length() <= 16 && mask.containsOnly ("0123456789abcdefABCDEF");
        };
        if (number.isEmpty() || ! number.containsOnly ("0123456789") || ! bus.endsWithChar ('.')
            || ! isMask (requested) || ! isMask (received)) return {};
        result += " " + format (input ? "status.pluginInputBus" : "status.pluginOutputBus",
                                {{ "bus", number }, { "requested", "0x" + requested }, { "received", "0x" + received }});
    }
    return result + " " + tr ("status.pluginRestoreProcessing");
}
}
