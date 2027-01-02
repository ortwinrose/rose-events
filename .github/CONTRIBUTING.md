# Contributing to rose-events

Bug reports, documentation fixes and code are all welcome. Everyone taking part must follow the
[code of conduct](CODE_OF_CONDUCT.md).

## Report a problem or propose a change

- **Bug:** open an issue. Name the library version, the compiler, the standard library and the
  operating system, and add a minimal program that shows the problem.
- **Security problem:** do not open an issue. Follow the [security policy](SECURITY.md).
- **New feature or change of behaviour:** open an issue before you write code, and start with your
  use case. The [design record](../docs/adr/0002-custom-event-system.md#alternatives-considered)
  explains why the library leaves out some features.

You can expect a first answer within a week.

## Build and test

You need Git, CMake 3.24 or newer, Ninja and a [supported compiler](../README.md#compilers-and-build).
CMake downloads the other packages.

```sh
git clone https://github.com/ortwinrose/rose-events.git
cd rose-events
cmake --preset linux-debug
cmake --build out/build/linux-debug
ctest --preset linux-debug-pre-checkin
```

Use `clang-debug` in place of `linux-debug` on macOS, and `x64-debug` on Windows, in a Visual Studio
developer prompt. Without `-pre-checkin`, `ctest` leaves out the slow compile checks.

After a change to the library's code, also run the tests under the sanitizers, on Linux or macOS. The
preset `asan` finds memory errors and undefined behaviour. The preset `tsan` finds data races, and
needs Clang:

```sh
cmake --preset tsan
cmake --build out/build/tsan
ctest --preset tsan
```

On Linux, `scripts/check.sh` runs these checks in one go: the formatting, clang-tidy on the library,
the tests in Debug and the tests under `tsan`. It needs Clang, and clang-format and clang-tidy of
version 22. Run it before you open a pull request.

## What a pull request needs

- **It keeps the guarantees.** The
  [requirements](../docs/adr/0002-custom-event-system.md#requirements) in the design record are the
  library's contract. A change to one of them starts as an issue and updates the design record.
- **It has tests.** Each change of behaviour needs a unit test. Each new compile-time rejection needs
  a compile check in `tests/testEventsCompileChecks.cpp`.
- **It updates the documentation**, and adds an entry to the [changelog](../CHANGELOG.md) if users can
  notice the change.
- **It shows its cost.** A change to how events emit, subscribe or queue needs the results of
  `benchEvents` before and after, from the same machine.
- **It is formatted** with clang-format 22, and clang-tidy 22 has no findings in `include/` and
  `src/`. Other versions may lay out the code or judge it differently.

If you use an AI assistant, you must understand, test and be able to explain every line you submit. A
pull request that does not show this is closed without a review.

Your contribution is published under the repository's [MIT license](../LICENSE). There is no
contributor license agreement to sign.

## Versions

Until 1.0, a new minor version may break the API, and the changelog lists each break. From 1.0 on,
the API is stable under [Semantic Versioning](https://semver.org).
