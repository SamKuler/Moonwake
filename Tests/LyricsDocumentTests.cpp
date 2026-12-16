#include "lyrics/LyricsDocument.h"
#include <cmath>

class LyricsDocumentTests final : public juce::UnitTest
{
public:
    LyricsDocumentTests() : UnitTest ("LyricsDocument", "lyrics") {}
    void runTest() override
    {
        beginTest ("Multiple timestamps and equal-time translations share a seek target");
        LyricsDocument document;
        expect (parseLyrics (juce::String::fromUTF8 ("[ar:Artist]\n[00:01.2][00:03.250]Hello\n[00:01.200]你好\n[00:05]End"), document).wasOk());
        expectEquals (static_cast<int> (document.lines.size()), 3);
        if (document.lines.size() == 3)
        {
            expectEquals (document.lines[0].text, juce::String::fromUTF8 ("Hello\n你好"));
            expectWithinAbsoluteError (document.lines[0].timeSeconds, 1.2, 0.00001);
            expectWithinAbsoluteError (document.lines[1].timeSeconds, 3.25, 0.00001);
            expectEquals (document.activeLineAt (1.199), -1);
            expectEquals (document.activeLineAt (1.2), 0);
            expectEquals (document.activeLineAt (4.0), 1);
            expectEquals (document.activeLineAt (100.0), 2);
            expectEquals (document.activeLineAt (NAN), -1);
        }

        beginTest ("Separate original, reading and translation streams preserve one synchronized group");
        LyricsBundle multilingual {
            juce::String::fromUTF8 ("[00:01.2]空を見る\n[00:03.000]海へ行く"),
            juce::String::fromUTF8 ("[00:01.200]仰望天空\n[00:03]走向大海"),
            "[00:01.20]sora o miru\n[00:03.000]umi e iku", {}
        };
        expect (parseLyricsBundle (multilingual, document).wasOk());
        expectEquals (static_cast<int> (document.lines.size()), 2);
        if (document.lines.size() == 2)
        {
            expectEquals (document.lines[0].text, juce::String::fromUTF8 ("空を見る"));
            expectEquals (document.lines[0].romanization, juce::String ("sora o miru"));
            expectEquals (document.lines[0].translation, juce::String::fromUTF8 ("仰望天空"));
            expectEquals (document.activeLineAt (2.5), 0);
        }
        beginTest ("Independent offsets merge exact milliseconds and retain unmatched role lines");
        multilingual.tlyric = juce::String::fromUTF8 ("[offset:300]\n[00:01.5]仰望天空\n[00:02.3]无对应原句\n[00:03.3]走向大海");
        multilingual.rlyric = "[offset:-200]\n[00:01.0]sora o miru\n[00:02.8]umi e iku";
        expect (parseLyricsBundle (multilingual, document).wasOk());
        expectEquals (static_cast<int> (document.lines.size()), 3);
        if (document.lines.size() == 3)
        {
            expectEquals (document.lines[0].translation, juce::String::fromUTF8 ("仰望天空"));
            expectEquals (document.lines[0].romanization, juce::String ("sora o miru"));
            expect (document.lines[1].text.isEmpty());
            expectEquals (document.lines[1].translation, juce::String::fromUTF8 ("无对应原句"));
            expectWithinAbsoluteError (document.lines[1].timeSeconds, 2.0, 0.000001);
        }
        beginTest ("Original cue progress follows playback across independent translations, breaks and seeks");
        expect (parseLyricsBundle ({
            "[00:01]First line\n[00:05]\n[00:07]<0,2000>Timed line\n[00:11]Last line",
            "[00:02]Translation\n[00:06]Translation during break", {}, {} }, document).wasOk());
        const auto expectCue = [&] (double position, const juce::String& line, double progress)
        {
            const auto cue = document.originalCueAt (position, 15.0);
            expect (cue.line != nullptr);
            if (cue.line != nullptr) expectEquals (cue.line->text, line);
            expectWithinAbsoluteError (cue.progress.value_or (-1.0), progress, 0.000001);
        };
        expect (document.originalCueAt (0.0, 15.0).line == nullptr);
        expectCue (3.0, "First line", 0.5);
        expect (document.originalCueAt (6.0, 15.0).line == nullptr);
        expectCue (8.0, "Timed line", 0.5);
        expectCue (10.0, "Timed line", 1.0);
        expectCue (13.0, "Last line", 0.5);
        expectCue (1.0, "First line", 0.0);

        beginTest ("Enhanced LRC and LX word timing render readable original sentences");
        expect (parseLyrics ("[00:01.200]<00:01.200>Hello <00:01.700>world<00:02.100>", document).wasOk());
        expectEquals (document.lines.front().text, juce::String ("Hello world"));
        expectEquals (static_cast<int> (document.lines.front().words.size()), 2);
        if (document.lines.front().words.size() == 2)
        {
            const auto& words = document.lines.front().words;
            expect (words[0].characters == juce::Range<int> (0, 6));
            expectWithinAbsoluteError (words[0].startSeconds, 1.2, 0.00001);
            expectWithinAbsoluteError (words[0].endSeconds, 1.7, 0.00001);
            expectWithinAbsoluteError (words[1].endSeconds, 2.1, 0.00001);
        }
        expect (parseLyricsBundle ({ {}, juce::String::fromUTF8 ("[00:01.2]你好世界"), {},
                                    "[00:01.200]<0,500>Hello <500,400>world" }, document).wasOk());
        if (! document.lines.empty())
        {
            expectEquals (document.lines.front().text, juce::String ("Hello world"));
            expectEquals (document.lines.front().translation, juce::String::fromUTF8 ("你好世界"));
        }
        beginTest ("Word ranges survive stream matching, offsets, repeated cues and grouped lines");
        expect (parseLyricsBundle ({ "[offset:200]\n[00:01.200]Hello world", {}, {},
            "[offset:200]\n[00:01.200]<0,500>Hello <500,400>world" }, document).wasOk());
        expectEquals (static_cast<int> (document.lines.front().words.size()), 2);
        if (document.lines.front().words.size() == 2)
        {
            expectWithinAbsoluteError (document.lines.front().words[0].startSeconds, 1.0, 0.00001);
            expectWithinAbsoluteError (document.lines.front().words[1].endSeconds, 1.9, 0.00001);
        }
        expect (parseLyricsBundle ({ "[00:01.2]Different text", {}, {},
            "[00:01.2]<0,500>Hello <500,400>world" }, document).wasOk());
        expect (document.lines.front().words.empty(), "Different recordings cannot share word ranges");
        expect (parseLyrics ("[offset:200]\n[00:01][00:03]<00:01>One <00:01.5>two<00:02>\n[00:01]<00:01>Three<00:02>", document).wasOk());
        expectEquals (static_cast<int> (document.lines.front().words.size()), 3);
        if (document.lines.front().words.size() == 3)
        {
            expect (document.lines.front().words[2].characters == juce::Range<int> (8, 13));
            expectWithinAbsoluteError (document.lines[1].words[0].startSeconds, 2.8, 0.00001);
        }
        expect (parseLyrics ("[00:01]<00:01>One\n[00:03]<00:03>Last", document).wasOk());
        expect (document.lines.front().words.empty() && document.lines.back().words.empty());
        expect (parseLyrics ("[00:01]<00:01>One <00:02>two\n[00:03]<00:03>Last <00:04>word", document).wasOk());
        expectWithinAbsoluteError (document.lines.front().words.back().endSeconds, 3.0, 0.00001);
        expectWithinAbsoluteError (document.lines.back().words.back().endSeconds, 4.0, 0.00001);
        expect (parseLyrics ("[00:01]<00:01>A < B<00:02>", document).wasOk());
        expect (document.lines.front().words.front().characters == juce::Range<int> (0, 5));
        expectWithinAbsoluteError (document.lines.front().words.front().endSeconds, 2.0, 0.00001);

        beginTest ("Untimed auxiliary text stays complete without guessed line alignment");
        expect (parseLyricsBundle ({ "[00:01]One\n[00:03]Two", juce::String::fromUTF8 ("一\n二"), "ichi\nni", {} }, document).wasOk());
        expectEquals (static_cast<int> (document.lines.size()), 2);
        expectEquals (document.plainTranslation, juce::String::fromUTF8 ("一\n二"));
        expectEquals (document.plainRomanization, juce::String ("ichi\nni"));
        expect (parseLyricsBundle ({ "One\nTwo", "[00:01]yi\n[00:03]er", {}, {} }, document).wasOk());
        expect (! document.isSynced());
        expectEquals (document.plainText, juce::String ("One\nTwo"));
        expectEquals (document.plainTranslation, juce::String ("yi\ner"));
        beginTest ("Mixed timed and untimed text stays available for non-seekable appended sections");
        expect (parseLyricsBundle ({ "[00:01]One\nAn untimed bridge", "[00:01]yi\nTranslation note", "[00:01]ichi\nReading note", {} }, document).wasOk());
        expectEquals (document.untimedOriginal, juce::String ("An untimed bridge"));
        expectEquals (document.plainRomanization, juce::String ("Reading note"));
        expectEquals (document.plainTranslation, juce::String ("Translation note"));
        expectEquals (document.lines.front().translation, juce::String ("yi"));
        beginTest ("Empty optional streams preserve valid originals and word-timed fallbacks");
        expect (parseLyricsBundle ({ "[00:01]One", "[00:01]", "[ar:Reading]", {} }, document).wasOk());
        expectEquals (document.lines.front().text, juce::String ("One"));
        expect (parseLyricsBundle ({ "[00:01]", {}, {}, "[00:01]<0,200>One" }, document).wasOk());
        expectEquals (document.lines.front().text, juce::String ("One"));
        expect (parseLyricsBundle ({ "[00:01]", {}, {}, {} }, document).failed());

        beginTest ("Hangul, romanized reading and Chinese translation preserve their roles");
        expect (parseLyricsBundle ({ juce::String::fromUTF8 ("[00:02]안녕하세요"),
                                    juce::String::fromUTF8 ("[00:02.000]你好"), "[00:02.00]annyeonghaseyo", {} }, document).wasOk());
        if (! document.lines.empty())
        {
            expectEquals (document.lines.front().romanization, juce::String ("annyeonghaseyo"));
            expectEquals (document.lines.front().translation, juce::String::fromUTF8 ("你好"));
        }

        beginTest ("File offsets apply globally and BOM and CRLF preserve Unicode");
        expect (parseLyrics (juce::String::charToString (0xfeff)
            + juce::String::fromUTF8 ("[00:02.00]世界\r\n[offset:500]\r\n[00:01.50]First"), document).wasOk());
        if (document.lines.size() == 2)
        {
            expectWithinAbsoluteError (document.lines[0].timeSeconds, 1.0, 0.00001);
            expectWithinAbsoluteError (document.lines[1].timeSeconds, 1.5, 0.00001);
            expectEquals (document.lines[1].text, juce::String::fromUTF8 ("世界"));
        }
        else expect (false, "Offset fixture must contain two timestamped lines");

        beginTest ("Plain lyrics have no synchronized hit target and keep blank verses");
        expect (parseLyrics ("First verse\r\n\r\nSecond verse", document).wasOk());
        expect (! document.isSynced());
        expectEquals (document.plainText, juce::String ("First verse\n\nSecond verse"));
        expectEquals (document.activeLineAt (50), -1);

        beginTest ("Malformed timing does not silently become seekable lyrics");
        expect (parseLyrics ("[00:99.2]Broken\n[12:xx]Wrong", document).failed());
        expect (! document.isSynced());
        expect (parseLyrics ("[00:03Missing closing bracket", document).failed());
        expect (parseLyrics ("[Verse 1]\nA readable verse", document).wasOk());
        expect (parseLyrics ("[00:02]Good\n[00:99]Broken\nA plain bridge", document).wasOk());
        expectEquals (static_cast<int> (document.lines.size()), 1);
        expect (document.plainText.contains ("A plain bridge"));
        expectEquals (document.untimedOriginal, juce::String ("A plain bridge"));
        expect (parseLyrics ("[ar:Artist]\n[ti:Title]", document).failed());
        expect (parseLyrics (" \n\t", document).failed());
        expect (parseLyrics (juce::String::repeatedString ("a", 1024 * 1024 + 1), document).failed());
        expect (! document.isSynced());
    }
};
static LyricsDocumentTests lyricsDocumentTests;
