#include "ui/MainComponent.h"
#include "ui/NativeWindowAppearance.h"
#include "ui/ConsoleKnob.h"
#include "ui/InteractiveEqDisplay.h"
#include "ui/ObjectInspector.h"
#include "ui/SpatialControls.h"
#include "ui/SignalPath.h"
#include "ui/ConsoleStripComponent.h"
#include "ui/ConsoleLayout.h"
#include "ui/ConsoleActions.h"
#include "i18n/TranslationManager.h"
#include "app/ProductPaths.h"
#include "skin/SkinBuiltInPackages.h"
#include "skin/SkinCompiler.h"
#include "audio/AppleSpatialMixer.h"
#include "plugins/PluginScanProcess.h"
#include "fixtures/LibraryAudioBackend.h"
#include "fixtures/SystemAudioFeed.h"
#include "fixtures/TestComponentPeer.h"
#include "fixtures/TestProfile.h"
#if MOONWAKE_OBJECT_AUDIO
#include "fixtures/ObjectAudioProgramme.h"
#endif

namespace
{
juce::Button* signalStage (juce::Component& views, const juce::String& name)
{
    auto* path = views.findChildWithID ("console.path");
    return path ? dynamic_cast<juce::Button*> (path->findChildWithID ("console.path." + name)) : nullptr;
}

class OfflineNowPlayingBridge final : public NowPlayingBridge
{
public:
    void setCommandHandler (CommandHandler) override {}
    void publish (const NowPlayingSnapshot&) override {}
    void clear() override {}
};

std::shared_ptr<const CompiledSkin> stripTestSkin (SkinValidationReport& report, const SkinPackage& base,
                                                  const std::shared_ptr<const CompiledSkin>& foundation)
{
    const auto index = juce::JSON::parse (R"({
        "channelMixer":{"probe":{"renderer":"components/mixer.json","slots":{"master.levels":"outputStage.consoleLevels"}}},
        "surface":{},"label":{},"textButton":{},"toggleButton":{},"linearSlider":{},"progressBar":{}
    })");
    std::vector<SkinPackage::EmbeddedFile> files;
    const auto add = [&] (const juce::String& path, const juce::String& text)
    {
        files.push_back ({ path, { text.toRawUTF8(), text.getNumBytesAsUTF8() } });
    };
    add ("manifest.json", R"({
        "skinApi":1,"id":"test.strip","name":"Strip","version":"1.0.0","minAppVersion":"0.14.0",
        "author":{"name":"Tests"},"extends":"builtin.foundation","capabilities":["tokens","renderers"],
        "entrypoints":{"tokens":"tokens.json","components":"components/index.json"}
    })");
    add ("tokens.json", R"({"metrics":{"console.masterWidth":138,"console.stripWidth":82,"console.faderWidth":32,
        "console.routeHeight":29,"console.insertHeight":24,"console.gutterWidth":60,"console.stripGap":5}})");
    add ("components/mixer.json", base.readText ("components/channelMixer-console.json", report));
    const auto slot = [&] (const juce::String& key, std::initializer_list<std::pair<juce::String, juce::String>> colours)
    {
        const auto target = *skinRenderSlotTarget (SkinRenderTarget::channelMixer, key);
        const auto name = key.replaceCharacter ('.', '_');
        const auto file = "components/" + name + ".json";
        index[juce::Identifier (target)].getDynamicObject()->setProperty (name, file);
        index["channelMixer"]["probe"]["slots"].getDynamicObject()->setProperty (key, target + "." + name);
        juce::String body = "{\"apiVersion\":1,\"target\":\"" + target + "\",\"layers\":[";
        int n = 0;
        for (const auto& [condition, colour] : colours)
            body += "{\"id\":\"pixel" + juce::String (++n) + "\",\"type\":\"rect\",\"frame\":{\"anchor\":\"bounds\"},"
                    "\"fill\":\"#" + colour + "\",\"visible\":{\"$expr\":\"" + condition + "\"}},";
        add (file, body + R"({"id":"focus","type":"rect","frame":{"anchor":"bounds","inset":1},
            "visible":{"$context":"state.focused"},"fill":"#00000000","stroke":{"color":"#FFFFFF","width":2}}]})");
    };
    slot ("strip.surface", { { "strip.mode == 'compact'", "EE0000" }, { "strip.mode == 'overview'", "00CC00" },
                             { "strip.kind == 'aux'", "EEDD00" } });
    slot ("master.surface", { { "strip.kind == 'master' and state.selected", "DD00AA" } });
    slot ("strip.namePlate", { { "strip.part == 'namePlate' and state.selected", "813172" } });
    slot ("strip.role", { { "strip.part == 'role' and text.primary != ''", "813173" },
                            { "strip.part == 'roleIcon' and strip.kind == 'master'", "813174" },
                            { "strip.part == 'busBadge' and text.primary == 'AUX'", "813175" } });
    slot ("strip.insertWell", { { "strip.part == 'insertWell'", "813176" } });
    slot ("strip.divider", { { "strip.part == 'headerDivider'", "813177" },
                              { "strip.part == 'faderDivider'", "813178" },
                              { "strip.part == 'selectionMark' and state.selected", "813179" },
                              { "strip.part == 'dropEdge' and strip.dropTarget", "81317D" } });
    slot ("view.icon", { { "icon.name == 'reload' and icon.path != ''", "164AA0" } });
    slot ("strip.name", { { "text.primary != ''", "00AACC" }, { "strip.selected", "00EECC" } });
    slot ("strip.gain", { { "strip.part == 'gain'", "FF7700" }, { "strip.part == 'trim'", "FF8800" },
                          { "strip.part == 'sendLevel'", "FF9900" }, { "not state.enabled", "777777" } });
    slot ("strip.peak", { { "text.primary != ''", "BBAAFF" } });
    slot ("strip.action", { { "strip.part == 'dim'", "6600DD" }, { "strip.part == 'mono'", "7700DD" },
                            { "strip.part == 'addInsert'", "8800DD" }, { "state.selected", "9900DD" },
                            { "strip.dropTarget", "00EE44" } });
    slot ("strip.route", { { "strip.part == 'output' and text.primary != ''", "AABBFF" } });
    slot ("strip.sendSlot", { { "strip.part == 'addSend' and strip.empty", "FFBBCC" }, { "strip.part == 'send'", "AA4400" } });
    slot ("strip.insertSlot", { { "strip.empty and strip.part == 'addInsert'", "BB4400" },
        { "strip.part == 'insert' and insert.name == 'Test Delay' and not insert.available and not state.enabled", "AA6644" },
        { "strip.part == 'insertPower' and insert.bypassed and state.selected", "8899AA" },
        { "strip.part == 'insertMenu'", "8844EE" },
        { "insert.tile and strip.part == 'insert' and text.primary == 'TD'", "00AAFF" },
        { "strip.dropTarget", "00EE44" } });
    slot ("strip.sendGain", { { "strip.part == 'sendGain' and value.minimum == -60 and value.maximum == 6", "EE9955" } });
    slot ("strip.solo", { { "strip.part == 'solo'", "CC88EE" } });
    slot ("strip.mute", { { "strip.part == 'mute'", "EE88CC" } });
    slot ("strip.meter", { { "strip.part == 'meter' and strip.kind == 'master'", "F0AA99" } });
    slot ("strip.vu", {
        { "strip.part == 'vu' and value.normalized == 0", "937114" },
        { "value.display == 'L' and value.normalized > 0.70 and value.normalized < 0.71", "937115" },
        { "value.display == 'R' and value.normalized == 1", "937116" },
        { "value.display == 'L' and value.normalized > 0.35 and value.normalized < 0.36", "937117" },
        { "value.display == 'R' and value.normalized > 0.70 and value.normalized < 0.71", "937118" } });
    slot ("strip.fader", { { "value.minimum == -60 and value.maximum == 6 and value.display != ''", "223344" },
        { "state.pressed", "335577" }, { "state.dragging", "AA99EE" }, { "not state.enabled", "777777" } });
    add ("components/index.json", juce::JSON::toString (index));
    auto package = SkinPackage::fromEmbedded ("strip", std::move (files), report);
    return package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
}

class StripSkinTests final : public juce::UnitTest
{
public:
    StripSkinTests() : UnitTest ("Console strip skin", "skin") {}

    void runTest() override
    {
        beginTest ("Insert labels keep product and model when the manufacturer and format exceed the available width");
        {
            ConsolePalette palette;
            auto plugins = std::make_shared<ConsolePalette::PluginMap>();
            plugins->emplace ("eq", ConsolePalette::PluginInfo { "filter", "Acme", "VST3" });
            palette.plugins = plugins;
            const juce::Font font { juce::FontOptions (13.f) };
            const juce::String name = "Acme Pro EQ 2 (VST3)";
            const auto width = juce::GlyphArrangement::getStringWidthInt (font, "Pro EQ 2");
            expectEquals (palette.insertLabel ("eq", name, font, width), juce::String ("Pro EQ 2"));
            expectEquals (palette.insertLabel ("eq", name, font, 400), name);
            expectEquals (palette.insertLabel ("eq", "AcmeVerb", font, 12), juce::String ("AcmeVerb"));
        }
        beginTest ("Independent slot colours survive overview thresholds and selected channels");
        const auto isolated = ProductPaths::isolatedProfile();
        SkinValidationReport report;
        const auto base = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::foundation, report);
        const auto foundation = base ? SkinCompiler::compile (*base, {}, report) : nullptr;
        expect (foundation != nullptr, report.toText());
        if (! foundation) return;
        const auto skin = stripTestSkin (report, *base, foundation);
        expect (skin != nullptr, report.toText());
        if (! skin) return;
        SkinSession session (skin, false);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& style)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, style), nullptr, &session, true, &session };
        }, renderer);
        PlayerController player (std::make_unique<LibraryAudioBackend>());
        const auto aux = player.createVirtualChannel (ConsoleBusRole::aux, ConsoleBusFormat::stereo, "Plate");
        expect (aux.isNotEmpty());
        expect (player.addChannelSend ("speaker.L", { juce::Uuid().toString(), aux, -12.0f, ConsoleSendTap::preFader }).wasOk());
        ConsoleMixerComponent mixer (player);
        mixer.getProperties().set (JuceSkinAdapter::styleProperty, "channelMixer.probe");
        mixer.setLookAndFeel (&adapter);
        const juce::ScopeGuard clearStyle { [&] { mixer.setLookAndFeel (nullptr); } };
        mixer.setSize (796, 420);
        mixer.refresh (OutputLayout::stereo, 48000);
        const auto find = [] (auto&& self, juce::Component& root, const auto& match) -> juce::Component*
        {
            for (auto* child : root.getChildren())
            {
                if (match (*child)) return child;
                if (auto* result = self (self, *child, match)) return result;
            }
            return nullptr;
        };
        const auto strip = [&] (const juce::String& id)
        {
            return dynamic_cast<ConsoleStripComponent*> (find (find, mixer, [&] (juce::Component& c)
            {
                auto* s = dynamic_cast<ConsoleStripComponent*> (&c);
                return s && s->id == id;
            }));
        };
        auto* left = strip ("speaker.L");
        auto* right = strip ("speaker.R");
        auto* master = strip ("master");
        auto* bus = strip (aux);
        expect (left && right && master && bus);
        if (!left || !right || !master || !bus) return;
        const auto item = [&] (juce::Component& root, const juce::String& title)
        {
            return find (find, root, [&] (juce::Component& c)
            {
                if (! c.isVisible()) return false;
                if (auto* button = dynamic_cast<juce::Button*> (&c); button && button->getButtonText() == title) return true;
                return c.getTitle() == title;
            });
        };
        const auto check = [&] (juce::Component* c, juce::uint32 rgb, bool body = false)
        {
            if (! c || ! c->isVisible() || c->getLocalBounds().isEmpty())
            {
                expect (false, "Missing visible component for " + juce::String::toHexString (rgb));
                return;
            }
            juce::Image image (juce::Image::ARGB, c->getWidth(), c->getHeight(), true, juce::SoftwareImageType());
            juce::Graphics g (image);
            if (body) c->paint (g); else c->paintEntireComponent (g, true);
            const auto actual = image.getPixelAt (body ? 1 : image.getWidth() / 2, image.getHeight() / 2);
            const juce::Colour expected (0xff000000u | rgb);
            expect (actual == expected, c->getTitle() + " at " + mixer.getBounds().toString()
                    + " expected " + expected.toString() + ", got " + actual.toString());
        };
        for (const auto size : { juce::Point (796, 420), juce::Point (796, 600), juce::Point (369, 460),
                                 juce::Point (370, 460), juce::Point (370, 459), juce::Point (796, 600) })
        {
            mixer.setSize (size.x, size.y);
            const bool overview = size.x >= 370 && size.y >= 460;
            for (auto* channel : { left, right, master, bus })
            {
                check (channel, channel == master ? 0xdd00aa : channel == bus ? 0xeedd00 : overview ? 0x00cc00 : 0xee0000, true);
                check (item (*channel, "Fader gain in dB"), 0xff7700);
                check (item (*channel, "Clear peak"), 0xbbaaff);
                check (find (find, *channel, [&] (juce::Component& c)
                {
                    auto* label = dynamic_cast<juce::Label*> (&c);
                    return label && label->getText() == player.getConsoleState().findChannel (channel->id)->name;
                }), channel == master ? 0x00eecc : 0x00aacc);
                if (overview) check (item (*channel, "Input trim and polarity"), 0xff8800);
            }
            check (item (*right, "Add insert"), overview ? 0xbb4400 : 0x8800dd);
        }
        expectEquals (master->getWidth(), 138);
        expectEquals (right->getX() - left->getRight(), 5);
        check (item (*right, "Add send"), 0xffbbcc);
        check (item (*right, "M"), 0xee88cc);
        check (item (*right, "S"), 0xcc88ee);
        check (item (*master, "Open audio device settings"), 0xaabbff);
        check (item (*master, "Dim"), 0x6600dd);
        check (item (*master, "Mono"), 0x7700dd);
        player.setMasterDim (true);
        master->refresh();
        check (item (*master, "Dim"), 0x9900dd);
        check (item (*left, "Send level to Plate"), 0xff9900);

        beginTest ("An explicit toolbar renderer draws the semantic icon in its own button body");
        juce::TextButton action ("Reload");
        action.setLookAndFeel (&adapter);
        action.setVisible (true);
        ConsoleActions::Toolbar (adapter, mixer, false).apply (action, "reload");
        action.setSize (ConsoleActions::width (action, 90), 32);
        expectEquals (action.getWidth(), 32);
        check (&action, 0x164aa0);
        action.setLookAndFeel (nullptr);

        beginTest ("Strip decoration slots reach the visible regions in each layout");
        const auto checkParts = [&] (ConsoleStripComponent& channel, std::initializer_list<juce::uint32> expected)
        {
            juce::Image image (juce::Image::ARGB, channel.getWidth(), channel.getHeight(), true, juce::SoftwareImageType());
            juce::Graphics graphics (image);
            channel.paintEntireComponent (graphics, true);
            std::map<juce::uint32, int> pixels;
            for (auto rgb : expected) pixels.emplace (0xff000000u | rgb, 0);
            for (int y = 0; y < image.getHeight(); ++y)
                for (int x = 0; x < image.getWidth(); ++x)
                    if (auto it = pixels.find (image.getPixelAt (x, y).getARGB()); it != pixels.end()) ++it->second;
            for (auto [colour, count] : pixels)
                expect (count > 4, channel.id + " missing decoration " + juce::String::toHexString (colour));
        };
        checkParts (*master, { 0x813172, 0x813173, 0x813174, 0x813176 });
        mixer.setSize (796, 420);
        checkParts (*master, { 0x813177, 0x813178, 0x813179 });
        checkParts (*bus, { 0x813175 });
        mixer.setSize (796, 600);

        beginTest ("A skin receives calibrated left and right VU deflections independently of the peak rails");
        mixer.setMasterMeterMode (OutputStageComponent::MeterMode::peak, true);
        OutputMeterReadings vuSignal;
        vuSignal.available = true;
        vuSignal.channels = 2;
        vuSignal.vu[0] = juce::Decibels::decibelsToGain (-18.f);
        vuSignal.vu[1] = juce::Decibels::decibelsToGain (-12.f);
        mixer.masterMeter().setMeterReadings (vuSignal);
        player.setVuReferenceDb (-18);
        checkParts (*left, { 0x937114 });
        checkParts (*bus, { 0x937114 });
        checkParts (*master, { 0x937115, 0x937116, 0xf0aa99 });
        player.setVuReferenceDb (-12);
        checkParts (*master, { 0x937117, 0x937118, 0xf0aa99 });
        player.setVuReferenceDb (-18);
        mixer.setMasterMeterMode (OutputStageComponent::MeterMode::rms, false);

        beginTest ("Keyboard focus and pointer movement invalidate the affected strip labels and captions");
        {
            TestUiRoot host;
            host.setSize (mixer.getWidth(), mixer.getHeight());
            host.addToDesktop (0);
            host.addAndMakeVisible (mixer);
            host.setVisible (true);
            auto* peer = dynamic_cast<TestComponentPeer*> (host.getPeer());
            expect (peer != nullptr);
            if (! peer) return;
            juce::RectangleList<int> dirty;
            peer->onRepaint = [&] (juce::Rectangle<int> area) { dirty.add (area); };
            const juce::ScopeGuard stop { [&] { peer->onRepaint = {}; } };
            for (const auto* title : { "Input trim and polarity", "Fader gain in dB" })
            {
                auto* field = item (*master, title);
                expect (field != nullptr);
                if (! field) continue;
                const auto centre = host.getLocalPoint (field, field->getLocalBounds().getCentre());
                dirty.clear();
                field->grabKeyboardFocus();
                expect (field->hasKeyboardFocus (false) && dirty.containsPoint (centre), title);
                dirty.clear();
                field->moveKeyboardFocusToSibling (true);
                expect (! field->hasKeyboardFocus (true) && dirty.containsPoint (centre), title);
            }
        }

        beginTest ("The fader distinguishes press, movement, release and disabled input");
        auto* fader = find (find, *right, [&] (juce::Component& c)
        {
            return c.getParentComponent() == right && dynamic_cast<juce::Slider*> (&c);
        });
        expect (fader != nullptr);
        if (! fader) return;
        expectEquals (fader->getWidth(), 32);
        const auto event = [&] (int delta)
        {
            auto start = fader->getLocalBounds().toFloat().getCentre();
            auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), start.translated (0, static_cast<float> (delta)),
                juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier),
                0, 0, 0, 0, 0, fader, fader, now, start, now, 1, delta != 0);
        };
        check (fader, 0x223344);
        fader->mouseDown (event (0));
        check (fader, 0x335577);
        fader->mouseDrag (event (12));
        check (fader, 0xaa99ee);
        fader->mouseUp (event (12));
        check (fader, 0x223344);
        expectWithinAbsoluteError (player.getConsoleState().findChannel ("speaker.R")->faderDb, -0.4f, 0.001f);
        right->setEnabled (false);
        check (fader, 0x777777);
        check (item (*right, "Fader gain in dB"), 0x777777);
        right->setEnabled (true);

        beginTest ("Each physical channel retains a separate Master meter at narrow overview width");
        mixer.setSize (370, 460);
        for (const auto layout : { OutputLayout::nineOneSix, OutputLayout::sevenOneTwo, OutputLayout::fiveOneTwo,
                                   OutputLayout::fiveOne, OutputLayout::stereo })
        {
            const int outputs = getChannelCount (layout);
            expect (player.setOutputLayout (layout).isEmpty(), player.getLastStatusMessage());
            mixer.masterMeter().setState (layout, WorkspaceMode::studio, false, {}, {}, outputs, {});
            mixer.refresh (layout, 48000);
            const auto area = master->overviewMeter();
            expect (area.getHeight() > 0 && master->getLocalBounds().contains (area), toString (layout));
            juce::Image image (juce::Image::ARGB, master->getWidth(), master->getHeight(), true, juce::SoftwareImageType());
            juce::Graphics graphics (image);
            master->paint (graphics);
            int rails = 0;
            bool inside = false;
            for (int x = area.getX(); x < area.getRight(); ++x)
            {
                const bool coloured = image.getPixelAt (x, area.getCentreY()) == juce::Colour (0xfff0aa99);
                if (! inside && coloured) ++rails;
                inside = coloured;
            }
            expectEquals (rails, outputs, toString (layout));
        }
        mixer.setSize (796, 600);

        beginTest ("Unavailable inserts expose independent power, menu, overflow, tile and drop states");
        StateRestoreResult saved;
        auto& state = saved.state.emplace();
        state.console = player.getConsoleState();
        // Master owns an effect graph even when every restored plug-in is unavailable.
        auto& chain = state.console.findChannel ("master")->inserts;
        for (int i = 0; i < 12; ++i)
            chain.setBypassed (chain.addSlot ("Test Delay", "missing-delay"), true);
        auto* track = state.console.findChannel ("speaker.L");
        for (int i = 0; i < 4; ++i)
        {
            track->inserts.addSlot ("Test Delay", "missing-delay");
            track->sends.push_back ({ juce::Uuid().toString(), aux, -12.f });
        }
        expect (player.applyPreparedState (std::move (saved)));
        mixer.refresh (OutputLayout::stereo, 48000);
        auto* first = item (*master, "Insert 1");
        expect (first != nullptr);
        if (! first) return;
        auto* title = item (*first, "Test Delay (bypassed)");
        check (title, 0xaa6644);
        check (item (*first, "Enable Test Delay"), 0x8899aa);
        check (item (*first, "Insert options for Test Delay"), 0x8844ee);
        auto* slotView = first->findParentComponentOfClass<juce::Viewport>();
        expect (slotView && slotView->getViewHeight() < slotView->getViewedComponent()->getHeight());
        beginTest ("Scrolling an insert rack leaves the same strip's send rack in place");
        auto* leftSlot = item (*left, "Insert 1");
        auto* leftSend = item (*left, "Send level to Plate");
        if (!leftSlot || !leftSend) { expect (false, "Missing strip controls"); return; }
        auto* effectsView = leftSlot->findParentComponentOfClass<juce::Viewport>();
        auto* sendsView = leftSend->findParentComponentOfClass<juce::Viewport>();
        if (!effectsView || !sendsView) { expect (false, "Missing rack viewport"); return; }
        sendsView->setViewPosition (0, 10);
        effectsView->setViewPosition (0, 20);
        expectEquals (sendsView->getViewPositionY(), 10);
        expectEquals (effectsView->getViewPositionY(), 20);
        auto* tiles = dynamic_cast<juce::Button*> (mixer.findChildWithID ("console.insertTiles"));
        expect (tiles != nullptr);
        if (! tiles) return;
        tiles->onClick();
        check (title, 0x00aaff);
        const auto& inserts = player.getConsoleState().findChannel ("master")->inserts;
        const auto firstId = inserts.getSlot (0)->id;
        const auto thirdId = inserts.getSlot (2)->id;
        auto data = juce::JSON::parse (R"({"type":"consoleInsert","channel":"master","copy":true})");
        data.getDynamicObject()->setProperty ("slot", firstId);
        juce::DragAndDropTarget::SourceDetails drag (data, first, master->getLocalPoint (first, first->getLocalBounds().getCentre()));
        master->itemDragEnter (drag);
        check (title, 0x00ee44);
        master->itemDragExit (drag);
        check (title, 0x00aaff);

        beginTest ("A scrolled insert drag highlights the destination under the pointer");
        auto* names = dynamic_cast<juce::Button*> (mixer.findChildWithID ("console.insertNames"));
        if (!names || !slotView) { expect (false, "Missing insert controls"); return; }
        names->onClick();
        auto* seventh = item (*master, "Insert 7");
        if (!seventh) { expect (false, "Missing seventh insert"); return; }
        slotView->setViewPosition (0, seventh->getY() - slotView->getViewHeight() / 3);
        drag.localPosition = master->getLocalPoint (seventh, seventh->getLocalBounds().getCentre());
        master->itemDragEnter (drag);
        check (item (*seventh, "Test Delay (bypassed)"), 0x00ee44);
        master->itemDragExit (drag);
        slotView->setViewPosition (0, 0);
        mixer.setSize (796, 420);
        check (right, 0xee0000, true);
        check (title, 0xaa6644);
        check (item (*left, "Send level to Plate"), 0xee9955);

        beginTest ("A move previews the row that will follow the insert after removal, a copy keeps the source");
        mixer.onError = [this] (const juce::String& message) { expect (false, message); };
        auto* second = item (*master, "Insert 2");
        auto* third = item (*master, "Insert 3");
        expect (second && third);
        if (! second || ! third) return;
        auto* secondTitle = item (*second, "Test Delay (bypassed)");
        auto* thirdTitle = item (*third, "Test Delay (bypassed)");
        drag.localPosition = master->getLocalPoint (second, second->getLocalBounds().getCentre());
        master->itemDragEnter (drag);
        check (secondTitle, 0x00ee44);
        check (thirdTitle, 0xaa6644);
        data.getDynamicObject()->setProperty ("copy", false);
        master->itemDragMove (drag);
        check (secondTitle, 0xaa6644);
        check (thirdTitle, 0x00ee44);
        master->itemDropped (drag);
        expectEquals (inserts.getSlot (1)->id, firstId);
        expectEquals (inserts.getSlot (2)->id, thirdId);
        check (thirdTitle, 0xaa6644);
        master->refresh();
        drag.localPosition = { master->getWidth() / 2, master->getHeight() - 1 };
        master->itemDragEnter (drag);
        check (item (*master, "Add insert"), 0x00ee44);
        master->itemDropped (drag);
        expectEquals (inserts.getSlot (inserts.size() - 1)->id, firstId);

        beginTest ("A clipped insert destination stays marked at the visible edge of the scrolling rack");
        master->refresh();
        mixer.setSize (796, 380);
        auto* start = item (*master, "Insert 1");
        auto* rack = start ? start->findParentComponentOfClass<juce::Viewport>() : nullptr;
        expect (rack != nullptr);
        if (! rack) return;
        auto* content = rack->getViewedComponent();
        const auto visible = master->getLocalArea (content, rack->getViewArea());
        const auto bottom = juce::Point<int> (visible.getCentreX(), visible.getBottom() - 1);
        const auto top = juce::Point<int> (visible.getCentreX(), visible.getY());
        data.getDynamicObject()->setProperty ("slot", inserts.getSlot (0)->id);
        juce::DragAndDropTarget::SourceDetails clipped (data, start, bottom);
        const auto hasEdge = [&] (juce::Point<int> point)
        {
            const auto image = master->createComponentSnapshot (master->getLocalBounds());
            return image.getPixelAt (point.x, point.y) == juce::Colour (0xff81317d);
        };
        master->itemDragEnter (clipped);
        expect (hasEdge (bottom));
        rack->setViewPosition (0, content->getHeight());
        expect (hasEdge (top) && ! hasEdge (bottom));
        master->itemDragExit (clipped);
        expect (! hasEdge (top));
        expect (session.health() == SkinSessionHealth::healthy, session.runtimeReport().toText());

        beginTest ("Foundation preserves the overload warning and the gain editor outline");
        checkBuiltIn (foundation, "channelMixer.console");
        beginTest ("Dim, Mono and polarity keep their selected colour under pointer and keyboard interaction");
        const auto package = SkinBuiltInPackages::create (SkinBuiltInPackages::Package::defaultSkin, report);
        const auto builtIn = package ? SkinCompiler::compile (*package, foundation, report) : nullptr;
        expect (builtIn != nullptr, report.toText());
        if (builtIn)
        {
            checkBuiltIn (builtIn, "channelMixer.consoleLight", "light");
            checkBuiltIn (builtIn, "channelMixer.consoleDark", "dark");
            beginTest ("A partial Source toolbar keeps unmapped actions readable beside its reload icon");
            checkPartialToolbar (*builtIn, player);
        }
    }

private:
    void checkPartialToolbar (const CompiledSkin& builtIn, PlayerController& player)
    {
        auto skin = std::make_shared<CompiledSkin> (builtIn);
        auto& icons = skin->renderers["textButton.reloadOnly"] = skin->renderers.at ("textButton.studioIconNeutral");
        std::erase_if (icons.slotStyles, [] (const auto& item) { return item.first != "icon.reload"; });
        skin->renderers.at ("channelMixer.consoleDark").slotStyles["view.icon"] = "textButton.reloadOnly";
        SkinSession session (skin, false);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, name), nullptr, &session, true, &session };
        }, renderer);
        ConsoleMixerComponent mixer (player);
        mixer.getProperties().set (JuceSkinAdapter::styleProperty, "channelMixer.consoleDark");
        mixer.setLookAndFeel (&adapter);
        const juce::ScopeGuard clearStyle { [&] { mixer.setLookAndFeel (nullptr); } };
        mixer.setSize (1040, 630);
        mixer.setVisible (true);
        mixer.sourceVideo = [] { return ConsoleMixerComponent::SourceVideo { "video", "Film" }; };
        mixer.refresh (OutputLayout::stereo, 48000);
        auto* source = dynamic_cast<juce::Button*> (mixer.findChildWithID ("console.sourceView"));
        auto* panel = mixer.findChildWithID ("console.source");
        expect (source && panel);
        if (! source || ! panel) return;
        source->onClick();
        auto* settings = dynamic_cast<juce::Button*> (panel->findChildWithID ("source.effectsDisclosure"));
        auto* preview = dynamic_cast<juce::Button*> (panel->findChildWithID ("source.videoWindow"));
        auto* reload = dynamic_cast<juce::Button*> (panel->findChildWithID ("source.reset"));
        expect (settings && preview && reload);
        if (! settings || ! preview || ! reload) return;
        const auto paint = [] (juce::Button& button)
        {
            juce::Image image (juce::Image::ARGB, button.getWidth(), button.getHeight(), true, juce::SoftwareImageType());
            juce::Graphics g (image);
            button.paintEntireComponent (g, true);
            return image;
        };
        for (auto* button : { reload, settings, preview })
        {
            expect (button->isVisible() && ! button->getBounds().isEmpty(), button->getTitle());
            if (button->getBounds().isEmpty()) continue;
            const bool icon = button == reload;
            expect (icon ? button->getWidth() == 32 : button->getWidth() > 32, button->getTitle());
            const auto rendered = paint (*button);
            const auto text = button->getButtonText();
            button->setButtonText ({});
            const auto empty = paint (*button);
            button->setButtonText (text);
            bool drawn = false, drawsText = false;
            for (int y = 0; y < rendered.getHeight(); ++y)
                for (int x = 0; x < rendered.getWidth(); ++x)
                {
                    const auto pixel = rendered.getPixelAt (x, y);
                    drawn |= ! pixel.isTransparent();
                    drawsText |= pixel != empty.getPixelAt (x, y);
                }
            expect (drawn && drawsText != icon, button->getTitle());
        }
        expect (session.health() == SkinSessionHealth::healthy, session.runtimeReport().toText());
    }

    void checkBuiltIn (const std::shared_ptr<const CompiledSkin>& skin, const juce::String& style,
                       const juce::String& theme = {})
    {
        SkinSession session (skin, false);
        SkinRenderer renderer;
        JuceSkinAdapter adapter ([&] (const juce::Component&, SkinRenderTarget target, const juce::String& name)
        {
            return JuceSkinAdapter::RuntimeBinding { skin->resolveStyle (target, name), nullptr, &session, true, &session };
        }, renderer);
        juce::Component owner;
        owner.getProperties().set (JuceSkinAdapter::styleProperty, style);
        const auto paint = [&] (const char* slot, const char* part, SkinControlState state, bool editing = false)
        {
            juce::Image image (juce::Image::ARGB, 46, 22, true, juce::SoftwareImageType());
            juce::Graphics g (image);
            SkinRenderContext ctx;
            ctx.bounds = ctx.contentBounds = image.getBounds().toFloat();
            ctx.state = state;
            ctx.primaryText = editing ? juce::String() : std::string_view (part) == "polarity"
                ? juce::String::fromUTF8 ("Ø") : juce::String (part);
            ctx.extraLookup = [part, editing] (std::string_view path) -> std::optional<SkinExpressionValue>
            {
                if (path == "strip.mode") return juce::String ("overview");
                if (path == "strip.part") return juce::String (part);
                if (path == "strip.editing") return editing;
                return std::nullopt;
            };
            expect (adapter.drawCustomSlot (g, owner, SkinRenderTarget::channelMixer, slot,
                                           theme.isEmpty() ? SkinRenderTarget::label : SkinRenderTarget::textButton, ctx));
            return image;
        };
        if (theme.isEmpty())
        {
            const auto normal = paint ("strip.peak", "peak", {});
            const auto clipped = paint ("strip.peak", "peak", { .hover = true, .focused = true, .selected = true });
            expect (clipped.getPixelAt (4, 11) != normal.getPixelAt (4, 11));
            const auto clip = skin->tokens.find<juce::Colour> ("colors.console.ledClip");
            expect (clip && clipped.getPixelAt (4, 11) == *clip);
            const auto idle = paint ("strip.gain", "gain", {});
            const auto editing = paint ("strip.gain", "gain", {}, true);
            const auto focused = paint ("strip.gain", "gain", { .focused = true });
            expect (editing.getPixelAt (1, 11) != idle.getPixelAt (1, 11));
            expect (editing.getPixelAt (1, 11) == focused.getPixelAt (1, 11));
        }
        else
        {
            const auto warning = skin->tokens.find<juce::Colour> ("colors.console." + theme + ".warn");
            for (const auto* part : { "dim", "mono", "polarity" })
            {
                const auto* slot = std::string_view (part) == "polarity" ? "strip.route" : "strip.action";
                for (auto state : { SkinControlState{}, SkinControlState{ .hover = true },
                                    SkinControlState{ .hover = true, .pressed = true },
                                    SkinControlState{ .focused = true } })
                {
                    const auto off = paint (slot, part, state);
                    state.selected = true;
                    const auto on = paint (slot, part, state);
                    expect (warning && on.getPixelAt (4, 5) == *warning && off.getPixelAt (4, 5) != *warning, style + "/" + part);
                }
            }
        }
        expect (session.health() == SkinSessionHealth::healthy, session.runtimeReport().toText());
    }
};
static StripSkinTests stripSkinTests;
}

