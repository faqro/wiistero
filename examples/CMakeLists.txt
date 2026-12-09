add_executable(basic_room basic-room/main.cpp)
target_link_libraries(basic_room PRIVATE wiistero)

add_executable(first_game first-game/main.cpp)
target_link_libraries(first_game PRIVATE wiistero)
