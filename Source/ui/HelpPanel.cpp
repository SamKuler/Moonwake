#include "HelpPanel.h"
#include "i18n/TranslationManager.h"
#include "NativeWindowAppearance.h"
#include <algorithm>

namespace
{
using Id = HelpTopics::Id;
constexpr int rowHeight = 34;
constexpr int groupHeight = 28;
constexpr int buttonHeight = 32;

void style (juce::Component& component, const juce::String& name)
{
    component.getProperties().set (JuceSkinAdapter::styleProperty, name);
}
}

HelpPanel::HelpPanel (JuceSkinAdapter& skin, Section page, std::function<void (Action)> action, juce::File directory)
    : adapter (skin), perform (std::move (action)), section (page)
{
    setComponentID ("help");
    setOpaque (true);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    const auto add = [this] (juce::Component& item, const char* name, int order)
    {
        item.setComponentID ("help." + juce::String (name));
        item.setExplicitFocusOrder (order);
        addAndMakeVisible (item);
    };
    add (reading, "article", 3);
    reading.setViewedComponent (&article, false);
    reading.setWantsKeyboardFocus (true);
    reading.setScrollBarsShown (true, false);
    reading.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    if (section == Section::privacy)
    {
        I18n::bind (*this, [this]
        {
            results = { &HelpTopics::privacyPolicy() };
            setTitle (results.front()->title);
            if (selection >= 0) select (0);
        });
        return;
    }

    const bool components = section == Section::licences;
    add (search, "search", 1);
    add (topics, "topics", 2);
    topics.setViewedComponent (&navigation, false);
    topics.setScrollBarsShown (true, false);
    topics.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
    if (components)
    {
        add (licence, "licence", 3);
        licence.setMultiLine (true);
        licence.setReadOnly (true);
        licence.setCaretVisible (false);
        add (secondary, "files", 4);
        secondary.setEnabled (directory.isDirectory());
    }
    else
    {
        add (primary, "primary", 4);
        add (secondary, "secondary", 5);
       #if ! JUCE_MAC
        // Without the macOS Help menu these links remain available with older skins.
        add (privacyLink, "privacy", 6);
        add (licencesLink, "licences", 7);
       #endif
    }
    search.setSelectAllWhenFocused (true);
    search.setMultiLine (false);
    search.setInputRestrictions (160);
    search.addKeyListener (this);
    search.onTextChange = [this]
    {
        if (search.getText() != appliedQuery) filter ({});
    };
    search.onEscapeKey = [this]
    {
        if (! search.isEmpty())
        {
            search.setText ({}, false);
            filter ({});
        }
        else if (onClose) onClose();
    };
    search.onReturnKey = [this]
    {
        if (selection < 0) return;
        if (licence.isVisible()) licence.grabKeyboardFocus();
        else reading.grabKeyboardFocus();
    };
    I18n::bind (*this, [this, directory] { refreshLanguage (directory); });
}

void HelpPanel::refreshLanguage (const juce::File& directory)
{
    const bool components = section == Section::licences;
    setTitle (components ? I18n::tr ("help.licence.title") : I18n::tr ("help.panel.help"));
    topics.setTitle (components ? I18n::tr ("help.panel.components") : I18n::tr ("help.panel.topics"));
    search.setTitle (components ? I18n::tr ("help.panel.searchComponents") : I18n::tr ("help.panel.searchHelp"));
    search.setTextToShowWhenEmpty (search.getTitle(), muted);

    // Search results borrow their catalogue entries. Save the selected topic
    // before replacing the catalogue, then filter again using the same query.
    std::optional<Id> previous;
    juce::String licenceName;
    const auto scroll = reading.getViewPosition();
    if (selection >= 0)
    {
        const auto& current = *results[static_cast<size_t> (selection)];
        if (components) licenceName = current.title;
        else previous = current.id;
    }
    selection = -1;
    results.clear();
    visibleRows.clear();
    rows.clear();
    headings.clear();
    if (components)
    {
        licenceTopics = HelpTopics::licenceCatalogue (directory);
        catalogue = licenceTopics;
        setAction (secondary, Action::showLicenceFiles, I18n::tr ("help.panel.files"));
    }
    else
    {
        catalogue = HelpTopics::guides();
       #if ! JUCE_MAC
        setAction (privacyLink, Action::privacy, I18n::tr ("help.panel.privacy"));
        setAction (licencesLink, Action::licences, I18n::tr ("help.panel.licences"));
       #endif
    }
    for (const auto& topic : catalogue)
    {
        if (! components && (headings.empty() || headings.back()->getText() != topic.group))
        {
            auto& label = *headings.emplace_back (std::make_unique<juce::Label> (topic.group, topic.group));
            label.setJustificationType (juce::Justification::centredLeft);
            navigation.addChildComponent (label);
        }
        auto& row = *rows.emplace_back (std::make_unique<juce::TextButton> (topic.title));
        row.setTitle (topic.title);
        row.addKeyListener (this);
        row.setComponentID (components ? "help.licence." + topic.title : "help.topic." + juce::String (static_cast<int> (topic.id)));
        row.onClick = [this, &row]
        {
            const auto found = std::find (visibleRows.begin(), visibleRows.end(), &row);
            if (found != visibleRows.end()) select (static_cast<int> (found - visibleRows.begin()));
        };
        navigation.addChildComponent (row);
    }
    applyNavigationStyles();
    filter (previous, licenceName);
    if (previous && selection >= 0 && results[static_cast<size_t> (selection)]->id == *previous)
        reading.setViewPosition (scroll);
}

