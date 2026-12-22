# Explicit native plugins only. The headless CPU engine and desktop host
# have no dependency on this loader when a plugin test is not requested.
get_filename_component(mms_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
find_package(Threads REQUIRED)
add_library(mms_solver_module STATIC EXCLUDE_FROM_ALL "${mms_root}/src/core/solver_module.cpp")
target_compile_features(mms_solver_module PUBLIC cxx_std_17)
target_include_directories(mms_solver_module PUBLIC "${mms_root}/sdk/mms/include" "${mms_root}/src")
target_link_libraries(mms_solver_module PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

set(MMS_TEST_SOLVER_PLUGIN "" CACHE FILEPATH "Absolute path to the native MmsBullet3 module")
if(BUILD_TESTING AND MMS_TEST_SOLVER_PLUGIN)
    if(NOT IS_ABSOLUTE "${MMS_TEST_SOLVER_PLUGIN}" OR NOT EXISTS "${MMS_TEST_SOLVER_PLUGIN}")
        message(FATAL_ERROR "MMS_TEST_SOLVER_PLUGIN must identify an existing native module")
    endif()
    add_library(core_solver_fixture MODULE "${mms_root}/tests/plugins/core_solver_fixture.cpp")
    target_include_directories(core_solver_fixture PRIVATE "${mms_root}/sdk/mms/include")
    target_compile_features(core_solver_fixture PRIVATE cxx_std_17)
    if(MSVC)
        target_link_options(core_solver_fixture PRIVATE /EXPORT:MMSPluginGetApi)
    endif()
    add_executable(core_solver_module_tests "${mms_root}/tests/core_solver_module_tests.cpp"
        "${mms_root}/tests/plugins/core_solver_c.c")
    target_compile_features(core_solver_module_tests PRIVATE c_std_11)
    target_link_libraries(core_solver_module_tests PRIVATE mms_solver_module Threads::Threads ${CMAKE_DL_LIBS})
    add_dependencies(core_solver_module_tests core_solver_fixture)
    add_test(NAME native_solver_module COMMAND core_solver_module_tests
        "${MMS_TEST_SOLVER_PLUGIN}" "$<TARGET_FILE:core_solver_fixture>")
endif()
