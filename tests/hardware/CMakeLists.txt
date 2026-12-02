include_directories(${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/tests/interop)

if(WII)
    # Wii app: link order puts wiistero (and its WebRTC stack) before libogc's own dependencies.
    add_executable(wiistero_hwtest wii_main.cpp)
    target_link_libraries(wiistero_hwtest PRIVATE wiistero fat wiiuse bte ogc m)
    find_program(WIISTERO_ELF2DOL elf2dol HINTS $ENV{DEVKITPRO}/tools/bin)
    if(WIISTERO_ELF2DOL)
        add_custom_command(TARGET wiistero_hwtest POST_BUILD
            COMMAND ${WIISTERO_ELF2DOL} $<TARGET_FILE:wiistero_hwtest> ${CMAKE_CURRENT_BINARY_DIR}/boot.dol
            COMMENT "Creating boot.dol")
    endif()
elseif(WIISTERO_PLATFORM STREQUAL "3ds")
    # 3DS app: converted to a .3dsx with devkitPro's 3dsxtool.
    add_executable(wiistero_hwtest_3ds 3ds_main.cpp)
    target_link_libraries(wiistero_hwtest_3ds PRIVATE wiistero ctru m)
    find_program(WIISTERO_3DSXTOOL 3dsxtool HINTS $ENV{DEVKITPRO}/tools/bin)
    if(WIISTERO_3DSXTOOL)
        add_custom_command(TARGET wiistero_hwtest_3ds POST_BUILD
            COMMAND ${WIISTERO_3DSXTOOL} $<TARGET_FILE:wiistero_hwtest_3ds> ${CMAKE_CURRENT_BINARY_DIR}/wiistero_hwtest_3ds.3dsx
            COMMENT "Creating wiistero_hwtest_3ds.3dsx")
    endif()
else()
    if(NOT WIISTERO_PLATFORM STREQUAL "desktop")
        message(FATAL_ERROR "The hardware test agent only exists for the Wii, the 3DS and as a desktop rehearsal build "
                            "(platform: ${WIISTERO_PLATFORM}); configure with -DWIISTERO_BUILD_HARDWARE_TEST=OFF")
    endif()
    add_executable(wiistero_hwtest_agent desktop_main.cpp)
    target_link_libraries(wiistero_hwtest_agent PRIVATE wiistero)
endif()