class ConsoleMixerTests final : public juce::UnitTest
{
  public:
    enum class Case { mixer, objectSeek, presentation, mixPlacement, navigation, vu, eqWindow, toolbar };
    explicit ConsoleMixerTests (Case testCase = Case::mixer)
        : UnitTest (testCase == Case::toolbar ? "Studio toolbar and channel commands"
                    : testCase == Case::eqWindow ? "Studio floating EQ"
                    : testCase == Case::vu ? "Studio VU layout" : testCase == Case::navigation ? "Player page transitions" : testCase == Case::mixPlacement ? "Studio mix placement"
                    : testCase == Case::mixer ? "ConsoleMixer" : testCase == Case::presentation ? "Studio audio presentation"
                    : "Spatial object seek", "ui"), which (testCase)
    {
    }

    void runTest () override
    {
        beginTest (which == Case::toolbar ? "Spatial and Mixer share action sizes and Effects returns through the player header"
                  : which == Case::eqWindow ? "The resizable EQ window follows channel selection and preserves strip layout"
                  : which == Case::vu ? "VU settings stay in the meter menu across strip widths"
                  : which == Case::navigation ? "Only a change of destination starts a page fade"
                  : which == Case::mixPlacement ? "Changing headphone placement applies once and restores the previous multichannel mix"
                  : which == Case::presentation ? "Choose an audio stream and decode path without replacing the song"
                  : which == Case::objectSeek ? "A prepared seek preserves the selected object, view and edits"
                                            : "Studio mounts the console and inspector, tracks channel selection and keeps Master pinned");
        auto isolated = ProductPaths::isolatedProfile();
        const auto profile = ProductPaths::applicationDataRoot ();
        expect (profile.createDirectory ().wasOk ());
        juce::XmlElement desktop ("DesktopPreferences");
        desktop.setAttribute ("menuBar", 0);
        desktop.setAttribute ("weekly", 0);
        desktop.setAttribute ("lastCheck", 0);
        desktop.setAttribute ("caption", 0);
        for (int i = 0; i < 5; ++i)
        {
            desktop.setAttribute ("key" + juce::String (i), -1);
            desktop.setAttribute ("mods" + juce::String (i), 0);
        }
        expect (desktop.writeTo (profile.getChildFile ("DesktopPreferences.xml")));
        auto backend = std::make_unique<LibraryAudioBackend> (which == Case::presentation ? 2 : 16);
        auto* audio = backend.get ();
        MainComponent main (std::move (backend), std::make_unique<OfflineNowPlayingBridge>());
        main.setVisible (true);
        const auto placed = [&] (const juce::Component& part)
        {
            auto* node = &part;
            while (node != &main)
            {
                if (!node || !node->isVisible () || node->getLocalBounds ().isEmpty ())
                    return false;
                node = node->getParentComponent ();
            }
            return true;
        };
        const auto wait = [&] (auto predicate)
        {
            const auto end = juce::Time::getMillisecondCounterHiRes () + 6000;
            while (!predicate () && juce::Time::getMillisecondCounterHiRes () < end)
                juce::MessageManager::getInstance ()->runDispatchLoopUntil (4);
            return predicate ();
        };
        expect (wait ([&] { return main.restoreStatus != MainComponent::RestoreStatus::loading; }));
        if (which == Case::navigation)
        {
            checkNavigation (main);
            return;
        }
        main.setWorkspaceMode (WorkspaceMode::studio);
        auto& player = main.controller;
        if (which == Case::mixPlacement)
        {
            const auto mix = OutputLayout::nineOneSix;
            expect (player.setMixAndMonitor (mix, MonitorMode::binaural).isEmpty());
            if (! wait ([&] { return player.getOutputLayout() == mix; })) { expect (false); return; }
            for (const auto theme : { AppearanceMode::dark, AppearanceMode::light })
            {
                main.setSize (1040, 700);
                main.appearanceModeBox.setSelectedId (static_cast<int> (theme) + 1, juce::sendNotificationSync);
                main.finishPresentationAnimations();
                expect (main.activeLayoutState.darkAppearance == (theme == AppearanceMode::dark));
                main.appliedSkinSession->animations().setReduceMotionEnabled (true);
                main.monitoringBox.setSelectedId (static_cast<int> (MonitorMode::before) + 1, juce::sendNotificationSync);
                expect (juce::Component::getCurrentlyModalComponent() == nullptr);
                expect (wait ([&] { return player.getMonitorMode() == MonitorMode::before
                                          && player.getOutputLayout() == OutputLayout::stereo; }));
                expectEquals (main.outputLayoutBox.getSelectedId(), static_cast<int> (OutputLayout::stereo) + 1);
                main.monitoringBox.setSelectedId (static_cast<int> (MonitorMode::binaural) + 1, juce::sendNotificationSync);
                expect (juce::Component::getCurrentlyModalComponent() == nullptr);
                expect (wait ([&] { return player.getOutputLayout() == mix; }));
                expect (player.getMonitorMode() == MonitorMode::binaural && player.getOutputLayout() == mix);
                expectEquals (main.monitoringBox.getSelectedId(), static_cast<int> (MonitorMode::binaural) + 1);
                expectEquals (main.outputLayoutBox.getSelectedId(), static_cast<int> (mix) + 1);
            }
            return;
        }
        const auto output = juce::SystemStats::getEnvironmentVariable ("MOONWAKE_CONSOLE_SNAPSHOTS", {});
        const auto saveImage = [&] (const juce::String& relativeName, juce::Component* component = nullptr)
        {
            if (main.appliedSkinSession)
            {
                auto& animations = main.appliedSkinSession->animations();
                animations.setReduceMotionEnabled (true);
                animations.cancelAll();
            }
            if (output.isEmpty()) return;
            const auto file = juce::File (output).getChildFile (relativeName);
            expect (file.getParentDirectory().createDirectory().wasOk());
            auto imageStream = file.createOutputStream();
            expect (imageStream && imageStream->setPosition (0) && imageStream->truncate().wasOk());
            auto& subject = component ? *component : static_cast<juce::Component&> (main);
            if (imageStream)
                expect (juce::PNGImageFormat().writeImageToStream (subject.createComponentSnapshot (subject.getLocalBounds()), *imageStream));
        };
       #if MOONWAKE_OBJECT_AUDIO && MOONWAKE_OOA_HAS_916
        if (which == Case::presentation)
        {
            checkPresentation (main, *audio, wait, saveImage);
            return;
        }
        if (which == Case::objectSeek)
        {
            checkObjectSeek (main, *audio, wait, saveImage);
            return;
        }
       #endif
        const auto findStrip = [&] (auto& self, juce::Component& root,
                                    const juce::String& id) -> ConsoleStripComponent*
        {
            if (auto* strip = dynamic_cast<ConsoleStripComponent*> (&root); strip && strip->id == id)
                return strip;
            for (auto* child : root.getChildren ())
                if (auto* found = self (self, *child, id))
                    return found;
            return nullptr;
        };
        auto* master = findStrip (findStrip, main.consoleMixer, "master");
        auto* left = findStrip (findStrip, main.consoleMixer, "speaker.L");
        const auto details = "entry=" + juce::String (static_cast<int> (main.activeSkinLayoutEntry))
            + " workspace=" + juce::String (static_cast<int> (main.workspaceMode))
            + " preset=" + main.controller.getSkinPersistenceState().activeSkinId
            + " bank=" + main.consoleMixer.getBounds().toString()
            + " inspector=" + main.consoleInspector.getBounds().toString()
            + " left=" + juce::String (left != nullptr ? "yes" : "absent")
            + " Master=" + juce::String (master != nullptr ? "yes" : "absent")
            + " status=" + main.statusLabel.getText();
        expect (master && left && placed (main.consoleMixer) && placed (main.consoleInspector), details);
        if (!master || !left)
            return;
        const auto childOf = [] (const juce::Component& parent, const juce::String& title) -> juce::Component*
        {
            for (auto* child : parent.getChildren())
                if (child->getTitle() == title) return child;
            return nullptr;
        };
        if (which == Case::toolbar)
        {
            auto& mixer = main.consoleMixer;
            main.appliedSkinSession->animations().setReduceMotionEnabled (true);
            if (main.statusFeedback.dismissCurrent()) main.updateStatus();
            const auto bounds = [&] (juce::Component& control)
            {
                expect (placed (control), control.getTitle());
                return main.getLocalArea (&control, control.getLocalBounds());
            };
            for (auto appearance : { AppearanceMode::light, AppearanceMode::dark })
            for (int width : { 1040, 1240 })
            {
                player.setAppearanceMode (appearance);
                main.updateTransportState();
                main.setSize (width, width == 1040 ? 700 : 800);
                main.resized();
                main.finishPresentationAnimations();
                const auto theme = (appearance == AppearanceMode::light ? "light-" : "dark-") + juce::String (width) + ".png";
                auto* back = main.skinBindings.find ("library.back");
                auto* spatial = signalStage (main.consoleViews, "spatial");
                auto* mix = signalStage (main.consoleViews, "mixer");
                if (!back || !spatial || !mix) { expect (false, "Missing navigation controls"); return; }
                const auto backBounds = bounds (*back);
                const auto power = bounds (main.bypassAllEffectsButton);
                const auto style = [] (const juce::Component& part)
                { return part.getProperties()[JuceSkinAdapter::styleProperty].toString(); };
                const auto switchStyle = style (main.bypassAllEffectsButton);
                const auto backStyle = style (*back);
                expect (power.getWidth() == 32 && power.getHeight() == ConsoleLayout::toolbarControlHeight);
                for (auto* item : { &main.clearEffectTailsButton, &main.effectsButton, &main.resetMeterButton })
                    expect (bounds (*item).withX (power.getX()) == power, item->getTitle());
                saveImage ("mixer-" + theme);

                spatial->onClick();
                main.finishPresentationAnimations();
                auto* scene = main.speakerRoom.findChildWithID ("spatial.bypass");
                if (!scene) { expect (false); return; }
                expect (bounds (*scene).withX (power.getX()) == power, "Scene power stays on the mixer toolbar baseline");
                expect (style (*scene) == switchStyle, "Scene and insert power use the same button material");
                saveImage ("spatial-" + theme);
                mix->onClick();
                main.finishPresentationAnimations();

                main.effectsButton.setToggleState (true, juce::sendNotificationSync);
                main.finishPresentationAnimations();
                expect (bounds (main.effectsCloseButton) == backBounds, "Effects returns from the same position as the player");
                expect (backStyle.isNotEmpty() && style (main.effectsCloseButton) == backStyle, "Effects reuses the navigation arrow style");
                expect (bounds (main.clearEffectTailsButton).getHeight() == bounds (main.bypassAllEffectsButton).getHeight(),
                        "Effects actions have the same height");
                saveImage ("effects-" + theme);
                main.effectsCloseButton.onClick();
                main.finishPresentationAnimations();
                expect (mixer.showingMixer() && placed (main.effectsButton));
                main.settingsButton.setToggleState (true, juce::sendNotificationSync);
                main.finishPresentationAnimations();
                expect (bounds (main.settingsCloseButton) == backBounds && style (main.settingsCloseButton) == backStyle,
                        "Settings returns through the shared header");
                saveImage ("settings-" + theme);
                main.settingsCloseButton.onClick();
                main.finishPresentationAnimations();
            }

            beginTest ("Channel commands address the clicked strip and restrict bus operations to virtual channels");
            const auto bus = player.createVirtualChannel (ConsoleBusRole::group, ConsoleBusFormat::stereo, "Mix Bus");
            main.refreshConsole();
            ConsoleChannelId inserted;
            mixer.onChooseInsert = [&] (const auto& key, int, juce::Component&) { inserted = key; };
            std::function<void()> duplicate;
            for (const auto& key : { ConsoleChannelId ("speaker.L"), ConsoleChannelId ("master"), bus })
            {
                auto* strip = findStrip (findStrip, mixer, key);
                if (!strip) { expect (false, key); return; }
                const auto menu = strip->channelMenu();
                bool reset = false, canSend = false, canDelete = false;
                inserted.clear();
                for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                {
                    const auto& item = it.getItem();
                    if (item.text == "Add insert" && item.isEnabled && item.action) item.action();
                    if (item.text == "Duplicate" && item.isEnabled) duplicate = item.action;
                    if (item.text == "Add send") canSend = item.isEnabled && item.action != nullptr;
                    if (item.text == "Reset channel") reset = item.subMenu && item.subMenu->getNumItems() > 0;
                    if (item.text == "Delete channel") canDelete = item.isEnabled && item.action != nullptr;
                    if (item.text == "Move left" || item.text == "Move right") expect (! item.isEnabled);
                }
                expectEquals (inserted, key);
                expect (reset && canSend == (key != "master") && canDelete == (key == bus), key);
            }
            const auto before = player.getConsoleState().channels.size();
            if (! duplicate) { expect (false); return; }
            duplicate();
            const auto& updated = player.getConsoleState();
            expect (updated.channels.size() == before + 1 && updated.selectedChannelId != bus);
            const auto* copy = updated.findChannel (updated.selectedChannelId);
            expect (copy && copy->kind == ConsoleChannelKind::virtualBus && copy->role == ConsoleBusRole::group);
            return;
        }
        if (which == Case::eqWindow)
        {
            main.appearanceModeBox.setSelectedId (static_cast<int> (AppearanceMode::dark) + 1, juce::sendNotificationSync);
            main.setSize (1240, 800);
            main.selectConsoleStrip ("master", ConsoleMixerComponent::Section::equalizer);
            main.updateTransportState();
            main.finishPresentationAnimations();
            auto* modules = dynamic_cast<juce::Viewport*> (childOf (main.consoleInspector, "Channel strip modules"));
            expect (modules && modules->getViewedComponent());
            if (!modules || !modules->getViewedComponent()) return;
            auto& body = *modules->getViewedComponent();
            auto* open = dynamic_cast<juce::Button*> (childOf (body, "Open equalizer window"));
            auto* plot = dynamic_cast<InteractiveEqDisplay*> (childOf (body, "Equalizer response"));
            auto* inserts = childOf (body, "Inserts");
            auto* pre = childOf (body, "Preamp");
            expect (open && plot && inserts && pre);
            if (!open || !plot || !inserts || !pre) return;
            const auto before = plot->getBounds();
            const auto scroll = modules->getViewPosition();
            saveImage ("eq-open-button.png");
            open->onClick();
            juce::Component::SafePointer<juce::DocumentWindow> window;
            for (int i = 0; i < juce::TopLevelWindow::getNumTopLevelWindows(); ++i)
                if (auto* w = dynamic_cast<juce::DocumentWindow*> (juce::TopLevelWindow::getTopLevelWindow (i));
                    w && w->isVisible() && w->getAssociatedComponent() == &main.consoleInspector)
                    window = w;
            expect (window && !window->isOnDesktop() && window->isResizable());
            if (!window || !window->getContentComponent()) return;
            expect (!window->getScreenBounds().intersects (main.consoleInspector.getScreenBounds()),
                    window->getScreenBounds().toString() + " vs. " + main.consoleInspector.getScreenBounds().toString());
            expect (placed (*pre) && placed (*inserts) && placed (*plot) && plot->getBounds() == before);
            expect (modules->getViewPosition() == scroll);
            auto& panel = *window->getContentComponent();
            auto* largePlot = dynamic_cast<InteractiveEqDisplay*> (childOf (panel, "Equalizer response"));
            auto* band = dynamic_cast<juce::Button*> (childOf (body, "Band 4"));
            auto* gain = dynamic_cast<ConsoleKnob*> (childOf (panel, "Gain"));
            auto* smallGain = dynamic_cast<ConsoleKnob*> (childOf (body, "Gain"));
            expect (largePlot && band && gain && smallGain);
            if (!largePlot || !band || !gain || !smallGain) return;
            expect (largePlot->getWidth() > plot->getWidth());
            expect (main.activeLayoutState.darkAppearance);
            const auto masterTitle = window->getName();
            smallGain->slider().setValue (-3.0, juce::sendNotificationSync);
            expectEquals (gain->getValue(), -3.0);
            band->onClick();
            expectEquals (largePlot->getSelectedBand(), 3);
            gain->slider().setValue (3.0, juce::sendNotificationSync);
            expect (largePlot->keyPressed (juce::KeyPress (juce::KeyPress::upKey)));
            expectEquals (smallGain->getValue(), 4.0);
            expectEquals (player.getConsoleState().findChannel ("master")->equalizer.bands[3].gainDb, 4.0);
            main.refreshConsole();
            saveImage ("eq-channel.png");
            saveImage ("eq-window.png", window.getComponent());
            auto filters = player.getConsoleState().findChannel ("master")->equalizer;
            filters.bands.back() = { 8000, 4, 0.707, OutputEqType::lowPass, false, 24 };
            expect (player.setChannelEqualizer ("master", filters).wasOk());
            main.refreshConsole();
            expect (largePlot->keyPressed (juce::KeyPress ('8')));
            auto* slope = dynamic_cast<ConsoleKnob*> (childOf (panel, "Slope"));
            auto* inlineSlope = dynamic_cast<ConsoleKnob*> (childOf (body, "Slope"));
            expect (slope && inlineSlope && slope->isVisible() && placed (*inlineSlope) && !gain->isVisible());
            if (!slope || !inlineSlope) return;
            slope->slider().setValue (4, juce::sendNotificationSync);
            expectEquals (inlineSlope->getValue(), slope->getValue());
            expectEquals (player.getConsoleState().findChannel ("master")->equalizer.bands.back().slopeDbPerOctave, 36);
            saveImage ("eq-slope.png", window.getComponent());
            saveImage ("eq-pre.png");
            player.setConsoleInspectorExpanded (false);
            main.refreshConsole();
            expect (largePlot->keyPressed (juce::KeyPress ('4')));
            expect (gain->isVisible() && !slope->isVisible());
            player.setConsoleInspectorExpanded (true);
            main.refreshConsole();
            expect (placed (*smallGain) && !inlineSlope->isVisible());
            const auto initialSize = largePlot->getBounds();
            window->setSize (520, 360);
            expect (largePlot->getWidth() < initialSize.getWidth() && largePlot->getHeight() < initialSize.getHeight());
            main.setSize (1040, 700);
            main.appearanceModeBox.setSelectedId (static_cast<int> (AppearanceMode::light) + 1, juce::sendNotificationSync);
            main.updateTransportState();
            main.finishPresentationAnimations();
            expect (window && window->isVisible());
            if (!window) return;
            expect (! main.activeLayoutState.darkAppearance);
            main.selectConsoleStrip ("speaker.L");
            expect (window->getName() != masterTitle);
            expectEquals (gain->getValue(), 0.0);
            gain->slider().setValue (2.0, juce::sendNotificationSync);
            expectEquals (player.getConsoleState().findChannel ("speaker.L")->equalizer.bands[3].gainDb, 2.0);
            expectEquals (player.getConsoleState().findChannel ("master")->equalizer.bands[3].gainDb, 4.0);
            saveImage ("eq-compact.png", window.getComponent());
            expect (window->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (!window || !window->isVisible());
            open->onClick();
            expect (window && window->isVisible() && window->getWidth() == 520);
            open->onClick();
            expect (!window || !window->isVisible());
            open->onClick();
            main.setWorkspaceMode (WorkspaceMode::listening);
            main.finishPresentationAnimations();
            expect (!window || !window->isVisible());
            return;
        }
        const auto song = profile.getNonexistentChildFile ("Studio reference", ".wav");
        const juce::ScopeGuard clearSong {[&] { song.deleteFile(); }};
        juce::WavAudioFormat format;
        std::unique_ptr<juce::OutputStream> stream = song.createOutputStream ();
        auto writer = format.createWriterFor (
            stream,
            juce::AudioFormatWriterOptions ().withNumChannels (2).withSampleRate (48000).withBitsPerSample (24));
        expect (writer != nullptr);
        if (!writer)
            return;
        juce::AudioBuffer<float> tone (2, 96000);
        for (int i = 0; i < tone.getNumSamples (); ++i)
        {
            auto sample = 0.85f * std::sin (juce::MathConstants<float>::twoPi * static_cast<float> (i % 48) / 48);
            tone.setSample (0, i, sample);
            tone.setSample (1, i, sample * .5f);
        }
        expect (writer->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples ()));
        writer.reset ();
        if (which == Case::vu)
        {
            auto chooseSetting = [&] (const juce::String& name)
            {
                auto menu = main.meterModeBox.menuForCurrentMode();
                for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                {
                    const auto& item = it.getItem();
                    if (item.text == name && item.isEnabled && item.action)
                    {
                        item.action();
                        return true;
                    }
                }
                return false;
            };
            main.meterModeBox.setSelectedId (2, juce::sendNotificationSync);
            expect (! chooseSetting ("Pre-FX"));
            main.meterModeBox.setSelectedId (5, juce::sendNotificationSync);
            expect (chooseSetting ("Pre-FX") && player.getConsoleVuTap() == ConsoleVuTap::preFx);
            expect (chooseSetting ("Pre-Fader") && player.getConsoleVuTap() == ConsoleVuTap::preFader);
            expect (chooseSetting ("Post-Fader") && player.getConsoleVuTap() == ConsoleVuTap::postFader);
            expect (chooseSetting ("-12 dBFS") && player.getVuReferenceDb() == -12);
            expectEquals (main.meterModeBox.getSelectedId(), 5);
            player.addFiles ({ song });
            expect (player.setChannelMix ("speaker.L", -12, false, false, false).wasOk());
            expect (player.setChannelMix ("speaker.R", -10, false, false, false).wasOk());
            expect (player.setPlaying (true));
            juce::AudioBuffer<float> block (2, 256);
            for (int i = 0; i < 76; ++i)
            {
                audio->render (block);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
            }
            main.updateTransportState();
            main.consoleMixer.refreshMeters();
            const auto& masterLevels = main.consoleMixer.masterMeter().meterReadings().vu;
            expect (left->reading().vu > 0, "The left strip follows its post-fader signal");
            expect (masterLevels[0] > masterLevels[1] && masterLevels[1] > 0, "Master keeps independent post-fader needles");
            beginTest ("The VU needle hubs share a baseline across single and stereo faces");
            const auto hubBottom = [&] (ConsoleStripComponent& strip)
            {
                const auto needle = ConsolePalette (strip).accentInk;
                juce::Image image (juce::Image::ARGB, strip.getWidth(), strip.getHeight(), true, juce::SoftwareImageType());
                juce::Graphics g (image);
                strip.paint (g);
                // The hub is the lowest part of the needle, independent of deflection.
                for (int y = strip.overviewMeter().getY() - 1; y >= 0; --y)
                {
                    int first = image.getWidth(), last = -1;
                    for (int x = 0; x < image.getWidth(); ++x)
                        if (image.getPixelAt (x, y) == needle) { first = juce::jmin (first, x); last = x; }
                    if (last < 0) continue;
                    expectWithinAbsoluteError (first, image.getWidth() - 1 - last, 1, strip.id + " VU hub margins");
                    return y;
                }
                expect (false, strip.id + " missing VU needle");
                return -1;
            };
            for (auto theme : { AppearanceMode::dark, AppearanceMode::light })
            {
                player.setAppearanceMode (theme);
                main.updateTransportState();
                for (int width : { 1040, 1240 })
                {
                    player.setConsoleInspectorExpanded (width == 1040);
                    main.setSize (width, width == 1040 ? 700 : 800);
                    main.resized();
                    main.finishPresentationAnimations();
                    expect (placed (main.meterModeBox) && placed (*master) && placed (*left));
                    expect (master->overviewMeter().getY() == left->overviewMeter().getY());
                    expectWithinAbsoluteError (hubBottom (*left), hubBottom (*master), 1);
                    auto* mute = childOf (*left, "Mute L");
                    auto* solo = childOf (*left, "Solo L");
                    expect (mute && solo && mute->getWidth() <= 68 && solo->getWidth() <= 68);
                    if (mute && solo)
                        expect (std::abs ((mute->getX() + solo->getRight()) - left->getWidth()) <= 1);
                    auto* button = childOf (*master, "VU position and reference for all channels");
                    expect (!button || !placed (*button), "The Master send row must not host global metering controls");
                    saveImage (juce::String (theme == AppearanceMode::dark ? "dark-" : "light-") + juce::String (width) + "-vu.png");
                }
            }
            beginTest ("Narrow speaker strips and the multichannel MAX dial share a baseline");
            auto& mixer = main.consoleMixer;
            mixer.narrowStrips = true;
            expect (player.setOutputLayout (OutputLayout::fiveOne).isEmpty(), player.getLastStatusMessage());
            main.updateTransportState();
            main.setSize (1040, 700);
            for (auto theme : { AppearanceMode::dark, AppearanceMode::light })
            {
                main.appearanceModeBox.setSelectedId (static_cast<int> (theme) + 1, juce::sendNotificationSync);
                main.finishPresentationAnimations();
                expect (main.activeLayoutState.darkAppearance == (theme == AppearanceMode::dark));
                // Moving the pinned Master without resizing it must update its rows in both directions.
                const auto wide = mixer.getWidth();
                const auto wideAxis = hubBottom (*master);
                // Keep all six narrow speakers on one page even when the skin changes the label gutter.
                const ConsoleLayout::StripMetrics metrics (mixer);
                const int bank = 6 * 56 + 5 * metrics.pixels ("stripGap", 3, 0, 12);
                mixer.setSize (mixer.rowLabels.getWidth() + bank + mixer.masterWidth
                               + metrics.pixels ("masterGap", metrics.panelGap(), 0, 20), mixer.getHeight());
                expectEquals (left->getWidth(), 56);
                expectWithinAbsoluteError (hubBottom (*left), hubBottom (*master), 1);
                expectEquals (left->overviewMeter().getY(), master->overviewMeter().getY());
                saveImage (theme == AppearanceMode::dark ? "dark-narrow.png" : "light-narrow.png", &mixer);
                mixer.setSize (wide, mixer.getHeight());
                expectEquals (hubBottom (*master), wideAxis);
                expectWithinAbsoluteError (hubBottom (*left), hubBottom (*master), 1);
            }
            expect (player.setOutputLayout (OutputLayout::stereo).isEmpty(), player.getLastStatusMessage());
            main.updateTransportState();
            main.setWorkspaceMode (WorkspaceMode::listening);
            main.musicLibraryPanel.showPlayer();
            main.setListeningView (ListeningView::deck);
            for (int width : { 1040, 1240 })
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                main.updateTransportState();
                main.finishPresentationAnimations();
                expect (placed (main.nowPlayingFormatLabel));
                saveImage ("quality-" + juce::String (width) + ".png");
            }
            return;
        }
        const auto clickComponent = [&] (juce::Component& target, int modifiers = juce::ModifierKeys::leftButtonModifier)
        {
            const auto point = target.getLocalBounds().toFloat().getCentre();
            const auto time = juce::Time::getCurrentTime();
            const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(), point,
                juce::ModifierKeys (modifiers), 0, 0, 0, 0, 0, &target, &target, time, point, time, 1, false);
            main.mouseDown (event);
            target.mouseDown (event);
            target.mouseUp (event);
            main.mouseUp (event);
        };
        beginTest ("Notifications copy full details on primary click and close one at a time");
        {
            const auto prior = main.statusFeedback;
            main.statusFeedback = {};
            const auto modals = juce::Component::getNumCurrentlyModalComponents();
            const auto previousCopy = main.copyStatusText;
            juce::StringArray copies;
            main.copyStatusText = [&] (const juce::String& text) { copies.add (text); };
            const auto attachmentsBeforeReport = audio->callbackAttachments;
            main.copyAudioDiagnostics();
            expect (copies.size() == 1 && copies[0].isNotEmpty()
                    && ! copies[0].contains (audio->getCurrentDeviceState().name)
                    && ! copies[0].contains (profile.getFullPathName()));
            expectEquals (audio->callbackAttachments, attachmentsBeforeReport);
            copies.clear();
            main.showStatus ("Export complete");
            expect (placed (main.statusLabel) && placed (main.statusActions));
            const auto compact = main.getLocalArea (&main.statusLabel, main.statusLabel.getLocalBounds());
            clickComponent (main.statusLabel, juce::ModifierKeys::rightButtonModifier);
            expect (copies.isEmpty() && main.statusShowing);
            clickComponent (main.statusLabel, juce::ModifierKeys::leftButtonModifier);
            expect (main.statusShowing && copies.size() == 1 && copies[0] == main.statusFeedback.message());
            clickComponent (main.statusActions, juce::ModifierKeys::leftButtonModifier);
            expect (! main.statusShowing && copies.size() == 1);

            main.setStatusError (StatusFeedback::ErrorSource::autoSave, "Save failed");
            const auto first = main.statusFeedback.error()->sequence;
            const auto diagnostic = juce::String ("The selected recording could not be opened.\n"
                "/Volumes/Music/Live Sessions/2026/December/Concert Hall/Multitrack Recordings/Alternate Takes/"
                "DecemberConcertOrchestraRehearsalSurroundMixSecondMovementFullLengthTake03.flac\n"
                "The external drive is offline. Reconnect it and try again, or locate the file in your library.");
            main.showStatus (diagnostic, true);
            const auto expanded = main.getLocalArea (&main.statusLabel, main.statusLabel.getLocalBounds());
            expect (expanded.getRight() == compact.getRight() && expanded.getY() == compact.getY()
                    && expanded.getHeight() > compact.getHeight() && main.getLocalBounds().contains (expanded));
            const auto top = main.statusLabel.displayText();
            const auto time = juce::Time::getCurrentTime();
            const auto point = main.statusLabel.getLocalBounds().toFloat().getCentre();
            const juce::MouseEvent scroll (juce::Desktop::getInstance().getMainMouseSource(), point, {}, 0, 0, 0, 0, 0,
                                           &main.statusLabel, &main.statusLabel, time, point, time, 1, false);
            juce::MouseWheelDetails wheel {};
            wheel.deltaY = -0.1f;
            auto allLines = juce::StringArray::fromLines (top);
            const auto remaining = main.statusLabel.lineCount() - allLines.size();
            expect (remaining > 0);
            for (int i = 0; i < remaining; ++i)
            {
                main.statusLabel.mouseWheelMove (scroll, wheel);
                allLines.add (main.statusLabel.displayText().fromLastOccurrenceOf ("\n", false, false));
            }
            expectEquals (allLines.joinIntoString ({}).removeCharacters (" "), diagnostic.removeCharacters (" \n"));
            wheel.deltaY = 1.f;
            main.statusLabel.mouseWheelMove (scroll, wheel);
            expectEquals (main.statusLabel.displayText(), top);
            expect (placed (main.statusActions));
            const auto actionArea = main.statusLabel.getLocalArea (&main.statusActions, main.statusActions.getLocalBounds());
            const auto textArea = main.statusLabel.getBorderSize().subtractedFrom (main.statusLabel.getLocalBounds());
            expect (! textArea.isEmpty() && ! textArea.intersects (actionArea));
            expect (main.getComponentAt (main.getLocalPoint (&main.statusLabel, textArea.getCentre())) == &main.statusLabel);
            expect (main.getComponentAt (main.getLocalPoint (&main.statusLabel, actionArea.getCentre())) == &main.statusActions);
            expect (! main.statusLabel.getMouseClickGrabsKeyboardFocus() && ! main.statusActions.getMouseClickGrabsKeyboardFocus());
            clickComponent (main.statusLabel, juce::ModifierKeys::rightButtonModifier);
            clickComponent (main.statusActions, juce::ModifierKeys::rightButtonModifier);
           #if JUCE_MAC
            const auto controlClick = juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::ctrlModifier;
            clickComponent (main.statusLabel, controlClick);
            clickComponent (main.statusActions, controlClick);
           #endif
            expectEquals (juce::Component::getNumCurrentlyModalComponents(), modals);
            expect (copies.size() == 1 && main.statusFeedback.message() == diagnostic);
            clickComponent (main.statusLabel, juce::ModifierKeys::leftButtonModifier);
            expect (copies.size() == 2 && copies[1] == diagnostic && main.statusFeedback.message() == diagnostic);
            clickComponent (main.statusActions, juce::ModifierKeys::leftButtonModifier);
            expect (main.statusFeedback.error() && main.statusFeedback.error()->sequence == first);
            expect (main.getLocalArea (&main.statusLabel, main.statusLabel.getLocalBounds()) == compact);
            expect (main.getLocalArea (&main.statusActions, main.statusActions.getLocalBounds()).getCentreY() == compact.getCentreY());
            expect (copies.size() == 2 && main.statusLabel.getText() == main.statusFeedback.message());
            expectEquals (juce::Component::getNumCurrentlyModalComponents(), modals);
            main.copyStatusText = previousCopy;
            const auto savedAppearance = player.getAppearanceMode();
            const auto originalSize = main.getLocalBounds();
            for (const auto width : { 1040, 1240 })
            {
                player.setAppearanceMode (width == 1040 ? AppearanceMode::light : AppearanceMode::dark);
                main.setSize (width, width == 1040 ? 700 : 800);
                main.resized();
                main.finishPresentationAnimations();
                const auto message = width == 1040
                    ? juce::String::fromUTF8 ("无法打开所选的音频文件。请检查移动硬盘是否已连接，或重新选择文件所在的文件夹。\n/Volumes/Music/现场录音/2026/音乐会下半场/返场曲目.flac")
                    : juce::String ("The selected output device is unavailable. Check the connection or choose another device in Settings.\nLast output: USB Audio Interface (48 kHz, 16 channels)");
                main.showStatus (message, true);
                const auto rendered = main.statusLabel.displayText();
                expectEquals (rendered.removeCharacters (" \n"), message.removeCharacters (" \n"));
                expect (main.statusLabel.lineCount() > 2);
                if (output.isNotEmpty())
                {
                    expect (wait ([&] { return ! main.statusFade.isRunning(); }));
                    saveImage ("notification-" + juce::String (width) + ".png");
                    main.showStatus (diagnostic, true);
                    saveImage ("notification-scroll-" + juce::String (width) + ".png");
                }
            }
            player.setAppearanceMode (savedAppearance);
            main.setSize (originalSize.getWidth(), originalSize.getHeight());
            main.statusFeedback = prior;
            main.updateStatus();
        }

        beginTest ("Compact channels keep the preamp and insert actions aligned as settings change");
        main.setSize (1240, 800);
        main.finishPresentationAnimations();
        auto* input = childOf (*left, "Input trim and polarity");
        auto* menu = childOf (*left, "Channel options");
        const auto sendRack = [] (juce::Component& strip) -> juce::Viewport*
        {
            for (auto* child : strip.getChildren())
                if (auto* view = dynamic_cast<juce::Viewport*> (child); view && view->getName() == "Inserts and sends") return view;
            return nullptr;
        };
        auto* leftInserts = dynamic_cast<juce::Viewport*> (childOf (*left, "Insert slots"));
        auto* rack = dynamic_cast<juce::Viewport*> (childOf (*master, "Insert slots"));
        expect (leftInserts && rack);
        if (!leftInserts || !rack) return;
        auto* insert = dynamic_cast<juce::Button*> (childOf (*leftInserts->getViewedComponent(), "Add insert"));
        auto* lane = sendRack (*left);
        auto* send = lane ? childOf (*lane->getViewedComponent(), "Add send") : nullptr;
        expect (input && menu && insert && send);
        if (!input || !menu || !insert || !send) return;
        expect (placed (*menu) && placed (*input) && placed (*insert) && placed (*send));
        auto* masterInsert = dynamic_cast<juce::TextButton*> (childOf (*rack->getViewedComponent(), "Add insert"));
        expect (masterInsert && placed (*masterInsert));
        if (!masterInsert) return;
        player.setConsoleRackVisibility (true, true, false, true, true);
        main.refreshConsole();
        expect (!placed (*insert) && !placed (*masterInsert));
        player.setConsoleRackVisibility (true, true, true, true, true);
        main.refreshConsole();
        expect (input->getBottom() <= leftInserts->getY() && leftInserts->getBottom() <= lane->getY());
        expect (player.setChannelPre ("speaker.L", -2.0f, false).wasOk());
        main.refreshConsole();
        expect (placed (*input) && placed (*menu));
        expect (player.setChannelPre ("speaker.L", 0.0f, false).wasOk());
        main.refreshConsole();
        expect (placed (*input));
        beginTest ("Output banks scroll beside Master with aligned faders and a right-hand inspector");
        const auto boundsInMain = [&] (const juce::Component& part)
        {
            return main.getLocalArea (&part, part.getLocalBounds());
        };
        const auto faderArea = [&] (const ConsoleStripComponent& strip)
        {
            for (auto* control : strip.getChildren())
                if (auto* slider = dynamic_cast<juce::Slider*> (control);
                    slider && slider->getSliderStyle() == juce::Slider::LinearVertical)
                    return boundsInMain (*slider);
            return juce::Rectangle<int> {};
        };
        for (auto layout : { OutputLayout::stereo, OutputLayout::fiveOne, OutputLayout::fiveOneTwo, OutputLayout::sevenOneTwo })
        {
            const auto inspectorOpen = player.getConsoleState().inspectorExpanded;
            const auto change = player.setOutputLayout (layout);
            expect (change.isEmpty(), change);
            main.updateTransportState();
            expect (player.getConsoleState().inspectorExpanded == inspectorOpen);
            for (int width : {1040, 1127, 1240})
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                main.selectConsoleStrip ("speaker.L", ConsoleMixerComponent::Section::equalizer);
                main.finishPresentationAnimations();
                const auto bank = boundsInMain (main.consoleMixer);
                const auto editor = boundsInMain (main.consoleInspector);
                expect (bank.getRight() <= editor.getX() && editor.getHeight() == bank.getHeight());
                expect (editor.getWidth() >= 340, editor.toString());
                if (layout == OutputLayout::stereo)
                    expect (faderArea (*left).getHeight() >= bank.getHeight() * 2 / 5, faderArea (*left).toString());
                auto* source = signalStage (main.consoleViews, "source");
                expect (source && placed (*source) && boundsInMain (*source).getBottom() <= bank.getY());
                if (layout == OutputLayout::stereo && width != 1127)
                    saveImage ("inspector-right-" + juce::String (width) + ".png");
                const auto verifyStrip = [&] (const ConsoleStripComponent& strip)
                {
                    std::vector<juce::Rectangle<int>> occupied;
                    const auto centre = strip.getWidth() / 2;
                    for (auto* child : strip.getChildren())
                    {
                        if (!child->isVisible()) continue;
                        const auto rect = child->getBounds();
                        expect (!rect.isEmpty() && strip.getLocalBounds().contains (rect), strip.id + " " + child->getTitle());
                        for (const auto other : occupied)
                            expect (!rect.intersects (other), strip.id + " " + rect.toString() + " meets " + other.toString());
                        occupied.push_back (rect);
                        if (const auto* label = dynamic_cast<const juce::Label*> (child); label && !label->isEditable())
                            expectEquals (rect.getCentreX(), centre, strip.id);
                        if (child == leftInserts || child == lane)
                        {
                            const auto& button = dynamic_cast<const juce::TextButton&> (child == lane ? *send : *insert);
                            const auto style = main.skinAdapter.textStyleFor (button, SkinRenderTarget::textButton, {});
                            expect (style.has_value(), button.getTitle());
                            if (!style) continue;
                            const auto labelWidth = juce::GlyphArrangement::getStringWidth (style->font, button.getButtonText());
                            if (button.getButtonText().isEmpty())
                                expect (child == leftInserts && button.getWidth() >= 18 && button.getHeight() >= 18, button.getBounds().toString());
                            else
                                expect (labelWidth > 0 && labelWidth <= style->bounds.getWidth(), button.getTitle());
                        }
                    }
                };
                const auto verifyBank = [&]
                {
                    const auto visibleBank = boundsInMain (main.consoleMixer);
                    const auto rackEdge = boundsInMain (main.consoleRacks).getRight();
                    const auto fxEdge = boundsInMain (main.bypassAllEffectsButton).getX();
                    for (auto* control : main.consoleMixer.getChildren())
                    {
                        const auto controlId = control->getComponentID();
                        if (!control->isVisible() || !(controlId.startsWith ("console.jump.")
                            || controlId == "console.previousPage" || controlId == "console.nextPage")) continue;
                        const auto button = boundsInMain (*control);
                        expect (button.getX() >= rackEdge && button.getRight() <= fxEdge && button.getWidth() >= 24,
                                controlId + " overlaps the toolbar or is too narrow at " + button.toString());
                    }
                    const auto masterArea = boundsInMain (*master);
                    const auto reference = faderArea (*master);
                    expect (placed (*masterInsert) && boundsInMain (*masterInsert).getBottom() <= reference.getY());
                    expectEquals (boundsInMain (*masterInsert).getY(), boundsInMain (*insert).getY());
                    verifyStrip (*master);
                    const auto* viewport = left->findParentComponentOfClass<juce::Viewport>();
                    expect (viewport != nullptr);
                    if (!viewport) return;
                    const auto visibleStrips = boundsInMain (*viewport);
                    int edge = visibleStrips.getX();
                    for (auto speaker : toAudioChannelSet (layout).getChannelTypes())
                    {
                        auto* strip = findStrip (findStrip, main.consoleMixer, consoleSpeakerId (speaker));
                        expect (strip && placed (*strip));
                        if (!strip) continue;
                        verifyStrip (*strip);
                        const auto rail = boundsInMain (*strip);
                        const auto fader = faderArea (*strip);
                        if (!visibleStrips.intersects (rail)) continue;
                        expect (rail.getX() >= edge && rail.getRight() <= masterArea.getX());
                        expect (visibleStrips.contains (rail) && rail.contains (fader) && fader.getWidth() >= 22);
                        expect (fader.getY() == reference.getY() && fader.getHeight() == reference.getHeight());
                        edge = rail.getRight();
                    }
                    expectEquals (masterArea.getRight(), visibleBank.getRight());
                };
                verifyBank();
                main.meterModeBox.setSelectedId (5, juce::sendNotificationSync);
                main.finishPresentationAnimations();
                verifyBank();
                if (width == 1040 && layout == OutputLayout::sevenOneTwo) saveImage ("surround-vu.png");
                main.meterModeBox.setSelectedId (2, juce::sendNotificationSync);
                main.finishPresentationAnimations();
                verifyBank();
                player.setConsoleInspectorExpanded (false);
                main.refreshConsole();
                main.finishPresentationAnimations();
                verifyBank();
                expect (main.consoleMixer.getWidth() > bank.getWidth() && main.consoleMixer.getHeight() == bank.getHeight());
                expectEquals (main.consoleInspector.getWidth(), 36);
                if (layout == OutputLayout::stereo && width == 1240) saveImage ("inspector-right-collapsed.png");
                main.selectConsoleStrip ("speaker.L", ConsoleMixerComponent::Section::equalizer);
            }
        }
        beginTest ("Malformed fader edits keep the last valid gain");
        juce::Label* gain = nullptr;
        for (auto* control : left->getChildren())
            if (auto* label = dynamic_cast<juce::Label*> (control); label && label->isEditable() && label->getTitle() == "Fader gain in dB")
                gain = label;
        expect (gain != nullptr);
        if (gain)
        {
            gain->setText ("-16.5 dB", juce::sendNotificationSync);
            gain->setText ("--12", juce::sendNotificationSync);
            expectWithinAbsoluteError (player.getConsoleState().findChannel ("speaker.L")->faderDb, -16.5f, 0.001f);
            expectEquals (main.statusLabel.getText(), I18n::tr ("status.chooseAFaderLevelBetween60And6"));
            expect (placed (main.statusLabel) && placed (main.statusActions));
            // The warning deliberately overlays the toolbar. Close it before testing the controls underneath.
            clickComponent (main.statusActions);
            expect (wait ([&] { return ! main.statusFade.isRunning() && ! placed (main.statusLabel); }));
            gain->setText ("-3,5 dB", juce::sendNotificationSync);
            expectWithinAbsoluteError (player.getConsoleState().findChannel ("speaker.L")->faderDb, -3.5f, 0.001f);
            beginTest ("Accessibility writes with a typographic minus attenuate the actual strip and reject malformed values");
            juce::Slider* stripFader = nullptr;
            for (auto* child : left->getChildren())
                if (auto* slider = dynamic_cast<juce::Slider*> (child); slider && slider->getSliderStyle() == juce::Slider::LinearVertical)
                    stripFader = slider;
            expect (stripFader != nullptr);
            if (stripFader)
            {
                auto handler = stripFader->createAccessibilityHandler();
                auto* accessibleGain = handler ? handler->getValueInterface() : nullptr;
                expect (accessibleGain != nullptr);
                if (accessibleGain)
                {
                    accessibleGain->setValueAsString ("-12");
                    expectWithinAbsoluteError (player.getConsoleState().findChannel ("speaker.L")->faderDb, -12.0f, 0.001f);
                    accessibleGain->setValueAsString (juce::String::fromUTF8 ("−60"));
                    expectWithinAbsoluteError (player.getConsoleState().findChannel ("speaker.L")->faderDb, -60.0f, 0.001f);
                    accessibleGain->setValueAsString ("-3,5 dB dB");
                    accessibleGain->setValueAsString ("0 noise");
                    accessibleGain->setValueAsString ("7");
                    expectWithinAbsoluteError (player.getConsoleState().findChannel ("speaker.L")->faderDb, -60.0f, 0.001f);
                }
            }
            gain->setText ("0", juce::sendNotificationSync);
        }

        beginTest ("Changing mix layout keeps the Master column fixed when the bank starts scrolling");
        for (const int width : { 1040, 1127, 1240 })
        {
            main.setSize (width, width == 1040 ? 700 : 800);
            juce::Rectangle<int> column;
            const auto inspectorOpen = player.getConsoleState().inspectorExpanded;
            for (const auto layout : { OutputLayout::stereo, OutputLayout::sevenOneTwo, OutputLayout::sevenOneFour,
                                       OutputLayout::nineOneFour, OutputLayout::sevenOneSix, OutputLayout::nineOneSix })
            {
                main.outputLayoutBox.setSelectedId (static_cast<int> (layout) + 1, juce::sendNotificationSync);
                main.finishPresentationAnimations();
                expect (player.getOutputLayout() == layout, player.getLastStatusMessage());
                const auto bounds = boundsInMain (*master);
                if (column.isEmpty()) column = bounds;
                expect (player.getConsoleState().inspectorExpanded == inspectorOpen);
                expect (bounds == column,
                        juce::String (width) + " " + toString (layout) + " " + column.toString() + " -> " + bounds.toString());
                const auto* viewport = left->findParentComponentOfClass<juce::Viewport>();
                if (! viewport) { expect (false); return; }
                const auto view = viewport->getViewArea();
                for (auto* child : left->getParentComponent()->getChildren())
                    if (child->isVisible() && view.intersects (child->getBounds()))
                        expect (view.contains (child->getBounds()), toString (layout) + " cropped " + child->getBounds().toString());
                if (width != 1127)
                    saveImage ("mix-" + juce::String (width) + "-" + toString (layout) + ".png");
            }
        }
        beginTest ("Overflowing banks reveal the newly selected channel and leave Master fixed");
        expect (player.setOutputLayout (OutputLayout::nineOneSix).isEmpty());
        main.updateTransportState();
        const auto masterPosition = boundsInMain (*master);
        auto* nextBank = dynamic_cast<juce::Button*> (main.consoleMixer.findChildWithID ("console.nextPage"));
        auto* previousBank = dynamic_cast<juce::Button*> (main.consoleMixer.findChildWithID ("console.previousPage"));
        auto* bankView = left->findParentComponentOfClass<juce::Viewport>();
        expect (bankView && nextBank && previousBank && placed (*nextBank) && placed (*previousBank));
        if (!bankView || !nextBank || !previousBank) return;
        const auto firstPage = bankView->getViewArea();
        nextBank->onClick();
        main.refreshConsole();
        expectEquals (bankView->getViewArea().getX(), firstPage.getRight() + 3);
        expect (boundsInMain (*master) == masterPosition && previousBank->isEnabled());
        previousBank->onClick();
        expect (bankView->getViewArea() == firstPage);
        main.consoleMixer.setMasterSpeakerView (OutputStageComponent::SpeakerView::spatial);
        const auto mapPosition = boundsInMain (*master);
        auto* map = dynamic_cast<juce::Button*> (master->findChildWithID ("master.map"));
        auto* groups = dynamic_cast<juce::Button*> (master->findChildWithID ("master.groups"));
        expect (map && groups && placed (*map) && placed (*groups));
        if (! map || ! groups) return;
        expect (map->getToggleState() && ! groups->getToggleState());
        expect (! map->getBounds().intersects (groups->getBounds()));
        const auto beforeViewChange = player.getStateRevision();
        const auto attachments = audio->callbackAttachments;
        groups->triggerClick();
        expect (wait ([&] { return groups->getToggleState() && ! map->getToggleState(); }));
        expect (player.getStateRevision() == beforeViewChange);
        expectEquals (audio->callbackAttachments, attachments);
        const auto lastId = consoleSpeakerId (toAudioChannelSet (OutputLayout::nineOneSix).getChannelTypes().getLast());
        main.selectConsoleStrip (lastId);
        main.finishPresentationAnimations();
        auto* last = findStrip (findStrip, main.consoleMixer, lastId);
        expect (last && boundsInMain (*last).getRight() <= mapPosition.getX()
                && boundsInMain (main.consoleMixer).contains (boundsInMain (*last)));
        expect (boundsInMain (*master) == mapPosition);
        expect (groups->getToggleState());
        auto& meter = main.consoleMixer.masterMeter();
        map->triggerClick();
        expect (wait ([&] { return map->getToggleState() && ! groups->getToggleState(); }));

        main.consoleMixer.setMasterSpeakerView (OutputStageComponent::SpeakerView::standard);
        beginTest ("Spatial replaces the strip bank and inspector while keeping the mixer tabs and transport accessible");
        auto& room = main.speakerRoom;
        auto* sourceButton = signalStage (main.consoleViews, "source");
        auto* sourceControls = main.consoleMixer.findChildWithID ("console.source");
        expect (sourceButton && sourceControls);
        if (! sourceButton || ! sourceControls) return;
        auto* inputButton = signalStage (main.consoleViews, "input");
        auto* spatialButton = signalStage (main.consoleViews, "spatial");
        auto* outputButton = signalStage (main.consoleViews, "mixer");
        auto* inputs = left->getParentComponent()->findChildWithID ("console.inputs");
        expect (inputButton && spatialButton && outputButton && inputs);
        if (! inputButton || ! spatialButton || ! outputButton || ! inputs) return;
        const auto hitCentre = [&] (juce::Component& part)
        {
            auto* hit = main.getComponentAt (boundsInMain (part).getCentre());
            return hit == &part || (hit && part.isParentOf (hit));
        };
        const auto checkView = [&] (const juce::Button* selected)
        {
            main.finishPresentationAnimations();
            int previousRight = 0, previousOrder = 0;
            for (auto* tab : { sourceButton, inputButton, spatialButton, outputButton })
            {
                expect (placed (*tab) && tab->isEnabled() && hitCentre (*tab), tab->getComponentID());
                const auto bar = boundsInMain (main.consoleViews);
                for (const auto y : { bar.getY() + bar.getHeight() / 4, bar.getBottom() - bar.getHeight() / 4 })
                    expect (main.getComponentAt (boundsInMain (*tab).getCentreX(), y) == tab,
                            tab->getComponentID() + " title and status share one hit target");
                expect (tab->getToggleState() == (tab == selected), tab->getComponentID());
                expect (tab->getX() >= previousRight && tab->getExplicitFocusOrder() > previousOrder,
                        tab->getComponentID());
                previousRight = tab->getRight();
                previousOrder = tab->getExplicitFocusOrder();
            }
            expect (placed (main.addConsoleChannel) == (selected == outputButton));
            expect (placed (main.consoleRacks) == (selected == outputButton));
            for (auto* action : std::initializer_list<juce::Component*> {
                    &main.bypassAllEffectsButton, &main.clearEffectTailsButton, &main.effectsButton,
                    &main.meterModeBox, &main.resetMeterButton, &main.effectPresetControls.selector,
                    &main.effectPresetControls.actions })
                expect (placed (*action) == (selected == outputButton), action->getTitle());
            expect (placed (main.outputLayoutBox) && placed (main.monitoringBox));
            expect (hitCentre (main.outputLayoutBox), "Mix layout centre must be clickable");
            expect (hitCentre (main.monitoringBox), "Monitoring centre must be clickable");
            if (selected == outputButton)
            {
                expect (hitCentre (main.addConsoleChannel) && hitCentre (main.consoleRacks));
                expect (boundsInMain (*outputButton).getBottom() <= boundsInMain (main.consoleRacks).getY());
                expectEquals (boundsInMain (main.consoleRacks).getCentreY(), boundsInMain (main.addConsoleChannel).getCentreY());
            }
            const auto spatial = selected == spatialButton;
            const auto source = selected == sourceButton;
            expect (placed (room) == spatial && placed (*master) == (selected == outputButton));
            expect (placed (main.consoleInspector) == (selected == outputButton));
            expect (placed (*sourceControls) == source);
            if (source)
            {
                expectEquals (sourceControls->getWidth(), main.consoleMixer.getWidth());
                checkSourceLayout (*sourceControls);
            }
            expect (placed (*inputs) == (selected == inputButton) && placed (*left) == (selected == outputButton));
            if (spatial)
            {
                expect (room.getParentComponent() == &main.consoleMixer && ! room.isCurrentlyModal());
                const auto area = main.consoleMixer.getLocalBounds();
                expect (room.getBounds() == area && !placed (main.meterModeBox) && !placed (main.resetMeterButton),
                        "Spatial uses the row below the signal path for its own controls");
                expect (! boundsInMain (room).intersects (boundsInMain (main.playPauseButton)));
                expect (placed (main.playPauseButton) && hitCentre (main.playPauseButton));
            }
            else if (selected == inputButton)
            {
                const auto* bank = inputs->findParentComponentOfClass<juce::Viewport>();
                expect (bank && boundsInMain (*bank) == boundsInMain (main.consoleMixer));
            }
            else if (selected == outputButton)
            {
                auto* hit = main.getComponentAt (boundsInMain (meter).getCentre());
                expect (hit && ! dynamic_cast<juce::Button*> (hit), "The Master meter is a readout");
            }
        };
        const auto selectView = [&] (juce::Button* tab)
        {
            expect (hitCentre (*tab));
            tab->triggerClick();
            expect (wait ([&] { return tab->getToggleState() && placed (room) == (tab == spatialButton); }));
            checkView (tab);
        };
        checkView (outputButton);
        const auto fullConsole = boundsInMain (main.consoleMixer).getUnion (boundsInMain (main.consoleInspector));
        const auto beforeOrbit = player.getStateRevision();
        selectView (spatialButton);
        expect (boundsInMain (main.consoleMixer) == fullConsole);
        auto* speakers = dynamic_cast<juce::Button*> (room.findChildWithID ("master.speakers"));
        auto* objects = dynamic_cast<juce::Button*> (room.findChildWithID ("master.objects"));
        auto* combined = dynamic_cast<juce::Button*> (room.findChildWithID ("master.combined"));
        expect (speakers && objects && combined);
        if (! speakers || ! objects || ! combined) return;
        expect (speakers->getToggleState() && ! room.showsObjects());
        expect (room.controlsOpen());
        auto* sidebar = dynamic_cast<juce::Viewport*> (room.findChildWithID ("spatial.viewport"));
        expect (sidebar && placed (*sidebar) && sidebar->getViewedComponent());
        if (! sidebar || ! sidebar->getViewedComponent()) return;
        auto* controls = sidebar->getViewedComponent()->findChildWithID ("spatial.controls");
        if (! controls) { expect (false); return; }
        auto* layoutChoice = &main.outputLayoutBox;
        auto* monitorChoice = &main.monitoringBox;
        for (const auto* id : { "spatial.monitor.before", "spatial.monitor.after", "spatial.speakerAngle",
                                "spatial.recenter", "spatial.layout.nineOneSix" })
        {
            const auto* control = controls->findChildWithID (id);
            expect (control && ! control->isVisible(), id);
        }
        expect (! room.keyPressed (juce::KeyPress ('2')) && speakers->getToggleState() && room.controlsOpen());
        auto* editSpeakers = dynamic_cast<juce::Button*> (room.findChildWithID ("spatial.editSpeakers"));
        auto* setup = sidebar->getViewedComponent()->findChildWithID ("spatial.setup");
        if (! editSpeakers || ! setup) { expect (false); return; }
        const auto checkToolbar = [&]
        {
            for (int width : { 1040, 1240 })
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                checkView (spatialButton);
                expect (placed (room.spatialTab) == placed (*sidebar) && placed (room.monitorTab) == placed (*sidebar)
                        && placed (*editSpeakers) == placed (*sidebar) && hitCentre (room.panner));
                int previousRight = 0, previousFocus = 0;
                for (auto* button : room.getChildren())
                {
                    if (! button->isVisible() || ! dynamic_cast<juce::Button*> (button)) continue;
                    expect (placed (*button) && room.getLocalBounds().contains (button->getBounds())
                            && hitCentre (*button), button->getComponentID());
                    expect (button->getX() >= previousRight && button->getExplicitFocusOrder() > previousFocus,
                            button->getComponentID());
                    previousRight = button->getRight();
                    previousFocus = button->getExplicitFocusOrder();
                }
                expect (! objects->isVisible() && ! combined->isVisible() && ! speakers->isVisible());
            }
        };
        checkToolbar();
        editSpeakers->triggerClick();
        expect (wait ([&] { return placed (*setup) && speakers->getToggleState(); }));
        checkToolbar();
        expect (! controls->isVisible());
        expect (room.keyPressed (juce::KeyPress ('4')) && ! placed (*sidebar));
        expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)) && placed (*setup));
        expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
        expect (wait ([&] { return placed (*controls) && speakers->getToggleState() && ! setup->isVisible(); }));
        expect (room.keyPressed (juce::KeyPress ('4')) && ! room.controlsOpen() && ! room.showsObjects());
        expect (hitCentre (*layoutChoice) && hitCentre (*monitorChoice));
        expect (! room.keyPressed (juce::KeyPress ('1')) && ! room.controlsOpen());
        checkToolbar();
        beginTest ("Spatial view changes preserve the camera and Escape restores the output bank");
        const auto image = [&]
        {
            return room.createComponentSnapshot (room.getLocalBounds().reduced (180, 180));
        };
        const auto home = image();
        const auto matches = [&] (const juce::Image& reference)
        {
            const auto current = image();
            for (int y = 0; y < reference.getHeight(); ++y)
                for (int x = 0; x < reference.getWidth(); ++x)
                    if (current.getPixelAt (x, y) != reference.getPixelAt (x, y)) return false;
            return true;
        };
        const auto mouse = [&] (float dx, float dy)
        {
            const auto origin = room.getLocalBounds().getCentre().toFloat();
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(),
                origin.translated (dx, dy), juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0,
                &room, &room, now, origin, now, 1, ! juce::exactlyEqual (dx, 0.0f) || ! juce::exactlyEqual (dy, 0.0f));
        };
        room.mouseDown (mouse (0, 0));
        room.mouseDrag (mouse (130, -45));
        room.mouseUp (mouse (130, -45));
        expect (! matches (home));
        const auto turned = image();
        expect (! placed (*objects) && ! placed (*combined) && ! objects->isEnabled() && ! combined->isEnabled());
        expect (! room.keyPressed (juce::KeyPress ('3')) && ! room.showsObjects());
        expect (matches (turned), "Changing spatial modes must preserve the camera");
        room.mouseDoubleClick (mouse (0, 0));
        expect (matches (home));
        juce::MouseWheelDetails wheel {};
        wheel.deltaY = 0.35f;
        room.mouseWheelMove (mouse (0, 0), wheel);
        expect (! matches (home));
        expect (room.keyPressed (juce::KeyPress (juce::KeyPress::homeKey)) && matches (home));
        expect (! room.keyPressed (juce::KeyPress ('2')) && speakers->getToggleState());
        expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
        expect (room.controlsOpen() && placed (*controls));
        expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
        checkView (outputButton);
        expect (boundsInMain (*master) == masterPosition);
        expect (player.getStateRevision() == beforeOrbit);
        expectEquals (audio->callbackAttachments, attachments);
        selectView (spatialButton);
        expect (speakers->getToggleState() && ! room.showsObjects());
        const bool mixerInspectorOpen = player.getConsoleState().inspectorExpanded;
        selectView (inputButton);
        expect (player.setOutputLayout (OutputLayout::stereo).isEmpty());
        main.updateTransportState();
        beginTest ("The stereo Spatial tab opens the panner and routes edits without reattaching the device");
        checkView (inputButton);
        expect (! map->isVisible() && ! groups->isVisible());
        const auto stereoConsole = boundsInMain (main.consoleMixer);
        selectView (spatialButton);
        expect (boundsInMain (main.consoleMixer) == stereoConsole && room.controlsOpen());
        expect (! room.showsObjects() && ! placed (*objects) && ! placed (*combined) && ! objects->isEnabled() && ! combined->isEnabled());
        expect (! room.keyPressed (juce::KeyPress ('2')));
        const auto original = player.getSpatialSettings();
        const auto originalSetup = audio->setupChanges;
        const auto click = [&] (juce::Component& owner, const char* id)
        {
            auto* button = dynamic_cast<juce::Button*> (owner.findChildWithID (id));
            if (button) SkinScrollViewport::revealInViewports (*button);
            expect (button && placed (*button) && button->isEnabled() && hitCentre (*button), id);
            if (button && button->isEnabled()) button->triggerClick();
        };
        std::map<int, std::map<juce::String, juce::Rectangle<int>>> spatialAnchors;
        const auto checkControls = [&]
        {
            for (int width : { 1040, 1240 })
            {
                main.setSize (width, width == 1040 ? 700 : 800);
                checkView (spatialButton);
                expect (hitCentre (*layoutChoice) && hitCentre (*monitorChoice));
                expect (boundsInMain (*layoutChoice).getRight() <= boundsInMain (*monitorChoice).getX()
                        && layoutChoice->getExplicitFocusOrder() < monitorChoice->getExplicitFocusOrder(),
                        "Mix / Monitoring focus " + juce::String (layoutChoice->getExplicitFocusOrder()) + " / " + juce::String (monitorChoice->getExplicitFocusOrder()));
                expect (! boundsInMain (*monitorChoice).intersects (boundsInMain (*sidebar)));
                for (const auto* id : { "spatial.monitor.before", "spatial.monitor.direct", "spatial.monitor.after",
                                       "spatial.direct", "spatial.source", "spatial.point", "spatial.pair",
                                       "spatial.motion", "spatial.azimuth", "spatial.elevation", "spatial.distance",
                                       "spatial.monitor.bypass", "spatial.recenter", "spatial.yaw", "spatial.pitch" })
                {
                    const auto* child = controls->findChildWithID (id);
                    if (!child || !child->isVisible()) continue;
                    const auto [it, added] = spatialAnchors[width].emplace (id, child->getBounds());
                    if (!added) expect (it->second == child->getBounds(), juce::String (id) + " moved from "
                                      + it->second.toString() + " to " + child->getBounds().toString());
                }
                const auto* first = controls->findChildWithID (room.monitorTab.getToggleState()
                    ? "spatial.monitor.direct" : "spatial.direct");
                if (first && placed (*first))
                {
                    auto headerRow = first->getBounds().withX (0).withWidth (controls->getWidth());
                    const auto [it, added] = spatialAnchors[width].emplace ("sidebar first row", headerRow);
                    if (! added) expect (it->second == headerRow, "The first row moved when switching Scene and Monitor");
                }
                // JUCE releases triggerClick's pressed appearance on the timer after its first paint.
                room.createComponentSnapshot (room.getLocalBounds());
                if (Spatial::movable (player.getSpatialSettings().mode) && output.isNotEmpty())
                {
                    expect (wait ([&]
                    {
                        for (auto* child : controls->getChildren())
                            if (auto* button = dynamic_cast<juce::Button*> (child); button && button->isVisible() && button->isDown())
                                return false;
                        return true;
                    }));
                    saveImage (juce::String ("panner-") + (player.getMonitorMode() == MonitorMode::before ? "binaural-"
                               : player.getSpatialSettings().mode == Spatial::Mode::pair ? "pair-" : "stereo-")
                               + juce::String (width) + ".png");
                }
                for (const auto* child : controls->getChildren())
                {
                    if (! child->isVisible()) continue;
                    expect (placed (*child) && controls->getLocalBounds().contains (child->getBounds()), child->getComponentID());
                    for (const auto* other : controls->getChildren())
                        if (child != other && other->isVisible()) expect (! child->getBounds().intersects (other->getBounds()), child->getComponentID());
                }
            }
        };
        const auto switchMonitor = [&] (MonitorMode mode)
        {
            room.showMonitorControls();
            click (*controls, mode == MonitorMode::before ? "spatial.monitor.before" : "spatial.monitor.direct");
            expect (wait ([&] { return player.getMonitorMode() == mode; }), player.getLastStatusMessage());
            main.updateTransportState();
            expectEquals (monitorChoice->getSelectedId(), static_cast<int> (mode) + 1);
        };
        checkControls();
        switchMonitor (MonitorMode::before);
        auto* angle = dynamic_cast<ConsoleKnob*> (controls->findChildWithID ("spatial.speakerAngle"));
        expect (angle && placed (*angle));
        if (! angle) return;
        checkControls();
        click (room, "spatial.editSpeakers");
        expect (wait ([&] { return placed (*setup); }));
        auto* leftAngle = dynamic_cast<ConsoleKnob*> (setup->findChildWithID ("spatial.setup.azimuth"));
        if (! leftAngle) { expect (false); return; }
        leftAngle->onChange (-37.5);
        auto editedPair = player.getSpatialSettings();
        expect (editedPair.map (OutputLayout::stereo, true).slots[0].moved);
        editedPair.map (OutputLayout::stereo, true).assign (0, 1);
        player.setSpatialSettings (editedPair);
        click (room, "spatial.editSpeakers");
        expect (wait ([&] { return placed (*angle); }));
        angle->onChange (45.);
        expectEquals (player.getSpatialSettings().speakerAngle, 45.f);
        const auto slots = player.getSpatialSettings().map (OutputLayout::stereo, true).slots;
        expect (! slots[0].moved && ! slots[1].moved && slots[0].input (0) == 1 && slots[1].input (1) == 0);
        switchMonitor (MonitorMode::speakers);
        room.showRenderingControls();
        expect (! angle->isVisible());
        click (*controls, "spatial.source");
        expect (wait ([&] { return player.getSpatialSettings().mode == Spatial::Mode::pair; }));
        checkControls();
        click (*controls, "spatial.point");
        expect (wait ([&] { return player.getSpatialSettings().mode == Spatial::Mode::point; }));
        checkControls();
        click (*controls, "spatial.pair");
        expect (wait ([&] { return player.getSpatialSettings().mode == Spatial::Mode::pair; }));
        checkControls();
        beginTest ("Spatial fits the panner to the workspace while retaining navigation and the selected panel");
        const auto initialTheme = player.getAppearanceMode();
        for (int width : { 1040, 1240 })
        {
            player.setAppearanceMode (width == 1040 ? AppearanceMode::light : AppearanceMode::dark);
            main.updateTransportState();
            main.setSize (width, width == 1040 ? 700 : 800);
            main.finishPresentationAnimations();
            const auto span = [&]
            {
                room.createComponentSnapshot (room.scene);
                if (! room.room) return 0.f;
                return room.room->bearing (-90, 1).getDistanceFrom (room.room->bearing (90, 1));
            };
            const auto current = span();
            const auto dock = boundsInMain (room);
            const auto before = room.scene;
            const auto toggle = room.panner.getBounds();
            const auto tabCentre = room.getLocalPoint (&room.spatialTab, room.spatialTab.getLocalBounds().getCentre());
            expect (current > 0 && placed (*sidebar));
            saveImage ("panner-docked-" + juce::String (width) + ".png");
            expect (room.keyPressed (juce::KeyPress ('4')));
            expect (! placed (*sidebar) && room.scene.getWidth() == room.getWidth() && span() > current);
            expect (boundsInMain (room) == dock && room.getParentComponent() == &main.consoleMixer);
            expect (room.panner.getBounds() == toggle && room.getComponentAt (tabCentre) == &room);
            expect (! placed (room.spatialTab) && ! placed (room.monitorTab) && ! placed (*editSpeakers));
            checkView (spatialButton);
            expect (hitCentre (*layoutChoice) && hitCentre (*monitorChoice) && hitCentre (room.panner));
            saveImage ("panner-wide-" + juce::String (width) + ".png");
            if (room.room)
            {
                const auto settings = player.getSpatialSettings();
                const auto moveTo = [&] (float degrees)
                {
                    const auto offset = room.room->bearing (degrees, .625f) - room.getLocalBounds().getCentre().toFloat();
                    return mouse (offset.x, offset.y);
                };
                room.mouseDown (moveTo (0));
                room.mouseDrag (moveTo (45));
                room.mouseUp (moveTo (45));
                expectWithinAbsoluteError (Spatial::at (player.getSpatialSettings(), 0).azimuth, 45.f, .1f);
                player.setSpatialSettings (settings);
            }
            expect (room.keyPressed (juce::KeyPress ('4')));
            expect (room.scene == before && room.spatialTab.getToggleState() && placed (*controls));
            expectWithinAbsoluteError (span(), current, .01f);
        }
        player.setAppearanceMode (initialTheme);
        main.updateTransportState();
        beginTest ("Room hints stay next to the hovered point, clear of the Studio toolbar and meters");
        {
            TestUiRoot host;
            host.setBounds (94, 53, 1240, 800);
            host.addToDesktop (0);
            host.setVisible (true);
            host.addAndMakeVisible (main);
            const auto previousTheme = player.getAppearanceMode();
            for (int width : { 1040, 1240 })
            {
                player.setAppearanceMode (width == 1040 ? AppearanceMode::light : AppearanceMode::dark);
                main.setSize (width, width == 1040 ? 700 : 800);
                main.updateTransportState();
                main.resized();
                main.finishPresentationAnimations();
                const auto* path = main.consoleMixer.visibleSignalPath();
                expect (path != nullptr);
                if (path)
                {
                    const auto saved = *path;
                    auto idle = saved;
                    idle.scene = {};
                    main.consoleMixer.updateSignalPath (idle);
                    const auto hint = spatialButton->getTooltip();
                    main.skinAdapter.setTooltipTarget (spatialButton, &main);
                    expect (hint.isNotEmpty() && hint == spatialButton->getTitle(),
                            "A stage without a status should expose its action alone to pointer and accessibility users");
                    const auto target = boundsInMain (*spatialButton);
                    spatialButton->setState (juce::Button::buttonOver);
                    main.tooltipWindow.displayTip (main.localPointToGlobal (target.getCentre()), hint);
                    expect (main.tooltipWindow.isVisible() && ! main.tooltipWindow.getBounds().intersects (target));
                    saveImage ("signal-path-hover-" + juce::String (width) + ".png");
                    main.tooltipWindow.hideTip();
                    spatialButton->setState (juce::Button::buttonNormal);
                    main.consoleMixer.updateSignalPath (saved);
                }
                room.createComponentSnapshot (room.getLocalBounds());
                if (! room.room) { expect (false, "No room projection"); break; }
                const auto field = room.room->fieldBounds();
                const auto visible = main.getLocalArea (&room, field);
                const auto hover = [&] (juce::Point<int> pos)
                {
                    const auto delta = pos - room.getLocalBounds().getCentre();
                    room.mouseMove (mouse (static_cast<float> (delta.x), static_cast<float> (delta.y)));
                    return room.getTooltip();
                };
                main.skinAdapter.setTooltipTarget (&room, &main);
                for (const auto point : { field.reduced (5).getTopLeft(), field.reduced (5).getBottomRight(),
                                         field.getRelativePoint (.7f, .21f) })
                {
                    const auto hint = hover (point);
                    if (hint.isEmpty()) { expect (false, "No hint inside the field"); continue; }
                    const auto cursor = main.getLocalPoint (&room, point);
                    main.tooltipWindow.displayTip (main.localPointToGlobal (cursor), hint);
                    const auto tip = main.tooltipWindow.getBounds();
                    expect (visible.contains (tip) && ! tip.contains (cursor), tip.toString() + " in " + visible.toString());
                    expect (tip.expanded (24).contains (cursor), "The tip must stay by the pointer");
                    if (point == field.getRelativePoint (.7f, .21f))
                    {
                        expect (tip.getBottom() < cursor.y, "Use the free space above the pointer, away from the room centre");
                        saveImage ("panner-hover-" + juce::String (width) + ".png");
                    }
                    main.tooltipWindow.mouseMove (mouse (0, 0));
                    expect (! main.tooltipWindow.isVisible(), "Moving on the canvas clears the old tip");
                }
                expect (hover ({ field.getCentreX(), field.getBottom() + 2 }).isEmpty());
                room.mouseExit (mouse (0, 0));
                main.skinAdapter.setTooltipTarget (nullptr);
            }
            host.removeChildComponent (&main);
            player.setAppearanceMode (previousTheme);
            main.updateTransportState();
            main.resized();
            main.finishPresentationAnimations();
        }
        for (int width : { 1040, 1240 })
        {
            main.setSize (width, width == 1040 ? 700 : 800);
            main.finishPresentationAnimations();
            const auto toolbar = boundsInMain (main.consoleViews);
            const auto scene = boundsInMain (room);
            const auto field = room.scene;
            const auto panel = boundsInMain (*sidebar);
            main.setQueueOpen (true);
            main.finishPresentationAnimations();
            expect (boundsInMain (main.consoleViews) == toolbar);
            expect (boundsInMain (room).getY() == scene.getY());
            expect (! boundsInMain (room).intersects (boundsInMain (main.playlistTable)));
            expect (hitCentre (*spatialButton) && hitCentre (*monitorChoice));
            expect (room.scene.getWidth() >= field.getWidth() - 40 && room.scene.getY() == field.getY());
            expect (room.controlsOpen() && hitCentre (room.bypass));
            saveImage ("spatial-queue-" + juce::String (width) + ".png");
            main.setQueueOpen (false);
            main.finishPresentationAnimations();
            expect (boundsInMain (room) == scene && room.scene == field,
                    "Queue close " + scene.toString() + " -> " + boundsInMain (room).toString()
                    + " field " + field.toString() + " -> " + room.scene.toString());
            expect (placed (*sidebar) && boundsInMain (*sidebar) == panel,
                    "Sidebar " + panel.toString() + " -> " + boundsInMain (*sidebar).toString());
        }
        if (output.isNotEmpty())
        {
            const auto previous = player.getSpatialSettings();
            auto raised = previous;
            raised.centre = { .5f, 44.f, 2.14f };
            raised.width = 92.6f;
            raised.rotation = -4.3f;
            player.setSpatialSettings (raised);
            const auto theme = player.getAppearanceMode();
            player.setAppearanceMode (AppearanceMode::dark);
            main.updateTransportState();
            main.resized();
            main.finishPresentationAnimations();
            room.mouseDown (mouse (-230, -60));
            room.mouseDrag (mouse (-173, 0));
            room.mouseUp (mouse (-173, 0));
            wheel.deltaY = 1.08f;
            room.mouseWheelMove (mouse (-180, 0), wheel);
            saveImage ("panner-zoom.png");
            room.keyPressed (juce::KeyPress (juce::KeyPress::homeKey));
            player.setAppearanceMode (theme);
            player.setSpatialSettings (previous);
            main.updateTransportState();
            main.resized();
            main.finishPresentationAnimations();
        }
        switchMonitor (MonitorMode::before);
        checkControls();
        expect (placed (*editSpeakers) && ! editSpeakers->isEnabled());
        switchMonitor (MonitorMode::speakers);
        expect (editSpeakers->isEnabled() && player.getSpatialSettings().mode == Spatial::Mode::pair);
        switchMonitor (MonitorMode::before);
        expectEquals (player.getSpatialSettings().speakerAngle, 45.f);
        const auto attached = audio->callbackAttachments;
        const auto* monitorPower = controls->findChildWithID ("spatial.monitor.bypass");
        if (! monitorPower) { expect (false); return; }
        const auto monitorAction = monitorPower->getTitle();
        const auto sceneAction = room.bypass.getTitle();
        const auto monitorBounds = boundsInMain (*monitorPower);
        click (*controls, "spatial.monitor.bypass");
        expect (wait ([&] { return player.getSpatialSettings().monitorBypassed; }));
        expect (! player.getSpatialSettings().bypassed && player.getSpatialSettings().mode == Spatial::Mode::pair);
        expect (monitorPower->getTitle() != monitorAction && room.bypass.getTitle() == sceneAction);
        expect (boundsInMain (*monitorPower) == monitorBounds);
        saveImage ("monitor-bypass.png");
        click (*controls, "spatial.monitor.bypass");
        expect (wait ([&] { return ! player.getSpatialSettings().monitorBypassed; }));
        expect (monitorPower->getTitle() == monitorAction && room.bypass.getTitle() == sceneAction);
        room.showRenderingControls();
        click (*controls, "spatial.direct");
        expect (wait ([&] { return player.getSpatialSettings().mode == Spatial::Mode::direct; }));
        click (*controls, "spatial.source");
        expect (wait ([&] { return player.getSpatialSettings().mode == Spatial::Mode::pair; }));
        expect (player.getMonitorMode() == MonitorMode::before);
        auto* drawButton = dynamic_cast<juce::Button*> (controls->findChildWithID ("spatial.draw"));
        if (! drawButton) { expect (false); return; }
        const auto beforeDraw = player.getSpatialSettings();
        click (*controls, "spatial.draw");
        expect (wait ([&] { return drawButton->getToggleState(); }));
        expect (player.getSpatialSettings() == beforeDraw);
        room.mouseDown (mouse (-240, -40));
        room.mouseDrag (mouse (-135, -75));
        room.mouseDrag (mouse (0, 50));
        room.mouseUp (mouse (0, 50));
        expect (player.getSpatialSettings().motion == Spatial::Motion::custom && player.getSpatialSettings().pathSize >= 3);
        const auto beforeClear = Spatial::at (player.getSpatialSettings(), player.getCurrentPositionSeconds());
        click (*controls, "spatial.clear");
        expect (wait ([&] { return player.getSpatialSettings().pathSize == 0; }));
        expect (player.getSpatialSettings().centre == beforeClear);
        expectEquals (audio->callbackAttachments, attached);
        switchMonitor (MonitorMode::speakers);
        room.showRenderingControls();
        expectEquals (audio->setupChanges, originalSetup);
        player.setSpatialSettings (original);
        beginTest ("System audio exposes Orbit, live paths and separate physical and virtual speaker maps");
        {
            SystemAudioFeed feed;
            const auto theme = player.getAppearanceMode();
            const auto savedSize = main.getLocalBounds();
            const auto start = player.selectAudioInput (moonwake::live::systemAudioDeviceID);
            if (start.isNotEmpty() || ! player.setPlaying (true)) { expect (false, player.getLastStatusMessage()); return; }
            juce::AudioBuffer<float> live (2, 256);
            feed.push (8);
            const auto advance = [&] (int blocks)
            {
                for (int n = 0; n < blocks; ++n)
                {
                    feed.push();
                    audio->render (live);
                }
                main.updateTransportState();
                room.refreshMeters();
            };
            const auto picture = [&] (const juce::String& name)
            {
                if (output.isNotEmpty())
                {
                    // Release the synthetic click and dismiss the offline media provider notice.
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (190);
                    if (main.statusFeedback.dismissCurrent()) main.updateStatus();
                }
                for (int width : { 1040, 1240 })
                {
                    player.setAppearanceMode (width == 1040 ? AppearanceMode::light : AppearanceMode::dark);
                    main.setSize (width, width == 1040 ? 700 : 800);
                    main.updateTransportState();
                    main.resized();
                    main.finishPresentationAnimations();
                    checkView (spatialButton);
                    const auto sceneTop = boundsInMain (room).getY();
                    for (auto* item : std::array<juce::Component*, 3> { &main.consoleViews, &main.outputLayoutBox,
                                                                      &main.monitoringBox })
                        expect (placed (*item) && boundsInMain (*item).getBottom() <= sceneTop && hitCentre (*item),
                                item->getComponentID() + " is covered by the scene");
                    expect (placed (*sidebar) == room.controlsOpen() && placed (*editSpeakers) == placed (*sidebar));
                    if (room.controlsOpen()) expect (hitCentre (*editSpeakers));
                    expect (hitCentre (room.bypass) && hitCentre (room.panner));
                    saveImage ("live-" + name + "-" + juce::String (width) + ".png");
                }
            };
            advance (24);
            const auto dryLeft = live.getMagnitude (0, 0, 256);
            const auto dryRight = live.getMagnitude (1, 0, 256);
            expect (player.isSpatialSourceAvailable() && placed (*editSpeakers));
            expectWithinAbsoluteError (main.consoleMixer.playbackSeconds(), 24. * 256 / 48000., 1.e-8);
            expect (live.getMagnitude (0, 0, 256) > live.getMagnitude (1, 0, 256));
            picture ("direct");
            // Capture before the next meter tick can repair a stale projection.
            const auto checkPage = [&] (juce::Component& owner, const char* id, bool positions)
            {
                auto* key = dynamic_cast<juce::Button*> (owner.findChildWithID (id));
                if (! key || ! placed (*key) || ! key->isEnabled() || ! hitCentre (*key))
                {
                    expect (false, id);
                    return;
                }
                key->onClick();
                room.createComponentSnapshot (room.scene);
                expect (placed (*setup) && leftAngle->isVisible() == positions, id);
                expect (room.room.has_value() == positions && room.reset.isVisible() == positions,
                        juce::String (id) + " must open with the matching projection on its first frame");
            };
            checkPage (*controls, "spatial.monitor.ports", false);
            saveImage ("scene-ports-first-frame.png");
            expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (placed (*controls) && room.spatialTab.getToggleState());
            room.showMonitorControls();
            checkControls();
            picture ("speaker-monitor");
            checkPage (*controls, "spatial.monitor.ports", false);
            auto* ports = setup->findChildWithID ("spatial.setup.ports");
            expect (ports && placed (*ports));
            picture ("ports");
            expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (wait ([&] { return placed (*controls) && room.monitorTab.getToggleState(); }));
            click (room, "spatial.editSpeakers");
            expect (wait ([&] { return placed (*leftAngle); }));
            checkPage (*setup, "spatial.setup.ports", false);
            checkPage (*setup, "spatial.setup.room", true);
            leftAngle->setValue (-42.);
            leftAngle->onChange (-42.);
            expect (player.getSpatialSettings().map (OutputLayout::stereo, false).slots[0].moved);
            picture ("physical");
            click (room, "spatial.editSpeakers");
            expect (wait ([&] { return placed (*controls); }));
            switchMonitor (MonitorMode::before);
            advance (16);
            picture ("before-monitor");
            expect (wait ([&] { return placed (*angle); }));
            advance (16);
            const auto beforePlacement = player.getSpatialSettings();
            click (*controls, "spatial.position.right");
            auto* right = dynamic_cast<juce::Button*> (setup->findChildWithID ("spatial.setup.speaker.1"));
            if (! right) { expect (false, "Missing virtual right speaker"); return; }
            expect (wait ([&] { return placed (*right) && right->getToggleState(); }));
            expect (player.getSpatialSettings() == beforePlacement);
            picture ("right-speaker");
            click (room, "spatial.tab.monitor");
            expect (wait ([&] { return placed (*angle); }));
            click (*controls, "spatial.position.left");
            expect (wait ([&] { return placed (*leftAngle) && ports && ! ports->isVisible() && ! right->getToggleState(); }));
            leftAngle->setValue (-22.);
            leftAngle->onChange (-22.);
            const auto maps = player.getSpatialSettings();
            expectWithinAbsoluteError (maps.map (OutputLayout::stereo, false).slots[0].position ({}).azimuth, -42.f, .01f);
            expectWithinAbsoluteError (maps.map (OutputLayout::stereo, true).slots[0].position ({}).azimuth, -22.f, .01f);
            picture ("virtual");
            click (room, "spatial.editSpeakers");
            expect (wait ([&] { return placed (*angle); }));
            switchMonitor (MonitorMode::speakers);
            room.showRenderingControls();
            const auto liveAttachments = audio->callbackAttachments;
            click (*controls, "spatial.source");
            auto* motion = controls->findChildWithID ("spatial.motion");
            if (! wait ([&] { return motion && placed (*motion); })) { expect (false, "Missing live motion controls"); return; }
            click (*motion, "spatial.motion.orbit");
            expect (wait ([&] { return player.getSpatialSettings().motion == Spatial::Motion::orbit; }));
            const auto first = Spatial::at (player.getSpatialSettings(), main.consoleMixer.playbackSeconds());
            advance (165);
            expect (Spatial::at (player.getSpatialSettings(), main.consoleMixer.playbackSeconds()) != first,
                    "Monitoring mode changes must preserve the live motion clock");
            picture ("orbit");
            const auto orbitSettings = player.getSpatialSettings();
            expect (player.getMonitorMode() == MonitorMode::speakers && ! orbitSettings.bypassed);
            click (room, "spatial.bypass");
            expect (wait ([&] { return player.getSpatialSettings().bypassed; }));
            advance (16);
            expectWithinAbsoluteError (live.getMagnitude (0, 0, 256), dryLeft, .01f);
            expectWithinAbsoluteError (live.getMagnitude (1, 0, 256), dryRight, .01f);
            picture ("bypass");
            click (room, "spatial.bypass");
            expect (wait ([&] { return player.getSpatialSettings() == orbitSettings; }));
            advance (28);
            const auto compact = room.scene;
            const auto dock = boundsInMain (room);
            click (room, "master.panner");
            expect (wait ([&] { return ! room.controlsOpen() && room.scene.getWidth() > compact.getWidth(); }));
            expect (room.getParentComponent() == &main.consoleMixer && boundsInMain (room) == dock);
            picture ("wide");
            room.createComponentSnapshot (room.scene);
            expect (room.room.has_value());
            if (room.room)
            {
                const auto field = room.room->fieldBounds();
                expect (field.getBottom() < room.scene.getBottom(), "Stereo input meters retain their row");
                const juce::Point<int> meterPoint (field.getCentreX(), room.scene.getBottom() - 2);
                const auto delta = meterPoint - room.getLocalBounds().getCentre();
                room.mouseMove (mouse (static_cast<float> (delta.x), static_cast<float> (delta.y)));
                expect (room.getTooltip().isEmpty());
                room.mouseExit (mouse (0, 0));
            }
            expect (main.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            expect (room.controlsOpen() && room.scene == compact && placed (*controls));
            expect (player.getSpatialSettings() == orbitSettings);
            click (*controls, "spatial.draw");
            expect (wait ([&] { return drawButton->getToggleState(); }));
            room.mouseDown (mouse (-175, -38));
            room.mouseDrag (mouse (-100, -85));
            room.mouseDrag (mouse (65, -108));
            room.mouseDrag (mouse (170, -29));
            room.mouseDrag (mouse (80, 41));
            room.mouseUp (mouse (80, 41));
            expect (player.getSpatialSettings().motion == Spatial::Motion::custom && player.getSpatialSettings().pathSize >= 4);
            advance (65);
            picture ("path");
            click (*controls, "spatial.path.save");
            auto* name = dynamic_cast<juce::TextEditor*> (controls->findChildWithID ("spatial.path.name"));
            if (! name || ! wait ([&] { return placed (*name); })) { expect (false, "Missing path editor"); return; }
            name->setText ("Night drive");
            picture ("naming");
            click (*controls, "spatial.path.save");
            expect (wait ([&] { return player.currentSpatialPathPresetId().isNotEmpty(); }));
            const auto storedPath = player.currentSpatialPathPresetId();
            picture ("saved");
            click (*controls, "spatial.clear");
            expect (wait ([&] { return player.getSpatialSettings().pathSize == 0; }));
            expect (player.applySpatialPathPreset (storedPath).wasOk());
            advance (48);
            expect (player.getSpatialSettings().motion == Spatial::Motion::custom && player.getSpatialSettings().pathSize >= 4);
            expect (player.deleteSpatialPathPreset (storedPath).wasOk());
            expectEquals (audio->callbackAttachments, liveAttachments);
            expect (player.setPlaying (false));
            expect (player.selectAudioInput ({}).isEmpty());
            player.setSpatialSettings (original);
            player.setAppearanceMode (theme);
            main.setSize (savedSize.getWidth(), savedSize.getHeight());
            main.updateTransportState();
        }
        selectView (outputButton);
        expect (player.getConsoleState().inspectorExpanded == mixerInspectorOpen,
                "Switching the input, layout and Spatial tools preserves the Mixer inspector");
        beginTest ("Virtual buses share the right inspector and preserve fader travel");
        const auto group = player.createVirtualChannel (ConsoleBusRole::group, ConsoleBusFormat::stereo, "Mix Bus");
        const auto aux = player.createVirtualChannel (ConsoleBusRole::aux, ConsoleBusFormat::stereo, "Plate");
        expect (group.isNotEmpty () && aux.isNotEmpty ());
        beginTest ("Send racks grow one row at a time, scroll after three and stop at eight");
        main.selectConsoleStrip ("speaker.L", ConsoleMixerComponent::Section::equalizer);
        const auto sendTheme = player.getAppearanceMode();
        for (int width : { 1040, 1240 })
        {
            player.setAppearanceMode (width == 1040 ? AppearanceMode::light : AppearanceMode::dark);
            main.updateTransportState();
            main.setSize (width, width == 1040 ? 700 : 800);
            for (int mode : { 2, 5, 3 })
            {
                main.meterModeBox.setSelectedId (mode, juce::sendNotificationSync);
                main.refreshConsole();
                main.finishPresentationAnimations();
                const auto geometry = [&]
                {
                    return std::array { faderArea (*left), faderArea (*master), boundsInMain (*insert),
                                        boundsInMain (*masterInsert), left->overviewMeter(), master->overviewMeter() };
                };
                const auto emptyBank = geometry();
                const auto slot = boundsInMain (*send);
                const int pitch = lane->getHeight();
                auto* rightStrip = findStrip (findStrip, main.consoleMixer, "speaker.R");
                auto* neighbour = rightStrip ? sendRack (*rightStrip) : nullptr;
                expect (neighbour != nullptr);
                if (!neighbour) return;
                const auto sendTop = lane->getY();
                const auto refresh = [&] (int rows)
                {
                    main.refreshConsole();
                    main.finishPresentationAnimations();
                    expectEquals (lane->getHeight(), rows * pitch);
                    expectEquals (lane->getY(), sendTop);
                    expectEquals (neighbour->getHeight(), pitch);
                    expectEquals (faderArea (*left).getY(), faderArea (*master).getY());
                    expectEquals (faderArea (*left).getBottom(), emptyBank.front().getBottom());
                };
                const auto captureSend = [&] (const juce::String& state)
                {
                    if (mode == 2) saveImage ("send-" + juce::String (width) + "-" + state + ".png");
                };
                expect (hitCentre (*send) && lane->getViewHeight() == lane->getViewedComponent()->getHeight());
                captureSend ("empty");
                ConsoleSendState first { juce::Uuid().toString(), aux, -12.f };
                expect (player.addChannelSend ("speaker.L", first).wasOk());
                refresh (2);
                captureSend ("post");
                const auto oneSend = geometry();
                expect (hitCentre (*send) && send->getY() >= pitch);
                first.tap = ConsoleSendTap::preFader;
                expect (player.updateChannelSend ("speaker.L", first).wasOk());
                refresh (2);
                expect (geometry() == oneSend);
                captureSend ("pre");
                const ConsoleSendState second { juce::Uuid().toString(), group, -6.f };
                expect (player.addChannelSend ("speaker.L", second).wasOk());
                refresh (3);
                const auto fullRack = geometry();
                auto* content = lane->getViewedComponent();
                const auto tapAt = [&] (int row, const char* title) -> juce::Button*
                {
                    for (auto* item : content->getChildren())
                        if (item->getY() == row * pitch) return dynamic_cast<juce::Button*> (childOf (*item, title));
                    return nullptr;
                };
                auto* firstTap = tapAt (0, "Send to Plate before fader");
                auto* secondTap = tapAt (1, "Send to Mix Bus after fader");
                expect (firstTap && secondTap && hitCentre (*firstTap) && hitCentre (*secondTap));
                if (!firstTap || !secondTap) return;
                expect (hitCentre (*send) && send->getY() >= 2 * pitch);
                expect (firstTap->getToggleState() && !secondTap->getToggleState());
                captureSend ("both");
                clickComponent (*secondTap);
                refresh (3);
                expect (geometry() == fullRack);
                const auto& edited = player.getConsoleState().findChannel ("speaker.L")->sends;
                expect (edited.front().tap == ConsoleSendTap::preFader && edited.back().tap == ConsoleSendTap::preFader);
                expect (edited.back().targetChannelId == group);
                expectWithinAbsoluteError (edited.back().gainDb, second.gainDb, .01f);
                expect (firstTap->getToggleState() && secondTap->getToggleState());
                clickComponent (*secondTap);
                refresh (3);
                expect (geometry() == fullRack);
                expect (firstTap->getToggleState() && !secondTap->getToggleState());
                if (mode == 2)
                {
                    const auto scroll = [&] (float delta)
                    {
                        const auto centre = lane->getLocalBounds().toFloat().getCentre();
                        const auto now = juce::Time::getCurrentTime();
                        const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(), centre, {},
                            0, 0, 0, 0, 0, lane, lane, now, centre, now, 1, false);
                        lane->mouseWheelMove (event, { 0, delta, false, true, false });
                    };
                    juce::StringArray added;
                    for (int count = 3; count <= maximumConsoleSends; ++count)
                    {
                        const ConsoleSendState next { juce::Uuid().toString(), aux, -3.f * count };
                        expect (player.addChannelSend ("speaker.L", next).wasOk());
                        added.add (next.id);
                        refresh (3);
                        expect (geometry() == fullRack);
                        expectEquals (lane->getViewArea().getBottom(), count * pitch);
                        if (count == 3) captureSend ("three");
                        if (count < maximumConsoleSends)
                        {
                            scroll (-1.f);
                            expect (hitCentre (*send) && lane->getViewArea().contains (send->getBounds()));
                            if (count == 4)
                            {
                                captureSend ("scrolled");
                                auto* fourthTap = tapAt (3, "Send to Plate after fader");
                                expect (fourthTap && hitCentre (*fourthTap));
                                if (!fourthTap) return;
                                const auto offset = lane->getViewPositionY();
                                clickComponent (*fourthTap);
                                refresh (3);
                                expectEquals (lane->getViewPositionY(), offset);
                                const auto& lastSend = player.getConsoleState().findChannel ("speaker.L")->sends.back();
                                expect (lastSend.id == next.id && lastSend.tap == ConsoleSendTap::preFader);
                            }
                        }
                    }
                    expect (!placed (*send));
                    expect (player.addChannelSend ("speaker.L", { juce::Uuid().toString(), aux, -3.f }).failed());
                    expectEquals (static_cast<int> (player.getConsoleState().findChannel ("speaker.L")->sends.size()), 8);
                    captureSend ("eight");
                    for (int step = 0; step < 4; ++step) scroll (1.f);
                    expect (hitCentre (*firstTap) && hitCentre (*secondTap));
                    for (const auto& key : added) expect (player.removeChannelSend ("speaker.L", key).wasOk());
                    refresh (3);
                    expect (hitCentre (*send));
                }
                expect (player.removeChannelSend ("speaker.L", first.id).wasOk());
                refresh (2);
                expect (geometry() == oneSend && lane->getViewPositionY() == 0);
                expect (player.removeChannelSend ("speaker.L", second.id).wasOk());
                refresh (1);
                expect (geometry() == emptyBank && hitCentre (*send) && boundsInMain (*send) == slot);
            }
        }
        main.meterModeBox.setSelectedId (2, juce::sendNotificationSync);
        beginTest ("A third Aux created from the strip is directly editable alongside existing sends");
        main.setSize (1440, 900);
        main.finishPresentationAnimations();
        const ConsoleSendState plateSend { juce::Uuid().toString(), aux, -12.f, ConsoleSendTap::preFader };
        const ConsoleSendState mixSend { juce::Uuid().toString(), group, -6.f };
        expect (player.addChannelSend ("speaker.L", plateSend).wasOk());
        expect (player.addChannelSend ("speaker.L", mixSend).wasOk());
        main.refreshConsole();
        main.finishPresentationAnimations();
        const auto masterBeforeAux = faderArea (*master);
        const auto delayBus = player.createVirtualChannel (ConsoleBusRole::aux, ConsoleBusFormat::stereo, "Delay", "speaker.L");
        expect (delayBus.isNotEmpty());
        main.refreshConsole();
        main.finishPresentationAnimations();
        expect (faderArea (*master) == masterBeforeAux);
        expect (lane->getViewPositionY() == 0 && !hitCentre (*send));
        for (auto* row : lane->getViewedComponent()->getChildren())
            if (row != send && row->isVisible()) expect (hitCentre (*row));
        saveImage ("send-three-buses.png");
        expect (player.removeVirtualChannel (delayBus).wasOk());
        expect (player.removeChannelSend ("speaker.L", mixSend.id).wasOk());
        expect (player.removeChannelSend ("speaker.L", plateSend.id).wasOk());
        main.setSize (1240, 800);
        player.setAppearanceMode (sendTheme);
        main.updateTransportState();
        beginTest ("A send tap switches in place without changing the level or destination");
        expect (
            player.addChannelSend ("speaker.L", {juce::Uuid ().toString (), aux, -12.0f, ConsoleSendTap::preFader})
                .wasOk ());
        expect (player.setChannelOutputRoute ("speaker.R", {group}).wasOk ());
        main.selectConsoleStrip ("speaker.L", ConsoleMixerComponent::Section::equalizer);
        main.refreshConsole ();
        main.finishPresentationAnimations();
        main.setSize (1240, 800);
        main.selectConsoleStrip (group);
        main.finishPresentationAnimations();
        if (auto* strip = findStrip (findStrip, main.consoleMixer, group))
        {
            auto* options = dynamic_cast<juce::Button*> (childOf (*strip, "Channel options"));
            if (! options) { expect (false); return; }
            const auto header = options->getBounds();
            const auto pixel = [&]
            {
                return strip->createComponentSnapshot (header).getPixelAt (4, 4);
            };
            const auto base = pixel();
            options->setState (juce::Button::buttonOver);
            const auto hover = pixel();
            expect (base != hover && std::abs (base.getGreen() - hover.getGreen()) < 32 &&
                    std::abs (base.getRed() - hover.getRed()) < 32, base.toString() + " vs " + hover.toString());
            saveImage ("group-menu-hover.png");
            options->setState (juce::Button::buttonNormal);
        }
        main.selectConsoleStrip ("speaker.L", ConsoleMixerComponent::Section::equalizer);
        main.finishPresentationAnimations();
        for (auto position : { ConsoleSendTap::preFader, ConsoleSendTap::postFader })
        {
            const auto title = position == ConsoleSendTap::preFader ? "Send to Plate before fader" : "Send to Plate after fader";
            const auto findTap = [&] (auto& self, juce::Component& parent) -> juce::Button*
            {
                if (auto* control = childOf (parent, title)) return dynamic_cast<juce::Button*> (control);
                for (auto* child : parent.getChildren())
                    if (auto* result = self (self, *child)) return result;
                return nullptr;
            };
            auto* tap = findTap (findTap, *left);
            expect (tap && placed (*tap), title);
            if (!tap) break;
            tap->onClick();
            main.refreshConsole();
            const auto& routes = player.getConsoleState().findChannel ("speaker.L")->sends;
            expect (routes.size() == 1 && routes.front().tap != position && routes.front().targetChannelId == aux);
            if (!routes.empty()) expectWithinAbsoluteError (routes.front().gainDb, -12.f, .01f);
        }
        expect (main.consoleMixer.getLocalArea (master, master->getLocalBounds ()).getRight () ==
                main.consoleMixer.getWidth ());
        expect (boundsInMain (main.consoleMixer).getRight() <= boundsInMain (main.consoleInspector).getX());
        const auto expanded = boundsInMain (main.consoleMixer);
        player.setConsoleInspectorExpanded (false);
        main.resized ();
        main.finishPresentationAnimations ();
        expect (main.consoleMixer.getWidth() > expanded.getWidth() && main.consoleMixer.getHeight() == expanded.getHeight());
        expectEquals (main.consoleInspector.getWidth(), 36);
        saveImage ("inspector-collapsed.png");
        main.selectConsoleStrip ("speaker.L", ConsoleMixerComponent::Section::equalizer);

        beginTest ("Offscreen console renders actual PCM clipping, bypass, solo-safe and selectable docked effects");
        const auto capture = [&] (const juce::String& state)
        {
            const auto* view = placed (room) ? spatialButton : placed (*sourceControls) ? sourceButton
                             : placed (*inputs) ? inputButton : outputButton;
            for (auto theme : {AppearanceMode::dark, AppearanceMode::light})
            {
                player.setAppearanceMode (theme);
                main.updateTransportState ();
                for (int width : {1040, 1127, 1240})
                {
                    main.setSize (width, width == 1040 ? 700 : 800);
                    main.resized ();
                    checkView (view);
                    expect (main.getPeer () == nullptr);
                    const auto envelope = boundsInMain (main.consoleMixer);
                    expect (main.getLocalBounds ().contains (envelope));
                    if (view == outputButton) expectEquals (boundsInMain (*master).getRight(), envelope.getRight());
                    if (view == spatialButton && placed (*objects))
                    {
                        expect (objects->getY() == editSpeakers->getY() && combined->getRight() <= editSpeakers->getX());
                        expect (hitCentre (*objects) && hitCentre (*combined) && hitCentre (*editSpeakers));
                    }
                    saveImage (juce::String (theme == AppearanceMode::dark ? "dark-" : "light-") +
                               juce::String (width) + "x" + juce::String (main.getHeight()) + "-" + state + ".png");
                }
            }
        };
        capture ("normal");

        juce::AudioBuffer<float> frame (2, 256);

