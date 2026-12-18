#include "app/ProductPaths.h"
#include "TestProfile.h"

namespace ProductPaths
{
juce::File& testProfileRoot()
{
    static auto root = []
    {
        const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory)
            .getChildFile ("moonwake-test-profile-" + juce::Uuid().toString());
        juce::Logger::writeToLog ("Isolated test profile: " + directory.getFullPathName());
        return directory;
    }();
    return root;
}

juce::File applicationDataRoot() { return testProfileRoot(); }
juce::File installedSkinsRoot() { return applicationDataRoot().getChildFile ("Skins"); }
juce::File artworkCacheRoot() { return applicationDataRoot().getChildFile ("Artwork"); }
juce::File musicSourcesRoot() { return applicationDataRoot().getChildFile ("Music Sources"); }
}
