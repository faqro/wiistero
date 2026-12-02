# Patches libdatachannel's tree for the console ports. Run by FetchContent as PATCH_COMMAND:
#   cmake -DDC_DIR=<libdatachannel source dir> [-DWIISTERO_PATCH_DETACH=ON] -P patch_libdatachannel.cmake
# Idempotent: re-running on an already patched tree changes nothing.
if(NOT DC_DIR)
    message(FATAL_ERROR "DC_DIR (libdatachannel source directory) is required")
endif()

# Only the Wii needs this: rewrites libdatachannel's two std::thread::detach() call sites (Init cleanup thread, async
# candidate resolver) to use wiistero_thread::DetachedThread, which does not leak libogc thread stacks
# (src/utils/detached_thread.hpp). libctru frees detached threads itself.
if(WIISTERO_PATCH_DETACH)
    foreach(file src/impl/init.cpp src/impl/peerconnection.cpp)
        file(READ "${DC_DIR}/${file}" content)
        string(REPLACE "std::thread t(" "wiistero_thread::DetachedThread t(" patched "${content}")
        if(NOT patched STREQUAL content)
            file(WRITE "${DC_DIR}/${file}" "${patched}")
            message(STATUS "Patched ${file} for join-on-detach threads")
        endif()
    endforeach()
endif()

# libdatachannel declares RtcpReportBlock's packet-loss counters as `unsigned int` but defines them with uint32_t, which
# is `unsigned long` on devkitARM's newlib (the 3DS): the definitions then match no declaration. Harmless elsewhere.
set(rtp_cpp "${DC_DIR}/src/rtp.cpp")
file(READ "${rtp_cpp}" content)
string(REPLACE "uint32_t totalPacketsLost," "unsigned int totalPacketsLost," patched "${content}")
string(REPLACE "uint32_t packetsLostCount)" "unsigned int packetsLostCount)" patched "${patched}")
string(REPLACE "uint32_t RtcpReportBlock::getPacketsLostCount() const" "unsigned int RtcpReportBlock::getPacketsLostCount() const" patched "${patched}")
if(NOT patched STREQUAL content)
    file(WRITE "${rtp_cpp}" "${patched}")
    message(STATUS "Patched rtp.cpp for platforms where uint32_t is unsigned long")
endif()

# libjuice has no random source for unknown platforms and falls back on rand() for ICE credentials. Use
# wiistero_console_random_buf() (src/platform/common/compat/console_random.c), which forwards to Wiistero's CSPRNG.
set(juice_random "${DC_DIR}/deps/libjuice/src/random.c")
file(READ "${juice_random}" content)
if(NOT content MATCHES "wiistero_console_random_buf")
    string(REPLACE "#else\nstatic int random_bytes(void *buf, size_t size) {"
        "#elif defined(GEKKO) || defined(__3DS__)\n\nextern void wiistero_console_random_buf(void *buf, size_t size);\nstatic int random_bytes(void *buf, size_t size) {\n\twiistero_console_random_buf(buf, size);\n\treturn 0;\n}\n\n#else\nstatic int random_bytes(void *buf, size_t size) {"
        patched "${content}")
    if(patched STREQUAL content)
        message(FATAL_ERROR "libdatachannel/libjuice changed: random.c patch no longer applies")
    endif()
    file(WRITE "${juice_random}" "${patched}")
    message(STATUS "Patched libjuice random.c for the console ports")
endif()
