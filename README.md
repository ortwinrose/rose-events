# rose-events

[![Windows](https://github.com/ortwinrose/rose-events/actions/workflows/windows.yml/badge.svg?branch=main)](https://github.com/ortwinrose/rose-events/actions/workflows/windows.yml)
[![Linux](https://github.com/ortwinrose/rose-events/actions/workflows/linux.yml/badge.svg?branch=main)](https://github.com/ortwinrose/rose-events/actions/workflows/linux.yml)
[![macOS](https://github.com/ortwinrose/rose-events/actions/workflows/macos.yml/badge.svg?branch=main)](https://github.com/ortwinrose/rose-events/actions/workflows/macos.yml)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue)](#compilers-and-build)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue)](LICENSE)

**Safe, simple, fast events for C++20.** A thread-safe event library that prevents the usual
callback bugs by itself, and turns the rest into compile errors.

The library is a modern take on the observer pattern known from the Gang of Four (GoF): any callable
can observe an event, without the need for any base class. Use it wherever one part of a program
must tell others that something happened: a device delivers data, a setting changes, a client
disconnects, on one thread or many.

![One emission reaches a lambda, a member, a function and an async queue](docs/images/hero.svg)

- **Any callable, one call.** Lambdas, functions, function objects and member functions,
  even overloaded or `const` ones, subscribe with `subscribe()`: no casts, no binders, no wrappers.
- **Simple to use.** Events have many pitfalls, especially with multiple threads.
  rose-events takes care of most of them itself, and leaves you
  [a short list of rules](docs/rules.md) to follow.
- **Mistakes fail to compile,** with a message that says how to fix them: a wrong signature, an
  argument that would dangle, an async handler bound to a plain `this`.
- **No dangling callbacks.** Once unsubscribing returns, the handler never runs again, even while
  other threads may emit: a guarantee other libraries do not give. A `Subscription` member
  unsubscribes on its own when its receiver goes.
- **No lost exceptions.** A throwing handler never stops the others, and every exception reaches
  you, naming where its handler subscribed.
- **Sync and async.** Async handlers get their own ordered queue on a thread pool. No event loop
  needed. Hand a subscription your UI framework's post function and it runs on the UI thread:
  [connect business logic to a view](docs/how-to/custom-executor.md#connect-business-logic-to-a-ui)
  in one line.
- **Fast and lean.** About 30 million emissions per second on one core. Standard library only, MIT
  license.

## At a glance

```cpp
#include <iostream>
#include <rose-events/Event.h>

struct Thermostat {
   void onTemperature(double celsius) { heating = celsius < 20.0; }
   bool heating = false;
};

int main() {
   using namespace rose_events;
   Event<void(double)> temperature;
   Thermostat thermostat;

   // Any callable can be a handler: here a member function and a lambda
   Subscription control = temperature.subscribe(&thermostat, &Thermostat::onTemperature);
   Subscription display = temperature.subscribe([](const double celsius) {
      std::cout << "Temperature: " << celsius << '\n';
   });

   temperature(18.5);   // calls both handlers
   std::cout << "Heating: " << (thermostat.heating ? "on" : "off") << '\n';
}   // the Subscriptions unsubscribe here
```

It prints `Temperature: 18.5` and `Heating: on`.

## How rose-events compares

| | rose-events | Boost.Signals2 | sigslot | Qt signals/slots |
| --- | :---: | :---: | :---: | :---: |
| A throwing handler does not stop the others | ✅ | ❌ | ❌ | ❌ |
| A handler never runs after unsubscribing returns, even from another thread or a queue | ✅ | ❌ | ❌ | ❌ |
| A receiver of a synchronous event may be deleted while other threads emit, whoever owns it | ✅ | ❌ | ❌ | ❌ |
| A handler may destroy its event, or the object that owns the event | ✅ | ❌ | ❌ | ✅ |
| An event may be moved, for instance by a growing `std::vector` | ✅ | ✅ | ❌ | — |
| Asynchronous handlers without an event loop | ✅ | ❌ | ❌ | ❌ |
| Dependencies besides the standard library | none | Boost | none | Qt Core, moc |

The [full comparison](docs/adr/0002-custom-event-system.md#comparison-with-established-event-systems)
also covers libsigc++, eventpp and RxCpp, with the evidence for each cell.

## What you get

- `Event` calls its handlers in the order of subscription on the emitting thread.
- `AsyncEvent` queues each emission per handler and calls the handler in order, on a shared thread
  pool or on an executor of your choice.
- `Delegate` calls a single handler on the emitting thread. The handler may return a result.
- `Subscription` unsubscribes when it is reset or destroyed: keep it as a member of the receiver.

## Unsubscribe or delete a receiver while other threads emit

Receivers come and go during normal operation, not just at shutdown: a window closes, a client
disconnects, a device is unplugged. At that moment, another thread may be calling the receiver's
handler. If the deletion does not wait for that call, the handler uses a deleted object: the
program crashes far from the cause, or corrupts memory unnoticed.

In the other libraries, deleting a receiver while other threads emit works only under a condition
that the library does not check. sigslot needs a `shared_ptr` that owns the receiver. Qt needs a
queued connection into a thread that runs an event loop. Boost.Signals2 can deadlock even with its
tracking. In rose-events, it does not matter what owns the receiver: its `Subscription` waits for
the calls in progress.

Each `Counter` below is deleted while another thread is calling its handler. Thanks to its
`Subscription`, no handler ever touches a deleted `Counter`.

```cpp
#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <thread>
#include <rose-events/Event.h>

using namespace std::chrono_literals;

class Counter final {
public:
   explicit Counter(rose_events::Event<void()>& tick) {
      mySubs = tick.subscribe(this, &Counter::onTick);
   }

   // Stays put: its handler is bound to this object
   Counter(const Counter&) = delete;
   Counter& operator= (const Counter&) = delete;
   Counter(Counter&&) = delete;
   Counter& operator= (Counter&&) = delete;
   ~Counter() = default;

private:
   void onTick() {
      std::this_thread::sleep_for(100us);   // a handler that takes a moment
      ++myTicks;                            // ... and then uses its object
   }

   int myTicks = 0;
   rose_events::Subscription mySubs;        // unsubscribes when this object is destroyed
};

int main() {
   rose_events::Event<void()> tick;
   std::atomic<bool> running { true };
   std::thread emitter([&] { while (running) { tick(); } });

   for (int i = 0; i < 100; ++i) {
      auto counter = std::make_unique<Counter>(tick);
      std::this_thread::sleep_for(200us);
   }   // each Counter is deleted while the other thread is calling it

   running = false;
   emitter.join();
   std::cout << "100 receivers deleted during emissions, none called afterwards\n";
}
```

With a library that lets a handler run after unsubscribing, AddressSanitizer reports a
heap-use-after-free in this program.

The same guarantee holds when the receiver stays alive. A receiver that switches to another device,
or stops listening before it frees what its handler uses, resets its `Subscription`. Once `reset()`
returns, the old handler has finished and never runs again. None of the other event libraries we
know of ensures this. A `shared_ptr` cannot give it either: it keeps the receiver alive, but it
does not stop a call in progress.

You could get the same result by hand, with a mutex and a check for outdated calls in every receiver.
rose-events solves the hard part once, in the library, so your receivers stay as simple as `Counter`.

## Documentation

The [tutorial](docs/tutorial.md) for a first tour, [how-to guides](docs/how-to/) for tasks, and
[the guarantees](docs/explanation/guarantees.md) the library provides.

## Getting started

<!-- --8<-- [start:install] -->
You need a C++20 compiler, CMake and Git. Check the versions, here with GCC:

```sh
g++ --version       # 13 or later
cmake --version     # 3.24 or later
```

On Debian, Ubuntu and Raspberry Pi OS, `sudo apt install g++ cmake git` installs what is missing.

You need not build the library yourself: CMake downloads and builds it together with your program.

**The quickest way** is to copy the
[starter project](https://github.com/ortwinrose/rose-events/tree/main/examples/starter), a thermometer
whose displays come and go while it measures:

```sh
git clone https://github.com/ortwinrose/rose-events.git
cp -r rose-events/examples/starter my_project
cd my_project
cmake -S . -B build
cmake --build build
./build/starter     # with Visual Studio: build\Debug\starter.exe
```

Then change its `main.cpp` as you like.

**To set up a project by hand**, put this `CMakeLists.txt` next to your `main.cpp`:

```cmake
cmake_minimum_required(VERSION 3.24)
project(my_program LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(rose-events
   GIT_REPOSITORY https://github.com/ortwinrose/rose-events.git
   GIT_TAG main)
FetchContent_MakeAvailable(rose-events)

add_executable(my_program main.cpp)
target_link_libraries(my_program PRIVATE rose-events::rose-events)
```

Then build and run your program:

```sh
cmake -S . -B build
cmake --build build
./build/my_program
```

In an existing project, you need only the `FetchContent` lines and `target_link_libraries`.

`find_package(rose-events CONFIG REQUIRED)` finds an installed copy instead, and `add_subdirectory`
takes a copy in your source tree. Both provide the same target.
<!-- --8<-- [end:install] -->

### Build the library itself

You need this only to run its tests, examples and benchmarks, or to change the library. The presets
also need Ninja (`sudo apt install ninja-build`). They take GoogleTest and Google Benchmark from
vcpkg where `VCPKG_ROOT` points to a vcpkg checkout, and download them otherwise; Visual Studio's
bundled vcpkg works. On Windows, use `x64-release` in place of `linux-release`.

```sh
git clone https://github.com/ortwinrose/rose-events.git
cd rose-events
cmake --preset linux-release                # configure
cmake --build out/build/linux-release       # build
ctest --preset linux-release                # test
./out/build/linux-release/quickstart        # the program from "At a glance"
```

## Compilers and build

<!-- --8<-- [start:requirements] -->
- C++20, with exceptions and threads. It also compiles as C++23.
- Tested with GCC 13 and 14, Clang 18 with libstdc++ or with libc++ 18 and 20, Apple Clang 16 to 21,
  and MSVC from Visual Studio 2022 17.14 to Visual Studio 2026.
- Headers plus one source file, which holds the process-wide state. Build it as a shared library
  when more than one binary of a program uses it.
<!-- --8<-- [end:requirements] -->

## Limitations

- `Subscription::reset()` may block until the calls in progress have ended. The application must
  hold no lock while it unsubscribes or destroys a receiver.
- A queue has no size limit. An asynchronous handler that stays slower than its emitter lets its
  queued emissions pile up.
- There are no priorities, groups or combiners of handler results.

The [design record](docs/adr/0002-custom-event-system.md#consequences) lists all of them.

## Contributing

Contributions are welcome, see the [contribution guide](.github/CONTRIBUTING.md).

## Versioning

0.1.0 is the first release. Until 1.0, a new minor version may break the API, and the changelog
lists each break. From 1.0 on, the API is stable under [Semantic Versioning](https://semver.org).

## License

MIT, see [LICENSE](LICENSE).
