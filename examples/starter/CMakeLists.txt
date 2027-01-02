# A project of your own that uses rose-events: copy this directory, and build it with
#    cmake -S . -B build
#    cmake --build build
cmake_minimum_required(VERSION 3.24)
project(starter LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(rose-events
   GIT_REPOSITORY https://github.com/ortwinrose/rose-events.git
   GIT_TAG main)
FetchContent_MakeAvailable(rose-events)

add_executable(starter main.cpp)
target_link_libraries(starter PRIVATE rose-events::rose-events)