#if defined(MOONWAKE_TEST_VST3_PATH)
        juce::TemporaryFile cache (".xml");
        const auto listed = PluginScanProcess::run ({MOONWAKE_PLUGIN_SCANNER_PATH, "--scan", "VST3",
                                                     MOONWAKE_TEST_VST3_PATH, cache.getFile ().getFullPathName ()},
                                                    30000, [] { return false; });
        expect (listed.outcome == PluginScanProcessOutcome::completed, listed.diagnostic);
        if (listed.outcome == PluginScanProcessOutcome::completed)
        {
            PlayerAppState saved;
            juce::String error;
            expect (player.captureStateSnapshot (saved, error), error);
            StateRestoreResult restore;
            restore.state = std::move (saved);
            restore.pluginCache = juce::XmlDocument::parse (cache.getFile ());
            expect (player.applyPreparedState (std::move (restore)));
            const auto plugins = player.getInsertEffectPlugins ();
            expect (!plugins.isEmpty ());
            if (!plugins.isEmpty ())
            {
                bool done = false, inserted = false;
                player.addPluginToChannelAsync (group, plugins[0].createIdentifierString (),
                                                [&] (bool ok, const auto&)
                                                {
                                                    inserted = ok;
                                                    done = true;
                                                });
                expect (wait ([&] { return done; }) && inserted);
                if (inserted)
                    expect (player.setPluginBypassedInChannel (group, 0, true));

                beginTest ("Master exposes named inserts and compact tiles with live controls in Channel and Rack");
                main.refreshPlugins();
                main.setSize (1040, 700);
                main.selectConsoleStrip ("speaker.L", ConsoleMixerComponent::Section::equalizer);
                main.finishPresentationAnimations();
                const auto masterChannel = [&] { return player.getConsoleState().findChannel ("master"); };
                expect (masterChannel() && masterChannel()->inserts.isEmpty());
                if (!masterChannel()) return;
                const auto insertPitch = rack->getHeight();
                expect (hitCentre (*masterInsert) && rack->getViewedComponent()->getHeight() == insertPitch);
                const auto emptyMeter = boundsInMain (meter);
                const auto emptyFader = faderArea (*master);
                expect (emptyMeter.getRight() <= emptyFader.getX() && emptyMeter.getY() == emptyFader.getY()
                        && emptyMeter.getHeight() == emptyFader.getHeight());
                auto* inspectorModules = dynamic_cast<juce::Viewport*> (childOf (main.consoleInspector, "Channel strip modules"));
                if (! inspectorModules) { expect (false, "Missing channel modules"); return; }
                auto& panel = *inspectorModules->getViewedComponent();
                auto* addAction = dynamic_cast<juce::Button*> (childOf (panel, "Add insert"));
                auto* inspectorPlot = childOf (panel, "Equalizer response");
                if (! addAction || ! inspectorPlot) { expect (false, "Missing insert actions or EQ"); return; }
                const auto openPicker = [&] (juce::Button& button)
                {
                    const auto anchor = boundsInMain (button);
                    const auto before = boundsInMain (main.consoleMixer);
                    expect (hitCentre (button));
                    button.onClick();
                    main.finishPresentationAnimations();
                    expect (boundsInMain (main.consoleMixer) == before && boundsInMain (button) == anchor);
                    auto* popup = main.skinLayoutHost.effectPopover();
                    if (! popup) { expect (false, "Missing effect picker"); return; }
                    const auto bounds = boundsInMain (*popup);
                    expect (main.getLocalBounds().contains (bounds) && bounds.contains (boundsInMain (main.pluginChooser)));
                    expect (bounds.getHorizontalRange().intersects (anchor.getHorizontalRange())
                            && ! bounds.intersects (anchor), "Picker " + bounds.toString() + " at " + anchor.toString());
                };
                main.setSize (1240, 800);
                player.setAppearanceMode (AppearanceMode::dark);
                main.updateTransportState();
                main.finishPresentationAnimations();
                {
                    TestUiRoot host;
                    host.setBounds (main.getBounds());
                    host.addToDesktop (0);
                    host.setVisible (true);
                    host.addAndMakeVisible (main);
                    openPicker (*insert);
                    saveImage ("insert-left-picker.png");
                    auto* occlusion = main.skinLayoutHost.occludingOverlay();
                    expect (occlusion->isVisible() && boundsInMain (*occlusion).contains (boundsInMain (main.pluginChooser)));
                    main.appliedSkinSession->animations().setReduceMotionEnabled (false);
                    clickComponent (*inspectorPlot);
                    expect (!main.effectsBrowserOpen && player.getConsoleState().findChannel ("speaker.L")->inserts.isEmpty());
                    expect (wait ([&] { return ! occlusion->isVisible(); }), "Closing the picker must uncover native editors");
                    host.removeChildComponent (&main);
                }
                main.selectConsoleStrip ("master");
                main.finishPresentationAnimations();
                openPicker (*addAction);
                saveImage ("insert-first-picker.png");
                main.effectsBrowserCloseButton.onClick();
                main.setSize (1040, 700);
                main.finishPresentationAnimations();
                const auto emptyEq = boundsInMain (*inspectorPlot);
                const auto emptySlot = boundsInMain (*addAction);
                expect (emptySlot.getWidth() > panel.getWidth() / 2, "Empty rack has one full-width insert target");
                saveImage ("insert-empty.png");
                for (int count = 1; count <= 3; ++count)
                {
                    openPicker (count == 1 ? *masterInsert : *addAction);
                    expect (main.effectsBrowserOpen && placed (main.addEffectButton) && main.addEffectButton.isEnabled());
                    expect (main.browserChannel == master->id && player.getConsoleState().selectedChannelId == master->id);
                    if (count == 1)
                    {
                        saveImage ("insert-picker.png");
                        const auto centre = main.pluginChooser.getRowPosition (0, true).getCentre();
                        auto* result = main.pluginChooser.getComponentAt (centre);
                        if (! result) { expect (false, "Missing plug-in result"); return; }
                        clickComponent (*result);
                    }
                    else
                        expect (main.pluginFilters.search.keyPressed (juce::KeyPress (juce::KeyPress::returnKey,
                            count == 2 ? juce::ModifierKeys::shiftModifier : 0, 0)));
                    expect (wait ([&] { return !main.pluginInsertionInProgress; }));
                    main.finishPresentationAnimations();
                    if (count == 2)
                    {
                        expect (main.effectsBrowserOpen && main.browserChannel == master->id);
                        expect (main.pluginFilters.search.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
                        main.finishPresentationAnimations();
                    }
                    expect (!main.effectsBrowserOpen && masterChannel()->inserts.size() == count, player.getLastStatusMessage());
                    if (count == 1)
                    {
                        auto* loaded = childOf (panel, "Channel inserts");
                        expect (loaded && boundsInMain (*loaded) == emptySlot);
                        expect (hitCentre (*addAction) && boundsInMain (*addAction).getBottom() <= emptySlot.getY());
                        expect (boundsInMain (*inspectorPlot) == emptyEq, "Opening the first editor must keep the EQ in place");
                        saveImage ("insert-loaded.png");
                    }
                    auto* row = childOf (*rack->getViewedComponent(), "Insert " + juce::String (count));
                    expect (placed (*rack) && row && hitCentre (*row));
                    if (!row || masterChannel()->inserts.size() != count) return;
                    const auto* slot = masterChannel()->inserts.getSlot (count - 1);
                    auto* name = dynamic_cast<juce::Button*> (childOf (*row, slot->pluginName));
                    auto* power = dynamic_cast<juce::Button*> (childOf (*row, "Bypass " + slot->pluginName));
                    expect (name && power && hitCentre (*name) && hitCentre (*power));
                    expectEquals (rack->getHeight(), juce::jmin (3, count + 1) * insertPitch);
                    expectEquals (rack->getViewedComponent()->getHeight(), (count + 1) * insertPitch);
                    expect (hitCentre (*masterInsert) == (count < 3));
                    expectEquals (leftInserts->getHeight(), insertPitch);
                    expectEquals (faderArea (*master).getBottom(), emptyFader.getBottom());
                    saveImage ("insert-count-" + juce::String (count) + ".png");
                    auto* slotList = dynamic_cast<juce::Viewport*> (childOf (panel, "Channel inserts"));
                    expect (slotList && placed (*slotList));
                    if (!slotList || !name || !power) return;
                    int visibleRows = 0;
                    for (auto* child : slotList->getViewedComponent()->getChildren())
                        if (child->getTitle() == "Open " + slot->pluginName && child->isVisible()
                            && slotList->getViewArea().contains (child->getBounds())) ++visibleRows;
                    expectEquals (visibleRows, count);
                    auto* toneControl = childOf (panel, "Freq");
                    expect (toneControl && inspectorModules->getViewArea().contains (toneControl->getBounds()),
                            "The visible insert rack and EQ controls must fit together at 1040 x 700");
                    if (count == 1)
                    {
                        main.selectConsoleStrip ("speaker.L");
                        name->triggerClick();
                        expect (wait ([&] { return player.getConsoleState().selectedChannelId == "master"; }));
                        main.finishPresentationAnimations();
                        auto* editor = childOf (*slotList->getViewedComponent(), "Insert parameters");
                        auto* knob = editor ? dynamic_cast<ConsoleKnob*> (childOf (*editor, "Mix")) : nullptr;
                        expect (knob && placed (*knob), "The loaded VST3 exposes its wet mix");
                        if (knob)
                        {
                            auto* plugin = player.getChannelPluginForEditor ("master", 0);
                            juce::AudioProcessorParameter* param = nullptr;
                            if (plugin)
                                for (auto* candidate : plugin->getParameters())
                                    if (candidate->getName (32) == "Mix") param = candidate;
                            expect (param != nullptr);
                            if (param)
                            {
                                knob->slider().setValue (0.25, juce::sendNotificationSync);
                                expectWithinAbsoluteError (param->getValue(), 0.25f, .001f);
                                TestUiRoot host;
                                host.setBounds (main.getBounds());
                                host.addToDesktop (0);
                                host.setVisible (true);
                                host.addAndMakeVisible (main);
                                param->setValueNotifyingHost (1.f);
                                expect (wait ([&] { return knob->getValue() > .999; }), "VST3 automation reaches the insert knob");
                                host.removeChildComponent (&main);
                            }
                        }
                    }
                    expect (faderArea (*master).getY() == faderArea (*left).getY());
                    if (count == 1) saveImage ("master-first.png");
                }
                expect (player.getConsoleState().findChannel ("speaker.L")->inserts.isEmpty());
                player.setAppearanceMode (AppearanceMode::light);
                main.updateTransportState();
                main.finishPresentationAnimations();
                saveImage ("master-compact.png");
                auto* names = dynamic_cast<juce::Button*> (main.consoleMixer.findChildWithID ("console.insertNames"));
                auto* tiles = dynamic_cast<juce::Button*> (main.consoleMixer.findChildWithID ("console.insertTiles"));
                auto* rackMode = dynamic_cast<juce::Button*> (childOf (main.consoleInspector, "Rack"));
                auto* channelMode = dynamic_cast<juce::Button*> (childOf (main.consoleInspector, "Channel"));
                expect (names && tiles && rackMode && channelMode);
                if (!names || !tiles || !rackMode || !channelMode) return;
                const auto beforeMode = player.getStateRevision();
                const auto namedMeter = boundsInMain (meter);
                expect (hitCentre (*tiles));
                tiles->onClick();
                expect (tiles->getToggleState() && !names->getToggleState() && faderArea (*master).getHeight() > namedMeter.getHeight());
                saveImage ("master-tiles.png");
                expect (hitCentre (*names));
                names->onClick();
                expect (names->getToggleState() && boundsInMain (meter) == namedMeter);
                rackMode->onClick();
                auto* scroll = dynamic_cast<juce::Viewport*> (childOf (main.consoleInspector, "Channel strip modules"));
                if (!scroll) { expect (false); return; }
                auto& rackBody = *scroll->getViewedComponent();
                auto* expandAll = dynamic_cast<juce::Button*> (childOf (rackBody, "Expand all"));
                expect (expandAll && hitCentre (*expandAll));
                if (expandAll)
                {
                    expandAll->onClick();
                    auto* list = dynamic_cast<juce::Viewport*> (childOf (rackBody, "Channel inserts"));
                    int editors = 0;
                    if (list)
                        for (auto* child : list->getViewedComponent()->getChildren())
                            if (child->isVisible() && child->getTitle() == "Insert parameters") ++editors;
                    expectEquals (editors, 3);
                    saveImage ("master-expanded.png");
                }
                channelMode->onClick();
                expect (player.getStateRevision() == beforeMode);
                main.setSize (1240, 800);
                main.finishPresentationAnimations();
                saveImage ("master-rack.png");
                expect (player.setPluginBypassedInChannel ("master", 1, true));
                player.setAppearanceMode (AppearanceMode::dark);
                main.updateTransportState();
                main.resized();
                main.finishPresentationAnimations();
                saveImage ("master-dark.png");
                const auto originalReadings = meter.meterReadings();
                OutputMeterReadings levels;
                levels.available = true;
                levels.channels = 2;
                const auto renderRails = [&]
                {
                    meter.setMeterReadings (levels);
                    return master->createComponentSnapshot (meter.getBounds());
                };
                const auto quiet = renderRails();
                const auto changedArea = [&]
                {
                    const auto active = renderRails();
                    juce::Rectangle<int> changes;
                    for (int y = 0; y < active.getHeight(); ++y)
                        for (int x = 0; x < active.getWidth(); ++x)
                            if (active.getPixelAt (x, y) != quiet.getPixelAt (x, y))
                                changes = changes.getUnion ({x, y, 1, 1});
                    return changes;
                };
                levels.rms[0] = 0.25f;
                const auto leftRail = changedArea();
                levels.rms[0] = 0;
                levels.rms[1] = 0.125f;
                const auto rightRail = changedArea();
                expect (!rightRail.isEmpty() && leftRail.getRight() <= rightRail.getX()
                        && leftRail.getHeight() > rightRail.getHeight());
                levels.rms[0] = 0.25f;
                levels.truePeak[0] = 0.86f;
                levels.truePeak[1] = 0.40f;
                expect (changedArea().getY() < leftRail.getY());
                meter.setMeterReadings (originalReadings);

                player.addFiles ({song});
                expect (player.setPlaying (true));
                for (int i = 0; i < 100; ++i)
                {
                    audio->render (frame);
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
                }
                main.updateTransportState();
                main.finishPresentationAnimations();
                expect (meter.samplePeak (0) > meter.samplePeak (1) && meter.samplePeak (1) > 0.f);
                saveImage ("master-levels.png");
                const auto flat = masterChannel()->equalizer;
                auto shaped = flat;
                shaped.bands[1].gainDb = -3;
                shaped.bands[2].gainDb = 2.6;
                shaped.bands[2].q = 1.15;
                shaped.bands[3].gainDb = -2;
                expect (player.setChannelEqualizer ("master", shaped).wasOk());
                main.refreshConsole();
                auto* thumbnail = dynamic_cast<juce::Button*> (childOf (*master, "Parametric EQ"));
                expect (thumbnail && hitCentre (*thumbnail));
                if (!thumbnail) return;
                player.setConsoleInspectorExpanded (false);
                main.refreshConsole();
                thumbnail->onClick();
                main.finishPresentationAnimations();
                expect (player.getConsoleState().inspectorExpanded && masterChannel()->equalizer == shaped);
                expect (faderArea (*master).getY() == faderArea (*left).getY());
                saveImage ("master-eq.png");

                beginTest ("Switching workspaces keeps playback, inserts and the shared controls in place");
                const auto shellBounds = [&]
                {
                    return std::array { boundsInMain (main.nowPlayingEyebrowLabel), boundsInMain (main.studioModeButton),
                                        boundsInMain (main.listeningModeButton), boundsInMain (main.playPauseButton),
                                        boundsInMain (main.seekSlider), boundsInMain (main.volumeSlider) };
                };
                const auto studioBounds = shellBounds();
                const auto initialAttachments = audio->callbackAttachments;
                const auto position = player.getCurrentPositionSeconds();
                const auto* hosted = player.getChannelPluginForEditor ("master", 0);
                for (const auto theme : { AppearanceMode::dark, AppearanceMode::light })
                {
                    player.setAppearanceMode (theme);
                    for (const auto mode : { WorkspaceMode::listening, WorkspaceMode::studio })
                    {
                        main.setWorkspaceMode (mode);
                        main.finishPresentationAnimations();
                        expect (shellBounds() == studioBounds);
                        expect (player.isPlaying() && hosted && player.getChannelPluginForEditor ("master", 0) == hosted);
                        expectEquals (audio->callbackAttachments, initialAttachments);
                        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), position, 0.001);
                        saveImage (juce::String (mode == WorkspaceMode::studio ? "studio-" : "listening-")
                                   + (theme == AppearanceMode::dark ? "dark.png" : "light.png"));
                    }
                }
                player.setAppearanceMode (AppearanceMode::light);
                main.setSize (1040, 700);
                main.updateTransportState();
                main.finishPresentationAnimations();
                expect (masterChannel()->equalizer == shaped && masterChannel()->inserts.size() == 3);
                saveImage ("master-eq-compact.png");
                player.setAllEffectsBypassed (true);
                main.updateTransportState();
                main.refreshConsole();
                main.clearEffectTailsButton.onClick();
                expect (main.clearEffectTailsButton.getToggleState() && player.areAllEffectsBypassed());
                expectEquals (main.clearEffectTailsButton.getTooltip(), I18n::tr ("player.tailsCleared"));
                saveImage ("bypass-cleared.png");
                const auto pluginName = masterChannel()->inserts.getSlot (0)->pluginName;
                auto* firstRow = childOf (*rack->getViewedComponent(), "Insert 1");
                const auto resume = I18n::format ("studio.enableAndEndGlobalBypass", {{ "name", pluginName }});
                auto* enable = firstRow ? dynamic_cast<juce::Button*> (childOf (*firstRow, resume)) : nullptr;
                expect (enable && hitCentre (*enable) && enable->getTooltip() == resume,
                        "Enabling an insert explains the change to global bypass");
                if (enable) enable->onClick();
                expect (!player.areAllEffectsBypassed() && !masterChannel()->inserts.getSlot (0)->bypassed
                        && masterChannel()->inserts.getSlot (1)->bypassed, "Resuming an insert preserves the other local bypass settings");
                player.setAppearanceMode (AppearanceMode::dark);
                main.setSize (1240, 800);
                expect (player.setChannelEqualizer ("master", flat).wasOk());
                main.updateTransportState();
                expect (player.setPlaying (false));
                expect (player.seekToRatio (0));
                player.setConsoleInspectorExpanded (false);
                main.refreshConsole();
                main.finishPresentationAnimations();
                expect (placed (*rack) && boundsInMain (*rack).getBottom() <= faderArea (*master).getY());
                main.selectConsoleStrip ("master", ConsoleMixerComponent::Section::equalizer);
                const auto* modules = dynamic_cast<juce::Viewport*> (childOf (main.consoleInspector, "Channel strip modules"));
                expect (modules && modules->getViewedComponent(), "Missing inspector scroll area");
                if (!modules || !modules->getViewedComponent()) return;
                auto& body = *modules->getViewedComponent();
                auto* preamp = dynamic_cast<juce::Button*> (childOf (body, "Preamp"));
                auto* equalizer = dynamic_cast<juce::Button*> (childOf (body, "Equalizer"));
                auto* inserts = childOf (body, "Channel inserts");
                expect (preamp && equalizer && inserts && placed (*inserts));
                if (!preamp || !equalizer || !inserts) return;
                const auto beforeFold = boundsInMain (*master);
                preamp->onClick();
                equalizer->onClick();
                expect (placed (*inserts) && boundsInMain (*master) == beforeFold);
                saveImage ("master-inserts.png");
                preamp->onClick();
                equalizer->onClick();
                beginTest ("Long insert chains keep the add action and a usable aligned fader");
                while (masterChannel()->inserts.size() < 12)
                {
                    const auto count = masterChannel()->inserts.size();
                    bool completed = false;
                    player.movePluginBetweenChannels ("master", 0, "master", count, [&] (bool ok, const auto& message)
                    {
                        expect (ok, message);
                        completed = true;
                    }, PlayerController::InsertTransfer::copy);
                    if (!wait ([&] { return completed; }) || masterChannel()->inserts.size() != count + 1)
                    {
                        expect (false, "Duplicate insert");
                        break;
                    }
                    if (count != 6 && count != 11) continue;
                    main.updateTransportState();
                    main.finishPresentationAnimations();
                    const auto fader = faderArea (*master);
                    expect (fader.getHeight() >= 150 && fader.getY() == faderArea (*left).getY());
                    const auto time = juce::Time::getCurrentTime();
                    const auto centre = rack->getLocalBounds().toFloat().getCentre();
                    const juce::MouseEvent scrollInsert (juce::Desktop::getInstance().getMainMouseSource(), centre, {},
                        0, 0, 0, 0, 0, rack, rack, time, centre, time, 1, false);
                    rack->mouseWheelMove (scrollInsert, { 0, -1.f, false, true, false });
                    expect (hitCentre (*masterInsert));
                    auto* lastRow = childOf (*rack->getViewedComponent(), "Insert " + juce::String (count + 1));
                    expect (lastRow && hitCentre (*lastRow));
                    if (count == 6) saveImage ("master-seven.png");
                    rack->setViewPosition (0, 0);
                    auto* topRow = childOf (*rack->getViewedComponent(), "Insert 1");
                    expect (topRow && hitCentre (*topRow));
                }
                rackMode->onClick();
                expect (rackMode->getToggleState() && !channelMode->getToggleState());
                saveImage ("master-overflow.png");
                channelMode->onClick();
                for (int i = masterChannel()->inserts.size(); --i >= 0;) expect (player.removePluginFromChannel ("master", i));
                main.refreshConsole();
                expect (masterChannel()->inserts.isEmpty() && placed (*masterInsert));
                expect (hitCentre (*masterInsert) && rack->getViewedComponent()->getHeight() == rack->getHeight());
            }
        }
