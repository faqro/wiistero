# Platform-neutral fixes to libdatachannel's source tree. Run by FetchContent as (part of) PATCH_COMMAND:
#   cmake -DDC_DIR=<libdatachannel source dir> [-DWIISTERO_PATCH_DETACH=ON] -P libdatachannel_portable.cmake
# Idempotent: re-running on an already patched tree changes nothing.
#
# A platform module chains this script with its own patch scripts (see cmake/wiistero_platform.cmake); fixes that only make
# sense for one platform live in that module, never here.
if(NOT DC_DIR)
    message(FATAL_ERROR "DC_DIR (libdatachannel source directory) is required")
endif()

# Opt-in, for C libraries that can only reclaim a thread by joining it: rewrites libdatachannel's two
# std::thread::detach() call sites (Init cleanup thread, async candidate resolver) to use wiistero_thread::DetachedThread
# (include/wiistero/spi/detached_thread.hpp). The module must also force-include that header into libdatachannel.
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
# is `unsigned long` where newlib defines it that way (32-bit ARM bare metal): the definitions then match no declaration.
# Harmless elsewhere.
set(rtp_cpp "${DC_DIR}/src/rtp.cpp")
file(READ "${rtp_cpp}" content)
string(REPLACE "uint32_t totalPacketsLost," "unsigned int totalPacketsLost," patched "${content}")
string(REPLACE "uint32_t packetsLostCount)" "unsigned int packetsLostCount)" patched "${patched}")
string(REPLACE "uint32_t RtcpReportBlock::getPacketsLostCount() const" "unsigned int RtcpReportBlock::getPacketsLostCount() const" patched "${patched}")
if(NOT patched STREQUAL content)
    file(WRITE "${rtp_cpp}" "${patched}")
    message(STATUS "Patched rtp.cpp for platforms where uint32_t is unsigned long")
endif()
