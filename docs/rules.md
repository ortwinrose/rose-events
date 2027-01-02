# The rules

rose-events prevents most mistakes with events itself, or rejects them when you compile. This page
shows what it takes off your hands, and which rules remain.

## What you need not think about any more

With other event libraries, such as Boost.Signals2 and sigslot, these tasks are yours:

| Task | Other libraries | rose-events |
| --- | --- | --- |
| Wait for running handler calls before you destroy a receiver, or switch it to another event | your own code in every receiver | `reset()` or the destructor of the `Subscription` waits |
| Keep the receiver of a synchronous event alive during a call | a `shared_ptr` must own it | any kind of ownership will do |
| Call the other handlers although one throws | a `try` and `catch` in every handler | built in |

**An `AsyncEvent` makes three more tasks unnecessary:**

- Release your locks before you emit
  (with [rare exceptions](how-to/avoid-deadlocks.md#emit-async-under-lock)).
- Protect the state of a handler with a lock, if only this handler uses it.
- Keep a handler from destroying its emitter.

## Rules for every event

Unsubscribing waits for running calls. Two rules keep this wait from becoming a deadlock:

- **Hold no lock while you unsubscribe or destroy a receiver.** A handler may need that lock
  ([Avoid deadlocks](how-to/avoid-deadlocks.md)).
- **Do not wait inside a handler for another thread** ([with two
  exceptions](how-to/avoid-deadlocks.md#rule-3-do-not-wait-inside-a-handler)). That thread may
  itself be waiting for your handler.

## Rules for `Event` and `Delegate`

These rules apply to the synchronous events of other libraries as well:

- **Hold no lock while you emit.** A handler may need that lock.
- **Do not destroy a receiver inside a handler**, of whatever kind, if its own handler may run on
  another thread. Do not replace its `Subscription` there either. Only reset the `Subscription`, and
  do the rest after the handler has returned.
- **Unsubscribe a receiver before its destruction starts.** The safest way is a factory whose deleter
  does it ([Receivers in class hierarchies](how-to/class-hierarchies.md)). Without one, declare the
  class `final`, and make the `Subscription` its last member.
- **Protect the state of a handler** if several threads emit.

## Rules for `AsyncEvent`

- **Hand the receiver to `subscribe()`**, and never capture it in a lambda: the event cannot track
  what a lambda captures.
- **Reset the `Subscription` before you destroy an object that the handler uses**, unless the receiver
  owns that object. Releasing the receiver's `shared_ptr` does not wait for a running handler
  ([Releasing a tracked receiver](explanation/guarantees.md#releasing-a-tracked-receiver)).
- **Unsubscribe before `main()` returns**, also a static receiver. Otherwise, its handler may use
  static objects that the exit has already destroyed
  ([find the handlers still busy](how-to/handle-failures.md#busy-at-exit)).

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
