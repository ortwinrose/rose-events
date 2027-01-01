# Architecture

This page explains how rose-events keeps its [guarantees](guarantees.md): which objects take part in
a subscription, what an emission does, and why unsubscribing can wait without slowing down the
emissions. It describes the mechanism only as far as it explains the behaviour you observe. Why the
library exists, and how it compares with other event systems, is the topic of the
[design record](../adr/0002-custom-event-system.md).

## The building blocks

An event calls *handlers*: any callables that are subscribed to it. Each `Subscription` keeps one
handler subscribed. Events and subscriptions can stand on their own, for example as local variables
in `main()`. In an object-oriented design, they are usually members of two objects: the *emitter*
owns the event, the *receiver* owns the subscription, and the handler is often a member function of
the receiver. An *emission* is a call to an event, which triggers a call to each handler attached to
the event.

| Type | Role |
| --- | --- |
| `Delegate<R(Args...)>` | One handler at a time; calls it on the caller's thread, and returns its result |
| `Event<void(Args...)>` | Any number of handlers; calls them on the caller's thread |
| `AsyncEvent<void(Args...)>` | Any number of handlers; runs each one, one call at a time, on the shared thread pool or on the executor specified in a subscription |
| `Subscription` | Keeps one handler subscribed to one event |

`Event` and `AsyncEvent` are intentionally unrelated types, so that neither can be passed where the
other is expected: the two make different promises to their handlers.

## A subscription is three objects

A handler is attached to an event (any of the three types) through its `Subscription`. Either of the
two may be destroyed first, so neither may point at the other. Both point at a third object, the
*connection*:

```mermaid
%%{init: {"fontSize": 12, "themeVariables": {"fontSize": "12px"}}}%%
flowchart LR
    E["`**Event**
      list of connections`"]
    C["`**Connection**
      handler, connected flag`"]
    R["`**Subscription**`"]
    E -- owns --> C
    R -. refers to .-> C
```

The connection holds the handler and a flag that tells whether it is still connected. The event
owns its connections through `shared_ptr`s, and so does every emission that is working with one. The
`Subscription` refers to its connection through a `weak_ptr`, without owning it.

This shape explains two things you observe:

- **Either side may go first.** If the `Subscription` goes, it marks the connection disconnected,
  and the event drops it later. If the event goes, the connection goes too, as soon as no emission
  uses it any more. The `Subscription` then finds nothing left to reset, and
  `Subscription::connected()` returns `false`.
- **A handler may outlive its `Subscription`.** It is destroyed only when the event has dropped the
  connection and the last emission using it has ended. If a lambda holds a `shared_ptr`, the object
  it points to stays alive until then.

## A synchronous emission

This is what happens when a synchronous event is emitted:

```mermaid
%%{init: {"look": "classic", "fontSize": 12, "themeVariables": {"fontSize": "12px"},
         "sequence": {"width": 90, "height": 35, "actorMargin": 40}}}%%
sequenceDiagram
    participant EM as Emitter
    participant EV as Event
    participant H as Handlers
    EM->>EV: tempChanged(21.5)
    Note over EV: share the list, under the lock
    Note over EV: register the emission
    loop each connection in the list
        EV->>H: if still connected: handler(21.5)
    end
    Note over EV: deregister the emission
    EV-->>EM: returns
```

The event's lock protects its list of connections only while an emission takes a reference to it.
The handlers then run without any lock of the library. So a handler may subscribe, unsubscribe and
emit again, and several threads may emit the same event at the same time without waiting for each
other.

The list a running emission holds never changes. A subscription made meanwhile goes into a new list,
which the next emission sees (copy-on-write). When no emission holds the list, the event changes it
in place (for performance reasons), which is the common case. Each connection's flag is checked
right before its handler is called: a handler that has been unsubscribed since the emission started
is skipped.

An emission registers itself with the event while it calls the handlers. Registering costs two
atomic operations per emission, whatever the number of handlers. The registration is what lets
`reset()` wait for the emission, without a lock around the handler calls.

## An asynchronous emission

An `AsyncEvent` gives each subscription a queue of its own. An emission only queues the arguments,
posts tasks and returns. The handlers run later, by default on the shared thread pool, or on the
executor of the subscription:

```mermaid
%%{init: {"look": "classic", "fontSize": 12, "themeVariables": {"fontSize": "12px"},
         "sequence": {"width": 80, "height": 35, "actorMargin": 25, "diagramMarginX": 10}}}%%
sequenceDiagram
    participant EM as Emitter
    participant EV as AsyncEvent
    participant Q as Queues
    participant T as Thread pool
    participant H as Handlers
    EM->>EV: tempChanged(21.5)
    loop each connection
        EV->>Q: queue a copy
    end
    EV->>T: post a task for each queue that was idle
    EV-->>EM: returns
    Note over T: each task runs later
    T->>Q: take all queued emissions
    loop each emission taken
        T->>H: handler(21.5),<br/>if still connected
    end
```

The next figure shows two emissions, e1 and e2, to two handlers A and B, of which B is slow. A
synchronous `Event` calls the handlers one after the other on the emitter's thread. An `AsyncEvent`
returns at once, and the handlers run in parallel:

```mermaid
%%{init: {"themeVariables": {"titleColor": "currentColor", "taskTextOutsideColor": "currentColor"},
         "gantt": {"useWidth": 800, "leftPadding": 135, "topPadding": 20, "barHeight": 24,
                   "fontSize": 13, "sectionFontSize": 13}}}%%
gantt
    dateFormat x
    axisFormat ·
    section Event<br/>emitter thread
    A(e1) : 0, 20
    B(e1), slow : 20, 80
    A(e2) : 80, 100
    B(e2) : 100, 120
    section AsyncEvent<br/>emitter thread
    e1 : 0, 3
    e2 : 3, 6
    section AsyncEvent<br/>pool thread 1
    A(e1) : 6, 26
    A(e2) : 26, 46
    section AsyncEvent<br/>pool thread 2
    B(e1), slow : 6, 66
    B(e2) : 66, 86
```

