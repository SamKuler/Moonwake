#include "app/SystemTrackLyrics.h"
#include "playlist/TrackItem.h"

namespace
{
using namespace SystemTrackLyrics;

#if JUCE_MAC
struct ScriptablePlayer final : Player
{
    juce::String source = "org.example.player";
    juce::String dictionary = R"(<?xml version="1.0"?>
        <!DOCTYPE dictionary SYSTEM "file://localhost/System/Library/DTDs/sdef.dtd">
        <dictionary><suite name="Player" code="play">
          <class name="application" code="capp">
            <property name="current track" code="pTrk" type="track" access="r"/>
          </class>
          <class name="item" code="cobj">
            <property name="name" code="pnam" type="text"/>
            <property name="persistent ID" code="pPIS" type="text" access="r"/>
          </class>
          <class name="track" code="cTrk" inherits="item">
            <property name="artist" code="pArt" type="text"/>
            <property name="lyrics" code="pLyr" type="text"/>
          </class>
        </suite></dictionary>)";
    juce::String currentCode = "pTrk", lyricsCode = "pLyr", artist = "The Group", title = "Song";
    juce::String identity = "A", text = juce::String::fromUTF8 ("第一行\r\n第二行\r第三行");
    Status access = Status::granted, result = Status::found;
    int opens = 0, prompts = 0, preflights = 0, reads = 0, lyricsReads = 0;
    std::function<void()> onLyrics;

    juce::MemoryBlock open (const juce::String& requested) override
    {
        ++opens;
        if (requested != source) return {};
        return {dictionary.toRawUTF8(), dictionary.getNumBytesAsUTF8()};
    }

    Status permission (bool ask) override
    {
        if (ask) ++prompts;
        else ++preflights;
        return access;
    }

    Result get (const juce::String& current, const juce::String& property, int timeout) override
    {
        ++reads;
        if (current != currentCode || timeout < 1 || timeout > 500) return {Status::failed};
        if (property == "pPIS") return {Status::found, identity};
        if (property == "pnam") return {Status::found, title};
        if (property == "pArt") return {Status::found, artist};
        if (property != lyricsCode) return {Status::failed};
        ++lyricsReads;
        if (onLyrics) onLyrics();
        return {result, text};
    }
};
#endif

class SystemTrackLyricsTests final : public juce::UnitTest
{
public:
    SystemTrackLyricsTests() : UnitTest ("System track lyrics", "app") {}
    void runTest() override
    {
        TrackItem track;
        track.title = "Song";
        track.artist = "The Group";
       #if JUCE_MAC
        track.id = "system:org.example.player|trackA";
        const auto lookup = [&] (ScriptablePlayer& player) { return read (player.source, track, {}, player); };
        beginTest ("A readable track dictionary uses the active player's property codes and inherited name");
        {
            ScriptablePlayer player;
            const auto first = lookup (player);
            expect (first.status == Status::found && first.text == juce::String::fromUTF8 ("第一行\n第二行\n第三行"));
            expect (player.preflights == 1 && player.prompts == 0 && player.lyricsReads == 1);
            player.currentCode = "song";
            player.lyricsCode = "lyrx";
            player.dictionary = player.dictionary.replace ("pTrk", "song").replace ("pLyr", "lyrx")
                                                 .replace ("persistent ID", "other data")
                                                 .replace (R"(code="lyrx" type="text"/>)",
                                                           R"(code="lyrx"><type type="text"/></property>)");
            expect (lookup (player).status == Status::found);
            player.onLyrics = [&] { player.artist = "The Group Two"; };
            expect (lookup (player).status == Status::changed);
        }

        beginTest ("A different source or incompatible dictionary cannot initiate an authorization request");
        {
            ScriptablePlayer player;
            expect (read ("org.example.other", track, {}, player).status == Status::changed);
            expectEquals (player.opens, 0);
            expect (requestPermission ("org.example.other", player) == Status::unavailable);
            const auto dictionary = player.dictionary;
            for (const auto& invalid : { dictionary.replace ("name=\"lyrics\"", "name=\"lyrics\" access=\"w\""),
                                         dictionary.replace ("name=\"track\"", "name=\"different\""),
                                         dictionary.replace ("name=\"artist\"", "name=\"album\""),
                                         dictionary.replace ("name=\"lyrics\"", "name=\"comment\"") })
            {
                player.dictionary = invalid;
                expect (lookup (player).status == Status::unavailable);
                expect (requestPermission (player.source, player) == Status::unavailable);
            }
            expect (player.prompts == 0 && player.preflights == 0 && player.reads == 0);
        }

        beginTest ("Automatic preflight and explicit permission requests remain separate");
        {
            ScriptablePlayer player;
            player.access = Status::permissionRequired;
            expect (lookup (player).status == Status::permissionRequired);
            player.access = Status::denied;
            expect (lookup (player).status == Status::denied && player.reads == 0 && player.prompts == 0);
            player.access = Status::granted;
            expect (requestPermission (player.source, player) == Status::granted && player.prompts == 1 && player.reads == 0);
            player.text = " \n\t";
            expect (lookup (player).status == Status::noLyrics);
        }

        beginTest ("A different artist, recording or track switch discards the lyrics");
        {
            ScriptablePlayer player;
            player.artist = "Other artist";
            expect (lookup (player).status == Status::changed && player.lyricsReads == 0);
            player.artist = track.artist;
            player.title = "Song (Live)";
            expect (lookup (player).status == Status::changed && player.lyricsReads == 0);
            player.title = track.title;
            player.onLyrics = [&] { player.identity = "B"; };
            const auto switched = lookup (player);
            expect (switched.status == Status::changed && switched.text.isEmpty());
        }

        beginTest ("Cancellation, timeouts and oversized responses never publish lyrics");
        {
            ScriptablePlayer player;
            bool cancelled = true;
            const auto cancel = [&] { return cancelled; };
            expect (read (player.source, track, cancel, player).status == Status::cancelled && player.opens == 0);
            cancelled = false;
            player.onLyrics = [&] { cancelled = true; };
            expect (read (player.source, track, cancel, player).status == Status::cancelled);
            player.onLyrics = {};
            player.result = Status::timedOut;
            const auto timeout = lookup (player);
            expect (timeout.status == Status::timedOut && timeout.text.isEmpty());
            player.result = Status::found;
            player.text = juce::String::repeatedString ("a", static_cast<int> (maximumBytes) + 1);
            expect (lookup (player).status == Status::tooLarge);
        }
       #else
        beginTest ("Builds without the system player adapter expose no system lyrics");
        expect (read ("org.example.player", track).status == Status::unavailable);
       #endif
    }
};
SystemTrackLyricsTests systemTrackLyricsTests;
}
