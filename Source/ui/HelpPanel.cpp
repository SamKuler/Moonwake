#include "HelpPanel.h"
#include "NativeWindowAppearance.h"
#include <algorithm>

namespace
{
using Id = HelpTopics::Id;
constexpr int rowHeight = 34;
constexpr int buttonHeight = 32;

void style (juce::Component& component, const juce::String& name)
{
    component.getProperties().set (JuceSkinAdapter::styleProperty, name);
}

void setButton (juce::TextButton& button, const juce::String& label, std::function<void()> action)
{
    button.setButtonText (label);
    button.setTitle (label);
    button.setVisible (true);
    button.onClick = std::move (action);
}
}

HelpPanel::HelpPanel (JuceSkinAdapter& skin, std::function<void (Action)> action, juce::File directory)
    : adapter (skin), perform (std::move (action)), licenceDirectory (std::move (directory))
{
    setComponentID ("help");
    setTitle ("Moonwake Help");
    setOpaque (true);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    const auto add = [this] (juce::Component& item, const char* name, int order)
    {
        item.setComponentID ("help." + juce::String (name));
        item.setExplicitFocusOrder (order);
        addAndMakeVisible (item);
    };
    add (search, "search", 1);
    add (topics, "topics", 2);
    add (reading, "article", 3);
    add (licence, "licence", 3);
    licence.setVisible (false);
    licence.setMultiLine (true);
    licence.setReadOnly (true);
    licence.setCaretVisible (false);
    add (primary, "primary", 4);
    add (secondary, "secondary", 5);
    search.setSelectAllWhenFocused (true);
    search.setMultiLine (false);
    search.setInputRestrictions (160);
    search.onTextChange = [this] { filter ({}); };
    search.onEscapeKey = [this]
    {
        if (search.isEmpty()) perform (Action::close);
        else search.clear();
    };
    search.onReturnKey = [this]
    {
        if (selection < 0) return;
        if (! browsingLicences && results[(size_t) selection]->id == Id::licences) open (Id::licences, false);
        else if (licence.isVisible()) licence.grabKeyboardFocus();
        else reading.grabKeyboardFocus();
    };
    topics.setViewedComponent (&navigation, false);
    reading.setViewedComponent (&article, false);
    reading.setWantsKeyboardFocus (true);
    for (auto* view : { &topics, &reading })
    {
        view->setScrollBarsShown (true, false);
        view->setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    }
}

void HelpPanel::updateSearchPrompt()
{
    topics.setTitle (browsingLicences ? "Licence components" : "Help topics");
    search.setTitle (browsingLicences ? "Search components" : "Search help");
    search.setTextToShowWhenEmpty (search.getTitle(), muted);
}

void HelpPanel::applySkin (const std::shared_ptr<SkinSession>& next, bool dark)
{
    if (! next || (next == session && isDark == dark)) return;
    session = next;
    isDark = dark;
    const auto& tokens = session->compiledSkin()->tokens;
    const juce::String family = dark ? "studio" : "listening";
    const auto colour = [&] (const char* name, juce::Colour fallback)
    {
        if (auto* c = tokens.find<juce::Colour> ("colors." + family + "." + name)) return *c;
        if (auto* c = tokens.find<juce::Colour> ("colors." + juce::String (name))) return *c;
        return fallback;
    };
    background = colour ("background", findColour (juce::ResizableWindow::backgroundColourId));
    text = colour ("text", background.contrasting());
    sidebar = colour ("sidebar", background.interpolatedWith (text, 0.04f));
    muted = colour ("muted", text.interpolatedWith (background, 0.32f));
    border = colour ("border", background.interpolatedWith (text, 0.14f));
    const auto metric = [&] (const char* name, float fallback)
    {
        if (auto* i = tokens.find<int64_t> (name)) return static_cast<float> (*i);
        if (auto* n = tokens.find<double> (name)) return static_cast<float> (*n);
        return fallback;
    };
    const auto font = [&] (const char* name, float size, int flags)
    {
        if (const auto* face = tokens.find<SkinFontValue> (name)) return session->assets().makeFont (*face, size);
        return juce::Font (juce::FontOptions (size, flags));
    };
    inset = juce::jlimit (8, 18, juce::roundToInt (metric ("metrics.controlPaddingX", 12)));
    body = font ("fonts.workspaceBody", metric ("metrics.textLead", 15), juce::Font::plain);
    medium = font ("fonts.workspaceMedium", metric ("metrics.textLead", 15), juce::Font::bold);
    heading = font ("fonts.workspaceTitle", metric ("metrics.textSettingsTitle", 22), juce::Font::bold);
    style (search, "textEditor." + family);
    adapter.configureTextEditor (search);
    updateSearchPrompt();
    style (licence, "textEditor." + family + "ReadOnlyNotice");
    adapter.configureTextEditor (licence);
    for (auto& row : rows) style (*row, "textButton." + family + "SettingsCategory");
    style (primary, "textButton." + family + "Primary");
    style (secondary, "textButton." + family);
    resized();
    repaint();
}

