# Make failures visible

This guide shows where the exceptions of handlers go, and how to route them into your program's
log. A handler that throws never keeps the other handlers of an emission from being called. Its
exception goes to the exception hook, to the caller, or to both, depending on the kind of event.

## Install an exception hook

The exception hook receives the failures that the framework catches, including those that no caller
can see. By default, it writes them to `stderr`. Install a function of your own at the start of
`main()`, typically one that writes to your log:

```cpp
--8<-- "examples/guide/handle_failures.cpp:install"
```

The hook is a plain function pointer, so a lambda with captures does not work. `setExceptionHook()`
is thread-safe and returns the hook installed before.

The hook receives a `std::exception_ptr`. A report about a handler names, in its `what()`, the
failure and the source location where the handler subscribed. A report about a handler's exception,
or about an executor that rejected a task, carries the original exception nested inside.
`std::rethrow_if_nested` gives it to you with its original type:

```cpp
--8<-- "examples/guide/handle_failures.cpp:error"

--8<-- "examples/guide/handle_failures.cpp:hook"
```

For a `DeviceError` thrown by a handler, the hook prints lines like these:

```text
rose-events: exception of the handler subscribed at /src/main.cpp:57: device failed
Device 3 failed
```

Write the hook with these properties in mind:

- **It runs on the thread where the failure occurred**, possibly on several threads at once. It must
  therefore be thread-safe. It may lock a mutex for this, such as the one that protects your log, if
  every thread holds that mutex only briefly, and never while it emits an event or waits.
- **It should not throw.** If it does, rose-events writes the original failure to `stderr` instead.
- **It must not use events.** It must not emit, subscribe or unsubscribe, nor destroy a receiver. An
  emission that fails would call the hook again, and the hook may run inside a `reset()` that waits.
  To report a failure through an event, emit it from another thread.
- **It must not wait for any other lock.** It may run inside the emission of an `AsyncEvent`, whose
  emitter may hold a lock. It may also run at exit, while a handler that hangs holds one. The
  emission or the exit would then hang.
- **It may run at exit, after `main()` has returned.** If your log is destroyed earlier, call
  `setExceptionHook(nullptr)` first, which restores the default hook.

## What reaches the hook

The hook receives these failures, whether or not a caller also sees them:

- every exception that a handler of an `Event` or an `AsyncEvent` throws;
- the failure to copy the arguments of an `AsyncEvent` for a handler: one report per emission, which
  names every handler that missed the emission;
- an executor that rejects a task, or never runs it, with the number of emissions its handler lost;
- a `reset()` that has waited too long for a handler (see
  [Avoid deadlocks](avoid-deadlocks.md#reset-hangs));
- at exit, the `AsyncEvent` handlers still busy on the shared pool.

## Find the `AsyncEvent` handlers still busy at exit { #busy-at-exit }

Reset or destroy every `Subscription` to an `AsyncEvent` before your program exits. Otherwise, a
handler that still runs may access objects that the exit has already destroyed. Such a
use-after-free can crash the program or corrupt its data.

The shared pool helps you find the subscriptions you missed. At exit, it waits up to 2 s for the
handlers in progress. It then sends the hook one report that names each handler still busy, with the
place where it subscribed. The report has up to two sections, and lists each handler on a line of
its own:

- **In progress:** the handlers that ran when the pool stopped. A handler is marked "returned" if it
  returned within the 2 s, and "cut off after 2 s" if not. The end of the process then stops
  it, wherever it is.
- **Queued, never delivered:** the handlers with emissions that still waited in the queue. A count
  follows when several subscriptions made at the same place waited.

The report leaves out a subscription that was reset, unless its handler still runs after the 2 s. A
program that resets all its subscriptions before it exits, outside their own handlers, therefore
gets no report. **Handlers on an executor of your own are not covered by this report.**

> Rem.: On Windows, build a DLL that contains rose-events with the dynamic C runtime (`/MD`) if you
> can. With the static one (`/MT`), the pool cannot wait for the handlers or send this report. They
> run on while the program's static objects are destroyed, until Windows ends the pool's threads.
> Resetting every `Subscription` before the exit is then your only protection.

## Failures the caller sees

### Event

**An `Event` rethrows the last exception** once all its handlers have run. The emitter runs on the
same thread, and can react. Every exception also goes to the hook, so none goes unreported:

```cpp
--8<-- "examples/guide/handle_failures.cpp:event"
```

It prints:

```text
rose-events: exception of the handler subscribed at /src/main.cpp:57: device failed
--8<-- "examples/guide/handle_failures.out:event"
```

### Delegate

**A `Delegate` passes the exception of its handler to the caller, unchanged**, as any function call
does. The hook does not see it:

```cpp
--8<-- "examples/guide/handle_failures.cpp:delegate"
```

It prints:

```text
--8<-- "examples/guide/handle_failures.out:delegate"
```

A `Delegate` that is declared to return a value throws `std::logic_error` when called without a
handler subscribed.

### AsyncEvent

**An `AsyncEvent` never passes a handler's exception to the emitter.** The handler runs later, on
another thread, so its exceptions can go to the hook only.

The emission itself may still throw on the emitter's thread: when it cannot copy or queue the
arguments. Even then, every other handler gets its copy, and the emitter receives the last
exception. Rarely, the emission fails before it reaches a handler, as with every kind of event: when
a lock fails, or memory runs out.

### Programming errors

**A call that the program makes wrongly throws to its caller.** The hook does not see it.

`subscribe()` throws `std::logic_error` for errors the compiler cannot see: a null function, an
empty function object such as an empty `std::function`, a null object, an object that the event
should track but no `shared_ptr` owns, or an empty executor:

```cpp
--8<-- "examples/guide/handle_failures.cpp:subscribe-error"
```

It prints:

```text
--8<-- "examples/guide/handle_failures.out:subscribe-error"
```

The call `setThreadPoolMaxThreads(0)` throws `std::invalid_argument`.
