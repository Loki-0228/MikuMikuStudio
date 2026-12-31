cmake_minimum_required(VERSION 3.21)

# MMDFacade provides the executable and MMDPlugin exports in both build modes.
# The full host build also attaches the built-in MME bridge.
project(MMDFacade LANGUAGES CXX)
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "MMDFacade requires an x64 build.")
endif()

if(NOT MSVC)
    message(FATAL_ERROR
        "MMDFacade requires MSVC: its 37 export ordinals are pinned by MMDFacade.def.")
endif()

# Static CRT (/MT) needs the CMP0091 runtime-library selection.
cmake_policy(SET CMP0091 NEW)

set(facade_exports "${CMAKE_CURRENT_SOURCE_DIR}/MMDFacade.def")
if(TARGET mms_legacy_mmhack_core)
    set(mmhack_dir "${CMAKE_CURRENT_SOURCE_DIR}/../legacy_mmhack")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${facade_exports}" "${mmhack_dir}/MMHack.def")
    file(READ "${facade_exports}" export_defs)
    file(STRINGS "${mmhack_dir}/MMHack.def" mmhack_exports REGEX "^ +[A-Za-z0-9_]+ +@[0-9]+")
    # The regular PE import rewrite uses the same MMHack ordinal offset.
    foreach(symbol IN LISTS mmhack_exports)
        string(REGEX MATCH "^ +([A-Za-z0-9_]+) +@([0-9]+)" entry "${symbol}")
        math(EXPR ordinal "100 + ${CMAKE_MATCH_2}")
        string(APPEND export_defs "\n    ${CMAKE_MATCH_1} @${ordinal} PRIVATE")
    endforeach()
    string(APPEND export_defs "\n    MMSInitializeBuiltinMme @126 PRIVATE\n"
        "    MMSQueueMmeSaveV1 @159 PRIVATE\n"
        "    MMSCanCaptureMmeAssignmentsV1 @160 PRIVATE\n"
        "    MMSWrapIsolatedMmeFactoryV1 @161 PRIVATE\n")
    set(facade_exports "${CMAKE_CURRENT_BINARY_DIR}/MMDFacade-combined.def")
    file(GENERATE OUTPUT "${facade_exports}" CONTENT "${export_defs}")
endif()

# MSVC keeps the ordinal numbers from the .def file.
add_library(MMDFacade SHARED
    adapter.cpp
    facade_compat_hooks.cpp
    native_scene.cpp
    native_attachment.cpp
    parent_projection.cpp
    ../plugins/legacy_mmd_provider.cpp
    ../plugins/legacy_effect_vtable.cpp
    "${facade_exports}")
target_include_directories(MMDFacade PRIVATE ../../third_party/dxsdk-d3dx/include)
target_link_libraries(MMDFacade PRIVATE comctl32 psapi)
if(TARGET mms_legacy_mmhack_core)
    target_sources(MMDFacade PRIVATE "${mmhack_dir}/dll_entry.cpp")
    target_compile_definitions(MMDFacade PRIVATE MMS_COMBINED_LEGACY_BRIDGE=1)
    target_link_libraries(MMDFacade PRIVATE mms_legacy_mmhack_core)
endif()

target_compile_features(MMDFacade PRIVATE cxx_std_17)
target_link_options(MMDFacade PRIVATE /EXPORT:MMSPluginGetApi /EXPORT:MMSFacadeProjectEditorFlags /EXPORT:MMSFacadeReadAccessoryAttachment /EXPORT:MMSFacadeReadObjectNameW /EXPORT:MMSFacadeReadObjectSourcePathW /EXPORT:MMSFacadeReadObjectSourcePathAtW /EXPORT:MMSFacadeSetHostBridgeV1 /EXPORT:MMSFacadeQueryCompatHooksV1 /EXPORT:MMSFacadeStartMcpBridge /EXPORT:MMSFacadeStopMcpBridge)
target_link_options(MMDFacade PRIVATE /EXPORT:MMSFacadeReadTimeline /EXPORT:MMSFacadeReadAccessoryTracks /EXPORT:MMSFacadeReadModelRow /EXPORT:MMSFacadeCaptureAccessoryParents /EXPORT:MMSFacadeApplyAccessoryParents
    /EXPORT:MMSFacadeReadModelTracks /EXPORT:MMSFacadeReadModelTrackLabels /EXPORT:MMSFacadeReadModelMarks
    /EXPORT:MMSFacadeReadBoneEdits /EXPORT:MMSFacadeReadLocalBoneSamples /EXPORT:MMSFacadeReadBoneKeys
    /EXPORT:MMSFacadeReadLocalMorphs /EXPORT:MMSFacadeReadMorphKeys /EXPORT:MMSFacadeReadTrackStates
    /EXPORT:MMSFacadeReadDisplayKeys /EXPORT:MMSFacadeReadCurveRateState /EXPORT:MMSFacadeReadPointerState /EXPORT:MMSFacadeReadUiCoordApis
    /EXPORT:MMSFacadeApplyPoseBatch
    /EXPORT:MMSFacadeApplyBoneKeys /EXPORT:MMSFacadeApplyMorphKeys /EXPORT:MMSFacadeApplyDisplayKeys
    /EXPORT:MMSFacadeCancelAccessoryParents /EXPORT:MMSFacadeReleaseAccessoryParents)

