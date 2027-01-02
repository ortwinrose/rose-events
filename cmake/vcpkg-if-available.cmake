# Toolchain of the presets: the packages of vcpkg.json through vcpkg where it is installed, else
# FetchContent downloads them. A preset whose packages need its own flags must not use it.
if(DEFINED ENV{VCPKG_ROOT})
   set(VCPKG_MANIFEST_FEATURES tests benchmarks)
   include("$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
endif()
