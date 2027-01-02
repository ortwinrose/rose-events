include(FetchContent)
# Found installed, as vcpkg provides it; else built from source at the version of the vcpkg baseline
set(BUILD_GMOCK OFF)
set(INSTALL_GTEST OFF)
set(gtest_force_shared_crt ON)   # MSVC: the runtime library of the tests
FetchContent_Declare(googletest
   URL https://github.com/google/googletest/archive/refs/tags/v1.18.0.tar.gz
   URL_HASH SHA256=6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5
   FIND_PACKAGE_ARGS NAMES GTest CONFIG)
FetchContent_MakeAvailable(googletest)
include(GoogleTest)

function(rose_events_test target)
   add_executable(${target} ${ARGN})
   target_link_libraries(${target} PRIVATE GTest::gtest_main)
   rose_events_warnings(${target})
   gtest_discover_tests(${target})
endfunction()

rose_events_test(testEvents testEvents.cpp)
target_link_libraries(testEvents PRIVATE rose-events::rose-events)

rose_events_test(testEventsAsync testEventsAsync.cpp)
target_link_libraries(testEventsAsync PRIVATE rose-events::rose-events)

# The framework built as a shared library, whatever BUILD_SHARED_LIBS says: a program and a plug-in
# it loads at run time share its process-wide state. All three are built with hidden visibility,
# as a user's modules may be.
add_library(rose-events-shared SHARED ${PROJECT_SOURCE_DIR}/src/EventState.cpp)
target_include_directories(rose-events-shared PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_compile_features(rose-events-shared PUBLIC cxx_std_20)
target_link_libraries(rose-events-shared PUBLIC Threads::Threads)
target_compile_definitions(rose-events-shared PUBLIC ROSE_EVENTS_SHARED PRIVATE ROSE_EVENTS_BUILDING)
rose_events_warnings(rose-events-shared)

add_library(testEventsSharedPlugin MODULE testEventsSharedPlugin.cpp)
target_link_libraries(testEventsSharedPlugin PRIVATE rose-events-shared)
rose_events_warnings(testEventsSharedPlugin)

rose_events_test(testEventsShared testEventsShared.cpp)
target_link_libraries(testEventsShared PRIVATE rose-events-shared ${CMAKE_DL_LIBS})
target_compile_definitions(testEventsShared PRIVATE TEST_EVENTS_PLUGIN="$<TARGET_FILE:testEventsSharedPlugin>")
add_dependencies(testEventsShared testEventsSharedPlugin)

set_target_properties(rose-events-shared testEventsSharedPlugin testEventsShared PROPERTIES
   CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# Each header must compile on its own: one source file per header includes only that header.
# Quoted, so that MSVC's /external:anglebrackets does not silence its warnings.
file(GLOB headers RELATIVE ${PROJECT_SOURCE_DIR}/include CONFIGURE_DEPENDS
     ${PROJECT_SOURCE_DIR}/include/rose-events/*.h ${PROJECT_SOURCE_DIR}/include/rose-events/detail/*.h)
list(APPEND headers rose-events/Version.h)
foreach(header IN LISTS headers)
   string(MAKE_C_IDENTIFIER ${header} name)
   set(source ${CMAKE_CURRENT_BINARY_DIR}/headerCheck/${name}.cpp)
   file(CONFIGURE OUTPUT ${source} CONTENT "#include \"${header}\"\n")
   list(APPEND headerCheckSources ${source})
endforeach()
add_library(rose-events-header-check OBJECT ${headerCheckSources})
target_link_libraries(rose-events-header-check PRIVATE rose-events::rose-events)
rose_events_warnings(rose-events-header-check)

# Compile-time checks: CTest builds one object per check, and the diagnostic decides.
# Not part of the normal build, as all but one of them must fail to compile.
# The lock keeps these builds from running at the same time in one build tree.
function(add_event_compile_check name expectedDiagnostic)
   set(target "eventCompileCheck_${name}")
   add_library(${target} OBJECT EXCLUDE_FROM_ALL testEventsCompileChecks.cpp)
   target_link_libraries(${target} PRIVATE rose-events::rose-events)
   target_compile_definitions(${target} PRIVATE CHECK_${name})
   add_test(NAME ${target}
            COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target ${target} --config $<CONFIG>)
   # Slow, as each check runs the compiler: the default test presets leave them out
   set_tests_properties(${target} PROPERTIES RESOURCE_LOCK eventCompileChecks LABELS compile-check)
   # A test runner need not provide the environment of the build, so we supply the compiler's
   if(MSVC)
      string(REPLACE ";" "\;" standardIncludes "$ENV{INCLUDE}")
      set_tests_properties(${target} PROPERTIES ENVIRONMENT "INCLUDE=${standardIncludes}")
   endif()
   if(expectedDiagnostic)
      set_tests_properties(${target} PROPERTIES PASS_REGULAR_EXPRESSION "${expectedDiagnostic}")
   endif()
endfunction()

add_event_compile_check(REJECT_EVENT_TRACKED "An Event does not support tracked handlers")
add_event_compile_check(REJECT_EVENT_TRACKED_WEAK_PTR "An Event does not support tracked handlers")
add_event_compile_check(REJECT_DELEGATE_TRACKED "A Delegate does not support tracked handlers")
set(WRONG_PARAMETERS "The handler's parameter types must be those of the event")
set(RETURNS_VALUE "A handler must return void, as the event returns no value")
add_event_compile_check(REJECT_EVENT_SIGNATURE "${WRONG_PARAMETERS}")
add_event_compile_check(REJECT_WRITABLE_PARAMETER "${WRONG_PARAMETERS}")
add_event_compile_check(REJECT_COPY_OF_MOVE_ONLY_ARGUMENT "${WRONG_PARAMETERS}")
# MSVC 19.44 to 19.50 reject a lambda that takes such an argument by value on their own
if(MSVC AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19.51)
   add_event_compile_check(REJECT_EXPLICIT_COPY_OF_ARGUMENT "C2664")
else()
   add_event_compile_check(REJECT_EXPLICIT_COPY_OF_ARGUMENT "${WRONG_PARAMETERS}")
endif()
add_event_compile_check(REJECT_DELEGATE_RETURN_TYPE "The handler's return type must be that of the Delegate")
add_event_compile_check(REJECT_DELEGATE_GENERIC_RETURN_TYPE "The handler's return type must be that of the Delegate")
add_event_compile_check(REJECT_EVENT_SIGNATURE_WITH_RESULT "Event takes a signature that returns void")
add_event_compile_check(REJECT_ASYNC_SIGNATURE_WITH_RESULT "AsyncEvent takes a signature that returns void")
add_event_compile_check(REJECT_EVENT_RETURN_VALUE "${RETURNS_VALUE}")
add_event_compile_check(REJECT_ASYNC_GENERIC_RETURN_VALUE "${RETURNS_VALUE}")
add_event_compile_check(REJECT_TRACKED_GENERIC_RETURN_VALUE "${RETURNS_VALUE}")
add_event_compile_check(REJECT_MOVE_ONLY_HANDLER "A handler must be copyable")
add_event_compile_check(REJECT_RVALUE_QUALIFIED_MEMBER "A member function qualified && cannot be a handler")
add_event_compile_check(REJECT_TRACKED_MEMBER_RETURN_TYPE "A tracked handler must return void")
set(MOVE_ONLY "Event and AsyncEvent do not support move-only argument types")
add_event_compile_check(REJECT_EVENT_MOVE_ONLY "${MOVE_ONLY}")
add_event_compile_check(REJECT_ASYNC_MOVE_ONLY "${MOVE_ONLY}")
add_event_compile_check(REJECT_EVENT_RVALUE_REF "Event does not support rvalue-reference argument types")
add_event_compile_check(REJECT_ASYNC_WRITABLE_REF "AsyncEvent supports no reference argument types but const T&")
add_event_compile_check(REJECT_ASYNC_CLASS_POINTER "AsyncEvent rejects a pointer to a class, struct or union")
add_event_compile_check(REJECT_ASYNC_THROWING_MOVE "AsyncEvent requires argument types whose move constructor is noexcept")
add_event_compile_check(REJECT_TRACKED_WITHOUT_SHARED_FROM_THIS "a class derived publicly from std::enable_shared_from_this")
add_event_compile_check(REJECT_TRACKED_LAMBDA_WITHOUT_OBJECT "A tracked lambda takes the object as its first parameter")
add_event_compile_check(REJECT_TRACKED_LAMBDA_RETURN_TYPE "A tracked handler must return void")
add_event_compile_check(REJECT_MEMBER_OF_OTHER_CLASS "Class of object must be convertible to class of method")
add_event_compile_check(REJECT_SHARED_PTR_MEMBER_OF_OTHER_CLASS "Class of object must be convertible to class of method")
add_event_compile_check(REJECT_CONST_OBJECT_NON_CONST_MEMBER "A const object requires a const member function")
add_event_compile_check(REJECT_CONST_TRACKED_NON_CONST_MEMBER "A const object requires a const member function")
# An overloaded name that no overload fits, or several fit equally, gets the compiler's own error
add_event_compile_check(REJECT_AMBIGUOUS_OVERLOAD "FittingMemberOf")
add_event_compile_check(REJECT_AMBIGUOUS_FUNCTION_OVERLOAD "FittingFunctionOf")
add_event_compile_check(REJECT_NO_FITTING_OVERLOAD "FittingMemberOf")
add_event_compile_check(REJECT_TRIVIALLY_COPYABLE_OVERLOAD_BY_REFERENCE "FittingMemberOf")
add_event_compile_check(REJECT_CONST_OBJECT_NON_CONST_OVERLOAD "FittingMemberOf")
# A Passkey<T> is made by T only: the compilers word it differently, but all name the Passkey
set(PASSKEY_PRIVATE "Passkey.*private|private.*Passkey")
add_event_compile_check(REJECT_PASSKEY_OUTSIDE "${PASSKEY_PRIVATE}")
add_event_compile_check(REJECT_PASSKEY_DERIVED "${PASSKEY_PRIVATE}")
add_event_compile_check(REJECT_PASSKEY_BRACES "Passkey.*initializer list|initializer list.*Passkey")
add_event_compile_check(ACCEPT "")
