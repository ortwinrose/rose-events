# A user's project that takes rose-events by find_package, FetchContent, CPM or add_subdirectory,
# and compiles with strict warnings. With the shared build, the program also loads a plug-in at run time.
cmake_minimum_required(VERSION 3.24)
project(rose-events-consumer LANGUAGES CXX)

set(ROSE_EVENTS_CONSUME package CACHE STRING "How to take rose-events: package, fetch, cpm or subdirectory")
set(ROSE_EVENTS_GIT_REPOSITORY "" CACHE STRING "Repository that FetchContent or CPM clones")
set(ROSE_EVENTS_GIT_TAG "" CACHE STRING "Commit or tag that FetchContent or CPM checks out")
set(ROSE_EVENTS_SOURCE_DIR "" CACHE PATH "Source tree that add_subdirectory adds")

if(ROSE_EVENTS_CONSUME STREQUAL "package")
   find_package(rose-events REQUIRED CONFIG)
elseif(ROSE_EVENTS_CONSUME STREQUAL "fetch")
   include(FetchContent)
   FetchContent_Declare(rose-events
      GIT_REPOSITORY ${ROSE_EVENTS_GIT_REPOSITORY} GIT_TAG ${ROSE_EVENTS_GIT_TAG})
   FetchContent_MakeAvailable(rose-events)
elseif(ROSE_EVENTS_CONSUME STREQUAL "cpm")
   file(DOWNLOAD https://github.com/cpm-cmake/CPM.cmake/releases/download/v0.43.2/CPM.cmake
      ${CMAKE_CURRENT_BINARY_DIR}/CPM.cmake
      EXPECTED_HASH SHA256=49a3bef91ceb65bb66d57255e12d1ffd22abc2f6408fa9fe4534c544a2f232aa)
   include(${CMAKE_CURRENT_BINARY_DIR}/CPM.cmake)
   # Not the short form "gh:...": it marks the headers as system headers, which hides their warnings
   CPMAddPackage(NAME rose-events
      GIT_REPOSITORY ${ROSE_EVENTS_GIT_REPOSITORY} GIT_TAG ${ROSE_EVENTS_GIT_TAG})
elseif(ROSE_EVENTS_CONSUME STREQUAL "subdirectory")
   add_subdirectory(${ROSE_EVENTS_SOURCE_DIR} rose-events)
else()
   message(FATAL_ERROR "ROSE_EVENTS_CONSUME must be package, fetch, cpm or subdirectory")
endif()

# No C++ standard of its own: the library's usage requirement must bring C++20.
# The library's headers get the warnings too, also when they come from an installed package.
function(consumer_target target)
   target_link_libraries(${target} PRIVATE rose-events::rose-events)
   set_target_properties(${target} PROPERTIES
      NO_SYSTEM_FROM_IMPORTED ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
   if(MSVC)
      target_compile_options(${target} PRIVATE /W4 /permissive- /WX)
   else()
      target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
   endif()
endfunction()

add_executable(consumer consumer.cpp)
consumer_target(consumer)

get_target_property(libraryType rose-events::rose-events TYPE)
if(libraryType STREQUAL "SHARED_LIBRARY")
   add_library(consumerPlugin MODULE plugin.cpp)
   consumer_target(consumerPlugin)
   target_compile_definitions(consumer PRIVATE CONSUMER_PLUGIN="$<TARGET_FILE:consumerPlugin>")
   target_link_libraries(consumer PRIVATE ${CMAKE_DL_LIBS})
   add_dependencies(consumer consumerPlugin)
   if(WIN32)
      # Windows looks for the DLLs of the program and of the plug-in beside the program
      add_custom_command(TARGET consumer POST_BUILD
         COMMAND ${CMAKE_COMMAND} -E copy_if_different
                 $<TARGET_RUNTIME_DLLS:consumer> $<TARGET_FILE_DIR:consumer>
         COMMAND_EXPAND_LISTS)
   endif()
endif()

enable_testing()
add_test(NAME consumer COMMAND consumer)
