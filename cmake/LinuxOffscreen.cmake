# No window system, surface or swap chain. The three shaders are built offline.
set(sort_header "${CMAKE_CURRENT_BINARY_DIR}/sort_spv.hpp")
add_custom_command(OUTPUT "${sort_header}"
    COMMAND "${MMS_GLSLANG}" -D -V --target-env vulkan1.0 -S comp -e main --vn mms_sort_spv
            -o "${sort_header}" "${CMAKE_CURRENT_SOURCE_DIR}/src/vulkan/sort.comp.hlsl"
    DEPENDS src/vulkan/sort.comp.hlsl src/render/d3d12_sort.hlsl VERBATIM)
set(render_headers "${sort_header}")
foreach(stage IN ITEMS vert frag)
    set(header "${CMAKE_CURRENT_BINARY_DIR}/scene_${stage}_spv.hpp")
    add_custom_command(OUTPUT "${header}"
        COMMAND "${MMS_GLSLANG}" -V --target-env vulkan1.0 --vn mms_scene_${stage}_spv
                -o "${header}" "${CMAKE_CURRENT_SOURCE_DIR}/src/vulkan/scene.${stage}"
        DEPENDS src/vulkan/scene.${stage} VERBATIM)
    list(APPEND render_headers "${header}")
endforeach()
add_library(mms_vulkan_render STATIC src/vulkan/offscreen.cpp src/vulkan/triangle_sort.cpp
    src/vulkan/render_job.cpp ${render_headers})
target_include_directories(mms_vulkan_render PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(mms_vulkan_render PUBLIC mms_vulkan_skinning Vulkan::Vulkan)

if(mms_target STREQUAL "desktop")
    return()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/FrameExr.cmake")
target_compile_definitions(mms_render PRIVATE MMS_VULKAN_OFFSCREEN=1)
target_link_libraries(mms_render PRIVATE mms_vulkan_render)

if(BUILD_TESTING)
    foreach(name IN ITEMS sort offscreen render_job exr)
        add_executable(vulkan_${name}_tests tests/vulkan_${name}_tests.cpp)
        target_link_libraries(vulkan_${name}_tests PRIVATE mms_vulkan_render)
        add_test(NAME vulkan_${name} COMMAND vulkan_${name}_tests)
        set_tests_properties(vulkan_${name} PROPERTIES TIMEOUT 60)
    endforeach()
    target_link_libraries(vulkan_exr_tests PRIVATE mms_frame_exr)
    target_include_directories(vulkan_exr_tests SYSTEM PRIVATE "${tinyexr_dir}" "${tinyexr_dir}/deps/miniz")
    foreach(call IN ITEMS QueueSubmit WaitForFences GetPhysicalDeviceMemoryProperties MapMemory
                          GetPhysicalDeviceImageFormatProperties EndCommandBuffer InvalidateMappedMemoryRanges)
        target_link_options(vulkan_offscreen_tests PRIVATE "LINKER:--wrap=vk${call}")
    endforeach()
    add_test(NAME vulkan_render_cli COMMAND "${CMAKE_COMMAND}" "-DTOOL=$<TARGET_FILE:mms_render>"
        "-DDEVICE=--allow-software"
        "-DFIXTURE=$<TARGET_FILE:core_scene_tests>" "-DCHECK=$<TARGET_FILE:vulkan_exr_tests>"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/render-cli" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/vulkan_render_cli.cmake")
    set_tests_properties(vulkan_render_cli PROPERTIES TIMEOUT 90)
    add_custom_target(mms_render_checks DEPENDS mms_render core_scene_tests core_edge_tests core_camera_tests vulkan_sort_tests
        vulkan_offscreen_tests vulkan_render_job_tests vulkan_exr_tests vulkan_skinning_tests vulkan_compute_tests)
endif()
