# Interface scaling belongs to the installation. Keep the three test settings
# beside a private copy of the test executable, away from other test hosts.
foreach(percent IN ITEMS 100 150 200)
    set(root "${OUT}/ui-${percent}")
    file(MAKE_DIRECTORY "${root}/data")
    file(COPY_FILE "${HOST}" "${root}/bone_scale_hud_tests.exe" ONLY_IF_DIFFERENT)
    file(WRITE "${root}/data/settings.json"
        "{\"schemaVersion\":1,\"sections\":{\"uiScaling\":{\"percent\":${percent}}}}")
    execute_process(COMMAND "${root}/bone_scale_hud_tests.exe" "${OUT}" "${percent}"
        WORKING_DIRECTORY "${root}" COMMAND_ERROR_IS_FATAL ANY)
endforeach()
