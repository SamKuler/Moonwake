#include "ui/HelpTopics.h"
#include "i18n/TranslationManager.h"
#include "app/ProductPaths.h"
#include "fixtures/TestProfile.h"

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
        const auto original = I18n::currentLanguage();
        const juce::ScopeGuard restoreLanguage { [original] { I18n::setLanguage (original); } };
        I18n::setLanguage (I18n::Language::english);

        beginTest ("Clearing the query restores reading order and unique menu destinations");
        const auto all = search ({});
        expect (! all.empty() && all.front()->id == Id::gettingStarted);
        expect (search (" \t \n ") == all);
        for (const auto id : { Id::gettingStarted, Id::shortcuts, Id::support })
            expect (std::count_if (all.begin(), all.end(), [id] (const Topic* item) { return item->id == id; }) == 1);

        beginTest ("Terms can match the group, a synonym and instructions in any order");
        const auto plugins = search ("  TROUBLESHOOTING\tplugins \n VST3 ");
        expect (plugins.size() == 1 && plugins.front()->id == Id::plugins);
        expect (search ("vst3 troubleshooting plugins") == plugins);
        expect (search ("vst3 troubleshooting lyrics").empty());

        beginTest ("Title matches precede incidental references without changing the catalogue");
        expect (std::none_of (all.begin(), all.end(), [] (const Topic* item)
        {
            return item->id == Id::licences || item->id == Id::privacy;
        }));
        const auto matches = search ("audio");
        expect (matches.size() >= 2 && matches.front()->id == Id::audioSetup);
        expect (! matches.empty() && std::find (all.begin(), all.end(), matches.front()) != all.end());
        expect (search ({}) == all);

        beginTest ("Switching language keeps borrowed topics alive and ranks translated titles first");
        const auto* englishPolicy = &privacyPolicy();
        I18n::setLanguage (I18n::Language::simplifiedChinese);
        const auto chinese = search ({});
        const auto audio = search (juce::String::fromUTF8 ("音频设置"));
        expect (! audio.empty() && audio.front()->id == Id::audioSetup);
        const auto vst = search (juce::String::fromUTF8 ("故障排查 vst3"));
        expect (vst.size() == 1 && vst.front()->id == Id::plugins);
        expectEquals (privacyPolicy().title, juce::String::fromUTF8 ("隐私政策"));
        expectEquals (englishPolicy->title, juce::String ("Privacy Policy"));
        expect (all.size() == chinese.size());
        for (size_t i = 0; i < std::min (all.size(), chinese.size()); ++i)
        {
            expect (all[i]->id == chinese[i]->id);
            expect (all[i]->title != chinese[i]->title && all[i]->body != chinese[i]->body);
        }
        I18n::setLanguage (I18n::Language::english);
        expect (search ({}) == all && &privacyPolicy() == englishPolicy);
        expect (! chinese.empty() && chinese.front()->title == juce::String::fromUTF8 ("概览"));
        I18n::setLanguage (I18n::Language::simplifiedChinese);
        expect (search ({}) == chinese);
        I18n::setLanguage (I18n::Language::english);

        beginTest ("All guide languages retain stable borrowed topics, localised search and policy text");
        for (const auto& option : I18n::languageOptions)
        {
            if (option.id == I18n::Language::system) continue;
            I18n::setLanguage (option.id);
            const auto translated = search ({});
            expect (translated.size() == all.size(), option.code);
            const auto* policy = &privacyPolicy();
            expectEquals (policy->title, I18n::tr ("help.guide.privacy.title"));
            expect (policy->body.startsWith (I18n::tr ("help.guide.privacy.local")));
            const auto heading = I18n::tr ("help.guide.audioSetup.title");
            const auto found = search (heading);
            expect (! found.empty() && found.front()->id == Id::audioSetup, heading);
            for (size_t i = 0; i < std::min (all.size(), translated.size()); ++i)
            {
                expect (all[i]->id == translated[i]->id);
                if (option.id != I18n::Language::english)
                    expect (all[i]->body != translated[i]->body, translated[i]->title);
            }
            I18n::setLanguage (I18n::Language::english);
            expect (search ({}) == all && &privacyPolicy() == englishPolicy);
            I18n::setLanguage (option.id);
            expect (search ({}) == translated && &privacyPolicy() == policy);
        }
        I18n::setLanguage (I18n::Language::english);

        beginTest ("Reader selects the attribution material and deduplicates only identical notices within a component");
        auto isolated = ProductPaths::isolatedProfile();
        const auto root = ProductPaths::applicationDataRoot();
        const auto write = [&] (const juce::String& path, const juce::String& contents)
        {
            auto file = root.getChildFile (path);
            expect (file.getParentDirectory().createDirectory().wasOk() && file.replaceWithText (contents));
        };
        write ("object-audio/BUILDING.md", "Build instructions");
        write ("object-audio/adm/boost/README.md", "Developer manual");
        expect (licenceCatalogue (root).empty());
        write ("object-audio/adm/boost/LICENSE_1_0.txt", "Grant A");
        write ("object-audio/libear/boost/LICENSE_1_0.txt", "Grant A");
        write ("object-audio/oar/pffft/LICENSE-header.h", "/* Grant A */\n\n/* Implementation notes */\n#ifndef HEADER\n");
        write ("juce-dependencies/modules/juce_graphics/image_formats/jpglib/README",
               "Contents\nLEGAL ISSUES   Licence\n\nLEGAL ISSUES\n============\n\nGrant J\n\nREFERENCES\n==========\nAPI");
        const auto components = licenceCatalogue (root);
        const auto boost = search ("boost", components);
        const auto header = search ("pffft", components);
        const auto jpeg = search ("JPEG", components);
        if (boost.size() != 1 || header.size() != 1 || jpeg.size() != 1) { expect (false); return; }
        expect (boost.front()->documents.size() == 2);
        expectEquals (licenceText (*boost.front()), juce::String ("Grant A"));
        expectEquals (licenceText (*header.front()), juce::String ("Grant A"));
        expectEquals (licenceText (*jpeg.front()), juce::String ("This software is based in part on the work of the Independent JPEG Group.\n\nGrant J"));
        beginTest ("Translated licence descriptions preserve the original attribution text");
        I18n::setLanguage (I18n::Language::simplifiedChinese);
        const auto localComponents = licenceCatalogue (root);
        const auto localBoost = search (juce::String::fromUTF8 ("boost 元数据"), localComponents);
        expect (localBoost.size() == 1 && localBoost.front()->title == "Boost");
        if (! localBoost.empty()) expectEquals (licenceText (*localBoost.front()), juce::String ("Grant A"));
        I18n::setLanguage (I18n::Language::english);

        write ("object-audio/libear/boost/LICENSE_1_0.txt", "Grant B");
        expectEquals (licenceText (*boost.front()), juce::String ("Grant A\n\nGrant B"));

        beginTest ("SPDX templates contribute terms alongside their component's attribution");
        write ("object-audio/qmf-kissfft/COPYING", "Copyright (c) 2026 Example");
        write ("object-audio/qmf-kissfft/BSD-3-Clause",
               "Valid-License-Identifier: BSD-3-Clause\nUsage-Guide:\n  Use this tag\nLicense-Text:\n\n"
               "Copyright (c) <year> <owner> . All rights reserved.\n\nGrant C");
        const auto catalogue = licenceCatalogue (root);
        const auto fft = search ("kiss fft", catalogue);
        if (fft.size() != 1) { expect (false); return; }
        expectEquals (licenceText (*fft.front()), juce::String ("Copyright (c) 2026 Example\n\nBSD-3-Clause\n\nGrant C"));
    }
};

static HelpTopicsTests tests;
}
