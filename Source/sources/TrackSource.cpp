#include "TrackSource.h"
#include "WebDavClient.h"

namespace
{
bool validId (const juce::String& value)
{
    return value.isNotEmpty()
        && value.containsOnly ("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.~");
}
}

juce::String TrackSource::identity() const
{
    if (kind == Kind::webdav && validId (connectionId))
        if (const auto normalised = WebDavClient::normaliseRelativePath (path);
            normalised && normalised->isNotEmpty())
            return "webdav:" + connectionId + ":" + *normalised;

    if (kind == Kind::catalog && validId (provider) && validId (itemId))
        return "catalog:" + provider + ":" + itemId;

    return {};
}
