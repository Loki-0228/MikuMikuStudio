cmake_minimum_required(VERSION 3.21)
project(MmsPathTracing LANGUAGES CXX RC)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "MMS Path Tracing requires Windows x64")
endif()

find_program(DXC NAMES dxc HINTS
    "$ENV{WindowsSdkDir}/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
    "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
    REQUIRED)
function(compile_shader entry profile)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${entry}.h")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${DXC}" -T "${profile}" -E "${entry}" -O3 -WX
            -Vn "${entry}Bytecode" -Fh "${output}" "${CMAKE_CURRENT_SOURCE_DIR}/path_tracing.hlsl"
        DEPENDS path_tracing.hlsl
        VERBATIM)
    target_sources(MmsPathTracing PRIVATE "${output}")
endfunction()

add_library(MmsPathTracing SHARED plugin.cpp plugin.def)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/mms/cmake/embed_manifest.cmake")
mms_embed_plugin_manifest(MmsPathTracing plugin.json)
compile_shader(Trace cs_6_5)
compile_shader(Denoise cs_6_0)
compile_shader(Fullscreen vs_6_0)
compile_shader(Composite ps_6_0)
target_compile_features(MmsPathTracing PRIVATE cxx_std_17)
target_compile_options(MmsPathTracing PRIVATE /utf-8 /W4)
target_compile_definitions(MmsPathTracing PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(MmsPathTracing PRIVATE ../../../sdk/mms/include "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(MmsPathTracing PRIVATE d3d12 user32 gdi32)
set_target_properties(MmsPathTracing PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_custom_command(TARGET MmsPathTracing POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/plugin.json" "$<TARGET_FILE_DIR:MmsPathTracing>/plugin.json"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/lighting.ini" "$<TARGET_FILE_DIR:MmsPathTracing>/lighting.ini"
    VERBATIM)
