# GameLink branding for the Windows build: the host runs as gamelink.exe under the GameLinkService service
# (gamelinksvc.exe). PROJECT_NAME (GameLink) and the config file names (gamelink.conf, gamelink.log,
# gamelink_state.json) are set in CMakeLists.txt and src/config.cpp.
if(WIN32)
    set_target_properties(sunshine PROPERTIES OUTPUT_NAME gamelink)
    if(TARGET sunshinesvc)
        set_target_properties(sunshinesvc PROPERTIES OUTPUT_NAME gamelinksvc)
        target_compile_definitions(sunshinesvc PRIVATE
                SERVICE_NAME_VALUE="GameLinkService"
                HOST_EXE_VALUE=L"gamelink.exe"
                SERVICE_LOG_VALUE=L"gamelink.log")
    endif()
endif()
