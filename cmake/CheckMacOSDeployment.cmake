# A static archive can contain members built for different deployment targets.
function(moonwake_check_macos_deployment)
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
        return()
    endif()

    set(arch_flags)
    foreach(arch IN LISTS CMAKE_OSX_ARCHITECTURES)
        list(APPEND arch_flags -arch "${arch}")
    endforeach()
    foreach(binary IN LISTS ARGN)
        execute_process(COMMAND xcrun otool ${arch_flags} -l "${binary}"
            OUTPUT_VARIABLE commands COMMAND_ERROR_IS_FATAL ANY)
        # LC_BUILD_VERSION and the older LC_VERSION_MIN_MACOSX encode the
        # minimum separately from the SDK and linker versions.
        string(REGEX MATCHALL "minos [0-9.]+|LC_VERSION_MIN_MACOSX[ \t\r\n]+cmdsize [0-9]+[ \t\r\n]+version [0-9.]+"
            versions "${commands}")
        if(NOT versions)
            message(FATAL_ERROR "Cannot determine the minimum macOS version of ${binary}")
        endif()
        list(REMOVE_DUPLICATES versions)
        foreach(record IN LISTS versions)
            string(REGEX MATCH "[0-9.]+$" minimum "${record}")
            if(minimum VERSION_GREATER CMAKE_OSX_DEPLOYMENT_TARGET)
                message(FATAL_ERROR
                    "${binary} requires macOS ${minimum}, above Moonwake's target ${CMAKE_OSX_DEPLOYMENT_TARGET}. "
                    "Rebuild the object-audio SDK and FFmpeg with MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}. "
                    "See docs/object-audio-packaging.md.")
            endif()
        endforeach()
    endforeach()
endfunction()
