#include "ui/settings/MusicDirectoriesPanel.h"
#include "i18n/TranslationManager.h"
#include "ui/settings/SettingsSkinContext.h"

namespace
{
class MusicDirectoriesPanelTests final : public juce::UnitTest
{
public:
    MusicDirectoriesPanelTests() : UnitTest ("MusicDirectoriesPanel", "skin") {}
    void runTest() override
    {
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([] (const auto&, auto, const auto&) { return JuceSkinAdapter::RuntimeBinding {}; }, renderer);
        MusicDirectoriesPanel panel (adapter);
        juce::Component host;
        panel.addTo (host);
        SkinComponentBindings bindings;
        SkinValidationReport report;
        panel.bind (bindings, report);
        const auto button = [&] (const char* id) { return dynamic_cast<juce::TextButton*> (bindings.find (id)); };
        auto* list = dynamic_cast<juce::ListBox*> (bindings.find ("settings.music.directories"));
        auto* automatic = dynamic_cast<juce::ToggleButton*> (bindings.find ("settings.music.automatic"));
        auto* exclusions = dynamic_cast<juce::TextEditor*> (bindings.find ("settings.music.exclusions"));
        beginTest ("registered folders are visible rows with stable selection and independent automatic state");
        expect (! report.hasErrors(), report.toText());
        expect (list != nullptr && automatic != nullptr && exclusions != nullptr);
        if (list == nullptr || automatic == nullptr || exclusions == nullptr) return;
        const MusicDirectory first { "one", juce::File ("/music/first"), true };
        const MusicDirectory second { "two", juce::File ("/music/second"), false, { "Demos" } };
        panel.refresh ({ first, second });
        expectEquals (list->getListBoxModel()->getNumRows(), 2);
        list->selectRow (1);
        expectEquals (panel.selectedDirectoryId(), juce::String ("two"));
        expect (! automatic->getToggleState());
        panel.refresh ({ second, first });
        expectEquals (panel.selectedDirectoryId(), juce::String ("two"));
        expectEquals (list->getSelectedRow(), 0);
        expectEquals (exclusions->getText(), juce::String ("Demos"));
        juce::String edited;
        juce::StringArray patterns;
        panel.onExclusionsChanged = [&] (const auto& id, const auto& value) { edited = id; patterns = value; };
        exclusions->setText ("Demos;*.rough.wav");
        exclusions->onReturnKey();
        expectEquals (edited, second.id);
        expect (patterns == juce::StringArray { "Demos", "*.rough.wav" });
        juce::String removed, changed;
        bool monitored = false;
        panel.onRemove = [&] (const auto& id) { removed = id; };
        panel.onAutomaticChanged = [&] (const auto& id, bool enabled) { changed = id; monitored = enabled; };
        button ("settings.music.remove")->onClick();
        expectEquals (removed, juce::String ("two"));
        automatic->setToggleState (true, juce::dontSendNotification);
        automatic->onClick();
        expectEquals (changed, juce::String ("two"));
        expect (monitored);
        beginTest ("folder collection actions precede the list and selected folder controls follow it");
        for (const int width : { 320, 640 })
        {
            host.setSize (width, 300);
            panel.layoutInSources (host, host);
            auto* add = button ("settings.music.add");
            auto* scan = button ("settings.music.scan");
            auto* remove = button ("settings.music.remove");
            auto* status = bindings.find ("settings.music.status");
            for (auto* control : std::initializer_list<juce::Component*> { add, scan, remove, automatic, exclusions })
            {
                expectEquals (control->getHeight(), 32);
                expect (host.getLocalBounds().contains (control->getBounds()));
            }
            expect (add->getBottom() <= list->getY() && scan->getBottom() <= status->getY());
            expect (status->getBottom() <= list->getY());
            expect (automatic->getY() >= list->getBottom() && remove->getY() >= list->getBottom());
            expect (scan->getExplicitFocusOrder() < list->getExplicitFocusOrder());
            expect (list->getExplicitFocusOrder() < automatic->getExplicitFocusOrder());
            expect (automatic->getExplicitFocusOrder() < remove->getExplicitFocusOrder());
            expect (! automatic->getBounds().intersects (remove->getBounds()));
        }
        beginTest ("scan state prevents conflicting edits and exposes cancellation");
        panel.setScanStatusProvider (true, [] { return I18n::tr ("player.checkingMusicFolders"); });
        expect (! button ("settings.music.add")->isEnabled());
        expect (! button ("settings.music.scan")->isEnabled());
        expect (! button ("settings.music.remove")->isEnabled());
        expect (! automatic->isEnabled());
        expect (! exclusions->isEnabled());
        expect (button ("settings.music.cancel")->isEnabled());
        int cancelled = 0;
        panel.onCancel = [&] { ++cancelled; };
        button ("settings.music.cancel")->onClick();
        expectEquals (cancelled, 1);
        panel.setScanStatusProvider (false, [] { return I18n::tr ("status.scanComplete") + "/Music/Example"; });
        const auto originalLanguage = I18n::currentLanguage();
        for (const auto locale : { I18n::Language::japanese, I18n::Language::french })
        {
            I18n::setLanguage (locale);
            auto* status = dynamic_cast<juce::Label*> (bindings.find ("settings.music.status"));
            expect (status != nullptr);
            if (status != nullptr)
            {
                expectEquals (status->getText(), I18n::tr ("status.scanComplete") + "/Music/Example");
                expectEquals (status->getTooltip(), status->getText());
            }
        }
        I18n::setLanguage (originalLanguage);
        panel.refresh ({});
        expect (panel.selectedDirectoryId().isEmpty());
        expect (! button ("settings.music.remove")->isEnabled());
        expect (! button ("settings.music.scan")->isEnabled());
        expect (button ("settings.music.add")->isEnabled());
        beginTest ("directory slot context exposes declared metadata only");
        expect (SettingsSkinContext::directoryListValue ("directory.automatic", 0, "one", "first", "/music/first", true)
            == std::optional<SkinExpressionValue> (true));
        expect (! SettingsSkinContext::directoryListValue ("directory.secret", 0, "one", "first", "/music/first", true));
    }
};
static MusicDirectoriesPanelTests musicDirectoriesPanelTests;
}