void HelpPanel::open (std::optional<Id> id, bool welcome)
{
    introduction = welcome;
    if (id == Id::licences)
    {
        if (! browsingLicences) helpQuery = search.getText();
        if (licenceTopics.empty()) licenceTopics = HelpTopics::licenceCatalogue (licenceDirectory);
        browsingLicences = true;
        updateSearchPrompt();
        search.setText ({}, false);
        filter ({});
        return;
    }
    if (browsingLicences)
    {
        if (! id) return backToHelp();
        browsingLicences = false;
        updateSearchPrompt();
    }
    if ((selection < 0 && search.isEmpty())
        || (id && (search.getText().isNotEmpty() || selection < 0 || results[static_cast<size_t> (selection)]->id != *id)))
    {
        search.setText ({}, false);
        filter (id.value_or (Id::gettingStarted));
    }
    repaint();
}

void HelpPanel::backToHelp()
{
    browsingLicences = false;
    updateSearchPrompt();
    search.setText (helpQuery, false);
    filter (Id::licences);
}

void HelpPanel::focusSearch()
{
    search.grabKeyboardFocus();
    search.selectAll();
}

void HelpPanel::filter (std::optional<Id> id)
{
    const auto query = search.getText();
    if (browsingLicences)
    {
        auto components = std::span<const HelpTopics::Topic> (licenceTopics);
        if (query.trim().isNotEmpty()) components = components.subspan (1);
        results = HelpTopics::search (query, components);
    }
    else results = HelpTopics::search (query);

    static const auto guides = HelpTopics::search ({});
    int index = results.empty() ? -1 : 0;
    for (size_t i = 0; i < guides.size() + licenceTopics.size(); ++i)
    {
        const bool guide = i < guides.size();
        const auto* item = guide ? guides[i] : &licenceTopics[i - guides.size()];
        if (i == rows.size())
        {
            const auto label = ! guide && item->documents.empty() ? "Overview" : item->title;
            auto& row = *rows.emplace_back (std::make_unique<juce::TextButton> (label));
            row.setTitle (label);
            row.setComponentID (guide ? "help.topic." + juce::String (static_cast<int> (item->id)) : "help.licence." + label);
            style (row, isDark ? "textButton.studioSettingsCategory" : "textButton.listeningSettingsCategory");
            row.onClick = [this, item, guide]
            {
                const auto found = std::find (results.begin(), results.end(), item);
                if (found == results.end()) return;
                if (guide && item->id == Id::licences) open (Id::licences, false);
                else select (static_cast<int> (found - results.begin()));
            };
            navigation.addChildComponent (row);
        }

        const auto it = std::find (results.begin(), results.end(), item);
        rows[i]->setVisible (it != results.end());
        if (it == results.end()) continue;
        const auto n = static_cast<int> (it - results.begin());
        rows[i]->setExplicitFocusOrder (n + 1);
        if (item->id == id) index = n;
    }
    topics.setViewPosition (0, 0);
    select (index);
}

