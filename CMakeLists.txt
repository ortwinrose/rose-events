# FIND_PACKAGE_ARGS of FetchContent needs 3.24
cmake_minimum_required(VERSION 3.24)

project(rose-events VERSION 0.1.0 LANGUAGES CXX)

find_package(Threads REQUIRED)
include(GNUInstallDirs)

# The project's own warnings, as errors; never imposed on a consumer.
# `cmake --compile-no-warning-as-error` turns the errors off.
function(rose_events_warnings target)
   if(NOT PROJECT_IS_TOP_LEVEL)
      return()
   endif()
   if(MSVC)
		# Disable warnings: C4514 - unreferenced inline function has been removed
		#                   C4710 - function not inlined
		#                   C4711 - function selected for inline expansion
		#                   C4820 - padding added after data member
		#                   C5045 - Spectre mitigation warning
      target_compile_options(${target} PRIVATE
         /Wall /utf-8 /permissive- /external:anglebrackets /external:W0 /sdl
         /wd4514 /wd4710 /wd4711 /wd4820 /wd5045)
   else()
      target_compile_options(${target} PRIVATE
         -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast
         -Wcast-qual -Wnull-dereference -Wnon-virtual-dtor -Woverloaded-virtual
         -Wmissing-declarations -Wextra-semi -Wzero-as-null-pointer-constant)
   endif()
   set_target_properties(${target} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
endfunction()

# Static or shared, as BUILD_SHARED_LIBS selects
add_library(rose-events src/EventState.cpp)
add_library(rose-events::rose-events ALIAS rose-events)

# <rose-events/Version.h>, from the version in project()
configure_file(cmake/Version.h.in ${CMAKE_CURRENT_BINARY_DIR}/include/rose-events/Version.h @ONLY)

target_include_directories(rose-events PUBLIC
   $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
   $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
   $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(rose-events PUBLIC cxx_std_20)
target_link_libraries(rose-events PUBLIC Threads::Threads)

# During 0.x a minor version may break the API and the ABI, from 1.0 on only a major one.
# The SOVERSION follows the ABI namespace in detail/PlatformDefs.h.
if(PROJECT_VERSION_MAJOR EQUAL 0)
   set(compatibility SameMinorVersion)
   set(soversion ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR})
else()
   set(compatibility SameMajorVersion)
   set(soversion ${PROJECT_VERSION_MAJOR})
endif()
set_target_properties(rose-events PROPERTIES
   CXX_EXTENSIONS OFF
   CXX_VISIBILITY_PRESET hidden
   VISIBILITY_INLINES_HIDDEN ON
   VERSION ${PROJECT_VERSION}
   SOVERSION ${soversion})

rose_events_warnings(rose-events)

if(BUILD_SHARED_LIBS)
   target_compile_definitions(rose-events PUBLIC ROSE_EVENTS_SHARED PRIVATE ROSE_EVENTS_BUILDING)
endif()

# The cache-line size shapes the layout of classes in the headers, so the library and all its
# consumers must agree on it
set(ROSE_EVENTS_CACHE_LINE_SIZE "" CACHE STRING
   "Cache-line size in bytes for padding against false sharing; empty: chosen by target architecture")
if(ROSE_EVENTS_CACHE_LINE_SIZE)
   target_compile_definitions(rose-events PUBLIC ROSE_EVENTS_CACHE_LINE_SIZE=${ROSE_EVENTS_CACHE_LINE_SIZE})
endif()

# On by default: a consumer that installs its own targets needs the framework in an export set, also
# when it builds the framework itself
option(ROSE_EVENTS_INSTALL "Generate the install rules" ON)
if(ROSE_EVENTS_INSTALL)
   include(CMakePackageConfigHelpers)
   set(packageDir ${CMAKE_INSTALL_LIBDIR}/cmake/rose-events)

   install(TARGETS rose-events EXPORT rose-events-targets)
   install(DIRECTORY include/rose-events ${CMAKE_CURRENT_BINARY_DIR}/include/rose-events
           DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
   install(EXPORT rose-events-targets NAMESPACE rose-events:: DESTINATION ${packageDir})
   write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/rose-eventsConfigVersion.cmake
      COMPATIBILITY ${compatibility})
   install(FILES cmake/rose-eventsConfig.cmake ${CMAKE_CURRENT_BINARY_DIR}/rose-eventsConfigVersion.cmake
           DESTINATION ${packageDir})
   install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR})
endif()

option(ROSE_EVENTS_BUILD_EXAMPLES "Build the examples" ${PROJECT_IS_TOP_LEVEL})
if(ROSE_EVENTS_BUILD_EXAMPLES)
   add_executable(quickstart examples/quickstart.cpp)
   target_link_libraries(quickstart PRIVATE rose-events::rose-events)
   add_executable(safe_unsubscribe examples/safe_unsubscribe.cpp)
   target_link_libraries(safe_unsubscribe PRIVATE rose-events::rose-events)
   rose_events_warnings(quickstart)
   rose_events_warnings(safe_unsubscribe)
   # Also a project of its own, which users copy
   add_executable(starter examples/starter/main.cpp)
   target_link_libraries(starter PRIVATE rose-events::rose-events)
   rose_events_warnings(starter)
endif()

# Tests and benchmarks need packages of their own: found installed, or else downloaded
option(ROSE_EVENTS_BUILD_TESTS "Build the unit tests" ${PROJECT_IS_TOP_LEVEL})
if(ROSE_EVENTS_BUILD_TESTS)
   enable_testing()
   add_subdirectory(tests)
endif()

# The code the documentation shows: built with the examples, and run as a test that compares what
# each program prints with the output the documentation shows
if(ROSE_EVENTS_BUILD_EXAMPLES)
   foreach(guide IN ITEMS tutorial_event tutorial_thread tutorial_async_event subscribe_handlers
                        class_hierarchies pass_arguments avoid_deadlocks handle_failures
                        custom_executor)
      add_executable(guide_${guide} examples/guide/${guide}.cpp)
      target_link_libraries(guide_${guide} PRIVATE rose-events::rose-events)
      rose_events_warnings(guide_${guide})
      if(MSVC)
         # The guides show classes without copy and move operations, which C++ deletes implicitly
         target_compile_options(guide_${guide} PRIVATE /wd4625 /wd4626 /wd5026 /wd5027)
      endif()
      if(ROSE_EVENTS_BUILD_TESTS)
         add_test(NAME guide_${guide}
                  COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:guide_${guide}>
                          -DEXPECTED=${PROJECT_SOURCE_DIR}/examples/guide/${guide}.out
                          -P ${PROJECT_SOURCE_DIR}/examples/guide/check_output.cmake)
      endif()
   endforeach()
   if(ROSE_EVENTS_BUILD_TESTS)
      add_test(NAME example_quickstart COMMAND quickstart)
      add_test(NAME example_safe_unsubscribe COMMAND safe_unsubscribe)
      add_test(NAME example_starter COMMAND starter)
   endif()
endif()

option(ROSE_EVENTS_BUILD_BENCHMARKS "Build the benchmarks" ${PROJECT_IS_TOP_LEVEL})
if(ROSE_EVENTS_BUILD_BENCHMARKS)
   add_subdirectory(benchmarks)
endif()
