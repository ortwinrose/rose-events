# rose-events

**Safe, simple, fast events for C++20.** rose-events is a thread-safe event framework. It is a
modern take on the observer pattern known from the Gang of Four (GoF), without the need for any base
class. One part of a program emits an event, and other parts receive it through handlers they
subscribed.

This documentation teaches how to use the library, and explains why it behaves as it does.

## Install

--8<-- "README.md:install"

## Compilers and build

--8<-- "README.md:requirements"

## How to read this documentation

| If you want to | Read |
| --- | --- |
| learn the library from scratch, in twenty minutes | the [tutorial](tutorial.md) |
| solve a specific task | the how-to guides, such as [Subscribe any callable](how-to/subscribe-handlers.md) or [Avoid deadlocks](how-to/avoid-deadlocks.md) |
| know the rules your program must follow | [The rules](rules.md) |
| know exactly what the library promises | [The guarantees](explanation/guarantees.md) |
| understand how it works inside, and what each operation costs | [Architecture](explanation/design.md) and [Performance](explanation/performance.md) |
| look up a type or function | the [reference](reference/rose_events.html) |
| know why the library exists, and how it compares with other event systems | the [design record](adr/0002-custom-event-system.md) |
