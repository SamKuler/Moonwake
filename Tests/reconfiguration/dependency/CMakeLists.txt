cmake_minimum_required(VERSION 3.22)
project(MoonwakeDependencyContract VERSION 1.0.0 LANGUAGES C CXX OBJCXX)
if(NOT APPLE)
    message(FATAL_ERROR "The native ABI fixture currently targets macOS.")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(MOONWAKE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(MOONWAKE_JUCE_CHECKOUT "${MOONWAKE_ROOT}/ThirdParty/JUCE" CACHE PATH "Pinned local JUCE checkout")
include("${MOONWAKE_ROOT}/cmake/PreparePatchedJuce.cmake")
moonwake_prepare_patched_juce(MOONWAKE_JUCE_DIR SOURCE_DIR "${MOONWAKE_JUCE_CHECKOUT}")
add_subdirectory("${MOONWAKE_JUCE_DIR}" "${MOONWAKE_JUCE_DIR_BINARY_DIR}")

# The test-only translation unit appends a friend peer after the genuine module implementation.
# It holds the existing exchange mutex to reproduce delayed adoption without a product API.
get_target_property(processor_module_sources juce_audio_processors_headless INTERFACE_SOURCES)
list(FILTER processor_module_sources EXCLUDE REGEX "juce_audio_processors_headless\\.(mm|cpp)$")
set_property(TARGET juce_audio_processors_headless PROPERTY INTERFACE_SOURCES "${processor_module_sources}")

juce_add_console_app(MoonwakeDependencyContract PRODUCT_NAME "Moonwake Dependency Contract")
target_sources(MoonwakeDependencyContract PRIVATE Contract.cpp ProcessorModuleTests.mm)
target_compile_definitions(MoonwakeDependencyContract PRIVATE
    JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=0 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_UNIT_TESTS=1 JUCE_MODAL_LOOPS_PERMITTED=1
    MOONWAKE_RESTART_DESCRIPTIONS="${CMAKE_BINARY_DIR}/fixture.xml")
target_link_libraries(MoonwakeDependencyContract PRIVATE
    juce::juce_audio_processors juce::juce_recommended_config_flags)

set(sdk "${MOONWAKE_JUCE_DIR}/modules/juce_audio_processors_headless/format_types/VST3_SDK")
add_library(MoonwakeRestartFixture MODULE NativeFixture.cpp
    "${sdk}/pluginterfaces/base/coreiids.cpp"
    "${sdk}/pluginterfaces/base/funknown.cpp"
    "${sdk}/public.sdk/source/vst/vstinitiids.cpp")
target_include_directories(MoonwakeRestartFixture PRIVATE "${sdk}")
target_link_libraries(MoonwakeRestartFixture PRIVATE "-framework CoreFoundation")
set_target_properties(MoonwakeRestartFixture PROPERTIES
    BUNDLE TRUE BUNDLE_EXTENSION vst3 PREFIX "" OUTPUT_NAME "MoonwakeRestartFixture")
target_compile_definitions(MoonwakeDependencyContract PRIVATE
    MOONWAKE_RESTART_FIXTURE_PATH="$<TARGET_BUNDLE_DIR:MoonwakeRestartFixture>")
add_dependencies(MoonwakeDependencyContract MoonwakeRestartFixture)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
enable_testing()
add_test(NAME dependency-preparation COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_LIST_DIR}/TestPreparation.py"
    "${MOONWAKE_ROOT}/cmake/PreparePatchedJuce.cmake" "${MOONWAKE_JUCE_CHECKOUT}"
    "${MOONWAKE_ROOT}/ThirdParty/patches/juce" "${CMAKE_COMMAND}")
set_tests_properties(dependency-preparation PROPERTIES TIMEOUT 30)
add_test(NAME dependency-scanner COMMAND MoonwakeDependencyContract --scan
    "$<TARGET_BUNDLE_DIR:MoonwakeRestartFixture>" "${CMAKE_BINARY_DIR}/fixture.xml")
set_tests_properties(dependency-scanner PROPERTIES FIXTURES_SETUP native-fixture TIMEOUT 15)
add_test(NAME dependency-contract COMMAND MoonwakeDependencyContract)
set_tests_properties(dependency-contract PROPERTIES FIXTURES_REQUIRED native-fixture TIMEOUT 30)

add_test(NAME dependency-teardown COMMAND MoonwakeDependencyContract --teardown)
set_tests_properties(dependency-teardown PROPERTIES FIXTURES_REQUIRED native-fixture TIMEOUT 10)

add_test(NAME dependency-state-restore COMMAND MoonwakeDependencyContract --state-restore)
set_tests_properties(dependency-state-restore PROPERTIES FIXTURES_REQUIRED native-fixture TIMEOUT 10)

add_test(NAME dependency-fixture-termination COMMAND MoonwakeDependencyContract --fixture-termination)
set_tests_properties(dependency-fixture-termination PROPERTIES FIXTURES_REQUIRED native-fixture TIMEOUT 10)

foreach(layout_case candidates fallbacks)
    add_test(NAME dependency-layout-${layout_case} COMMAND MoonwakeDependencyContract --layout-${layout_case})
    set_tests_properties(dependency-layout-${layout_case} PROPERTIES FIXTURES_REQUIRED native-fixture TIMEOUT 10)
endforeach()