target_compile_definitions(MMDFacade PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    WINVER=0x0601
    _WIN32_WINNT=0x0601
)

# Same MSVC language settings as the host project: UTF-8 sources, strict
# conformance, the repository warning level.
target_compile_options(MMDFacade PRIVATE
    /utf-8
    /W3
    /permissive-
)

set_target_properties(MMDFacade PROPERTIES
    OUTPUT_NAME MMDFacade
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

if(TARGET mikumikustudio_core)
    add_executable(facade_parent_projection_tests EXCLUDE_FROM_ALL
        ../../tests/plugins/facade_parent_projection_tests.cpp native_scene.cpp native_attachment.cpp parent_projection.cpp)
    target_compile_features(facade_parent_projection_tests PRIVATE cxx_std_17)
    target_compile_options(facade_parent_projection_tests PRIVATE /utf-8 /W4)
    get_target_property(parent_projection_options facade_parent_projection_tests COMPILE_OPTIONS)
    list(REMOVE_ITEM parent_projection_options /Zc:offsetof-)
    set_property(TARGET facade_parent_projection_tests PROPERTY COMPILE_OPTIONS "${parent_projection_options}")
    target_include_directories(facade_parent_projection_tests PRIVATE ../../third_party/dxsdk-d3dx/include)
    target_compile_definitions(facade_parent_projection_tests PRIVATE
        "MMS_MMD_REFERENCE_HEADER=\"${MMS_MMD_REFERENCE_HEADER}\"" WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(facade_parent_projection_tests PRIVATE user32)
    set_target_properties(facade_parent_projection_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>")
    add_test(NAME facade_parent_projection COMMAND facade_parent_projection_tests)
    add_executable(facade_native_scene_tests EXCLUDE_FROM_ALL
        ../../tests/plugins/facade_native_scene_tests.cpp native_scene.cpp native_attachment.cpp parent_projection.cpp)
    target_compile_features(facade_native_scene_tests PRIVATE cxx_std_17)
    target_compile_options(facade_native_scene_tests PRIVATE /utf-8 /W4)
    target_compile_definitions(facade_native_scene_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX WINVER=0x0601 _WIN32_WINNT=0x0601)
    target_link_libraries(facade_native_scene_tests PRIVATE user32)
    set_target_properties(facade_native_scene_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>"
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_test(NAME facade_native_scene COMMAND facade_native_scene_tests)
    add_executable(facade_native_name_tests EXCLUDE_FROM_ALL
        ../../tests/plugins/facade_native_name_tests.cpp native_scene.cpp native_attachment.cpp parent_projection.cpp)
    target_compile_features(facade_native_name_tests PRIVATE cxx_std_17)
    target_compile_options(facade_native_name_tests PRIVATE /utf-8 /W4 /EHsc)
    target_compile_definitions(facade_native_name_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX WINVER=0x0601 _WIN32_WINNT=0x0601)
    target_link_libraries(facade_native_name_tests PRIVATE user32)
    set_target_properties(facade_native_name_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>"
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_test(NAME facade_native_name COMMAND facade_native_name_tests)
    add_executable(facade_native_host_tests EXCLUDE_FROM_ALL
        ../../tests/plugins/facade_native_host_tests.cpp native_scene.cpp native_attachment.cpp parent_projection.cpp)
    target_compile_features(facade_native_host_tests PRIVATE cxx_std_17)
    target_compile_options(facade_native_host_tests PRIVATE /utf-8 /W4)
    target_include_directories(facade_native_host_tests PRIVATE ../../src/plugins)
    target_link_libraries(facade_native_host_tests PRIVATE mikumikustudio_core minhook::minhook winmm dsound)
    target_link_options(facade_native_host_tests PRIVATE /EXPORT:MMSPluginGetApi)
    set_target_properties(facade_native_host_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>")
    add_test(NAME facade_native_host COMMAND facade_native_host_tests)
    add_executable(facade_native_attachment_tests EXCLUDE_FROM_ALL
        ../../tests/plugins/facade_native_attachment_tests.cpp native_attachment.cpp)
    target_compile_features(facade_native_attachment_tests PRIVATE cxx_std_17)
    target_compile_options(facade_native_attachment_tests PRIVATE /utf-8 /W4)
    target_link_libraries(facade_native_attachment_tests PRIVATE mms_legacy_mmhack_core)
    set_target_properties(facade_native_attachment_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>"
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_test(NAME facade_native_attachment COMMAND facade_native_attachment_tests)
    add_executable(scene_live_host_tests EXCLUDE_FROM_ALL ../../tests/plugins/scene_live_host_tests.cpp)
    target_include_directories(scene_live_host_tests PRIVATE ../../src/plugins)
    target_compile_features(scene_live_host_tests PRIVATE cxx_std_17)
    target_compile_options(scene_live_host_tests PRIVATE /utf-8 /W4)
    target_link_libraries(scene_live_host_tests PRIVATE mikumikustudio_core minhook::minhook winmm dsound)
    set_target_properties(scene_live_host_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>")
    add_test(NAME scene_live_host COMMAND scene_live_host_tests)
    foreach(mode native legacy)
        add_library(facade_flags_${mode}_probe MODULE EXCLUDE_FROM_ALL ../../tests/plugins/facade_native_flags_probe.cpp)
        target_compile_features(facade_flags_${mode}_probe PRIVATE cxx_std_17)
        target_compile_options(facade_flags_${mode}_probe PRIVATE /utf-8)
        get_target_property(flag_probe_options facade_flags_${mode}_probe COMPILE_OPTIONS)
        list(REMOVE_ITEM flag_probe_options /Zc:offsetof-)
        set_property(TARGET facade_flags_${mode}_probe PROPERTY COMPILE_OPTIONS "${flag_probe_options}")
        target_compile_definitions(facade_flags_${mode}_probe PRIVATE
            "MMS_MMD_REFERENCE_HEADER=\"${MMS_MMD_REFERENCE_HEADER}\"")
        target_include_directories(facade_flags_${mode}_probe PRIVATE ../../third_party/dxsdk-d3dx/include)
        target_link_libraries(facade_flags_${mode}_probe PRIVATE user32)
        set_target_properties(facade_flags_${mode}_probe PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>"
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endforeach()
    target_compile_definitions(facade_flags_native_probe PRIVATE MMS_FACADE_FLAGS_NATIVE=1)
    target_link_options(facade_flags_native_probe PRIVATE /EXPORT:MMSPluginGetApi)
    foreach(mode native legacy)
        add_library(facade_attachment_${mode}_probe MODULE EXCLUDE_FROM_ALL ../../tests/plugins/facade_native_attachment_probe.cpp)
        target_compile_features(facade_attachment_${mode}_probe PRIVATE cxx_std_17)
        target_compile_options(facade_attachment_${mode}_probe PRIVATE /utf-8)
        get_target_property(attachment_probe_options facade_attachment_${mode}_probe COMPILE_OPTIONS)
        list(REMOVE_ITEM attachment_probe_options /Zc:offsetof-)
        set_property(TARGET facade_attachment_${mode}_probe PROPERTY COMPILE_OPTIONS "${attachment_probe_options}")
        target_compile_definitions(facade_attachment_${mode}_probe PRIVATE
            "MMS_MMD_REFERENCE_HEADER=\"${MMS_MMD_REFERENCE_HEADER}\"")
        target_include_directories(facade_attachment_${mode}_probe PRIVATE ../../third_party/dxsdk-d3dx/include)
        target_link_libraries(facade_attachment_${mode}_probe PRIVATE user32)
        set_target_properties(facade_attachment_${mode}_probe PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>"
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endforeach()
    target_compile_definitions(facade_attachment_native_probe PRIVATE MMS_FACADE_ATTACHMENT_NATIVE=1)
    target_link_options(facade_attachment_native_probe PRIVATE /EXPORT:MMSPluginGetApi)
    foreach(mode native legacy)
        add_library(facade_parent_write_${mode}_probe MODULE EXCLUDE_FROM_ALL ../../tests/plugins/facade_parent_write_probe.cpp)
        target_compile_features(facade_parent_write_${mode}_probe PRIVATE cxx_std_17)
        target_compile_options(facade_parent_write_${mode}_probe PRIVATE /utf-8)
        get_target_property(parent_write_options facade_parent_write_${mode}_probe COMPILE_OPTIONS)
        list(REMOVE_ITEM parent_write_options /Zc:offsetof-)
        set_property(TARGET facade_parent_write_${mode}_probe PROPERTY COMPILE_OPTIONS "${parent_write_options}")
        target_compile_definitions(facade_parent_write_${mode}_probe PRIVATE
            "MMS_MMD_REFERENCE_HEADER=\"${MMS_MMD_REFERENCE_HEADER}\"")
        target_include_directories(facade_parent_write_${mode}_probe PRIVATE ../../third_party/dxsdk-d3dx/include ../../sdk/mms/include)
        target_link_libraries(facade_parent_write_${mode}_probe PRIVATE user32)
        set_target_properties(facade_parent_write_${mode}_probe PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>"
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endforeach()
    target_compile_definitions(facade_parent_write_native_probe PRIVATE MMS_FACADE_PARENT_WRITE_NATIVE=1)
    target_link_options(facade_parent_write_native_probe PRIVATE /EXPORT:MMSPluginGetApi)
    add_library(scene_name_host_probe MODULE EXCLUDE_FROM_ALL ../../tests/plugins/scene_name_host_probe.cpp)
    target_include_directories(scene_name_host_probe PRIVATE ../../sdk/mms/include)
    target_compile_features(scene_name_host_probe PRIVATE cxx_std_17)
    target_compile_options(scene_name_host_probe PRIVATE /utf-8)
    target_link_options(scene_name_host_probe PRIVATE /EXPORT:MMSPluginGetApi)
    target_link_libraries(scene_name_host_probe PRIVATE user32)
    set_target_properties(scene_name_host_probe PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>"
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
