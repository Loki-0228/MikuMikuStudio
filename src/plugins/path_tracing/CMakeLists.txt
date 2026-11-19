cmake_minimum_required(VERSION 3.21)
project(MmsPathTracing LANGUAGES CXX RC)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "MMS Path Tracing requires Windows x64")
endif()

find_program(DXC NAMES dxc HINTS
    "$ENV{WindowsSdkDir}/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
    "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
    REQUIRED)
function(compile_shader name entry profile source)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${name}.h")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${DXC}" -T "${profile}" -E "${entry}" -O3 -WX ${ARGN}
            -Vn "${name}Bytecode" -Fh "${output}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}"
        DEPENDS "${source}" software_bvh_common.hlsli software_trace.hlsli
        VERBATIM)
    target_sources(MmsPathTracing PRIVATE "${output}")
endfunction()

add_library(MmsPathTracing SHARED plugin.cpp plugin.def)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/mms/cmake/embed_manifest.cmake")
mms_embed_plugin_manifest(MmsPathTracing plugin.json)
compile_shader(Trace Trace cs_6_5 path_tracing.hlsl)
compile_shader(TraceSoftware Trace cs_6_0 path_tracing.hlsl -D SOFTWARE_TRACE=1)
compile_shader(Denoise Denoise cs_6_0 path_tracing.hlsl)
compile_shader(Fullscreen Fullscreen vs_6_0 path_tracing.hlsl)
compile_shader(Composite Composite ps_6_0 path_tracing.hlsl)
set(MMS_NGX_SDK "" CACHE PATH "NVIDIA DLSS SDK root for optional Ray Reconstruction")
if(MMS_NGX_SDK)
    set(ngx_win64 "${MMS_NGX_SDK}/lib/Windows_x86_64")
    if(NOT EXISTS "${MMS_NGX_SDK}/include/nvsdk_ngx_helpers_dlssd_d3d.h" OR
       NOT EXISTS "${ngx_win64}/x64/nvsdk_ngx_s.lib")
        message(FATAL_ERROR "MMS_NGX_SDK must point to a DLSS SDK with the Win64 NGX static library")
    endif()
    target_include_directories(MmsPathTracing SYSTEM PRIVATE "${MMS_NGX_SDK}/include")
    target_link_libraries(MmsPathTracing PRIVATE "${ngx_win64}/x64/nvsdk_ngx_s.lib")
    target_compile_definitions(MmsPathTracing PRIVATE MMS_WITH_NGX=1)
    compile_shader(TraceRr Trace cs_6_5 path_tracing.hlsl -D RAY_RECONSTRUCTION=1)
    compile_shader(CompositeRr Composite ps_6_0 path_tracing.hlsl -D RAY_RECONSTRUCTION=1)
    if(EXISTS "${ngx_win64}/rel/nvngx_dlssd.dll")
        add_custom_command(TARGET MmsPathTracing POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${ngx_win64}/rel/nvngx_dlssd.dll" "$<TARGET_FILE_DIR:MmsPathTracing>/nvngx_dlssd.dll"
            VERBATIM)
    endif()
endif()
foreach(entry ResetBounds FindBounds MakeKeys SortTile MergeKeys MakeLeaves MergeNodes)
    compile_shader(Bvh${entry} ${entry} cs_6_0 software_bvh.hlsl)
endforeach()
target_compile_features(MmsPathTracing PRIVATE cxx_std_17)
target_compile_options(MmsPathTracing PRIVATE /utf-8 /W4)
target_compile_definitions(MmsPathTracing PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(MmsPathTracing PRIVATE ../../../sdk/mms/include "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(MmsPathTracing PRIVATE d3d12 dxgi user32 gdi32 uxtheme comdlg32)
set_target_properties(MmsPathTracing PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_custom_command(TARGET MmsPathTracing POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/plugin.json" "$<TARGET_FILE_DIR:MmsPathTracing>/plugin.json"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/lighting.ini" "$<TARGET_FILE_DIR:MmsPathTracing>/lighting.ini"
    VERBATIM)
