#include "ProductPaths.h"
#include "ProductIdentity.h"

namespace ProductPaths
{
juce::File applicationDataRoot()
{
    return defaultApplicationDataRoot (MoonwakeIdentity::applicationSupportLeaf);
}

juce::File installedSkinsRoot()
{
    return applicationDataRoot().getChildFile ("Skins");
}

juce::File artworkCacheRoot()
{
    return applicationDataRoot().getChildFile ("Artwork");
}

juce::File musicSourcesRoot()
{
    return applicationDataRoot().getChildFile ("Music Sources");
}
}
