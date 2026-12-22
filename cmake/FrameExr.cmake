set(tinyexr_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tinyexr")
add_library(mms_frame_exr STATIC src/core/image_exr.cpp "${tinyexr_dir}/deps/miniz/miniz.c")
target_include_directories(mms_frame_exr SYSTEM PRIVATE "${tinyexr_dir}" "${tinyexr_dir}/deps/miniz")
target_compile_definitions(mms_frame_exr PRIVATE MINIZ_NO_ARCHIVE_APIS MINIZ_NO_STDIO MINIZ_NO_TIME
    MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
target_include_directories(mms_frame_exr PUBLIC src include)
install(FILES "${tinyexr_dir}/NOTICES.txt" DESTINATION licenses RENAME TinyEXR-LICENSE.txt)
target_compile_definitions(mms_render PRIVATE MMS_IMAGE_OUTPUT=1)
target_link_libraries(mms_render PRIVATE mms_frame_exr)
