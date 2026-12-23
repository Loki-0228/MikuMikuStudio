# Native targets. Resolve the graphics and UI dependencies only for their consumers.
add_library(mikumikustudio_animation_curve STATIC
    src/animation/animation_curve.cpp src/animation/animation_curve_insert.cpp src/animation/animation_retime.cpp)
target_include_directories(mikumikustudio_animation_curve PUBLIC include)
set_target_properties(mikumikustudio_animation_curve PROPERTIES OUTPUT_NAME mms_animation_curve)
add_executable(mms_format_inspect tools/mms_format_inspect.cpp)
target_include_directories(mms_format_inspect PRIVATE include src)

# Keep the standalone CPU world independent of Windows' Bullet 2.75 ABI.
# Only targets that actually simulate link these local static libraries.
function(mms_add_core_dynamics)
    set(BULLET_PHYSICS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bullet3")
    set(BULLET_VERSION 3.26)
    set(BUILD_SHARED_LIBS OFF)
    set(INSTALL_LIBS OFF)
    foreach(module IN ITEMS LinearMath BulletCollision BulletDynamics)
        add_subdirectory("${BULLET_PHYSICS_SOURCE_DIR}/src/${module}" "core-bullet/${module}" EXCLUDE_FROM_ALL)
    endforeach()
    # Only the soft-rigid world, without multibody and reduced deformable solvers.
    set(soft "${BULLET_PHYSICS_SOURCE_DIR}/src/BulletSoftBody")
    add_library(mms_core_soft STATIC EXCLUDE_FROM_ALL
        "${soft}/btSoftBody.cpp" "${soft}/btSoftBodyConcaveCollisionAlgorithm.cpp"
        "${soft}/btSoftBodyHelpers.cpp" "${soft}/btSoftBodyRigidBodyCollisionConfiguration.cpp"
        "${soft}/btSoftRigidCollisionAlgorithm.cpp" "${soft}/btSoftRigidDynamicsWorld.cpp"
        "${soft}/btSoftSoftCollisionAlgorithm.cpp" "${soft}/btDefaultSoftBodySolver.cpp" "${soft}/poly34.cpp")
    target_include_directories(mms_core_soft PRIVATE "${BULLET_PHYSICS_SOURCE_DIR}/src")
    target_link_libraries(mms_core_soft PUBLIC BulletDynamics BulletCollision LinearMath)
endfunction()
mms_add_core_dynamics()

find_package(Iconv REQUIRED)
add_library(mms_engine_core STATIC
    src/core/pmx.cpp src/core/vmd.cpp src/core/camera.cpp src/core/evaluate.cpp src/core/skeleton.cpp
    src/core/physics.cpp src/core/soft.cpp src/core/edge.cpp src/core/draw_list.cpp
    src/core/motion_edit.cpp src/core/motion_export.cpp)
target_include_directories(mms_engine_core PUBLIC include PRIVATE src)
target_include_directories(mms_engine_core SYSTEM PRIVATE third_party/bullet3/src)
target_link_libraries(mms_engine_core PRIVATE mms_core_soft Iconv::Iconv)
install(FILES LICENSE DESTINATION .)
install(FILES third_party/bullet3/LICENSE.txt DESTINATION licenses RENAME Bullet3-LICENSE.txt)
include(CTest)
include("${CMAKE_CURRENT_LIST_DIR}/CoreSolver.cmake")

# Only the CLI and plugin integration tests need both the loader and the
# sampler. Neither static library pulls the other into standalone consumers.
add_library(mms_core_module_step STATIC src/core/module_step.cpp)
target_include_directories(mms_core_module_step SYSTEM PRIVATE third_party/bullet3/src)
target_link_libraries(mms_core_module_step PUBLIC mms_engine_core mms_solver_module)
if(mms_target STREQUAL "desktop")
    include("${CMAKE_CURRENT_LIST_DIR}/LinuxCompute.cmake")
    include("${CMAKE_CURRENT_LIST_DIR}/LinuxOffscreen.cmake")
    include("${CMAKE_CURRENT_LIST_DIR}/LinuxDesktop.cmake")
elseif(mms_target STREQUAL "cpu")
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT CMAKE_SYSTEM_NAME STREQUAL "Android")
        set(mms_job mms_core)
        add_executable(mms_core tools/mms_core.cpp)
    endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(mms_job mms_render)
    include("${CMAKE_CURRENT_LIST_DIR}/MacMetal.cmake")
