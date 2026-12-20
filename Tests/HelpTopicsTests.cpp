#include "ui/HelpTopics.h"

#include <algorithm>

namespace
{
class HelpTopicsTests final : public juce::UnitTest
{
public:
    HelpTopicsTests() : UnitTest ("HelpTopics", "ui") {}

    void runTest() override
    {
        using namespace HelpTopics;
        beginTest ("Clearing the query restores reading order and unique menu destinations");
        const auto all = search ({});
        expect (! all.empty() && all.front()->id == Id::gettingStarted);
        expect (search (" \t \n ") == all);
        for (const auto id : { Id::gettingStarted, Id::shortcuts, Id::privacy, Id::support, Id::licences })
            expect (std::count_if (all.begin(), all.end(), [id] (const Topic* item) { return item->id == id; }) == 1);

        beginTest ("Terms can match the group, a synonym and instructions in any order");
        const auto plugins = search ("  TROUBLESHOOTING\tplugins \n VST3 ");
        expect (plugins.size() == 1 && plugins.front()->id == Id::plugins);
        expect (search ("vst3 troubleshooting plugins") == plugins);
        expect (search ("vst3 troubleshooting lyrics").empty());

        beginTest ("Title matches precede incidental references without changing the catalogue");
        const auto privacy = search ("privacy");
        expect (privacy.size() >= 2 && privacy.front()->id == Id::privacy);
        expect (! privacy.empty() && std::find (all.begin(), all.end(), privacy.front()) != all.end());
        expect (search ({}) == all);
    }
};

static HelpTopicsTests tests;
}
