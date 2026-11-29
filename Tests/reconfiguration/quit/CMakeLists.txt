target_sources(MoonwakeTests PRIVATE QuitTests.cpp)
add_dependencies(MoonwakeTests MoonwakeLifecycleRestartFixture)

foreach(scenario IN ITEMS plain nested capture capture-edit editor-open editor-close session-restore preset-restore)
    add_test(NAME ReconfigurationQuit-${scenario} COMMAND MoonwakeTests --plugin-quit-fixture
        "${scenario}" "${CMAKE_CURRENT_BINARY_DIR}/../lifecycle/fixture.xml")
    set_tests_properties(ReconfigurationQuit-${scenario} PROPERTIES TIMEOUT 15)
endforeach()
set_tests_properties(ReconfigurationQuit-capture ReconfigurationQuit-capture-edit ReconfigurationQuit-session-restore ReconfigurationQuit-preset-restore
    PROPERTIES FIXTURES_REQUIRED lifecycle-fixture)
