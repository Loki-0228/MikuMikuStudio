# Compute jobs do not create a surface or link to a window system.
find_package(Vulkan REQUIRED)
find_program(MMS_GLSLANG NAMES glslangValidator glslang REQUIRED)
set(skin_header "${CMAKE_CURRENT_BINARY_DIR}/skin_spv.hpp")
add_custom_command(OUTPUT "${skin_header}"
    COMMAND "${MMS_GLSLANG}" -V --target-env vulkan1.0 --vn mms_skin_spv
            -o "${skin_header}" "${CMAKE_CURRENT_SOURCE_DIR}/src/vulkan/skin.comp"
    DEPENDS src/vulkan/skin.comp VERBATIM)
set(cloth_header "${CMAKE_CURRENT_BINARY_DIR}/cloth_spv.hpp")
add_custom_command(OUTPUT "${cloth_header}"
    COMMAND "${MMS_GLSLANG}" -V --target-env vulkan1.0 --vn mms_cloth_spv
            -o "${cloth_header}" "${CMAKE_CURRENT_SOURCE_DIR}/src/vulkan/cloth.comp"
    DEPENDS src/vulkan/cloth.comp VERBATIM)
add_library(mms_vulkan_skinning STATIC src/vulkan/compute.cpp src/vulkan/skinning.cpp src/vulkan/cloth.cpp "${skin_header}" "${cloth_header}")
target_include_directories(mms_vulkan_skinning PUBLIC src PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(mms_vulkan_skinning PUBLIC mms_engine_core PRIVATE Vulkan::Vulkan)
if(mms_job)
    add_executable(${mms_job} tools/mms_core.cpp)
    target_compile_definitions(${mms_job} PRIVATE MMS_VULKAN_COMPUTE=1)
    target_link_libraries(${mms_job} PRIVATE mms_vulkan_skinning)
endif()

if(BUILD_TESTING)
    add_executable(vulkan_skinning_tests tests/vulkan_skinning_tests.cpp)
    target_link_libraries(vulkan_skinning_tests PRIVATE mms_vulkan_skinning)
    add_test(NAME vulkan_skinning COMMAND vulkan_skinning_tests)
    set_tests_properties(vulkan_skinning PROPERTIES TIMEOUT 60)

    add_executable(vulkan_cloth_tests tests/vulkan_cloth_tests.cpp)
    target_link_libraries(vulkan_cloth_tests PRIVATE mms_vulkan_skinning)
    add_test(NAME vulkan_cloth COMMAND vulkan_cloth_tests)
    set_tests_properties(vulkan_cloth PROPERTIES TIMEOUT 60)

    set(compute_test_header "${CMAKE_CURRENT_BINARY_DIR}/compute_test_spv.hpp")
    add_custom_command(OUTPUT "${compute_test_header}"
        COMMAND "${MMS_GLSLANG}" -V --target-env vulkan1.0 --vn mms_compute_test_spv
                -o "${compute_test_header}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/vulkan_compute.comp"
        DEPENDS tests/vulkan_compute.comp VERBATIM)
    add_executable(vulkan_compute_tests tests/vulkan_compute_tests.cpp "${compute_test_header}")
    target_include_directories(vulkan_compute_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(vulkan_compute_tests PRIVATE mms_vulkan_skinning Vulkan::Vulkan)
    foreach(call IN ITEMS CreateInstance GetPhysicalDeviceProperties GetPhysicalDeviceMemoryProperties
                          AllocateMemory FreeMemory MapMemory UnmapMemory FlushMappedMemoryRanges
                          InvalidateMappedMemoryRanges QueueSubmit WaitForFences)
        target_link_options(vulkan_compute_tests PRIVATE "LINKER:--wrap=vk${call}")
    endforeach()
    add_test(NAME vulkan_compute COMMAND vulkan_compute_tests)
    set_tests_properties(vulkan_compute PROPERTIES TIMEOUT 60)
endif()
