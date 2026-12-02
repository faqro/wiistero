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
else()
    add_executable(wiistero_hwtest_agent desktop_main.cpp)
    target_link_libraries(wiistero_hwtest_agent PRIVATE wiistero)
endif()
