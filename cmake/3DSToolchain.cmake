# This toolchain file moved. Console platforms live in the wiistero-homebrew repository since 0.27.0a4.
message(FATAL_ERROR
    "cmake/3DSToolchain.cmake moved to the wiistero-homebrew repository (toolchains/3DSToolchain.cmake).\n"
    "Use wiistero-homebrew for Nintendo 3DS builds: either its pre-built packs (docs/reference/packs.md) or\n"
    "  FetchContent_Declare(wiistero GIT_REPOSITORY https://github.com/faqro/wiistero-homebrew.git GIT_TAG v0.27.0a4)\n"
    "with -DCMAKE_TOOLCHAIN_FILE=<wiistero-homebrew>/toolchains/3DSToolchain.cmake.")
