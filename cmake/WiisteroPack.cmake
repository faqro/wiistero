# Pre-built packs: stages everything a consumer needs to use Wiistero without building it (see docs/reference/packs.md).
#
#   include(WiisteroPack)
#   wiistero_pack_create(<wiistero target>)
#
# creates the target `wiistero_pack` (not part of `all`) that fills <build>/pack/stage with:
#
#   include/wiistero/...                 public headers (C++ API, Platform SPI, generated version.hpp)
#   lib/                                 every static library, plus the ones the platform module adds
#   cmake/wiistero-config.cmake          find_package(wiistero CONFIG) exports wiistero::wiistero
#   cmake/wiistero-config-version.cmake
#   LICENSE, NOTICE.txt
#   (whatever the platform module adds through wiistero_platform_configure_pack(), for example a wiistero.mk)
#
# scripts/make_pack.py then adds wiistero-pack.json and creates the archive plus the standalone manifest.
#
# Inputs from the platform module (all optional, see cmake/wiistero_platform.cmake):
#   WIISTERO_PLATFORM_PACK_TARGETS             Extra static library targets to ship, placed right after the wiistero library.
#   WIISTERO_PLATFORM_PACK_LINK_LIBRARIES      System libraries / imported targets after the static libraries.
#   WIISTERO_PLATFORM_PACK_LINK_OPTIONS        Link options (for example LINKER:--wrap=...).
#   WIISTERO_PLATFORM_PACK_COMPILE_DEFINITIONS Definitions the consumer needs.
#   WIISTERO_PLATFORM_PACK_FIND_DEPENDENCIES   Packages for find_dependency() in wiistero-config.cmake.

