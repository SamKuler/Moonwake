#include "app/PlayerController.h"
#include "skin/SkinManager.h"
#include "ui/OnlineMusicPanel.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/TestComponentPeer.h"

namespace
{
juce::TextButton* actionButton (juce::Component& panel, const juce::String& text)
{
    for (auto* child : panel.getChildren())
        if (auto* button = dynamic_cast<juce::TextButton*> (child); button && button->getButtonText() == text)
            return button;
    return nullptr;
}

bool sameActionPixels (const juce::Image& first, const juce::Image& second)
{
    if (first.getBounds() != second.getBounds()) return false;
    for (int y = 0; y < first.getHeight(); ++y)
        for (int x = 0; x < first.getWidth(); ++x)
            if (first.getPixelAt (x, y) != second.getPixelAt (x, y)) return false;
    return true;
}

class SourceActionHierarchyTests final : public juce::UnitTest
{
public:
    SourceActionHierarchyTests() : UnitTest ("Source action hierarchy", "ui") {}
    void runTest() override
    {
        const auto root = juce::File ("/tmp").getChildFile ("moonwake-action-roles-" + juce::Uuid().toString());
        expect (root.createDirectory().wasOk());
        juce::ScopeGuard cleanup ([&] { root.deleteRecursively(); });
        SkinManager manager;
        SkinValidationReport report;
        const auto ready = manager.initialise (root.getChildFile ("skins"), report);
        expect (ready, report.toText());
        if (! ready) return;
        auto active = manager.activeSession();
        const auto normal = active;
        active->animations().setReduceMotionEnabled (true);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { active->compiledSkin()->resolveStyle (target, style),
                &active->animations(), active.get(), false, active.get() };
        }, renderer);
        PluginScannerConfiguration scanner;
        scanner.candidateProvider = [] (const juce::String&, const juce::FileSearchPath&) { return juce::StringArray {}; };
        PlayerController player (std::make_unique<LibraryAudioBackend>(), scanner, root.getChildFile ("art"),
            root.getChildFile ("audio"), MusicSourceStore (root.getChildFile ("sources.xml")));
        TestUiRoot host;
        host.setLookAndFeel (&adapter);
        host.setSize (720, 300);
        host.addToDesktop (0);
        host.setVisible (true);
        OnlineMusicPanel online (player, adapter);
        host.addAndMakeVisible (online);
        online.setBounds (host.getLocalBounds());
        auto* import = actionButton (online, "Import extension");
        auto* manage = actionButton (online, "Music sources");
        expect (import != nullptr && manage != nullptr);
        if (! import || ! manage) return;
        const auto captureRoot = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_ACTION_CAPTURE_DIR", {});
        for (const auto& theme : { juce::String ("listening"), juce::String ("studio") })
        {
            beginTest ("Empty catalogue primary and secondary actions have normal-state surfaces: " + theme);
            active = normal;
            online.getProperties().set (JuceSkinAdapter::styleProperty, "onlineCatalog." + theme);
            online.resized();
            expect (import->isShowing() && manage->isShowing());
            const auto primary = import->createComponentSnapshot (import->getLocalBounds());
            const auto secondary = manage->createComponentSnapshot (manage->getLocalBounds());
            const auto primaryFill = primary.getPixelAt (4, primary.getHeight() / 2);
            const auto secondaryFill = secondary.getPixelAt (4, secondary.getHeight() / 2);
            expect (primaryFill.getAlpha() > 200 && secondaryFill.getAlpha() > 200,
                    "Both actions remain recognisable before hover or keyboard focus");
            expect (primaryFill != secondaryFill, "Import and source management have distinct hierarchy");
            if (captureRoot.isNotEmpty())
            {
                juce::Image image (juce::Image::ARGB, host.getWidth(), host.getHeight(), true);
                juce::Graphics g (image);
                g.fillAll (theme == "studio" ? juce::Colour (0xff242424) : juce::Colour (0xfff4f4f4));
                g.drawImageAt (host.createComponentSnapshot (host.getLocalBounds()), 0, 0);
                const auto file = juce::File (captureRoot).getChildFile ("online-empty-" + theme + ".png");
                file.getParentDirectory().createDirectory();
                file.deleteFile();
                auto stream = file.createOutputStream();
                expect (stream != nullptr && juce::PNGImageFormat().writeImageToStream (image, *stream));
            }

            beginTest ("Shared secondary actions have boundaries while navigation keeps its quiet normal state: " + theme);
            const auto render = [&] (const juce::String& style)
            {
                juce::TextButton button ("Action");
                button.setLookAndFeel (&adapter);
                button.getProperties().set (JuceSkinAdapter::styleProperty, style);
                button.setSize (140, 32);
                auto image = button.createComponentSnapshot (button.getLocalBounds());
                button.setLookAndFeel (nullptr);
                return image;
            };
            expect (render ("textButton." + theme + "Neutral").getPixelAt (4, 16).getAlpha() > 200);
            expectEquals (static_cast<int> (render ("textButton." + theme + "Page").getPixelAt (4, 16).getAlpha()), 0);

            beginTest ("Older online skins without role slots render both actions through their existing action style: " + theme);
            auto legacySkin = std::make_shared<CompiledSkin> (*normal->compiledSkin());
            auto& slots = legacySkin->renderers.at ("onlineCatalog." + theme).slotStyles;
            slots.erase ("action.primary");
            slots.erase ("action.secondary");
            const auto fallback = slots.at ("action");
            active = std::make_shared<SkinSession> (legacySkin, false);
            active->animations().setReduceMotionEnabled (true);
            online.resized();
            for (auto* button : { import, manage })
            {
                const auto actual = button->createComponentSnapshot (button->getLocalBounds());
                juce::TextButton reference (button->getButtonText());
                reference.setLookAndFeel (&adapter);
                reference.getProperties().set (JuceSkinAdapter::styleProperty, fallback);
                reference.setSize (button->getWidth(), button->getHeight());
                expect (sameActionPixels (actual, reference.createComponentSnapshot (reference.getLocalBounds())));
                reference.setLookAndFeel (nullptr);
            }
        }
        beginTest ("Both empty-state actions preserve their intended source-management destination");
        int imports = 0, management = 0;
        online.onManageSources = [&] (bool importing) { importing ? ++imports : ++management; };
        import->onClick();
        manage->onClick();
        expectEquals (imports, 1);
        expectEquals (management, 1);
        host.setLookAndFeel (nullptr);
    }
};
SourceActionHierarchyTests sourceActionHierarchyTests;
}
