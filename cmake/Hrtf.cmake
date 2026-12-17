# libmysofa 1.3.5, reader and validation only. Link against the pinned JUCE zlib
# so the app and standalone audio tests have the same decoder on every platform.
function(moonwake_add_hrtf target)
    set(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/..")
    set(sofa "${root}/ThirdParty/libmysofa/src")
    if(NOT TARGET MoonwakeSofaReader)
        set(zlib "${root}/ThirdParty/JUCE/modules/juce_core/zip/zlib")
        set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated/mysofa")
        set(CPACK_PACKAGE_VERSION_MAJOR 1)
        set(CPACK_PACKAGE_VERSION_MINOR 3)
        set(CPACK_PACKAGE_VERSION_PATCH 5)
        set(CMAKE_INSTALL_PREFIX "")
        configure_file("${sofa}/config.h.in" "${generated}/config.h")
        configure_file("${sofa}/hrtf/mysofa_export.h.in" "${generated}/mysofa_export.h" COPYONLY)
        add_library(MoonwakeSofaReader STATIC
            "${sofa}/hrtf/reader.c" "${sofa}/hrtf/check.c" "${sofa}/hrtf/tools.c"
            "${sofa}/hdf/superblock.c" "${sofa}/hdf/dataobject.c" "${sofa}/hdf/btree.c"
            "${sofa}/hdf/fractalhead.c" "${sofa}/hdf/gunzip.c" "${sofa}/hdf/gcol.c")
        set_target_properties(MoonwakeSofaReader PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED YES
            C_VISIBILITY_PRESET hidden)
        target_include_directories(MoonwakeSofaReader PRIVATE "${zlib}" "${sofa}/hrtf" "${generated}")
    endif()
    target_link_libraries(${target} PRIVATE MoonwakeSofaReader)
    target_sources(${target} PRIVATE "${root}/Source/audio/HrtfProfile.cpp")
    get_target_property(reader_dir MoonwakeSofaReader BINARY_DIR)
    set_source_files_properties("${root}/Source/audio/HrtfProfile.cpp" PROPERTIES
        INCLUDE_DIRECTORIES "${sofa}/hrtf;${reader_dir}/generated/mysofa")
    if(target STREQUAL "Moonwake")
        if(APPLE)
            set(licenses "$<TARGET_BUNDLE_DIR:Moonwake>/Contents/Resources/licenses")
        else()
            set(licenses "$<TARGET_FILE_DIR:Moonwake>/licenses")
        endif()
        set_property(TARGET Moonwake APPEND PROPERTY LINK_DEPENDS "${root}/ThirdParty/libmysofa/LICENSE")
        add_custom_command(TARGET Moonwake POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${licenses}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${root}/ThirdParty/libmysofa/LICENSE" "${licenses}/libmysofa.txt"
            VERBATIM)
    endif()
endfunction()
