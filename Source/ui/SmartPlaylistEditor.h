#pragma once

#include "library/SmartPlaylistRules.h"
#include "ui/JuceSkinAdapter.h"
#include "UiValueAnimation.h"

#include <functional>
#include <memory>

class SmartPlaylistEditor final : public juce::Component,
                                  private juce::ComponentListener,
                                  private juce::AsyncUpdater
{
public:
    using PreviewCount = std::function<int (const SmartPlaylistRules&)>;
    using Save = std::function<juce::Result (const juce::String&, const SmartPlaylistRules&)>;
    explicit SmartPlaylistEditor (JuceSkinAdapter&, std::function<int(bool)> duration = {});
    ~SmartPlaylistEditor() override;
    void show (juce::Component& parent, juce::String name, SmartPlaylistRules,
               PreviewCount, Save);
    void close();
    void alphaChanged() override;
    void refreshPreview();
    std::function<void()> onClosed;
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    class RuleList;
    bool commitEdits();
    void updatePreview (bool recount = true);
    void saveDraft();
    void componentMovedOrResized (juce::Component&, bool, bool) override;
    void handleAsyncUpdate() override;
    JuceSkinAdapter& adapter;
    std::function<int(bool)> transitionDuration;
    UiValueAnimation visibilityAnimation;
    bool closing = false;
    bool showingSaveError = false;
    int matchingTracks = 0;
    void finishClose();
    juce::Component::SafePointer<juce::Component> host, returnFocus;
    std::unique_ptr<RuleList> rules;
    juce::Label heading, nameLabel, preview;
    juce::TextEditor name;
    juce::ComboBox match;
    juce::TextButton add, save, cancel;
    SmartPlaylistRules draft;
    PreviewCount previewCount;
    Save saveCallback;
    std::optional<size_t> focusRuleAfterRebuild;
};
