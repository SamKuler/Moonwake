#pragma once

#include "HelpTopics.h"
#include "JuceSkinAdapter.h"
#include "AppTooltipWindow.h"
#include "SkinInputScope.h"
#include "skin/SkinSession.h"

class HelpPanel final : public juce::Component, private juce::KeyListener
{
public:
    enum class Section { guide, privacy, licences };
    enum class Action { addMusic, audio, sources, signalPath, plugins, shortcuts,
                        exportWorkspace, importWorkspace, backup, restore, feedback, diagnostics,
                        privacy, licences, showLicenceFiles, saveSourceExample, saveSourceReference };
    HelpPanel (JuceSkinAdapter&, Section, std::function<void (Action)>,
               juce::File licenceDirectory = HelpTopics::licenceDirectory());
    std::function<void()> onClose;
    void applySkin (const std::shared_ptr<SkinSession>&, bool dark);
    void open (std::optional<HelpTopics::Id>, bool welcome);
    void focusSearch();
    juce::Colour pageColour() const { return background; }
    juce::Point<int> preferredSize() const { return windowSize; }
    void resized() override;
    void paint (juce::Graphics&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    class Article final : public juce::Component
    {
    public:
        void layout (int width, const juce::String& text, const HelpPanel&);
        void paint (juce::Graphics&) override;
    private:
        struct Run
        {
            juce::TextLayout layout;
            juce::Rectangle<float> bounds;
        };
        std::vector<Run> runs;
    };
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    void refreshLanguage (const juce::File&);
    void applyNavigationStyles();
    void filter (std::optional<HelpTopics::Id>, const juce::String& licenceName = {});
    void layoutNavigation();
    void select (int);
    void layoutArticle();
    void setAction (juce::TextButton&, Action, const juce::String&);
    JuceSkinAdapter& adapter;
    std::function<void (Action)> perform;
    std::shared_ptr<SkinSession> session;
    bool isDark = false, introduction = false;
    const Section section;
    std::vector<HelpTopics::Topic> licenceTopics;
    std::span<const HelpTopics::Topic> catalogue;
    juce::TextEditor search, licence;
    juce::Viewport topics, reading;
    juce::Component navigation;
    std::vector<std::unique_ptr<juce::TextButton>> rows;
    std::vector<std::unique_ptr<juce::Label>> headings;
    std::vector<juce::TextButton*> visibleRows;
    juce::String appliedQuery;
    std::vector<const HelpTopics::Topic*> results;
    int selection = -1;
    Article article;
    juce::TextButton primary, secondary;
   #if ! JUCE_MAC
    juce::TextButton privacyLink, licencesLink;
   #endif
    juce::Colour background, sidebar, border, text, muted, titleColour, emphasisColour;
    juce::Font body { juce::FontOptions() }, medium { juce::FontOptions() }, heading { juce::FontOptions() };
    juce::Point<int> windowSize;
    int inset = 12, sidebarWidth = 0, readingWidth = 720, rowHeight = 34, groupHeight = 28;
    int buttonHeight = 32, actionWidth = 172, titleHeight = 34, captionHeight = 22;
    float lineSpacing = 3.6f, paragraphGap = 6.0f, columnGap = 24.0f, separatorWidth = 1.0f;
    juce::Rectangle<int> sidebarBounds, content, actions;
};

class HelpWindow final : public juce::DocumentWindow
{
public:
    HelpWindow (JuceSkinAdapter&, HelpPanel::Section, std::function<void (HelpPanel::Action)>);
    ~HelpWindow() override;
    void show (juce::Component& owner, std::optional<HelpTopics::Id>, bool welcome);
    void applySkin (const std::shared_ptr<SkinSession>&, bool dark);
    void closeButtonPressed() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    juce::Component::SafePointer<juce::Component> previousFocus;
    HelpPanel panel;
    AppTooltipWindow tooltip { *this };
    SkinInputScope input { *this, false };
    bool darkAppearance = false, initialSizeApplied = false;
};