void HelpPanel::applyNavigationStyles()
{
    const juce::String family = isDark ? "studio" : "listening";
    for (auto& label : headings) style (*label, "label." + family + "Section");
    for (auto& row : rows) style (*row, "textButton." + family + "SettingsCategory");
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
    search.setTextToShowWhenEmpty (search.getTitle(), muted);
    style (licence, "textEditor." + family + "ReadOnlyNotice");
    adapter.configureTextEditor (licence);
    applyNavigationStyles();
    style (primary, "textButton." + family + "Primary");
    style (secondary, "textButton." + family);
   #if ! JUCE_MAC
    style (privacyLink, "textButton." + family);
    style (licencesLink, "textButton." + family);
   #endif
    resized();
    repaint();
}

void HelpPanel::open (std::optional<Id> id, bool welcome)
{
    introduction = welcome;
    if (section == Section::privacy)
    {
        if (selection < 0) select (0);
        return;
    }
    if (section == Section::guide && id && (! search.isEmpty() || selection < 0 || results[(size_t) selection]->id != *id))
    {
        search.setText ({}, false);
        filter (id);
    }
    else if (selection < 0 && search.isEmpty()) filter ({});
    repaint();
}

void HelpPanel::focusSearch()
{
    if (section == Section::privacy)
    {
        reading.grabKeyboardFocus();
        return;
    }
    search.grabKeyboardFocus();
    search.selectAll();
}

void HelpPanel::filter (std::optional<Id> id, const juce::String& licenceName)
{
    appliedQuery = search.getText();
    results = HelpTopics::search (appliedQuery, catalogue);
    for (auto* row : visibleRows)
    {
        row->setToggleState (false, juce::dontSendNotification);
        row->setVisible (false);
    }
    visibleRows.clear();
    int index = results.empty() ? -1 : 0;
    for (const auto* item : results)
    {
        auto& row = *rows[static_cast<size_t> (item - catalogue.data())];
        if (item->id == id || (licenceName.isNotEmpty() && item->title == licenceName))
            index = static_cast<int> (visibleRows.size());
        visibleRows.push_back (&row);
        row.setExplicitFocusOrder (static_cast<int> (visibleRows.size()));
        row.setVisible (true);
    }
    topics.setViewPosition (0, 0);
    select (index);
}

void HelpPanel::setAction (juce::TextButton& button, Action kind, const juce::String& label)
{
    button.setButtonText (label);
    button.setTitle (label);
    button.setVisible (true);
    button.onClick = [this, kind] { perform (kind); };
}

