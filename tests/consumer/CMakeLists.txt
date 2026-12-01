cmake_minimum_required(VERSION 3.21)
project(wiistero_consumer LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

# How a game imports Wiistero from GitHub. Replace the URL/tag with the real repository and a release tag.
include(FetchContent)
FetchContent_Declare(wiistero
    GIT_REPOSITORY https://github.com/faqro/wiistero.git
    GIT_TAG        main)
# CI/local testing: build against a checkout instead of cloning
#   cmake -S tests/consumer -B build-consumer -DFETCHCONTENT_SOURCE_DIR_WIISTERO=<path-to-wiistero>
FetchContent_MakeAvailable(wiistero)

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE wiistero::wiistero)
