# Paths are relative to the pinned JUCE export used by the build.
# Headers retain notices that upstream supplies inside the source file.
set(MOONWAKE_JUCE_DEPENDENCY_NOTICES
    JUCE.spdx.json
    modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt
    modules/juce_audio_processors_headless/format_types/VST3_SDK/base/LICENSE.txt
    modules/juce_audio_processors_headless/format_types/VST3_SDK/pluginterfaces/LICENSE.txt
    modules/juce_audio_processors_headless/format_types/VST3_SDK/public.sdk/LICENSE.txt
    "modules/juce_audio_formats/codecs/flac/Flac Licence.txt"
    modules/juce_audio_formats/codecs/ogg/COPYING
    modules/juce_audio_formats/codecs/vorbis/COPYING
    modules/juce_audio_formats/codecs/opus/opus/COPYING
    modules/juce_audio_formats/codecs/opus/opus/LICENSE_PLEASE_READ.txt
    modules/juce_audio_formats/codecs/opus/opusfile/COPYING
    modules/juce_audio_formats/codecs/opus/libopusenc/COPYING
    modules/juce_graphics/drawables/lunasvg/LICENSE
    modules/juce_graphics/drawables/lunasvg/plutovg/LICENSE
    modules/juce_graphics/image_formats/libwebp/COPYING
    modules/juce_graphics/image_formats/libwebp/PATENTS
    modules/juce_graphics/image_formats/jpglib/README
    modules/juce_graphics/image_formats/pnglib/LICENSE
    modules/juce_core/zip/zlib/LICENSE
    modules/juce_core/zip/zlib/JUCE_UPSTREAM.txt
    modules/juce_graphics/fonts/harfbuzz/COPYING
    modules/juce_graphics/unicode/sheenbidi/LICENSE
    modules/juce_graphics/unicode/sheenbidi/Headers/SheenBidi/SheenBidi.h
    modules/juce_graphics/unicode/sheenbidi/JUCE_UPSTREAM.txt
    modules/juce_audio_processors_headless/format_types/pslextensions/ipslviewembedding.h)

set(MOONWAKE_SIGNALSMITH_NOTICES
    "${CMAKE_CURRENT_LIST_DIR}/../ThirdParty/signalsmith-stretch/LICENSE.txt"
    "${CMAKE_CURRENT_LIST_DIR}/../ThirdParty/signalsmith-stretch/signalsmith-linear/LICENSE.txt")

function(moonwake_bundle_distribution_notices juce_source provenance appstore_notice destination channel)
    file(MAKE_DIRECTORY "${destination}")
    foreach(notice IN LISTS MOONWAKE_SIGNALSMITH_NOTICES)
        get_filename_component(parent "${notice}" DIRECTORY)
        get_filename_component(component "${parent}" NAME)
        file(COPY "${notice}" DESTINATION "${destination}/${component}")
    endforeach()
    file(REMOVE_RECURSE "${destination}/juce-dependencies")
    foreach(relative IN LISTS MOONWAKE_JUCE_DEPENDENCY_NOTICES)
        get_filename_component(parent "${relative}" DIRECTORY)
        file(COPY "${juce_source}/${relative}" DESTINATION "${destination}/juce-dependencies/${parent}")
    endforeach()

    file(REMOVE_RECURSE "${destination}/juce")
    file(REMOVE "${destination}/THIRD_PARTY_NOTICES.md")
    if(channel STREQUAL "APPSTORE")
        file(COPY_FILE "${appstore_notice}" "${destination}/THIRD_PARTY_NOTICES.md")
    elseif(channel STREQUAL "OPENSOURCE")
        file(COPY "${provenance}/" DESTINATION "${destination}/juce")
    else()
        message(FATAL_ERROR "Invalid distribution channel: ${channel}")
    endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    moonwake_bundle_distribution_notices("${JUCE_SOURCE_DIR}" "${JUCE_PROVENANCE_DIR}"
        "${APPSTORE_NOTICE}" "${LICENSES_DIR}" "${CHANNEL}")
endif()