void HelpPanel::setAction (juce::TextButton& button, Action kind, const juce::String& label)
{
    setButton (button, label, [this, kind] { perform (kind); });
}

void HelpPanel::select (int index)
{
    selection = index;
    const auto* selected = index >= 0 ? results[(size_t) index] : nullptr;
    for (auto& row : rows)
        row->setToggleState (selected && row->getExplicitFocusOrder() == index + 1 && row->isVisible(), juce::dontSendNotification);
    primary.setVisible (false);
    secondary.setVisible (false);
    if (browsingLicences)
    {
        setAction (primary, Action::licences, "Show licence files");
        primary.setEnabled (licenceTopics.size() > 1);
        setButton (secondary, "Back to Help", [this] { backToHelp(); });
    }
    else if (selected)
    {
        primary.setEnabled (true);
        switch (selected->id)
        {
            case Id::gettingStarted:
                setAction (primary, Action::addMusic, juce::String::fromUTF8 ("Add music…"));
                setAction (secondary, Action::audio, "Audio settings");
                break;
            case Id::permissions: setAction (primary, Action::audio, "Audio settings"); break;
            case Id::musicSources: setAction (primary, Action::sources, "Music sources"); break;
            case Id::noSound: case Id::spatialAudio:
                setAction (primary, Action::signalPath, "Check signal path");
                setAction (secondary, Action::audio, "Audio settings");
                break;
            case Id::plugins: setAction (primary, Action::plugins, "Plug-in settings"); break;
            case Id::shortcuts:
               #if JUCE_MAC
                setAction (primary, Action::shortcuts, "Edit shortcuts");
               #endif
                break;
            case Id::support:
                setAction (primary, Action::feedback, "Open GitHub");
                setAction (secondary, Action::diagnostics, juce::String::fromUTF8 ("Export diagnostics…"));
                break;
            case Id::licences:
                setButton (primary, "Browse licences", [this] { open (Id::licences, false); });
                setAction (secondary, Action::licences, "Show licence files");
                break;
            case Id::workspace:
                setAction (primary, Action::exportWorkspace, juce::String::fromUTF8 ("Export workspace…"));
                setAction (secondary, Action::importWorkspace, juce::String::fromUTF8 ("Import workspace…"));
                break;
            case Id::backup:
                setAction (primary, Action::backup, juce::String::fromUTF8 ("Export backup…"));
                setAction (secondary, Action::restore, juce::String::fromUTF8 ("Restore backup…"));
                break;
            case Id::extensions:
               #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
                setAction (primary, Action::saveSourceExample, juce::String::fromUTF8 ("Save example…"));
                setAction (secondary, Action::saveSourceReference, juce::String::fromUTF8 ("Save API guide…"));
               #endif
                break;
            case Id::privacy: break;
        }
    }
    licence.setVisible (selected && ! selected->documents.empty());
    if (licence.isVisible())
    {
        licence.setTitle (selected->title);
        licence.setText (HelpTopics::licenceText (*selected, licenceDirectory), false);
        licence.setCaretPosition (0);
        licence.scrollEditorToPositionCaret (0, 0);
    }
    reading.setVisible (selected && ! licence.isVisible());
    reading.setTitle (selected ? selected->title : "No results");
    reading.setDescription (selected ? selected->body : juce::String{});
    reading.setViewPosition (0, 0);
    resized();
    if (selected)
    {
        const int top = index * rowHeight;
        if (top < topics.getViewPositionY()) topics.setViewPosition (0, top);
        else if (top + rowHeight > topics.getViewArea().getBottom())
            topics.setViewPosition (0, top + rowHeight - topics.getViewHeight());
    }
    repaint();
}

