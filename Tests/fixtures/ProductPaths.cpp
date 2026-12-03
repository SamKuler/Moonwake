#include "app/ProductPaths.h"

namespace ProductPaths
{
juce::File applicationDataRoot()
{
    static const auto root = []
    {
        const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-test-profile-" + juce::Uuid().toString());
        juce::Logger::writeToLog ("Isolated test profile: " + directory.getFullPathName());
        return directory;
    }();
    return root;
}

juce::File installedSkinsRoot() { return applicationDataRoot().getChildFile ("Skins"); }
juce::File artworkCacheRoot() { return applicationDataRoot().getChildFile ("Artwork"); }
juce::File musicSourcesRoot() { return applicationDataRoot().getChildFile ("Music Sources"); }
}
