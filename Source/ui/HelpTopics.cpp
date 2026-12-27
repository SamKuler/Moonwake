#include "HelpTopics.h"
#include "app/ProductIdentity.h"

#include <algorithm>

namespace HelpTopics
{
std::span<const Topic> guides()
{
    static const Topic catalogue[]
    {
        { Id::gettingStarted, "Overview", "Getting Started",
          juce::String::fromUTF8 (
              "Play your first song\n"
              "Choose Add music to import songs or a folder. Double-click a track in Library. Press Space to pause or resume.\n\n"
              "Choose your speakers or headphones\n"
              "Open Audio settings and choose an Output device.\n\n"
              "Switch workspaces\n"
              "Press 1 for Listening A and your library. Press 2 for Studio B to mix, add effects and adjust spatial audio."),
          "first use setup quick start import local files play music" },

        { Id::playing, "Playing music", "Getting Started",
          juce::String::fromUTF8 (
              "Home and search\n"
              "Open Home to resume playback or revisit recent songs and playlists. Choose Search to find songs in your library and enabled catalogues. "
              "Expand a result to choose a recording and source. Press Return to play or Shift+Return to play next. "
              "Esc clears the query. Press Esc again to go back. Select a recent search to repeat it, use the × to remove one entry, "
              "or choose Clear all to clear this page’s history.\n"
             #if JUCE_MAC
              "Press Command+K"
             #else
              "Press Ctrl+K"
             #endif
              " for Quick Search over the current page. Play a result or press Esc to close it.\n\n"
              "Library and queue\n"
              "Play all keeps the current shuffle setting. Double-click a song to start there. Open Play Queue to see what plays next. "
              "Select a track and press Return to jump to it. In the … menu, select Autoplay similar songs when the queue ends to keep listening to music from your library. "
              "Repeat takes priority. Playback ends when there are no more matches.\n\n"
              "Output and listening presets\n"
              "In Listening A or Studio B’s Mixer, open the menu next to the preset selector to choose an output or monitoring mode. "
              "Auto-select for this song links a listening preset to a saved playlist, album or genre, "
              "in that order of priority. Choose No assignment to remove a link. Automatic selection keeps the current device and layout.\n\n"
              "Source quality\n"
              "Now Playing shows the source bitrate in kbps when available. The ≈ symbol marks an average estimated "
              "from size and duration. Compare bitrates within the same codec. Click the format for Signal Path.\n\n"
              "Favourites\n"
              "Click the heart to save a song to Favourites. Matching releases share a heart. "
              "Open a song’s menu and choose Play from to hear another saved version.\n\n"
              "Daily Mix\n"
              "Find Daily Mix in Library → Playlists. Moonwake picks up to 20 songs on this device using your favourites and play history."),
          "favorites daily mix playlist playback queue quality bitrate kbps home global search versions radio autoplay profiles presets" },

       #if JUCE_MAC
        { Id::musicSources, "Music sources", "Getting Started",
          juce::String::fromUTF8 (
              "Open Settings → Music Sources to add a folder or a server.\n\n"
              "WebDAV\nEnter a name, server URL, root path and any login details. Choose Test, then Save. "
              "Choose Browse, select a file or folder and click Import selection.\n\n"
              "Offline listening\nOpen a WebDAV track's menu in Library and choose Save offline. "
              "Use Cache to manage downloads or remove offline copies. Clear unused audio keeps your offline copies."
              "\n\nCover storage\nClean unused covers keeps artwork in use. Clear cover cache removes downloadable and recoverable local artwork, "
              "including the current cover. Original files, custom playlist covers and offline recordings stay in place."
             #if ! MOONWAKE_DISTRIBUTION_APPSTORE
              "\n\nExtensions\nChoose Import extension. Paste a trusted HTTPS JavaScript link and select Inspect link, or use Choose file. Review the provider, select Install, then Enable. "
              "Use Developer guide to save the API guide or an offline example. "
              "Open Online to browse.\n\nExtension updates\nUse Update to choose a file or link an installed extension. "
              "Reusable HTTPS links are checked daily. Links with query parameters are used once. "
              "Use Check for updates to check now, then Review update before installing. "
              "The … menu offers automatic checks, replacement and rollback."
              "\n\nOnline Sources\nSelect a provider and pair a catalogue with a playback source. "
              "The catalogue lists music. Playback sources provide links or audio streams. LX also needs track details from the catalogue. "
              "If playback fails, Moonwake tries other enabled sources for the same provider. If all fail, scroll the notice for each error or click to copy it. "
              "Choose a lyrics source separately. If a provider pauses requests, keep the loaded tracks and retry later."
              "\n\nShuffle an online playlist\nShuffle picks the first song from the entire playlist. "
              "Play all does the same when shuffle is on. Some sources need to load all pages first. "
              "Double-click a song to start there and keep shuffle on for the rest."
              "\n\nMy playlists\nIn Online, choose My playlists and Sign in. Confirm on your phone when the service offers a QR code. "
              "Open Liked songs, Daily picks or Recommendations when your source offers them. "
              "For website sources, use Browse website to add more pages. "
              "Check the website, permissions and any code shown before approving. Saved playlists stay in Library after you disconnect."
             #endif
              ),
          "server streaming network download cache preload" },
       #endif

        { Id::audioSetup, "Audio setup", "Audio & Effects",
          juce::String::fromUTF8 (
              "Play songs from your library\n"
              "In Settings → Audio, choose Music player and select your Output device. "
             #if JUCE_MAC
              "Turn off Use system playback to hear Moonwake effects. With it turned on, the system player handles your music.\n\n"
             #else
              "\n\n"
             #endif
              "Monitor a live source\n"
              "Choose an input under Audio source and click Start input. Click Stop input to end monitoring."
             #if JUCE_MAC
              "\n\nListen to another app\n"
              "Choose System audio to capture sound from other apps. In Playback → System player, choose a running player for song details and playback controls."
             #endif
          ), "devices speakers headphones microphone live routing" },

        { Id::mixerFlow, "Mixer & Signal Flow", "Audio & Effects",
          juce::String::fromUTF8 (
              "Studio B views\nChoose Source to select an audio track and adjust Vinyl or Tape speed. Playback mode opens expanded. "
              "Use the arrow to fold or reopen its controls and the power button to enable the effect. "
              "Input shows the original channel levels. Choose Mixer for the Master fader and output meters.\n\n"
              "Follow a channel\nIn Studio B, choose Mixer. The signal flows through Pre (trim and polarity) → Inserts → EQ → Fader → Output. "
              "Inserts run from top to bottom. Output routes the result to another bus or Master.\n\n"
              "Edit a channel\nSelect its name. Use Channel on the right for Pre, Inserts and EQ, or Rack for the plug-in chain. "
              "Click + Insert to add a plug-in. Double-click an insert to open its editor. "
              "The list grows to three rows. Scroll within Inserts to reach other plug-ins or the next empty slot. "
              "View chooses visible rows and switches between plug-in names and compact icons.\n\n"
              "Open a larger EQ\nClick the window icon in the EQ header. Drag a point or edit the controls in either view. "
              "The window follows the selected channel. Press Escape or click the close icon to return to the mixer.\n\n"
              "Shape a band\nUse keys 1–8 on the graph to select a band. High-pass and low-pass filters replace Gain with Slope. "
              "Choose 6, 12, 18, 24, 36 or 48 dB/oct. At 6 dB/oct, Q is fixed. Higher slopes cut more steeply.\n\n"
              "Check a level change\nSelect VU and compare Pre-FX with Pre-Fader to hear and measure the effect of inserts and EQ. "
              "Compare Pre-Fader with Post-Fader to check the fader and mute. Selecting a meter position only changes the reading."),
          "routing signal path console channel strip buses processing order 信号流 调音台 插件 推子" },

        { Id::metering, "Metering", "Audio & Effects",
          juce::String::fromUTF8 (
              "In Studio B → Mixer, choose a meter view from the toolbar.\n\n"
              "Peak\nWatch the highest sample level in each channel. The number below the bar holds the peak. Click it to clear that channel’s history.\n\n"
              "TP/RMS\nThe bar shows average energy (RMS), calibrated for a sine wave. The Master marker estimates true peaks between samples. "
              "Other strips use sample peaks.\n\n"
              "VU\nThe needles respond to sustained level over about 300 ms. Keep an eye on the peak bars for short transients. "
              "Stereo Master has separate L and R needles. A group, aux or surround Master shows the highest VU reading across its channels.\n\n"
              "Loudness\nMaster shows momentary (M), short-term (S) and integrated (I) loudness in LUFS. "
              "Reset starts a fresh measurement. For a whole-song reading, reset before playback."),
          "sample true peak rms lufs level meter dBFS volume units 电平表 峰值 响度" },

        { Id::vuCalibration, "VU Position & Calibration", "Audio & Effects",
          juce::String::fromUTF8 (
              "In Studio B → Mixer, select VU in the meter menu. Open it again to set VU position and 0 VU reference for all channels.\n\n"
              "Pre-FX\nAfter trim and polarity, before the first insert. Use it to check how hard you drive a compressor.\n\n"
              "Pre-Fader\nAfter inserts and EQ, before the fader and mute. Lowering the fader leaves this reading unchanged.\n\n"
              "Post-Fader (default)\nAfter the fader and mute. Use this to balance channels. Each bus measures its own signal at the selected position.\n\n"
              "Set 0 VU\nChoose −18, −12 or −6 dBFS. With the default −18 setting, a steady sine peaking at −18 dBFS reads 0 VU. "
              "Use −12 or −6 for hotter mixes if the needles stay at the right stop. Calibration changes the scale only.\n\n"
              "The peak bars stay post-fader. Tape artwork shares the reference level and always reads the post-fader Master."),
          "VU meter pre fx pre fader post fader prefx prefader postfader tap reference dBFS 校准 取样位置 推子前 推子后 效果器前" },

        { Id::sendsAndBuses, "Sends & Buses", "Audio & Effects",
          juce::String::fromUTF8 (
              "Group or Aux?\nChoose + Channel → Group to mix several channels through one fader. Set each channel’s Output to the group. "
              "Use an Aux to process a copy of a signal alongside the original.\n\n"
              "Choose the width\nMono stays at one channel. Stereo stays at two. Match Layout uses the current mix width and changes with Layout. "
              "For example, Stereo → 5.1 changes a matching bus from two channels to six. Choose plug-ins that support the new width.\n\n"
              "Add a send\nClick + Send below EQ and choose a bus or New Aux. A new empty slot appears below your sends. "
              "The rack shows up to three rows. Scroll within Sends to reach the next slot or adjust an earlier send. "
              "Each channel supports up to eight sends.\n\n"
              "Adjust a send\nClick its Pre or Post button to switch only that send. The default skin uses teal for Pre and amber for Post. "
              "Drag the level or double-click to enter dB. "
              "Click the destination to reroute, disable or remove the send.\n\n"
              "Pre-Fader sends a copy after EQ, independently of the fader. Post-Fader (default) follows the fader and works well for reverb. "
              "Mute silences both. Each send has its own position, independent of the VU setting."),
          "pre fader post fader prefader postfader send return auxiliary bus width mono stereo follow mix layout group 发送 总线 编组 声道" },

        { Id::masterMonitoring, "Master & Monitoring", "Audio & Effects",
          juce::String::fromUTF8 (
              "Master controls the mix\nThe Master receives the routed channels and returns. Its post-fader meters include Master inserts, EQ and fader gain. "
              "Use Post-Fader when checking the final mix.\n\n"
              "Listening controls\nThe bottom volume control, Dim and monitor Mono affect listening after the Master meters. "
              "Dim lowers the monitor level by 20 dB. Use Mono to check how the mix folds down.\n\n"
              "Spatial and calibration\nMix → HRTF renders headphones after Master. HRTF → Mix renders the source before the mixer. "
              "Speaker calibration and headphone EQ follow the Master meters. Open Check Signal Path to inspect the active route."),
          "master output monitoring headphones speakers dim mono volume level 监听 主输出 校准" },

        { Id::spatialAudio, "Spatial audio", "Audio & Effects",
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

        { Id::plugins, "Plug-ins", "Audio & Effects",
          juce::String::fromUTF8 (
              "Open Settings → Plug-ins. Enable VST3"
             #if JUCE_MAC
              " or Audio Unit (AU)"
             #endif
              " and click Scan plug-ins. For a custom VST3 location, choose Add folder before scanning."
             #if JUCE_MAC
              " Moonwake finds Audio Units through macOS.\n\n"
              "Plug-in isolation\nIn Settings → Plug-ins, enable Isolate plug-ins to run new and restored inserts in separate processes. "
              "Reload existing inserts to move them. Each isolated insert adds two audio buffers of delay. If its process exits, "
              "Moonwake bypasses the insert. Choose Retry to reload its last saved state."
             #endif
              "\n\nIf an effect is missing, check the scan scope, clear the search and reset the list filters. "
              "The scan scope controls what Moonwake scans. Filters control what you see.\n\n"
              "In Effects, select the channel, choose Add effect and double-click a plug-in. "
              "A chain preset applies to the selected channel. Mix layout sets the channel count for the mix and Master inserts. "
              "Speakers or Headphones shows the monitoring path.\n\n"
              "Bypass all inserts affects every channel. EQ, sends, faders and speaker calibration stay active. "
              "Use a plug-in’s power button to bypass just that insert. Match levels compares both paths during playback.\n\n"
              "Hold Shift while opening Moonwake to skip saved plug-ins for one session. "
              "If loading a plug-in was interrupted, Moonwake skips it on later starts. "
              "Choose Retry in the insert menu to load it with its saved settings.\n\n"
              "For a surround Master, choose a plug-in that supports the mix layout. "
              "For music, turn off Use system playback in Settings → Audio."),
          "troubleshooting plugins plugin plug ins effects scanner install missing incompatible format safe mode recovery retry crash isolate isolation" },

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

        { Id::permissions, "Permissions", "Troubleshooting",
          juce::String::fromUTF8 (
             #if JUCE_MAC
              "Review access in System Settings → Privacy & Security. After changing access, try starting the input again.\n\n"
              "Microphone covers microphones and audio interfaces. Some interfaces may prompt for access when they open.\n\n"
              "Screen & System Audio Recording lets System audio capture sound from other apps.\n\n"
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

        { Id::support, "Feedback and diagnostics", "Troubleshooting",
          juce::String::fromUTF8 (
              "Choose Export diagnostics to save a local report of your audio settings and current playback state.\n\n"
             #if JUCE_MAC
              "With System audio selected, Help → Copy Audio Diagnostics includes the active metadata source and clock availability. "
              "Song titles and artists are omitted.\n\n"
             #endif
              "Choose Open GitHub to report a problem. Include your Moonwake version, what you tried, what you expected and what happened.\n\n"
              "GitHub issues are public. Review any screenshots or diagnostic text and remove private information before you post."),
          "bug report crash error logs help contact troubleshooting" },

        { Id::shortcuts, "Keyboard Shortcuts", "Reference",
          juce::String::fromUTF8 (
              "In the main window\n"
              "F1\tOpen Moonwake Help\n"
              "Space\tPlay or pause\n"
              "1 / 2\tListening A / Studio B\n"
             #if JUCE_MAC
              "Command+O\tAdd files or folders\n"
              "Command+K\tQuick Search\n"
              "Command+F\tFocus the visible search field\n"
              "Command+,\tOpen Settings\n"
              "Command+Shift+I\tShow Signal Path\n"
              "Command+Shift+M\tToggle the mini player\n"
              "Control+Command+F\tToggle full screen\n"
             #else
              "Ctrl+O\tAdd files or folders\n"
              "Ctrl+K\tQuick Search\n"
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

       #if JUCE_MAC
        { Id::workspace, "Move a workspace", "Reference",
          juce::String::fromUTF8 (
              "Choose Moonwake → Export Workspace to save the mixer, effects, sound and appearance settings, desktop preferences and shortcuts. "
              "Set a password of at least eight characters and keep it for import.\n\n"
              "Choose Moonwake → Import Workspace and select a file you trust. Enter the password, click Import on Next Launch and restart Moonwake. "
              "Install any required plug-ins and skins separately.\n\n"
              "Your library, playlists, history, queue, playback position, volume, devices, plug-in folders and saved presets stay in place. "
              "To move your library and presets too, use Export Encrypted Backup."),
          "transfer settings configuration migration" },

        { Id::backup, "Backup and restore", "Reference",
          juce::String::fromUTF8 (
              "Choose Moonwake → Export Encrypted Backup. Enter the same password twice, using at least eight characters. Keep the password for the restore.\n\n"
              "The backup includes settings, presets, plug-in state, library paths, playlists and listening history. "
              "Copy music files separately. On a new Mac, reconnect music sources and reinstall plug-ins, skins and personal SOFA profiles.\n\n"
              "Choose Moonwake → Restore from Backup, select a trusted backup and enter the password. "
              "Choose Restore on Next Launch. When you reopen Moonwake, it replaces the current session and keeps a copy of the previous one on this Mac."),
          "backup export import migrate migration password recovery" },
       #endif

       #if JUCE_MAC && ! MOONWAKE_DISTRIBUTION_APPSTORE
        { Id::extensions, "Writing extensions", "Developer",
          juce::String::fromUTF8 ("Moonwake " MOONWAKE_VERSION
           #if ! MOONWAKE_RELEASE_BUILD
              "-dev"
           #endif
              "  ·  Source API " MOONWAKE_SOURCE_API_VERSION "\n\n"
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
              "Return a URL or supply audio bytes directly. Include sizeBytes with a chunked stream to allow playback while it arrives. "
              "Save the API guide for data formats and limits. Keep credentials out of scripts. Use Replace extension to test edits."),
          "developer extension javascript js scripts moonwake.register catalogue lyrics search resolve stream audio artwork api example playlists recommendations" },
       #endif
    };
    return catalogue;
}

const Topic& privacyPolicy()
{
    static const Topic policy { Id::privacy, "Privacy Policy", "Moonwake",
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
              "Global search sends your query to enabled catalogues after you pause typing. Use Command+F in Library for a local search. "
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
          {} };
    return policy;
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

std::vector<Topic> licenceCatalogue (const juce::File& directory)
{
    std::vector<Topic> catalogue;
    const auto add = [&] (const char* name, const char* purpose, std::initializer_list<juce::String> paths)
    {
        Topic entry { Id::licences, name, "Third-Party Licences", purpose, {} };
        for (const auto& path : paths)
        {
            auto file = directory.getChildFile (path);
            if (! file.existsAsFile()) continue;
            entry.documents.push_back (file);
            if (path.containsChar ('/')) entry.keywords << " " << file.getParentDirectory().getFileName();
        }
        if (! entry.documents.empty()) catalogue.push_back (std::move (entry));
    };

    add ("CSV Parser", "Playlist import", { "ashaduri-csv-parser/LICENSE" });
    add ("libebur128", "Loudness measurement", { "libebur128/COPYING", "libebur128/queue-COPYING" });
    add ("libmysofa", "Headphone profile reader", { "libmysofa.txt" });
    add ("MIT KEMAR", "Headphone spatial response data", { "MIT-KEMAR.txt" });
    add ("Signalsmith Stretch", "Pitch-preserving time stretching", { "signalsmith-stretch/LICENSE.txt" });
    add ("Signalsmith Linear", "Spectral transforms", { "signalsmith-linear/LICENSE.txt" });
    add ("Sparkle", "Software updates", { "Sparkle/LICENSE" });

    const juce::String modules = "juce-dependencies/modules/";
    const auto codecs = modules + "juce_audio_formats/codecs/";
    const auto graphics = modules + "juce_graphics/";
    const auto formats = modules + "juce_audio_processors_headless/format_types/";
    const auto vst = formats + "VST3_SDK/";
    add ("JUCE", "Application framework and plug-in hosting", { "juce/LICENSE.md", "THIRD_PARTY_NOTICES.md" });
    add ("VST3 SDK", "VST3 plug-in hosting", { vst + "LICENSE.txt", vst + "base/LICENSE.txt",
          vst + "pluginterfaces/LICENSE.txt", vst + "public.sdk/LICENSE.txt" });
    add ("PreSonus Extensions", "Plug-in editor embedding", { formats + "pslextensions/ipslviewembedding.h" });
    add ("FLAC", "Lossless audio coding", { codecs + "flac/Flac Licence.txt", "object-audio/iamf/flac/COPYING.Xiph" });
    add ("Ogg", "Audio container support", { codecs + "ogg/COPYING" });
    add ("Vorbis", "Audio coding", { codecs + "vorbis/COPYING" });
    add ("Opus", "Audio coding", { codecs + "opus/opus/COPYING", codecs + "opus/opus/LICENSE_PLEASE_READ.txt",
          "object-audio/iamf/opus/COPYING" });
    add ("opusfile", "Opus file reader", { codecs + "opus/opusfile/COPYING" });
    add ("libopusenc", "Opus encoding", { codecs + "opus/libopusenc/COPYING" });
    add ("HarfBuzz", "Text shaping", { graphics + "fonts/harfbuzz/COPYING" });
    add ("SheenBidi", "Bidirectional text", { graphics + "unicode/sheenbidi/Headers/SheenBidi/SheenBidi.h",
          graphics + "unicode/sheenbidi/LICENSE" });
    add ("LunaSVG", "SVG artwork", { graphics + "drawables/lunasvg/LICENSE" });
    add ("PlutoVG", "Vector graphics", { graphics + "drawables/lunasvg/plutovg/LICENSE" });
    add ("libwebp", "WebP images", { graphics + "image_formats/libwebp/COPYING", graphics + "image_formats/libwebp/PATENTS" });
    add ("Independent JPEG Group", "JPEG images", { graphics + "image_formats/jpglib/README" });
    add ("libpng", "PNG images", { graphics + "image_formats/pnglib/LICENSE" });
    add ("zlib", "Data compression", { modules + "juce_core/zip/zlib/LICENSE" });

    const juce::String audio = "object-audio/";
    const auto adm = audio + "adm/", ear = audio + "libear/", oar = audio + "oar/", iamf = audio + "iamf/libiamf/";
    add ("OpenObjectAudio", "Object audio playback", { audio + "NOTICE.md", audio + "OpenObjectAudio/LICENSE" });
    add ("libwebm", "Matroska video", { audio + "libwebm/LICENSE.TXT", audio + "libwebm/PATENTS.TXT" });
    add ("ETSI", "Object audio decoding tables", { audio + "etsi/NOTICE.md" });
    add ("Abseil", "Audio renderer utilities", { oar + "abseil/LICENSE" });
    add ("Boost", "Audio metadata and rendering utilities", { adm + "boost/LICENSE_1_0.txt", ear + "boost/LICENSE_1_0.txt" });
    add ("Eigen", "Matrix operations for spatial audio",
         { ear + "eigen/COPYING.README", oar + "eigen/COPYING.README", ear + "eigen/COPYING.MPL2",
           oar + "eigen/COPYING.MPL2", ear + "eigen/COPYING.APACHE", ear + "eigen/COPYING.BSD",
           ear + "eigen/COPYING.GPL", ear + "eigen/COPYING.LGPL", ear + "eigen/COPYING.MINPACK" });
    add ("Expat", "XML metadata parsing", { adm + "expat/COPYING" });
    add ("RapidXML", "XML metadata parsing", { adm + "rapidxml/license.txt" });
    add ("libadm", "Audio Definition Model metadata", { adm + "libadm/LICENSE" });
    add ("libbw64", "BW64 audio files", { audio + "libbw64/LICENSE" });
    add ("libear", "Spatial audio rendering", { ear + "libear/NOTICE", ear + "libear/LICENSE" });
    add ("libiamf", "Immersive audio decoding", { iamf + "LICENSE", iamf + "PATENTS",
          iamf + "dep_wavwriter.license", iamf + "speex-resampler.license" });
    add ("KISS FFT", "Frequency transforms for rendering and filter banks",
         { ear + "kissfft/COPYING", ear + "kissfft/LICENSES/BSD-3-Clause", ear + "kissfft/LICENSES/Unlicense",
           audio + "qmf-kissfft/COPYING", audio + "qmf-kissfft/BSD-3-Clause" });
    add ("OAR", "Object audio rendering", { oar + "oar/LICENSE", oar + "oar/PATENTS" });
    add ("PFFFT", "Audio frequency transforms", { oar + "pffft/LICENSE-header.h" });
    add ("xsimd", "Vector operations for spatial audio", { ear + "xsimd/LICENSE" });

    std::sort (catalogue.begin(), catalogue.end(), [] (const Topic& a, const Topic& b)
    {
        return a.title.compareNatural (b.title) < 0;
    });
    return catalogue;
}

static juce::String notice (const juce::File& file)
{
    auto text = file.loadFileAsString().replace ("\r\n", "\n");
    if (file.hasFileExtension ("h"))
    {
        // The bundled headers carry the notice in their first comment block.
        auto lines = juce::StringArray::fromLines (text.upToFirstOccurrenceOf ("*/", false, false));
        for (auto& line : lines)
        {
            line = line.trim();
            if (line.startsWith ("/*") || line.startsWith ("//")) line = line.substring (2);
            line = line.trimCharactersAtStart ("*").trim();
        }
        return lines.joinIntoString ("\n").trim();
    }
    if (text.startsWith ("Valid-License-Identifier:"))
    {
        // SPDX templates include usage instructions. The component's COPYING supplies the attribution.
        auto terms = text.fromFirstOccurrenceOf ("\nLicense-Text:\n", false, false).trim();
        if (terms.startsWith ("Copyright (c) <year> <owner>"))
            terms = terms.fromFirstOccurrenceOf ("\n", false, false).trimStart();
        return terms.isEmpty() ? juce::String {} : file.getFileName() + "\n\n" + terms;
    }
    if (file.getFileName() == "COPYING.README")
    {
        // Eigen describes the scope of its licences before the build instructions.
        return text.upToFirstOccurrenceOf ("\n\nIf you want to guarantee", false, false).trim();
    }
    if (file.getFileName() == "README")
    {
        const auto terms = text.fromFirstOccurrenceOf ("\nLEGAL ISSUES\n", false, false)
                               .fromFirstOccurrenceOf ("\n", false, false).upToFirstOccurrenceOf ("\nREFERENCES\n", false, false).trim();
        if (terms.isEmpty()) return {};
        return "This software is based in part on the work of the Independent JPEG Group.\n\n" + terms;
    }
    if (file.getFileName() == "THIRD_PARTY_NOTICES.md")
    {
        const auto section = text.fromFirstOccurrenceOf ("\n## 1. The JUCE Framework", false, false);
        return section.fromFirstOccurrenceOf ("\n\n", false, false).upToFirstOccurrenceOf ("\n\n", false, false)
                      .replace ("**", "").replace ("[", "").replace ("](", " (");
    }
    return text;
}

juce::String licenceText (const Topic& topic)
{
    juce::StringArray notices;
    for (const auto& file : topic.documents)
    {
        auto text = notice (file);
        if (text.isEmpty()) text = "Could not read " + file.getFileName() + ".";
        notices.addIfNotAlreadyThere (text);
    }
    return notices.joinIntoString ("\n\n");
}
}
