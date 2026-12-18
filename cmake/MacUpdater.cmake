option(MOONWAKE_USE_SPARKLE "Enable signed Sparkle updates for macOS direct downloads" OFF)
set(moonwake_updater_plist "")

if(MOONWAKE_USE_SPARKLE)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR MOONWAKE_IS_APPSTORE_BUILD)
        message(FATAL_ERROR "Sparkle requires the macOS OPENSOURCE distribution channel.")
    endif()
    if(CMAKE_OSX_DEPLOYMENT_TARGET AND CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS 12.0)
        message(FATAL_ERROR "Sparkle 2.11.0 requires a macOS deployment target of 12.0 or later.")
    endif()

    set(MOONWAKE_SPARKLE_ARCHIVE "" CACHE FILEPATH "Local Sparkle 2.11.0 Swift Package Manager ZIP")
    set(MOONWAKE_UPDATE_FEED_URL "" CACHE STRING "HTTPS URL of the signed Moonwake appcast")
    set(MOONWAKE_UPDATE_PUBLIC_KEY "" CACHE STRING "Base64 Sparkle Ed25519 public key")
    if(NOT MOONWAKE_UPDATE_FEED_URL MATCHES "^https://[A-Za-z0-9][A-Za-z0-9.-]*(:[0-9]+)?/[-A-Za-z0-9._~%/+]+$")
        message(FATAL_ERROR "MOONWAKE_UPDATE_FEED_URL must be an HTTPS URL with a static appcast path.")
    endif()
    string(LENGTH "${MOONWAKE_UPDATE_PUBLIC_KEY}" key_length)
    if(NOT key_length EQUAL 44 OR NOT MOONWAKE_UPDATE_PUBLIC_KEY MATCHES "^[A-Za-z0-9+/]+=$")
        message(FATAL_ERROR "MOONWAKE_UPDATE_PUBLIC_KEY must be a Base64-encoded 32-byte Ed25519 public key.")
    endif()

    set(moonwake_updater_plist "
        <key>SUFeedURL</key><string>${MOONWAKE_UPDATE_FEED_URL}</string>
        <key>SUPublicEDKey</key><string>${MOONWAKE_UPDATE_PUBLIC_KEY}</string>
        <key>SUVerifyUpdateBeforeExtraction</key><true/>
        <key>SURequireSignedFeed</key><true/>
        <key>SURequireFeedBundleIdentifier</key><true/>
        <key>SUSignedFeedFailureExpirationInterval</key><integer>0</integer>
        <key>SUAllowsPackageUpdates</key><false/>
        <key>SUEnableAutomaticChecks</key><false/>
        <key>SUScheduledCheckInterval</key><integer>604800</integer>
        <key>SUScheduledImpatientCheckInterval</key><integer>1209600</integer>")
endif()

function(moonwake_configure_mac_updater target)
    set(contents "$<TARGET_BUNDLE_DIR:${target}>/Contents")
    set(embedded "${contents}/Frameworks/Sparkle.framework")
    set(notices "${contents}/Resources/licenses/Sparkle")
    # A build directory may be reused for the App Store channel.
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${embedded}" "${notices}"
        VERBATIM)
    if(NOT MOONWAKE_USE_SPARKLE)
        return()
    endif()

    # https://github.com/sparkle-project/Sparkle/blob/2.11.0/Package.swift
    if(NOT EXISTS "${MOONWAKE_SPARKLE_ARCHIVE}" OR IS_DIRECTORY "${MOONWAKE_SPARKLE_ARCHIVE}")
        message(FATAL_ERROR "Set MOONWAKE_SPARKLE_ARCHIVE to the local Sparkle 2.11.0 SwiftPM ZIP.")
    endif()
    file(SHA256 "${MOONWAKE_SPARKLE_ARCHIVE}" digest)
    if(NOT digest STREQUAL "f5328479d1cc4474e22ee872b4bba05f1db736490aedf9edfa50cf07f98a6c15")
        message(FATAL_ERROR "Sparkle archive does not match the official 2.11.0 SwiftPM checksum.")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MOONWAKE_SPARKLE_ARCHIVE}")
    set(sdk "${CMAKE_CURRENT_BINARY_DIR}/generated/Sparkle-2.11.0")
    set(framework "${sdk}/Sparkle.xcframework/macos-arm64_x86_64/Sparkle.framework")
    file(ARCHIVE_EXTRACT INPUT "${MOONWAKE_SPARKLE_ARCHIVE}" DESTINATION "${sdk}"
        PATTERNS "Sparkle.xcframework/*" LICENSE)
    execute_process(COMMAND /usr/bin/codesign --verify --deep --strict "${framework}"
        COMMAND_ERROR_IS_FATAL ANY)

    set(bridge "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/app/MacUpdater.mm")
    set_source_files_properties("${bridge}" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_sources(${target} PRIVATE "${bridge}")
    target_compile_definitions(${target} PRIVATE MOONWAKE_USE_SPARKLE=1)
    target_link_libraries(${target} PRIVATE "${framework}")
    set_target_properties(${target} PROPERTIES BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "@executable_path/../Frameworks")
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
        "${MOONWAKE_SPARKLE_ARCHIVE}" "${CMAKE_CURRENT_FUNCTION_LIST_FILE}")

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${contents}/Frameworks" "${notices}"
        COMMAND /usr/bin/ditto "${framework}" "${embedded}"
        COMMAND ${CMAKE_COMMAND} -E copy "${sdk}/LICENSE" "${notices}/LICENSE"
        VERBATIM)
    if(NOT moonwake_signer STREQUAL "")
        set(sign /usr/bin/codesign --force --timestamp=none --sign "${moonwake_signer}" --options runtime)
        set(version "${embedded}/Versions/B")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${sign} "${version}/XPCServices/Installer.xpc"
            COMMAND ${sign} --preserve-metadata=entitlements "${version}/XPCServices/Downloader.xpc"
            COMMAND ${sign} "${version}/Autoupdate"
            COMMAND ${sign} "${version}/Updater.app"
            COMMAND ${sign} "${embedded}"
            VERBATIM)
    endif()
endfunction()
