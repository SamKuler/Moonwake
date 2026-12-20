#include "HelpTopics.h"
#include "app/ProductIdentity.h"

#include <algorithm>
#include <map>

namespace HelpTopics
{
static const Topic licenceOverview {
    Id::licences, "Third-Party Licences", "Reference",
    juce::String::fromUTF8 (
       #if MOONWAKE_OBJECT_AUDIO
        "Object audio\n"
        "OpenObjectAudio (Apache 2.0)\n"
        "FFmpeg 9.0.2 © the FFmpeg developers, modified under LGPL 2.1 or later.\n"
        "See Object audio notices for modifications and source information.\n\n"
       #endif
        "Playback and interface\n"
        "JUCE provides the application framework, audio engine interfaces and plug-in hosting. "
        "The JUCE notices include audio codecs, graphics libraries and VST3 components.\n\n"
        "Audio processing\n"
        "Moonwake uses libebur128 for loudness measurement, Signalsmith Stretch and Linear for time and frequency processing, "
        "and libmysofa and MIT KEMAR data for spatial listening.\n\n"
        "Other components\n"
        "Playlist import uses Alexander Shaduri's CSV Parser."
       #if defined(MOONWAKE_USE_SPARKLE)
        " Sparkle handles signed updates."
       #endif
    ),
    "licenses open source copyright attribution credits notices"
};

std::vector<const Topic*> search (const juce::String& query)
{
    static const Topic catalogue[]
    {
        { Id::gettingStarted, "Getting started", "Basics",
          juce::String::fromUTF8 (
              "Play your first song\n"
              "Choose Add music to import songs or a folder. Open Library and double-click a track. Press Space to pause or resume.\n\n"
              "Choose where to listen\n"
              "Moonwake starts with your current audio settings. To switch speakers or headphones, open Audio settings and choose Output device.\n\n"
             #if JUCE_MAC
              "Microphone access\n"
              "Some audio interfaces ask for microphone access when they open. Choose Music player for your files. Start input enables live monitoring.\n\n"
             #endif
              "Daily Mix and favourites\n"
              "Find Daily Mix in Library → Playlists. Moonwake picks up to 20 songs on this device using your favourites and play history. "
              "Matching releases share a heart. Open a song’s menu and choose Play from to hear another saved version.\n\n"
              "Listening A and Studio B\n"
              "Use Listening A for your queue, artwork and lyrics. Switch to Studio B to adjust the mixer, plug-ins and spatial audio while the music plays."),
          "first use setup quick start import local files play music" },

        { Id::permissions, "Audio and permissions", "Basics",
          juce::String::fromUTF8 (
              "In Settings → Audio, choose Music player for your own files. To hear a live source, choose it under Audio source and click Start input. "
              "Click Stop input to end monitoring.\n\n"
             #if JUCE_MAC
              "Review access in System Settings → Privacy & Security. After changing access, try starting the input again.\n\n"
              "Microphone covers microphones and audio interfaces. Some interfaces may prompt for access when they open.\n\n"
              "Screen & System Audio Recording lets System audio capture sound from other apps. "
              "The Use system playback switch sends your own music through the system player and bypasses Moonwake effects.\n\n"
              "Head tracking uses Motion & Fitness. If Moonwake reports a blocked HID sensor, check Input Monitoring.\n\n"
              "Local Network lets Moonwake reach a WebDAV music server on your network."
              "\n\nSong details and controls\n"
              "In Playback → System player, choose a running player to allow access to its song details and controls. "
             #if MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER
              "Automatic checks the system media session and authorised players. Some apps share only their playback state. "
             #else
              "Automatic checks Music and Spotify when you have allowed access. "
             #endif
              "System audio continues without song details if a player is unavailable.\n\n"
              "System audio lyrics\n"
              "Open Lyrics options → Lyrics source. Automatic tries saved lyrics, "
             #if ! MOONWAKE_DISTRIBUTION_APPSTORE
              "enabled extensions, "
             #endif
              "then LRCLIB and the authorised player. Some players and streaming tracks do not share lyrics."
             #else
              "For live input, check microphone access for desktop apps in Windows Settings. "
              "Select a recording device and a separate physical output. To listen to another app, send its output to a virtual audio cable and select the cable's recording device in Moonwake."
             #endif
          ),
          "allow denied privacy microphone live monitoring capture system player lyrics LRCLIB" },

       #if JUCE_MAC
        { Id::musicSources, "Music sources and WebDAV", "Basics",
          juce::String::fromUTF8 (
              "Open Settings → Music Sources to add a folder or a server.\n\n"
              "WebDAV\nEnter a name, server URL, root path and any login details. Choose Test, then Save. "
              "Choose Browse, select a file or folder and click Import selection.\n\n"
              "Offline listening\nOpen a WebDAV track's menu in Library and choose Save offline. "
              "Use Cache to manage downloads or remove offline copies. Clear unused audio keeps your offline copies."
             #if ! MOONWAKE_DISTRIBUTION_APPSTORE
              "\n\nExtensions\nChoose Import extension, review the provider and select Install. Enable the extension, then open Online. "
              "Use Developer guide to save the API guide or an offline example. "
              "To update one extension, select it and choose Actions → Replace extension."
              "\n\nOnline Sources\nSelect a provider and pair a catalogue with a playback source. "
              "The catalogue lists music. The playback source supplies audio links. LX playback also needs track details from the catalogue. "
              "Choose a lyrics source separately. If a provider pauses requests, keep the loaded tracks and retry later."
              "\n\nMy playlists\nIn Online, choose My playlists and Sign in. Confirm on your phone when the service offers a QR code. "
              "Open Liked songs, Daily picks or Recommendations when your source offers them. "
              "For website sources, use Browse website to add more pages. "
              "Check the website, permissions and any code shown before approving. Saved playlists stay in Library after you disconnect."
             #endif
              ),
          "server streaming network download cache preload" },
       #if ! MOONWAKE_DISTRIBUTION_APPSTORE
        { Id::extensions, "Writing extensions",
          juce::String::fromUTF8 ("Moonwake " MOONWAKE_VERSION
           #if ! MOONWAKE_RELEASE_BUILD
              "-dev"
           #endif
              "  ·  Source API " MOONWAKE_SOURCE_API_VERSION),
          juce::String::fromUTF8 (
              "Try Daybreak offline\n"
              "Save the example. In Settings → Music Sources → Extensions, import the .js file, review it, then choose Install and Enable. "
              "In Online, open Daybreak to browse two playlists or search for Daybreak to try timed lyrics. The example contains no audio.\n\n"
              "Playlists and daily picks\n"
              "One source can offer both. Return playlist IDs from collections. Opening a list passes its ID to playlist as params.input. "
              "Keep the same ID for daily picks and return the new selection on refresh.\n\n"
              "Account playlists\n"
              "Use account.website for playlist links or account.adapter for a device login API. Moonwake stores API tokens in Keychain. "
              "Check moonwake.accountActions before declaring account.capabilities. The guide includes examples for playlists, liked songs and recommendations.\n\n"
              "Write your own source\n"
              "Call moonwake.register once with a manifest and an async handler. Declare search and lyrics for song matching, or resolve for authorised playback. "
              "Save the API guide for data formats and limits. Keep credentials out of scripts. Use Replace extension to test edits."),
          "developer extension javascript js scripts moonwake.register catalogue lyrics search resolve artwork api example playlists recommendations" },
       #endif
       #endif

        { Id::spatialAudio, "Spatial audio", "Sound",
          juce::String::fromUTF8 (
              "Choose your output device in Settings → Audio. For music, turn off Use system playback. "
              "In Studio B, open the Speakers or Headphones menu next to Mix.\n\n"
              "Speakers\nChoose Direct output. Each mix channel needs a device output. If Direct output is unavailable, try Stereo under Mix.\n\n"
              "Headphones\nChoose Mix → HRTF, then select a surround layout under Mix. The mixer and Master effects process the surround channels before Moonwake renders stereo for your headphones. "
             #if JUCE_MAC
              "Mix → Apple uses Apple's fixed speaker positions where available. "
             #endif
              "For music, choose HRTF → Mix to render the source first and use a stereo mixer.\n\n"
              "In Spatial → Scene, Original sends stereo to the front pair. Select Upmix to hear ambience in additional speakers."
             #if JUCE_MAC
              "\n\nFor head tracking, face forward and click Track head in Spatial → Monitor. Use Recenter to set the forward direction again."
             #endif
          ),
          "binaural multichannel 5.1 7.1 height virtual speakers surround headphones" },

        { Id::noSound, "No sound", "Troubleshooting",
          juce::String::fromUTF8 (
             #if JUCE_MAC
              "1. During playback, choose Help → Check Signal Path"
             #else
              "1. During playback, press Ctrl+Shift+I"
             #endif
              ". Follow the sound check suggestion. Open All stages to see where the signal goes.\n\n"
              "2. In Settings → Audio, check Audio source. For local files, select Music player and play a file you know works. For a live source, click Start input and check its level.\n\n"
              "3. Check Output device, Moonwake's volume and the system volume. If you use Moonwake processing, check that Output routing sends left and right to the ports you are listening to.\n\n"
              "4. In Studio B, compare Input and Mixer levels. If the input meters move but the Master stays quiet, check mute, solo and the faders. "
              "Try bypassing the inserts to isolate a plug-in."),
          "silent silence muted missing audio stopped playback volume routing" },

        { Id::plugins, "Find and use plug-ins", "Troubleshooting",
          juce::String::fromUTF8 (
              "Open Settings → Plug-ins. Enable VST3"
             #if JUCE_MAC
              " or Audio Unit (AU)"
             #endif
              " and click Scan plug-ins. For a custom VST3 location, choose Add folder before scanning."
             #if JUCE_MAC
              " Moonwake finds Audio Units through macOS."
             #endif
              "\n\nIf an effect is missing, check the scan scope, clear the search and reset the list filters. "
              "The scan scope controls what Moonwake scans. Filters control what you see.\n\n"
              "In Effects, select the channel, choose Add effect and double-click a plug-in. "
              "For a surround Master, choose a plug-in that supports the mix layout.\n\n"
              "If the effect sounds unchanged, check the insert and rack bypass controls. "
              "For music, turn off Use system playback in Settings → Audio."),
          "plugins plugin plug ins effects scanner install missing incompatible format" },

       #if JUCE_MAC
        { Id::workspace, "Move a workspace", "Settings",
          juce::String::fromUTF8 (
              "Choose Moonwake → Export Workspace to save the mixer, effects, sound and appearance settings, desktop preferences and shortcuts. "
              "Set a password of at least eight characters and keep it for import.\n\n"
              "Choose Moonwake → Import Workspace and select a file you trust. Enter the password, click Import on Next Launch and restart Moonwake. "
              "Install any required plug-ins and skins separately.\n\n"
              "Your library, playlists, history, queue, playback position, volume, devices, plug-in folders and saved presets stay in place. "
              "To move your library and presets too, use Export Encrypted Backup."),
          "transfer settings configuration migration" },

        { Id::backup, "Backup and restore", "Settings",
          juce::String::fromUTF8 (
              "Choose Moonwake → Export Encrypted Backup. Enter the same password twice, using at least eight characters. Keep the password for the restore.\n\n"
              "The backup includes settings, presets, plug-in state, library paths, playlists and listening history. "
              "Copy music files separately. On a new Mac, reconnect music sources and reinstall plug-ins, skins and personal SOFA profiles.\n\n"
              "Choose Moonwake → Restore from Backup, select a trusted backup and enter the password. "
              "Choose Restore on Next Launch. When you reopen Moonwake, it replaces the current session and keeps a copy of the previous one on this Mac."),
          "backup export import migrate migration password recovery" },
       #endif

        { Id::shortcuts, "Keyboard Shortcuts", "Reference",
          juce::String::fromUTF8 (
              "In the main window\n"
              "F1\tOpen Moonwake Help\n"
              "Space\tPlay or pause\n"
              "1 / 2\tListening A / Studio B\n"
             #if JUCE_MAC
              "Command+O\tAdd files or folders\n"
              "Command+F\tFocus the visible search field\n"
              "Command+,\tOpen Settings\n"
              "Command+Shift+I\tShow Signal Path\n"
              "Command+Shift+M\tToggle the mini player\n"
              "Control+Command+F\tToggle full screen\n"
             #else
              "Ctrl+O\tAdd files or folders\n"
              "Ctrl+F\tFocus the visible search field\n"
              "Ctrl+,\tOpen Settings\n"
              "Ctrl+Shift+I\tShow Signal Path\n"
              "Ctrl+Shift+M\tToggle the mini player\n"
              "F11\tToggle full screen\n"
             #endif
              "Esc\tClose a panel or leave the current view\n\n"
              "In a Library or queue track list\n"
              "Return / Enter\tPlay the selected track\n"
              "Shift+F10\tOpen track actions\n\n"
              "With Tape or Vinyl focused\n"
              "Left / Right\tSeek five seconds\n"
              "Shift+Left / Right\tPrevious / next track\n"
              "Up / Down\tAdjust volume\n\n"
              "With the Spatial view focused\n"
              "1 / 2 / 3\tSpeakers / objects / both, when available\n"
              "4 / 5\tToggle controls / open the object list\n"
              "6 / 7\tSpeaker setup / Monitor\n"
              "Home\tReset the view"
             #if JUCE_MAC
              "\n\nGlobal defaults on Mac\n"
              "Hold Control+Option+Command and press Space to play or pause, Left or Right to change tracks, M to show Moonwake or L to toggle desktop lyrics. "
              "Use Settings → Shortcuts to change or clear these keys."
             #endif
          ), "hotkeys keys keybindings quick reference fullscreen escape" },

        { Id::support, "Feedback and diagnostics", "Support",
          "Choose Export diagnostics to save a local report of your audio settings and current playback state.\n\n"
         #if JUCE_MAC
          "With System audio selected, Help → Copy Audio Diagnostics includes the active metadata source and clock availability. "
          "Song titles and artists are omitted.\n\n"
         #endif
          "Choose Open GitHub to report a problem. Include your Moonwake version, what you tried, what you expected and what happened.\n\n"
          "GitHub issues are public. Review any screenshots or diagnostic text and remove private information before you post.",
          "bug report crash error logs help contact troubleshooting" },

        { Id::privacy, "Privacy Policy", "Reference",
          juce::String::fromUTF8 (
              "On your device\n"
              "Moonwake saves library paths, track details, playlists, up to 500 recent plays, settings and plug-in state locally. It also stores recent searches, artwork and lyrics. "
              "Press Down in a Library or queue search field. The menu lets you clear that search history or pause recording in all views.\n\n"
              "Audio\n"
              "Moonwake processes playback and live input on your device. Loaded effects receive audio. "
              "The system can display track details and artwork in its media controls."
             #if JUCE_MAC
              " Head tracking uses sensor readings to adjust the sound as you turn.\n\n"
              "Music sources\n"
              "WebDAV requests send file paths and any login credentials to the server you choose. Moonwake stores saved passwords in Keychain. "
             #if ! MOONWAKE_DISTRIBUTION_APPSTORE
              "Extensions and their services can receive searches, track details and requests for artwork, lyrics and audio. "
              "Each website account uses separate WebKit storage. Moonwake saves playlist names, IDs and visible track IDs locally. "
              "For account APIs, Moonwake stores access tokens in Keychain and sends them to the selected account service. "
              "Choose Sign out or Disconnect account in Online to remove local access. To revoke access at the service, use its account settings. "
             #endif
              "Moonwake may preload upcoming tracks. Manage preloading, cached audio and offline copies in Settings → Music Sources → Cache."
             #endif
              "\n\nOnline lyrics\n"
              "Automatic lookup is on by default. Moonwake may send the song title, artist, album and duration to LRCLIB."
             #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
              " For System audio, enabled music extensions can receive the song title and artist to find lyrics."
             #endif
              " Turn off Find online automatically in Lyrics options to stop automatic requests. Manual searches send your query to LRCLIB."
             #if JUCE_MAC
              "\n\nSystem player lyrics\n"
              "Choosing a player in Playback or Lyrics can request Automation access. Moonwake reads track details and sends controls to the selected player. "
              "Lyrics read this way stay in memory. To change access, open System Settings → Privacy & Security → Automation."
             #endif
              "\n\n"
              "Updates\n"
             #if MOONWAKE_DISTRIBUTION_APPSTORE
              "The App Store handles updates."
             #elif defined(MOONWAKE_USE_SPARKLE)
              "Sparkle checks the publisher's HTTPS feed for signed updates weekly by default. Change this in Settings → About & Updates."
             #else
              "Moonwake checks GitHub for releases weekly by default. Change this in Settings → About & Updates."
             #endif
              "\n\nDiagnostics and feedback\n"
              "Export Diagnostics saves a local file with app and system versions, audio settings and error indicators. "
             #if JUCE_MAC
              "It can include a summary of the most recent available Moonwake crash report. "
             #endif
              "GitHub issues and attachments are public. Review details before posting. Third-party services and plug-ins have their own privacy practices."),
          "data sharing collection internet network permissions tracking credentials history" },

        licenceOverview,
    };
    return search (query, catalogue);
}

std::vector<const Topic*> search (const juce::String& query, std::span<const Topic> catalogue)
{
    auto terms = juce::StringArray::fromTokens (query, false);
    terms.removeEmptyStrings();
    std::vector<const Topic*> results;
    for (const auto& topic : catalogue)
        if (std::all_of (terms.begin(), terms.end(), [&] (const juce::String& term)
            {
                return topic.title.containsIgnoreCase (term) || topic.group.containsIgnoreCase (term)
                    || topic.keywords.containsIgnoreCase (term) || topic.body.containsIgnoreCase (term);
            }))
            results.push_back (&topic);

    if (! terms.isEmpty())
        std::stable_partition (results.begin(), results.end(), [&] (const Topic* topic)
        {
            return std::all_of (terms.begin(), terms.end(), [&] (const juce::String& term)
            {
                return topic->title.containsIgnoreCase (term);
            });
        });
    return results;
}

juce::File licenceDirectory()
{
   #if JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::currentApplicationFile).getChildFile ("Contents/Resources/licenses");
   #else
    return juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("licenses");
   #endif
}

static juce::String componentName (const juce::File& file, const juce::File& directory)
{
    auto parent = file.getParentDirectory();
    if (parent.getFileName() == "LICENSES") parent = parent.getParentDirectory();
    if (parent.getParentDirectory().getFileName() == "VST3_SDK") parent = parent.getParentDirectory();
    const auto name = parent == directory ? file.getFileNameWithoutExtension() : parent.getFileName();
    static const std::map<juce::String, juce::String> names {
        { "third_party_notices", "Distribution notices" }, { "object-audio", "Object audio notices" },
        { "ashaduri-csv-parser", "CSV Parser" }, { "mit-kemar", "MIT KEMAR" },
        { "signalsmith-stretch", "Signalsmith Stretch" }, { "signalsmith-linear", "Signalsmith Linear" },
        { "juce", "JUCE" }, { "vst3_sdk", "VST3 SDK" }, { "flac", "FLAC" }, { "ogg", "Ogg" },
        { "opus", "Opus" }, { "vorbis", "Vorbis" }, { "sheenbidi", "SheenBidi" }, { "harfbuzz", "HarfBuzz" },
        { "lunasvg", "LunaSVG" }, { "plutovg", "PlutoVG" }, { "ffmpeg", "FFmpeg" }, { "etsi", "ETSI" },
        { "eigen", "Eigen" }, { "boost", "Boost" }, { "kissfft", "KISS FFT" }, { "qmf-kissfft", "QMF KISS FFT" }
    };
    const auto it = names.find (name.toLowerCase());
    return it == names.end() ? name : it->second;
}

std::vector<Topic> licenceCatalogue (const juce::File& directory)
{
    std::vector<Topic> catalogue { licenceOverview };
    auto files = directory.findChildFiles (juce::File::findFiles | juce::File::ignoreHiddenFiles, true,
                                           "*", juce::File::FollowSymlinks::no);
    files.sort();
    for (const auto& file : files)
    {
        // Build records and source patches remain available in the original folder.
        if (file.hasFileExtension ("json;cmake;patch")) continue;
        const auto name = componentName (file, directory);
        auto it = std::find_if (catalogue.begin(), catalogue.end(), [&] (const auto& entry) { return entry.title == name; });
        if (it == catalogue.end())
            it = catalogue.insert (it, { Id::licences, name, licenceOverview.title, {}, {} });
        it->documents.push_back (file);
        it->keywords << " " << file.getRelativePathFrom (directory);
    }
    std::sort (catalogue.begin() + 1, catalogue.end(), [] (const Topic& a, const Topic& b)
    {
        return a.title.compareNatural (b.title) < 0;
    });
    if (catalogue.size() == 1)
        catalogue.front().body = "The licence files are missing from this installation.\n\n" + licenceOverview.body;
    return catalogue;
}

juce::String licenceText (const Topic& topic, const juce::File& directory)
{
    juce::String text;
    for (const auto& file : topic.documents)
    {
        if (text.isNotEmpty()) text << "\n\n";
        if (topic.documents.size() > 1) text << file.getRelativePathFrom (directory) << "\n\n";
        const auto contents = file.loadFileAsString();
        if (contents.isEmpty()) text << "Could not read " << file.getFileName() << ".";
        else text << contents;
    }
    return text;
}
}