This design yields the behaviour of an `AsyncEvent`:

- **A slow handler delays only itself.** Each queue runs independently of the others.
- **A handler never runs concurrently with itself.** A subscription has at most one task posted or
  running at a time. That task takes all emissions queued so far, runs them in order, and posts
  itself again if more have arrived meanwhile, so that other handlers get their turn on the thread.
- **All handlers see the same order of emissions.** The event puts the copies into the queues under
  its lock, so concurrent emissions from several threads reach every queue in the same order.
- **Queued emissions survive the event.** The queues belong to the connections, so destroying the
  event loses none of them.
- **A slow copy or a slow executor delays only its own emitter.** The copies are made, and the tasks
  posted, outside the event's lock, so other threads may emit, subscribe and unsubscribe meanwhile.

## How unsubscribing waits

`reset()` first marks the connection disconnected. From then on, no new call of the handler starts.
Then it waits for the calls that have already started. How it waits differs by the kind of event.

### `Event` and `Delegate`

`reset()` waits until every emission that was in progress when it marked the connection has ended.
The registration of the emissions tells it which ones these are. An emission and a `reset()` each
first write, then read what the other one writes:

| Emission | `reset()` |
| --- | --- |
| writes: "an emission is in progress" | writes: "disconnected" |
| reads: "still connected?" | reads: "any emission in progress?" |

All four operations are sequentially consistent, so at least one side sees the other's write. Either
the emission sees "disconnected" and skips the handler, or `reset()` sees the emission and waits for
it to end. A steady stream of new emissions cannot keep `reset()` waiting forever: the emissions
register on one of two counters, and `reset()` switches new emissions to the other counter before it
waits for the first to drain.

This design makes every emission cheap. Where a lock would be taken for each handler call, an
emission registers only once, with one atomic increment and one decrement. And since no lock is held
while the handlers run, threads that emit the same event concurrently do not wait for each other.
The price is paid by `reset()`: for an `Event` subscription, it also waits for emissions that do not
call its handler. A `Delegate` has one handler, so its `reset()` waits for calls of that handler
only.

Each thread knows whether it is inside a handler. A `reset()` of an `Event` or `Delegate`
subscription inside a handler therefore does not wait, which avoids the deadlock described in
[Avoid deadlocks](../how-to/avoid-deadlocks.md#destroy-outside-handlers). The `Subscription`
then keeps its connection, so that its next `reset()` outside any handler waits for the calls
still running.

### `AsyncEvent` { #unsubscribe-async-event }

Each call of the handler holds a mutex of the connection, and `reset()` takes the same mutex. So it
waits for a running call of its own handler only, even when called inside another handler. The mutex
is recursive, so that a handler may unsubscribe itself.

### While `reset()` waits

`reset()` polls instead of blocking on a condition variable, so that no emission has to notify it. A
`reset()` that has to wait may therefore return up to about 1 ms after the call has ended. Polling
also lets it tell the exception hook once it has waited for 10 seconds by default (pinpointing
possible problems in the code). It keeps waiting afterwards, so as not to violate the promise that
no call reaches a destroyed receiver.

`reset()` never throws, because it typically runs in a destructor. If a lock fails while it waits,
it terminates the program: it could no longer promise that the handler has ended.

## Tracking the receivers of an `AsyncEvent`

If you pass the receiver to `subscribe()`, the handler of an `AsyncEvent` holds a `weak_ptr` to it,
and locks it for each call. Once the last owner has released the object, the lock fails, and no call
starts. While a call runs, it holds a `shared_ptr`, so the object stays alive. If the last owner
lets go meanwhile, the object is destroyed on the handler's thread, after the call, outside any
handler. Its destructor's resets then wait for the calls of its handlers, as everywhere else.

The last owner releases the object **before** its destruction starts. So no handler ever sees an
object whose derived part is already destroyed, and a base class may subscribe handlers that call
into its derived classes.

`Event` and `Delegate` reject tracking, because their handlers run on the emitter's thread. If the
other owners of the receiver let go during a call, the emission would hold the last `shared_ptr`,
and would destroy the receiver right after the call. This is dangerous if the receiver owns the
emitter, as a room owns its thermometer. The emitter is then destroyed too, in the middle of its own
code:

- When the emission returns, the emitter's code goes on with a destroyed object.
- If the emitter emits on a thread of its own, its destructor runs on this very thread. Joining the
  thread there would mean waiting for itself.

## The shared thread pool

The pool lets an `AsyncEvent` run its handlers without a thread or an event loop of the program's
own. It has as many threads as the hardware runs concurrently, but at most four unless you [change
the limit](../how-to/custom-executor.md#size-the-shared-thread-pool). Different handlers run in
parallel on these threads.

Waking a sleeping thread is the largest cost of an asynchronous emission: it takes microseconds. The
emitter therefore usually wakes only one thread, however many handlers it reaches. A thread that
takes a task while more are queued wakes the next one, so the threads wake each other in a chain
(the schedulers of Go and Tokio work the same way). If events are emitted frequently, the threads
stay awake, and each task runs all emissions queued for its handler meanwhile. This gives a high
throughput (see [Performance](performance.md)).

At exit, the pool stops while the static objects are being destroyed, and helps to
[find the handlers still busy](../how-to/handle-failures.md#busy-at-exit). It is stopped, but never
destroyed, because a static object that is destroyed later may still use it: its destructor may
safely emit an `AsyncEvent`, or subscribe to one. The handlers on the pool are then no longer
called.
