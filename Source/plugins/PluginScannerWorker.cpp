#include "PluginScannerWorker.h"
#if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
 #include "PluginScanAccess_mac.h"
#endif

#include <juce_audio_processors/juce_audio_processors.h>

namespace
{
std::unique_ptr<juce::AudioPluginFormat> createFormat (
    const juce::String& name)
{
    if (name == "VST3")
        return std::make_unique<juce::VST3PluginFormat>();

   #if JUCE_MAC && JUCE_PLUGINHOST_AU
    if (name == "AudioUnit")
        return std::make_unique<juce::AudioUnitPluginFormat>();
   #endif

    return {};
}
} // namespace

int runPluginScannerWorker (const juce::StringArray& arguments)
{
    if (arguments.size() != 4)
        return 2;
    bool discover = arguments[0] == "--discover";
   #if JUCE_MAC && MOONWAKE_DISTRIBUTION_APPSTORE
    if (arguments[1] == "VST3")
    {
        discover = arguments[0] == PluginScanAccess::scopedDiscovery;
        if ((! discover && arguments[0] != PluginScanAccess::scopedScan) || ! PluginScanAccess::openCandidate (arguments[2]))
            return PluginScanAccess::accessDenied;
    }
    else
   #endif
    if (! discover && arguments[0] != "--scan")
        return 2;

    auto format = createFormat (arguments[1]);
    if (format == nullptr)
        return 3;

    if (discover)
    {
        juce::FileSearchPath directories;
        if (arguments[1] == "VST3") directories.add (juce::File (arguments[2]));
        else directories = format->getDefaultLocationsToSearch();
        juce::XmlElement result ("CANDIDATES");
        for (const auto& path : format->searchPathsForPlugins (directories, true, true))
            result.createNewChildElement ("CANDIDATE")->setAttribute ("id", path);
        return result.writeTo (juce::File (arguments[3])) ? 0 : 7;
    }

    juce::OwnedArray<juce::PluginDescription> descriptions;
    const auto scan = [&]
    {
        try
        {
            format->findAllTypesForFile (descriptions, arguments[2]);
            return 0;
        }
        catch (...)
        {
            return 4;
        }
    };

    juce::PluginDescription candidate;
    candidate.fileOrIdentifier = arguments[2];
    // Synchronous discovery may initialise native UI inside the plug-in module.
    // Async-only formats need the message loop to remain available while scanning.
    const auto scanResult = format->requiresUnblockedMessageThreadDuringCreation (candidate)
        ? scan() : juce::MessageManager::callSync (scan).value_or (8);
    if (scanResult != 0)
        return scanResult;

    juce::KnownPluginList known;
    for (const auto* description : descriptions)
        if (description != nullptr)
            known.addType (*description);

    const auto output = juce::File (arguments[3]);
    const auto parent = output.getParentDirectory();
    if ((! parent.isDirectory() && ! parent.createDirectory())
        || output.isDirectory())
        return 5;

    const auto xml = known.createXml();
    if (xml == nullptr)
        return 6;

    juce::TemporaryFile temporary (output);
    if (! xml->writeTo (temporary.getFile())
        || ! temporary.overwriteTargetFileWithTemporary())
        return 7;

    return 0;
}
