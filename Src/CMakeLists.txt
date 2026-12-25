cmake_minimum_required(VERSION 3.22)

add_subdirectory(App)
add_subdirectory(Task)

add_library(Src INTERFACE)
target_sources(Src INTERFACE
    $<TARGET_OBJECTS:App>
    $<TARGET_OBJECTS:Task>
)
target_link_libraries(Src INTERFACE
    App
    Task
)
