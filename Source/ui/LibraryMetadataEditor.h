#pragma once

#include "library/MusicLibrary.h"
#include "JuceSkinAdapter.h"

#include <array>

class LibraryMetadataEditor final : public juce::Component
{
public:
    explicit LibraryMetadataEditor (JuceSkinAdapter&);
    ~LibraryMetadataEditor() override;
    using Save = std::function<juce::Result (LibraryMetadataEdit)>;
    void show (juce::Component& host, const MusicLibrary&, const std::vector<juce::String>& ids, Save);
    void parentSizeChanged() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    struct Field
    {
        Field (LibraryMetadataField key, juce::String name);
        LibraryMetadataField key;
        juce::Label label;
        juce::TextEditor value;
        juce::String original;
        bool mixed = false, edited = false;
    };
    void close();
    void apply();
    JuceSkinAdapter& adapter;
    std::array<Field, 8> fields;
    juce::Label heading, hint, status;
    juce::TextButton save { "Save changes" }, cancel { "Cancel" };
    juce::Component::SafePointer<juce::Component> returnFocus;
    Save commit;
};