void HelpPanel::resized()
{
    auto area = getLocalBounds();
    sidebarBounds = area.removeFromLeft (juce::jlimit (238, 284, getWidth() / 4));
    auto side = sidebarBounds.reduced (inset);
    side.removeFromTop (inset);
    search.setBounds (side.removeFromTop (buttonHeight));
    side.removeFromTop (inset);
    topics.setBounds (side);
    navigation.setSize (juce::jmax (1, side.getWidth() - topics.getScrollBarThickness()),
                        juce::jmax (1, static_cast<int> (results.size()) * rowHeight));
    for (auto& row : rows)
        if (row->isVisible())
            row->setBounds (0, (row->getExplicitFocusOrder() - 1) * rowHeight, navigation.getWidth(), rowHeight);
    content = area.withSizeKeepingCentre (juce::jmin (720, juce::jmax (1, area.getWidth() - 4 * inset)), area.getHeight());
    content.removeFromTop (2 * inset);
    content.removeFromBottom (2 * inset);
    auto page = content;
    page.removeFromTop (76);
    if (primary.isVisible())
    {
        actions = page.removeFromBottom (buttonHeight + 2 * inset);
        auto line = actions.withTrimmedTop (2 * inset);
        primary.setBounds (line.removeFromLeft (172));
        line.removeFromLeft (inset);
        secondary.setBounds (line.removeFromLeft (172));
        page.removeFromBottom (inset);
    }
    licence.setBounds (page);
    reading.setBounds (page);
    layoutArticle();
}

void HelpPanel::layoutArticle()
{
    if (! reading.isVisible() || selection < 0 || reading.getWidth() <= 0) return;
    article.layout (juce::jmax (1, reading.getWidth() - reading.getScrollBarThickness() - inset),
                    results[(size_t) selection]->body, body, medium, text);
}

void HelpPanel::Article::layout (int width, const juce::String& value, juce::Font normal,
                                 juce::Font emphasis, juce::Colour colour)
{
    runs.clear();
    const float gap = normal.getHeight() * 0.4f;
    const auto lines = juce::StringArray::fromLines (value);
    float column = 0;
    for (const auto& line : lines)
        if (line.containsChar ('\t'))
            column = juce::jmax (column, juce::GlyphArrangement::getStringWidth (emphasis,
                                 line.upToFirstOccurrenceOf ("\t", false, false)) + gap * 4);
    column = juce::jmin (column, (float) width * 0.45f);
    float y = 0;
    const auto place = [&] (const juce::String& copy, float x, float available, const juce::Font& font)
    {
        auto& run = runs.emplace_back();
        juce::AttributedString paragraph;
        paragraph.setLineSpacing (gap * 0.6f);
        paragraph.append (copy, font, colour);
        run.layout.createLayout (paragraph, available);
        run.bounds = { x, y, available, run.layout.getHeight() };
        return run.bounds.getHeight();
    };
    for (int i = 0; i < lines.size(); ++i)
    {
        const auto& line = lines[i];
        if (line.isEmpty()) { y += gap * 2; continue; }
        const auto split = line.indexOfChar ('\t');
        if (split >= 0)
        {
            const auto key = place (line.substring (0, split), 0, column - gap, emphasis);
            const auto description = place (line.substring (split + 1), column, (float) width - column, normal);
            y += juce::jmax (key, description) + gap;
            continue;
        }
        const bool subheading = (i == 0 || lines[i - 1].isEmpty()) && i + 1 < lines.size() && lines[i + 1].isNotEmpty();
        y += place (line, 0, (float) width, subheading ? emphasis : normal) + gap;
    }
    setSize (width, juce::roundToInt (std::ceil (y)));
    repaint();
}

void HelpPanel::Article::paint (juce::Graphics& g)
{
    for (const auto& run : runs)
        if (g.clipRegionIntersects (run.bounds.getSmallestIntegerContainer()))
            run.layout.draw (g, run.bounds);
}

