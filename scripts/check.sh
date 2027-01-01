#!/usr/bin/env bash
# Runs the local share of CI on Linux: formatting, clang-tidy on the library, the tests in Debug
# with the compile checks, and the tests under ThreadSanitizer. Stops at the first failure.
# Needs clang++, and clang-format and clang-tidy of version 22:
#    pipx install 'clang-format==22.*'
#    pipx install 'clang-tidy==22.*'
set -euo pipefail
cd "$(dirname "$0")/.."

step() { printf '\n== %s\n' "$1"; }

for tool in clang-format clang-tidy; do
   if ! "$tool" --version 2>/dev/null | grep -q 'version 22\.'; then
      echo "$tool 22 not found: pipx install '$tool==22.*'" >&2
      exit 1
   fi
done

step "Formatting"
git ls-files -z '*.h' '*.cpp' | xargs -0 clang-format --dry-run --Werror

step "Debug build"
cmake --preset linux-debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build out/build/linux-debug --parallel

# The tests instantiate the library's templates, so they are analyzed too, but only findings in the
# library count
step "clang-tidy"
library=$(git ls-files 'include/*.h' 'src/*.cpp' | sed 's/.*/{"name":"&"}/' | paste -sd,)
printf '%s\0' src/EventState.cpp tests/testEvents.cpp tests/testEventsAsync.cpp tests/testEventsShared.cpp |
   xargs -0 -n 1 -P 4 clang-tidy -p out/build/linux-debug --quiet --warnings-as-errors='*' \
      --line-filter="[$library]"

step "Tests in Debug"
ctest --preset linux-debug-pre-checkin --parallel 4

step "Tests under ThreadSanitizer"
cmake --preset tsan
cmake --build out/build/tsan --parallel
ctest --preset tsan --parallel 4

step "All checks passed"
