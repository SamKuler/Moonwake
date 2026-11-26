#include "app/SystemNowPlayingService.h"
#include "ui/CurrentArtwork.h"

namespace
{
class SystemNowPlayingProjectionTests final : public juce::UnitTest
{
public:
    SystemNowPlayingProjectionTests() : UnitTest ("SystemNowPlayingProjection", "media") {}
    void runTest() override
    {
        const auto event = [] (const juce::var& payload, bool diff)
        {
            auto* envelope = new juce::DynamicObject();
            envelope->setProperty ("type", "data");
            envelope->setProperty ("diff", diff);
            envelope->setProperty ("payload", payload);
            return juce::JSON::toString (juce::var (envelope), true);
        };
        juce::Image image (juce::Image::RGB, 16, 8, true);
        image.clear (image.getBounds(), juce::Colours::red);
        juce::MemoryOutputStream bytes;
        const bool encoded = juce::PNGImageFormat().writeImageToStream (image, bytes);
        for (const auto* key : { "uniqueIdentifier", "contentItemIdentifier" })
        {
            beginTest ("Sparse title corrections reuse the current cover with " + juce::String (key));
            expect (encoded);
            if (! encoded) return;
            SystemNowPlayingProjection projection;
            auto payload = juce::JSON::parse (R"({"bundleIdentifier":"player.a","title":"Working title"})");
            payload.getDynamicObject()->setProperty (key, "one");
            payload.getDynamicObject()->setProperty ("artworkData", juce::Base64::toBase64 (bytes.getData(), bytes.getDataSize()));
            const auto initial = projection.apply (event (payload, false));
            expect (initial && initial->artwork.isValid());
            if (! initial) continue;
            const auto corrected = projection.apply (event (juce::JSON::parse (R"({"title":"Final title"})"), true));
            expect (corrected && corrected->identity == initial->identity && corrected->artwork == initial->artwork);
            if (! corrected) continue;
            CurrentArtwork artwork ([] (const auto&, bool&) { return juce::Image {}; });
            juce::Image blur;
            juce::String title;
            artwork.onChange = [&] (const auto&, const auto& name, const PreparedArtwork& result) { title = name; blur = result.ambience; };
            artwork.setImage (initial->identity, initial->title, initial->artwork);
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000;
            while (blur.isNull() && juce::Time::getMillisecondCounterHiRes() < deadline)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            const auto prepared = blur;
            artwork.setImage (corrected->identity, corrected->title, corrected->artwork);
            expect (blur.isValid() && blur == prepared && title == "Final title");

            auto changed = juce::JSON::parse ("{}");
            changed.getDynamicObject()->setProperty (key, "two");
            const auto replacement = projection.apply (event (changed, true));
            expect (replacement && replacement->identity != corrected->identity && replacement->artwork.isNull());
            const auto late = projection.apply (event (payload, true));
            expect (late && late->artwork.isValid());
            const auto cleared = projection.apply (event (juce::JSON::parse (R"({"artworkData":null})"), true));
            expect (cleared && cleared->artwork.isNull());
            projection.apply (event (payload, false));
            const auto otherPlayer = projection.apply (event (juce::JSON::parse (R"({"bundleIdentifier":"player.b","title":"Final title"})"), true));
            expect (otherPlayer && otherPlayer->artwork.isNull());
        }
        beginTest ("Metadata-only players invalidate artwork when a different track is reported");
        SystemNowPlayingProjection projection;
        auto initial = juce::JSON::parse (R"({"bundleIdentifier":"player","title":"One","artist":"Artist"})");
        initial.getDynamicObject()->setProperty ("artworkData", juce::Base64::toBase64 (bytes.getData(), bytes.getDataSize()));
        const auto first = projection.apply (event (initial, false));
        const auto transport = projection.apply (event (juce::JSON::parse (R"({"playing":true})"), true));
        expect (first && transport && first->artwork.isValid() && transport->artwork == first->artwork);
        const auto next = projection.apply (event (juce::JSON::parse (R"({"title":"Two"})"), true));
        expect (next && next->artwork.isNull() && next->identity != first->identity);
    }
};
static SystemNowPlayingProjectionTests systemNowPlayingProjectionTests;
}
