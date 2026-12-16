#include "app/VideoAssociations.h"

namespace
{
class VideoAssociationsTests final : public juce::UnitTest
{
public:
    VideoAssociationsTests() : UnitTest ("Associated video", "app") {}
    void runTest() override
    {
        beginTest ("Restores per-track media paths and offsets, recovers the previous revision");
        const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile ("build")
            .getNonexistentChildFile ("moonwake-associated-video", {});
        expect (folder.createDirectory().wasOk());
        const auto file = folder.getChildFile ("links.json");
        const auto clip = folder.getChildFile ("movie.mov");
        expect (clip.create().wasOk());
        VideoAssociations writer (file);
        expect (writer.set ("song-a", clip, -1.5).wasOk());
        expect (writer.set ("song-b", clip, 0.25).wasOk());
        VideoAssociations restored (file);
        expect (restored.load().wasOk());
        const auto first = restored.find ("song-a"), second = restored.find ("song-b");
        expect (first && first->file == clip && juce::approximatelyEqual (first->offsetSeconds, -1.5));
        expect (second && juce::approximatelyEqual (second->offsetSeconds, 0.25));
        expect (restored.clear ("song-a").wasOk());
        VideoAssociations removed (file);
        expect (removed.load().wasOk() && ! removed.find ("song-a") && removed.find ("song-b"));
        expect (file.replaceWithText ("truncated"));
        VideoAssociations recovered (file);
        expect (recovered.load().wasOk() && recovered.find ("song-a") && recovered.find ("song-b"));
        expect (recovered.set ("song-b", clip, 2.0).wasOk());
        expect (file.replaceWithText ("truncated"));
        expect (recovered.load().wasOk());
        const auto previous = recovered.find ("song-b");
        expect (previous && juce::approximatelyEqual (previous->offsetSeconds, 0.25));

        beginTest ("Embedded picture follows the movie unless explicitly replaced, including after a timing edit");
        const auto movie = folder.getChildFile ("feature.mkv");
        expect (movie.create().wasOk());
        expect (! recovered.resolve ("feature", {}));
        const auto initial = recovered.resolve ("feature", movie);
        expect (initial && initial->embedded && initial->file == movie && ! recovered.find ("feature"));
        expect (recovered.set ("feature", movie, -0.25).wasOk());
        const auto shifted = recovered.resolve ("feature", movie);
        expect (shifted && shifted->embedded && juce::approximatelyEqual (shifted->offsetSeconds, -0.25));
        expect (recovered.set ("feature", clip, 0).wasOk());
        const auto replacement = recovered.resolve ("feature", movie);
        expect (replacement && ! replacement->embedded && replacement->file == clip);
        expect (recovered.clear ("feature").wasOk());
        const auto automatic = recovered.resolve ("feature", movie);
        expect (automatic && automatic->embedded && automatic->file == movie);

        beginTest ("Video follows the original song across seeks, offsets, drift and media boundaries");
        const auto lead = videoSyncTarget (1, true, 180, -2, 60, 0);
        expect (! lead.playing && ! lead.seek && juce::approximatelyEqual (lead.position, 0.0));
        const auto drift = videoSyncTarget (25, true, 180, 1.5, 60, 26.44);
        expect (drift.playing && ! drift.seek);
        const auto seek = videoSyncTarget (12, false, 180, 1.5, 60, 28);
        expect (! seek.playing && seek.seek && juce::approximatelyEqual (seek.position, 13.5));
        const auto end = videoSyncTarget (80, true, 180, 0, 60, 58);
        expect (! end.playing && end.seek && juce::approximatelyEqual (end.position, 60.0));
        const auto songEnd = videoSyncTarget (12, true, 10, -1, 60, 11);
        expect (! songEnd.playing && songEnd.seek && juce::approximatelyEqual (songEnd.position, 9.0));
        folder.deleteRecursively();
    }
};
static VideoAssociationsTests videoAssociationsTests;
}
