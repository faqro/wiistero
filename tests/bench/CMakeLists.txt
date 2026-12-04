add_executable(wiistero_bench bench.cpp)
target_link_libraries(wiistero_bench PRIVATE wiistero)
target_include_directories(wiistero_bench PRIVATE ${PROJECT_SOURCE_DIR}/src)
