# The guarantees

This page states what rose-events promises, and why each promise matters. What it asks of your
program in return is listed in [The rules](../rules.md). How the library keeps these promises is the
topic of [Architecture](design.md).

## Unsubscribing is final

Once `reset()` or the destructor of a `Subscription` has returned, the handler is not running, and
it is never called again. This includes the emissions of an `AsyncEvent` that were queued before.

The promise matters because receivers come and go while a program runs: a window closes, a client
disconnects, a device is unplugged. When a receiver goes, its destructor runs and its memory is
freed. Meanwhile, another thread may still be calling its handler. In most event libraries,
unsubscribing only removes the handler from a list. A call that has already started continues, and
may reach the receiver after it has been destroyed. The program then crashes far from the cause, or
corrupts memory unnoticed. Here, a receiver may be destroyed as soon as it has unsubscribed, without
any protocol of its own.

The promise has two exceptions, both inside a handler:

- **A handler that unsubscribes itself completes its current call.**
- **Inside any handler, a `reset()` of an `Event` or `Delegate` subscription does not wait** for
  calls on other threads. It only stops new calls. Waiting there could deadlock, as
  [Avoid deadlocks](../how-to/avoid-deadlocks.md#destroy-outside-handlers) explains. The next
  `reset()` outside any handler, such as the receiver's destruction, waits for these calls.

The price of the promise is that `reset()` may block until the calls in progress have ended. That
wait is why your program must hold no lock while it unsubscribes.

## No call reaches a destroyed receiver

- **The event and its receivers may be destroyed in any order.** A `Subscription` may outlive its
  event; it then has nothing left to unsubscribe.
- **For an `Event` or a `Delegate`, the receiver's `Subscription` members protect it.** Unsubscribing
  waits for the calls in progress. It must happen
  [early enough](../how-to/class-hierarchies.md#synchronous-events-the-order-of-destruction), before
  the destruction of the receiver reaches anything that a handler uses.
- **An `AsyncEvent` tracks a receiver that subscribes with `subscribe(this, …)`, a `shared_ptr` or
  a `weak_ptr`.** Its handler is not called once the last owner has released it, and the receiver
  is not destroyed while its handler runs. This holds in class hierarchies too: a derived class need
  not know which events its base classes handle.

### Releasing a tracked receiver

A running call of an `AsyncEvent` holds a `shared_ptr` to its receiver. If you release your own
`shared_ptr` meanwhile, this does not wait for the call. The receiver is destroyed once the call has
ended, on the thread of the handler. This has two consequences:

- **Reset the `Subscription` first if you then destroy an object that the handler uses** but the
  receiver does not own. `reset()` waits for the running call, and no other call follows.
- **The destructor of the receiver must not depend on the thread it runs on.** Even after `reset()`, it
  may run on the thread of the handler, because the call releases its `shared_ptr` last. If a receiver
  must be destroyed on a certain thread, such as a UI thread,
  [run its handlers there as well](../how-to/custom-executor.md#give-a-subscription-an-executor), and
  release it only there.

## A failing handler does not cut off the others

Every handler of an emission is called, even if an earlier one throws. A failure thus stays within
the handler that caused it.

> Rem.: In most event libraries, the first exception ends the emission, and the handlers after it,
> which typically belong to other components, miss the event. Developers see a component that suddenly
> stops reacting to events, while the cause lies in unrelated code.

Each exception reaches the exception hook, the caller, or both, and a report names where the
failing handler subscribed. [Make failures visible](../how-to/handle-failures.md) shows the details.
No failure goes unnoticed, and none silently breaks the program.

## Each handler receives the emissions in order

**An `Event` calls its handlers in the order they subscribed**, on the emitter's thread. Each
handler receives the emissions of one thread in the order they were emitted.

> Rem.: One case breaks the order of an `Event`, as in every library that calls its handlers
> synchronously: a handler that emits its own event again (recursive emission of an event, a rare
> occurrence in practice). The nested emission runs to its end before the outer one reaches the
> handlers behind it. With handlers A and B, and A emitting 2 while it handles 1, the calls are
> `A(1) A(2) B(2) B(1)`.

**An `AsyncEvent` passes all emissions to its handlers in one common order**, even when several
threads emit the event concurrently. Each handler receives them in that order, one at a time.
Multiple handlers of one emission run in no defined order, possibly concurrently. A handler that
emits its own event again does not break the order.

## A handler runs concurrently with itself only when you let it

A handler of an `AsyncEvent` runs one call at a time, so it needs no lock for its own state,
which keeps its code simple.

A handler of an `Event` or a `Delegate` instead runs on the thread that emits. When several threads
emit, the handler may run on all of them at once, like any function called from several threads. It
must then protect its own state.

## The event object is robust

An event may be destroyed or moved even while one of its handlers runs, as long as no other thread
uses the event (cf. next section). The emissions in progress still reach their handlers:

- **A handler may destroy its event, or the object that owns the event.** The emission still calls
  the remaining handlers, and a `Delegate` call still returns the handler's result.
- **An event may be moved**, for instance when a `std::vector` that holds it grows. Its
  subscriptions move with it, and every `Subscription` works as before. The moved-from event has no
  handlers and may be used again.
- **Each queued emission of an `AsyncEvent` reaches its handler**, even after the event has been
  destroyed.

If a handler may destroy or move the object that owns the event, the code of this object must not use
its members after the emission.

## Sharing an event between threads

Several threads may emit an event, subscribe to it and unsubscribe from it at the same time. But
destroy or move it only while no other thread uses it, that is, calls one of its functions.
Resetting a `Subscription` is no such use, nor is running a handler of an `AsyncEvent`.

How do you know that no other thread uses the event? The event cannot tell you. Your program must
ensure it. What you have to do depends on whose threads use the event:

- **Only one thread:** you need not do anything.
- **Threads that the emitter owns**, such as a reader thread: the emitter must stop and join them
  before its event is destroyed. The simplest way is to join them in its destructor, as the
  `Thermometer` of the
  [tutorial](../tutorial.md#switch-and-destroy-receivers-while-other-threads-emit) does. The
  function of the thread must react to a stop request. If such a thread emits an `Event`, no handler
  may destroy the emitter: the handler runs on this very thread, which cannot wait for itself. Use
  an `AsyncEvent` then.
- **Threads of other objects:** each of them must hold a `shared_ptr` to the emitter while it uses
  the event, for example by locking a `weak_ptr`. The last `shared_ptr` to go then destroys the
  emitter, when no other thread can use the event any more.

Do not move an emitter whose event several threads use. In a `std::vector`, for example, store a
pointer to it, because the vector moves its elements when it grows.

To find a mistake, build your tests with ThreadSanitizer (`-fsanitize=thread`, GCC and Clang) and let
them destroy the emitter while the other threads are still busy. It reports a destruction that
overlaps a use on another thread, but only if this happens during the test. It may miss a move.

Use one `Subscription` object from one thread at a time, like any other member. Different
`Subscription` objects may be used concurrently. A handler that runs on several threads at once may
still reset its own `Subscription` on each of them.

## Several binaries in one program

If more than one binary of your program uses rose-events, such as the program itself and a plug-in,
you must link rose-events as a shared library (`BUILD_SHARED_LIBS=ON`).

Linked statically, each binary gets its own copy of the exception hook, the thread pool, and the
record of which thread is inside a handler. A handler that resets its own subscription can then
deadlock: if the code of another binary emits the event, `reset()` does not notice that it is called
inside a handler, and waits for itself.

## Plug-ins

rose-events destroys the [connection](design.md#a-subscription-is-three-objects) object containing
the handler some time **after** the `reset()`, for example at the event's next emission. The code that
destroys it comes from a template, so it is compiled into the plug-in that subscribed the handler.
The same holds for an event that the plug-in created. If the plug-in has been unloaded by then, the
program crashes when it tries to run this code.

**Never unload a plug-in that created an event or subscribed to one**. If you cannot rule out that it
gets unloaded, pin it, so that unloading leaves it in place: on Linux, open it with `RTLD_NODELETE`
or link it with `-Wl,-z,nodelete`; on Windows, pin it with `GetModuleHandleExW()` and
`GET_MODULE_HANDLE_EX_FLAG_PIN`.
