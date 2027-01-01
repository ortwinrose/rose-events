# ADR-0002: Custom C++ Event System

## Status

Accepted — v4.2 (2026-12-30)

## Purpose

This ADR answers two questions: what must a general-purpose event framework for C++ provide, and
why does this framework provide it the way it does? It states the requirements, the decision and
its consequences, and where and why the design differs from established event systems. How the
design works, and what it costs, is the topic of the user documentation.

## Context

The event framework is a general-purpose library, targeting a wide variety of projects.

Any larger project is built of components that need to communicate with each other. A component
emits events, and other components subscribe to them. This keeps the components loosely coupled,
so they can be reused in other contexts.

In a service that talks to a device, for example, components notify each other across several
layers and threads:

- the transport layer hands received data to the protocol handler above it;
- the protocol handler emits the updates it decodes;
- a network front-end streams these updates to its clients.

## Terms

| Term | Meaning |
| --- | --- |
| Event | An object that calls the handlers subscribed to it: an `Event`, an `AsyncEvent` or a `Delegate`. |
| Synchronous event | An `Event` or a `Delegate`. It calls its handlers on the thread that emits, before the emission returns. |
| Asynchronous event | An `AsyncEvent`. Its handlers run later, on an executor. |
| Handler | A callable that is subscribed to an event, often a member function of a receiver. |
| Emitter | In an object-oriented design, an object that owns events. The framework works without one. |
| Receiver | In an object-oriented design, an object that owns subscriptions. The framework works without one. |
| Emission | One call of an event with its arguments, e.g. `stateChanged(newState)`. |
| Nested emission | An emission made by a handler while it runs. It is *recursive* if it emits the handler's own event again. |
| Queued emission | An emission of an `AsyncEvent` that waits for one handler, with its own copy of the arguments. |
| Handler call | One call of one handler, with the arguments of one emission. |
| Executor | Runs the handlers of an asynchronous event: the shared thread pool, or a function passed to `subscribe()`. |
| Subscribe | To attach a handler to an event with `subscribe()`, which returns a `Subscription`. |
| Subscription | The object that keeps one handler subscribed to one event. |
| Unsubscribe | To reset or destroy the `Subscription`, so that its handler is no longer called. |
| Connection | The internal object that holds a handler, and whether it is still subscribed. The event and its running emissions own it; the `Subscription` only refers to it. |
| Tracked handler | A handler that an `AsyncEvent` calls only while the object it works on exists. It holds a `weak_ptr` to that object, and keeps the object alive during each call. |

## Requirements

This document cites a requirement by its number in parentheses, such as (7).

### Fundamental requirements

1. **The framework must be easy to use, robust and efficient.** The user must have as few
   obligations as possible: whatever the framework can handle itself, it must handle. An emission
   must cost little per handler. The framework must be safe wherever it can check, without
   constraining the user (4, 10).
2. **The framework must support multicast events and delegates.** A multicast event must accept any
   number of handlers. Since there are multiple handlers, it cannot return a value. A delegate has
   only one handler, so it must be able to return a value.
3. **Any callable must be able to serve as a handler**: free functions, lambdas (also mutable and
   generic ones), other function objects, and member functions bound to an object.
4. **The compiler must check every subscription.** A handler must have the event's parameter types
   and return type. A parameter may take `const T&` for `T`, or `T` for `const T&`. A generic lambda
   must be accepted if it can be called with the event's arguments and returns the event's return
   type. The caller's arguments may convert to the event's parameter types (e.g. `const char*` to
   `std::string`). Misuse must be rejected at compile time wherever it can be detected: the kind of
   handler an event accepts, and argument types an event cannot pass safely. Where only the caller
   can know whether a construct is safe, the framework must accept it (do not restrict the user),
   and the caller must ensure its safety.
5. **The framework must be thread-safe.** Any thread may subscribe, unsubscribe and emit at any time.
   A `Subscription` must follow the rule of the standard library: different `Subscription` objects
   may be used concurrently, while one object used from several threads needs the application's
   own synchronization.
6. **Each receiver must get the events in order.** It must get the events one thread emits in the
   order they were emitted.
