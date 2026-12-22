# Build only on native macOS. Neither the CPU CLI nor other systems look up Xcode.
enable_language(OBJCXX)
find_library(metal_framework Metal REQUIRED)
find_library(foundation_framework Foundation REQUIRED)
find_program(mms_xcrun xcrun REQUIRED)
set(mms_air "${CMAKE_CURRENT_BINARY_DIR}/shaders/$<CONFIG>/scene.air")
set(mms_metallib "${CMAKE_CURRENT_BINARY_DIR}/shaders/$<CONFIG>/scene.metallib")
add_custom_command(OUTPUT "${mms_metallib}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders/$<CONFIG>"
    COMMAND "${mms_xcrun}" -sdk macosx metal -c "${CMAKE_CURRENT_SOURCE_DIR}/src/metal/scene.metal" -o "${mms_air}"
    COMMAND "${mms_xcrun}" -sdk macosx metallib "${mms_air}" -o "${mms_metallib}"
    BYPRODUCTS "${mms_air}" DEPENDS src/metal/scene.metal VERBATIM)
add_library(mms_metal STATIC src/metal/render_job.cpp src/metal/offscreen.mm)
set_target_properties(mms_metal PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
target_compile_options(mms_metal PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
target_include_directories(mms_metal PUBLIC src)
target_compile_definitions(mms_metal PUBLIC MMS_METAL_OFFSCREEN=1)
target_link_libraries(mms_metal PUBLIC mms_engine_core PRIVATE "${metal_framework}" "${foundation_framework}")
add_executable(mms_render tools/mms_core.cpp)
target_link_libraries(mms_render PRIVATE mms_metal)
add_custom_target(mms_metal_shaders
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${mms_metallib}" "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>/scene.metallib"
    DEPENDS "${mms_metallib}" VERBATIM)
set_target_properties(mms_render PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>")
add_dependencies(mms_render mms_metal_shaders)
install(FILES "${mms_metallib}" DESTINATION bin)
include("${CMAKE_CURRENT_LIST_DIR}/FrameExr.cmake")

if(BUILD_TESTING)
    add_executable(metal_render_job_tests tests/vulkan_render_job_tests.cpp)
    set_target_properties(metal_render_job_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>")
    add_dependencies(metal_render_job_tests mms_metal_shaders)
    target_link_libraries(metal_render_job_tests PRIVATE mms_metal)
    add_test(NAME metal_render_job COMMAND metal_render_job_tests)
    add_executable(metal_exr_tests tests/vulkan_exr_tests.cpp)
    target_include_directories(metal_exr_tests SYSTEM PRIVATE "${tinyexr_dir}" "${tinyexr_dir}/deps/miniz")
    target_link_libraries(metal_exr_tests PRIVATE mms_frame_exr)
    add_test(NAME metal_exr COMMAND metal_exr_tests)
    add_test(NAME metal_render_cli COMMAND "${CMAKE_COMMAND}" "-DTOOL=$<TARGET_FILE:mms_render>"
        "-DFIXTURE=$<TARGET_FILE:core_scene_tests>" "-DCHECK=$<TARGET_FILE:metal_exr_tests>"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/render-cli" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/vulkan_render_cli.cmake")
    set_tests_properties(metal_exr metal_render_job metal_render_cli PROPERTIES TIMEOUT 90)
    add_custom_target(mms_render_checks DEPENDS mms_render core_scene_tests core_camera_tests core_edge_tests
        metal_render_job_tests metal_exr_tests)
endif()
