cmake_minimum_required(VERSION 3.22)
if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(MoonwakeReconfigurationLifecycle LANGUAGES C CXX OBJCXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    enable_testing()
    get_filename_component(MOONWAKE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
    include("${MOONWAKE_SOURCE_DIR}/cmake/PreparePatchedJuce.cmake")
    include("${MOONWAKE_SOURCE_DIR}/cmake/SpatialAudio.cmake")
    moonwake_prepare_patched_juce(MOONWAKE_JUCE_DIR)
    add_subdirectory("${MOONWAKE_JUCE_DIR}" "${MOONWAKE_JUCE_DIR_BINARY_DIR}")
else()
    set(MOONWAKE_SOURCE_DIR "${CMAKE_SOURCE_DIR}")
endif()

add_executable(MoonwakeReconfigurationLifecycleTests LifecycleTests.cpp)
moonwake_add_spatial_audio(MoonwakeReconfigurationLifecycleTests)
set(audio_sources
    AudioEngine AudioFormatName AudioTrackRange DsdAudioFormat DopOutput ExclusiveOutput ConsoleGraph ConsoleStripProcessor EffectGraph PluginReconfigurationTransition LiveAudioInput LiveAudioCapture LiveAudioRoute_windows
    SystemPlaybackTransport SystemPlayback_stub
    OutputMeter AudioVisualiser SourceMonitor VisualiserFrequencyScale LoudnessNormalization LoudnessComparison
    OutputCalibrationProcessor GaplessAudioSource SongTransition ChannelRouter ChannelMappedAudioSource OutputLayout ObjectAudioReader ObjectScene)
foreach(source IN LISTS audio_sources)
    target_sources(MoonwakeReconfigurationLifecycleTests PRIVATE "${MOONWAKE_SOURCE_DIR}/Source/audio/${source}.cpp")
endforeach()
target_sources(MoonwakeReconfigurationLifecycleTests PRIVATE
    "${MOONWAKE_SOURCE_DIR}/Source/state/ConsoleSerialization.cpp"
    "${MOONWAKE_SOURCE_DIR}/Source/state/EffectChainSerialization.cpp"
    "${MOONWAKE_SOURCE_DIR}/Source/state/ListeningContext.cpp"
    "${MOONWAKE_SOURCE_DIR}/Source/state/ListeningPresets.cpp"
    "${MOONWAKE_SOURCE_DIR}/Source/state/ListeningPresetStore.cpp"
    "${MOONWAKE_SOURCE_DIR}/Source/plugins/EffectChainState.cpp"
    "${MOONWAKE_SOURCE_DIR}/Source/playlist/TrackFileIdentity.cpp"
    "${MOONWAKE_SOURCE_DIR}/ThirdParty/libebur128/ebur128.c")
if (APPLE)
    set(capture_sources "${MOONWAKE_SOURCE_DIR}/Source/audio/LiveAudioCapture_mac.mm")
    target_sources(MoonwakeReconfigurationLifecycleTests PRIVATE ${capture_sources}
        "${MOONWAKE_SOURCE_DIR}/Source/plugins/IsolatedPluginInstance.cpp")
    set_source_files_properties(${capture_sources} PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(MoonwakeReconfigurationLifecycleTests PRIVATE
        "-framework CoreAudioKit" "-framework AVFoundation" "-framework AppKit" "-framework Security")
endif()
target_include_directories(MoonwakeReconfigurationLifecycleTests SYSTEM PRIVATE
    "${MOONWAKE_SOURCE_DIR}/ThirdParty/signalsmith-stretch")
target_include_directories(MoonwakeReconfigurationLifecycleTests PRIVATE
    "${MOONWAKE_SOURCE_DIR}/Source" "${MOONWAKE_SOURCE_DIR}/ThirdParty/libebur128")
target_compile_definitions(MoonwakeReconfigurationLifecycleTests PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_AU=$<BOOL:${APPLE}>
    JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1 MOONWAKE_OBJECT_AUDIO=0 MOONWAKE_AUDIO_TEST_HOOKS=1)
target_link_libraries(MoonwakeReconfigurationLifecycleTests PRIVATE
    juce::juce_audio_utils juce::juce_audio_processors juce::juce_audio_formats
    juce::juce_dsp juce::juce_cryptography juce::juce_data_structures juce::juce_events)
if (APPLE)
    set(fixture_sdk "${MOONWAKE_JUCE_DIR}/modules/juce_audio_processors_headless/format_types/VST3_SDK")
    add_library(MoonwakeLifecycleRestartFixture MODULE
        "${MOONWAKE_SOURCE_DIR}/Tests/reconfiguration/dependency/NativeFixture.cpp"
        "${fixture_sdk}/pluginterfaces/base/coreiids.cpp"
        "${fixture_sdk}/pluginterfaces/base/funknown.cpp"
        "${fixture_sdk}/public.sdk/source/vst/vstinitiids.cpp")
    target_include_directories(MoonwakeLifecycleRestartFixture PRIVATE "${fixture_sdk}")
    target_link_libraries(MoonwakeLifecycleRestartFixture PRIVATE "-framework CoreFoundation")
    set_target_properties(MoonwakeLifecycleRestartFixture PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION vst3
        PREFIX "" OUTPUT_NAME "MoonwakeRestartFixture")
    add_dependencies(MoonwakeReconfigurationLifecycleTests MoonwakeLifecycleRestartFixture)
    target_compile_definitions(MoonwakeReconfigurationLifecycleTests PRIVATE
        MOONWAKE_LIFECYCLE_FIXTURE="$<TARGET_BUNDLE_DIR:MoonwakeLifecycleRestartFixture>"
        MOONWAKE_LIFECYCLE_DESCRIPTIONS="${CMAKE_CURRENT_BINARY_DIR}/fixture.xml")
    add_test(NAME ReconfigurationLifecycleScanner COMMAND MoonwakeReconfigurationLifecycleTests --scan
        "$<TARGET_BUNDLE_DIR:MoonwakeLifecycleRestartFixture>" "${CMAKE_CURRENT_BINARY_DIR}/fixture.xml")
    set_tests_properties(ReconfigurationLifecycleScanner PROPERTIES FIXTURES_SETUP lifecycle-fixture TIMEOUT 15)
endif()
add_test(NAME ReconfigurationLifecycle COMMAND MoonwakeReconfigurationLifecycleTests)
set_tests_properties(ReconfigurationLifecycle PROPERTIES FIXTURES_REQUIRED lifecycle-fixture TIMEOUT 60)
