cmake_minimum_required(VERSION 3.21)
project(MmsPathTracing LANGUAGES C CXX RC)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "MMS Path Tracing requires Windows x64")
endif()

find_program(DXC NAMES dxc HINTS
    "$ENV{WindowsSdkDir}/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
    "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
    REQUIRED)
# Keep unstripped development bytecode separate in multi-configuration builds.
set(shader_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders/$<CONFIG>")
function(compile_shader name entry profile source)
    set(output "${shader_dir}/${name}.h")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${shader_dir}"
        COMMAND "${DXC}" -T "${profile}" -E "${entry}" -O3 -WX ${ARGN}
            $<$<CONFIG:Release>:-Qstrip_reflect> $<$<CONFIG:Release>:-Qstrip_debug>
            -Vn "${name}Bytecode" -Fh "${output}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}"
        DEPENDS "${source}" software_bvh_common.hlsli software_trace.hlsli
        VERBATIM)
    target_sources(MmsPathTracing PRIVATE "${output}")
endfunction()

set(tinyexr_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party/tinyexr")
add_library(MmsEnvironmentExr STATIC environment_exr.cpp "${tinyexr_dir}/deps/miniz/miniz.c")
target_include_directories(MmsEnvironmentExr SYSTEM PRIVATE "${tinyexr_dir}" "${tinyexr_dir}/deps/miniz")
target_compile_features(MmsEnvironmentExr PRIVATE cxx_std_17)
target_compile_options(MmsEnvironmentExr PRIVATE /utf-8)
target_compile_definitions(MmsEnvironmentExr PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
    MINIZ_NO_ARCHIVE_APIS MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
set_target_properties(MmsEnvironmentExr PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(MmsPathTracing SHARED plugin.cpp plugin.def)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../../sdk/mms/cmake/embed_manifest.cmake")
mms_embed_plugin_manifest(MmsPathTracing plugin.json)
compile_shader(Trace Trace cs_6_5 path_tracing.hlsl)
compile_shader(TraceSoftware Trace cs_6_0 path_tracing.hlsl -D SOFTWARE_TRACE=1)
compile_shader(TraceWarp Trace cs_6_0 path_tracing.hlsl -D SOFTWARE_TRACE=1 -D WARP_TRACE=1)
compile_shader(TraceLighting Trace cs_6_5 path_tracing.hlsl -D LIGHTING_TAKEOVER=1)
compile_shader(TraceLightingSoftware Trace cs_6_0 path_tracing.hlsl -D SOFTWARE_TRACE=1 -D LIGHTING_TAKEOVER=1)
compile_shader(TraceLightingWarp Trace cs_6_0 path_tracing.hlsl -D SOFTWARE_TRACE=1 -D WARP_TRACE=1 -D LIGHTING_TAKEOVER=1)
compile_shader(ExportLighting ExportLighting ps_6_0 path_tracing.hlsl)
compile_shader(ExportSceneLights ExportLighting ps_6_0 path_tracing.hlsl -D EXPORT_SCENE_LIGHTS=1)
compile_shader(ExportPaths ExportLighting ps_6_0 path_tracing.hlsl -D EXPORT_PATHS=1)
compile_shader(ExportScenePaths ExportLighting ps_6_0 path_tracing.hlsl -D EXPORT_PATHS=1 -D EXPORT_SCENE_LIGHTS=1)
compile_shader(Denoise Denoise cs_6_0 path_tracing.hlsl)
compile_shader(ResolveToon ResolveToon cs_6_0 path_tracing.hlsl)
compile_shader(Fullscreen Fullscreen vs_6_0 path_tracing.hlsl)
compile_shader(EnvironmentBackground EnvironmentBackground ps_6_0 path_tracing.hlsl)
compile_shader(Composite Composite ps_6_0 path_tracing.hlsl)
compile_shader(CompositeDepth Composite ps_6_0 path_tracing.hlsl -D LAYER_DEPTH=1)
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
    compile_shader(CompositeDepthRr Composite ps_6_0 path_tracing.hlsl -D RAY_RECONSTRUCTION=1 -D LAYER_DEPTH=1)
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
add_executable(MmsPathTracingLayerTests EXCLUDE_FROM_ALL layer_tests.cpp)
add_dependencies(MmsPathTracingLayerTests MmsPathTracing)
add_executable(MmsPathTracingSettingsTests EXCLUDE_FROM_ALL settings_tests.cpp)
add_executable(MmsPathTracingEnvironmentTests EXCLUDE_FROM_ALL environment_tests.cpp)
foreach(target MmsPathTracing MmsPathTracingLayerTests MmsPathTracingSettingsTests MmsPathTracingEnvironmentTests)
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_compile_options(${target} PRIVATE /utf-8 /W4)
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(${target} PRIVATE ../../../sdk/mms/include "${shader_dir}")
    target_link_libraries(${target} PRIVATE MmsEnvironmentExr d3d12 dxgi user32 gdi32 uxtheme comdlg32 ole32 windowscodecs)
    set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endforeach()
add_custom_command(TARGET MmsPathTracing POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/plugin.json" "$<TARGET_FILE_DIR:MmsPathTracing>/plugin.json"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/lighting.ini" "$<TARGET_FILE_DIR:MmsPathTracing>/lighting.ini"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${tinyexr_dir}/NOTICES.txt" "$<TARGET_FILE_DIR:MmsPathTracing>/TinyEXR-LICENSE.txt"
    VERBATIM)
