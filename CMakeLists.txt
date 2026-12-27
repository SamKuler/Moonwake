cmake_minimum_required(VERSION 3.22)

project(Moonwake VERSION 0.14.0 LANGUAGES C CXX)
include(cmake/SpatialAudio.cmake)

option(MOONWAKE_RELEASE_BUILD "Identify an official release rather than a development build" OFF)
add_compile_definitions(MOONWAKE_RELEASE_BUILD=$<BOOL:${MOONWAKE_RELEASE_BUILD}>)

if (APPLE)
    enable_language(OBJCXX)
    find_package(LibXml2 REQUIRED)
    # Link the macOS SDK stub explicitly so Homebrew cannot supply a bundled curl dependency.
    if (IS_DIRECTORY "${CMAKE_OSX_SYSROOT}")
        set(MOONWAKE_MACOS_SDK "${CMAKE_OSX_SYSROOT}")
    else()
        execute_process(COMMAND xcrun --sdk macosx --show-sdk-path
            OUTPUT_VARIABLE MOONWAKE_MACOS_SDK OUTPUT_STRIP_TRAILING_WHITESPACE
            COMMAND_ERROR_IS_FATAL ANY)
    endif()
    find_library(MOONWAKE_SYSTEM_CURL NAMES curl
        PATHS "${MOONWAKE_MACOS_SDK}/usr/lib" NO_DEFAULT_PATH REQUIRED)
    set(MOONWAKE_SOURCE_HTTP_LIBRARIES "${MOONWAKE_SYSTEM_CURL}" "-framework CFNetwork")
    set(MOONWAKE_SOURCE_CREDENTIALS Source/sources/SourceCredentials_mac.mm)
    set(MOONWAKE_SOURCE_RESULT Source/sources/SourceScriptResult.mm)
    set_source_files_properties(Source/sources/SourceHttp.cpp Tests/SourceHttpTests.cpp
        PROPERTIES LANGUAGE OBJCXX COMPILE_FLAGS "-fobjc-arc")
    set_source_files_properties(${MOONWAKE_SOURCE_CREDENTIALS} ${MOONWAKE_SOURCE_RESULT}
        PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    set_source_files_properties(Source/skin/SkinSession.cpp
        PROPERTIES LANGUAGE OBJCXX COMPILE_FLAGS "-fobjc-arc")
    set(MOONWAKE_MAC_SOURCES Source/ui/NativeWindowAppearance.mm Source/library/MacEmbeddedArtworkReader.mm Source/ui/PluginEditorNativeClip.mm
        Source/audio/LiveAudioCapture_mac.mm Source/ui/ArtworkAmbience_mac.mm)
    set_source_files_properties(Tests/HeadTrackingTests.mm Tests/MovieVideoTests.mm
        Source/ui/ArtworkAmbience_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    set(MOONWAKE_NOW_PLAYING_SOURCE Source/app/MacNowPlayingBridge.mm)
    set(MOONWAKE_SYSTEM_PLAYBACK_SOURCE Source/audio/SystemPlayback_mac.mm Source/audio/SystemMediaAsset_mac.mm)
    set_source_files_properties(${MOONWAKE_SYSTEM_PLAYBACK_SOURCE} PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    set(MOONWAKE_DESKTOP_PLATFORM_SOURCES Source/app/DesktopIntegration.mm Source/ui/SessionBackupPrompt_mac.mm Source/app/MenuBarCaption_mac.mm Source/ui/AssociatedVideoWindow.mm)
    set_source_files_properties(${MOONWAKE_DESKTOP_PLATFORM_SOURCES} PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    set(MOONWAKE_MAC_APP_SOURCES Source/ui/PlayerWindowMac.mm)
    set_source_files_properties(Source/app/MacNowPlayingBridge.mm Source/ui/PlayerWindowMac.mm Source/ui/NativeWindowAppearance.mm Source/audio/LiveAudioCapture_mac.mm
        PROPERTIES COMPILE_FLAGS "-fobjc-arc"
    )
elseif (WIN32)
    set(MOONWAKE_NOW_PLAYING_SOURCE Source/app/WindowsNowPlayingBridge.cpp)
    set(MOONWAKE_SYSTEM_PLAYBACK_SOURCE Source/audio/SystemPlayback_windows.cpp)
else()
    set(MOONWAKE_NOW_PLAYING_SOURCE Source/app/NullNowPlayingBridge.cpp)
    set(MOONWAKE_SYSTEM_PLAYBACK_SOURCE Source/audio/SystemPlayback_stub.cpp)
endif()

if (NOT APPLE)
    set(MOONWAKE_DESKTOP_PLATFORM_SOURCES Source/app/DesktopIntegration_stub.cpp)
    set(MOONWAKE_SOURCE_CREDENTIALS Source/sources/SourceCredentials_unavailable.cpp)
endif()

set(MOONWAKE_DISTRIBUTION_CHANNEL "OPENSOURCE" CACHE STRING
    "Distribution licensing channel: OPENSOURCE (AGPL-3.0-only) or APPSTORE (commercial JUCE EULA)")
set_property(CACHE MOONWAKE_DISTRIBUTION_CHANNEL PROPERTY STRINGS OPENSOURCE APPSTORE)
string(TOUPPER "${MOONWAKE_DISTRIBUTION_CHANNEL}" MOONWAKE_DISTRIBUTION_CHANNEL_UPPER)
if (MOONWAKE_DISTRIBUTION_CHANNEL_UPPER STREQUAL "OPENSOURCE")
    set(MOONWAKE_IS_APPSTORE_BUILD OFF)
elseif (MOONWAKE_DISTRIBUTION_CHANNEL_UPPER STREQUAL "APPSTORE")
    set(MOONWAKE_IS_APPSTORE_BUILD ON)
else()
    message(FATAL_ERROR
        "Invalid MOONWAKE_DISTRIBUTION_CHANNEL '${MOONWAKE_DISTRIBUTION_CHANNEL}'. Expected OPENSOURCE or APPSTORE.")
endif()

set(MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER OFF)
if (APPLE)
    list(APPEND MOONWAKE_MAC_SOURCES Source/app/SystemTrackLyrics.mm Source/app/PublicSystemPlayer.mm
        Source/app/media/MediaChangeObserver.mm)
    option(MOONWAKE_SIGNED_CHECKS "Include isolated checks in the signed macOS player" OFF)
    list(APPEND MOONWAKE_MAC_SOURCES Source/state/AtomicFile_mac.mm)
    set_source_files_properties(Source/state/AtomicFile_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    if (MOONWAKE_IS_APPSTORE_BUILD)
        list(APPEND MOONWAKE_MAC_SOURCES Source/app/LibraryFileAccess_mac.mm Source/plugins/PluginScanAccess_mac.mm)
        set_source_files_properties(Source/app/LibraryFileAccess_mac.mm Source/plugins/PluginScanAccess_mac.mm
            PROPERTIES COMPILE_FLAGS "-fobjc-arc")
        set(moonwake_sandbox_options
            APP_SANDBOX_ENABLED TRUE
            APP_SANDBOX_OPTIONS com.apple.security.network.client com.apple.security.device.microphone
                com.apple.security.files.user-selected.read-write com.apple.security.files.bookmarks.app-scope)
    endif()
    set_source_files_properties(Source/app/SystemTrackLyrics.mm Source/app/PublicSystemPlayer.mm Source/app/media/MediaChangeObserver.mm
        PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    set(moonwake_player_lyrics_entitlement com.apple.security.automation.apple-events)
    set(moonwake_player_lyrics_permission
        SEND_APPLE_EVENTS_PERMISSION_ENABLED TRUE
        SEND_APPLE_EVENTS_PERMISSION_TEXT "Moonwake reads song details, progress and lyrics from your chosen music player and sends playback controls when you use System audio.")
    if (NOT MOONWAKE_IS_APPSTORE_BUILD)
        set(MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER ON)
        list(APPEND MOONWAKE_MAC_SOURCES Source/app/PrivateSystemPlayer.mm)
        set_source_files_properties(Source/app/PrivateSystemPlayer.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    endif()
endif()

option(MOONWAKE_OBJECT_AUDIO "Enable OpenObjectAudio AC-3 and E-AC-3 presentations" OFF)
if (APPLE)
    include(cmake/MacObjectAudio.cmake)
endif()
if (MOONWAKE_IS_APPSTORE_BUILD AND MOONWAKE_OBJECT_AUDIO AND (NOT APPLE OR MOONWAKE_RELEASE_BUILD))
    message(FATAL_ERROR "App Store object decoding is available only for local macOS evaluation. See docs/object-audio-packaging.md for release clearance.")
endif()
if (MOONWAKE_OBJECT_AUDIO)
    find_package(OpenObjectAudio 0.3.0 EXACT CONFIG REQUIRED)
    # Named layouts can be added without changing the SDK version or ABI minor.
    include(CMakePushCheckState)
    include(CheckCXXSourceCompiles)
    cmake_push_check_state(RESET)
    set(CMAKE_REQUIRED_LIBRARIES OOA::ooa)
    unset(MOONWAKE_OOA_HAS_916 CACHE)
    check_cxx_source_compiles("#include <ooa/ooa.h>
        int main() { return OOA_9_1_6; }" MOONWAKE_OOA_HAS_916)
    unset(MOONWAKE_OOA_HAS_716_914 CACHE)
    check_cxx_source_compiles("#include <ooa/ooa.h>
        int main() { return OOA_7_1_6 == OOA_9_1_4; }" MOONWAKE_OOA_HAS_716_914)
    cmake_pop_check_state()
    set_property(SOURCE Source/audio/ObjectAudioReader.cpp Tests/ObjectAudioPlaybackTests.cpp Tests/NativeHeadphoneTests.cpp Tests/ConsoleMixerTests.cpp Tests/SourceTapTests.cpp
        APPEND PROPERTY COMPILE_DEFINITIONS MOONWAKE_OOA_HAS_916=$<BOOL:${MOONWAKE_OOA_HAS_916}>
        MOONWAKE_OOA_HAS_716_914=$<BOOL:${MOONWAKE_OOA_HAS_716_914}>)
    file(READ "${OpenObjectAudio_NOTICES_DIR}/manifest.json" ooa_manifest)
    string(JSON backend GET "${ooa_manifest}" EAC3)
    if(NOT backend STREQUAL "native")
        message(FATAL_ERROR "Moonwake requires the native OpenObjectAudio decoder")
    endif()
    add_library(MoonwakeContainers STATIC
        ThirdParty/OpenObjectAudio/src/container/iso_audio.cpp
        ThirdParty/OpenObjectAudio/src/container/iso_fragments.cpp
        ThirdParty/OpenObjectAudio/src/container/matroska_audio.cpp)
    target_compile_features(MoonwakeContainers PUBLIC cxx_std_20)
    target_include_directories(MoonwakeContainers SYSTEM PUBLIC ThirdParty/OpenObjectAudio/src
        PRIVATE ThirdParty/OpenObjectAudio/include)
    if(APPLE)
        get_target_property(ooa_binary OOA::ooa LOCATION)
        include(cmake/CheckMacOSDeployment.cmake)
        moonwake_check_macos_deployment("${ooa_binary}")
        target_sources(MoonwakeContainers PRIVATE ThirdParty/libwebm/mkvparser/mkvparser.cc
            ThirdParty/libwebm/mkvparser/mkvreader.cc)
        target_include_directories(MoonwakeContainers SYSTEM PUBLIC ThirdParty/libwebm)
    endif()
    set(MOONWAKE_DEMUX_SOURCE Source/audio/ObjectAudioInput.cpp Source/audio/TrueHDAudioReader.cpp)
    if (APPLE)
        set(movie_sources Source/app/MovieVideo.mm Source/app/MoviePresentation.mm)
        set_source_files_properties(${movie_sources} PROPERTIES COMPILE_FLAGS "-fobjc-arc")
        list(APPEND MOONWAKE_DESKTOP_PLATFORM_SOURCES ${movie_sources})
        target_link_libraries(MoonwakeContainers INTERFACE "-framework VideoToolbox" "-framework CoreVideo")
    endif()
endif()

set(MOONWAKE_MUSIC_SOURCE_FILES
    Source/audio/ObjectAudioReader.cpp
    Source/audio/ObjectScene.cpp
    ${MOONWAKE_DEMUX_SOURCE}
    Source/app/PlayerMusicSources.cpp
    Source/library/CatalogueThumbnails.cpp
    Source/library/OnlineMusicCatalog.cpp
    Source/library/WebDavLibraryImport.cpp
    Source/app/RemotePlaybackService.cpp
    Source/sources/RemoteAudioCache.cpp
    Source/sources/RemoteAudioInputStream.cpp
    Source/sources/TrackSource.cpp
    Source/sources/SourceHttp.cpp
    Source/sources/WebDavClient.cpp
    Source/sources/WebDavOfflineStore.cpp
    Source/sources/MusicSourceStore.cpp
    ${MOONWAKE_SOURCE_CREDENTIALS}
)

if (MOONWAKE_IS_APPSTORE_BUILD)
    list(APPEND MOONWAKE_MUSIC_SOURCE_FILES Source/sources/MusicSourceRuntime_disabled.cpp)
else()
    list(APPEND MOONWAKE_MUSIC_SOURCE_FILES Source/sources/MusicSourceRuntime.cpp ${MOONWAKE_SOURCE_RESULT})
    if (APPLE)
        list(APPEND MOONWAKE_MUSIC_SOURCE_FILES Source/sources/MusicAccountClient.cpp Source/sources/MusicAccountAdapter.cpp
            Source/sources/MusicAccountQR.mm Source/ui/PlaylistWebsite_mac.mm Source/library/WebsiteTrackPage.cpp)
        set_source_files_properties(Source/sources/MusicAccountQR.mm Source/ui/PlaylistWebsite_mac.mm Tests/MusicAccountQRTests.mm
            PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    endif()
endif()

enable_testing()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Source files and narrow string literals use UTF-8 regardless of the Windows code page.
if (MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>")
endif()

include(cmake/PreparePatchedJuce.cmake)
moonwake_prepare_patched_juce(MOONWAKE_JUCE_DIR)
add_subdirectory("${MOONWAKE_JUCE_DIR}" "${MOONWAKE_JUCE_DIR_BINARY_DIR}")

add_library(MoonwakeEbur128 STATIC ThirdParty/libebur128/ebur128.c)
target_include_directories(MoonwakeEbur128 PUBLIC ThirdParty/libebur128)
set_target_properties(MoonwakeEbur128 PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED YES)
if (WIN32)
    target_include_directories(MoonwakeEbur128 SYSTEM PRIVATE ThirdParty/libebur128/queue)
endif()
if (MSVC)
    target_compile_definitions(MoonwakeEbur128 PRIVATE _USE_MATH_DEFINES)
endif()


file(GLOB_RECURSE MOONWAKE_SKIN_RESOURCE_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Skins/*"
)
list(SORT MOONWAKE_SKIN_RESOURCE_FILES)
set(MOONWAKE_SKIN_RESOURCE_INDEX "")
foreach(resource_file IN LISTS MOONWAKE_SKIN_RESOURCE_FILES)
    file(RELATIVE_PATH resource_path
        "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Skins" "${resource_file}")
    string(APPEND MOONWAKE_SKIN_RESOURCE_INDEX "${resource_path}\n")
endforeach()
set(MOONWAKE_SKIN_RESOURCE_INDEX_FILE
    "${CMAKE_CURRENT_BINARY_DIR}/generated/MoonwakeSkinPaths.txt")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(WRITE "${MOONWAKE_SKIN_RESOURCE_INDEX_FILE}"
    "${MOONWAKE_SKIN_RESOURCE_INDEX}")

juce_add_binary_data(MoonwakeSkinResources
    NAMESPACE MoonwakeSkinResources
    HEADER_NAME MoonwakeSkinResources.h
    SOURCES
        "${MOONWAKE_SKIN_RESOURCE_INDEX_FILE}"
        ${MOONWAKE_SKIN_RESOURCE_FILES}
)
file(GLOB MOONWAKE_LANGUAGE_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Languages/*.*.json")
juce_add_binary_data(MoonwakeLanguages
    HEADER_NAME MoonwakeLanguages.h
    NAMESPACE MoonwakeLanguages
    SOURCES ${MOONWAKE_LANGUAGE_FILES})

juce_add_binary_data(MoonwakeArtworkResources
    NAMESPACE MoonwakeArtworkData
    HEADER_NAME MoonwakeArtworkResources.h
    SOURCES
        Resources/Artwork/Tape/asset-contract.json
        Resources/Artwork/Tape/tape_deck_lower_engagement_atlas.png
        Resources/Artwork/Tape/tape_front_kit_engagement_atlas.png
        Resources/Artwork/Tape/tape_plate_left_atlas.png
        Resources/Artwork/Tape/tape_plate_right_atlas.png
        Resources/Artwork/Tape/tape_hub_left_atlas.png
        Resources/Artwork/Tape/tape_hub_right_atlas.png
        Resources/Artwork/Tape/tape_pack_top_left.png
        Resources/Artwork/Tape/tape_pack_top_right.png
        Resources/Artwork/Tape/tape_pack_side_left.png
        Resources/Artwork/Tape/tape_pack_side_right.png
        Resources/Artwork/Tape/tape_rear_material_left.png
        Resources/Artwork/Tape/tape_rear_material_right.png
        Resources/Artwork/Tape/startup/startup-contract.json
        Resources/Artwork/Tape/startup/tape_deck_lower_startup.png
        Resources/Artwork/Tape/startup/tape_front_kit_startup.png
        Resources/Artwork/Tape/startup/tape_plate_left_atlas_startup.png
        Resources/Artwork/Tape/startup/tape_plate_right_atlas_startup.png
        Resources/Artwork/Tape/startup/tape_hub_left_atlas_startup.png
        Resources/Artwork/Tape/startup/tape_hub_right_atlas_startup.png
        Resources/Artwork/Tape/startup/tape_pack_top_left_startup.png
        Resources/Artwork/Tape/startup/tape_pack_top_right_startup.png
        Resources/Artwork/Tape/startup/tape_pack_side_left_startup.png
        Resources/Artwork/Tape/startup/tape_pack_side_right_startup.png
        Resources/Artwork/Tape/startup/tape_rear_material_left_startup.png
        Resources/Artwork/Tape/startup/tape_rear_material_right_startup.png
        Resources/Artwork/Tape/tape_panel.png
        Resources/Artwork/Tape/startup/tape_panel_startup.png
        Resources/Artwork/Vinyl/plinth.png
        Resources/Artwork/Vinyl/pressing.png
        Resources/Artwork/Vinyl/tonearm.png
        Resources/Artwork/Vinyl/startcap.png
)

target_compile_definitions(MoonwakeSkinResources
    INTERFACE MOONWAKE_VERSION="${PROJECT_VERSION}"
)

# Only processes that instantiate third-party plug-ins need these exceptions.
set(moonwake_plugin_entitlements com.apple.security.cs.disable-library-validation)
if (APPLE AND NOT MOONWAKE_IS_APPSTORE_BUILD)
    list(APPEND moonwake_plugin_entitlements com.apple.security.cs.allow-unsigned-executable-memory)
    set(moonwake_plugin_runtime HARDENED_RUNTIME_ENABLED TRUE
        HARDENED_RUNTIME_OPTIONS ${moonwake_plugin_entitlements})
endif()

function(moonwake_add_plugin_helper target bundle_suffix launch_mode)
    juce_add_gui_app(${target}
        COMPANY_NAME "Sam Kuler"
        COMPANY_COPYRIGHT "Moonwake — by Sam Kuler"
        BUNDLE_ID "com.samkuler.moonwake.${bundle_suffix}"
        PRODUCT_NAME "${target}"
        VERSION "${PROJECT_VERSION}"
        BUILD_VERSION "${PROJECT_VERSION}"
        APP_SANDBOX_ENABLED ${MOONWAKE_IS_APPSTORE_BUILD}
        APP_SANDBOX_INHERIT ${MOONWAKE_IS_APPSTORE_BUILD}
        ${moonwake_plugin_runtime}
        PLIST_TO_MERGE "<plist><dict><key>${launch_mode}</key><true/></dict></plist>"
    )
    target_sources(${target} PRIVATE ${ARGN})
    target_include_directories(${target} PRIVATE Source)
    target_compile_definitions(${target} PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_PLUGINHOST_AU=$<BOOL:${APPLE}>
        JUCE_PLUGINHOST_VST3=1
    )
    target_link_libraries(${target}
        PRIVATE juce::juce_audio_processors juce::juce_gui_basics
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags
    )
    if (APPLE)
        target_link_libraries(${target} PRIVATE "-framework CoreAudioKit")
        if (MOONWAKE_IS_APPSTORE_BUILD)
            target_sources(${target} PRIVATE Source/plugins/PluginScanAccess_mac.mm)
            target_compile_definitions(${target} PRIVATE MOONWAKE_DISTRIBUTION_APPSTORE=1)
        endif()
    endif()
endfunction()

moonwake_add_plugin_helper(MoonwakePluginScanner scanner LSBackgroundOnly
    Source/plugins/PluginScannerMain.cpp Source/plugins/PluginScannerWorker.cpp)
set(moonwake_plugin_helpers MoonwakePluginScanner)
if (APPLE)
    # The host can show a native editor without a separate Dock icon.
    moonwake_add_plugin_helper(MoonwakePluginHost plugin-host LSUIElement Source/plugins/PluginHostMain.cpp)
    list(APPEND moonwake_plugin_helpers MoonwakePluginHost)
endif()

if (APPLE AND NOT MOONWAKE_IS_APPSTORE_BUILD)
    add_executable(MoonwakeMediaSession MACOSX_BUNDLE
        Source/app/media/MediaSessionMain.mm Source/app/media/MediaSessionReader.mm Source/app/media/MediaChangeObserver.mm)
    set_target_properties(MoonwakeMediaSession PROPERTIES
        BUNDLE_EXTENSION xpc
        XCODE_PRODUCT_TYPE com.apple.product-type.xpc-service
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Source/app/media/MediaSessionInfo.plist.in"
        OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
    set_source_files_properties(Source/app/media/MediaSessionReader.mm Source/app/media/MediaSessionMain.mm
        PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(MoonwakeMediaSession PRIVATE "-framework AppKit")

    set(moonwake_source_api_version "1.6.0")
    set_property(SOURCE Source/ui/HelpTopics.cpp Source/sources/SourceScriptBridge.mm APPEND PROPERTY
        COMPILE_DEFINITIONS MOONWAKE_SOURCE_API_VERSION="${moonwake_source_api_version}")
    set(guide_source "${CMAKE_CURRENT_SOURCE_DIR}/docs/music-source-api.md")
    set(account_example "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/MoonwakeAccount.js")
    set(feeds_example "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/MoonwakeAccountFeeds.js")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${guide_source}" "${account_example}" "${feeds_example}")
    file(READ "${guide_source}" guide_body)
    file(READ "${account_example}" account_source)
    file(READ "${feeds_example}" feeds_source)
    string(APPEND guide_body "\n## 账号扩展示例\n\n### 个人歌单、喜欢与推荐\n\n```js\n${feeds_source}```\n"
                             "\n### 基础歌单适配器\n\n```js\n${account_source}```\n")
    set(guide_reference "${CMAKE_CURRENT_BINARY_DIR}/generated/MusicSourceAPI.md")
    set(guide_version "${PROJECT_VERSION}")
    if (NOT MOONWAKE_RELEASE_BUILD)
        string(APPEND guide_version "-dev")
    endif()
    file(CONFIGURE OUTPUT "${guide_reference}"
        CONTENT "Moonwake ${guide_version} · Source API ${moonwake_source_api_version} · macOS\n\n${guide_body}" @ONLY)
    set(guide_files "${guide_reference}" "${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/MoonwakeLyrics.js")
    set_source_files_properties(${guide_files} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/ExtensionGuide")
    juce_add_gui_app(MoonwakeSourceRunner
        COMPANY_NAME "Sam Kuler" BUNDLE_ID "com.samkuler.moonwake.source-runner"
        PRODUCT_NAME "MoonwakeSourceRunner" VERSION "${PROJECT_VERSION}"
        PLIST_TO_MERGE "<plist><dict><key>LSBackgroundOnly</key><true/><key>NSAppTransportSecurity</key><dict><key>NSAllowsLocalNetworking</key><true/></dict></dict></plist>")
    juce_add_binary_data(MoonwakeSourceBridgeResource NAMESPACE MoonwakeSourceBridgeResource
        HEADER_NAME MoonwakeSourceBridgeResource.h SOURCES Source/sources/SourceScriptBridge.js)
    target_sources(MoonwakeSourceRunner PRIVATE Source/sources/SourceScriptMain.mm
        Source/sources/SourceScriptUtilities.mm Source/sources/SourceScriptBridge.mm Source/sources/SourceHttp.cpp)
    target_include_directories(MoonwakeSourceRunner PRIVATE Source)
    set_target_properties(MoonwakeSourceRunner PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
    set_source_files_properties(Source/sources/SourceScriptMain.mm Source/sources/SourceScriptUtilities.mm
        Source/sources/SourceScriptBridge.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_compile_definitions(MoonwakeSourceRunner PRIVATE JUCE_USE_CURL=0)
    target_link_libraries(MoonwakeSourceRunner PRIVATE juce::juce_core MoonwakeSourceBridgeResource
        "-framework JavaScriptCore" "-framework Foundation" "-framework Security" z ${MOONWAKE_SOURCE_HTTP_LIBRARIES})
endif()

juce_add_plugin(MoonwakeHostingFixture
    COMPANY_NAME "Sam Kuler"
    COMPANY_COPYRIGHT "Moonwake — by Sam Kuler"
    BUNDLE_ID "com.samkuler.moonwake.hosting-fixture"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    PLUGIN_MANUFACTURER_CODE Smkl
    PLUGIN_CODE Mwfx
    FORMATS VST3
    PRODUCT_NAME "Moonwake Hosting Fixture"
)

target_sources(MoonwakeHostingFixture
    PRIVATE
        Tests/fixtures/plugins/MoonwakeHostingFixtureProcessor.cpp
        Tests/fixtures/plugins/MoonwakeHostingFixtureProcessor.h
)
target_include_directories(MoonwakeHostingFixture PRIVATE Tests/fixtures/plugins)
target_compile_definitions(MoonwakeHostingFixture
    PUBLIC JUCE_VST3_CAN_REPLACE_VST2=0
)
target_link_libraries(MoonwakeHostingFixture
    PRIVATE juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags
)

set(MOONWAKE_SOURCES
    ${MOONWAKE_DESKTOP_PLATFORM_SOURCES}
    Source/i18n/TranslationManager.cpp
    Source/app/DesktopIntegration.cpp
    Source/app/UpdateService.cpp
    Source/app/VideoAssociations.cpp
    Source/library/SearchHistory.cpp
    Source/ui/DesktopLyricsWindow.cpp
    Source/ui/MainDailyListening.cpp
    Source/app/SupportDiagnostics.cpp
    Source/ui/HelpTopics.cpp
    Source/ui/HelpPanel.cpp
    Source/ui/MainSupport.cpp
    ${MOONWAKE_MAC_SOURCES}
    ${MOONWAKE_NOW_PLAYING_SOURCE}
    ${MOONWAKE_MUSIC_SOURCE_FILES}
    Source/app/ProductPaths.cpp
    Source/app/PlaybackCoordinator.cpp
    Source/app/PlaybackCheckpoint.cpp
    Source/app/PlayerController.cpp
    Source/app/PlayerOutputPolicy.cpp
    Source/app/PlayerLoudness.cpp
    Source/app/PlayerLibraryActions.cpp
    Source/app/PlayerMusicDirectories.cpp
    Source/app/PlayerPresets.cpp
    Source/app/AutoSaveScheduler.cpp
    Source/app/NowPlayingCoordinator.cpp
    Source/app/SystemNowPlayingService.cpp
    Source/app/SystemTrackLyrics.cpp
    ${MOONWAKE_SYSTEM_PLAYBACK_SOURCE}
    Source/audio/SystemPlaybackTransport.cpp
    Source/audio/AudioEngine.cpp
    Source/audio/SourceMonitor.cpp
    Source/audio/ConsoleGraph.cpp
    Source/audio/ConsoleStripProcessor.cpp
    Source/audio/AudioFormatName.cpp
    Source/audio/ExclusiveOutput.cpp
    Source/audio/DopOutput.cpp
    Source/audio/AudioTrackRange.cpp
    Source/audio/DsdAudioFormat.cpp
    Source/audio/LiveAudioInput.cpp
    Source/audio/LiveAudioCapture.cpp
    Source/audio/LiveAudioRoute_windows.cpp
    Source/audio/OutputMeter.cpp
    Source/audio/AudioVisualiser.cpp
    Source/audio/VisualiserFrequencyScale.cpp
    Source/audio/LoudnessNormalization.cpp
    Source/audio/LoudnessComparison.cpp
    Source/audio/OutputCalibrationProcessor.cpp
    Source/audio/GaplessAudioSource.cpp
    Source/audio/SongTransition.cpp
    Source/audio/ChannelRouter.cpp
    Source/audio/ChannelMappedAudioSource.cpp
    Source/audio/EffectGraph.cpp
    Source/audio/PluginReconfigurationTransition.cpp
    Source/audio/OutputLayout.cpp
    Source/lyrics/LyricsDocument.cpp
    Source/lyrics/LyricsService.cpp
    Source/lyrics/ExternalLyricsLookup.cpp
    Source/library/TrackTagReader.cpp
    Source/library/TrackMetadataReader.cpp
    Source/library/LoudnessScanService.cpp
    Source/library/ArtworkExtractor.cpp
    Source/library/ArtworkStore.cpp
    Source/library/LibraryProjection.cpp
    Source/library/MusicLibrary.cpp
    Source/library/RecordingVersions.cpp
    Source/library/LibraryMaintenance.cpp
    Source/library/ListeningStats.cpp
    Source/library/CueSheet.cpp
    Source/library/SmartPlaylistRules.cpp
    Source/library/MusicDirectoryScanService.cpp
    Source/playlist/PlaylistFile.cpp
    Source/playlist/SpotifyPlaylistFile.cpp
    Source/library/LibraryFilter.cpp
    Source/library/LibraryReadBatch.cpp
    Source/library/LibraryImportService.cpp
    Source/library/LibraryRestore.cpp
    Source/playlist/TrackFileIdentity.cpp
    Source/playlist/PlaylistModel.cpp
    Source/plugins/EffectChainState.cpp
    Source/plugins/PluginFilter.cpp
    Source/plugins/PluginManager.cpp
    Source/plugins/IsolatedPluginInstance.cpp
    Source/plugins/PluginScanProcess.cpp
    Source/state/AppStateStore.cpp
    Source/state/ListeningContext.cpp
    Source/state/SessionBackup.cpp
    Source/state/ConsoleSerialization.cpp
    Source/app/VisualiserLayout.cpp
    Source/state/VisualiserPreferences.cpp
    Source/state/ListeningPresets.cpp
    Source/state/ListeningPresetStore.cpp
    Source/state/EffectChainSerialization.cpp
    Source/state/StateSaveService.cpp
    Source/state/StateRestoreService.cpp
    Source/skin/SkinCompatibilityChecker.cpp
    Source/skin/SkinBuiltInPackages.cpp
    Source/skin/SkinCompiler.cpp
    Source/skin/SkinInstaller.cpp
    Source/skin/SkinManager.cpp
    Source/skin/SkinRegistry.cpp
    Source/skin/SkinSession.cpp
    Source/skin/PlayerComponentCatalog.cpp
    Source/skin/SkinComponentBindings.cpp
    Source/skin/SkinDiagnostic.cpp
    Source/skin/SkinExpression.cpp
    Source/skin/SkinLayoutCompiler.cpp
    Source/skin/SkinLayoutDefinition.cpp
    Source/skin/SkinLayoutEngine.cpp
    Source/skin/SkinManifest.cpp
    Source/skin/SkinPackage.cpp
    Source/skin/SkinAssetCache.cpp
    Source/skin/SkinFontResolver.cpp
    Source/skin/SkinAnimationEngine.cpp
    Source/skin/SkinRenderCompiler.cpp
    Source/skin/SkinRowLayout.cpp
    Source/skin/SkinControlStyle.cpp
    Source/skin/SkinRenderDefinition.cpp
    Source/skin/SkinRenderer.cpp
    Source/skin/SkinSchemaRegistry.cpp
    Source/skin/SkinSchemaValidator.cpp
    Source/skin/SkinTokenStore.cpp
    Source/skin/SkinValue.cpp
    Source/ui/PluginEditorHost.cpp
    Source/ui/EffectRackLayout.cpp
    Source/ui/PluginFilterControls.cpp
    Source/ui/JuceSkinAdapter.cpp
    Source/ui/SkinEffectChainViewport.cpp
    Source/ui/SkinLayoutHost.cpp
    Source/ui/MusicLibraryPanel.cpp
    Source/ui/MainDiscovery.cpp
    Source/ui/ListeningHomePanel.cpp
    Source/ui/ListeningProfileMenu.cpp
    Source/ui/GlobalSearchPanel.cpp
    Source/ui/RecordingVersionDisplay.cpp
    Source/ui/OnlineMusicPanel.cpp
    Source/ui/settings/MusicSourcesPanel.cpp
    Source/ui/SmartPlaylistEditor.cpp
    Source/ui/PlaylistImportReview.cpp
    Source/ui/LibraryMetadataEditor.cpp
    Source/ui/SignalPath.cpp
    Source/ui/MainDop.cpp
    Source/ui/SignalPathMenu.cpp
    Source/ui/settings/MusicDirectoriesPanel.cpp
    Source/ui/PlaylistGridComponent.cpp
    Source/ui/SkinTableListBox.cpp
    Source/ui/settings/AudioSettingsPanel.cpp
    Source/ui/settings/PluginSettingsPanel.cpp
    Source/ui/settings/SkinLibraryPanel.cpp
    Source/ui/settings/DailyListeningSettingsPanel.cpp
    Source/ui/settings/LyricsAppearancePanel.cpp
    Source/ui/settings/LyricsFontPicker.cpp
    Source/ui/settings/LyricsFontPreview.cpp
    Source/ui/AlbumArtworkComponent.cpp
    Source/ui/ArtworkScene.cpp
    Source/ui/ArtworkTapePanel.cpp
    Source/ui/TapeMachineArtwork.cpp
    Source/ui/CurrentArtwork.cpp
    Source/ui/MainComponent.cpp
    Source/ui/MainListening.cpp
    Source/ui/NowPlayingFormatDisplay.cpp
    Source/ui/PlayerWindow.cpp
    Source/ui/OutputMixerComponent.cpp
    Source/ui/ConsoleKnob.cpp
    Source/ui/InteractiveEqDisplay.cpp
    Source/ui/ConsoleInsertParameters.cpp
    Source/ui/ConsoleInspectorComponent.cpp
    Source/ui/ConsoleStripComponent.cpp
    Source/ui/ConsoleMixerComponent.cpp
    Source/ui/SpeakerRoomComponent.cpp
    Source/ui/SpatialSpeakerSetup.cpp
    Source/ui/ObjectInspector.cpp
    Source/ui/SpatialRoomView.cpp
    Source/ui/SpatialControls.cpp
    Source/ui/SpatialSourceOverlay.cpp
    Source/ui/OutputCalibrationComponent.cpp
    Source/ui/PresetControls.cpp
    Source/ui/LoudnessControls.cpp
    Source/ui/LyricsComponent.cpp
    Source/ui/AudioVisualiserComponent.cpp
    Source/ui/AudioVisualiserToolbar.cpp
    Source/ui/AudioVisualiserDisplay.cpp
    Source/ui/AudioVisualiserFeed.cpp
    Source/ui/AudioVisualiserDashboard.cpp
    Source/ui/AudioVisualiserMenus.cpp
    Source/ui/AudioVisualiserSpatial.cpp
    Source/ui/AudioVisualiserWindow.cpp
    Source/ui/OutputStageComponent.cpp
    Source/ui/SkinFallbackDiagnostic.cpp
)

set(moonwake_movie_extensions "")
if (APPLE AND MOONWAKE_OBJECT_AUDIO)
    set(moonwake_movie_extensions "<string>mkv</string><string>mov</string><string>mp4</string>")
endif()

include(cmake/MacUpdater.cmake)

juce_add_gui_app(Moonwake
    COMPANY_NAME "Sam Kuler"
    COMPANY_COPYRIGHT "Moonwake — by Sam Kuler"
    BUNDLE_ID "com.samkuler.moonwake"
    PRODUCT_NAME "Moonwake"
    ICON_BIG "Resources/AppIcon.svg"
    VERSION "${PROJECT_VERSION}"
    BUILD_VERSION "${PROJECT_VERSION}"
    HARDENED_RUNTIME_ENABLED TRUE
    HARDENED_RUNTIME_OPTIONS ${moonwake_plugin_entitlements} com.apple.security.device.audio-input ${moonwake_player_lyrics_entitlement}
    ${moonwake_sandbox_options}
    ${moonwake_player_lyrics_permission}
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Moonwake uses your microphone or audio interface for live input monitoring and effects."
    PLIST_TO_MERGE "<plist><dict>
        ${moonwake_updater_plist}
        <key>NSMotionUsageDescription</key>
        <string>Moonwake uses headphone motion to keep the sound field in place as you turn your head.</string>
        <key>NSAudioCaptureUsageDescription</key>
        <string>Moonwake processes system audio through your effect chain and plays it through your selected output.</string>
        <key>NSLocalNetworkUsageDescription</key>
        <string>Moonwake connects to the WebDAV music servers you configure on your local network.</string>
        <key>NSAppTransportSecurity</key>
        <dict>
            <key>NSAllowsLocalNetworking</key>
            <true/>
        </dict>
        <key>CFBundleDocumentTypes</key>
        <array><dict>
            <key>CFBundleTypeExtensions</key>
            <array>
                <string>wav</string><string>aiff</string><string>aif</string>
                <string>cue</string><string>dsf</string><string>dff</string>
                <string>mp3</string><string>flac</string><string>m4a</string>
                <string>aac</string><string>alac</string><string>caf</string><string>ogg</string>
                ${moonwake_movie_extensions}
            </array>
            <key>CFBundleTypeName</key><string>Audio files</string>
            <key>CFBundleTypeRole</key><string>Viewer</string>
            <key>LSHandlerRank</key><string>Alternate</string>
        </dict></array>
    </dict></plist>"
)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Resources/AppIcon.svg")
if (APPLE)
    # macOS displays privacy prompts in the system-selected app language.
    foreach(locale IN ITEMS en zh-Hans ja ko es fr)
        set(usage_strings "Resources/macOS/${locale}.lproj/InfoPlist.strings")
        target_sources(Moonwake PRIVATE "${usage_strings}")
        set_source_files_properties("${usage_strings}" PROPERTIES
            MACOSX_PACKAGE_LOCATION "Resources/${locale}.lproj")
        # A resource-only edit must rerun POST_BUILD signing after the bundle copy finishes.
        set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${usage_strings}"
            "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/${locale}.lproj/InfoPlist.strings")
    endforeach()
    # Copy updated artwork into the bundle before the link step signs it.
    get_target_property(MOONWAKE_ICON_FILE Moonwake JUCE_ICON_FILE)
    get_filename_component(MOONWAKE_ICON_NAME "${MOONWAKE_ICON_FILE}" NAME)
    set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/Resources/AppIcon.svg"
        "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/${MOONWAKE_ICON_NAME}")
endif()

target_sources(Moonwake
    PRIVATE
        Source/Main.cpp
        ${MOONWAKE_SOURCES}
        ${MOONWAKE_MAC_APP_SOURCES}
)
moonwake_add_spatial_audio(Moonwake)
if (APPLE AND MOONWAKE_SIGNED_CHECKS)
    target_sources(Moonwake PRIVATE Tests/SignedBundleChecks.mm)
    set_property(SOURCE Source/Main.cpp APPEND PROPERTY COMPILE_DEFINITIONS MOONWAKE_SIGNED_CHECKS=1)
    set_source_files_properties(Tests/SignedBundleChecks.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
endif()

if (APPLE)
    set(MOONWAKE_BUNDLED_LICENSES_DIR "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/licenses")
else()
    set(MOONWAKE_BUNDLED_LICENSES_DIR "$<TARGET_FILE_DIR:Moonwake>/licenses")
endif()
set(MOONWAKE_APPSTORE_NOTICES_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Licenses/APPSTORE_THIRD_PARTY_NOTICES.md")
set(MOONWAKE_BUNDLE_NOTICES_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BundleDistributionNotices.cmake")
include("${MOONWAKE_BUNDLE_NOTICES_SCRIPT}")
set(MOONWAKE_KEMAR_NOTICE "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/mit-kemar/NOTICE.txt")
set(MOONWAKE_DISTRIBUTION_NOTICE_INPUTS ${MOONWAKE_SIGNALSMITH_NOTICES}
    "${MOONWAKE_KEMAR_NOTICE}" "${MOONWAKE_BUNDLE_NOTICES_SCRIPT}" "${MOONWAKE_APPSTORE_NOTICES_SOURCE}")
foreach(relative IN LISTS MOONWAKE_JUCE_DEPENDENCY_NOTICES)
    list(APPEND MOONWAKE_DISTRIBUTION_NOTICE_INPUTS "${MOONWAKE_JUCE_DIR}/${relative}")
endforeach()
if (NOT MOONWAKE_IS_APPSTORE_BUILD)
    file(GLOB_RECURSE MOONWAKE_JUCE_PROVENANCE_FILES CONFIGURE_DEPENDS
        "${MOONWAKE_JUCE_DIR_PROVENANCE_DIR}/*")
    list(APPEND MOONWAKE_DISTRIBUTION_NOTICE_INPUTS ${MOONWAKE_JUCE_PROVENANCE_FILES})
endif()
set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS ${MOONWAKE_DISTRIBUTION_NOTICE_INPUTS})
add_custom_command(TARGET Moonwake POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        "-DJUCE_SOURCE_DIR=${MOONWAKE_JUCE_DIR}"
        "-DJUCE_PROVENANCE_DIR=${MOONWAKE_JUCE_DIR_PROVENANCE_DIR}"
        "-DAPPSTORE_NOTICE=${MOONWAKE_APPSTORE_NOTICES_SOURCE}"
        "-DLICENSES_DIR=${MOONWAKE_BUNDLED_LICENSES_DIR}"
        "-DCHANNEL=${MOONWAKE_DISTRIBUTION_CHANNEL_UPPER}"
        -P "${MOONWAKE_BUNDLE_NOTICES_SCRIPT}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${MOONWAKE_KEMAR_NOTICE}" "${MOONWAKE_BUNDLED_LICENSES_DIR}/MIT-KEMAR.txt"
    VERBATIM)

target_include_directories(Moonwake SYSTEM PRIVATE
    ThirdParty/signalsmith-stretch
    ThirdParty/ashaduri-csv-parser/include)
target_include_directories(Moonwake
    PRIVATE
        Source
)

target_compile_definitions(Moonwake
    PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_PLUGINHOST_AU=$<BOOL:${APPLE}>
        JUCE_PLUGINHOST_VST3=1
        JUCE_USE_MP3AUDIOFORMAT=1
        MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER=$<BOOL:${MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER}>
        MOONWAKE_DISTRIBUTION_APPSTORE=$<BOOL:${MOONWAKE_IS_APPSTORE_BUILD}>
)

if (MOONWAKE_OBJECT_AUDIO)
    target_compile_definitions(Moonwake PRIVATE MOONWAKE_OBJECT_AUDIO=1)
    target_link_libraries(Moonwake PRIVATE OOA::ooa MoonwakeContainers)
    if (APPLE)
        string(JSON expected GET "${ooa_manifest}" OpenObjectAudio sha256)
        file(SHA256 "${ooa_binary}" actual)
        if (NOT actual STREQUAL expected)
            message(FATAL_ERROR "Installed OpenObjectAudio library differs from its SDK manifest")
        endif()
        set(core_libraries avcodec avutil)
        moonwake_verify_dylib("${ooa_binary}" libooa.0.dylib)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${OpenObjectAudio_NOTICES_DIR}/manifest.json" "${ooa_binary}")
        set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS "${OpenObjectAudio_NOTICES_DIR}/manifest.json"
            "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/libwebm/LICENSE.TXT"
            "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/libwebm/PATENTS.TXT"
            "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Licenses/OBJECT_AUDIO_NOTICE.md")
        set_target_properties(Moonwake PROPERTIES BUILD_WITH_INSTALL_RPATH TRUE INSTALL_RPATH "@executable_path/../Frameworks")
        add_custom_command(TARGET Moonwake POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Frameworks"
            COMMAND ${CMAKE_COMMAND} -E rm -rf
                "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/licenses/object-audio"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${OpenObjectAudio_NOTICES_DIR}"
                "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/licenses/object-audio"
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/licenses/object-audio/libwebm"
            COMMAND ${CMAKE_COMMAND} -E copy
                "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/libwebm/LICENSE.TXT"
                "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/libwebm/PATENTS.TXT"
                "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/licenses/object-audio/libwebm/"
            COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Licenses/OBJECT_AUDIO_NOTICE.md"
                "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/licenses/object-audio/NOTICE.md"
            COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:OOA::ooa>"
                "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Frameworks/$<TARGET_SONAME_FILE_NAME:OOA::ooa>"
            VERBATIM)
    endif()
elseif (APPLE)
    # Remove the previous configuration's embedded dependency when reusing a build tree.
    add_custom_command(TARGET Moonwake POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Frameworks/libooa.0.dylib"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/licenses/object-audio"
        VERBATIM)
endif()
target_link_libraries(Moonwake
    PRIVATE
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_cryptography
        juce::juce_data_structures
        juce::juce_gui_extra
        juce::juce_animation
        MoonwakeSkinResources
        MoonwakeArtworkResources
        MoonwakeLanguages
        MoonwakeEbur128
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)

add_dependencies(Moonwake ${moonwake_plugin_helpers})

if (APPLE)
    set(moonwake_helpers ${moonwake_plugin_helpers})
    if (TARGET MoonwakeSourceRunner)
        add_dependencies(Moonwake MoonwakeSourceRunner)
        list(APPEND moonwake_helpers MoonwakeSourceRunner)
        target_sources(Moonwake PRIVATE ${guide_files})
    endif()
    set(moonwake_bundle "$<TARGET_BUNDLE_DIR:Moonwake>")
    set(moonwake_helpers_dir "${moonwake_bundle}/Contents/Helpers")
    set(media_service "${moonwake_bundle}/Contents/XPCServices/MoonwakeMediaSession.xpc")
    if (TARGET MoonwakeMediaSession)
        add_dependencies(Moonwake MoonwakeMediaSession)
        set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS
            "$<TARGET_FILE:MoonwakeMediaSession>" "${CMAKE_CURRENT_SOURCE_DIR}/Source/app/media/MediaSessionInfo.plist.in")
        list(APPEND moonwake_embedded_helpers "${media_service}")
        add_custom_command(TARGET Moonwake POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${media_service}"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:MoonwakeMediaSession>" "${media_service}"
            VERBATIM)
    endif()
    get_target_property(MOONWAKE_INFO_PLIST Moonwake MACOSX_BUNDLE_INFO_PLIST)
    get_target_property(moonwake_entitlements Moonwake XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS)
    set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS
        "${MOONWAKE_INFO_PLIST}" "${moonwake_entitlements}")
    target_sources(Moonwake PRIVATE ThirdParty/libebur128/COPYING)
    set_source_files_properties(ThirdParty/ashaduri-csv-parser/LICENSE
        PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/licenses/ashaduri-csv-parser")
    target_sources(Moonwake PRIVATE ThirdParty/ashaduri-csv-parser/LICENSE)
    set_source_files_properties(ThirdParty/libebur128/COPYING PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources/licenses/libebur128")
    target_link_libraries(Moonwake PRIVATE
        LibXml2::LibXml2
        ${MOONWAKE_SOURCE_HTTP_LIBRARIES}
        "-framework Security"
        "-framework AudioToolbox"
        "-framework AppKit"
        "-framework CoreServices"
        "-framework AVFoundation"
        "-framework CoreMedia"
        "-framework CoreImage"
        "-framework UniformTypeIdentifiers"
        "-framework CoreAudioKit"
        "-framework MediaPlayer"
    )
    set(MOONWAKE_SIGNING_IDENTITY "" CACHE STRING
        "Local macOS code signing identity (full certificate name or SHA-1 fingerprint)")
    option(MOONWAKE_ADHOC_SIGN_LOCAL_BUILDS
        "Ad-hoc sign local Moonwake bundles when no signing identity is configured" ON)
    set(moonwake_signer "${MOONWAKE_SIGNING_IDENTITY}")
    if (moonwake_signer STREQUAL "")
        if (MOONWAKE_ADHOC_SIGN_LOCAL_BUILDS)
            set(moonwake_signer "-")
        endif()
    elseif (moonwake_signer STREQUAL "-")
        message(FATAL_ERROR "For ad-hoc signing, leave MOONWAKE_SIGNING_IDENTITY empty.")
    endif()
    if (NOT moonwake_signer STREQUAL "")
        # Xcode's automatic signing would replace the post-build signature and request a timestamp.
        set_target_properties(Moonwake ${moonwake_helpers}
            PROPERTIES XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED NO)
    endif()
    moonwake_configure_mac_updater(Moonwake)
    # Re-run the post-build steps when switching identities in an existing build tree.
    set(moonwake_signing_config "${CMAKE_CURRENT_BINARY_DIR}/generated/MoonwakeSigner.txt")
    file(CONFIGURE OUTPUT "${moonwake_signing_config}" CONTENT "@moonwake_signer@\n" @ONLY)
    set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS "${moonwake_signing_config}")
    foreach(helper IN LISTS moonwake_helpers)
        # Re-embed and re-sign whenever a helper's executable or bundle metadata changes.
        get_target_property(helper_plist ${helper} MACOSX_BUNDLE_INFO_PLIST)
        set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:${helper}>" "${helper_plist}")
        set(helper_bundle "${moonwake_helpers_dir}/${helper}.app")
        list(APPEND moonwake_embedded_helpers "${helper_bundle}")
        add_custom_command(TARGET Moonwake POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${helper_bundle}"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:${helper}>" "${helper_bundle}"
            VERBATIM)
    endforeach()
    # A build directory can have been used for a different channel or an older package.
    add_custom_command(TARGET Moonwake POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${moonwake_bundle}/Contents/Frameworks/MediaRemoteAdapter.framework"
            "${moonwake_bundle}/Contents/Resources/licenses/mediaremote-adapter"
            "${moonwake_bundle}/Contents/Resources/mediaremote-adapter.pl"
        VERBATIM)
    if (MOONWAKE_IS_APPSTORE_BUILD)
        add_custom_command(TARGET Moonwake POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${moonwake_helpers_dir}/MoonwakeSourceRunner.app"
                "${moonwake_bundle}/Contents/Resources/ExtensionGuide"
                "${media_service}"
            VERBATIM)
    endif()
    if (NOT moonwake_signer STREQUAL "")
        set(moonwake_codesign /usr/bin/codesign --force --timestamp=none --sign "${moonwake_signer}")
        if (TARGET MoonwakeMediaSession)
            set_target_properties(MoonwakeMediaSession PROPERTIES XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED NO)
            add_custom_command(TARGET Moonwake POST_BUILD
                COMMAND ${moonwake_codesign} --options runtime "${media_service}" VERBATIM)
        endif()
        set(check_fixture "${moonwake_bundle}/Contents/PlugIns/Moonwake Hosting Fixture.vst3")
        add_custom_command(TARGET Moonwake POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${check_fixture}" VERBATIM)
        if (MOONWAKE_SIGNED_CHECKS AND MOONWAKE_IS_APPSTORE_BUILD)
            add_dependencies(Moonwake MoonwakeHostingFixture_VST3)
            set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:MoonwakeHostingFixture_VST3>")
            add_custom_command(TARGET Moonwake POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_directory "$<TARGET_BUNDLE_DIR:MoonwakeHostingFixture_VST3>" "${check_fixture}"
                COMMAND ${moonwake_codesign} "${check_fixture}" VERBATIM)
        endif()
        if(MOONWAKE_OBJECT_AUDIO)
            add_custom_command(TARGET Moonwake POST_BUILD
                COMMAND ${moonwake_codesign} "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Frameworks/libooa.0.dylib" VERBATIM)
        endif()
        set(plugin_helper_sign_options)
        if (MOONWAKE_IS_APPSTORE_BUILD)
            set(scripting_entitlements "${CMAKE_CURRENT_BINARY_DIR}/generated/MoonwakeStore.entitlements")
            add_custom_command(TARGET Moonwake POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy "${moonwake_entitlements}" "${scripting_entitlements}"
                COMMAND /usr/libexec/PlistBuddy -c "Add :com.apple.security.scripting-targets dict"
                    -c "Add :com.apple.security.scripting-targets:com.apple.Music array"
                    -c "Add :com.apple.security.scripting-targets:com.apple.Music:0 string com.apple.Music.playback"
                    -c "Add :com.apple.security.scripting-targets:com.spotify.client array"
                    -c "Add :com.apple.security.scripting-targets:com.spotify.client:0 string com.spotify.playback"
                    -c "Add :com.apple.security.scripting-targets:com.spotify.client:1 string com.spotify.library"
                    "${scripting_entitlements}"
                VERBATIM)
            set(moonwake_entitlements "${scripting_entitlements}")
        else()
            list(APPEND plugin_helper_sign_options --options runtime)
        endif()
        foreach(helper IN LISTS moonwake_plugin_helpers)
            get_target_property(helper_entitlements ${helper} XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS)
            set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS "${helper_entitlements}")
            add_custom_command(TARGET Moonwake POST_BUILD
                COMMAND ${moonwake_codesign} ${plugin_helper_sign_options} --entitlements "${helper_entitlements}"
                    "${moonwake_helpers_dir}/${helper}.app" VERBATIM)
        endforeach()
        if (TARGET MoonwakeSourceRunner)
            add_custom_command(TARGET Moonwake POST_BUILD
                COMMAND ${moonwake_codesign} --options runtime "${moonwake_helpers_dir}/MoonwakeSourceRunner.app"
                VERBATIM)
        endif()
        add_custom_command(TARGET Moonwake POST_BUILD
            COMMAND ${moonwake_codesign} --options runtime --entitlements "${moonwake_entitlements}" "${moonwake_bundle}"
            VERBATIM)
    endif()
elseif (WIN32)
    add_custom_target(MoonwakeDeployScanner
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Moonwake>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:MoonwakePluginScanner>"
            "$<TARGET_FILE_DIR:Moonwake>/$<TARGET_FILE_NAME:MoonwakePluginScanner>"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Moonwake>/licenses/libebur128"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/libebur128/COPYING"
            "$<TARGET_FILE_DIR:Moonwake>/licenses/libebur128/COPYING"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/libebur128/queue/COPYING"
            "$<TARGET_FILE_DIR:Moonwake>/licenses/libebur128/queue-COPYING"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Moonwake>/licenses/ashaduri-csv-parser"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/ashaduri-csv-parser/LICENSE"
            "$<TARGET_FILE_DIR:Moonwake>/licenses/ashaduri-csv-parser/LICENSE"
        DEPENDS MoonwakePluginScanner
        VERBATIM
    )
    add_dependencies(Moonwake MoonwakeDeployScanner)
endif()

add_executable(MoonwakeTests
        ${MOONWAKE_DESKTOP_PLATFORM_SOURCES}
        Source/i18n/TranslationManager.cpp
        Source/app/DesktopIntegration.cpp
        Source/app/UpdateService.cpp
        Source/app/VideoAssociations.cpp
        Source/library/SearchHistory.cpp
        Source/ui/DesktopLyricsWindow.cpp
        ${MOONWAKE_MAC_SOURCES}
        ${MOONWAKE_NOW_PLAYING_SOURCE}
        ${MOONWAKE_MUSIC_SOURCE_FILES}
        Tests/fixtures/ProductPaths.cpp
        Source/app/SystemNowPlayingService.cpp
        Source/app/SystemTrackLyrics.cpp
        Source/app/PlaybackCoordinator.cpp
        Source/app/PlaybackCheckpoint.cpp
        Source/app/PlayerController.cpp
        Source/app/PlayerOutputPolicy.cpp
        Source/app/PlayerLoudness.cpp
        Source/app/PlayerLibraryActions.cpp
        Source/app/PlayerMusicDirectories.cpp
        Source/app/PlayerPresets.cpp
        ${MOONWAKE_SYSTEM_PLAYBACK_SOURCE}
    Source/audio/SystemPlaybackTransport.cpp
    Source/audio/AudioEngine.cpp
    Source/audio/SourceMonitor.cpp
    Source/audio/ConsoleGraph.cpp
    Source/audio/ConsoleStripProcessor.cpp
        Source/audio/AudioFormatName.cpp
        Source/audio/ExclusiveOutput.cpp
        Source/audio/DopOutput.cpp
        Source/audio/AudioTrackRange.cpp
        Source/audio/DsdAudioFormat.cpp
        Source/audio/LiveAudioInput.cpp
        Source/audio/LiveAudioCapture.cpp
        Source/audio/LiveAudioRoute_windows.cpp
        Source/audio/OutputMeter.cpp
        Source/audio/AudioVisualiser.cpp
        Source/audio/VisualiserFrequencyScale.cpp
        Source/audio/LoudnessNormalization.cpp
        Source/audio/LoudnessComparison.cpp
        Source/audio/OutputCalibrationProcessor.cpp
        Source/audio/GaplessAudioSource.cpp
    Source/audio/SongTransition.cpp
        Source/lyrics/LyricsDocument.cpp
        Source/lyrics/LyricsService.cpp
        Source/lyrics/ExternalLyricsLookup.cpp
        Source/library/TrackTagReader.cpp
        Source/library/TrackMetadataReader.cpp
        Source/library/LoudnessScanService.cpp
        Source/library/ArtworkExtractor.cpp
        Source/library/ArtworkStore.cpp
        Source/library/LibraryProjection.cpp
        Source/library/MusicLibrary.cpp
        Source/library/RecordingVersions.cpp
        Source/library/LibraryMaintenance.cpp
        Source/library/ListeningStats.cpp
        Source/library/CueSheet.cpp
        Source/library/SmartPlaylistRules.cpp
        Source/library/MusicDirectoryScanService.cpp
        Source/playlist/PlaylistFile.cpp
        Source/playlist/SpotifyPlaylistFile.cpp
        Source/library/LibraryFilter.cpp
        Source/library/LibraryReadBatch.cpp
        Source/library/LibraryImportService.cpp
        Source/library/LibraryRestore.cpp
        Source/audio/ChannelRouter.cpp
        Source/audio/ChannelMappedAudioSource.cpp
        Source/audio/EffectGraph.cpp
    Source/audio/PluginReconfigurationTransition.cpp
        Source/playlist/TrackFileIdentity.cpp
        Source/playlist/PlaylistModel.cpp
        Source/plugins/EffectChainState.cpp
        Source/plugins/PluginFilter.cpp
        Source/plugins/PluginManager.cpp
        Source/plugins/IsolatedPluginInstance.cpp
        Source/plugins/PluginScanProcess.cpp
        Source/app/AutoSaveScheduler.cpp
        Source/app/NowPlayingCoordinator.cpp
        Source/audio/OutputLayout.cpp
        Source/state/AppStateStore.cpp
        Source/state/ListeningContext.cpp
        Source/state/SessionBackup.cpp
        Source/state/ConsoleSerialization.cpp
        Source/app/VisualiserLayout.cpp
        Source/state/VisualiserPreferences.cpp
        Source/state/ListeningPresets.cpp
        Source/state/ListeningPresetStore.cpp
        Source/state/EffectChainSerialization.cpp
        Source/state/StateSaveService.cpp
        Source/state/StateRestoreService.cpp
        Source/skin/SkinCompatibilityChecker.cpp
        Source/skin/SkinBuiltInPackages.cpp
        Source/skin/SkinCompiler.cpp
        Source/skin/SkinInstaller.cpp
        Source/skin/SkinManager.cpp
        Source/skin/SkinRegistry.cpp
        Source/skin/SkinSession.cpp
        Source/skin/PlayerComponentCatalog.cpp
        Source/skin/SkinComponentBindings.cpp
        Source/skin/SkinDiagnostic.cpp
        Source/skin/SkinExpression.cpp
        Source/skin/SkinLayoutCompiler.cpp
        Source/skin/SkinLayoutDefinition.cpp
        Source/skin/SkinLayoutEngine.cpp
        Source/skin/SkinManifest.cpp
        Source/skin/SkinPackage.cpp
        Source/skin/SkinAssetCache.cpp
        Source/skin/SkinFontResolver.cpp
        Source/skin/SkinAnimationEngine.cpp
        Source/skin/SkinRenderCompiler.cpp
        Source/skin/SkinRowLayout.cpp
        Source/skin/SkinControlStyle.cpp
        Source/skin/SkinRenderDefinition.cpp
        Source/skin/SkinRenderer.cpp
        Source/skin/SkinSchemaRegistry.cpp
        Source/skin/SkinSchemaValidator.cpp
        Source/skin/SkinTokenStore.cpp
        Source/skin/SkinToolCommands.cpp
        Source/skin/SkinValue.cpp
        Source/ui/PluginEditorHost.cpp
        Source/ui/EffectRackLayout.cpp
        Source/ui/PluginFilterControls.cpp
        Source/ui/JuceSkinAdapter.cpp
        Source/ui/SkinEffectChainViewport.cpp
        Source/ui/SkinLayoutHost.cpp
        Source/ui/MusicLibraryPanel.cpp
        Source/ui/MainDiscovery.cpp
        Source/ui/ListeningHomePanel.cpp
        Source/ui/ListeningProfileMenu.cpp
        Source/ui/GlobalSearchPanel.cpp
        Source/ui/RecordingVersionDisplay.cpp
        Source/ui/OnlineMusicPanel.cpp
        Source/ui/settings/MusicSourcesPanel.cpp
        Source/ui/SmartPlaylistEditor.cpp
        Source/ui/PlaylistImportReview.cpp
        Source/ui/LibraryMetadataEditor.cpp
        Source/ui/SignalPath.cpp
        Source/ui/MainDop.cpp
        Source/ui/SignalPathMenu.cpp
        Source/ui/settings/MusicDirectoriesPanel.cpp
        Source/ui/PlaylistGridComponent.cpp
        Source/ui/SkinTableListBox.cpp
        Source/ui/settings/AudioSettingsPanel.cpp
        Source/ui/settings/PluginSettingsPanel.cpp
        Source/ui/settings/SkinLibraryPanel.cpp
        Source/ui/settings/DailyListeningSettingsPanel.cpp
        Source/ui/settings/LyricsAppearancePanel.cpp
        Source/ui/settings/LyricsFontPicker.cpp
        Source/ui/settings/LyricsFontPreview.cpp
        Source/ui/AlbumArtworkComponent.cpp
        Source/ui/ArtworkScene.cpp
        Source/ui/ArtworkTapePanel.cpp
        Source/ui/TapeMachineArtwork.cpp
        Source/ui/CurrentArtwork.cpp
        Source/ui/NowPlayingFormatDisplay.cpp
        Source/ui/MainComponent.cpp
        Source/ui/MainDailyListening.cpp
        Source/app/SupportDiagnostics.cpp
        Source/ui/HelpTopics.cpp
        Source/ui/HelpPanel.cpp
        Source/ui/MainSupport.cpp
        Source/ui/MainListening.cpp
        Source/ui/OutputMixerComponent.cpp
        Source/ui/ConsoleKnob.cpp
        Source/ui/InteractiveEqDisplay.cpp
        Source/ui/ConsoleInsertParameters.cpp
        Source/ui/ConsoleInspectorComponent.cpp
        Source/ui/ConsoleStripComponent.cpp
        Source/ui/ConsoleMixerComponent.cpp
        Source/ui/SpeakerRoomComponent.cpp
        Source/ui/SpatialSpeakerSetup.cpp
        Source/ui/ObjectInspector.cpp
        Source/ui/SpatialRoomView.cpp
        Source/ui/SpatialControls.cpp
        Source/ui/SpatialSourceOverlay.cpp
        Source/ui/OutputCalibrationComponent.cpp
        Source/ui/PresetControls.cpp
        Source/ui/LoudnessControls.cpp
        Source/ui/LyricsComponent.cpp
        Source/ui/AudioVisualiserComponent.cpp
        Source/ui/AudioVisualiserToolbar.cpp
        Source/ui/AudioVisualiserDisplay.cpp
        Source/ui/AudioVisualiserFeed.cpp
        Source/ui/AudioVisualiserDashboard.cpp
        Source/ui/AudioVisualiserMenus.cpp
        Source/ui/AudioVisualiserSpatial.cpp
        Source/ui/AudioVisualiserWindow.cpp
        Source/ui/OutputStageComponent.cpp
        Source/ui/SkinFallbackDiagnostic.cpp
        Tests/TestMain.cpp
        Tests/TranslationTests.cpp
        Tests/LyricsDocumentTests.cpp
        Tests/LyricsEmbeddedTests.cpp
        Tests/LyricsServiceTests.cpp
        Tests/ExternalLyricsServiceTests.cpp
        Tests/SystemTrackLyricsTests.cpp
        Tests/LyricsComponentTests.cpp
        Tests/LyricsAppearancePanelTests.cpp
        Tests/ListeningPresetsTests.cpp
        Tests/PlayerPresetControllerTests.cpp
        Tests/PresetControlsTests.cpp
        Tests/OutputCalibrationTests.cpp
        Tests/OutputCalibrationComponentTests.cpp
        Tests/SupportDiagnosticsTests.cpp
        Tests/HelpTopicsTests.cpp
        Tests/HelpPanelTests.cpp
        Tests/DailyListeningSettingsTests.cpp
        Tests/DesktopLyricsTests.cpp
        Tests/DesktopServicesTests.cpp
        Tests/SearchHistoryTests.cpp
        Tests/SongTransitionTests.cpp
        Tests/VideoAssociationsTests.cpp
        Tests/AppStateStoreTests.cpp
        Tests/SystemPlaybackTransportTests.cpp
        Tests/SystemPlaybackEngineTests.cpp
        Tests/SystemPlaybackControllerTests.cpp
        Tests/SystemPlaybackSourceTests.cpp
        Tests/SystemPlaybackSettingsTests.cpp
        Tests/AudioEngineTests.cpp
        Tests/ConsoleGraphAudioTests.cpp
        Tests/ConsoleStateTests.cpp
        Tests/ConsoleControllerTests.cpp
        Tests/ConsoleInspectorTests.cpp
        Tests/ConsoleMixerTests.cpp
        Tests/AudioFormatNameTests.cpp
        Tests/QueuePublicationTests.cpp
        Tests/AudioVisualiserComponentTests.cpp
        Tests/AudioVisualiserTests.cpp
        Tests/OutputMeterTests.cpp
        Tests/LoudnessTests.cpp
        Tests/AudioDeviceSettingsTests.cpp
        Tests/ChannelRouterTests.cpp
        Tests/ChannelMappedAudioSourceTests.cpp
        Tests/EffectChainStateTests.cpp
        Tests/EffectGraphTests.cpp
        Tests/PluginEditorHostTests.cpp
        Tests/EffectRackLayoutTests.cpp
        Tests/PlaybackCoordinatorTests.cpp
        Tests/PlaybackCheckpointTests.cpp
        Tests/PlayerComponentCatalogTests.cpp
        Tests/OutputLayoutTests.cpp
        Tests/PlayerLibraryTests.cpp
        Tests/MusicLibraryPanelTests.cpp
        Tests/ListeningDiscoveryTests.cpp
        Tests/ListeningHomeTests.cpp
        Tests/ListeningProfileTests.cpp
        Tests/RadioPlaybackTests.cpp
        Tests/RecordingVersionsTests.cpp
        Tests/PluginIsolationTests.cpp
        Tests/PluginIsolationPreferenceTests.cpp
        Tests/SmartPlaylistEditorTests.cpp
        Tests/MusicDirectoriesPanelTests.cpp
        Tests/PlaylistGridTests.cpp
        Tests/PlayerEffectControllerTests.cpp
        Tests/SkinEffectChainViewportTests.cpp
        Tests/ScrollBarAutoFadeTests.cpp
        Tests/LibraryProjectionTests.cpp
        Tests/SkinEditableComboTests.cpp
        Tests/MusicLibraryTests.cpp
        Tests/SourcePanelMotionTests.cpp
        Tests/UnifiedSourcesTests.cpp
        Tests/SourceHttpTests.cpp
        Tests/MusicSourceTests.cpp
        Tests/RemotePlaybackTests.cpp
        Tests/SmartPlaylistRulesTests.cpp
        Tests/MusicDirectoryScanServiceTests.cpp
        Tests/PlaylistFileTests.cpp
        Tests/DsdAudioFormatTests.cpp
        Tests/ExclusiveOutputTests.cpp
        Tests/DopOutputTests.cpp
        Tests/SignalPathTests.cpp
        Tests/SessionBackupTests.cpp
        Tests/ListeningStatsTests.cpp
        Tests/LibraryMaintenanceTests.cpp
        Tests/CueSheetTests.cpp
        Tests/SpotifyPlaylistFileTests.cpp
        Tests/PlaylistModelTests.cpp
        Tests/PluginManagerTests.cpp
        Tests/PluginFormatIntegrationTests.cpp
        Tests/ProductIdentityTests.cpp
        Tests/SkinCompatibilityTests.cpp
        Tests/SkinIntegrationTests.cpp
        Tests/SkinLayoutHostTests.cpp
        Tests/SkinArtworkStyleTests.cpp
        Tests/SkinDialStyleTests.cpp
        Tests/SkinHostContractTests.cpp
        Tests/SkinListStateTests.cpp
        Tests/SkinReadingStyleTests.cpp
        Tests/SkinSpatialStyleTests.cpp
        Tests/SkinVisualizerStyleTests.cpp
        Tests/SkinManagerTests.cpp
        Tests/SkinDiagnosticTests.cpp
        Tests/SkinExpressionTests.cpp
        Tests/SkinFontResolverTests.cpp
        Tests/SkinManifestTests.cpp
        Tests/SkinLayoutCompilerTests.cpp
        Tests/SkinLayoutEngineTests.cpp
        Tests/SkinPackageTests.cpp
        Tests/SkinRenderCompilerTests.cpp
        Tests/SkinContentClipTests.cpp
        Tests/SkinRendererTests.cpp
        Tests/SkinTextLayoutTests.cpp
        Tests/OutputStageTests.cpp
        Tests/SpatialRoomViewTests.cpp
        Tests/SpatialMotionTests.cpp
        Tests/AppleSpatialMixerTests.cpp
        Tests/MonitorRendererTests.cpp
        Tests/MonitorChainTests.cpp
        Tests/SpatialSpeakersTests.cpp
        Tests/SpatialUpmixTests.cpp
        Tests/SpatialBinauralTests.cpp
        Tests/VirtualSpeakersTests.cpp
        Tests/SpatialHeadphonesTests.cpp
        Tests/HeadphonePlaybackTests.cpp
        Tests/SpatialPlaybackTests.cpp
        Tests/SourceTapTests.cpp
        Tests/SourceMonitorTests.cpp
        Tests/OutputMixerTests.cpp
        Tests/SkinTableListBoxTests.cpp
        Tests/SettingsPanelTests.cpp
        Tests/PluginReconfigurationSettingsTests.cpp
        Tests/SkinVisualIsolationTests.cpp
        Tests/SkinTokenStoreTests.cpp
        Tests/SkinToolTests.cpp
        Tests/TrackMetadataReaderTests.cpp
        Tests/SystemNowPlayingProjectionTests.cpp
        Tests/ArtworkAmbienceTests.cpp
        Tests/ArtworkPresentationTests.cpp
        Tests/FocusedTransportTests.cpp
        Tests/NavigationAlignmentTests.cpp
        Tests/LyricsMultilingualTests.cpp
        Tests/AudioVisualiserInstanceTests.cpp
        Tests/AudioVisualiserDashboardTests.cpp
        Tests/VisualiserChannelTests.cpp
        Tests/VisualiserWorkspaceTests.cpp
        Tests/ArtworkExtractorTests.cpp
        Tests/AutoSaveSchedulerTests.cpp
        Tests/StateSaveServiceTests.cpp
        Tests/StateRestoreServiceTests.cpp
        Tests/LibraryRestoreTests.cpp
        Tests/ArtworkStoreTests.cpp
        Tests/CatalogueThumbnailsTests.cpp
        Tests/LibraryFilterTests.cpp
        Tests/LibraryReadBatchTests.cpp
        Tests/LibraryImportServiceTests.cpp
        Tests/NowPlayingCoordinatorTests.cpp
        Tests/NowPlayingFormatDisplayTests.cpp
)
moonwake_add_spatial_audio(MoonwakeTests)

target_include_directories(MoonwakeTests SYSTEM PRIVATE
    ThirdParty/signalsmith-stretch
    ThirdParty/ashaduri-csv-parser/include)
target_include_directories(MoonwakeTests
    PRIVATE
        Source
)

target_compile_definitions(MoonwakeTests
    PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_PLUGINHOST_AU=$<BOOL:${APPLE}>
        JUCE_PLUGINHOST_VST3=1
        JUCE_MODAL_LOOPS_PERMITTED=1
        MOONWAKE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        JUCE_ENABLE_ALLOCATION_HOOKS=1
        MOONWAKE_TEST_LIVE_CAPTURE=1
        MOONWAKE_PLUGIN_SCANNER_PATH="$<TARGET_FILE:MoonwakePluginScanner>"
        MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER=$<BOOL:${MOONWAKE_ENABLE_MEDIAREMOTE_ADAPTER}>
        MOONWAKE_DISTRIBUTION_APPSTORE=$<BOOL:${MOONWAKE_IS_APPSTORE_BUILD}>
)

if (NOT MOONWAKE_IS_APPSTORE_BUILD)
    set(source_tests Tests/SkinCatalogueStyleTests.cpp Tests/SourceActionHierarchyTests.cpp Tests/MusicSourceRuntimeTests.cpp Tests/OnlineMusicCatalogTests.cpp
        Tests/GlobalSearchTests.cpp Tests/GlobalSearchPanelTests.cpp
        Tests/MusicSourcePageTests.cpp Tests/OnlineCollectionBrowsingTests.cpp Tests/ExternalLyricsLookupTests.cpp)
    if (APPLE)
        list(APPEND source_tests Tests/AccountPlaylistTests.cpp Tests/AccountFeedsTests.cpp Tests/MusicAccountClientTests.cpp Tests/MusicAccountQRTests.mm
            Tests/PlaylistWebsiteTests.mm Tests/WebsiteTrackPageTests.cpp)
        set_source_files_properties(Tests/PlaylistWebsiteTests.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    endif()
    target_sources(MoonwakeTests PRIVATE ${source_tests})
endif()
if (APPLE AND MOONWAKE_IS_APPSTORE_BUILD)
    target_sources(MoonwakeTests PRIVATE Tests/LibraryFileAccessTests.cpp)
endif()
if (TARGET MoonwakeMediaSession)
    target_sources(MoonwakeTests PRIVATE Tests/MediaSessionTests.mm Source/app/media/MediaSessionReader.mm)
    set_source_files_properties(Tests/MediaSessionTests.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
endif()
if (TARGET MoonwakeSourceRunner)
    add_dependencies(MoonwakeTests MoonwakeSourceRunner)
    target_link_libraries(Moonwake PRIVATE "-framework WebKit")
    target_link_libraries(MoonwakeTests PRIVATE "-framework WebKit")
    target_sources(MoonwakeTests PRIVATE ${guide_files})
    set_property(SOURCE ${source_tests} APPEND PROPERTY COMPILE_DEFINITIONS
        MOONWAKE_RUNNER_PATH="$<TARGET_FILE:MoonwakeSourceRunner>")
endif()

get_target_property(MOONWAKE_TEST_VST3_PATH
    MoonwakeHostingFixture_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
target_compile_definitions(MoonwakeTests
    PRIVATE
        JUCE_USE_MP3AUDIOFORMAT=1
        MOONWAKE_TEST_VST3_PATH="${MOONWAKE_TEST_VST3_PATH}"
)

add_dependencies(MoonwakeTests
    ${moonwake_plugin_helpers}
    MoonwakeHostingFixture_VST3
)
if (TARGET MoonwakePluginHost)
    target_compile_definitions(MoonwakeTests PRIVATE MOONWAKE_PLUGIN_HOST_PATH="$<TARGET_FILE:MoonwakePluginHost>")
endif()

if (MOONWAKE_OBJECT_AUDIO)
    if (APPLE)
        target_sources(MoonwakeTests PRIVATE Tests/ObjectAudioPlaybackTests.cpp Tests/ObjectAudioLifecycleTests.cpp
            Tests/ObjectAudioContainerTests.cpp Tests/ObjectSceneTests.cpp Tests/ObjectPlaybackClockTests.cpp
            Tests/NativeHeadphoneTests.cpp Tests/MovieVideoTests.mm)
        add_test(NAME MoonwakeObjectAudio COMMAND MoonwakeTests --object-audio)
        add_test(NAME MoonwakeMovieVideo COMMAND MoonwakeTests --background-filter "Movie video timing")
    endif()
    target_compile_definitions(MoonwakeTests PRIVATE MOONWAKE_OBJECT_AUDIO=1)
    target_link_libraries(MoonwakeTests PRIVATE OOA::ooa MoonwakeContainers)
endif()
target_link_libraries(MoonwakeTests
    PRIVATE
        juce::juce_core
        juce::juce_cryptography
        juce::juce_audio_processors
        juce::juce_audio_formats
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_data_structures
        juce::juce_events
        juce::juce_gui_basics
        juce::juce_animation
        MoonwakeSkinResources
        MoonwakeArtworkResources
        MoonwakeLanguages
        MoonwakeEbur128
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

if (WIN32)
    # C++/WinRT and the desktop SMTC interop are provided by the Windows SDK.
    target_link_libraries(Moonwake PRIVATE windowsapp shcore propsys)
    target_link_libraries(MoonwakeTests PRIVATE windowsapp shcore propsys)
    target_sources(Moonwake PRIVATE Source/app/WindowsApplicationIdentity.cpp)
    target_sources(MoonwakeTests PRIVATE
        Source/app/WindowsApplicationIdentity.cpp
        Tests/WindowsNowPlayingBridgeTests.cpp)
endif()

if (APPLE)
    target_sources(MoonwakeTests PRIVATE Tests/fixtures/VisualiserWindowMac.mm Tests/SystemMediaAssetTests.mm Tests/MenuBarCaptionTests.mm Tests/SkinNativeStyleTests.mm)
    target_sources(MoonwakeTests PRIVATE Tests/HeadTrackingTests.mm)
    set_source_files_properties(Tests/SystemMediaAssetTests.mm Tests/MenuBarCaptionTests.mm Tests/SkinNativeStyleTests.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    # Native popup menus require an application bundle and an active GUI host.
    set_target_properties(MoonwakeTests PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.samkuler.moonwake.tests"
        MACOSX_BUNDLE_BUNDLE_NAME "Moonwake Tests"
    )
    set_source_files_properties(Tests/TestMain.cpp PROPERTIES LANGUAGE OBJCXX)
    set_source_files_properties(Tests/PluginEditorHostTests.cpp PROPERTIES LANGUAGE OBJCXX)
    target_link_libraries(MoonwakeTests PRIVATE
        LibXml2::LibXml2
        ${MOONWAKE_SOURCE_HTTP_LIBRARIES}
        "-framework Security"
        "-framework AudioToolbox"
        "-framework AppKit"
        "-framework CoreServices"
        "-framework AVFoundation"
        "-framework CoreMedia"
        "-framework CoreImage"
        "-framework UniformTypeIdentifiers"
        "-framework CoreAudioKit"
        "-framework MediaPlayer"
    )
endif()

add_test(NAME MoonwakeTests COMMAND MoonwakeTests)
# Preserve the existing CTest entry point for consumers of the original bilingual build.
add_test(NAME MoonwakeBilingual COMMAND MoonwakeTests
    --background-filter Bilingual --background-filter HelpTopics --background-filter SmartPlaylistEditor)
find_package(Python3 COMPONENTS Interpreter QUIET)
if (Python3_Interpreter_FOUND)
    add_test(NAME MoonwakeLanguageCatalogues
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/check-translations.py")
    add_test(NAME MoonwakeLanguageCatalogueChecker
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/Tests/test_check_translations.py")
endif()
if (APPLE AND NOT MOONWAKE_OBJECT_AUDIO)
    add_test(NAME MoonwakeLocalAudioContracts COMMAND MoonwakeTests --object-audio)
endif()
set_tests_properties(MoonwakeTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if (APPLE AND NOT moonwake_signer STREQUAL "")
    add_test(NAME MoonwakeBundleSignature
        COMMAND /usr/bin/codesign --verify --deep --strict --verbose=2
            "${moonwake_bundle}")
    add_test(NAME MoonwakeBundleSignatureAudioPermissions
        COMMAND /usr/bin/python3 "${CMAKE_CURRENT_SOURCE_DIR}/scripts/verify-macos-audio-permissions.py"
            "${moonwake_bundle}")
    if (NOT MOONWAKE_SIGNING_IDENTITY STREQUAL "")
        string(LENGTH "${moonwake_signer}" signer_length)
        if (signer_length EQUAL 40 AND moonwake_signer MATCHES "^[0-9A-Fa-f]+$")
            set(signer_requirement "certificate leaf = H\"${moonwake_signer}\"")
        else()
            string(REPLACE "\\" "\\\\" signer_name "${moonwake_signer}")
            string(REPLACE "\"" "\\\"" signer_name "${signer_name}")
            set(signer_requirement "certificate leaf[subject.CN] = \"${signer_name}\"")
        endif()
        add_test(NAME MoonwakeBundleSignatureIdentity
            COMMAND /usr/bin/codesign --verify --strict --test-requirement "=${signer_requirement}"
                "${moonwake_bundle}" ${moonwake_embedded_helpers})
    endif()
endif()
if (APPLE)
    add_test(NAME MoonwakeDocumentRole
        COMMAND ${CMAKE_COMMAND}
            -DGENERATED_INFO_PLIST=${MOONWAKE_INFO_PLIST}
            -DINFO_PLIST=$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Info.plist
            -P ${CMAKE_CURRENT_SOURCE_DIR}/Tests/VerifyBundleDocumentRole.cmake)
    add_test(NAME MoonwakeDistributionBundle
        COMMAND ${CMAKE_COMMAND}
            -DBUNDLE_DIR=$<TARGET_BUNDLE_DIR:Moonwake>
            -DCHANNEL=${MOONWAKE_DISTRIBUTION_CHANNEL_UPPER}
            -DVERIFY_APP_CONTENTS=ON
            -DOBJECT_AUDIO=$<BOOL:${MOONWAKE_OBJECT_AUDIO}>
            -DJUCE_SOURCE_DIR=${MOONWAKE_JUCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/Tests/VerifyDistributionBundle.cmake)
    add_test(NAME MoonwakeDistributionNotices
        COMMAND ${CMAKE_COMMAND}
            -DJUCE_SOURCE_DIR=${MOONWAKE_JUCE_DIR}
            -DJUCE_PROVENANCE_DIR=${MOONWAKE_JUCE_DIR_PROVENANCE_DIR}
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/distribution-notices-test
            -P ${CMAKE_CURRENT_SOURCE_DIR}/Tests/DistributionNoticesTests.cmake)
endif()
if (WIN32)
    add_test(NAME MoonwakeScannerDeployment
        COMMAND ${CMAKE_COMMAND}
            -DSCANNER=$<TARGET_FILE_DIR:Moonwake>/$<TARGET_FILE_NAME:MoonwakePluginScanner>
            -DSOURCE_SCANNER=$<TARGET_FILE:MoonwakePluginScanner>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/Tests/VerifyScannerDeployment.cmake)
endif()

add_executable(MoonwakeSkinTool
    Tools/SkinToolMain.cpp
    Source/skin/SkinCompatibilityChecker.cpp
    Source/skin/SkinBuiltInPackages.cpp
    Source/skin/SkinCompiler.cpp
    Source/skin/PlayerComponentCatalog.cpp
    Source/skin/SkinDiagnostic.cpp
    Source/skin/SkinExpression.cpp
    Source/skin/SkinLayoutCompiler.cpp
    Source/skin/SkinLayoutDefinition.cpp
    Source/skin/SkinLayoutEngine.cpp
    Source/skin/SkinManifest.cpp
    Source/skin/SkinPackage.cpp
    Source/skin/SkinAssetCache.cpp
    Source/skin/SkinFontResolver.cpp
    Source/skin/SkinAnimationEngine.cpp
    Source/skin/SkinRenderCompiler.cpp
    Source/skin/SkinRowLayout.cpp
    Source/skin/SkinControlStyle.cpp
    Source/skin/SkinRenderDefinition.cpp
    Source/skin/SkinRenderer.cpp
    Source/skin/SkinSchemaRegistry.cpp
    Source/skin/SkinSchemaValidator.cpp
    Source/skin/SkinTokenStore.cpp
    Source/skin/SkinToolCommands.cpp
    Source/skin/SkinValue.cpp
)

target_include_directories(MoonwakeSkinTool PRIVATE Source)

target_compile_definitions(MoonwakeSkinTool
    PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
)

target_link_libraries(MoonwakeSkinTool
    PRIVATE
        juce::juce_core
        juce::juce_cryptography
        juce::juce_data_structures
        juce::juce_events
        juce::juce_gui_basics
        MoonwakeSkinResources
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags
)

if (NOT APPLE)
    if (WIN32)
        # The system ICU library is available on Windows 10 version 1903 and later.
        set(MOONWAKE_UNICODE_LIBRARY icu)
    else()
        find_package(ICU REQUIRED COMPONENTS uc)
        set(MOONWAKE_UNICODE_LIBRARY ICU::uc)
    endif()
    foreach(target IN ITEMS Moonwake MoonwakeTests MoonwakeSkinTool)
        target_link_libraries(${target} PRIVATE ${MOONWAKE_UNICODE_LIBRARY})
    endforeach()
endif()

if (APPLE)
    add_subdirectory(Tests/reconfiguration/lifecycle)
    add_subdirectory(Tests/reconfiguration/quit)
endif()

if (APPLE)
    target_link_libraries(Moonwake PRIVATE "-framework Carbon" "-framework QuartzCore" -lAppleArchive)
    target_link_libraries(MoonwakeTests PRIVATE "-framework Carbon" "-framework QuartzCore" -lAppleArchive)
endif()
