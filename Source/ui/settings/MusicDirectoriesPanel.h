#pragma once

#include "ui/settings/SettingsTaskButtons.h"

#include "library/MusicDirectory.h"
#include "skin/SkinComponentBindings.h"
#include "ui/JuceSkinAdapter.h"

#include <functional>
#include <memory>

class MusicDirectoriesPanel final
{
public:
    SettingsTaskButtons taskButtons;
    explicit MusicDirectoriesPanel (JuceSkinAdapter&);
    ~MusicDirectoriesPanel();
    void addTo (juce::Component&);
    void layoutInSources (juce::Component& parent, const juce::Component& styleOwner);
    void bind (SkinComponentBindings&, SkinValidationReport&);
    void refresh (const std::vector<MusicDirectory>&);
    void setScanState (bool running, const juce::String& message)
    {
        setScanStatusProvider (running, [message] { return message; });
    }
    void setScanStatusProvider (bool running, std::function<juce::String()> message);
    void setVisible (bool);
    [[nodiscard]] juce::String selectedDirectoryId() const;

    std::function<void()> onAdd, onScan, onCancel, onContentHeightChanged;
    std::function<void (const juce::String&)> onRemove;
    std::function<void (const juce::String&, const juce::StringArray&)> onExclusionsChanged;
    std::function<void (const juce::String&, bool)> onAutomaticChanged;

private:
    JuceSkinAdapter& adapter;
    class DirectoryList;
    void updateActions (bool scanning);
    void refreshScanMessage();
    std::function<juce::String()> scanMessage;
    std::vector<juce::Component*> controls();
    std::unique_ptr<DirectoryList> directories;
    juce::Label heading, status;
    juce::TextButton add, scan, cancel, remove;
    juce::String editingDirectory;
    juce::TextEditor exclusions;
    juce::ToggleButton automatic;
};
