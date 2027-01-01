#!/usr/bin/env bash
# Runs clang-tidy 22 on the library, with the compile commands of the build tree given as argument.
# The tree must be configured with CMAKE_EXPORT_COMPILE_COMMANDS and the tests; it need not be built.
set -euo pipefail
tree=$(realpath "$1")
cd "$(dirname "$0")/.."

# The tests instantiate the library's templates, so they are analyzed too, but only findings in the
# library count
library=$(git ls-files 'include/*.h' 'src/*.cpp' | sed 's/.*/{"name":"&"}/' | paste -sd,)
printf '%s\0' src/EventState.cpp tests/testEvents.cpp tests/testEventsAsync.cpp tests/testEventsShared.cpp |
   xargs -0 -n 1 -P 4 clang-tidy -p "$tree" --quiet --warnings-as-errors='*' --line-filter="[$library]"
