# Getting started

In this tutorial, you build three small programs around a thermometer. The thermometer emits each
temperature it measures, and other objects receive it. On the way, you learn the three things that
every program using rose-events does: it emits an event, it subscribes a handler, and it lets a
receiver unsubscribe when it goes. You need about twenty minutes.

The second and third programs also show what sets rose-events apart. They switch and destroy
receivers while other threads emit, and let a handler destroy the very object that called it. Popular
libraries such as Boost.Signals2 and sigslot leave these cases to you: an outdated call may still
arrive, or the program may crash. rose-events handles them itself, and each program lets you verify
it.

> Rem.: You can also see the problem with your own eyes: if you have Boost.Signals2 or sigslot
> installed, a table shows how to convert the second program. ThreadSanitizer then reports the data
> race behind it.

The tutorial shows one way through. The how-to guides cover the other ways to subscribe, and the
explanation covers why the library works as it does.

## Set up a project

You need CMake 3.24 or later and a C++20 compiler that the library supports (see
[Compilers and build](index.md#compilers-and-build)).

Create a directory with two files. `CMakeLists.txt` fetches the library and builds the program:

```cmake
cmake_minimum_required(VERSION 3.24)
project(thermometer LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(rose-events
   GIT_REPOSITORY https://github.com/ortwinrose/rose-events.git
   GIT_TAG main)
FetchContent_MakeAvailable(rose-events)

add_executable(thermometer main.cpp)
target_link_libraries(thermometer PRIVATE rose-events::rose-events)
```

> Rem.: Linking the library also makes CMake compile the program as C++20, so you need not set the
> standard yourself.

`main.cpp` starts with the header of the synchronous events, and the names the program uses:

```cpp
--8<-- "examples/guide/tutorial_event.cpp:decl"
```

Build and run it with these commands in that directory, once you have added the code of the next
section:

```sh
cmake -S . -B build
cmake --build build
./build/thermometer
```

> Rem.: With the Visual Studio generator, the program is `build\Debug\thermometer.exe`.

## Emit a first event

An *event* is usually a member of the object that emits it, the *emitter*. Each call of the event is
an *emission*. The event's type names the arguments that each emission passes: `Event<void(double)>`
passes one `double`. Add the thermometer to `main.cpp`:

```cpp
--8<-- "examples/guide/tutorial_event.cpp:emitter"
```

`tempChanged()` emits the event: it calls every handler subscribed to it, and returns
once they have all run.

A *handler* is a function that the event calls with its arguments: a lambda, a free function, a
function object, or a member function of a receiver object. It returns `void`, because an event may
have several handlers, and so has no single result to return. Subscribe a lambda, and emit:

```cpp
int main() {
   --8<-- "examples/guide/tutorial_event.cpp:lambda"
}
```

The call to `measure()` emits the `tempChanged` event, which calls the subscribed lambda. The
program prints `Log: 21.5`.

`subscribe()` returns a `Subscription`. As long as you keep it, the handler you passed to
`subscribe()` stays subscribed. Resetting or destroying it unsubscribes the handler.

> Rem.: The compiler therefore warns when you simply discard the returned value (forgot to store
> the returned `Subscription`).

## Let a receiver unsubscribe itself

A *receiver* is an object with a handler. It keeps the `Subscription` as a member, so it unsubscribes
when it is destroyed. Add a display that shows each temperature:

```cpp
--8<-- "examples/guide/tutorial_event.cpp:receiver"
```

`subscribe(this, &Display::show)` makes the event call `show` on this object. The event keeps
the object's address, so the display deletes its copy and move operations: after a move, the
event would still call the old object.

Now let handlers come and go while the thermometer measures. Add to the end of `main()`:

```cpp
--8<-- "examples/guide/tutorial_event.cpp:lifetime"
```

The program now also prints:

```text
--8<-- "examples/guide/tutorial_event.out:lifetime"
```

The handlers run in the order they subscribed: the lambda first, then the display. When the display
goes out of scope, its `Subscription` unsubscribes it, and the next emission no longer reaches it.
You write no code for this.

Once `reset()` or the destructor of a `Subscription` has returned, the handler is not running and is
never called again, even while other threads emit the event. So you may destroy a receiver right
after it has unsubscribed. `reset()` never throws, so a receiver can always unsubscribe in its
destructor.

> Rem.: When you unsubscribe **inside** a handler, two exceptions apply, which
> [The guarantees](explanation/guarantees.md#unsubscribing-is-final) lists.

The event may also go first. Its subscriptions are then no longer connected:

```cpp
--8<-- "examples/guide/tutorial_event.cpp:event-goes-first"
```

The program prints `Still connected: false`.

## Ask a delegate for a result

A `Delegate` is a special variant of an `Event` with **one** handler. That handler may therefore
return a result. In the example below, the handler converts a temperature. Add to the end of `main()`:

```cpp
--8<-- "examples/guide/tutorial_event.cpp:delegate"
```

The program prints `Fahrenheit: 70.7`.
[Subscribe any callable](how-to/subscribe-handlers.md#a-delegate-that-returns-a-value) shows what
happens when you replace the handler, or call a delegate without one.

## Switch and destroy receivers while other threads emit

Real thermometers measure on threads of their own. Start a second program: replace the content of
`main.cpp`. Its thermometer starts a thread in the constructor, and joins it in the destructor:

```cpp
--8<-- "examples/guide/tutorial_thread.cpp:decl"

--8<-- "examples/guide/tutorial_thread.cpp:emitter"
```

A display shows the highest temperature of one thermometer at a time. To switch, `watch()` resets the
`Subscription`, and subscribes to the next thermometer:

```cpp
--8<-- "examples/guide/tutorial_thread.cpp:receiver"
```

`reset()` waits until a running call of the handler has returned. After that, only `watch()` uses
`myHighest`, so it needs no lock, although `show()` normally runs on another thread.

The next code is a stress test, not a realistic program: the thermometer indoors always reports 21.5,
the one outdoors always -3. So if a call from indoors arrives after the switch to outdoors, the
highest temperature is above -3. Try this 100 times, and print the highest temperature outdoors:

```cpp
int main() {
   --8<-- "examples/guide/tutorial_thread.cpp:switch"
}
```

The program prints `Highest outdoors: -3`. The same program with the `scoped_connection` of
Boost.Signals2 1.92 or sigslot 1.2.3 can print 21.5: a call from indoors arrived after the switch
to outdoors. ThreadSanitizer (`-fsanitize=thread`, GCC or Clang) reports the data race behind it,
and reports none with rose-events.

To try this, change the program as follows:

| rose-events | Boost.Signals2 | sigslot |
| --- | --- | --- |
| `#include <rose-events/Event.h>` | `#include <boost/signals2.hpp>` | `#include <sigslot/signal.hpp>` |
| `Event<void(double)>` | `boost::signals2::signal<void(double)>` | `sigslot::signal<double>` |
| `Subscription` | `boost::signals2::scoped_connection` | `sigslot::scoped_connection` |
| `subscribe(this, &Display::show)` | `connect([this](double c) { show(c); })` | `connect(&Display::show, this)` |
| `mySubs.reset()` | `mySubs.disconnect()` | `mySubs.disconnect()` |

Remove the two `using` declarations as well. This variant does not track the receiver;
[Why tracking a receiver is not enough](#why-tracking-a-receiver-is-not-enough) covers the one that
does.

**A receiver may even own its emitter.** This room has a thermometer, and subscribes to it in its
constructor:

```cpp
--8<-- "examples/guide/tutorial_thread.cpp:room"
```

Create and destroy 100 rooms as plain local variables. Add to the end of `main()`:

```cpp
--8<-- "examples/guide/tutorial_thread.cpp:rooms"
```

The program prints `All rooms are gone`. When a room goes, its `Subscription` waits for a running
call, and only then does the thermometer end its thread. You need no `shared_ptr` and no lock for
this.

> Rem.: Because of this wait, hold no lock that a handler needs while you unsubscribe or destroy a
> receiver (see [Avoid deadlocks](how-to/avoid-deadlocks.md)).

### Why tracking a receiver is not enough

Boost.Signals2 and sigslot unsubscribe with a `scoped_connection`, which does not wait for a running
call and thus takes the risk of use-after-free. An obvious solution to this is to track the receiver:
a `shared_ptr` then keeps it alive during a call. This prevents a use-after-free of the receiver,
but two problems remain:

- **An outdated call can still arrive after the switch to another thermometer.** The display seems to
  work, but ThreadSanitizer (`-fsanitize=thread`, GCC or Clang) reports a data race: `show()` still
  changes `myHighest` for the old thermometer while `watch()` resets it. With rose-events, it
  reports nothing.
- **The room may be destroyed on the wrong thread.** If its owner releases it during a call, that
  call now holds the last `shared_ptr`. When the call finishes, the room gets deleted on the thread
  of its thermometer, which cannot wait for itself to end: `join()` throws a `std::system_error`
  (`resource_deadlock_would_occur`), and the program crashes. With an `Event` of rose-events, the
  room is destroyed on its owner's thread, and the program runs on.

The first kind of error is silent. In a larger program, it shows up as a wrong value now and then,
far from its cause. The second in turn is rare, but then dies loudly.

You can solve both problems with code of your own, but only if you

- are aware of the problems,
- know a solution for each, and
- remember to use it in every receiver.

This is what *simple* means in rose-events: the library solves them for you. The receiver only keeps
its `Subscription`.

## Hand the work to a thread pool - `AsyncEvent` { #async-event }

Assume a broken thermometer reports -9999. The receiver should then remove it, right in the handler.
With an `Event`, the handler runs on the thread of the thermometer, whose destructor would wait for
this very thread, leading to the `std::system_error` described above. Detaching the thread instead
only hides the problem: the thread returns from the handler into a loop whose thermometer is gone.
The program seems to work, but AddressSanitizer reports a use-after-free.

An `AsyncEvent` solves this for you. In contrast to an `Event`, it calls its handlers on a thread of
the pool, and therefore permits the following:

- **A handler may destroy its emitter**, even if the emitter owns a thread.
- **A slow handler does not delay the emitter.**
- **You may emit while you hold a lock**, because no handler runs inside the emission (with
  [rare exceptions](how-to/avoid-deadlocks.md#emit-async-under-lock)).
- **A handler needs no lock for its own data.** An `AsyncEvent` calls each handler one call at a
  time, in the order of the emissions.

In return, a `shared_ptr` must own the receiver, and waking a thread takes some microseconds.

Start a third program, again in place of the old content of `main.cpp`. Its thermometer emits an
`AsyncEvent`, and simulates breaking after some readings:

```cpp
--8<-- "examples/guide/tutorial_async_event.cpp:decl"

--8<-- "examples/guide/tutorial_async_event.cpp:emitter"
```

The receiver records each temperature, and removes the thermometer once it is broken (note the
factory method `create()` that is explained below):

```cpp
--8<-- "examples/guide/tutorial_async_event.cpp:receiver"
```

Two details differ from the synchronous display:

- **A `shared_ptr` owns the receiver.** A handler of an `AsyncEvent` runs later, on another thread.
  By then, the receiver could be gone, and the call would be a use-after-free. So the event tracks
  the receiver through a `weak_ptr`: each call keeps the receiver alive while it runs, and a call
  that comes after the receiver has gone is skipped. The compiler therefore rejects calling
  `subscribe()` with a plain `this` pointer (unless its class derives from
  `std::enable_shared_from_this`). Always hand the receiver itself to `subscribe()`, and never
  capture it in a lambda: the event cannot track the receiver there, and the compiler cannot tell.
- **A factory subscribes.** It creates the receiver with a `shared_ptr` first, and then subscribes
  it. The library's `Passkey` makes the factory the only way to create a recorder
  ([passkey idiom](https://arne-mertz.de/2016/10/passkey-idiom/)).

Create a recorder, and print what it has received:

```cpp
int main() {
   --8<-- "examples/guide/tutorial_async_event.cpp:emit"
}
```

The program prints:

```text
--8<-- "examples/guide/tutorial_async_event.out"
```

`readings()` waits until the thermometer has broken. A real program would carry on with its own work
instead. More readings of -9999 may still be queued when the thermometer goes. Their calls still
arrive, so `record()` checks whether it has already removed the thermometer.

So the **handler** has removed the very thermometer that called it. This works because it runs on a
thread of the pool: the thermometer's own thread is free to end, and its destructor can wait for that.
The recorder needs no lock and no thread of its own for this.

**Which event should you choose?** Take an `Event` if its handlers are short and need not destroy
their emitter: it is faster, and its receiver needs no `shared_ptr`, so it may also be a local
variable. Take an `AsyncEvent` if you need the additional robustness it provides, as
listed [above](#async-event).

Both unsubscribe the same way: when the receiver goes, its `Subscription` unsubscribes it, and no
call arrives afterwards, not even one from an emission that is still queued. With an `AsyncEvent`, a
running call keeps the receiver alive until it ends, so releasing the `shared_ptr` does not wait for
it. Reset the `Subscription` first if you then destroy something else that the handler uses.

**Do you need both?** Whether a handler runs synchronously depends on the event, not on the receiver.
An emitter with both kinds of receiver has two events, an `Event` and an `AsyncEvent`, and emits both.

## What you have learned

- An event is usually a member of its emitter. Calling it emits the event.
- `subscribe()` connects a handler to an event. It returns a `Subscription`,
  which the receiver keeps as a member.
- When the `Subscription` goes, the handler is unsubscribed: it is not running, and it is never
  called again.
- A `Delegate` has one handler and may return a result.
- You may unsubscribe or destroy a receiver while another thread calls it (hold no lock that a
  handler needs while you do). No outdated call arrives afterwards.
- An `Event` calls its handlers on the emitter's thread, in the order they subscribed. An
  `AsyncEvent` instead calls each handler later on a shared thread pool, one emission at a time and
  in order. Its handlers may even destroy their emitter.
- A `shared_ptr` must own a receiver of an `AsyncEvent`, and the receiver must subscribe after its
  construction.

## Where to go next

- [Subscribe any callable](how-to/subscribe-handlers.md): overloaded functions, generic lambdas,
  delegates that may return a value.
- [Choose argument types](how-to/pass-arguments.md): what each kind of event accepts, and how
  handlers avoid copies.
- [Make failures visible](how-to/handle-failures.md): where the exceptions of handlers go, and how
  to route them into your log.
- [Receivers in class hierarchies](how-to/class-hierarchies.md): base classes that subscribe, and
  the order of destruction.
- [Avoid deadlocks](how-to/avoid-deadlocks.md): the three rules that keep your events free of
  deadlocks.
- [Run handlers on a thread of your choice](how-to/custom-executor.md): a UI thread, or a pool of
  your own.
- [The rules](rules.md): what the library asks of your program.
- [The guarantees](explanation/guarantees.md): what the library promises in return.