void HelpPanel::paint (juce::Graphics& g)
{
    g.fillAll (background);
    g.setColour (sidebar);
    g.fillRect (sidebarBounds);
    g.setColour (border);
    g.drawVerticalLine (sidebarBounds.getRight() - 1, 0.0f, (float) getHeight());
    g.setFont (medium);
    const auto* current = selection >= 0 ? results[(size_t) selection] : nullptr;
    auto title = content;
    g.setColour (muted);
    g.drawText (current ? current->group : "Search", title.removeFromTop (22), juce::Justification::centredLeft);
    g.setColour (text);
    g.setFont (heading);
    const auto name = current && introduction && current->id == Id::gettingStarted ? "Welcome to Moonwake"
                    : current ? current->title : browsingLicences ? "No matching components" : "No matching topics";
    g.drawText (name, title.removeFromTop (34), juce::Justification::centredLeft);
    if (! current)
    {
        g.setColour (muted);
        g.setFont (body);
        g.drawText ("Try a shorter search or clear the search field.", title.removeFromTop (32), juce::Justification::centredLeft);
    }
    if (primary.isVisible())
    {
        g.setColour (border);
        g.drawHorizontalLine (actions.getY(), (float) actions.getX(), (float) actions.getRight());
    }
}

bool HelpPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey) { perform (Action::close); return true; }
    if (key == juce::KeyPress::downKey || key == juce::KeyPress::upKey)
    {
        if (results.empty()) return true;
        select (juce::jlimit (0, (int) results.size() - 1, selection + (key == juce::KeyPress::downKey ? 1 : -1)));
        return true;
    }
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'F')
    {
        focusSearch();
        return true;
    }
    return false;
}

HelpWindow::HelpWindow (JuceSkinAdapter& skin, std::function<void (HelpPanel::Action)> action)
    : DocumentWindow ("Moonwake Help", juce::Colours::black, allButtons, false),
      perform (std::move (action)), panel (skin, perform)
{
    setUsingNativeTitleBar (true);
    setResizable (true, false);
    setResizeLimits (720, 460, 4096, 4096);
    panel.setLookAndFeel (&skin);
    tooltip.setLookAndFeel (&skin);
    setContentNonOwned (&panel, false);
    setSize (880, 600);
}

HelpWindow::~HelpWindow()
{
    setVisible (false);
    tooltip.hideTip();
    tooltip.setLookAndFeel (nullptr);
    clearContentComponent();
    panel.setLookAndFeel (nullptr);
}

void HelpWindow::applySkin (const std::shared_ptr<SkinSession>& next, bool dark)
{
    panel.applySkin (next, dark);
    darkAppearance = dark;
    setBackgroundColour (panel.pageColour());
   #if JUCE_MAC
    applyNativeWindowAppearance (*this, dark);
   #endif
}

void HelpWindow::show (juce::Component& owner, std::optional<HelpTopics::Id> topic, bool welcome)
{
    if (! isOnDesktop() && owner.getPeer() != nullptr)
    {
        addToDesktop();
        centreAroundComponent (&owner, getWidth(), getHeight());
       #if JUCE_MAC
        applyNativeWindowAppearance (*this, darkAppearance);
       #endif
    }
    panel.open (topic, welcome);
    if (isMinimised()) setMinimised (false);
    setVisible (true);
    if (isOnDesktop())
    {
        toFront (true);
        if (! welcome) panel.focusSearch();
    }
}

void HelpWindow::closeButtonPressed()
{
    tooltip.hideTip();
    perform (HelpPanel::Action::close);
}

bool HelpWindow::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress ('w', juce::ModifierKeys::commandModifier, 0))
    {
        closeButtonPressed();
        return true;
    }
    return DocumentWindow::keyPressed (key);
}
