# Embed metadata as data, so discovery does not execute plugin code.
# The caller enables the RC language and keeps the source manifest at build time.
function(mms_embed_plugin_manifest target manifest)
    get_filename_component(manifest "${manifest}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    set(resource "${CMAKE_CURRENT_BINARY_DIR}/${target}_mms_manifest.rc")
    file(GENERATE OUTPUT "${resource}" CONTENT "MMS_PLUGIN_MANIFEST_V1 10 \"${manifest}\"\n")
    set_source_files_properties("${resource}" PROPERTIES OBJECT_DEPENDS "${manifest}")
    target_sources(${target} PRIVATE "${resource}")
endfunction()
