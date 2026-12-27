#pragma once

#include <juce_data_structures/juce_data_structures.h>
#include <juce_graphics/juce_graphics.h>
#include <map>

#include "audio/MonitorMode.h"
#include "audio/OutputLayout.h"
#include "audio/OutputChannelMix.h"
#include "audio/OutputCalibration.h"
#include "audio/AudioOutputRoute.h"
#include "ListeningContext.h"
#include "app/WorkspaceMode.h"
#include "app/VisualiserOptions.h"
#include "app/VisualiserWindows.h"
#include "app/PlayerViewMode.h"
#include "playlist/PlaylistModel.h"
#include "library/MusicLibrary.h"
#include "library/MusicDirectory.h"
#include "state/DesktopLyricsPreferences.h"
#include "audio/SongTransition.h"
#include "audio/SourceEffects.h"
#include "audio/SpatialMotion.h"
#include "audio/ConsoleState.h"
#include "plugins/PluginFormatPreferences.h"
#include "plugins/PluginReconfigurationMode.h"

struct AudioDevicePreferences
{
    juce::String outputDeviceName;
    double sampleRate = 0.0;
    int bufferSize = 0;
    std::vector<AudioOutputRoute> outputRoutes {};
    bool followsSystemDefault = false;
    OutputPolicy policy {};
    std::vector<DeviceProfile> profiles {};

    void rememberOutputRoute (AudioOutputRoute);
};

struct PlayerAppState
{
    PlaylistModel playlist;
    bool radioEnabled = false;
    MusicLibrary library;
    std::vector<MusicDirectory> musicDirectories;
    juce::String libraryCollectionId = "all";
    juce::String librarySearchQuery;
    EffectChainState effectChain;
    ConsoleState console;
    PluginFormatPreferences pluginFormats;
    bool pluginIsolationEnabled = false;
    PluginReconfigurationMode pluginReconfigurationMode = PluginReconfigurationMode::fadeToSilence;
    juce::StringArray customVst3Directories;
    LoudnessPreferences loudness;
    double volume = 0.8;
    bool systemPlaybackEnabled = false;
    double playbackPositionSeconds = 0.0;
    OutputLayout outputLayout = OutputLayout::stereo;
    MonitorMode monitorMode = MonitorMode::speakers;
    OutputLayout beforeMixReturnLayout = OutputLayout::stereo;
    MonitorMode beforeMixReturnMonitor = MonitorMode::binaural;
    Spatial::Settings spatial;
    std::vector<SpatialPathPreset> spatialPathPresets;
    std::vector<OutputChannelMix> outputChannelMix = defaultOutputChannelMix();
    std::vector<OutputChannelCalibration> outputCalibration = defaultOutputCalibration();
    HeadphoneEqualizers headphoneEqualizers;
    AudioDevicePreferences audioDevice;
    std::map<juce::String, juce::String> listeningProfiles;
    WorkspaceMode workspaceMode = WorkspaceMode::listening;
    ListeningView preferredListeningView = ListeningView::deck;
    bool darkAppearance = false;
    VisualiserWorkspaceState visualiserWorkspace;
    DesktopLyricsPreferences desktopLyrics;
    SongTransitionSettings songTransition;
    AppearanceMode appearanceMode = AppearanceMode::light;
    bool compactCollection = false;
    ArtworkStyle artworkStyle = ArtworkStyle::cover;
    ArtworkPreferences artworkPreferences;
    SourceEffects sourceEffects;
    bool sourceEffectsUsed = false;
    int vuReferenceDb = defaultVuReferenceDb;
    ConsoleVuTap consoleVuTap = ConsoleVuTap::postFader;
    juce::Colour themeAccent { 0xff60646a };
    juce::String activeSkinId = "builtin.default";
    juce::String activeSkinVersion;
    juce::String developerSkinDirectory;
};

class AppStateStore
{
public:
    static juce::File backupFileFor (const juce::File&);
    static juce::ValueTree toValueTree (const PlayerAppState& state);
    static PlayerAppState fromValueTree (const juce::ValueTree& tree);
    static bool writeAtomically (const PlayerAppState& state,
                                 const juce::File& targetFile,
                                 juce::String& errorMessage);
    static bool readFromFile (const juce::File& sourceFile,
                              PlayerAppState& state,
                              juce::String& errorMessage);
    // Startup may recover an older save. Import validation always reads the exact file.
    static bool readWithRecovery (const juce::File&, PlayerAppState&, juce::String& message);
};