#endif

        if (player.getPlaylist().isEmpty()) player.addFiles ({song});
        beginTest ("VU adds aligned channel dials and a shared calibration control while peak bars stay active");
        main.meterModeBox.setSelectedId (2, juce::sendNotificationSync);
        main.finishPresentationAnimations();
        auto* referenceButton = childOf (*master, "VU position and reference for all channels");
        expect (referenceButton && ! referenceButton->isVisible());
        expect (main.meterModeBox.isItemEnabled (5));
        main.meterModeBox.setSelectedId (5, juce::sendNotificationSync);
        expect (player.setChannelMix ("speaker.L", -18, false, false, false).wasOk());
        expect (player.setChannelMix ("speaker.R", -16, false, false, false).wasOk());
        expect (player.setPlaying (true));
        for (int i = 0; i < 76; ++i)
        {
            audio->render (frame);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
        }
        main.updateTransportState();
        main.finishPresentationAnimations();
        main.consoleMixer.refreshMeters();
        expect (left->reading().vu > 0 && left->reading().peak > 0);
        expect (referenceButton && ! placed (*referenceButton) && hitCentre (main.meterModeBox));
        expect (faderArea (*master).getY() == faderArea (*left).getY());
        capture ("vu");
        const auto postFader = left->reading();
        player.setConsoleVuTap (ConsoleVuTap::preFx);
        for (int i = 0; i < 60; ++i)
        {
            audio->render (frame);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
        }
        main.updateTransportState();
        main.finishPresentationAnimations();
        main.consoleMixer.refreshMeters();
        expect (left->reading().vu > postFader.vu * 3);
        expectWithinAbsoluteError (left->reading().peak, postFader.peak, 0.01f);
        expect (master->reading().vu > 0);
        saveImage ("pre-fx.png");
        player.setConsoleVuTap (ConsoleVuTap::postFader);
        main.meterModeBox.setSelectedId (2, juce::sendNotificationSync);
        main.finishPresentationAnimations();
        expect (referenceButton && ! referenceButton->isVisible());
        expect (player.setPlaying (false));

        beginTest ("Channel peak and loudness views remain available after VU");
        expect (player.setChannelMix ("speaker.R", -4, true, false, false).wasOk ());
        expect (player.setChannelMix ("speaker.L", 4, false, true, false).wasOk ());
        OutputEqualizer eq;
        eq.bands[1].gainDb = -4;
        eq.bands[3].gainDb = 5;
        expect (player.setChannelEqualizer ("speaker.L", eq).wasOk ());
        player.setAllEffectsBypassed (true);
        expect (player.setPlaying (true));
        for (int i = 0; i < 72; ++i)
        {
            audio->render (frame);
            juce::MessageManager::getInstance ()->runDispatchLoopUntil (2);
        }
        expect (player.getConsoleMeter ("speaker.L").clipped);
        main.selectConsoleStrip ("speaker.L", ConsoleMixerComponent::Section::equalizer);
        main.updateTransportState ();
        main.consoleMixer.refreshMeters ();
        expect (player.areAllEffectsBypassed() && main.bypassAllEffectsButton.getToggleState());
        capture ("active");
        main.meterModeBox.setSelectedId (3, juce::sendNotificationSync);
        main.finishPresentationAnimations();
        expect (boundsInMain (meter).getBottom() <= faderArea (*master).getY());
        expect (faderArea (*master).getY() == faderArea (*left).getY());
        saveImage ("master-loudness.png");
        main.meterModeBox.setSelectedId (1, juce::sendNotificationSync);
        main.finishPresentationAnimations();
        saveImage ("master-peak.png");
        main.meterModeBox.setSelectedId (2, juce::sendNotificationSync);
        main.finishPresentationAnimations();

        beginTest ("Input meters keep the original PCM levels when an output clips and another is muted");
        const auto masterBounds = boundsInMain (*master);
        const auto beforeInputs = player.getStateRevision();
        auto beforeAttachments = audio->callbackAttachments;
        selectView (inputButton);
        expect (! placed (*master) && ! placed (meter));
        expectEquals (boundsInMain (*inputs).getWidth(), main.consoleMixer.getWidth());
        expect (meter.outputLayout() == OutputLayout::stereo);
        expectWithinAbsoluteError (frame.getMagnitude (1, 0, frame.getNumSamples()), 0.0f, 0.001f);
        // The output meter releases peaks from the mute ramp in audio time.
        const auto finalMix = player.getOutputMeterReadings();
        expect (finalMix.available && finalMix.samplePeak[0] > 1.0f && finalMix.samplePeak[1] < 0.425f);
        for (size_t ch = 0; ch < 2; ++ch)
            expectWithinAbsoluteError (meter.samplePeak (ch), finalMix.samplePeak[ch], 0.001f);
        expect (player.getStateRevision() == beforeInputs);
        const auto checkPeak = [&] (const juce::String& name, float amplitude)
        {
            auto* value = dynamic_cast<juce::Label*> (inputs->findChildWithID ("source." + name));
            expect (value && placed (*value) && ! value->isEditable() && ! value->getWantsKeyboardFocus(), name);
            if (value) expectWithinAbsoluteError (value->getText().getFloatValue(),
                juce::Decibels::gainToDecibels (amplitude), 0.06f, name);
        };
        checkPeak ("L", 0.85f);
        checkPeak ("R", 0.425f);
        capture ("inputs");

        beginTest ("One source stays in the playback path across Artwork, Visualizer, Studio and a saved session");
        {
            selectView (sourceButton);
            expect (! player.hasUsedSourceEffects());
            auto* trim = dynamic_cast<ConsoleKnob*> (sourceControls->findChildWithID ("source.trim"));
            expect (trim && trim->isEnabled());
            if (! trim) return;
            const auto press = [&] (const char* id)
            {
                auto* button = dynamic_cast<juce::Button*> (sourceControls->findChildWithID (id));
                expect (button && placed (*button) && hitCentre (*button) && button->isEnabled(), id);
                if (button) button->onClick();
            };
            const auto adjust = [&] (double percent)
            {
                auto* dial = dynamic_cast<juce::Slider*> (trim->getChildComponent (0));
                expect (dial && placed (*dial) && hitCentre (*dial) && dial->isEnabled());
                if (dial) dial->setValue (percent, juce::sendNotificationSync);
            };
            const auto checkDock = [&]
            {
                main.finishPresentationAnimations();
                for (auto* item : { &main.sourceStatus, &main.sourceBypass })
                {
                    expect (placed (*item) && hitCentre (*item), item->getTitle());
                    expect (! boundsInMain (*item).intersects (boundsInMain (main.volumeSlider)));
                    expect (! boundsInMain (*item).intersects (boundsInMain (main.timeLabel)));
                }
                expect (! boundsInMain (main.sourceStatus).intersects (boundsInMain (main.sourceBypass)));
            };
            const auto adjustMenu = [&] (const juce::PopupMenu& options, double percent)
            {
                juce::PopupMenu::MenuItemIterator item (options);
                while (item.next())
                {
                    if (auto* control = item.getItem().customComponent.get())
                    {
                        auto* knob = dynamic_cast<ConsoleKnob*> (control->getChildComponent (0));
                        if (! knob) continue;
                        int width = 0, height = 0;
                        control->getIdealSize (width, height);
                        control->setSize (width, height);
                        auto* dial = dynamic_cast<juce::Slider*> (knob->getChildComponent (0));
                        expect (dial && dial->isEnabled() && ! dial->getBounds().isEmpty());
                        if (dial) dial->setValue (percent, juce::sendNotificationSync);
                        return;
                    }
                }
                expect (false, "Quick speed adjustment is missing");
            };
            const auto quickAdjust = [&] (juce::Component& anchor, double percent)
            {
                adjustMenu (main.sourceEffectsMenu (anchor), percent);
            };
            expect (! placed (main.sourceStatus) && ! placed (main.sourceBypass));
            expect (placed (*trim) && ! player.hasUsedSourceEffects());
            capture ("source-music");
           #if JUCE_MAC
            {
                using Action = ConsoleMixerComponent::VideoAction;
                const auto key = main.currentVideoKey();
                const auto linked = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/ContainerTiming/movie.mkv");
                auto* show = sourceControls->findChildWithID ("source.videoWindow");
                if (! show) { expect (false, "Missing video toggle"); return; }
                expect (! placed (*show));
                expect (main.videoAssociations->set (key, linked, .5).wasOk());
                main.consoleMixer.refreshSourceEffects();
                expect (placed (*show) && placed (*trim));
                expect (! placed (*sourceControls->findChildWithID ("source.videoLater")));
                capture ("source-linked");
                auto* timing = dynamic_cast<juce::Button*> (sourceControls->findChildWithID ("source.videoTiming"));
                if (! timing) { expect (false, "Missing Sync button"); return; }
                expect (placed (*timing) && hitCentre (*timing));
                timing->triggerClick();
                expect (wait ([&] { return placed (*sourceControls->findChildWithID ("source.videoLater")); }));
                press ("source.videoLater");
                auto association = main.videoAssociations->find (key);
                expect (association && juce::exactlyEqual (association->offsetSeconds, .25));
                press ("source.videoReset");
                association = main.videoAssociations->find (key);
                expect (association && association->file == linked && juce::exactlyEqual (association->offsetSeconds, 0.0));

                // Exercise the window commands without creating a desktop peer.
                const auto read = main.consoleMixer.sourceVideo;
                const auto perform = main.consoleMixer.onVideoAction;
                auto projected = read();
                std::vector<Action> actions;
                main.consoleMixer.sourceVideo = [&] { return projected; };
                main.consoleMixer.onVideoAction = [&] (const auto& target, Action action)
                {
                    expect (target == key);
                    actions.push_back (action);
                };
                auto* full = sourceControls->findChildWithID ("source.videoFullScreen");
                if (! full) { expect (false); return; }
                const auto videoButtons = show->getBounds().getUnion (full->getBounds());
                const auto showTitle = show->getTitle();
                const auto enterTitle = full->getTitle();
                press ("source.videoWindow");
                projected.visible = true;
                main.consoleMixer.refreshSourceEffects();
                expect (show->getTitle().isNotEmpty() && show->getTitle() != showTitle);
                press ("source.videoFullScreen");
                projected.fullScreen = true;
                main.consoleMixer.refreshSourceEffects();
                expect (full->getTitle().isNotEmpty() && full->getTitle() != enterTitle);
                expect (show->getBounds().getUnion (full->getBounds()) == videoButtons);
                checkSourceLayout (*sourceControls);
                capture ("source-video-full");
                press ("source.videoWindow");
                expect (actions == std::vector<Action> { Action::show, Action::fullScreen, Action::hide });
                main.consoleMixer.sourceVideo = read;
                main.consoleMixer.onVideoAction = perform;
                main.performVideoAction (key, Action::remove);
                expect (! placed (*show) && placed (*trim) && ! main.associatedVideo && ! player.hasUsedSourceEffects());
            }
           #endif
            press ("source.effectsDisclosure");
            expect (! placed (*trim) && ! player.hasUsedSourceEffects());
            selectView (inputButton);
            selectView (sourceButton);
            expect (! placed (*trim));
            press ("source.effectsDisclosure");
            expect (placed (*trim) && ! player.hasUsedSourceEffects());
            press ("source.tape");
            adjust (-2.5);
            press ("source.vinyl");
            press ("source.rpm");
            adjust (4.);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1., .00001);
            expect (! placed (main.sourceStatus));
            press ("source.power");
            expect (player.hasUsedSourceEffects());
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.404, .00001);
            capture ("vinyl-trim");
            const auto settingsBeforeReset = player.getSourceEffects();
            auto resetSpeed = main.signalResetMenu (main.deviceStatusLabel);
            juce::PopupMenu::MenuItemIterator stage (resetSpeed);
            while (stage.next())
                if (stage.getItem().text == "Vinyl speed" && stage.getItem().action)
                    stage.getItem().action();
            expectWithinAbsoluteError (player.getPlaybackRate(), 1., .00001);
            expect (! player.getSourceEffects().enabled && player.getSourceEffects().tape == settingsBeforeReset.tape);
            main.applySourceEffects (settingsBeforeReset);
            const auto selectSpeed = [&] (int selected, int next)
            {
                const auto options = main.sourceEffectsMenu (main.sourceStatus);
                juce::PopupMenu::MenuItemIterator it (options);
                std::vector<std::function<void()>> choices;
                while (it.next())
                {
                    const auto& item = it.getItem();
                    if (item.isSeparator) break;
                    if (! item.action) continue;
                    expect (item.isTicked == (static_cast<int> (choices.size()) == selected));
                    choices.push_back (item.action);
                }
                expectEquals (static_cast<int> (choices.size()), 3);
                if (choices.size() == 3) choices.at (static_cast<size_t> (next))();
            };
            selectSpeed (1, 0);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1., .00001);
            const auto originalSpeedMenu = main.sourceEffectsMenu (main.sourceStatus);
            juce::PopupMenu::MenuItemIterator settings (originalSpeedMenu);
            while (settings.next())
                if (auto& submenu = settings.getItem().subMenu)
                {
                    adjustMenu (*submenu, -4.);
                    break;
                }
            expectWithinAbsoluteError (player.getSourceEffects().vinyl.pitch, -4.f, .001f);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1., .00001);
            selectSpeed (0, 2);
            expectWithinAbsoluteError (player.getPlaybackRate(), .975, .00001);
            selectSpeed (2, 1);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.296, .00001);
            quickAdjust (main.sourceStatus, 4.);
            press ("source.lock");
            expect (! trim->isEnabled());
            expectWithinAbsoluteError (trim->getValue(), 0., .00001);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.35, .00001);
            checkDock();
            capture ("vinyl");
            main.setWorkspaceMode (WorkspaceMode::listening);
            player.setArtworkStyle (ArtworkStyle::vinyl);
            player.setArtworkPresentation (ArtworkStyle::vinyl, { true, false });
            main.setListeningView (ListeningView::artwork);
            main.updateTransportState();
            checkDock();
            expect (! placed (main.artworkSourceBypass) && ! placed (main.artworkSourceStatus));
            for (auto theme : { AppearanceMode::dark, AppearanceMode::light })
            {
                player.setAppearanceMode (theme);
                main.updateTransportState();
                for (auto width : { 1040, 1240 })
                {
                    main.setSize (width, width == 1040 ? 700 : 800);
                    const auto prefix = juce::String (theme == AppearanceMode::dark ? "dark-" : "light-")
                                      + juce::String (width) + "-artwork-";
                    for (bool bypassed : { false, true })
                    {
                        if (bypassed) main.sourceBypass.onClick();
                        checkDock();
                        expect (! placed (main.artworkSourceStatus) && ! placed (main.artworkSourceBypass));
                        expect (main.sourceBypass.getToggleState() == bypassed);
                        expectWithinAbsoluteError (player.getPlaybackRate(), bypassed ? 1. : 1.35, .00001);
                        for (auto* button : { &main.sourceStatus, &main.listeningViewButtons[0],
                                              &main.listeningViewButtons[1], &main.listeningViewButtons[2],
                                              &main.listeningViewButtons[3] })
                        {
                            if (! placed (*button)) continue;
                            const auto style = main.skinAdapter.textStyleFor (*button, SkinRenderTarget::textButton, {});
                            expect (style.has_value(), button->getTitle());
                            if (style)
                                expect (juce::GlyphArrangement::getStringWidth (style->font, button->getButtonText())
                                        <= style->bounds.getWidth(), button->getTitle());
                        }
                        saveImage (prefix + (bypassed ? "bypass.png" : "active.png"));
                        if (bypassed) main.sourceBypass.onClick();
                    }
                }
            }
            player.setArtworkStyle (ArtworkStyle::tapeMachine);
            main.resized();
            main.updateTransportState();
            main.finishPresentationAnimations();
            expect (! placed (main.timeLabel) && ! placed (main.sourceStatus));
            expect (placed (main.artworkSourceStatus) && hitCentre (main.artworkSourceStatus));
            expect (placed (main.artworkSourceBypass) && hitCentre (main.artworkSourceBypass));
            expect (player.getSourceEffects().active (SourceDeck::vinyl));
            auto unlocked = player.getSourceEffects();
            unlocked.vinyl.locked = false;
            main.applySourceEffects (unlocked);
            quickAdjust (main.artworkSourceStatus, 0.);
            expectWithinAbsoluteError (player.getSourceEffects().vinyl.pitch, 0.f, .001f);
            expectWithinAbsoluteError (player.getSourceEffects().tape.speed, -2.5f, .001f);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.35, .00001);
            unlocked.vinyl.locked = true;
            main.applySourceEffects (unlocked);
            saveImage ("listening-source.png");
            main.artworkSourceBypass.onClick();
            expect (! player.getSourceEffects().enabled && placed (main.artworkSourceBypass));
            main.artworkSourceBypass.onClick();
            expect (player.getSourceEffects().active (SourceDeck::vinyl));
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.35, .00001);
            main.setListeningView (ListeningView::visualizer);
            checkDock();
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.35, .00001);
            main.setListeningView (ListeningView::deck);
            main.setWorkspaceMode (WorkspaceMode::studio);
            checkDock();
            expectEquals (audio->callbackAttachments, beforeAttachments);
            expect (player.isPlaying());
            for (int i = 0; i < 20; ++i) audio->render (frame);
            const auto first = player.getCurrentPositionSeconds();
            for (int i = 0; i < 20; ++i) audio->render (frame);
            expectWithinAbsoluteError (player.getCurrentPositionSeconds() - first, 20 * 256 * 1.35 / 48000, .00005);
            const auto trimBounds = boundsInMain (*trim);
            press ("source.tape");
            expect (boundsInMain (*trim) == trimBounds);
            expectWithinAbsoluteError (player.getPlaybackRate(), .975, .00001);
            quickAdjust (main.sourceStatus, -5.5);
            expectWithinAbsoluteError (trim->getValue(), -5.5, .00001);
            expectWithinAbsoluteError (player.getPlaybackRate(), .945, .00001);
            checkDock();
            capture ("tape");
            selectView (spatialButton);
            expect (main.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
            checkView (sourceButton);
            selectView (outputButton);
            checkDock();
            juce::TemporaryFile saved (".xml"), plugins (".xml");
            expect (player.saveState (saved.getFile(), plugins.getFile()));
            PlayerController restored (std::make_unique<LibraryAudioBackend>());
            expect (restored.loadState (saved.getFile(), plugins.getFile()));
            expect (restored.getSourceEffects() == player.getSourceEffects());
            expectWithinAbsoluteError (restored.getPlaybackRate(), .945, .00001);
            // An explicit shutdown save pauses transport. The same module must survive resuming.
            expect (! player.isPlaying());
            expect (player.setPlaying (true));
            expectWithinAbsoluteError (player.getPlaybackRate(), .945, .00001);
            main.sourceBypass.onClick();
            expectWithinAbsoluteError (player.getPlaybackRate(), 1., .00001);
            checkDock();
            capture ("bypass");
            PlayerAppState bypassed;
            juce::String error;
            expect (player.captureStateSnapshot (bypassed, error), error);
            auto persisted = AppStateStore::fromValueTree (AppStateStore::toValueTree (bypassed));
            expect (persisted.sourceEffectsUsed && ! persisted.sourceEffects.enabled);
            main.sourceBypass.onClick();
            expectWithinAbsoluteError (player.getPlaybackRate(), .945, .00001);
            main.sourceBypass.onClick();
            selectView (sourceButton);
            press ("source.vinyl");
            press ("source.power");
            press ("source.lock");
            expect (trim->isEnabled());
            expectWithinAbsoluteError (trim->getValue(), 4., .00001);
            expectWithinAbsoluteError (player.getPlaybackRate(), 1.404, .00001);
            press ("source.reset");
            expectWithinAbsoluteError (player.getPlaybackRate(), 1., .00001);
            expectWithinAbsoluteError (player.getSourceEffects().tape.speed, -5.5f, .001f);
            main.applySourceEffects ({});
            selectView (inputButton);
        }

        beginTest ("Studio resets target the initiating strip and clearing sends needs an explicit confirmation");
        {
            const auto initialSelection = player.getConsoleState().selectedChannelId;
            const auto testAux = player.createVirtualChannel (ConsoleBusRole::aux, ConsoleBusFormat::stereo);
            ConsoleSendState testSend;
            testSend.targetChannelId = testAux;
            expect (player.addChannelSend ("speaker.L", testSend).wasOk());
            expect (player.setChannelPre ("speaker.L", -9, true).wasOk());
            auto resetMenu = main.consoleMixer.channelResetMenu ("speaker.L");
            player.selectConsoleChannel ("speaker.R");
            const auto rightTrim = player.getConsoleState().findChannel ("speaker.R")->trimDb;
            juce::PopupMenu::MenuItemIterator entry (resetMenu);
            while (entry.next())
            {
                const auto& item = entry.getItem();
                if (item.text == "Reset strip & EQ" && item.action) item.action();
                if (item.text != "Reset routing" || ! item.subMenu) continue;
                juce::PopupMenu::MenuItemIterator confirm (*item.subMenu);
                expect (! item.action && item.subMenu->getNumItems() == 1);
                expect (player.canResetChannel ("speaker.L", PlayerController::ChannelReset::routing));
                if (confirm.next() && confirm.getItem().action) confirm.getItem().action();
            }
            expect (! player.canResetChannel ("speaker.L", PlayerController::ChannelReset::strip));
            expect (! player.canResetChannel ("speaker.L", PlayerController::ChannelReset::routing));
            expectEquals (player.getConsoleState().findChannel ("speaker.R")->trimDb, rightTrim);
            expectEquals (player.getConsoleState().selectedChannelId, juce::String ("speaker.R"));
            player.selectConsoleChannel (initialSelection);
            expect (player.removeVirtualChannel (testAux).wasOk());
            main.refreshConsole();
        }
        beginTest ("Spatial reset confirms channel positions even when only an inactive layout has edits");
        {
            const auto saved = player.getSpatialSettings();
            auto edited = saved;
            static_cast<Spatial::Parameters&> (edited) = {};
            edited.sourcePositions = {};
            Spatial::Trajectory position;
            position.centre.azimuth = 26.f;
            edited.field (OutputLayout::fiveOne).set (0, position);
            player.setSpatialSettings (edited);
            auto resets = main.signalResetMenu (main.deviceStatusLabel);
            juce::PopupMenu::MenuItemIterator entry (resets);
            std::function<void()> clear;
            while (entry.next())
            {
                const auto& item = entry.getItem();
                if (item.text != I18n::tr ("player.spatialProcessing")) continue;
                expect (! item.action && item.subMenu && item.subMenu->getNumItems() == 1);
                if (! item.subMenu) break;
                juce::PopupMenu::MenuItemIterator confirm (*item.subMenu);
                if (! confirm.next()) break;
                expectEquals (confirm.getItem().text, I18n::tr ("player.resetChannelPositionsAndPaths"));
                clear = confirm.getItem().action;
            }
            expect (clear && ! player.getSpatialSettings().field (OutputLayout::fiveOne).empty());
            if (clear) clear();
            expect (player.getSpatialSettings().field (OutputLayout::fiveOne).empty());
            player.setSpatialSettings (saved);
        }
        beginTest ("Spatial keeps playback controls usable and Escape restores the input meters");
        selectView (spatialButton);
        room.showRenderingControls();
        const auto leftMix = *player.getConsoleState().findChannel ("speaker.L");
        const auto rightMix = *player.getConsoleState().findChannel ("speaker.R");
        for (auto* channel : { &leftMix, &rightMix })
            expect (player.setChannelMix (channel->id, 0, false, false, false).wasOk());
        const auto beforePair = player.getSpatialSettings();
        const auto checkSourceRender = [&] (MonitorMode mode)
        {
            if (player.getMonitorMode() != mode) switchMonitor (mode);
            const auto renderAttachments = audio->callbackAttachments;
            for (int i = 0; i < 24; ++i)
            {
                audio->render (frame);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (3);
            }
            // Measure the settled stereo mix after the previous solo and routing edits have faded.
            player.resetOutputMeter();
            audio->render (frame);
            expect (frame.getMagnitude (0, 0, 256) > 0.f && frame.getMagnitude (1, 0, 256) > 0.f,
                    "Both device ports must carry audio after a source render change");
            expect (wait ([&]
            {
                const auto levels = player.getOutputMeterReadings();
                return levels.samplePeak[0] > 0.f && levels.samplePeak[1] > 0.f;
            }), "Master meters follow the new source render");
            main.updateTransportState();
            room.refreshMeters();
            expect (player.getMonitorMode() == mode && player.getOutputLayout() == OutputLayout::stereo);
            expectEquals (audio->callbackAttachments, renderAttachments);
        };
        checkSourceRender (MonitorMode::speakers);
        capture ("spatial");
        checkSourceRender (MonitorMode::before);
        capture ("virtual-pair");
        switchMonitor (MonitorMode::speakers);
        room.showRenderingControls();
        beforeAttachments = audio->callbackAttachments;
        player.setSpatialSettings (beforePair);
        audio->render (frame);
        main.updateTransportState();
        room.refreshMeters();
        expect (player.isPlaying() && main.playPauseButton.isEnabled(), "Playback remains active");
        main.playPauseButton.triggerClick();
        expect (wait ([&] { return ! player.isPlaying(); }), "Pause in Spatial");
        checkView (spatialButton);
        main.playPauseButton.triggerClick();
        expect (wait ([&] { return player.isPlaying(); }), "Resume in Spatial");
        expect (main.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)), "Dismiss Spatial");
        checkView (inputButton);
        expectEquals (audio->callbackAttachments, beforeAttachments);

        beginTest ("A new surround source replaces the input rails while Master stays stereo");
        const auto surroundFile = profile.getNonexistentChildFile ("Surround reference", ".wav");
        const juce::ScopeGuard clearSurround {[&] { surroundFile.deleteFile(); }};
        const auto surroundLayout = toAudioChannelSet (OutputLayout::fiveOneFour);
        const auto writeMultichannel = [&] (const juce::File& file, const juce::AudioChannelSet& channels, float amplitudeScale)
        {
            std::unique_ptr<juce::OutputStream> out = file.createOutputStream();
            auto wav = format.createWriterFor (out, juce::AudioFormatWriterOptions().withChannelLayout (channels)
                                                                              .withSampleRate (48000).withBitsPerSample (24));
            if (! wav) return false;
            juce::AudioBuffer<float> signal (channels.size(), tone.getNumSamples());
            for (int ch = 0; ch < signal.getNumChannels(); ++ch)
                signal.copyFrom (ch, 0, tone.getReadPointer (0), tone.getNumSamples(), amplitudeScale / static_cast<float> (ch + 1));
            return wav->writeFromAudioSampleBuffer (signal, 0, signal.getNumSamples());
        };
        expect (writeMultichannel (surroundFile, surroundLayout, 1.f));
        SourceEffects tapeSpeed;
        tapeSpeed.tape.speed = -4.f;
        tapeSpeed.toggle (SourceDeck::tape);
        main.applySourceEffects (tapeSpeed);
        player.addFiles ({surroundFile});
        expect (player.selectTrack (player.getPlaylist().size() - 1));
        expectWithinAbsoluteError (player.getPlaybackRate(), .96, .00001);
        expect (wait ([&]
        {
            audio->render (frame);
            const auto source = player.getSourceMonitor();
            return source.available && source.layout == OutputLayout::fiveOneFour && source.peaks[0] > 0.84f;
        }));
        main.updateTransportState();
        main.consoleMixer.refreshMeters();
        expect (placed (*inputs) && ! placed (*left) && meter.outputLayout() == OutputLayout::stereo);
        for (int ch = 0; ch < surroundLayout.size(); ++ch)
        {
            const auto speaker = surroundLayout.getTypeOfChannel (ch);
            checkPeak (speaker == juce::AudioChannelSet::LFE ? "LFE" : juce::AudioChannelSet::getAbbreviatedChannelTypeName (speaker),
                       0.85f / static_cast<float> (ch + 1));
        }
        capture ("source-surround");
        beginTest ("Monitoring follows the selected stage across surround and stereo sources");
        {
            const auto saved = player.getSpatialSettings();
            auto scene = saved;
            scene.mode = Spatial::Mode::point;
            player.setSpatialSettings (scene);
            selectView (spatialButton);
            switchMonitor (MonitorMode::before);
            expect (player.getSpatialSettings().mode == Spatial::Mode::point);
            expect (player.selectTrack (0));
            expect (wait ([&]
            {
                audio->render (frame);
                return player.spatialMonitor().input == Spatial::Input::stereo && player.getSourceMonitor().available;
            }));
            room.refreshMeters();
            expect (player.getMonitorMode() == MonitorMode::before && ! editSpeakers->isEnabled()
                    && placed (*controls->findChildWithID ("spatial.recenter")));
            switchMonitor (MonitorMode::speakers);
            room.showRenderingControls();
            beforeAttachments = audio->callbackAttachments;
            player.setSpatialSettings (saved);
            expect (player.selectTrack (player.getPlaylist().size() - 1));
            expect (wait ([&]
            {
                audio->render (frame);
                return player.spatialMonitor().input == Spatial::Input::surround;
            }));
            selectView (inputButton);
        }
        main.applySourceEffects ({});
        selectView (outputButton);
        expect (boundsInMain (*master) == masterBounds && placed (meter));
        expect (player.getConsoleState().selectedChannelId == "speaker.L");
        expectEquals (audio->callbackAttachments, beforeAttachments);

        beginTest ("A 9.1.6 Master stays visible through stereo monitoring and exposes only the active listener controls");
        {
            const auto previous = player.getSpatialSettings();
            const auto layout = meter.outputLayout();
            const auto monitor = player.getMonitorMode();
            const auto previousTrack = player.getPlaylist().getSelectedIndex();
            const auto sixteen = profile.getNonexistentChildFile ("9.1.6 reference", ".wav");
            const juce::ScopeGuard clearSixteen {[&] { sixteen.deleteFile(); }};
            // WAVE cannot encode all 9.1.6 channel roles. Feed discrete planes in bus order.
            expect (writeMultichannel (sixteen, juce::AudioChannelSet::discreteChannels (16), .5f));
            player.addFiles ({sixteen});
            expect (player.selectTrack (player.getPlaylist().size() - 1));
            expect (player.setPlaying (true));
            selectView (spatialButton);
            const auto visible = [&] (const char* id)
            {
                auto* part = controls->findChildWithID (id);
                expect (part != nullptr, id);
                return part && placed (*part);
            };
            const auto checkSignal = [&]
            {
                for (int i = 0; i < 20; ++i)
                {
                    audio->render (frame);
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (3);
                }
                const auto source = player.getSourceMonitor();
                const auto masterLevels = player.getOutputMeterReadings();
                const auto ears = player.getMonitorPeaks();
                juce::String diagnostic;
                diagnostic << monitorModeDisplayName (player.getMonitorMode()) << " " << toString (player.getOutputLayout())
                           << " at " << player.getCurrentPositionSeconds() << " s"
                           << " source " << source.peaks[0] << ", " << source.peaks[1]
                           << " strip " << player.getConsoleMeter ("speaker.L").peak
                           << " master " << masterLevels.samplePeak[0] << ", " << masterLevels.samplePeak[1]
                           << " monitor " << ears[0] << ", " << ears[1]
                           << " ports " << frame.getMagnitude (0, 0, 256) << ", " << frame.getMagnitude (1, 0, 256)
                           << " (" << player.getLastStatusMessage() << ")";
                expect (source.peaks[0] > 0.f && masterLevels.samplePeak[0] > 0.f && ears[0] > 0.f && ears[1] > 0.f, diagnostic);
            };
            for (const auto mode : { MonitorMode::binaural, MonitorMode::apple })
            {
                if (mode == MonitorMode::apple && ! AppleSpatialMixer::available()) continue;
                monitorChoice->setSelectedId (static_cast<int> (mode) + 1, juce::sendNotificationSync);
                expect (player.getMonitorMode() == mode, player.getLastStatusMessage());
                if (player.getOutputLayout() != OutputLayout::nineOneSix)
                    layoutChoice->setSelectedId (static_cast<int> (OutputLayout::nineOneSix) + 1, juce::sendNotificationSync);
                expect (player.getOutputLayout() == OutputLayout::nineOneSix, player.getLastStatusMessage());
                expect (player.isPlaying(), "Changing the monitor or mix paused the transport");
                checkSignal();
                main.updateTransportState();
                expect (player.getMonitorMode() == mode && meter.outputLayout() == OutputLayout::nineOneSix);
                for (size_t i = 0; i < 16; ++i)
                    expect (meter.samplePeak (i) > 0.f, "Silent Master channel " + juce::String (static_cast<int> (i)));
                expect (player.getDeviceOutputLayout() == OutputLayout::stereo);
                expectEquals (audio->getAudioDeviceSetup().outputChannels.countNumberOfSetBits(), 2);
                expect (player.getSpatialSettings() == previous);
                room.showMonitorControls();
                expect (visible ("spatial.yaw") && visible ("spatial.pitch") && visible ("spatial.recenter"));
                expect (visible ("spatial.monitor.after") && visible ("spatial.monitor.bypass"));
                const bool moonwake = mode == MonitorMode::binaural;
                expect (visible ("spatial.hrtf") == moonwake && visible ("spatial.room") == moonwake);
                expect (placed (*editSpeakers) && editSpeakers->isEnabled() == moonwake);
                checkControls();
                capture ("monitor-916-" + monitorModeId (mode));
                expect (visible ("spatial.monitor.placement") == moonwake);
                if (moonwake)
                {
                    click (*controls, "spatial.monitor.placement");
                    expect (wait ([&] { return placed (*setup) && placed (*leftAngle); }));
                    auto* lastSpeaker = setup->findChildWithID ("spatial.setup.speaker.15");
                    expect (lastSpeaker && placed (*lastSpeaker) && hitCentre (*lastSpeaker));
                    capture ("placement-916");
                    expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
                    expect (room.monitorTab.getToggleState() && placed (*controls));
                    expect (player.getMonitorMode() == mode && player.getSpatialSettings() == previous);
                }
                room.showRenderingControls();
                capture ("spatial-916-" + monitorModeId (mode));
            }
            selectView (outputButton);
            capture ("mixer-916");
            selectView (spatialButton);
           #if MOONWAKE_OBJECT_AUDIO && MOONWAKE_OOA_HAS_916
            beginTest ("A moving JOC object can be selected, held, auditioned and returned to its timeline");
            const auto movie = profile.getNonexistentChildFile ("Moving objects", ".ec3");
            const juce::ScopeGuard clearMovie {[&] { movie.deleteFile(); }};
            const auto programme = ObjectAudioFixture::movingProgramme();
            juce::MemoryOutputStream moving;
            for (int repeat = 0; repeat < 8; ++repeat) moving.write (programme.getData(), programme.getSize());
            expect (movie.replaceWithData (moving.getData(), moving.getDataSize()));
            player.addFiles ({ movie });
            expect (player.selectTrack (player.getPlaylist().size() - 1));
            expect (player.setPlaying (true));
            const auto ready = wait ([&]
            {
                if (player.getViewState().loading) return false;
                audio->render (frame);
                const auto scene = player.getObjectScene();
                return scene.editable && scene.points.size() >= 2;
            });
            expect (ready, "Moving JOC " + player.getLastStatusMessage());
            if (ready)
            {
                for (int n = 0; n < 8; ++n) audio->render (frame);
                main.updateTransportState();
                room.refreshMeters();
                expect (objects->isEnabled() && combined->isEnabled());
                expect (room.keyPressed (juce::KeyPress ('2')) && objects->getToggleState());
                auto* inspector = sidebar->getViewedComponent()->findChildWithID ("spatial.object");
                expect (inspector && placed (*inspector));
                capture ("objects-916");
                if (inspector && placed (*inspector))
                {
                    const auto point = player.getObjectScene().points.front();
                    const auto edited = [&] (auto condition)
                    {
                        const auto mix = player.getObjectMix();
                        const auto* changed = mix.find (point.id);
                        return changed && condition (*changed);
                    };
                    auto* list = dynamic_cast<juce::ListBox*> (inspector->findChildWithID ("spatial.object.list"));
                    auto* firstRow = list ? list->getComponentForRowNumber (0) : nullptr;
                    if (! firstRow) { expect (false, "Missing object controls"); return; }
                    click (*firstRow, "spatial.object.solo");
                    expect (wait ([&] { return edited ([] (auto& e) { return e.solo; }); }));
                    room.createComponentSnapshot (room.getLocalBounds());
                    if (room.room)
                    {
                        auto origin = room.room->project (SpatialRoom::objectPosition (point.x, point.y, point.z));
                        const auto event = [&] (float x, float y, bool shift)
                        {
                            const auto now = juce::Time::getCurrentTime();
                            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), origin.translated (x, y),
                                juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | (shift ? juce::ModifierKeys::shiftModifier : 0)),
                                0, 0, 0, 0, 0, &room, &room, now, origin, now, 1, x * x + y * y > 0.f);
                        };
                        room.mouseDown (event (0, 0, false));
                        room.mouseDrag (event (44, 12, false));
                        room.mouseUp (event (44, 12, false));
                        expect (edited ([&] (auto& e) { return e.solo && e.position && std::abs (point.x - e.position->x) > .01f; }));
                        const auto firstDrag = player.getObjectMix();
                        if (const auto* held = firstDrag.find (point.id); held && held->position)
                        {
                            room.createComponentSnapshot (room.getLocalBounds());
                            const auto priorPosition = *held->position;
                            origin = room.room->project (SpatialRoom::objectPosition (priorPosition.x, priorPosition.y, priorPosition.z));
                            room.mouseDown (event (0, 0, true));
                            room.mouseDrag (event (0, 65, true));
                            room.mouseUp (event (0, 65, true));
                            expect (edited ([&] (auto& e)
                            {
                                return e.position && e.position->z < priorPosition.z
                                    && juce::approximatelyEqual (priorPosition.x, e.position->x)
                                    && juce::approximatelyEqual (priorPosition.y, e.position->y);
                            }), "A vertical drag preserves the fixed horizontal coordinates");
                        }
                    }
                    for (int n = 0; n < 6; ++n) audio->render (frame);
                    main.updateTransportState();
                    capture ("object-held");
                    click (*inspector, "spatial.object.follow");
                    expect (wait ([&] { return edited ([] (auto& e) { return e.solo && ! e.position; }); }));
                    click (*inspector, "spatial.object.reset");
                    expect (wait ([&] { return ! player.getObjectMix().active(); }));
                    if (auto* visibleRow = list->getComponentForRowNumber (0))
                        click (*visibleRow, "spatial.object.mute");
                    expect (wait ([&] { return edited ([] (auto& e) { return e.muted; }); }));
                    click (*inspector, "spatial.object.resetAll");
                    expect (wait ([&] { return ! player.getObjectMix().active(); }));
                    expect (room.keyPressed (juce::KeyPress ('3')) && combined->getToggleState());
                    capture ("combined-916");
                    const auto scene = player.getSpatialSettings();
                    room.showRenderingControls();
                    click (*controls, "spatial.field");
                    expect (wait ([&] { return player.getSpatialSettings().fieldActive(); }));
                    auto field = player.getSpatialSettings();
                    field.centre.azimuth = 35;
                    player.setSpatialSettings (field);
                    audio->render (frame);
                    main.updateTransportState();
                    room.refreshMeters();
                    capture ("objects-field");
                    player.setSpatialSettings (scene);
                    room.refreshMeters();
                    beginTest ("JOC renders native voices before the stereo console and restores the previous headphone mix");
                    const auto after = player.getMonitorMode();
                    const auto at = player.getCurrentPositionSeconds();
                    expect (player.setMonitorMode (MonitorMode::before).isEmpty());
                    expect (wait ([&] { return player.getMonitorMode() == MonitorMode::before; }), player.getLastStatusMessage());
                    expect (player.isPlaying() && player.getOutputLayout() == OutputLayout::stereo);
                    expectWithinAbsoluteError (player.getCurrentPositionSeconds(), at, .01);
                    expect (wait ([&] { audio->render (frame); return player.spatialMonitor().native; }),
                            player.getLastStatusMessage());
                    main.updateTransportState();
                    room.showMonitorControls();
                    room.refreshMeters();
                    expect (objects->getToggleState() && ! combined->getToggleState());
                    const auto verifyOrder = [&] (bool before, bool corrected)
                    {
                        const auto* path = main.consoleViews.findChildWithID ("console.path");
                        expect (path != nullptr);
                        if (! path) return;
                        const auto* mixStep = path->findChildWithID ("console.path.mixer");
                        const auto* monitorStep = path->findChildWithID ("console.path.monitor");
                        const auto* eqStep = path->findChildWithID ("console.path.correction");
                        expect (mixStep && monitorStep && eqStep);
                        if (! mixStep || ! monitorStep || ! eqStep) return;
                        const auto* first = before ? monitorStep : mixStep;
                        const auto* second = before ? mixStep : monitorStep;
                        expect (first->isVisible() && second->isVisible() && first->getRight() <= second->getX());
                        expect (first->getExplicitFocusOrder() < second->getExplicitFocusOrder());
                        expect (eqStep->isVisible() == corrected);
                        if (corrected) expect (second->getRight() <= eqStep->getX());
                    };
                    verifyOrder (true, false);
                    capture ("before-native");
                    const auto originalRender = player.getSpatialSettings();
                    auto speakerRender = originalRender;
                    speakerRender.renderer = Spatial::Renderer::speakers;
                    speakerRender.layout = Spatial::Layout::sevenOne;
                    player.setSpatialSettings (speakerRender);
                    expect (wait ([&]
                    {
                        audio->render (frame);
                        const auto current = player.spatialMonitor();
                        return current.binaural && ! current.native && current.layout == OutputLayout::sevenOne;
                    }));
                    main.updateTransportState();
                    room.refreshMeters();
                    checkControls();
                    capture ("monitor-speakers");
                    room.showRenderingControls();
                    expect (room.keyPressed (juce::KeyPress ('1')));
                    capture ("scene-speakers");
                    const auto content = room.scene;
                    const auto tabBounds = room.spatialTab.getBounds();
                    room.bypass.onClick();
                    audio->render (frame);
                    main.updateTransportState();
                    room.refreshMeters();
                    expect (player.getSpatialSettings().bypassed && ! player.getSpatialSettings().monitorBypassed);
                    expect (player.spatialMonitor().binaural && player.spatialMonitor().layout == OutputLayout::sevenOne);
                    expect (room.scene == content && room.spatialTab.getBounds() == tabBounds);
                    const auto checkRoute = [&] (bool monitorOff)
                    {
                        const auto* path = main.consoleMixer.visibleSignalPath();
                        expect (path && path->scene.bypassed && path->monitor.bypassed == monitorOff);
                        if (! path) return;
                        const auto* bar = main.consoleViews.findChildWithID ("console.path");
                        if (! bar) { expect (false, "Missing Studio route"); return; }
                        auto* sceneStep = dynamic_cast<juce::Button*> (bar->findChildWithID ("console.path.spatial"));
                        auto* monitorStep = dynamic_cast<juce::Button*> (bar->findChildWithID ("console.path.monitor"));
                        expect (sceneStep && monitorStep && hitCentre (*sceneStep) && hitCentre (*monitorStep)
                                && sceneStep->getRight() < monitorStep->getX()
                                && sceneStep->getButtonText() == path->scene.name
                                && monitorStep->getButtonText() == path->monitor.name);
                        expect (speakers->getToggleState() && ! combined->getToggleState());
                    };
                    checkRoute (false);
                    verifyOrder (true, false);
                    capture ("scene-bypassed");
                    main.setSize (1040, 700);
                    main.resized();
                    main.finishPresentationAnimations();
                    checkRoute (false);
                    const auto* bar = main.consoleViews.findChildWithID ("console.path");
                    auto* codec = bar ? bar->findChildWithID ("console.path.source") : nullptr;
                    expect (codec && placed (*codec) && hitCentre (*codec), "A single bypass preserves the audio track shortcut");
                    speakerRender.bypassed = speakerRender.monitorBypassed = true;
                    player.setSpatialSettings (speakerRender);
                    expect (wait ([&] { audio->render (frame); return ! player.spatialMonitor().binaural; }));
                    main.updateTransportState();
                    room.refreshMeters();
                    checkRoute (true);
                    expect (codec && placed (*codec) && hitCentre (*codec), "Both bypass controls retain the audio track shortcut");
                    capture ("both-bypassed");
                    player.setSpatialSettings (originalRender);
                    expect (wait ([&] { audio->render (frame); return player.spatialMonitor().native; }));
                    main.updateTransportState();
                    room.refreshMeters();
                    room.showMonitorControls();
                    const auto originalEq = player.getHeadphoneEqualizer();
                    auto headphoneEq = originalEq;
                    headphoneEq.bands[1].gainDb = -3;
                    expect (player.setHeadphoneEqualizer (headphoneEq).wasOk());
                    main.updateTransportState();
                    verifyOrder (true, true);
                    capture ("before-eq");
                    expect (player.setHeadphoneEqualizer (originalEq).wasOk());
                    expect (room.keyPressed (juce::KeyPress ('3')));
                    audio->render (frame);
                    room.refreshMeters();
                    expect (combined->getToggleState());
                    capture ("before-reference");
                    expect (room.keyPressed (juce::KeyPress ('2')) && objects->getToggleState());
                    expect (player.setMonitorMode (after).isEmpty());
                    expect (wait ([&] { return player.getMonitorMode() == after; }), player.getLastStatusMessage());
                    expect (player.getOutputLayout() == OutputLayout::nineOneSix && player.isPlaying());
                    audio->render (frame);
                    main.updateTransportState();
                    room.refreshMeters();
                    expect (combined->getToggleState() && ! objects->getToggleState());
                    verifyOrder (false, false);
                    capture ("after-mix");
                }
            }
            expect (player.selectTrack (previousTrack));
            expect (wait ([&] { return ! player.getViewState().loading && ! player.hasObjectPresentation(); }));
            room.refreshMeters();
            expect (! objects->isEnabled() && ! combined->isEnabled() && ! room.showsObjects());
           #endif
            expect (player.setOutputLayout (layout).isEmpty());
            expect (player.setMonitorMode (monitor).isEmpty());
            for (auto* channel : { &leftMix, &rightMix })
                expect (player.setChannelMix (channel->id, channel->faderDb, channel->muted, channel->solo, channel->soloSafe).wasOk());
            expect (player.selectTrack (previousTrack));
            main.updateTransportState();
            selectView (outputButton);
        }
        main.consoleInspector.onOpenEffects ();
        main.refreshConsole ();
        expect (placed (main.effectsChannel));
        const auto idx = std::find (main.selectableChannels.begin (), main.selectableChannels.end (), group);
        expect (idx != main.selectableChannels.end ());
        if (idx != main.selectableChannels.end ())
            main.effectsChannel.setSelectedId (1 + static_cast<int> (idx - main.selectableChannels.begin ()),
                                               juce::sendNotificationSync);
        expectEquals (player.getConsoleState ().selectedChannelId, group);
        expectEquals (main.effectRackViewport.getSlotCount (), player.getEffectChain ().size ());
        const auto capturePage = [&] (const juce::String& page)
        {
            for (auto appearance : { AppearanceMode::dark, AppearanceMode::light })
            {
                player.setAppearanceMode (appearance);
                main.updateTransportState();
                main.resized();
                main.finishPresentationAnimations();
                expect (main.getPeer() == nullptr);
                saveImage ("other-pages/" + page + (appearance == AppearanceMode::dark ? "-dark.png" : "-light.png"));
            }
        };
        beginTest ("Effects uses one global bypass with separate layout, monitoring and rack controls at both sizes");
        const bool wasBypassed = player.areAllEffectsBypassed();
        for (const int width : { 1040, 1240 })
        {
            main.setSize (width, width == 1040 ? 700 : 800);
            const bool hearOriginal = width == 1040;
            auto& bypass = main.bypassAllEffectsButton;
            expect (bypass.isEnabled() && hitCentre (bypass));
            if (bypass.getToggleState() != hearOriginal)
            {
                bypass.setToggleState (hearOriginal, juce::dontSendNotification);
                bypass.onClick();
            }
            for (const auto* id : { "effects.compare.original", "effects.compare.processed" })
                expect (!placed (*main.skinBindings.find (id)));
            expect (placed (main.mixLabel) && placed (main.monitorLabel));
            expect (boundsInMain (main.mixLabel).getX() == boundsInMain (main.outputLayoutBox).getX());
            expect (boundsInMain (main.monitorLabel).getX() == boundsInMain (main.monitoringBox).getX());
            capturePage (width == 1040 ? "effects-compact" : "effects");
            expect (player.areAllEffectsBypassed() == hearOriginal && main.bypassAllEffectsButton.getToggleState() == hearOriginal);
            for (const auto* id : { "effects.channelSelect", "console.monitoring", "effects.clearTails",
                                    "effects.compare.match", "effects.compare.reset", "effects.preset.select",
                                    "effects.preset.actions", "effects.outputLayout", "effects.bypassAll" })
            {
                auto* control = main.skinBindings.find (id);
                expect (control && placed (*control) && hitCentre (*control), id);
            }
        }
        main.clearEffectTailsButton.onClick();
        expect (main.clearEffectTailsButton.getToggleState());
        saveImage ("other-pages/tails-cleared.png");
        expect (wait ([&] { return !main.clearEffectTailsButton.getToggleState(); }));
        expect (player.areAllEffectsBypassed() == main.bypassAllEffectsButton.getToggleState());
        player.setAllEffectsBypassed (wasBypassed);
        main.setWorkspaceMode (WorkspaceMode::listening);
        expect (main.activeSkinLayoutEntry == SkinLayoutEntry::listening);
        expect (main.listeningModeButton.getToggleState() && !main.studioModeButton.getToggleState());
        capturePage ("listening");
        main.settingsDrawerOpen = true;
        main.setSettingsSection (SettingsSection::calibration);
        expect (main.activeSkinLayoutEntry == SkinLayoutEntry::settings && placed (main.outputCalibration));
        capturePage ("calibration");
        beginTest ("Headphone EQ edits and reset leave speaker calibration unchanged");
        const auto roomCalibration = player.getOutputCalibration();
        expect (player.setMonitorMode (MonitorMode::binaural).isEmpty());
        main.updateTransportState();
        OutputEqualizer headphone;
        headphone.bands[0].gainDb = -2.5;
        headphone.bands[2].gainDb = 2;
        headphone.bands[3].gainDb = -3;
        expect (main.outputCalibration.onHeadphoneChange (headphone).wasOk());
        expect (player.getHeadphoneEqualizer() == headphone);
        capturePage ("headphone-eq");
        expect (main.resetMeterButton.isEnabled());
        main.resetMeterButton.onClick();
        expect (player.getHeadphoneEqualizer() == OutputEqualizer {} && player.getOutputCalibration() == roomCalibration);
        expect (player.setMonitorMode (MonitorMode::speakers).isEmpty());
        main.updateTransportState();
        player.setPlaying (false);

        beginTest ("Integrated title rows drag over headings and padding while controls retain their gestures");
        const auto canDrag = [&] (juce::Point<int> point, int modifiers = juce::ModifierKeys::leftButtonModifier)
        {
            auto* hit = main.getComponentAt (point);
            return hit != nullptr && WindowDrag::canStart (*hit, juce::ModifierKeys (modifiers));
        };
        const auto checkHeader = [&] (const char* title, const char* action)
        {
            main.finishPresentationAnimations();
            const auto* heading = main.skinBindings.find (title);
            const auto* control = main.skinBindings.find (action);
            expect (heading && control && placed (*heading) && placed (*control), title);
            if (! heading || ! control) return;
            const auto area = boundsInMain (*heading);
            const auto button = boundsInMain (main.fullscreenButton);
            expect (canDrag ({ area.getX() + 6, area.getCentreY() }), title);
            expect (canDrag ({ area.getRight() - 4, area.getCentreY() }), title);
            expect (canDrag ({ button.getCentreX(), button.getY() - 4 }));
            expect (canDrag ({ button.getRight() + 3, button.getCentreY() }));
            expect (! canDrag (button.getCentre()));
            const auto centre = boundsInMain (*control).getCentre();
            auto* hit = main.getComponentAt (centre);
            expect ((hit == control || control->isParentOf (hit)) && ! canDrag (centre), action);
        };
        expect (main.usesIntegratedTitleBar());
        checkHeader ("settings.title", "settings.close");
        main.setWorkspaceMode (WorkspaceMode::studio);
        checkHeader ("app.brand.title", "workspace.listening");
        main.effectsDrawerOpen = true;
        main.resized();
        checkHeader ("effects.title", "effects.outputLayout");
        main.setWorkspaceMode (WorkspaceMode::listening);
        main.setListeningView (ListeningView::deck);
        for (const auto width : { 1040, 1240 })
        {
            main.setSize (width, width == 1040 ? 700 : 800);
            checkHeader ("nowPlaying.eyebrow", "workspace.studio");
            const auto brand = boundsInMain (main.titleLabel).getCentre();
            expect (canDrag (brand) && canDrag (boundsInMain (main.appEyebrowLabel).getCentre()));
            expect (! canDrag (brand, juce::ModifierKeys::rightButtonModifier));
           #if JUCE_MAC
            expect (! canDrag (brand, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::ctrlModifier));
           #endif
        }
        main.setListeningView (ListeningView::visualizer);
        main.finishPresentationAnimations();
        expect (placed (main.visualizerTools));
        for (auto* child : main.visualizerTools.getChildren())
            if (placed (*child))
                expect (canDrag (boundsInMain (*child).getCentre()) == (dynamic_cast<juce::Label*> (child) != nullptr));
        beginTest ("Freezing and resuming a page updates the action without moving the toolbar");
        juce::ToggleButton* freeze = nullptr;
        for (auto* child : main.visualizerTools.getChildren())
            if (auto* toggle = dynamic_cast<juce::ToggleButton*> (child)) freeze = toggle;
        expect (freeze && placed (*freeze) && hitCentre (*freeze));
        if (freeze)
        {
            const auto before = freeze->getBounds();
            const auto action = freeze->getTitle();
            const auto tip = freeze->getTooltip();
            freeze->triggerClick();
            expect (wait ([&] { return freeze->getToggleState() && freeze->getTitle() != action; }));
            expect (freeze->getBounds() == before && freeze->getTooltip() != tip);
            saveImage ("visualizer-frozen.png");
            freeze->triggerClick();
            expect (wait ([&] { return ! freeze->getToggleState() && freeze->getTitle() == action; }));
            expect (freeze->getBounds() == before && freeze->getTooltip() == tip);
            saveImage ("visualizer-playing.png");
        }
        main.musicLibraryPanel.showLibrary();
        checkHeader ("library.breadcrumb", "library.gridSearch");
        saveImage ("library-actions.png");

        beginTest ("Long mini-player notifications stay inside their slot and leave playback accessible");
        main.setPlayerPresentation (PlayerPresentation::mini, { 0, 0, 420, 120 });
        main.finishPresentationAnimations();
        main.showStatus ("Could not access the library folder. Reconnect the external drive and try again.", true);
        const auto noticeBounds = boundsInMain (main.statusLabel);
        expect (placed (main.statusLabel) && main.getLocalBounds().contains (noticeBounds));
        expect (noticeBounds.contains (boundsInMain (main.statusActions)));
        expect (! noticeBounds.intersects (boundsInMain (main.playPauseButton)) && hitCentre (main.playPauseButton));
        const auto miniLines = juce::StringArray::fromLines (main.statusLabel.displayText()).size();
        expect (miniLines >= 2 && main.statusLabel.lineCount() > miniLines);
        if (output.isNotEmpty())
        {
            expect (wait ([&] { return ! main.statusFade.isRunning(); }));
            saveImage ("notification-mini.png");
        }
    }
  private:
    Case which;

    void checkNavigation (MainComponent& main)
    {
        TestUiRoot window;
        window.addToDesktop (0);
        window.setVisible (true);
        window.addAndMakeVisible (main);
        auto& host = main.skinLayoutHost;
        auto& library = main.musicLibraryPanel;
        const auto repeat = [&] (const juce::String& label, const auto& go)
        {
            go();
            host.finishAnimations();
            go();
            expect (! host.isAnimationDriveActive(), label + " started a redundant transition");
        };
        const auto press = [&] (const char* id)
        {
            auto* button = dynamic_cast<juce::Button*> (main.skinBindings.find (id));
            if (! button || ! button->onClick) { expect (false, id); return; }
            button->onClick();
        };
        for (int width : { 1040, 1240 })
        {
            window.setSize (width, width == 1040 ? 700 : 800);
            main.setBounds (window.getLocalBounds());
            main.appliedSkinSession->animations().setReduceMotionEnabled (false);
            repeat ("Library", [&] { library.showLibrary(); });
            press ("library.browseAlbums");
            expect (host.isAnimationDriveActive(), "A different Library category should still fade");
            auto* search = dynamic_cast<juce::TextEditor*> (main.skinBindings.find ("library.gridSearch"));
            if (! search) { expect (false); return; }
            search->setText ("filter", false);
            repeat ("Albums", [&] { press ("library.browseAlbums"); });
            expectEquals (search->getText(), juce::String ("filter"));
            for (const auto* id : { "library.browseArtists", "library.browseFolders", "library.browsePlaylists",
                                    "library.browseSongs", "library.browseFavourites" })
                repeat (id, [&] { press (id); });
            library.goBack();
            expect (host.isAnimationDriveActive() && main.controller.getLibraryCollectionId() == "all");
            if (MusicSourceRuntime::available) repeat ("Online", [&] { main.showOnlineCatalogue(); });
            repeat ("Now Playing", [&] { library.showPlayer(); });
            repeat ("Studio", [&] { main.setWorkspaceMode (WorkspaceMode::studio); });
            repeat ("Listening", [&] { main.setWorkspaceMode (WorkspaceMode::listening); });
            for (auto& button : main.listeningViewButtons)
                repeat (button.getButtonText(), [&] { button.onClick(); });
            repeat ("Visualizer command", [&] { main.showVisualizer(); });
            main.setListeningView (ListeningView::artwork);
            host.finishAnimations();
            const auto style = main.controller.getArtworkStyle();
            auto presentation = main.controller.getArtworkPresentation();
            presentation.threeDimensional = ! presentation.threeDimensional;
            main.applyArtworkPresentation (style, presentation);
            expect (host.isAnimationDriveActive(), "A new artwork presentation should still fade");
            repeat ("Artwork dimension", [&] { main.applyArtworkPresentation (style, presentation); });
            repeat ("Settings", [&] { main.settingsButton.onClick(); });
            for (auto& button : main.settingsSectionButtons)
                repeat (button.getButtonText(), [&] { button.onClick(); });
            repeat ("Return from settings", [&] { library.showPlayer(); });
            expect (! main.settingsDrawerOpen && library.page() == MusicLibraryPanel::Page::player);
            repeat ("Effects", [&] { main.effectsButton.onClick(); });
            repeat ("Return from effects", [&] { library.showPlayer(); });
            expect (! main.effectsDrawerOpen);
        }
        beginTest ("Tab enters and leaves Effects in skin order when the launcher or Back button disappears");
        main.setWorkspaceMode (WorkspaceMode::studio);
        host.finishAnimations();
        const auto tab = [&] (bool reverse)
        {
            window.getPeer()->handleKeyPress (juce::KeyPress (
                juce::KeyPress::tabKey, reverse ? juce::ModifierKeys::shiftModifier : 0, 0));
            return juce::Component::getCurrentlyFocusedComponent();
        };
        for (const auto reverse : { false, true })
        {
            main.effectsButton.grabKeyboardFocus();
            expect (main.effectsButton.hasKeyboardFocus (false));
            main.effectsButton.setToggleState (true, juce::sendNotificationSync);
            host.finishAnimations();
            expect (main.effectsDrawerOpen && ! main.effectsButton.isShowing());
            const auto order = main.createKeyboardFocusTraverser()->getAllComponents (&main);
            if (order.size() < 2) { expect (false, "Missing Effects controls"); return; }
            expect (tab (reverse) == (reverse ? order.back() : order.front()), "Enter Effects");
            expect (tab (reverse) == (reverse ? order[order.size() - 2] : order[1]), "Continue in layout order");
            expect (tab (! reverse) == (reverse ? order.back() : order.front()), "Reverse direction");
            expect (tab (! reverse) == (reverse ? order.front() : order.back()), "Wrap at the page boundary");

            main.effectsCloseButton.grabKeyboardFocus();
            main.effectsCloseButton.onClick();
            host.finishAnimations();
            const auto studio = main.createKeyboardFocusTraverser()->getAllComponents (&main);
            expect (! main.effectsDrawerOpen && main.consoleMixer.isShowing());
            expect (! studio.empty() && tab (reverse) == (reverse ? studio.back() : studio.front()), "Return to Studio");
        }
        main.setWorkspaceMode (WorkspaceMode::listening);
        host.finishAnimations();

        beginTest ("A pending playback change leaves the clicked queue occurrence in place until selection dispatch returns");
        main.appliedSkinSession->animations().setReduceMotionEnabled (true);
        main.setQueueOpen (true);
        const auto folder = ProductPaths::applicationDataRoot();
        const auto first = folder.getChildFile ("Queue A.wav");
        const auto second = folder.getChildFile ("Queue B.wav");
        std::unique_ptr<juce::OutputStream> out = first.createOutputStream();
        auto writer = juce::WavAudioFormat().createWriterFor (out, juce::AudioFormatWriterOptions()
            .withNumChannels (2).withSampleRate (48000).withBitsPerSample (16));
        if (! writer) { expect (false); return; }
        juce::AudioBuffer<float> audio (2, 4800);
        audio.clear();
        expect (writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()));
        writer.reset();
        expect (first.copyFileTo (second));
        main.controller.addFiles ({ first, second });
        main.refreshPlaylist();
        if (main.getNumRows() != 2) { expect (false); return; }
        const auto clicked = main.queueEntryAtRow (0)->track.id;
        const auto firstLibraryId = main.queueEntryAtRow (0)->track.libraryId;
        const auto next = main.queueEntryAtRow (1)->track.id;
        expect (main.controller.selectTrack (1));
        main.playlistTable.selectRow (0);
        const auto selected = main.selectedQueueTracks();
        expect (selected.size() == 1 && selected.front().id == clicked && main.removeTrackButton.isEnabled());
        expectEquals (main.removeTrackButton.getTooltip(), I18n::tr ("player.removeSelectedUpcomingTracks"));
        main.updateTransportState();
        expect (main.getNumRows() == 2 && main.queueEntryAtRow (1)->track.id == next && main.queueEntryAtRow (1)->current);
        const auto retained = main.selectedQueueTracks();
        expect (retained.size() == 1 && retained.front().id == clicked && main.removeTrackButton.isEnabled());
        main.returnKeyPressed (0);
        expect (main.controller.getLoadedTrackId() == clicked && ! main.removeTrackButton.isEnabled());

        beginTest ("Opening a long queue reveals the playing occurrence and keeps earlier rows reachable");
        main.setQueueOpen (false);
        std::vector<juce::String> ids (60, firstLibraryId);
        expect (main.controller.playLibraryTracks (ids, 45));
        main.refreshPlaylist();
        main.setQueueOpen (true);
        host.finishAnimations();
        expectEquals (main.getNumRows(), 60);
        const auto row = main.playlistTable.getRowPosition (45, true);
        expect (main.playlistTable.getViewport()->getBounds().contains (row.getCentre()));
        main.returnKeyPressed (0);
        expect (main.getNumRows() == 60 && main.queueEntryAtRow (0)->current);

        beginTest ("Changing the interface language leaves an unfinished playlist rename in the editor");
        main.setQueueOpen (false);
        const auto playlistId = main.controller.createSavedPlaylist ("Original playlist");
        expect (playlistId.isNotEmpty());
        library.selectCollection ("playlist:" + playlistId);
        host.finishAnimations();
        library.beginRename();
        juce::Component::SafePointer<juce::TextEditor> draft;
        for (auto* child : library.collectionsControl().getChildren())
            if (auto* label = dynamic_cast<juce::Label*> (child)) draft = label->getCurrentTextEditor();
        expect (draft != nullptr);
        if (draft != nullptr)
        {
            draft->setText ("Partial name", false);
            draft->setHighlightedRegion ({ 2, 6 });
            draft->grabKeyboardFocus();
            const auto initialLanguage = I18n::currentLanguage();
            main.setInterfaceLanguage (I18n::Language::simplifiedChinese);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            const auto* saved = main.controller.getLibrary().getPlaylist (playlistId);
            expect (saved && saved->name == "Original playlist");
            expect (draft && draft->getText() == "Partial name" && draft->hasKeyboardFocus (false));
            expect (draft && draft->getHighlightedRegion() == juce::Range<int> (2, 6));
            library.finishRename (false);
            main.setInterfaceLanguage (initialLanguage);
        }
        window.removeChildComponent (&main);
    }

    void checkSourceLayout (const juce::Component& panel)
    {
        std::vector<juce::Rectangle<int>> controls;
        for (auto* child : panel.getChildren())
        {
            if (! child->isVisible()) continue;
            const auto rect = child->getBounds();
            expect (! rect.isEmpty() && panel.getLocalBounds().contains (rect), child->getTitle());
            for (const auto other : controls)
                expect (! rect.intersects (other), child->getTitle() + " " + rect.toString() + " meets " + other.toString());
            controls.push_back (rect);
        }
    }

   #if MOONWAKE_OBJECT_AUDIO && MOONWAKE_OOA_HAS_916
    void checkPresentation (MainComponent& main, LibraryAudioBackend& audio, auto wait, auto saveImage)
    {
        using Mode = ObjectAudio::DecodeMode;
        auto& player = main.controller;
        auto associations = std::move (main.videoAssociations);
        main.setSize (1240, 800);
        expect (player.setMonitorMode (MonitorMode::binaural).isEmpty());
        expect (player.setOutputLayout (OutputLayout::nineOneSix).isEmpty());
        const auto movie = juce::File (MOONWAKE_SOURCE_DIR).getChildFile ("Tests/fixtures/ContainerTiming/multitrack.mkv");
        player.addFiles ({ movie });
        if (! player.setPlaying (true)) { expect (false, player.getLastStatusMessage()); return; }
        juce::AudioBuffer<float> pcm (2, 256);
        const auto refresh = [&]
        {
            main.updateTransportState();
            main.refreshConsole();
            if (main.speakerRoom.isVisible()) main.speakerRoom.refreshMeters();
            main.finishPresentationAnimations();
        };
        const auto ready = [&]
        {
            const bool loaded = wait ([&] { return ! player.getViewState().loading; });
            refresh();
            expect (loaded && player.getViewState().remotePlaybackError.isEmpty(), player.getLastStatusMessage());
            return loaded && player.getAudioPresentation().selectedStream >= 0;
        };
        if (! ready()) { expect (false, player.getLastStatusMessage()); return; }
        const auto original = player.getAudioPresentation();
        expect (original.hasObjects && original.selectedStream == 2 && original.tracks.size() == 2);
        const auto loadedId = player.getLoadedTrackId();
       #if JUCE_MAC
        // Consume automatic presentation for this occurrence before attaching the isolated store.
        main.automaticVideoOccurrence = loadedId;
        main.videoAssociations = std::move (associations);
       #endif
        const auto render = [&]
        {
            for (int i = 0; i < 28; ++i)
            {
                audio.render (pcm);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
            }
            refresh();
        };
        const auto find = [&] (auto& self, juce::Component& root, juce::StringRef id) -> juce::Component*
        {
            if (root.getComponentID() == id) return &root;
            for (auto* child : root.getChildren())
                if (auto* match = self (self, *child, id)) return match;
            return nullptr;
        };
        const auto button = [&] (juce::StringRef name)
        {
            return dynamic_cast<juce::Button*> (find (find, main, name));
        };
        const auto click = [&] (const char* id)
        {
            auto* target = button (id);
            if (! target) { expect (false, id); return; }
            const auto centre = main.getLocalArea (target, target->getLocalBounds()).getCentre();
            auto* hit = main.getComponentAt (centre);
            expect (target->isEnabled() && (hit == target || (hit && target->isParentOf (hit))), id);
            target->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (75);
            refresh();
        };
        const auto capture = [&] (juce::String name)
        {
            for (int width : {1040, 1240})
            {
                player.setAppearanceMode (width == 1040 ? AppearanceMode::light : AppearanceMode::dark);
                main.setSize (width, width == 1040 ? 700 : 800);
                main.resized();
                refresh();
                expect (main.getPeer() == nullptr);
                if (main.consoleMixer.showingSource())
                    checkSourceLayout (*main.consoleMixer.findChildWithID ("console.source"));
                saveImage (name + "-" + juce::String (width) + ".png");
            }
        };

        player.getInputVisualiser().setActive (true);
        render();
        const auto positionBeforeNavigation = player.getCurrentPositionSeconds();
        const auto background = player.getSourceEffects();
        click ("console.path.source");
        expect (main.consoleMixer.showingSource());
       #if JUCE_MAC
        const auto key = main.currentVideoKey();
        const auto embedded = main.currentVideoAssociation (key);
        expect (embedded && embedded->embedded && embedded->file == movie);
        expect (button ("source.vinyl")->isVisible() && button ("source.power")->isVisible());
        expect (button ("source.videoWindow")->isVisible() && button ("source.videoFullScreen")->isVisible());
        expect (! button ("source.videoEarlier")->isVisible());
        capture ("source-movie");
        click ("source.videoTiming");
        expect (! button ("source.videoReset")->isEnabled());
        click ("source.videoEarlier");
        const auto changed = main.videoAssociations->find (key);
        expect (changed && changed->file == movie && juce::exactlyEqual (changed->offsetSeconds, .25));
        capture ("source-timing");
        click ("source.videoReset");
        expect (! main.videoAssociations->find (key) && ! main.associatedVideo);
        click ("source.videoTiming");
        expect (! button ("source.videoLater")->isVisible());
       #else
        expect (button ("source.vinyl")->isVisible() && button ("source.power")->isVisible());
       #endif
        expect (player.getSourceEffects() == background);
        capture ("source");
        click ("source.effectsDisclosure");
        expect (! button ("source.vinyl")->isVisible() && player.getSourceEffects() == background);
        capture ("source-folded");
        click ("source.effectsDisclosure");
        expect (button ("source.vinyl")->isVisible() && player.getSourceEffects() == background);
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), positionBeforeNavigation, .001);
        expect (player.isPlaying() && player.getAudioPresentation() == original);
        expect (player.getSourceMonitor().layout == OutputLayout::fiveZero);
        expect (wait ([&] { return player.getInputVisualiser().snapshot().channelLabels.size() == 5; }));
        player.getInputVisualiser().setActive (false);
        click ("console.path.input");
        expect (button ("console.path.input")->getToggleState());
        capture ("input");
        expect (find (find, main, "source.L") && ! find (find, main, "source.LFE"));
        const auto bed = player.getObjectScene().bed;
        expect (bed && bed->size() == 2);
        expect (button ("input.objects") && ! button ("input.objects")->isEnabled());
        click ("input.bed");
        if (bed)
            for (const auto& plane : *bed)
            {
                const auto id = "bed." + juce::AudioChannelSet::getAbbreviatedChannelTypeName (plane.speaker);
                const auto* value = dynamic_cast<juce::Label*> (find (find, main, id));
                if (! value) { expect (false, id); continue; }
                expectWithinAbsoluteError (value->getText().getFloatValue(), juce::Decibels::gainToDecibels (plane.peak), .06f);
            }
        capture ("bed");
        click ("console.path.source");
        const auto time = player.getCurrentPositionSeconds();
        click ("source.channels");
        if (! ready()) return;
        expect (player.isPlaying() && ! player.hasObjectPresentation() && player.getAudioPresentation().hasObjects);
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), time, .01);
        render();
        expect (player.getSourceMonitor().layout == OutputLayout::fiveZero);
        expect (! player.getObjectScene().available);
        expect (player.seekToSeconds (1.1) && ready());
        expect (player.getAudioPresentation().selection.mode == Mode::channels && ! player.hasObjectPresentation());
        click ("source.objects");
        expect (ready() && player.hasObjectPresentation() && player.isPlaying());
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), 1.1, .01);
        render();
        expect (player.setPlaying (false));
        const auto pausedAt = player.getCurrentPositionSeconds();
        const auto select = [&] (int index)
        {
            auto menu = main.consoleMixer.audioTrackMenu();
            juce::PopupMenu::MenuItemIterator it (menu);
            while (it.next())
                if (--index == 0 && it.getItem().action)
                {
                    it.getItem().action();
                    return ready();
                }
            return false;
        };
        expect (select (1));
        expect (! player.isPlaying() && ! player.hasObjectPresentation() && player.getLoadedTrackId() == loadedId);
        expectWithinAbsoluteError (player.getCurrentPositionSeconds(), pausedAt, .01);
        expect (player.getAudioPresentation().selectedStream == 1 && player.getViewState().selectedTrackChannelCount == 2);
        expect (player.setAudioPresentation ({ 1, Mode::objects }).failed());
        expect (player.setAudioPresentation ({ 77, Mode::automatic }).failed());
        expect (player.seekToSeconds (1.5) && ready() && player.getAudioPresentation().selectedStream == 1);
        expect (player.setPlaying (true));
        render();
        expect (player.getSourceMonitor().layout == OutputLayout::stereo);
        expect (! button ("source.auto")->isVisible() && ! button ("source.channels")->isVisible()
                && ! button ("source.objects")->isVisible());
        capture ("commentary");
        click ("console.path.mixer");
        expect (main.consoleMixer.showingMixer());
        click ("console.path.spatial");
        expect (main.speakerRoom.controlsOpen() && main.speakerRoom.isVisible());
        const auto before = player.getSpatialSettings();
        beginTest ("Expanded Spatial keeps the headphone route, layout and Upmix reachable on two outputs");
        const auto choose = [&] (juce::ComboBox& box, int id, auto applied)
        {
            expect (box.indexOfItemId (id) >= 0 && box.isItemEnabled (id));
            box.setSelectedId (id, juce::sendNotificationSync);
            expect (wait ([&] { return !player.getViewState().loading && applied(); }), player.getLastStatusMessage());
            refresh();
        };
        choose (main.outputLayoutBox, static_cast<int> (OutputLayout::stereo) + 1,
                [&] { return player.getOutputLayout() == OutputLayout::stereo; });
        choose (main.monitoringBox, static_cast<int> (MonitorMode::speakers) + 1,
                [&] { return player.getMonitorMode() == MonitorMode::speakers; });
        click ("master.panner");
        expect (! main.speakerRoom.controlsOpen());
        for (auto* choice : { &main.outputLayoutBox, &main.monitoringBox })
        {
            const auto bounds = main.getLocalArea (choice, choice->getLocalBounds());
            auto* hit = main.getComponentAt (bounds.getCentre());
            expect ((hit == choice || choice->isParentOf (hit)) && choice->isEnabled(),
                    "Layout and monitoring must be operable above expanded Spatial");
        }
        expect (player.getViewState().availableOutputChannels == 2 && ! button ("spatial.upmix")->isEnabled());
        const auto multichannelId = static_cast<int> (OutputLayout::nineOneSix) + 1;
        expect (main.outputLayoutBox.indexOfItemId (multichannelId) < 0);
        capture ("stereo-direct");
        choose (main.monitoringBox, static_cast<int> (MonitorMode::binaural) + 1,
                [&] { return player.getMonitorMode() == MonitorMode::binaural; });
        choose (main.outputLayoutBox, multichannelId,
                [&] { return player.getOutputLayout() == OutputLayout::nineOneSix; });
        expect (! main.speakerRoom.controlsOpen() && player.isPlaying());
        expect (main.speakerRoom.keyPressed (juce::KeyPress ('7')) && main.speakerRoom.controlsOpen());
        refresh();
        auto* profile = button ("spatial.hrtf");
        expect (profile && profile->isVisible() && profile->isEnabled()
                && main.getComponentAt (main.getLocalArea (profile, profile->getLocalBounds()).getCentre()) == profile);
        capture ("hrtf-monitor");
        click ("spatial.tab.spatial");
        click ("spatial.upmix");
        expect (player.getSpatialSettings().upmix);
        render();
        const auto channels = toAudioChannelSet (OutputLayout::nineOneSix);
        const auto peak = [&] (juce::AudioChannelSet::ChannelType role)
        {
            return player.getOutputMeterReadings().samplePeak[static_cast<size_t> (channels.getChannelIndexForType (role))];
        };
        expect (peak (juce::AudioChannelSet::topRearLeft) > 0.f || peak (juce::AudioChannelSet::centre) > 0.f);
        expect (player.getSourceMonitor().layout == OutputLayout::stereo);
        const auto adjust = [&] (const char* id, double percent)
        {
            auto* knob = dynamic_cast<ConsoleKnob*> (find (find, main, id));
            auto* dial = knob ? dynamic_cast<juce::Slider*> (knob->getChildComponent (0)) : nullptr;
            if (! dial || ! knob->isVisible()) { expect (false, id); return; }
            const auto centre = main.getLocalArea (dial, dial->getLocalBounds()).getCentre();
            expect (main.getComponentAt (centre) == dial, id);
            dial->setValue (percent, juce::sendNotificationSync);
        };
        adjust ("spatial.upmix.amount", 78.);
        adjust ("spatial.upmix.center", 64.);
        adjust ("spatial.upmix.ambience", 43.);
        adjust ("spatial.upmix.surround", 86.);
        adjust ("spatial.upmix.height", 55.);
        render();
        const auto tuned = player.getSpatialSettings();
        expectWithinAbsoluteError (tuned.upmixAmount, .78f, .001f);
        expectWithinAbsoluteError (tuned.upmixCenter, .64f, .001f);
        expectWithinAbsoluteError (tuned.upmixAmbience, .43f, .001f);
        expectWithinAbsoluteError (tuned.upmixSurround, .86f, .001f);
        expectWithinAbsoluteError (tuned.upmixHeight, .55f, .001f);
        click ("master.panner");
        capture ("upmix-wide");
        if (auto* stage = signalStage (main.consoleViews, "source"))
        {
            stage->setState (juce::Button::buttonOver);
            saveImage ("source-hover.png");
            stage->setState (juce::Button::buttonNormal);
        }
        click ("master.panner");
        expect (main.speakerRoom.controlsOpen());
        capture ("upmix");
        auto* levels = button ("spatial.masterMix");
        if (! levels) { expect (false, "Missing Master disclosure"); return; }
        expect (! levels->getToggleState());
        click ("spatial.masterMix");
        expect (levels->getToggleState() && player.getSpatialSettings() == tuned);
        capture ("expanded");
        click ("spatial.masterMix");
        expect (! levels->getToggleState() && player.getSpatialSettings() == tuned);
        click ("spatial.direct");
        expect (! player.getSpatialSettings().upmix);
        player.setSpatialSettings (before);
        expect (select (2) && player.isPlaying() && player.hasObjectPresentation());
        render();
        expect (player.getSourceMonitor().layout == OutputLayout::fiveZero);
        expect (button ("spatial.upmix")->isVisible() && ! button ("spatial.upmix")->isEnabled());
        for (const auto layout : { OutputLayout::fiveOne, OutputLayout::sevenOne })
        {
            beginTest (toString (layout) + " feeds the original channels and upmixes to a 9.1.6 headphone mix");
            const auto file = ProductPaths::applicationDataRoot().getNonexistentChildFile (toString (layout) + " surround", ".wav");
            const juce::ScopeGuard cleanup {[&] { file.deleteFile(); }};
            // WAVE names the rear pair BL/BR and the side pair SL/SR.
            const auto source = layout == OutputLayout::sevenOne ? juce::AudioChannelSet::fromWaveChannelMask (0x63f)
                                                                 : toAudioChannelSet (layout);
            juce::AudioBuffer<float> signal (source.size(), 48000);
            for (int ch = 0; ch < source.size(); ++ch)
                for (int i = 0; i < signal.getNumSamples(); ++i)
                    signal.setSample (ch, i, .15f * std::sin (juce::MathConstants<float>::twoPi
                        * static_cast<float> (i * (300 + 83 * ch)) / 48000.f));
            std::unique_ptr<juce::OutputStream> out = file.createOutputStream();
            auto writer = juce::WavAudioFormat().createWriterFor (out, juce::AudioFormatWriterOptions()
                .withChannelLayout (source).withSampleRate (48000).withBitsPerSample (24));
            if (! writer || ! writer->writeFromAudioSampleBuffer (signal, 0, signal.getNumSamples()))
            { expect (false, "Cannot author surround PCM"); return; }
            writer.reset();
            player.addFiles ({ file });
            expect (player.selectTrack (player.getPlaylist().size() - 1));
            expect (player.setPlaying (true));
            render();
            expect (player.getSourceMonitor().layout == layout);
            click ("console.path.input");
            expect (! button ("input.channels")->isVisible() && ! button ("input.objects")->isVisible());
            const auto* lfe = find (find, main, "source.LFE");
            const auto* side = find (find, main, layout == OutputLayout::fiveOne ? "source.Ls" : "source.Lss");
            expect (lfe && side && lfe->getX() > side->getX(), "LFE follows the surround group");
            if (layout == OutputLayout::fiveOne) capture ("surround-input");
            click ("console.path.spatial");
            expectWithinAbsoluteError (peak (juce::AudioChannelSet::topSideLeft), 0.f, 1.0e-6f);
            click ("spatial.upmix");
            render();
            expect (player.getSpatialSettings().upmix && player.getSourceMonitor().layout == layout);
            expect (! find (find, main, "spatial.upmix.center")->isVisible() && find (find, main, "spatial.upmix.height")->isVisible());
            expect (peak (juce::AudioChannelSet::topSideLeft) > .001f && peak (juce::AudioChannelSet::topRearRight) > .001f);
            expect (player.getMonitorPeaks()[0] > .001f && player.getMonitorPeaks()[1] > .001f);
            if (layout == OutputLayout::fiveOne)
            {
                capture ("surround-upmix");
                const auto expanded = player.getSpatialSettings();
                click ("spatial.field");
                auto field = player.getSpatialSettings();
                expect (field.fieldActive() && field.upmix);
                field.centre.azimuth = 28.f;
                field.centre.elevation = 12.f;
                player.setSpatialSettings (field);
                render();
                auto* controls = dynamic_cast<SpatialControls*> (find (find, main, "spatial.controls"));
                expect (controls && controls->sourceBed() == OutputLayout::nineOneSix);
                capture ("field-upmix");
                click ("spatial.direct");
                click ("spatial.motion.orbit");
                render();
                expect (player.getSpatialSettings().motion == Spatial::Motion::orbit);
                expect (controls && controls->sourceBed() == layout);
                capture ("field-orbit");
                expect (player.setOutputLayout (layout).isEmpty());
                render();
                expect (player.getSpatialSettings().fieldActive() && ! button ("spatial.upmix")->isEnabled());
                expect (player.getMonitorPeaks()[0] > .001f && player.getMonitorPeaks()[1] > .001f);
                capture ("field-51");
                if (controls)
                {
                    controls->selectSource (2);
                    const Spatial::MotionTarget centreTarget { layout, 2 };
                    expect (button ("spatial.motion.still")->getToggleState());
                    adjust ("spatial.azimuth", -15.);
                    click ("spatial.motion.pendulum");
                    adjust ("spatial.period", 4.);
                    render();
                    const auto edited = player.getSpatialSettings();
                    const auto local = centreTarget.read (edited);
                    expectWithinAbsoluteError (local.centre.azimuth, -15.f, .01f);
                    expectWithinAbsoluteError (local.period, 4.f, .01f);
                    expect (local.motion == Spatial::Motion::pendulum && edited.motion == Spatial::Motion::orbit);
                    expectWithinAbsoluteError (edited.period, field.period, .01f);
                    expect (edited.virtualRooms == expanded.virtualRooms && edited.physical == expanded.physical);
                    capture ("field-source");
                    controls->selectSource (-1);
                    expect (button ("spatial.motion.orbit")->getToggleState());
                    controls->selectSource (2);
                    expect (button ("spatial.motion.pendulum")->getToggleState());
                    click ("spatial.reset");
                    expect (player.getSpatialSettings().field (layout) == expanded.field (layout));
                    expect (player.getSpatialSettings().motion == Spatial::Motion::orbit);

                    beginTest ("Entire field resets all channel overrides in the active layout only");
                    auto layered = edited;
                    layered.offsetX = .4f;
                    layered.offsetY = -.2f;
                    layered.offsetZ = .3f;
                    layered.rotation = 26.f;
                    auto still = local;
                    still.motion = Spatial::Motion::still;
                    still.centre.azimuth = 46.f;
                    layered.field (layout).set (0, still);
                    layered.field (OutputLayout::nineOneSix).set (1, local);
                    player.setSpatialSettings (layered);
                    render();
                    controls->selectSource (-1);
                    const auto beforeReset = player.getSpatialSettings();
                    expect (beforeReset.field (layout).find (0) && beforeReset.field (layout).find (2)
                            && ! beforeReset.field (OutputLayout::nineOneSix).empty());
                    click ("spatial.reset");
                    render();
                    const auto reset = player.getSpatialSettings();
                    expect (reset.fieldActive() && reset.field (layout).empty());
                    expect (reset.motion == Spatial::Motion::still && Spatial::FieldTransform (reset, 7.).identity());
                    expect (reset.field (OutputLayout::nineOneSix) == beforeReset.field (OutputLayout::nineOneSix));
                    expect (reset.virtualRooms == beforeReset.virtualRooms && reset.physical == beforeReset.physical);
                    expect (controls->fieldSelection() == -1 && button ("spatial.motion.still")->getToggleState());
                }
                expect (player.setOutputLayout (OutputLayout::nineOneSix).isEmpty());
                player.setSpatialSettings (expanded);
                refresh();
            }
            click ("spatial.direct");
            render();
            expect (! player.getSpatialSettings().upmix);
        }
    }

    void checkObjectSeek (MainComponent& main, LibraryAudioBackend& audio, auto wait, auto saveImage)
    {
        auto& player = main.controller;
        auto& room = main.speakerRoom;
        main.setSize (1240, 800);
        expect (player.setMonitorMode (MonitorMode::binaural).isEmpty());
        expect (player.setOutputLayout (OutputLayout::nineOneSix).isEmpty());
        const auto movie = ProductPaths::applicationDataRoot().getNonexistentChildFile ("Moving objects", ".ec3");
        const juce::ScopeGuard clearMovie {[&] { movie.deleteFile(); }};
        const auto programme = ObjectAudioFixture::movingProgramme();
        juce::MemoryOutputStream moving;
        for (int repeat = 0; repeat < 8; ++repeat) moving.write (programme.getData(), programme.getSize());
        expect (movie.replaceWithData (moving.getData(), moving.getDataSize()));
        player.addFiles ({ movie });
        expect (player.selectTrack (player.getPlaylist().size() - 1));
        expect (player.setPlaying (true));
        juce::AudioBuffer<float> frame (2, 256);
        const auto update = [&]
        {
            main.updateTransportState();
            room.refreshMeters();
        };
        const auto ready = [&]
        {
            if (player.getViewState().loading) return false;
            audio.render (frame);
            update();
            auto scene = player.getObjectScene();
            return scene.editable && scene.points.size() == 2;
        };
        if (! wait (ready)) { expect (false, player.getLastStatusMessage()); return; }
        auto* input = signalStage (main.consoleViews, "input");
        if (! input) { expect (false); return; }
        input->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (80);
        main.finishPresentationAnimations();
        main.updateTransportState();
        const auto findBank = [&] (auto& self, juce::Component& root) -> juce::Component*
        {
            if (auto* bank = root.findChildWithID ("console.inputs")) return bank;
            for (auto* child : root.getChildren())
                if (auto* bank = self (self, *child)) return bank;
            return nullptr;
        };
        auto* bank = findBank (findBank, main.consoleMixer);
        auto* objects = bank ? dynamic_cast<juce::Button*> (bank->findChildWithID ("input.objects")) : nullptr;
        if (! objects || ! objects->isEnabled()) { expect (false, "Missing dynamic object meters"); return; }
        objects->triggerClick();
        expect (wait ([&] { return bank->findChildWithID ("object.1") && bank->findChildWithID ("object.2"); }));
        main.finishPresentationAnimations();
        for (const auto& point : player.getObjectScene().points)
        {
            const auto prefix = "object." + juce::String (point.ordinal + 1);
            for (const auto& [axis, coordinate] : { std::pair { ".x", point.x }, { ".y", point.y }, { ".z", point.z } })
            {
                auto* number = dynamic_cast<juce::Label*> (bank->findChildWithID (prefix + axis));
                if (! number) { expect (false, prefix + axis); continue; }
                expectWithinAbsoluteError (number->getText().getFloatValue(), coordinate, .00051f);
            }
        }
        saveImage ("input-objects.png");
        auto* spatial = signalStage (main.consoleViews, "spatial");
        if (! spatial) { expect (false); return; }
        spatial->triggerClick();
        expect (wait ([&] { return room.isVisible(); }));
        main.finishPresentationAnimations();
        update();
        expect (room.keyPressed (juce::KeyPress ('2')) && room.objects.getToggleState());
        auto* viewport = dynamic_cast<juce::Viewport*> (room.findChildWithID ("spatial.viewport"));
        auto* panel = viewport && viewport->getViewedComponent() ? viewport->getViewedComponent()->findChildWithID ("spatial.object") : nullptr;
        auto* rows = panel ? dynamic_cast<juce::ListBox*> (panel->findChildWithID ("spatial.object.list")) : nullptr;
        if (! rows || rows->getListBoxModel()->getNumRows() != 2 || ! panel->isVisible()) { expect (false, "Missing JOC rows"); return; }
        expectEquals (rows->getSelectedRow(), 0);
        const auto scene = player.getObjectScene();
        const auto event = [&] (juce::Point<float> cursor)
        {
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), cursor,
                juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, &room, &room, now, cursor, now, 1, false);
        };
        room.createComponentSnapshot (room.getLocalBounds());
        auto* inspector = dynamic_cast<ObjectInspector*> (panel);
        if (! inspector || ! room.room) { expect (false, "Object map not ready"); return; }
        const auto& secondPoint = scene.points.back();
        const auto pointEvent = event (room.room->project (SpatialRoom::objectPosition (secondPoint.x, secondPoint.y, secondPoint.z)));
        room.mouseMove (pointEvent);
        expect (inspector->highlightedObject() == secondPoint.id && rows->getSelectedRow() == 0);
        room.mouseDown (pointEvent);
        room.mouseUp (pointEvent);
        expectEquals (rows->getSelectedRow(), 1);
        room.mouseExit (pointEvent);
        expect (! inspector->highlightedObject());
        rows->selectRow (0);
        rows->selectRow (1);
        const auto firstId = scene.points.front().id;
        const auto id = scene.points.back().id;
        auto* first = rows->getComponentForRowNumber (0);
        auto* second = rows->getComponentForRowNumber (1);
        if (! first || ! second) { expect (false, "Missing row controls"); return; }
        const auto hit = [&] (juce::Component& target)
        {
            auto* part = main.getComponentAt (main.getLocalArea (&target, target.getLocalBounds()).getCentre());
            return part == &target || (part && target.isParentOf (part));
        };
        const auto click = [&] (juce::Component& owner, const char* key)
        {
            auto* button = dynamic_cast<juce::Button*> (owner.findChildWithID (key));
            expect (button && button->isVisible() && button->isEnabled() && hit (*button), key);
            if (button) button->triggerClick();
        };
        click (*first, "spatial.object.mute");
        auto* trim = second->findChildWithID ("spatial.object.trim");
        auto* dial = trim ? dynamic_cast<juce::Slider*> (trim->getChildComponent (0)) : nullptr;
        if (! dial || ! hit (*dial)) { expect (false, "Missing inline trim"); return; }
        dial->setValue (-3.5, juce::sendNotificationSync);
        const auto held = [&]
        {
            const auto mix = player.getObjectMix();
            const auto* selected = mix.find (id);
            const auto* other = mix.find (firstId);
            return other && other->muted && ! other->solo && juce::exactlyEqual (other->gainDb, 0.f)
                && selected && selected->solo && ! selected->muted && selected->position.has_value()
                && juce::approximatelyEqual (selected->gainDb, -3.5f);
        };
        click (*second, "spatial.object.solo");
        click (*panel, "spatial.object.fixed");
        if (! wait (held)) { expect (false, "List edits must target the second source"); return; }
        update();
        const auto position = *player.getObjectMix().find (id)->position;
        const auto checkSelection = [&]
        {
            update();
            expect (room.objects.getToggleState() && room.objectList.getToggleState() && panel->isVisible());
            expectEquals (rows->getSelectedRow(), 1);
            expect (held(), player.getLastStatusMessage());
        };
        const auto snapshot = [&] (const char* name, AppearanceMode theme, int width, int height)
        {
            player.setAppearanceMode (theme);
            main.setSize (width, height);
            update();
            main.resized();
            main.finishPresentationAnimations();
            expect (main.getPeer() == nullptr);
            expect (rows->getHeight() >= 2 * rows->getRowHeight());
            saveImage (name);
        };
        snapshot ("objects-before.png", AppearanceMode::dark, 1240, 800);
        const double target = player.getLengthInSeconds() * .32;
        expect (player.seekToSeconds (2.75));
        checkSelection();
        expect (player.seekToRatio (.32));
        checkSelection();
        if (! wait (ready)) { expect (false, player.getLastStatusMessage()); return; }
        checkSelection();
        expectWithinAbsoluteError (player.getObjectScene().positionSeconds, target, .05);
        const auto restored = player.getObjectMix();
        if (const auto* e = restored.find (id); e && e->position)
            expect (juce::approximatelyEqual (e->position->x, position.x)
                 && juce::approximatelyEqual (e->position->y, position.y)
                 && juce::approximatelyEqual (e->position->z, position.z));
        snapshot ("objects-after.png", AppearanceMode::dark, 1240, 800);
        expect (room.keyPressed (juce::KeyPress ('3')) && room.combined.getToggleState());
        expect (player.seekToSeconds (.16));
        update();
        expect (room.combined.getToggleState() && panel->isVisible());
        expect (wait (ready), player.getLastStatusMessage());
        expect (room.combined.getToggleState() && panel->isVisible() && rows->getSelectedRow() == 1 && held());
        snapshot ("combined-after.png", AppearanceMode::light, 1040, 700);
        room.createComponentSnapshot (room.getLocalBounds());
        if (room.room)
        {
            const auto area = room.room->fieldBounds();
            std::optional<juce::Point<float>> cabinet;
            for (int y = area.getY(); y < area.getBottom() && ! cabinet; y += 4)
                for (int x = area.getX(); x < area.getRight(); x += 4)
                {
                    const auto cursor = juce::Point<int> (x, y).toFloat();
                    if (room.speakerAt (cursor) < 0 || room.objectAt (cursor)) continue;
                    cabinet = cursor;
                    break;
                }
            if (cabinet)
            {
                const int channel = room.speakerAt (*cabinet);
                room.mouseDown (event (*cabinet));
                room.mouseUp (event (*cabinet));
                auto* setup = viewport->getViewedComponent()->findChildWithID ("spatial.setup");
                auto* selected = setup ? dynamic_cast<juce::Button*> (setup->findChildWithID (
                    "spatial.setup.speaker." + juce::String (channel))) : nullptr;
                expect (setup && setup->isVisible() && selected && selected->getToggleState() && ! panel->isVisible());
                expect (room.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)) && panel->isVisible());
                expect (room.combined.getToggleState() && rows->getSelectedRow() == 1 && held());
            }
            else expect (false, "No selectable speaker in combined mode");
        }
       #if MOONWAKE_OOA_HAS_716_914
        beginTest ("JOC mix changes preserve the selected object and its edits through headphone monitoring");
        for (const auto layout : { OutputLayout::nineOneFour, OutputLayout::sevenOneSix })
        {
            const auto choice = static_cast<int> (layout) + 1;
            main.outputLayoutBox.setSelectedId (choice, juce::sendNotificationSync);
            if (! wait ([&] { return player.getOutputLayout() == layout; }))
            { expect (false, player.getLastStatusMessage()); return; }
            // No audio has been pulled for the new speaker set. A held peak
            // would relabel the previous wide pair as top sides or vice versa.
            const auto peaks = player.getViewState().outputPeakLevels;
            expectEquals (*std::max_element (peaks.begin(), peaks.end()), 0.f, toString (layout));
            if (! wait (ready)) { expect (false, player.getLastStatusMessage()); return; }
            expect (player.getDeviceOutputLayout() == OutputLayout::stereo && player.isPlaying());
            expectEquals (main.outputLayoutBox.getSelectedId(), choice);
            expect (room.combined.getToggleState() && panel->isVisible() && rows->getSelectedRow() == 1 && held());
            snapshot (layout == OutputLayout::nineOneFour ? "joc-914.png" : "joc-716.png", AppearanceMode::dark, 1240, 800);
        }
       #endif
        expect (room.keyPressed (juce::KeyPress ('1')) && room.speakers.getToggleState());
        expect (player.seekToSeconds (.75));
        update();
        expect (room.speakers.getToggleState() && ! panel->isVisible());
        expect (wait (ready), player.getLastStatusMessage());
        expect (room.speakers.getToggleState() && ! panel->isVisible() && held());
    }
   #endif
};
static ConsoleMixerTests consoleMixerTests;
static ConsoleMixerTests toolbarTests (ConsoleMixerTests::Case::toolbar);
static ConsoleMixerTests eqWindowTests (ConsoleMixerTests::Case::eqWindow);
static ConsoleMixerTests vuLayoutTests (ConsoleMixerTests::Case::vu);
static ConsoleMixerTests navigationTests (ConsoleMixerTests::Case::navigation);
static ConsoleMixerTests mixPlacementTests (ConsoleMixerTests::Case::mixPlacement);
#if MOONWAKE_OBJECT_AUDIO && MOONWAKE_OOA_HAS_916
static ConsoleMixerTests audioPresentationTests (ConsoleMixerTests::Case::presentation);
static ConsoleMixerTests spatialObjectSeekTests (ConsoleMixerTests::Case::objectSeek);
#endif