function(wiistero_pack_create wiistero_target)
    set(stage "${PROJECT_BINARY_DIR}/pack/stage")
    set(WIISTERO_PACK_STAGE_DIR "${stage}" CACHE INTERNAL "Where the wiistero_pack target stages the pack")

    # Static libraries in link order: wiistero, the platform's, then the dependencies. libdatachannel and libjuice build a
    # "-static" twin of the same code: ship one of each.
    set(ordered ${wiistero_target} ${WIISTERO_PLATFORM_PACK_TARGETS})
    foreach(alternatives IN ITEMS "datachannel-static|datachannel" "juice-static|juice")
        string(REPLACE "|" ";" alternatives "${alternatives}")
        foreach(t IN LISTS alternatives)
            if(TARGET ${t})
                list(APPEND ordered ${t})
                break()
            endif()
        endforeach()
    endforeach()
    list(APPEND ordered usrsctp mbedtls mbedx509 mbedcrypto everest p256m)
    set(libs "")
    foreach(t IN LISTS ordered)
        if(TARGET ${t})
            get_target_property(type ${t} TYPE)
            if(type STREQUAL "STATIC_LIBRARY")
                list(APPEND libs ${t})
            endif()
        endif()
    endforeach()
    list(REMOVE_DUPLICATES libs)
    set(WIISTERO_PACK_LIBRARY_TARGETS "${libs}" CACHE INTERNAL "Static library targets that make up a pack, in link order")

    # Plain system library names the dependencies link (iphlpapi for usrsctp on Windows, ...): the consumer links them too.
    set(auto_syslibs "")
    foreach(t IN LISTS libs)
        foreach(prop IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
            get_target_property(items ${t} ${prop})
            foreach(i IN LISTS items)
                if(i MATCHES "^[A-Za-z0-9_+.]+$" AND NOT TARGET ${i})
                    list(APPEND auto_syslibs ${i})
                endif()
            endforeach()
        endforeach()
    endforeach()
    list(REMOVE_DUPLICATES auto_syslibs)
    list(APPEND WIISTERO_PLATFORM_PACK_LINK_LIBRARIES ${auto_syslibs})
    list(REMOVE_DUPLICATES WIISTERO_PLATFORM_PACK_LINK_LIBRARIES)

    set(commands
        COMMAND ${CMAKE_COMMAND} -E make_directory ${stage}/lib ${stage}/cmake
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${WIISTERO_CORE_DIR}/include ${stage}/include
        COMMAND ${CMAKE_COMMAND} -E rm -f ${stage}/include/wiistero/version.hpp.in
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${WIISTERO_GENERATED_INCLUDE_DIR}/wiistero/version.hpp ${stage}/include/wiistero/version.hpp
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${WIISTERO_CORE_DIR}/LICENSE ${stage}/LICENSE)
    set(link_files "")
    foreach(t IN LISTS libs)
        list(APPEND commands COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:${t}> ${stage}/lib/)
        string(APPEND link_files "    \"$<TARGET_FILE_NAME:${t}>\"\n")
    endforeach()

    # NOTICE: what is inside and where the sources of the modified third-party code are.
    set(notice "Wiistero ${WIISTERO_VERSION_STRING} (platform module: ${WIISTERO_PLATFORM})\n"
               "Trystero wire protocol: ${WIISTERO_PROTOCOL_VERSION}\n\n"
               "This pack statically links:\n"
               "  mbedTLS ${WIISTERO_MBEDTLS_VERSION} (Apache-2.0 OR GPL-2.0-or-later)\n")
    if(WIISTERO_BUILD_WEBRTC)
        string(APPEND notice
               "  libdatachannel ${WIISTERO_LIBDATACHANNEL_TAG} (MPL-2.0), with libjuice (MPL-2.0) and usrsctp (BSD-3-Clause)\n"
               "  libdatachannel/libjuice may carry patches (cmake/patches/ in the core repository and the platform\n"
               "  module's own patch scripts); the patched source is available from the repositories named in\n"
               "  wiistero-pack.json (source.git, source.tag).\n")
    endif()
    if(WIISTERO_PLATFORM_PACK_NOTICE)
        string(APPEND notice "\nThe platform module also embeds:\n" ${WIISTERO_PLATFORM_PACK_NOTICE})
    endif()
    string(REPLACE ";" "" notice "${notice}")
    file(GENERATE OUTPUT ${stage}/NOTICE.txt CONTENT "${notice}")

    # wiistero-config.cmake
    set(defs_cmd "")
    if(WIISTERO_PLATFORM_PACK_COMPILE_DEFINITIONS)
        string(REPLACE ";" "\" \"" defs "${WIISTERO_PLATFORM_PACK_COMPILE_DEFINITIONS}")
        set(defs_cmd "    target_compile_definitions(wiistero::wiistero INTERFACE \"${defs}\")\n")
    endif()
    set(opts_cmd "")
    if(WIISTERO_PLATFORM_PACK_LINK_OPTIONS)
        string(REPLACE ";" "\" \"" opts "${WIISTERO_PLATFORM_PACK_LINK_OPTIONS}")
        set(opts_cmd "    target_link_options(wiistero::wiistero INTERFACE \"${opts}\")\n")
    endif()
    set(syslibs "")
    foreach(l IN LISTS WIISTERO_PLATFORM_PACK_LINK_LIBRARIES)
        string(APPEND syslibs " ${l}")
    endforeach()
    set(finds "")
    foreach(p IN LISTS WIISTERO_PLATFORM_PACK_FIND_DEPENDENCIES)
        string(APPEND finds "find_dependency(${p})\n")
    endforeach()
    file(GENERATE OUTPUT ${stage}/cmake/wiistero-config.cmake CONTENT
"# Generated by Wiistero's wiistero_pack target (${WIISTERO_VERSION_STRING}, platform module ${WIISTERO_PLATFORM}).
#   find_package(wiistero CONFIG REQUIRED)       # with CMAKE_PREFIX_PATH or wiistero_DIR pointing at this pack
#   target_link_libraries(mygame PRIVATE wiistero::wiistero)
include(CMakeFindDependencyMacro)
${finds}
get_filename_component(_wiistero_root \"\${CMAKE_CURRENT_LIST_DIR}/..\" ABSOLUTE)
set(wiistero_VERSION_STRING \"${WIISTERO_VERSION_STRING}\")
set(wiistero_PROTOCOL_VERSION \"${WIISTERO_PROTOCOL_VERSION}\")
set(wiistero_PLATFORM \"${WIISTERO_PLATFORM}\")
set(wiistero_ROOT_DIR \"\${_wiistero_root}\")
if(NOT TARGET wiistero::wiistero)
    set(_wiistero_files
${link_files}    )
    set(_wiistero_libs \"\")
    foreach(_f IN LISTS _wiistero_files)
        list(APPEND _wiistero_libs \"\${_wiistero_root}/lib/\${_f}\")
    endforeach()
    # Static libraries reference each other in both directions on some platforms: let GNU ld rescan them.
    if(NOT MSVC AND NOT APPLE)
        set(_wiistero_libs -Wl,--start-group \${_wiistero_libs} -Wl,--end-group)
    endif()
    add_library(wiistero::wiistero INTERFACE IMPORTED)
    set_target_properties(wiistero::wiistero PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES \"\${_wiistero_root}/include\"
        INTERFACE_COMPILE_FEATURES cxx_std_17)
${defs_cmd}${opts_cmd}    target_link_libraries(wiistero::wiistero INTERFACE \${_wiistero_libs}${syslibs})
    unset(_wiistero_files)
    unset(_wiistero_libs)
endif()
unset(_wiistero_root)
")
    # find_package() versions are numeric: the Trystero protocol version (0.27.0) is what find_package(wiistero 0.27)
    # matches; the full release version is in wiistero_VERSION_STRING.
    file(GENERATE OUTPUT ${stage}/cmake/wiistero-config-version.cmake CONTENT
"set(PACKAGE_VERSION \"${WIISTERO_PROTOCOL_VERSION}\")
if(PACKAGE_FIND_VERSION VERSION_GREATER PACKAGE_VERSION)
    set(PACKAGE_VERSION_COMPATIBLE FALSE)
elseif(PACKAGE_FIND_VERSION_MAJOR EQUAL ${WIISTERO_PROTOCOL_MAJOR} AND PACKAGE_FIND_VERSION_MINOR EQUAL ${WIISTERO_PROTOCOL_MINOR} OR NOT PACKAGE_FIND_VERSION)
    set(PACKAGE_VERSION_COMPATIBLE TRUE)
    if(PACKAGE_FIND_VERSION STREQUAL PACKAGE_VERSION)
        set(PACKAGE_VERSION_EXACT TRUE)
    endif()
else()
    set(PACKAGE_VERSION_COMPATIBLE FALSE)
endif()
")

    add_custom_target(wiistero_pack ${commands}
        COMMENT "Staging the Wiistero pack in ${stage}")
    add_dependencies(wiistero_pack ${libs})
    if(COMMAND wiistero_platform_configure_pack)
        wiistero_platform_configure_pack(wiistero_pack "${stage}")
    endif()
endfunction()
