# Nintendo 3DS backend (devkitARM + libctru): see cmake/wiistero_platform.cmake for the module contract.
# Toolchain: cmake/3DSToolchain.cmake (sets NINTENDO_3DS); devkitPro's own 3DS.cmake works as well.
include(${CMAKE_CURRENT_LIST_DIR}/../common/console.cmake)
set(WIISTERO_3DS_DIR "${CMAKE_CURRENT_LIST_DIR}")
# 3dsx executables are linked statically at a fixed address: position-independent code only costs size and speed.
set(WIISTERO_PLATFORM_PIC OFF)

set(WIISTERO_PLATFORM_SOURCES
    ${WIISTERO_3DS_DIR}/platform_3ds.cpp
    ${WIISTERO_3DS_DIR}/compat/ctru_threads.c
    ${WIISTERO_CONSOLE_DIR}/console_mbedtls.cpp)
set(WIISTERO_PLATFORM_MBEDTLS_CONFIG ${WIISTERO_3DS_DIR}/mbedtls_config.h)
# libctru frees detached threads itself, so only libjuice's random source needs patching.
set(WIISTERO_PLATFORM_LIBDATACHANNEL_PATCH PATCH_COMMAND ${CMAKE_COMMAND} -DDC_DIR=<SOURCE_DIR>
    -P ${WIISTERO_CONSOLE_DIR}/patch_libdatachannel.cmake)

# Build-time tuning (empty = built-in default; see compat/ctru_threads.c and platform_3ds.cpp).
set(WIISTERO_3DS_THREAD_STACK_SIZE "" CACHE STRING "3DS: stack size in bytes of worker threads (default 262144)")
set(WIISTERO_3DS_THREAD_PRIORITY_OFFSET "" CACHE STRING "3DS: worker thread priority relative to the creating thread (default 0)")
set(WIISTERO_3DS_THREAD_CORE "" CACHE STRING "3DS: core id for worker threads (default 0)")
set(WIISTERO_3DS_SOC_BUFFER_SIZE "" CACHE STRING "3DS: size of the socket service buffer, multiple of 0x1000 (default 0x100000)")

function(wiistero_platform_prepare_dependencies)
    # Headers libctru lacks for libjuice/usrsctp/libdatachannel: the shared POSIX ones (sys/uio.h, ifaddrs.h, ...) and
    # the IPv6 types (netinet/in.h wrapper, which must be found before libctru's own header). Passed as -I flags,
    # which GCC searches before the SDK's -isystem directories and which reach CMake's try_compile checks too.
    foreach(lang IN ITEMS C CXX)
        set(CMAKE_${lang}_FLAGS
            "${CMAKE_${lang}_FLAGS} -I${WIISTERO_3DS_DIR}/compat/include -I${WIISTERO_CONSOLE_DIR}/compat/include"
            PARENT_SCOPE)
    endforeach()
    # usrsctp builds its IPv6 paths by default; the 3DS network stack is IPv4 only.
    set(sctp_inet6 OFF CACHE BOOL "" FORCE)
endfunction()

function(wiistero_platform_configure_dependencies)
    # libctru lacks a few POSIX pieces that libjuice and usrsctp use (see compat/ and ../common/compat).
    wiistero_console_configure_libdatachannel(wiistero_3ds_compat SOURCES ${WIISTERO_3DS_DIR}/compat/ctru_compat.c)
    # libdatachannel forces position-independent code on, which makes its thread_local variables use the dynamic TLS model
    # (__tls_get_addr); libctru only implements the static (-mtp=soft) one.
    foreach(dep IN ITEMS datachannel datachannel-static juice juice-static usrsctp)
        if(TARGET ${dep})
            set_target_properties(${dep} PROPERTIES POSITION_INDEPENDENT_CODE OFF)
        endif()
    endforeach()
    # Socket constants, the cmsg API and byte-order functions that libctru's headers lack.
    if(TARGET usrsctp)
        target_compile_options(usrsctp PRIVATE "SHELL:-include ${WIISTERO_3DS_DIR}/compat/ctru_extras.h")
    endif()
    foreach(dep IN ITEMS datachannel datachannel-static)
        if(TARGET ${dep})
            target_compile_options(${dep} PRIVATE
                "SHELL:$<$<COMPILE_LANGUAGE:CXX>:-include ${WIISTERO_3DS_DIR}/compat/ctru_extras.h>")
        endif()
    endforeach()
endfunction()

function(wiistero_platform_configure target)
    target_compile_definitions(${target} PUBLIC WIISTERO_PLATFORM_3DS=1)
    foreach(opt IN ITEMS THREAD_STACK_SIZE THREAD_PRIORITY_OFFSET THREAD_CORE SOC_BUFFER_SIZE)
        if(NOT "${WIISTERO_3DS_${opt}}" STREQUAL "")
            set_property(SOURCE ${WIISTERO_3DS_DIR}/platform_3ds.cpp ${WIISTERO_3DS_DIR}/compat/ctru_threads.c
                         APPEND PROPERTY COMPILE_DEFINITIONS WIISTERO_3DS_${opt}=${WIISTERO_3DS_${opt}})
        endif()
    endforeach()
    # Worker threads (std::thread) get a bigger stack than libctru's 32 KiB (compat/ctru_threads.c).
    target_link_options(${target} PUBLIC "LINKER:--wrap=__syscall_thread_create")
    target_link_libraries(${target} PUBLIC ctru m)
    if(TARGET mbedx509)
        # mbedTLS calls inet_pton() from libctru. Static libraries are scanned once, in order: tying libctru to mbedx509
        # puts it after mbedTLS on the link line however the game lists its own libraries.
        target_link_libraries(mbedx509 PUBLIC ctru)
    endif()
    if(TARGET wiistero_3ds_compat)
        # POSIX shims for libjuice/usrsctp. The emulated pipe() needs poll/read/write/close/fcntl wrapped, and libctru
        # must come after it on the link line.
        target_link_libraries(wiistero_3ds_compat PUBLIC ctru m)
        target_link_libraries(${target} PUBLIC wiistero_3ds_compat)
        target_link_options(${target} PUBLIC "LINKER:--wrap=poll,--wrap=read,--wrap=write,--wrap=close,--wrap=fcntl,--wrap=getaddrinfo")
    endif()
endfunction()
