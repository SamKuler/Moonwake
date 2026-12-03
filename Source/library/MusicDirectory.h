#pragma once

#include <juce_core/juce_core.h>
#include <vector>

struct MusicDirectory
{
    juce::String id { juce::Uuid().toString() };
    juce::File folder;
    bool automatic = true;

    juce::StringArray exclusions {};

    // Bare patterns match a name at any depth. Slash-separated patterns are rooted
    // and match one path component per pattern. A matching folder excludes its descendants.
    [[nodiscard]] bool excludes (const juce::File& candidate) const
    {
        if (exclusions.isEmpty() || ! candidate.isAChildOf (folder)) return false;
        const auto prefix = juce::File::addTrailingSeparator (folder.getFullPathName());
        const auto relative = candidate.getFullPathName().substring (prefix.length())
            .replaceCharacter (juce::File::getSeparatorChar(), '/');
        const auto components = juce::StringArray::fromTokens (relative, "/", "");
        for (const auto& rule : exclusions)
        {
            if (! rule.containsChar ('/'))
            {
                for (const auto& name : components)
                    if (name.matchesWildcard (rule, true)) return true;
            }
            else
            {
                auto pattern = juce::StringArray::fromTokens (rule, "/", "");
                pattern.removeEmptyStrings();
                if (pattern.isEmpty() || pattern.size() > components.size()) continue;
                int i = 0;
                while (i < pattern.size() && components[i].matchesWildcard (pattern[i], true)) ++i;
                if (i == pattern.size()) return true;
            }
        }
        return false;
    }

    bool operator== (const MusicDirectory&) const = default;
};

// Overlapping roots each contribute their included paths.
[[nodiscard]] inline bool excludedFromMusicDirectories (
    const juce::File& file, const std::vector<MusicDirectory>& directories)
{
    bool excluded = false;
    for (const auto& directory : directories)
        if (file.isAChildOf (directory.folder))
        {
            if (! directory.excludes (file)) return false;
            excluded = true;
        }
    return excluded;
}