7. **Unsubscribing must be final.** Once unsubscribing returns, the handler must not be running, and
   must never be called again. The receiver may therefore be destroyed as soon as it has
   unsubscribed, without any protocol of its own. Inside a handler, unsubscribing has
   [two exceptions](../explanation/guarantees.md#unsubscribing-is-final).
8. **No call may reach a destroyed receiver.** It must be possible to destroy an event and its
   receivers in any order.
9. **Teardown must be safe in class hierarchies.** A derived class must not need to know which events
   its base classes handle.
10. **An asynchronous handler must never be called concurrently with itself.** It must need no
    protection against itself. A synchronous handler runs on the thread that emits. Several emitting
    threads may therefore call it at the same time, as any other function they call.
11. **A handler must be able to re-enter the framework.** While an event is being emitted, a handler
    may subscribe, unsubscribe itself, and emit again.
12. **An exception must not stop an emission.** A handler that throws must not keep the other
    handlers of the emission from being called.
13. **The framework must have no heavyweight dependency.** It must need nothing beyond the standard
    library.

### Synchronous and asynchronous emission

The framework must offer both. A synchronous emission calls every handler on the thread that
emits, before it returns. This puts three obligations on the emitting code and the handlers:

- The emitting code must hold no lock during the emission, since a handler may need that lock.
- A handler must be short, since it delays the emitting thread and every handler after it.
- A handler must protect its own state if several threads emit the event.

An asynchronous emission frees them of these obligations. It only queues a copy of the arguments for
each handler, and the handler runs later. In return, every argument must still be valid by then
([Choose argument types](../how-to/pass-arguments.md#arguments-of-an-asyncevent)).

### Requirements that come with asynchronous emission

A handler now runs later, on another thread. The fundamental requirements then ask for more:

14. **Each handler must receive arguments that live until it returns**, although the caller's
    arguments may be gone by then (1, 4).
15. **An emission queued before the receiver unsubscribed must be skipped** (7).
16. **The receiver must be alive when its handler runs** (8), also in a class hierarchy (9). A base
    class that unsubscribes in its destructor does so after the derived destructor has run, so the
    handler must track its object. This is the one place where shared ownership is required.
17. **Each handler must receive its queued emissions in the order they were emitted, one at a time**
    (6, 10), although they may run on different threads.

## Decision

Build a custom event framework. Each of the compared C++ event systems lacks at least one property
that the requirements ask for:

- **Unsubscribing is not final (7).** A handler may still run on another thread after its
  receiver has unsubscribed. The receiver then cannot be destroyed at once: it must build a wait
  of its own, or risk a use-after-free. Here, unsubscribing waits for the calls in progress.
- **Asynchronous emission takes extra work.** Qt requires an event loop on every receiving thread,
  and *eventpp* a thread of the user that processes its queue. In *RxCpp*, every subscription must
  choose a scheduler, or its handler runs on the thread that emits. Here, a receiver only
  subscribes, and its handler runs on a shared thread pool.
- **One handler's exception cuts off the others (12).** Most systems stop an emission at the
  first exception. A failure introduced in one handler then keeps the event from other handlers,
  which typically belong to entirely different components. A developer sees a component stop receiving
  events, while the cause lies in code that has nothing to do with it or the event emitter. Such
  side effects are hard to track down. Here, every handler is called, so a failure stays within its
  own handler. A hook receives the failure, which helps to identify the root cause.
- **Errors show up late and without context.** The compared systems accept handlers and argument
  types that fail only at run time, and a run-time error does not name the handler. Here, the
  compiler rejects such handlers and argument types, and each report names where the affected
  handler subscribed.

[Comparison with established event systems](#comparison-with-established-event-systems) gives the
details per system.

## Design

[Architecture](../explanation/design.md) explains the mechanism. These are the decisions behind it:

- **Every subscription is an object that the receiver owns**, as in Boost.Signals2 and sigslot.
  Resetting or destroying it unsubscribes.
- **Handlers are values whose type records what kind of handler they are.** Each event rejects at
  compile time a kind it cannot call safely, and any handler whose signature does not fit its own.
- **Unsubscribing waits for the calls in progress**
  ([How unsubscribing waits](../explanation/design.md#how-unsubscribing-waits)). An `Event` and a
  `Delegate` take no lock around a handler call for this, because such a lock
  [costs more and adds deadlocks](#a-lock-around-each-call-of-a-synchronous-handler).
- **The type of the event decides whether a handler may run concurrently with itself.** A handler of
  an `Event` or a `Delegate` may. A handler of an `AsyncEvent` runs one call at a time.
- **An `AsyncEvent` gives each subscription its own queue**, so a slow handler delays only its own
  queued emissions.
- **An `AsyncEvent` tracks its receivers through a `weak_ptr`. An `Event` and a `Delegate` reject
  tracking**
  ([Tracking the receivers](../explanation/design.md#tracking-the-receivers-of-an-asyncevent)),
  since the last owner could destroy the receiver inside the emission.

[The guarantees](../explanation/guarantees.md) states what this design promises,
[The rules](../rules.md) what it asks in return, and [Performance](../explanation/performance.md)
what it costs.

## Consequences

Unsubscribing is final, handlers can run asynchronously without any setup, and errors are found
early. The price is a `reset()` that can block, and shared ownership of the receivers of asynchronous
events.

### Positive

**Safe:**

- **Unsubscribing is final**: once `reset()` returns, the handler is not running and is never
  called again, also for emissions already queued. A receiver may then be destroyed at once. Of the
  compared systems, only RxCpp can allow this across threads, at the price of a thread per
  subscription.
- **One failing handler does not cut off the others.** This limits the effect that a faulty handler
  can have on the whole system.
- **Errors are found early and located.** The compiler rejects unsafe handlers and argument types
  and names the reason. A run-time report names where the affected handlers subscribed. A long wait
  in `reset()` is reported in every build, since it points to a possible deadlock.
- **Handlers that hold no lock may emit again**, on several threads, without a deadlock.
- **Each handler receives the events in order**, also from an `AsyncEvent`. All handlers of an
  `AsyncEvent` receive them in the same order, even if several threads emit concurrently.

**Simple:**

- **Asynchronous emission needs no setup**: no event loop, no scheduler, no thread of the receiver.
- **Asynchronous handlers are simple to write**: a handler may take its time, since it delays only
  its own queued emissions. It is never called concurrently with itself, so state that only this
  handler uses needs no lock.
- **Every kind of handler is unsubscribed the same way**, lambdas with capture included.
- **Base classes may handle asynchronous events** with handlers that call into derived classes, and
  receivers of synchronous events need no shared ownership.
- **No dependency beyond the standard library.** The thread pool is built in, and each subscription
  may replace it with an executor of its own.

**Fast:**

- **A synchronous emission is cheap**: each handler costs about 1.3 ns, since no lock is taken for its
  call.

### Negative

- **`reset()` can block** until the calls in progress have ended. The application must therefore hold
  no lock while it resets or destroys a receiver; getting it wrong can deadlock
  ([Avoid deadlocks](../how-to/avoid-deadlocks.md)). The framework supports locating such deadlocks,
  however ([Detecting a `reset()` that hangs](../how-to/avoid-deadlocks.md#reset-hangs)).
  For an `Event`, `reset()` also waits for emissions that do not call its handler.
- **A `shared_ptr` must own a receiver of an asynchronous event**, and the receiver must subscribe
  after its construction, which takes a factory. Its destructor may run on a pool thread.
- **At exit, the shared pool waits up to 2 s for its running handlers**, and the end of the process
  cuts off those still running. Emissions still queued at exit are never delivered. The exception
  hook learns about both.

### Limits

**Shared with the compared systems:**

- **A handler of an `Event` or a `Delegate` that several threads emit must protect its own
  state**, as in e.g. Boost.Signals2 and sigslot.
- **A receiver whose synchronous handlers may run on other threads must be destroyed outside any
  handler** ([Avoid deadlocks](../how-to/avoid-deadlocks.md#destroy-outside-handlers)). Destroyed
  inside a handler, it may still be called on another thread, in Boost.Signals2 and sigslot as here
  (test). The compared systems allow the destruction nowhere while other threads emit, unless they
  track the receiver.
- **A queue has no size limit**, as in eventpp's `EventQueue` and RxCpp's `observe_on`: a handler
  that is slower than the code that emits for a long time lets its queued emissions pile up without
  bound.
- **A plug-in that subscribed a handler or created an event must stay loaded** until the program
  ends ([Plug-ins](../explanation/guarantees.md#plug-ins)). Boost.Signals2 crashes the same way
  (test). sigslot frees a handler when it is unsubscribed, so a single-threaded program may unload a
  plug-in once its handlers are unsubscribed (test). With emissions on other threads, no compared
  system can make that safe, since a handler may still run after it has been unsubscribed.
- **A recursive emission breaks the order (6)**, as in every system that calls its handlers
  synchronously
  ([The guarantees](../explanation/guarantees.md#each-handler-receives-the-emissions-in-order)).
  A receiver that keeps the last value it saw ends with the older one. An `AsyncEvent` does not have
  the problem.
- **A base class with a synchronous handler on another thread must unsubscribe early**, before the
  derived destructor runs, if the handler reaches the derived class or a virtual base
  ([Receivers in class hierarchies](../how-to/class-hierarchies.md)). C# and Boost.Signals2 leave
  teardown to the receiver as well.

**Out of scope:**

- **A deadlock without a `reset()` is not reported**: a hang in an emission gives no diagnosis.
- **A lambda capturing `this` escapes the compile-time check** for tracking.
- **A handler must be copyable.**
- **The move constructor of an `AsyncEvent` argument must not use the same event.** It runs under the
  lock of the event's list, and would wait for that lock. The framework accepts this as unlikely.
- **No priorities, groups or combiners of handler results.**

## Comparison with established event systems

The design follows established event systems in some choices and differs in others. This section
states how those systems behave and gives the reasons for the choices of this framework.

The table below compares C++ event systems against the requirements: ✅ yes, ◐ partly, ❌ no.
Each verdict is taken from the system's documentation. Where the documentation is silent, it is
taken from the source code or from a test program, and its note says so. The notes below the table
explain each verdict that is more than a plain yes or no. The tests ran with Boost 1.92, sigslot
1.2.3, libsigc++ 3.8.1, eventpp 0.1.3 and RxCpp 4.1.1.

| Requirement | This framework | Boost Signals2 | sigslot (palacaze) | lib sigc++ | eventpp | Qt | RxCpp |
| --- | :-: | :-: | :-: | :-: | :-: | :-: | :-: |
| Asynchronous emission (14–17) | ✅ | ❌ | ❌ | ❌ | ◐ | ◐ | ✅ |
| The framework is thread-safe (5) | ✅ | ✅ | ✅ | ❌ | ✅ | ◐ | ◐ |
| Unsubscribing is final (7) | ✅ | ❌ | ❌ | ◐ | ❌ | ❌ | ◐ |
| A receiver of a synchronous event may be destroyed while other threads emit, whoever owns it (8) | ✅ | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ |
| A handler is never called concurrently with itself (10: asynchronous handlers) | ✅ | ❌ | ❌ | ◐ | ❌ | ✅ | ✅ |
| An exception does not stop an emission (12) | ✅ | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ |
| A handler may destroy its event | ✅ | ❌ | ❌ | ✅ | ❌ | ✅ | ✅ |
| An event may be moved, for instance by a growing `std::vector` | ✅ | ✅ | ❌ | ✅ | ◐ | ❌ | ✅ |
| The framework has no heavyweight dependency (13) | ✅ | ❌ | ✅ | ✅ | ✅ | ❌ | ✅ |
| Runs without RTTI (`-fno-rtti`) | ✅ | ✅ | ◐ | ✅ | ✅ | ◐ | ✅ |
| Errors the compiler rejects (4) | ✅ | ◐ | ◐ | ◐ | ◐ | ◐ | ◐ |
| Locating errors at run time | ✅ | ❌ | ❌ | ❌ | ❌ | ◐ | ◐ |

**Asynchronous emission (14–17).**

- This framework: built in, with one queue per subscription, on a thread pool or the user's
  executor.
- eventpp: a queue that a thread of the user processes; all handlers run on that thread.
- Qt: queued into the event loop of the receiver's thread.
- RxCpp: through a scheduler (`observe_on`).

**The framework is thread-safe (5).**

- libsigc++: one thread owns each event, subscription and receiver (`sigc::trackable`).
- Qt: `connect()` and `disconnect()` are; a `QObject` is not.
- RxCpp: any thread may subscribe and unsubscribe, but only one at a time may emit on a `subject`;
  several cause a data race and a crash (test). `subjects::synchronize` allows several, and runs the
  handlers on a scheduler.

**Unsubscribing is final (7).**

- This framework: inside a handler of an `Event` or a `Delegate`, it stops new calls only.
  Everywhere else it is final.
- Boost.Signals2: a handler may still be running after it has been unsubscribed.
- sigslot: unsubscribing removes the slot from the list, but does not wait for a running call
  (source).
- libsigc++: within one thread only.
- eventpp: an unsubscribed handler may still be called by an emission in another thread.
- Qt: after `disconnect()`, emissions already queued may still be delivered.
- RxCpp: the handler (`on_next`) runs outside the lock (source). Unsubscribing waits for it only with
  the scheduler `new_thread`, which joins its thread (test).

**A receiver of a synchronous event may be destroyed while other threads emit (8).**

- This framework: if it is destroyed outside any handler, `reset()` waits for a running call. A
  handler that makes virtual calls must be reset before the most-derived destructor starts
  ([Receivers in class hierarchies](../how-to/class-hierarchies.md)).
- Boost.Signals2: without `track()`, a use-after-free (test); with `track()`, a self-deadlock when
  the last owner releases the receiver inside `num_slots()`, `empty()` or `connected()` (test).
- sigslot: only if a `shared_ptr` owns the receiver and sigslot tracks it (test); otherwise a
  use-after-free (test).
- libsigc++: not thread-safe (documented); a crash (test).
- eventpp: a removed callback may still run, a use-after-free (test).
- Qt: a receiver whose slot is queued into a thread that runs an event loop may be destroyed in
  that thread, or by `deleteLater()` (test); connected directly, the slot is called on a
  destroyed receiver (test).
- RxCpp: an unsubscribed handler may still run, a use-after-free (test).

**A handler is never called concurrently with itself (10).**

- This framework: a handler of an `AsyncEvent` never is; one of an `Event` or a `Delegate` may be,
  as in the synchronous systems.
- Boost.Signals2: concurrent emissions call a handler concurrently.
- sigslot, eventpp: no lock around the handler call (source).
- libsigc++: within one thread only.
- Qt: a handler with a queued connection never is; one with a direct connection may be.
- RxCpp: per handler (source).

**An exception does not stop an emission (12).**

- Boost.Signals2: the handlers after the throwing one are not called.
- sigslot, eventpp: no exception handling (source).
- libsigc++: the handlers after the throwing one are not called (test). A user can wrap a handler
  explicitly in `sigc::exception_catch()`, which catches its exceptions.
- Qt: throwing from a handler is undefined behaviour.
- RxCpp: the exception ends the subscription (source).

**A handler may destroy its event.**

- This framework: the emission in progress still calls the remaining handlers.
- Boost.Signals2: a use-after-free once the event holds more unsubscribed handlers than subscribed
  ones (test).
- sigslot: a use-after-free if a later handler unsubscribes itself (test).
- libsigc++, RxCpp: the remaining handlers are called (test).
- eventpp: after the handler, the emission locks the mutex of the destroyed event (test).
- Qt: the remaining handlers are not called (source).

**An event may be moved.**

- This framework: also inside one of its handlers; the moved-from event may be used again.
- Boost.Signals2: also inside a handler (test); a moved-from signal may not be used.
- sigslot: unsubscribing after the move uses the destroyed source (test).
- libsigc++: also inside a handler (test).
- eventpp: between emissions; inside a handler, the emission locks the mutex of the destroyed
  source (test).
- Qt: a `QObject` has no copy constructor, and so no move constructor.
- RxCpp: also inside a handler (test); a moved-from subject crashes when used (test).

**The framework has no heavyweight dependency (13).**

- This framework: standard library only.
- Boost.Signals2: needs Boost.
- sigslot, eventpp, RxCpp: standard library only, header-only.
- Qt: needs Qt Core and the meta-object compiler.

**Runs without RTTI.**

- This framework: no `typeid` or `dynamic_cast`; builds and runs with GCC's `-fno-rtti`.
- Boost.Signals2: builds and runs with GCC's `-fno-rtti` (Boost 1.87).
- sigslot: without RTTI, unsubscribing (`disconnect()`) by a pointer to member function, function
  object or lambda is disabled.
- libsigc++, eventpp: no `typeid` or `dynamic_cast` (source).
- Qt: for events, `qobject_cast` needs no RTTI; Qt 5.15 added a `typeid` that broke `-fno-rtti`
  builds of `QProcess`.
- RxCpp: RTTI only prints the type name of a value without `operator<<` (source).

**Errors the compiler rejects (4).**

- This framework: the kind of handler, its signature, and argument types it cannot pass safely;
  diagnostics name the argument.
- Boost.Signals2: a handler that cannot be called with the arguments; no further checks (source).
- sigslot: a handler that does not fit the arguments (source).
- libsigc++: a handler of another signature; no further checks (source).
- eventpp: a wrong argument count on `enqueue()` (source).
- Qt: type mismatches with pointer-to-member syntax; string syntax only at run time.
- RxCpp: the handler's signature (source).

**Locating errors at run time.**

- This framework: a `Delegate` passes the handler's exception to its caller; an `Event` reports
  each exception to a hook, and rethrows the last one to the code that emits; an `AsyncEvent` reports
  each failure to the hook. The hook gets the original exception and the location where the handler
  subscribed; for an `AsyncEvent`, also the handlers that missed an emission and the number of
  emissions lost.
- Boost.Signals2: a handler's exception reaches the code that emits; no `catch` in the template of
  `signal` (source).
- sigslot, eventpp: no exception handling (source).
- libsigc++: a handler's exception reaches the code that emits, without the handler's name (test).
- Qt: `connect()` reports what it cannot queue; an exception from a handler is undefined behaviour.
- RxCpp: each handler's `on_error` receives the exception; without one, the process terminates
  (source).

The comparison uses the terms of this ADR. The following table maps them to the terms and names of
each system.

| System | Event | Emission | Handler | Subscribe / unsubscribe | Subscription |
| --- | --- | --- | --- | --- | --- |
| Observer pattern (GoF) | subject | `Notify()` | observer, with `Update()` | `Attach()` / `Detach()` | none |
| Boost.Signals2 | `signal` | calling the signal | slot | `connect()` / `disconnect()` | `connection`, `scoped_connection` |
| sigslot (palacaze) | `signal` | calling the signal | slot | `connect()` / `disconnect()` | `connection`, `scoped_connection` |
| libsigc++ | `signal` | `emit()`, or calling the signal | slot | `connect()` / `disconnect()` | `connection` |
| eventpp | `CallbackList`, `EventDispatcher`, `EventQueue` | calling the list, `dispatch()`; `enqueue()`, then `process()` | callback, listener | `append()`, `appendListener()` / `remove()`, `removeListener()` | `Handle` |
| Qt signals/slots | signal | `emit` | slot | `connect()` / `disconnect()` | `QMetaObject::Connection` |
| RxCpp | `observable`, `subject` | `on_next()` | observer, subscriber | `subscribe()` / `unsubscribe()` | `subscription` |
| C# events | `event` | raising the event | event handler, a delegate | `+=` / `-=` | none |

### The design choices compared

**After `reset()`, there are no more calls (7).** A receiver may live on or be destroyed at once.
A `weak_ptr` alone cannot provide this: it needs shared ownership, and it cannot tell that a
receiver which lives on has unsubscribed. A flag is not enough either, since `reset()` may come
between the check of the flag and the call. Here, `reset()` therefore
[waits for a running call](#unsubscribe-without-waiting-for-a-running-handler), and queued
emissions are skipped. In the other systems, unsubscribing leaves a gap:

| System | Call that is running | Queued emissions |
| --- | --- | --- |
| This framework | has ended | skipped |
| Boost.Signals2, sigslot, Qt (direct) | may still run | none |
| C# events | [may still run](https://learn.microsoft.com/en-us/archive/blogs/ericlippert/events-and-races) | none |
| Qt (queued) | has ended, if unsubscribed in the receiver's thread | still delivered (test) |
| eventpp | may still run | skipped (test) |
| RxCpp (`event_loop`) | may still run (test) | skipped (test) |
| RxCpp (`new_thread`) | has ended (test) | skipped (test) |

RxCpp can close the gap with the scheduler `new_thread`, but only at a high price: each subscription
then has a thread of its own, which unsubscribing joins.

**Tracking complements this for an `AsyncEvent`**, whose receiver may be destroyed before a base
class unsubscribes (16). `Event` and `Delegate` reject tracking, since the last owner could destroy
the receiver inside the emission. They do not need it either: a receiver that unsubscribes before
destruction is safe without it.

The other systems all accept use-after free or deadlocks:

- **sigslot** tracks every `shared_ptr` automatically, so the receiver may be destroyed inside the
  emission.
- **Boost.Signals2** leaves tracking to the user. With it, the same can happen; without it, a
  handler may be called on a destroyed receiver.
- **Qt and libsigc++** do not track a receiver (although libsigc++ calls its base class
  `sigc::trackable`). Further, the destructor of the base class unsubscribes the
  receiver. The derived part is already destroyed by then, so a call in between reaches a
  half-destroyed receiver (test).
- **eventpp and RxCpp** do not track a receiver either, and do not unsubscribe it automatically.

**All handlers of an `AsyncEvent` receive the emissions in the same order**, even if several threads
emit concurrently. Handlers that e.g. follow the state of an emitter therefore all end up with the
same state. Qt and RxCpp deliver in order to each handler as well, but in Qt, concurrent emissions
may reach different handlers in different orders (test). RxCpp keeps a common order with the class
`subjects::synchronize`, which several emitting threads need anyway (test). In eventpp, the user
creates one or more `EventQueue` objects. `enqueue()` puts an emission into one of them, and a
thread of the user calls the handlers from there. The order is common only if a single thread does
so (test).

`Event` and the synchronous systems call handlers in the order they subscribed. In Boost.Signals2
and sigslot, which also offer groups, this holds within each group. The handlers run on the emitting
threads, so concurrent emissions have no common order (test).

**Handlers run independently of one another.** This is a matter of performance and ease of use:

- **An `Event` takes no lock around a call**, so emissions from several threads run in parallel, as
  in Boost.Signals2, sigslot and Qt's direct connections. Serializing them would need
  [a lock around each call](#a-lock-around-each-call-of-a-synchronous-handler).
- **An `AsyncEvent` has one queue per subscription.** Its handlers run in parallel with each other,
  but each one runs one call at a time, so it needs no lock for its own state. A slow handler delays
  the others only if no thread of the pool is left.

The other asynchronous systems divide their queues as follows:

- **RxCpp** has one queue per subscription as well (`observe_on`).
- **Qt** has one queue per thread. All receivers that belong to the thread share it, so a slow
  handler delays the handlers of all of them, even those of other events.
- **eventpp** has one queue per `EventQueue`, which can carry several events. The thread that
  processes it calls all handlers in turn, so a slow handler delays those called after it, also
  those of other events.

## Alternatives Considered

### Build a new list for every change

The event changes its list in place while no emission uses it, which needs a memory fence that
ThreadSanitizer ignores. A new list for every change would need no fence, and ThreadSanitizer could
check every path. But each change would copy and release one reference per subscription. With 100
other subscriptions, these reference counts took about 75 % of the 1.9 µs that a subscribe and
unsubscribe needed, against about 120 ns in place. With one other subscription, the pair needed four
more allocations and took about 110 ns against 63 ns.

### One task per asynchronous emission, calling all handlers in turn

Two emissions in quick succession run on two pool threads, and either may reach a handler first:
a state-changed handler could see `Connected` before `Connecting`. A handler that is still running
also holds one pool thread per emission waiting for it.

### ASIO's thread pool as the default pool

It wakes a thread for every post, where the shared pool's threads wake each other in a chain
([Architecture](../explanation/design.md#the-shared-thread-pool)). Without chaining, an
emission takes about 10 times as long. It would also be the framework's only dependency beyond the
standard library.

### One ASIO strand per event

A strand runs its tasks in order, one at a time. One strand per event would serialize all its
handlers, so a slow receiver would delay every other receiver of the event.

### One ASIO strand per subscription

This gives the order this framework has, but ties each connection to the pool's lifetime: the
destructor of a strand's implementation locks a mutex of the pool's strand service. An event
with static storage duration is destroyed after the pool, and its strands would then touch a
destroyed object. A queue of the framework's own needs nothing from the pool but the posting of a
task.

### Bounded queues

A full queue would have to block the emitting thread or drop emissions. Blocking takes away the reason
for asynchronous dispatch: emitting under a lock, and never waiting for a receiver. Dropping
loses events in normal operation, whenever a receiver falls behind, and the receiver does not
notice.

### Latest-value or loss-reporting subscriptions (deferred)

A receiver could choose a limit for its own subscription, so the emitter and other receivers would
not be affected. There are two forms, and in both the receiver knows what it gets. The first drops
the oldest values, and tells the receiver how many it missed. The second keeps only the newest
value, which is often all that a receiver of state needs. A bounded lockless queue with its own step
for dropping the oldest element would suit such a subscription.

This stays open until a caller needs it, because it adds a second kind of queue. It should be
decided together with an error callback per subscription, because both address what a receiver
learns about lost emissions.

### An error callback per subscription (deferred)

RxCpp hands the exceptions of each handler to that handler's own `on_error`. Here, only the global hook
learns of a failure, so a receiver cannot notice that it missed emissions. An optional callback per
subscription would close this gap. It costs one more member per connection and a second way to
report. This stays open until a caller needs it.

### Keep the emissions of a task that the executor did not run

The next emission would post them again. A retry inside the emission would keep the emitting thread
waiting for the executor, and would loop as long as the executor keeps failing. So the queued
emissions would wait for the next emission, which may come much later or never. Meanwhile the
queue of an executor that keeps failing would grow without bound.

### Treat an exception from the executor as a dropped task

The framework would catch the exception and post a new task with the next emission. An executor
that throws although it has kept the task would then run two tasks of one connection, possibly at
the same time: the handler would run concurrently with itself (10). An executor that destroys a
task without throwing would stop its handler for good, while its queue grows without bound.

### Summarize the exceptions of a synchronous emission or of a task of an `AsyncEvent`

A synchronous `Event` would send one report per emission, listing all handlers that threw. Only one
original exception could stay nested, so the hook would lose the types of the others. The hook would
also run after the last handler, so a crash in a later handler would lose the earlier failures.
Failed copies differ: they share one cause and have no handler code that could crash in between.

A task of an `AsyncEvent` would send one report per batch of queued emissions. The exceptions of one
handler often depend on the values of each emission, so a summary would hide what differs
between them. An executor's rejections keep one report per handler too, because a loss report can
arrive much later on another thread and could not join a summary. A persistent failure would still
report once per emission, so a summary would not bound the log volume either. An application hook
can do that.

### Include the argument values in reports

The values often explain why a handler threw. But an `AsyncEvent` moves the arguments into the
handler, so keeping them for a report would cost a copy per handler call. The framework would also
print only types that can be formatted, and it cannot tell which values may go into a log. The
handler knows what its arguments mean and holds them when it throws. It can add the relevant ones to
its exception's message, which then reaches the hook.

### One shared copy of the arguments for `const T&` parameters

An `AsyncEvent` copies the arguments for every handler but the last. A handler that takes a
`const T&` can only read, so one immutable copy could serve all handlers of an emission.
That costs one allocation and one reference count per emission, instead of N − 1 copies. Value
parameters would keep their own copies, because a handler may move from them.

A `std::shared_ptr<const T>` parameter already provides this, and leaves the choice to the user. The
built-in form would have three drawbacks:

- **It would slow down small arguments.** In a measurement under sustained load, sharing took 20 to
  30 % longer than copying for a string of 8 characters. It was faster for 64 characters with 4 and
  10 handlers, but not with 2. The type of an argument does not tell its size, so the framework
  could not choose the faster way at compile time.
- **It would weaken thread safety unnoticed.** Handlers of one emission may run at the same time.
  With one shared copy, a type with unsynchronized `mutable` members would cause a data race,
  although every handler only reads.
- **It would add a second form of queue storage and its own failure path.** A failed copy costs one
  handler the emission. A failed shared copy would cost every reading handler the emission.

### Move-only types as `const T&` parameters of an `AsyncEvent`

An `AsyncEvent` could move a move-only argument into one shared object and pass each handler a
`const T&` to it. A `std::shared_ptr<const T>` parameter already provides this, with one conversion
at the call site at most, and without any change to the framework.

The built-in form would also protect less. `const std::unique_ptr<X>&` gives a handler a writable
`X`, and handlers of one emission may run at the same time. `std::shared_ptr<const X>` gives a
read-only `X`. The built-in form further needs a `T&&` parameter on the emission that differs from
the event's signature, a second form of queue storage, and its own failure path.

### A public exception type that carries the handlers' locations

A hook could read the locations from such a type, and group failures without parsing text. The
gain is small, because the message already names the locations, and a hook that logs needs nothing
more. No caller of the framework ever sees the type, because only the hook receives it. The hook
must still handle other types, such as an original exception when memory is too short for the
wrapper. Copying an exception must not throw, so the type would need shared storage for its
locations. That is one more public class and one more allocation per report.

### One shared object per task to count its copies

Each task would hold a `shared_ptr` to a small object of its own, whose destructor checks whether
the task has started. The reference count would count the copies, and successive tasks would
share no state. It costs one allocation per posted task, where the counters in the connection
cost about 1.5 ns.

### Post the tasks while the event's list is locked

The list's lock would then be held for every wake-up that a post causes, microseconds each. Other
emissions, `subscribe()`, `numHandlers()` and pool threads that use the same event would wait for
it. An executor that blocks while its queue is full, or that uses the event itself, would deadlock
with them.

### Let a worker spin before it sleeps

A worker that spins after its last task catches the next post without a wake-up. In the
measurements, this saved an emission about 2 µs on Windows and 7 µs on Linux, but only when the next
one came within the spin budget. A worker spins whenever it runs out of work, so it spends CPU
time at any emission rate: on Linux at 100 emissions per second, 1.2–4.6 % of one core against
0.9–1.4 % without spinning.

### Wait at exit until every running handler has returned

A handler that never returns would then keep the process from exiting. A hang is worse than a
handler cut off, so the shared pool waits 2 s at most, and reports the handlers it cuts off.

### A lockless queue per subscription

A lockless queue avoids a lock under contention, but this queue sees almost none. Emissions already
take turns at the event's lock, and a task takes the queue's lock once per batch. So a lockless
queue has little to gain here.

It also has costs. An unbounded lockless queue typically allocates one node per emission. A bounded
one reserves its capacity for every subscription, and a full queue brings the problem of *Bounded
queues*. With a lock, the queue and the flag that admits one task change together. Without a lock,
they change separately, so an emission and a finishing task need a subtle protocol to keep an
emission from waiting without a task. The framework keeps the lock, because the small gain does not
pay for these costs.

### A lock of the framework's own for the connection of an `AsyncEvent`

`std::recursive_mutex` takes 11–15 ns for a lock and unlock, measured on Linux with GCC and on
Windows with MSVC. A lock of the framework's own would save at most 1.5 ns per call of a queued
emission. That does not pay for a lock the framework would have to get right and maintain on every
platform.

### Deferred deletion of receivers, for tracked handlers of synchronous events

A synchronous event rejects tracked handlers because the last owner could let go inside the
emission. A receiver whose deleter posts its destruction to an executor removes that reason, as
Qt's `deleteLater()` does, and a base class would need no early unsubscribe. The framework does not
provide this, for three reasons:

- **Destruction becomes non-deterministic.** A receiver holds its resources for an unknown time
  after its last owner has let go.
- **The waiting `reset()` stays necessary** for a receiver that lives on, so rules 2 and 3 of
  [Avoid deadlocks](../how-to/avoid-deadlocks.md) remain.
- **It adds a mechanism for a rare case:** a base class whose synchronous handler runs on another
  thread and reaches its derived class.

### A timed mutex to report long waits

A timed mutex would avoid the polling for an `AsyncEvent`. On MSVC, a lock and unlock of
`std::recursive_timed_mutex` take 33 ns against 14 ns for `std::recursive_mutex`, and the mutex
needs 96 bytes against 48. Every call of an asynchronous handler would pay for a diagnostic that
should never fire. The wait for the emissions of an `Event` has no mutex to time: it waits for
counters, and blocking on them would make every emission notify the waiter.

### Handlers as a class hierarchy

Each kind of handler would derive from one base class with a virtual call operator. But any handler
converts to the base class, so a member handler bound to a plain pointer could reach an `AsyncEvent`
as a plain one, past the compile-time check.

### Track every receiver through a `weak_ptr`, instead of a `Subscription`

Every handler bound to an object would hold a `weak_ptr` to it and skip the call once the object
is gone. This cannot unsubscribe a receiver that is still alive: an emission queued before it
unsubscribes still reaches it. It also forces every receiver into shared ownership, even for
synchronous events, where tracking could destroy the receiver on the emitting thread, inside the
emission.

### Reset subscriptions to asynchronous events before destruction, instead of tracking

Every class deriving from a receiver would have to reset the subscriptions of its base classes
first, or every receiver would have to control its destruction through a factory. The first puts
the burden on whoever derives; the second does not protect a class whose author did not foresee
derivation. Tracking makes both unnecessary: the framework stops calling a tracked handler once the
last owner has released its object, and it keeps the object alive during a call. Synchronous events
cannot track their receivers, so a handler that needs it still carries this burden.

### A receiver contract with `+=` / `-=`

C# removes a handler with `-=`, by comparing delegates. Here, receivers would offer a method that
unsubscribes them, and store their subscriptions where `+=` and `-=` can find them. The framework
rejects this contract for three reasons:

- **It cannot remove every handler.** In C++, a lambda cannot be compared, so `-=` could never remove
  it. Boost.Signals2 and sigslot hand out an object instead, and so does this framework. It works the
  same way for every callable.
- **It is not enough for asynchronous events.** `-=` only removes a handler from the event's list, so
  emissions already queued would still call it.
- **It does not make destruction safe.** Called from the receiver's own destructor chain, the method
  runs too late if a derived part is already gone. Called from outside, it relies on the code that
  destroys the object to remember the call.

### Unsubscribe without waiting for a running handler

`reset()` would only clear the flag, as in most event systems compared above. The deadlocks that a
waiting `reset()` can cause would disappear. But a handler could still run on another thread after
`reset()` returns. Before the receiver is destroyed, something else would then have to make sure
that this call has ended: shared ownership of every receiver whose handler can run on another
thread, or a protocol of each receiver's own. If either one is wrong, a handler calls into a
destroyed object. That failure is silent and intermittent, and only a sanitizer finds it.

The framework therefore lets `reset()` wait for a running call, and accepts the risk of a deadlock.
A deadlock is visible, and `reset()` reports it after 10 s with the place where the handler was
subscribed. .NET's `CancellationTokenRegistration.Dispose()` also waits for a running handler.

All other deadlocks come from synchronous emission and from a pool with limited threads. Rules 2 and
3 of [Avoid deadlocks](../how-to/avoid-deadlocks.md) are those of `std::thread::join()`, which C++
programmers know well: do not wait while holding a lock that the awaited code takes, and do not wait
for code that waits for you.

A second `reset()` that does not wait, like .NET's `Unregister()`, is not needed. A receiver that
must unsubscribe under a lock moves the subscription out and resets it after unlocking (rule 2 of
[Avoid deadlocks](../how-to/avoid-deadlocks.md)).

### A lock around each call of a synchronous handler

Each call would hold a recursive mutex of its connection, as a call of an `AsyncEvent` handler
does. A handler would never run concurrently with itself, and `reset()` would take the mutex to
wait for a running call. The framework does not serialize synchronous handlers, for three reasons:

- **The handler knows what it needs.** Whether a handler copes with concurrent calls depends on its
  own code, which the framework cannot see. Concurrency may even be wanted. A handler that must not
  run concurrently with itself locks a mutex of its own, as any function called from several
  threads must. ThreadSanitizer can find a handler that misses its lock.
- **Serialization adds deadlocks that a receiver cannot avoid.** Unsubscribing waits only in
  `reset()`, and each receiver can keep the rules that prevent its deadlocks on its own.
  Serialization would wait in every emission. Its deadlocks, listed below, arise from the way
  several handlers and threads interact. Case 2 needs nothing but an ordinary pattern: two handlers
  of one event that each react to a state by emitting the next state.
- **The lock costs about 10 ns per handler.** On Linux, each handler took 11.5 ns with the
  lock and 1.8 ns without it, measured on 2026-11-18. In glibc, the lock and unlock are two atomic
  read-modify-writes, which take 7.8 ns of the 11.5 ns. Four threads that emit one event with a
  1 µs handler took 7.3 µs with the lock, against 1.1 µs without it, because the handler ran on one
  thread at a time.

These are the deadlocks. The *serialization lock* is the lock that a handler would hold during its
call, and *U* is a lock that the application takes.

| Case | Deadlock |
| --- | --- |
| 1 | Thread 1 runs H1 of event E1, and H1 emits E2. Thread 2 runs H2 of E2, and H2 emits E1. Each nested emission needs the serialization lock of the handler that the other thread runs. |
| 2 | Handlers A and B of one event both emit the event again. Thread 1 runs A and emits; it needs B's serialization lock. Thread 2 has passed A in its own emission, runs B and emits; it needs A's serialization lock. |
| 3 | A handler waits for another thread, for example for a result, and that thread emits the same event to the same handler. |
| 4 | Thread 1 holds U and emits. Thread 2 runs a handler of the event, and the handler waits for U. |

A handler that locks its own mutex must release it before it emits a synchronous event (rule 1 of
[Avoid deadlocks](../how-to/avoid-deadlocks.md)). Otherwise two such handlers rebuild case 2 with
their own locks.

### Other placements of the serialization lock

A lock per emission removes case 2 of
[a lock around each call](#a-lock-around-each-call-of-a-synchronous-handler), but widens the other
cases to every handler of the event. A choice per subscription keeps all cases between the serialized
handlers, and adds a second path through every emission.

### Concurrent calls of an `AsyncEvent` handler, on request

A subscription to an `AsyncEvent` could opt out of serialization. Its handler would lose the order of
the emissions (17). Each emission would post a task of its own instead of joining the queue, so the
batching of sustained emissions would be lost. And a slow handler could occupy every pool thread at
once, which makes the
[pool exhaustion](../how-to/avoid-deadlocks.md#asyncevent-keep-the-thread-pool-free) more likely.

### Protect the list through the registration, as RCU does

An emission would read the list without the event's lock and without a shared reference, protected
by its registration alone. That would save the event's lock and the shared reference to the list:
about 20 of the 33 ns that VTune measured for an emission to one handler on Windows. It was
rejected for its cost:

- A writer must not wait for the emissions, since a handler may subscribe. A replaced list must
  therefore be freed later, once the registrations have drained: a mechanism of its own.
- Every subscribe must copy the list, since an emission may read it at any time.
- Emissions would no longer remove unsubscribed handlers. A handler, and what it captures, would
  then live until the next subscribe.
- `AsyncEvent` queues under the list's lock and must keep it, so the list would need two variants.
- A `Delegate` call that registers before it reads the handler, to save the reference count, would
  need the same deferred freeing, because its tracker lives in the connection it protects.

### Defer a recursive emission

The outermost emission of a thread would queue a recursive emission of the same `Event`, and
deliver it after it has called all its handlers. The calls would become `A(1) B(1) A(2) B(2)`, and
requirement 6 would hold for recursive emissions too. The framework keeps a recursive emission
synchronous and accepts the broken order, because the deferral costs more than it fixes:

- **The arguments would have to be copied.** The deferred emission outlives the handler that made
  it, so it cannot refer to that handler's objects. An `Event` passes `T&` and `const T&` arguments
  without a copy, also for types that cannot be copied. Such an `Event` would have to reject these
  types at compile time, copy expensive objects, or leave its recursive emissions undeferred. Even
  a deferral restricted to values and `const T&` would not treat every `const T&` alike.
- **The `Event` could be gone before its deferred emission is delivered.** A handler, or another
  thread, may destroy the object that owns the `Event` in the meantime. The subscriptions would
  then have to live in shared state, at the cost of an allocation per `Event` and an indirection on
  every emission. The alternative is a destructor that removes the `Event`'s entries from the
  queues of other threads; these queues are thread-local and would then need a lock.
- **The deferred emission would reach other handlers.** It reaches the handlers subscribed when it
  is delivered, not those subscribed when it was emitted. A handler that subscribes or
  unsubscribes in between sees the difference.
- **The nested call would return before its handlers have run.** Code that emits and then relies
  on what the handlers did would see stale results, and no compiler error points to it.
- **Exceptions would reach a different caller.** The handler that emits would no longer see the
  exceptions of its nested emission. They would go to the exception hook, and the outermost emission
  would rethrow the last one, although it comes from another emission.
- **Emissions could be lost.** When two handlers of an `Event` both re-emit on every call, each
  delivered emission queues two. The queue would need a bound, and an emission beyond it would be
  dropped.
- **The rules would differ by case.** Only a recursive emission of the same `Event` would be
  deferred; a handler that emits another event would still run it at once. A `Delegate` call
  could not be deferred, because it returns a value.

## References

- `include/rose-events/detail/EventHandler.h` — the handlers `subscribe()` makes, and their checks
- `include/rose-events/Event.h` — `Subscription`, `Delegate`, `Event`, the exception hook
- `include/rose-events/AsyncEvent.h` — `AsyncEvent` and its per-subscription queue
- `src/EventState.cpp` — the process-wide state and the shared thread pool
- `tests/` — the unit tests
- `tests/testEventsCompileChecks.cpp` — constructs the compiler must reject or accept
- `benchmarks/benchEvents.cpp` — cost of subscribing, emitting and calling
- [Asynchronous Multicast Delegates in C++](https://github.com/endurodave/AsyncMulticastDelegate#new-repository)
  — together with C# events, the starting point of the framework.

Sources of the comparison:

- Boost.Signals2:
  [thread safety](https://www.boost.org/doc/libs/release/doc/html/signals2/thread-safety.html),
  [`signal::operator()`](https://www.boost.org/doc/libs/release/doc/html/boost/signals2/signal.html)
- sigslot: [README](https://github.com/palacaze/sigslot),
  [`signal.hpp`](https://github.com/palacaze/sigslot/blob/master/include/sigslot/signal.hpp)
- libsigc++:
  [gtkmm, multi-threaded programs](https://gnome.pages.gitlab.gnome.org/gtkmm-documentation/chapter-multi-threaded-programs.html)
- eventpp: [README](https://github.com/wqking/eventpp),
  [CallbackList](https://github.com/wqking/eventpp/blob/master/doc/callbacklist.md),
  [EventQueue](https://github.com/wqking/eventpp/blob/master/doc/eventqueue.md),
  [`callbacklist.h`](https://github.com/wqking/eventpp/blob/master/include/eventpp/callbacklist.h)
- Qt: [`QObject`](https://doc.qt.io/qt-6/qobject.html),
  [threads and QObjects](https://doc.qt.io/qt-6/threads-qobject.html),
  [exception safety](https://doc.qt.io/qt-6/exceptionsafety.html)
- RxCpp: [README](https://github.com/ReactiveX/RxCpp),
  [`rx-observe_on.hpp`](https://github.com/ReactiveX/RxCpp/blob/main/Rx/v2/src/rxcpp/operators/rx-observe_on.hpp),
  [`rx-observer.hpp`](https://github.com/ReactiveX/RxCpp/blob/main/Rx/v2/src/rxcpp/rx-observer.hpp)
- C# events: Eric Lippert,
  [Events and Races](https://learn.microsoft.com/en-us/archive/blogs/ericlippert/events-and-races)

The rows on compile-time and run-time errors rest on the main signal headers of each system. They
do not claim that no check exists elsewhere in its source.

For .NET, the source code of `CancellationTokenRegistration.cs` was read, at the latest commit on
2026-10-29.