void HelpPanel::select (int index)
{
    selection = index;
    const auto* selected = index >= 0 ? results[(size_t) index] : nullptr;
    for (size_t i = 0; i < visibleRows.size(); ++i)
        visibleRows[i]->setToggleState (static_cast<int> (i) == index, juce::dontSendNotification);
    if (section == Section::guide)
    {
        primary.setVisible (false);
        secondary.setVisible (false);
    }
    if (selected && section == Section::guide)
    {
        switch (selected->id)
        {
            case Id::gettingStarted: case Id::playing:
                setAction (primary, Action::addMusic, I18n::tr ("help.panel.add"));
                setAction (secondary, Action::audio, I18n::tr ("help.panel.audio"));
                break;
            case Id::audioSetup: case Id::permissions: setAction (primary, Action::audio, I18n::tr ("help.panel.audio")); break;
            case Id::musicSources: setAction (primary, Action::sources, I18n::tr ("help.panel.sources")); break;
            case Id::noSound: case Id::spatialAudio:
                setAction (primary, Action::signalPath, I18n::tr ("help.panel.signalPath"));
                setAction (secondary, Action::audio, I18n::tr ("help.panel.audio"));
                break;
            case Id::plugins: setAction (primary, Action::plugins, I18n::tr ("help.panel.plugins")); break;
            case Id::shortcuts:
               #if JUCE_MAC
                setAction (primary, Action::shortcuts, I18n::tr ("help.panel.shortcuts"));
               #endif
                break;
            case Id::support:
                setAction (primary, Action::feedback, I18n::tr ("help.panel.github"));
                setAction (secondary, Action::diagnostics, I18n::tr ("help.panel.diagnostics"));
                break;
            case Id::workspace:
                setAction (primary, Action::exportWorkspace, I18n::tr ("help.panel.exportWorkspace"));
                setAction (secondary, Action::importWorkspace, I18n::tr ("help.panel.importWorkspace"));
                break;
            case Id::backup:
                setAction (primary, Action::backup, I18n::tr ("help.panel.backup"));
                setAction (secondary, Action::restore, I18n::tr ("help.panel.restore"));
                break;
            case Id::extensions:
               #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
                setAction (primary, Action::saveSourceExample, I18n::tr ("help.panel.saveExample"));
                setAction (secondary, Action::saveSourceReference, I18n::tr ("help.panel.saveGuide"));
               #endif
                break;
            case Id::privacy: case Id::licences: break;
        }
    }
    licence.setVisible (selected && ! selected->documents.empty());
    if (licence.isVisible())
    {
        licence.setTitle (selected->title);
        licence.setText (HelpTopics::licenceText (*selected), false);
        licence.setCaretPosition (0);
        licence.scrollEditorToPositionCaret (0, 0);
    }
    reading.setVisible (selected && ! licence.isVisible());
    reading.setTitle (selected ? selected->title : I18n::tr ("help.panel.noResults"));
    reading.setDescription (selected ? selected->body : juce::String{});
    reading.setViewPosition (0, 0);
    resized();
    repaint();
}

void HelpPanel::layoutNavigation()
{
    const int width = juce::jmax (1, topics.getWidth() - topics.getScrollBarThickness());
    // TextEditor posts changes asynchronously. Grouping belongs to the displayed results.
    const bool grouped = section == Section::guide && appliedQuery.trim().isEmpty();
    for (auto& label : headings) label->setVisible (grouped);
    int y = 0;
    size_t group = 0;
    const auto startsGroup = [&] (size_t i)
    {
        return grouped && (i == 0 || results[i]->group != results[i - 1]->group);
    };
    for (size_t i = 0; i < visibleRows.size(); ++i)
    {
        if (startsGroup (i))
        {
            if (i > 0) y += inset;
            headings[group++]->setBounds (inset, y, width - inset, groupHeight);
            y += groupHeight;
        }
        visibleRows[i]->setBounds (0, y, width, rowHeight);
        y += rowHeight;
    }
    navigation.setSize (width, juce::jmax (1, y));
    if (selection < 0) return;
    const auto index = static_cast<size_t> (selection);
    auto bounds = visibleRows[index]->getBounds();
    if (startsGroup (index))
        bounds = bounds.withTop (bounds.getY() - groupHeight);
    if (bounds.getY() < topics.getViewPositionY()) topics.setViewPosition (0, bounds.getY());
    else if (bounds.getBottom() > topics.getViewArea().getBottom())
        topics.setViewPosition (0, bounds.getBottom() - topics.getViewHeight());
}

