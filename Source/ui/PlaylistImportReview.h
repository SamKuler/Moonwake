#pragma once

#include "library/LibraryImportService.h"
#include <juce_gui_basics/juce_gui_basics.h>

class JuceSkinAdapter;

[[nodiscard]] std::unique_ptr<juce::Component> showPlaylistImportReview (
    juce::Component& parent, JuceSkinAdapter&, LibraryImportResult, LibraryImportService::CompletionCallback);
