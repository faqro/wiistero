# Rewrites libdatachannel's two std::thread::detach() call sites (Init cleanup thread, async candidate resolver)
# to use wiistero_thread::DetachedThread, which does not leak libogc thread stacks (src/utils/detached_thread.hpp).
# Run by FetchContent as PATCH_COMMAND: cmake -DDC_DIR=<libdatachannel source dir> -P patch_libdatachannel_wii.cmake
# Idempotent: re-running on an already patched tree changes nothing.
if(NOT DC_DIR)
    message(FATAL_ERROR "DC_DIR (libdatachannel source directory) is required")
endif()

foreach(file src/impl/init.cpp src/impl/peerconnection.cpp)
    file(READ "${DC_DIR}/${file}" content)
    string(REPLACE "std::thread t(" "wiistero_thread::DetachedThread t(" patched "${content}")
    if(NOT patched STREQUAL content)
        file(WRITE "${DC_DIR}/${file}" "${patched}")
        message(STATUS "Patched ${file} for the Wii")
    endif()
endforeach()

# libjuice has no random source for unknown platforms and falls back on rand() for ICE credentials. Use the
# arc4random_buf() that src/platform/wii/compat/wii_compat.c forwards to Wiistero's CSPRNG.
set(juice_random "${DC_DIR}/deps/libjuice/src/random.c")
file(READ "${juice_random}" content)
if(NOT content MATCHES "defined\\(GEKKO\\)")
    string(REPLACE "#else\nstatic int random_bytes(void *buf, size_t size) {"
        "#elif defined(GEKKO)\n\nextern void arc4random_buf(void *buf, size_t size);\nstatic int random_bytes(void *buf, size_t size) {\n\tarc4random_buf(buf, size);\n\treturn 0;\n}\n\n#else\nstatic int random_bytes(void *buf, size_t size) {"
        patched "${content}")
    if(patched STREQUAL content)
        message(FATAL_ERROR "libdatachannel/libjuice changed: random.c patch no longer applies")
    endif()
    file(WRITE "${juice_random}" "${patched}")
    message(STATUS "Patched libjuice random.c for the Wii")
endif()