else()
    set(mms_job mms_compute)
    if(mms_target STREQUAL "offscreen")
        set(mms_job mms_render)
    endif()
    set(mms_test_device --allow-software)
    include("${CMAKE_CURRENT_LIST_DIR}/LinuxCompute.cmake")
    if(mms_target STREQUAL "offscreen")
        include("${CMAKE_CURRENT_LIST_DIR}/LinuxOffscreen.cmake")
    endif()
endif()
if(mms_job)
    target_link_libraries(${mms_job} PRIVATE mms_core_module_step)
    install(TARGETS ${mms_job} RUNTIME DESTINATION bin)
endif()

if(BUILD_TESTING)
    foreach(name IN ITEMS core_scene core_camera core_physics core_skeleton core_soft core_edge core_motion_edit core_motion_export)
        add_executable(${name}_tests tests/${name}_tests.cpp)
        target_include_directories(${name}_tests PRIVATE src)
        target_link_libraries(${name}_tests PRIVATE mms_engine_core)
        add_test(NAME ${name} COMMAND ${name}_tests)
    endforeach()
    set_tests_properties(core_soft PROPERTIES TIMEOUT 30)
    if(mms_job)
        add_test(NAME core_cli COMMAND "${CMAKE_COMMAND}"
            "-DTOOL=$<TARGET_FILE:${mms_job}>" "-DFIXTURE=$<TARGET_FILE:core_scene_tests>" "-DDEVICE=${mms_test_device}"
            "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/core-cli" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/core_cli.cmake")
    endif()
    if(MMS_TEST_SOLVER_PLUGIN AND mms_job)
        add_executable(core_solver_scene_tests tests/core_solver_scene_tests.cpp)
        target_link_libraries(core_solver_scene_tests PRIVATE mms_core_module_step)
        add_dependencies(core_solver_scene_tests core_solver_fixture)
        add_test(NAME core_solver_scene COMMAND core_solver_scene_tests
            "${MMS_TEST_SOLVER_PLUGIN}" "$<TARGET_FILE:core_solver_fixture>")
        add_test(NAME core_solver_cli COMMAND "${CMAKE_COMMAND}"
            "-DTOOL=$<TARGET_FILE:${mms_job}>" "-DFIXTURE=$<TARGET_FILE:core_scene_tests>" "-DDEVICE=${mms_test_device}"
            "-DSOLVER=${MMS_TEST_SOLVER_PLUGIN}" "-DFAILURE=$<TARGET_FILE:core_solver_fixture>"
            "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/core-solver-cli"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/core_solver_cli.cmake")
        set_tests_properties(core_solver_scene core_solver_cli PROPERTIES TIMEOUT 60)
    endif()
    add_executable(animation_curve_tests tests/animation_curve_tests.cpp)
    add_executable(animation_retime_tests tests/animation_retime_tests.cpp)
    target_link_libraries(animation_curve_tests PRIVATE mikumikustudio_animation_curve)
    target_link_libraries(animation_retime_tests PRIVATE mikumikustudio_animation_curve)
    add_executable(output_time_tests tests/output_time_tests.cpp)
    add_executable(camera_projection_tests tests/camera_projection_tests.cpp)
    add_executable(mesh_bake_bone_selection_tests tests/mesh_bake_bone_selection_tests.cpp)
    add_executable(resource_budget_portable_tests tests/plugins/resource_budget_portable_tests.cpp)
    foreach(name IN ITEMS animation_curve animation_retime output_time camera_projection mesh_bake_bone_selection resource_budget_portable)
        target_include_directories(${name}_tests PRIVATE include src)
        add_test(NAME ${name} COMMAND ${name}_tests)
    endforeach()
endif()
