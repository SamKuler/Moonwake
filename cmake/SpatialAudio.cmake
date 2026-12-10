function(moonwake_add_spatial_audio target)
    set(audio "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/audio")
    target_sources(${target} PRIVATE
        "${audio}/SpatialMotion.cpp"
        "${audio}/SpatialPanner.cpp"
        "${audio}/SpatialSpeakers.cpp"
        "${audio}/SpatialBinaural.cpp"
        "${audio}/SpatialHeadphones.cpp"
        "${audio}/VirtualSpeakers.cpp")
    if (APPLE)
        set(motion "${audio}/HeadTracking_mac.mm" "${audio}/HeadTrackerHID_mac.mm")
        set_source_files_properties(${motion} PROPERTIES COMPILE_FLAGS "-fobjc-arc")
        target_sources(${target} PRIVATE ${motion})
        target_link_libraries(${target} PRIVATE "-framework CoreMotion" "-framework IOKit")
    endif()
endfunction()
