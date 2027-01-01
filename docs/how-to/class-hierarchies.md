# Receivers in class hierarchies

**Guideline**: Create a receiver of a synchronous event through a factory method, and delete its
move operations. The factory method hands the receiver out with a deleter that unsubscribes before
the destruction starts.

A receiver of an `AsyncEvent` and a class that nobody derives from need no deleter.

## Synchronous events: the order of destruction

Scenario: a base class subscribes a handler that calls a pure virtual function, and a derived
class implements it. When the receiver is destroyed, C++ destroys the derived class first, and
the base class with its `Subscription` after it. In a multi-threaded program, another thread
may emit the event between these destruction steps. The handler then calls into a derived
class that is already (partially) destroyed: the call reaches the pure virtual function and the
program terminates, or it reaches the override, which likely reads freed members.

To avoid this problem, a receiver must reset all its subscriptions **before** the first
destructor starts. Requiring this from someone using the receiver class is error-prone.
Therefore, provide a factory method that creates the receiver and hands it out with a deleter
that is responsible for resetting the subscriptions before the destructor runs:

```cpp
--8<-- "examples/guide/class_hierarchies.cpp:factory"
```

- **Only the factory method creates a monitor** and attaches a deleter to it. A derived constructor
  takes a `Passkey<Monitor>`, which only `Monitor` can create
  ([passkey idiom](https://arne-mertz.de/2016/10/passkey-idiom/)).
- **The deleter unsubscribes first.** `resetEvents()` returns once no handler runs on any thread.
  Only then does the deleter delete the object. `resetEvents()` is virtual: a derived class with
  subscriptions of its own must override it, reset them there, and then call the version of its
  base class. It can be protected, because the class itself sets the deleter.

The deleter must run outside any handler, and hold no lock meanwhile (see
[Avoid deadlocks](avoid-deadlocks.md)).

The owner uses the monitor like any other `unique_ptr`:

```cpp
--8<-- "examples/guide/class_hierarchies.cpp:factory-use"
```

## Asynchronous events: the event tracks the receiver

A receiver of an `AsyncEvent` works without a deleter. A `shared_ptr` must own it (see
the [tutorial](../tutorial.md#async-event)), and the event
tracks it through a `weak_ptr`. The latter becomes invalid before the destructor runs, and no call
starts any more. Handlers already running keep the receiver alive until they finish, so no handler
ever sees a partly destroyed object.

This is an advantage of `AsyncEvent`: no class has to unsubscribe in its destructor, and a derived
class need not know which events its base classes handle.

## A final class: the subscriptions as the last members

A class that nobody derives from can subscribe in its constructor, and needs neither the factory
method nor its deleter. Declare it `final`, and declare its subscriptions as the last members.
Members are destroyed in reverse order, so the subscriptions go first, before anything that a
handler uses:

```cpp
--8<-- "examples/guide/class_hierarchies.cpp:last-member"
```

This approach is fragile, however. A member that someone later adds after the subscriptions, and that
is used by a handler, is destroyed while the handler may still run. The factory method does not
depend on the order of the members, so prefer it here as well.
