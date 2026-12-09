cmake_minimum_required(VERSION 3.21)
project(wiistero_fetch_consumer LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

# How a game downloads a pre-built pack from a GitHub release (docs/reference/packs.md). The defaults below name the first-party
# repository; CI points BASE_URL at a local directory laid out like a release to test this without publishing.
#   cmake -S tests/consumer-fetch -B build-consumer-fetch -DWIISTERO_TARGET=linux-x64-gnu -DWIISTERO_TAG=v0.27.0a4
#         [-DWIISTERO_BASE_URL=file:///path/to/dir-containing-v0.27.0a4]
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/WiisteroFetch.cmake)

set(WIISTERO_TARGET "" CACHE STRING "Target id of the pack")
set(WIISTERO_TAG "" CACHE STRING "Release tag")
set(WIISTERO_BASE_URL "" CACHE STRING "Release asset base URL (default: the GitHub release)")
if(WIISTERO_BASE_URL)
    wiistero_use_prebuilt(TARGET ${WIISTERO_TARGET} TAG ${WIISTERO_TAG} BASE_URL ${WIISTERO_BASE_URL})
else()
    wiistero_use_prebuilt(TARGET ${WIISTERO_TARGET} TAG ${WIISTERO_TAG})
endif()
message(STATUS "Using Wiistero ${WIISTERO_VERSION_STRING} from ${WIISTERO_PACK_DIR}")

add_executable(consumer ../consumer/main.cpp)
target_link_libraries(consumer PRIVATE wiistero::wiistero)
