cmake_minimum_required(VERSION 3.21)
project(wiistero_pack_consumer LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

# How a game uses an unpacked pre-built pack (no Wiistero, mbedTLS or libdatachannel compile):
#   cmake -S tests/consumer-pack -B build-consumer-pack -DCMAKE_PREFIX_PATH=<unpacked pack>
# or let cmake/WiisteroFetch.cmake download and unpack one (docs/reference/packs.md).
find_package(wiistero 0.27 CONFIG REQUIRED)

add_executable(consumer ../consumer/main.cpp)
target_link_libraries(consumer PRIVATE wiistero::wiistero)
