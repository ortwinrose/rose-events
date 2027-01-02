# Performance

This page states what each operation of rose-events costs, measured and in terms of the work it
does, and explains where the cost comes from.

## In short

- **A synchronous emission costs about 30 ns, plus about 1.3 ns per handler.** One core emits about
  30 million times per second to one handler.
- **An asynchronous emission costs the emitter about 12 µs when the pool's threads sleep**, mostly
  to wake one of them. Under a steady stream of emissions, the threads stay awake, and the pool runs
  19 million handler calls per second for one handler, 33 million for ten.
- **Subscribing and unsubscribing cost about 75 to 110 ns together.**

Two of the six atomic operations of a synchronous emission are the price of final unsubscription:
they let `reset()` wait for the emissions in progress.

## Measured cost

`benchmarks/benchEvents.cpp` measures each operation, built with the `linux-benchmark` preset. Its
handler adds one to an `int`. Each figure is the mean of two medians of 25 repetitions each.

| Operation | Time |
| --- | --- |
| Call through `std::function`, for comparison | 0.8 ns |
| `Delegate` call | 25 ns |
| Synchronous emission, 1 / 10 / 100 handlers | 30 ns / 37 ns / 161 ns |
| Synchronous emission of a 64-character `std::string` to 1 / 10 / 100 handlers taking `const std::string&` | 37 ns / 41 ns / 116 ns |
| The same with handlers taking `std::string` | 36 ns / 162 ns / 1,351 ns |
| Synchronous emission with a trivial handler, from 1 / 2 / 4 threads at once | 31 ns / 197 ns / 306 ns |
| Synchronous emission with a 1 µs handler, from 1 / 2 / 4 threads at once | 1,089 ns / 1,131 ns / 1,173 ns |
| Task posted to the shared pool, until it has run, for comparison | 13 µs |
| Asynchronous emission to 1 / 10 handlers, until all have run | 13 µs / 13 µs |
| Asynchronous emission to 1 / 10 idle handlers: the emitter's own time | 12 µs / 13 µs |
| Asynchronous emission to 1 / 4 / 10 handlers working 100 µs each, until all have run | 118 µs / 159 µs / 350 µs |
| Sustained asynchronous emissions of an `int` to 1 / 10 handlers | about 19 / 33 million handler calls per second |
| The same with a `std::string` argument | about 10 / 17 million handler calls per second |
| Subscribe and unsubscribe, with 1 / 10 / 100 other subscriptions | 77 ns / 79 ns / 111 ns |

The figures were measured on 2027-01-01 on an Intel Core i7-13700 under WSL2, on its performance
cores, with GCC 14 at `-O3 -march=native` and link-time optimization. The two runs differed by up to
about 5 %, except for emissions from two threads (11 %) and the emitter's own time (7 % and 15 %).

> Rem.: WSL2 is a virtual machine, and waking a thread on a sleeping virtual CPU takes most of the
> emitter's 12 µs. With the CPUs kept awake, an emission to one handler took the emitter about
> 2.4 µs.

> Rem.: On a Raspberry Pi 5 with Debian's GCC 14, a synchronous emission to one handler took 77 ns. An
> asynchronous one took the emitter 1.3 µs, and its handler had run after 3.5 µs. Linux runs without
> a virtual machine there, so waking a thread costs far less.

> Rem.: Where the code lies in memory moves the figures by up to 15 %: a hot loop that spans two
> cache lines instead of one runs slower. The preset therefore starts every function and every loop
> on a 64-byte cache line to avoid such sudden changes not caused by source code changes.

## Where the time goes

**A `Delegate` call** costs about 25 ns, against 0.8 ns for a call through `std::function`. The
difference is six atomic read-modify-write operations of about 4 ns each. With libstdc++, three of
them load the handler safely while another thread may replace it, and a fourth releases it after the
call. The other two register the call, so that `reset()` can wait for it.

**A synchronous emission** costs about 30 ns once, whatever the number of handlers. This covers the
event's lock while the emission takes a reference to its list, and the registration of the emission.
Each handler then adds about 0.4 to 1.3 ns: one load of its connected flag, and the call itself.

> Rem.: The cost of a handler varies between about 0.4 and 1.3 ns, and its kind explains little of
> it. A member handler takes one more indirect jump than a lambda, which costs about 0.2 ns. The
> rest depends on the compiler and on where code and data lie in memory: the same lambda handlers
> took 139 to 151 ns depending only on the address of the `int` they write, and with MSVC the
> ranking of the handler kinds reverses. So 100 lambdas taking a `const std::string&` take 116 ns,
> although the emission also copies its argument, against 161 ns for 100 member handlers taking an
> `int&`.

**A class argument**, such as a `std::string`, costs no copy for a handler that takes it as
`const T&`: the handler reads the emission's argument. A handler that takes it by value gets a copy
of its own, except the last handler, which receives the argument moved. Each copy of a 64-character
string allocates and costs about 13 ns: ten handlers take 162 ns by value, against 41 ns by
`const std::string&`.

**Several threads emitting one event** run its handlers in parallel, so four threads with a 1 µs
handler take hardly longer than one. With a trivial handler, the threads slow each other down: every
emission writes the event's lock, the reference count of its list and the registration, and these
memory locations move between the cores. Four threads then take 306 ns per emission, against 31 ns
for one.

**An asynchronous emission** takes as long as posting a task to the pool directly: the time is
mostly the wake-up of a sleeping thread. The queue of the subscription adds no measurable time. Ten
trivial handlers take hardly longer than one, because the first thread that wakes runs most of them
before the next thread is awake. Handlers that do real work run in parallel: on four pool threads,
ten handlers of 100 µs each take 350 µs instead of 1,000 µs.

**The emitter of an `AsyncEvent` usually wakes only one thread**, however many handlers there are, and
returns after 12 to 13 µs. Under sustained emissions, the queues batch the emissions, and the threads
rarely need a wake-up: an emission of an `int` then costs about 30 to 55 ns per handler. An argument
that is not trivially copyable, such as a `std::string`, costs more. With several handlers, the
event copies it outside its lock, and therefore takes the lock twice.

**Subscribing and unsubscribing** take little longer the more subscriptions an event has, because
the event usually changes its list in place. A change during an emission builds a new list instead,
which costs about 10 ns per subscription.

## Memory allocations

- **A synchronous emission allocates nothing** beyond the copies that by-value handlers receive,
  unless it drops an unsubscribed handler from a list that another emission is using.
- **An asynchronous emission** allocates nothing beyond the copies of its arguments, once the queues
  have grown to their working size. With several handlers and arguments that are not trivially
  copyable, it allocates one buffer for the copies. `N` handlers need `N - 1` copies, because the
  last one receives the arguments moved. Posting a task to an idle queue may allocate.
- **Subscribing** allocates the connection, the callable if it is larger than the inline storage of
  `std::function`, the executor if one is given, and, for a `Delegate`, the tracker of its
  emissions. During an emission, it also builds a new list.

## Static or shared build

A static build saves about 0.5 ns per emission with MSVC, and about 1.3 ns with GCC: with link-time
optimization, the compiler inlines the check whether the thread is inside a handler. A shared build
calls a function for it. A static build is safe only if a single binary of the program uses
rose-events (see [The guarantees](guarantees.md#several-binaries-in-one-program)).
