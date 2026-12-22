# Only the native desktop target resolves Qt and links a presentation surface.
find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets)
add_library(mms_qt_workspace STATIC src/qt/editor.cpp src/qt/viewport.cpp src/qt/timeline.cpp)
target_link_libraries(mms_qt_workspace PUBLIC mms_vulkan_render Qt6::Widgets)
add_executable(mms_editor src/qt/main.cpp)
target_link_libraries(mms_editor PRIVATE mms_qt_workspace)
install(TARGETS mms_editor RUNTIME DESTINATION bin)

if(BUILD_TESTING)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Test)
    add_executable(qt_editor_tests tests/qt_editor_tests.cpp)
    target_link_libraries(qt_editor_tests PRIVATE mms_qt_workspace Qt6::Test)
    add_test(NAME qt_editor COMMAND qt_editor_tests "$<TARGET_FILE:core_scene_tests>" "${CMAKE_CURRENT_BINARY_DIR}/qt-fixtures")
    set_tests_properties(qt_editor PROPERTIES TIMEOUT 60
        FAIL_REGULAR_EXPRESSION "Validation Error;VUID-;SYNC-HAZARD;vkDebug: Error")
    add_dependencies(qt_editor_tests core_scene_tests)
endif()
