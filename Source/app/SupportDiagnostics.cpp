#include "SupportDiagnostics.h"

#include "app/PlayerViewState.h"
#include "app/ProductIdentity.h"
#include "i18n/TranslationManager.h"
#include "state/AtomicTextFile.h"

#include <algorithm>

namespace SupportDiagnostics
{
namespace
{
juce::var object (juce::NamedValueSet properties)
{
    juce::var result (new juce::DynamicObject());
    result.getDynamicObject()->getProperties() = std::move (properties);
    return result;
}

const char* knownValue (const juce::var& value, std::initializer_list<const char*> choices)
{
    const auto text = value.toString();
    for (const auto* choice : choices)
        if (text == choice) return choice;
    return "unknown";
}

juce::String buildVersion (const juce::var& value)
{
    const auto text = value.toString();
    if (text.length() > 14) return "unknown";
    const auto parts = juce::StringArray::fromTokens (text, ".", "");
    if (parts.size() != 3) return "unknown";
    for (const auto& part : parts)
        if (part.isEmpty() || part.length() > 4 || ! part.containsOnly ("0123456789")) return "unknown";
    return text;
}

juce::Array<juce::var> appFrameOffsets (const juce::var& report)
{
    juce::Array<juce::var> offsets;
    const auto* images = report["usedImages"].getArray();
    const auto* threads = report["threads"].getArray();
    const auto& index = report["faultingThread"];
    if (! images || ! threads || ! index.isInt() || ! juce::isPositiveAndBelow (int (index), threads->size()))
        return offsets;

    const auto* frames = threads->getReference (int (index))["frames"].getArray();
    if (! frames) return offsets;
    for (const auto& frame : *frames)
    {
        const auto& image = frame["imageIndex"];
        const auto& offset = frame["imageOffset"];
        if (! image.isInt() || ! juce::isPositiveAndBelow (int (image), images->size())) continue;
        const auto& binary = images->getReference (int (image));
        const auto& size = binary["size"];
        if (binary["name"].toString() != MoonwakeIdentity::productName || ! size.isInt()
            || ! offset.isInt() || int (offset) < 0 || int (offset) >= int (size)) continue;
        offsets.add (offset);
        if (offsets.size() == 8) break;
    }
    return offsets;
}

juce::var crashSummary (const juce::File& file)
{
    constexpr int maximumReportBytes = 4 * 1024 * 1024;
    juce::FileInputStream input (file);
    if (input.failedToOpen() || input.getTotalLength() > maximumReportBytes) return {};
    juce::MemoryBlock bytes;
    const auto length = input.readIntoMemoryBlock (bytes, maximumReportBytes + 1);
    const auto* data = static_cast<const char*> (bytes.getData());
    if (input.getStatus().failed() || length == 0 || length > maximumReportBytes
        || ! juce::CharPointer_UTF8::isValidString (data, static_cast<int> (length))) return {};

    // Apple's IPS format puts incident metadata on the first line and the report in a second JSON object.
    const auto text = juce::String::fromUTF8 (data, static_cast<int> (length));
    const auto header = juce::JSON::parse (text.upToFirstOccurrenceOf ("\n", false, false));
    if (header["bug_type"].toString() != "309" || header["bundleID"].toString() != MoonwakeIdentity::appBundleId)
        return {};
    const auto report = juce::JSON::parse (text.fromFirstOccurrenceOf ("\n", false, false));
    if (report["procName"].toString() != MoonwakeIdentity::productName || ! report["exception"].isObject()
        || bool (report["isNonFatal"]) || bool (report["isSimulated"])) return {};

    const auto& exception = report["exception"];
    return object ({
        { "buildVersion", buildVersion (header["build_version"]) },
        { "exception", knownValue (exception["type"], { "EXC_BAD_ACCESS", "EXC_BAD_INSTRUCTION", "EXC_ARITHMETIC",
            "EXC_BREAKPOINT", "EXC_CRASH", "EXC_GUARD", "EXC_RESOURCE", "EXC_SOFTWARE" }) },
        { "signal", knownValue (exception["signal"], { "SIGABRT", "SIGBUS", "SIGFPE", "SIGILL", "SIGKILL",
            "SIGPIPE", "SIGSEGV", "SIGSYS", "SIGTERM", "SIGTRAP", "SIGXCPU", "SIGXFSZ" }) },
        { "moonwakeFrameOffsets", appFrameOffsets (report) }
    });
}

juce::var latestCrash (const juce::File& directory)
{
    if (! directory.isDirectory() || directory.isSymbolicLink()) return {};
    std::vector<juce::DirectoryEntry> reports;
    for (const auto& entry : juce::RangedDirectoryIterator (directory, false, "Moonwake-*.ips"))
        if (entry.getFileSize() > 0 && ! entry.getFile().isSymbolicLink()) reports.push_back (entry);
    std::sort (reports.begin(), reports.end(), [] (const auto& a, const auto& b)
    {
        return a.getModificationTime() > b.getModificationTime();
    });
    for (const auto& report : reports)
        if (auto summary = crashSummary (report.getFile()); summary.isObject()) return summary;
    return {};
}
}

Snapshot capture (const PlayerViewState& state, bool audioInitialisationError, bool activeError)
{
    return {
        .workspace = state.workspaceMode, .mixLayout = state.outputLayout, .deviceLayout = state.deviceOutputLayout,
        .monitor = state.monitorMode, .sampleRate = state.audioSampleRate, .bufferSize = state.audioBufferSize,
        .availableOutputChannels = state.availableOutputChannels,
        .playing = state.isPlaying, .loading = state.loading,
        .liveInput = state.liveInputSelected, .systemPlayback = state.systemPlaybackActive,
        .effectsBypassed = state.allEffectsBypassed, .audioInitialisationError = audioInitialisationError,
        .remotePlaybackError = state.remotePlaybackError.isNotEmpty(), .activeError = activeError
    };
}

juce::Result exportFile (const Snapshot& snapshot, const juce::File& destination)
{
    juce::File reports;
   #if JUCE_MAC
    reports = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Logs/DiagnosticReports");
   #endif
    return exportFile (snapshot, destination, reports);
}

juce::Result exportFile (const Snapshot& snapshot, const juce::File& destination, const juce::File& reportDirectory)
{
    if (destination == juce::File() || destination.isDirectory())
        return juce::Result::fail (I18n::tr ("status.diagnostics.selectFile"));

    const auto report = object ({
        { "app", MoonwakeIdentity::productName },
        { "version", MoonwakeIdentity::version },
        { "system", juce::SystemStats::getOperatingSystemName() },
        { "workspace", toString (snapshot.workspace) },
        { "audio", object ({
            { "mixLayout", toString (snapshot.mixLayout) },
            { "deviceLayout", toString (snapshot.deviceLayout) },
            { "monitor", monitorModeId (snapshot.monitor) },
            { "sampleRateHz", snapshot.sampleRate },
            { "bufferFrames", snapshot.bufferSize },
            { "availableOutputChannels", snapshot.availableOutputChannels },
            { "playing", snapshot.playing },
            { "loading", snapshot.loading },
            { "liveInput", snapshot.liveInput },
            { "systemPlayback", snapshot.systemPlayback },
            { "effectsBypassed", snapshot.effectsBypassed }
        }) },
        { "errors", object ({
            { "audioInitialisation", snapshot.audioInitialisationError },
            { "remotePlayback", snapshot.remotePlaybackError },
            { "activeNotification", snapshot.activeError }
        }) },
        { "latestCrash", latestCrash (reportDirectory) }
    });

    juce::MemoryOutputStream output;
    juce::JSON::writeToStream (output, report);
    const auto result = Moonwake::writeBytesAtomically (destination, output.getData(), output.getDataSize(),
                                                       juce::TemporaryFile::useHiddenFile);
    if (result.failed())
        return juce::Result::fail (I18n::format ("status.diagnostics.exportFailed", {{ "error", result.getErrorMessage() }}));
    return result;
}
}
