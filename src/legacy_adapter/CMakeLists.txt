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
    ../plugins/legacy_mmd_provider.cpp
    ../plugins/legacy_effect_vtable.cpp
    "${facade_exports}")
target_include_directories(MMDFacade PRIVATE ../../third_party/dxsdk-d3dx/include)
if(TARGET mms_legacy_mmhack_core)
    target_sources(MMDFacade PRIVATE "${mmhack_dir}/dll_entry.cpp")
    target_compile_definitions(MMDFacade PRIVATE MMS_COMBINED_LEGACY_BRIDGE=1)
    target_link_libraries(MMDFacade PRIVATE mms_legacy_mmhack_core)
endif()

target_compile_features(MMDFacade PRIVATE cxx_std_17)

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