void HelpPanel::resized()
{
    auto area = getLocalBounds();
    if (section != Section::privacy)
    {
        sidebarBounds = area.removeFromLeft (juce::jlimit (238, 284, getWidth() / 4));
        auto side = sidebarBounds.reduced (inset);
        side.removeFromTop (inset);
        search.setBounds (side.removeFromTop (buttonHeight));
        side.removeFromTop (inset);
        if (section == Section::licences)
        {
            secondary.setBounds (side.removeFromBottom (buttonHeight));
            side.removeFromBottom (inset);
        }
       #if ! JUCE_MAC
        else
        {
            auto links = side.removeFromBottom (buttonHeight);
            privacyLink.setBounds (links.removeFromLeft (links.getWidth() / 2));
            licencesLink.setBounds (links);
            side.removeFromBottom (inset);
        }
       #endif
        topics.setBounds (side);
        layoutNavigation();
    }
    content = area.withSizeKeepingCentre (juce::jmin (720, juce::jmax (1, area.getWidth() - 4 * inset)), area.getHeight());
    content.removeFromTop (2 * inset);
    content.removeFromBottom (2 * inset);
    auto page = content;
    page.removeFromTop (section == Section::privacy ? 34 + inset : 56 + inset);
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
    if (section != Section::privacy)
    {
        g.setColour (sidebar);
        g.fillRect (sidebarBounds);
        g.setColour (border);
        g.drawVerticalLine (sidebarBounds.getRight() - 1, 0.0f, (float) getHeight());
    }
    const auto* current = selection >= 0 ? results[(size_t) selection] : nullptr;
    auto title = content;
    if (section == Section::guide)
    {
        g.setColour (muted);
        g.setFont (medium);
        g.drawText (current ? current->group : I18n::tr ("help.panel.search"), title.removeFromTop (22), juce::Justification::centredLeft);
    }
    g.setColour (text);
    g.setFont (heading);
    const auto name = current && introduction && current->id == Id::gettingStarted ? I18n::tr ("help.panel.welcome")
                    : current ? current->title : section != Section::licences ? I18n::tr ("help.panel.noTopics")
                    : catalogue.empty() ? I18n::tr ("help.panel.unavailable") : I18n::tr ("help.panel.noComponents");
    g.drawText (name, title.removeFromTop (34), juce::Justification::centredLeft);
    if (current && section == Section::licences)
    {
        g.setFont (body);
        g.setColour (muted);
        g.drawText (current->body, title.removeFromTop (22), juce::Justification::centredLeft);
    }
    if (! current)
    {
        g.setColour (muted);
        g.setFont (body);
        g.drawText (catalogue.empty() ? I18n::tr ("help.panel.noFiles")
                                      : I18n::tr ("help.panel.tryAgain"), title.removeFromTop (32), juce::Justification::centredLeft);
    }
    if (primary.isVisible())
    {
        g.setColour (border);
        g.drawHorizontalLine (actions.getY(), (float) actions.getX(), (float) actions.getRight());
    }
}

bool HelpPanel::keyPressed (const juce::KeyPress& key, juce::Component* source)
{
    if (key != juce::KeyPress::downKey && key != juce::KeyPress::upKey) return false;
    if (source == &search && search.getText() != appliedQuery) filter ({});
    if (visibleRows.empty()) return true;

    const auto from = source == &search ? selection : source->getExplicitFocusOrder() - 1;
    const auto next = juce::jlimit (0, static_cast<int> (visibleRows.size()) - 1,
                                    from + (key == juce::KeyPress::downKey ? 1 : -1));
    if (next != selection) select (next);
    if (source != &search) visibleRows[(size_t) next]->grabKeyboardFocus();
    return true;
}

bool HelpPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && onClose) { onClose(); return true; }
    if (section == Section::privacy) return false;
    if (licence.hasKeyboardFocus (true))
    {
        if (key == juce::KeyPress::downKey) return licence.scrollUp();
        if (key == juce::KeyPress::upKey) return licence.scrollDown();
    }
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'F')
    {
        focusSearch();
        return true;
    }
    return false;
}

HelpWindow::HelpWindow (JuceSkinAdapter& skin, HelpPanel::Section section, std::function<void (HelpPanel::Action)> action)
    : DocumentWindow (I18n::tr ("help.panel.help"), juce::Colours::black, allButtons, false),
      panel (skin, section, std::move (action))
{
    I18n::bind (*this, [this] { setName (panel.getTitle()); });
    panel.onClose = [this] { closeButtonPressed(); };
    setUsingNativeTitleBar (true);
    setResizable (true, false);
    setResizeLimits (720, 460, 4096, 4096);
    panel.setLookAndFeel (&skin);
    tooltip.setLookAndFeel (&skin);
    setContentNonOwned (&panel, false);
    setSize (section == HelpPanel::Section::privacy ? 720 : 880, 600);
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
    if (auto* focus = juce::Component::getCurrentlyFocusedComponent(); focus && focus != this && ! isParentOf (focus))
        previousFocus = focus;
    else if (! isVisible()) previousFocus = &owner;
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
    const bool restore = isActiveWindow();
    setVisible (false);
    if (restore && previousFocus && previousFocus->isShowing() && previousFocus->getPeer())
    {
        previousFocus->getTopLevelComponent()->toFront (true);
        if (previousFocus && previousFocus->isEnabled()) previousFocus->grabKeyboardFocus();
    }
    previousFocus = nullptr;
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
