add_executable(wiistero_tests
    unit/main.cpp
    unit/test_fixtures.cpp
    unit/test_wire.cpp
    unit/test_api.cpp
    unit/test_core.cpp
    unit/test_signaling.cpp)
target_link_libraries(wiistero_tests PRIVATE wiistero)
target_include_directories(wiistero_tests PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(wiistero_tests PRIVATE
    WIISTERO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/generated")
add_test(NAME unit COMMAND wiistero_tests)

if(WIISTERO_BUILD_TOOLS)
    add_subdirectory(interop)
endif()

if(WIISTERO_BUILD_BENCH)
    add_subdirectory(bench)
endif()
