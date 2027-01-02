# Run handlers on a thread of your choice

This guide shows how to run the handler of an `AsyncEvent` somewhere other than the shared thread
pool: on a UI thread, on a pool of your own, or on the thread of a test. It also shows how to size
the shared pool.

## Connect business logic to a UI

Let the business logic emit an `AsyncEvent`, and give each view or view-model an executor that posts
to the UI thread. The business logic then needs to know nothing about the UI, and:

- **The handler runs on the UI thread**, so it may update the window. It delays neither the business
  logic nor its other receivers.
- **The view is destroyed on the UI thread**, if only the UI thread holds and releases its `shared_ptr`.
- **No outdated value arrives.** Once the view has unsubscribed, its handler is not called again, not
  even for values that already wait in the queue of the UI thread.

The business logic works on a thread of its own:

```cpp
--8<-- "examples/guide/custom_executor.cpp:logic"
```

The executor is a function that posts a task to the UI thread. Here, `ui()` stands in for your UI
framework ([Give a subscription an executor](#give-a-subscription-an-executor) shows one for Qt):

```cpp
--8<-- "examples/guide/custom_executor.cpp:executor"
```

The view passes it to `subscribe()` after the handler. A factory creates the view, because a
`shared_ptr` must own it before it subscribes:

```cpp
--8<-- "examples/guide/custom_executor.cpp:view"
```

The UI thread creates the view, runs its event loop, and closes the view:

```cpp
--8<-- "examples/guide/custom_executor.cpp:main"
```

The program prints:

```text
--8<-- "examples/guide/custom_executor.out"
```

## The rules an executor must follow

An executor takes a task and runs it later. It is any callable that takes a `rose_events::Task`, a
`std::function<void()>`. It must follow these rules:

- **It runs a task as soon as it can.** The time a task waits adds to the delay of every emission
  queued for that handler.
- **It never runs a task inside the call that hands it over.** The emitter calls the executor on its
  own thread, possibly while it holds locks. A task run there would call the handler synchronously.
  The executor therefore typically just stores the task, and executes it later on another thread.
- **It runs each task at most once.** It may run several tasks at the same time.
- **It never waits for its own threads**, for example for room in a full queue. The emitter may hold
  a lock that a handler on those threads needs, and the two threads would wait for each other. To
  refuse a task, it throws instead.
- **It stays usable until every task given to it has run or has been destroyed.** This holds even
  after the event is gone, because each task keeps the state of its subscription alive, the
  executor included.

The emitter waits while it calls the executor. An executor that blocks therefore delays the emitter,
and the posts to the other handlers of the emission.

## Give a subscription an executor

Pass the executor to `subscribe()` after the handler. A UI framework typically offers a function that
posts a callable to its UI thread. Wrap that function, e.g. using a lambda. With Qt, for example, and
an `AsyncEvent progress` (`view` is a `shared_ptr` to the receiver):

```cpp
Subscription bar = progress.subscribe(view, &ProgressView::show, [](Task task) {
   QMetaObject::invokeMethod(qApp, std::move(task), Qt::QueuedConnection);
});
```

This executor follows the rules: with `Qt::QueuedConnection`, `invokeMethod()` only puts the task into
the queue of the UI thread, and returns at once. Qt's event loop then runs each task once. `qApp`
lives until the end of `main()`, so unsubscribe before that.

The executor belongs to the subscription, not to the event. Each receiver chooses where its own
handler runs, and the other handlers of the event keep their executors.

A subscription posts at most one task at a time. The task runs every emission queued for its handler
by the time the task starts. The handler therefore still receives the emissions one at a time and in
order, whatever the executor does.

## When the executor does not run a task

An executor may refuse a task by throwing, for example when its queue is full or it shuts down. It
may also destroy a task without running it. Either way, the emissions queued for that handler are
lost. rose-events notices when the last copy of the task is destroyed, and tells the
[exception hook](handle-failures.md) how many emissions were lost, and for which subscription. The
next emission posts a new task.

The handler then misses emissions, but never receives them out of order. The receiver does not learn
about the loss itself, so its state may be out of date.

This concerns only an executor of your own. The shared thread pool runs every task it accepts, except
those still queued at [program termination](handle-failures.md#busy-at-exit).

## Size the shared thread pool

Set the size of the shared pool before the first task is posted to it:

```cpp
rose_events::setThreadPoolMaxThreads(2);
```

Handlers without an executor of their own run on the shared pool. It has as many threads as the
hardware runs at the same time, but no more than the limit, which is four by default. The first task
posted to the pool builds it. A later `setThreadPoolMaxThreads()` returns `false`, and changes
nothing.
