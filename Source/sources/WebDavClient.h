#pragma once

#include "SourceCredentials.h"
#include "SourceHttp.h"

#include <optional>
#include <vector>

struct WebDavConnection
{
    juce::String id;
    juce::String name;
    juce::String baseUrl;
    juce::String rootPath {};
    juce::String username {};
    juce::String credentialId {};
};

struct WebDavEntry
{
    juce::String path;
    juce::String displayName;
    bool directory = false;
    juce::int64 sizeBytes = 0;
    juce::String etag {};
    juce::int64 modifiedAtMs = 0;
};

struct WebDavListing
{
    std::vector<WebDavEntry> entries;
    juce::String error;
};

class WebDavClient
{
public:
    // An empty path denotes the configured root. Directory paths have no trailing slash.
    [[nodiscard]] static std::optional<juce::String> normaliseRelativePath (const juce::String&);
    [[nodiscard]] static juce::int64 lastModified (const juce::String& httpDate);
    [[nodiscard]] static juce::URL resourceUrl (const WebDavConnection&, const juce::String& encodedRelativePath);
    [[nodiscard]] static juce::Result addAuthorization (
        const WebDavConnection&, const SourceCredentials&, juce::StringPairArray&);

    [[nodiscard]] static WebDavListing list (
        const WebDavConnection&, const juce::String& directory, const SourceCredentials&,
        const std::atomic_bool* cancelled = nullptr, const std::optional<juce::String>& draftPassword = {});
};
