# The hardware-test agent (agent.hpp) drives the same scripted scenarios on every platform; this directory builds its
# desktop rehearsal build. A platform repository builds the agent for its own devices from agent.hpp (it is a header-only kit:
# add this directory and tests/interop to the include path and WIISTERO_CORE_DIR/src for platform/platform.hpp).
include_directories(${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/tests/interop)

add_executable(wiistero_hwtest_agent desktop_main.cpp)
target_link_libraries(wiistero_hwtest_agent PRIVATE wiistero)
