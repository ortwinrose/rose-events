# The rules

rose-events prevents most mistakes with events itself, or rejects them when you compile. This page
shows what it takes off your hands, and which rules remain.

## What you need not think about any more

With other event libraries, such as Boost.Signals2 and sigslot, these tasks are yours. rose-events
does them for you:

- **Wait for running handler calls** before you destroy a receiver, or switch it to another event.
- **Own the receiver of a synchronous event with a `shared_ptr`**, only so that the library can keep
  it alive during a call.
- **Catch every exception in every handler**, so that the other handlers are still called.

**An `AsyncEvent` makes three more unnecessary:**

- Release your locks before you emit
  (with [rare exceptions](how-to/avoid-deadlocks.md#emit-async-under-lock)).
- Protect the state of a handler with a lock, if only this handler uses it.
- Keep a handler from destroying its emitter.

## What you need to remember

1. **Hold no lock while you emit a synchronous event, unsubscribe, or destroy a receiver.** A handler
   may need that lock ([Avoid deadlocks](how-to/avoid-deadlocks.md)).
2. **Do not wait inside a handler for another thread** ([with two
   exceptions](how-to/avoid-deadlocks.md#rule-3-do-not-wait-inside-a-handler)). That thread may
   itself be waiting for your handler.
3. **Do not destroy a receiver of a synchronous event inside a handler**, of whatever kind, if its own
   handler may run on another thread. Do not replace its `Subscription` there either. Only reset the
   `Subscription`, and do the rest after the handler has returned.
4. **Unsubscribe a synchronous receiver before its destruction starts.** The safest way is a factory
   whose deleter does it ([Receivers in class hierarchies](how-to/class-hierarchies.md)). Without one,
   declare the class `final`, and make the `Subscription` its last member. An `AsyncEvent` needs no such
   care, because it tracks its receiver.
5. **Hand the receiver of an `AsyncEvent` to `subscribe()`**, and never capture it in a lambda: the
   event cannot track what a lambda captures.
6. **Unsubscribe from every `AsyncEvent` before `main()` returns**, also a static receiver. Otherwise,
   its handler may use static objects that the exit has already destroyed
   ([find the handlers still busy](how-to/handle-failures.md#busy-at-exit)).
7. **Protect the state of a synchronous handler** if several threads emit.

The rules for synchronous events apply to the other libraries as well. rose-events adds only one
thing: unsubscribing needs the same care as emitting, because `reset()` waits for running calls.

## Ordinary C++ rules

These follow from the language, not from events:

- **Delete the move operations of a receiver** whose handler is bound to `this`. A move would leave
  the handler bound to the old object.
- **Move or destroy an event only while no other thread uses it**
  ([Sharing an event between threads](explanation/guarantees.md#sharing-an-event-between-threads)).
- **Keep a plug-in loaded until the program ends** if it subscribed a handler or created an event: the
  event may still hold an object from the plug-in
  ([Plug-ins](explanation/guarantees.md#plug-ins)).
- **Use the shared build** if more than one binary of the program uses rose-events, so that its
  process-wide state exists only once
  ([Several binaries in one program](explanation/guarantees.md#several-binaries-in-one-program)).
