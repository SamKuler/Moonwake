#pragma once

#include "LibraryImportService.h"
#include "sources/WebDavClient.h"

namespace WebDavLibraryImport
{
std::optional<TrackMetadataResult> prepareFile (const WebDavConnection&, const WebDavEntry&);
juce::Result discover (const WebDavConnection&, const juce::String& root, const std::atomic_bool& cancelled,
                       std::vector<TrackMetadataResult>&, int& directories,
                       const std::function<void (int directories, int tracks)>& progress);
}
