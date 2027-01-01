# Avoid deadlocks

This guide gives the three rules that keep your events free of deadlocks, and shows how to follow
each of them.

## The three rules

1. **Hold no lock while you emit a (synchronous) `Event` or call a `Delegate`.** Emitting an
   `AsyncEvent` under a lock is fine ([with rare exceptions](#emit-async-under-lock)).
2. **Hold no lock while you unsubscribe from any event** (reset a `Subscription` or destroy a
   receiver).
3. **Do not wait inside a handler for another thread.**

A deadlock is a cycle of threads, each waiting for the next. Besides the locks your program takes,
the framework adds one kind of wait: `reset()` waits for the calls in progress. The rules above keep
it, and the call of a synchronous handler, from closing a cycle.

> Rem.: Unsubscribing waits to avoid a use-after-free of the receiver, see
> [The guarantees](../explanation/guarantees.md).

## Rule 1: emit after the unlock

Release the lock before you emit (see e.g. method `setState()` below):

```cpp
--8<-- "examples/guide/avoid_deadlocks.cpp:emit-unlocked"

--8<-- "examples/guide/avoid_deadlocks.cpp:emit-use"
```

Setting the state in the last line of the example above triggers the `stateChanged` event. Its
handler calls `state()`, which locks `myMutex`. If `setState()` had held the lock on emission, a
double lock would occur, which is an error for a non-recursive mutex. If multiple threads are
involved, a deadlock could occur. Releasing the lock before the emission avoids both problems.

### An `AsyncEvent` under a lock { #emit-async-under-lock }

You may emit an `AsyncEvent` under a lock: the emission only queues the arguments for its handlers.

> Rem.: There are very rare exceptions. The following must not take a lock that is held during the
> emission: the copy constructors of the arguments, the custom executors of its subscriptions, and
> the exception hook (if a copy or an executor fails).

## Rule 2: unsubscribe after the unlock

To unsubscribe under a lock, move the `Subscription` into a local variable while you hold the lock,
and reset it after the unlock (see method `stop()` below):

```cpp
--8<-- "examples/guide/avoid_deadlocks.cpp:reset-unlocked"

--8<-- "examples/guide/avoid_deadlocks.cpp:reset-use"
```

`reset()` waits for the calls of its handler on other threads. If one of them needs a lock that the
thread calling `reset()` holds, the two threads wait for each other.

The rule names **every** lock, not only those of one handler. A `reset()` of an `Event` subscription
waits for every emission of that event in progress, so any lock that any of its handlers takes can
close a cycle. The thread that destroys a receiver rarely knows all these handlers. "Hold no lock"
is the form of the rule that it can check on its own.

## Rule 3: do not wait inside a handler

A handler that joins a thread, waits on a future or a condition variable, or waits for another
emission, may wait for a thread that is itself in a `reset()`. That `reset()` may wait for the very
emission the handler runs in: the two threads wait for each other.

To avoid such a cyclic wait, leave the wait to another thread, or to the time after the
handler has returned. A short critical section under a mutex is no such wait: rules 1 and 2 keep the
thread that holds the mutex from waiting for rose-events.

There are two exceptions. A handler may destroy a receiver of an `AsyncEvent` (see
[`AsyncEvent`: inside a handler, one way only](#destroy-async-receiver)). And it may join a thread
that never waits for a handler itself, such as a worker thread that only reads from a device and
emits an `AsyncEvent`.

## Destroy a receiver inside a handler

A handler may unsubscribe from its event at any time.

Whether a handler may destroy a receiver (which unsubscribes all its events) depends on the kind
of event this receiver subscribes to. For every kind, the handler must hold no lock meanwhile
(Rule 2).

A receiver that subscribes to both an `Event` or a `Delegate` and an `AsyncEvent` follows the rule
for `Event` and `Delegate`.

### `Event` and `Delegate`: not inside a handler { #destroy-outside-handlers }

Do not destroy a receiver of an `Event` or a `Delegate` inside a handler if its own handler may run
on another thread. Let the handler only record the request, and destroy the receiver after the
handler has returned. In a program with an event loop, post the destruction to that loop, for
example with Qt's `deleteLater()`.

The reason is a possible use-after-free. Inside a handler, `reset()` cannot wait for calls on
other threads: if two threads emit the same event, and both run a handler that calls `reset()`,
each would wait forever for the other's emission to end. The receiver's handler may thus still
run on another thread, and use the receiver after its destruction.

For the same reason, do not assign a new subscription to its `Subscription` there. The `Subscription`
would forget the old handler, and a later `reset()` would not wait for its call.

The rule is easy to break by accident, because the handler may destroy the receiver indirectly. For
example, it removes an object from a list, and this object owns the receiver. The handler may take
the object out of the list at once, but must defer its destruction.

### `AsyncEvent`: inside a handler, one way only { #destroy-async-receiver }

A handler may destroy a receiver directly if the receiver subscribes to `AsyncEvent`s only.
There, `reset()` waits only for a running call of the handler it unsubscribes, not for whole
emissions as with an `Event`, so it can wait even inside another handler (see
[Architecture](../explanation/design.md#unsubscribe-async-event)).

Two handlers must not reset each other's subscriptions: if they do so at the same time, each waits
forever for the other. Let such resets go one way only, for example from an owner to the objects it
owns.

## `AsyncEvent`: keep the thread pool free

A handler of an `AsyncEvent` should not wait long, and neither should the destructor of its
receiver. The shared thread pool has only a few threads. Each wait occupies one of them until it
ends, and delays other handlers. Leave a long wait to another thread, and let that thread emit an
event when the wait is over.

> Rem.: Joining a worker thread is fine if it ends soon after it has been told to stop.

**Never wait for another queued emission.** Once every thread of the pool waits this way, no thread is
left to run the emissions they wait for, and the pool stands still. Continue the work in the handler
that receives the answer instead.

## Detecting a `reset()` that hangs { #reset-hangs }

A `reset()` hangs if a call that it waits for never ends. A `reset()` that has waited for 10 seconds
tells the [exception hook](handle-failures.md), and names where the handler it unsubscribes was
subscribed. It keeps waiting afterwards, because giving up would break the promise that the handler
never runs after `reset()`. A report therefore means a slow handler, or a deadlock.

The report works in every build, and costs an emission nothing.

If your handlers are slow by design, set a longer delay. Zero turns the report off:

```cpp
--8<-- "examples/guide/avoid_deadlocks.cpp:report-delay"
```
