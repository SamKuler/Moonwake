include("${CMAKE_CURRENT_LIST_DIR}/../cmake/BundleDistributionNotices.cmake")
set(root "${CMAKE_CURRENT_LIST_DIR}/..")
set(BUNDLE_DIR "${TEST_DIR}/Moonwake.app")
set(licenses "${BUNDLE_DIR}/Contents/Resources/licenses")
set(notice "${root}/Resources/Licenses/APPSTORE_THIRD_PARTY_NOTICES.md")
file(REMOVE_RECURSE "${BUNDLE_DIR}")
file(MAKE_DIRECTORY "${licenses}/libebur128")
file(COPY "${root}/ThirdParty/libebur128/COPYING" DESTINATION "${licenses}/libebur128")
file(COPY "${root}/ThirdParty/ashaduri-csv-parser/LICENSE" DESTINATION "${licenses}/ashaduri-csv-parser")

function(verify_bundle channel expected_success)
    execute_process(COMMAND "${CMAKE_COMMAND}"
        "-DBUNDLE_DIR=${BUNDLE_DIR}" "-DCHANNEL=${channel}" -DMEDIAREMOTE=OFF
        "-DJUCE_SOURCE_DIR=${JUCE_SOURCE_DIR}"
        -P "${root}/Tests/VerifyDistributionBundle.cmake"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(expected_success AND NOT result EQUAL 0)
        message(FATAL_ERROR "${channel} notices failed verification: ${output}${error}")
    elseif(NOT expected_success AND result EQUAL 0)
        message(FATAL_ERROR "Invalid ${channel} notice package passed verification")
    endif()
endfunction()

foreach(channel IN ITEMS OPENSOURCE APPSTORE OPENSOURCE)
    moonwake_bundle_distribution_notices("${JUCE_SOURCE_DIR}" "${JUCE_PROVENANCE_DIR}"
        "${notice}" "${licenses}" "${channel}")
    verify_bundle("${channel}" TRUE)
    if(channel STREQUAL "APPSTORE")
        file(SHA256 "${notice}" expected_notice)
        file(SHA256 "${licenses}/THIRD_PARTY_NOTICES.md" actual_notice)
        if(NOT actual_notice STREQUAL expected_notice)
            message(FATAL_ERROR "Commercial notice contents changed during copying")
        endif()
    else()
        file(GLOB_RECURSE original_provenance LIST_DIRECTORIES FALSE
            RELATIVE "${JUCE_PROVENANCE_DIR}" "${JUCE_PROVENANCE_DIR}/*")
        file(GLOB_RECURSE copied_provenance LIST_DIRECTORIES FALSE
            RELATIVE "${licenses}/juce" "${licenses}/juce/*")
        if(NOT original_provenance STREQUAL copied_provenance)
            message(FATAL_ERROR "Open-source provenance file set changed during copying")
        endif()
        foreach(relative IN LISTS original_provenance)
            file(SHA256 "${JUCE_PROVENANCE_DIR}/${relative}" expected_digest)
            file(SHA256 "${licenses}/juce/${relative}" actual_digest)
            if(NOT actual_digest STREQUAL expected_digest)
                message(FATAL_ERROR "Open-source provenance changed during copying: ${relative}")
            endif()
        endforeach()
    endif()
    # A reused build directory may contain notices removed by a dependency update.
    file(WRITE "${licenses}/juce-dependencies/obsolete.txt" "obsolete")
endforeach()
verify_bundle(OPENSOURCE FALSE)

moonwake_bundle_distribution_notices("${JUCE_SOURCE_DIR}" "${JUCE_PROVENANCE_DIR}"
    "${notice}" "${licenses}" APPSTORE)
list(GET MOONWAKE_JUCE_DEPENDENCY_NOTICES 0 first_notice)
file(APPEND "${licenses}/juce-dependencies/${first_notice}" "modified")
verify_bundle(APPSTORE FALSE)
file(REMOVE "${licenses}/juce-dependencies/${first_notice}")
verify_bundle(APPSTORE FALSE)
moonwake_bundle_distribution_notices("${JUCE_SOURCE_DIR}" "${JUCE_PROVENANCE_DIR}"
    "${notice}" "${licenses}" APPSTORE)
verify_bundle(APPSTORE TRUE)
file(REMOVE_RECURSE "${BUNDLE_DIR}")
message(STATUS "Distribution notice originals, channel transitions and invalid-package rejection passed")
