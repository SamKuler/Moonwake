#pragma once

#include "HelpTopics.h"
#include "JuceSkinAdapter.h"
#include "AppTooltipWindow.h"
#include "SkinInputScope.h"
#include "skin/SkinSession.h"

class HelpPanel final : public juce::Component
{
public:
    enum class Action { close, addMusic, audio, sources, signalPath, plugins, shortcuts,
                        exportWorkspace, importWorkspace, backup, restore, feedback, diagnostics, licences, saveSourceExample, saveSourceReference };
    explicit HelpPanel (JuceSkinAdapter&, std::function<void (Action)>,
                        juce::File licenceDirectory = HelpTopics::licenceDirectory());
    void applySkin (const std::shared_ptr<SkinSession>&, bool dark);
    void open (std::optional<HelpTopics::Id>, bool welcome);
    void focusSearch();
    juce::Colour pageColour() const { return background; }
    void resized() override;
    void paint (juce::Graphics&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    class Article final : public juce::Component
    {
    public:
        void layout (int width, const juce::String& text, juce::Font body, juce::Font heading, juce::Colour ink);
        void paint (juce::Graphics&) override;
    private:
        struct Run
        {
            juce::TextLayout layout;
            juce::Rectangle<float> bounds;
        };
        std::vector<Run> runs;
    };
    void filter (std::optional<HelpTopics::Id>);
    void updateSearchPrompt();
    void backToHelp();
    void select (int);
    void layoutArticle();
    void setAction (juce::TextButton&, Action, const juce::String&);
    JuceSkinAdapter& adapter;
    std::function<void (Action)> perform;
    std::shared_ptr<SkinSession> session;
    bool isDark = false, introduction = false;
    const juce::File licenceDirectory;
    std::vector<HelpTopics::Topic> licenceTopics;
    bool browsingLicences = false;
    juce::String helpQuery;
    juce::TextEditor search, licence;
    juce::Viewport topics, reading;
    juce::Component navigation;
    std::vector<std::unique_ptr<juce::TextButton>> rows;
    std::vector<const HelpTopics::Topic*> results;
    int selection = -1;
    Article article;
    juce::TextButton primary, secondary;
    juce::Colour background, sidebar, border, text, muted;
    juce::Font body { juce::FontOptions() }, medium { juce::FontOptions() }, heading { juce::FontOptions() };
    int inset = 12;
    juce::Rectangle<int> sidebarBounds, content, actions;
};

class HelpWindow final : public juce::DocumentWindow
{
public:
    HelpWindow (JuceSkinAdapter&, std::function<void (HelpPanel::Action)>);
    ~HelpWindow() override;
    void show (juce::Component& owner, std::optional<HelpTopics::Id>, bool welcome);
    void applySkin (const std::shared_ptr<SkinSession>&, bool dark);
    void closeButtonPressed() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    std::function<void (HelpPanel::Action)> perform;
    HelpPanel panel;
    AppTooltipWindow tooltip { *this };
    SkinInputScope input { *this, false };
    bool darkAppearance = false;
};
