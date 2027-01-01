# Subscribe any callable

This guide shows how the compiler validates a handler against its event, and how to subscribe each
kind of handler to an `Event`, a `Delegate` or an `AsyncEvent`: functions, lambdas, function
objects, member functions and overloaded names. How a receiver keeps its subscriptions over its
lifetime is a topic of its own, covered in [Receivers in class hierarchies](class-hierarchies.md).

The examples subscribe to these events:

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:event"
```

Each `subscribe()` returns a `Subscription`. Keep it for as long as the handler should stay
subscribed.

Every call is a subscription of its own: subscribing one handler twice calls it twice.

## The signature a handler must have

A handler takes the event's parameter types and returns its return type. The compiler rejects every
other handler. The rule accepts no conversions: a handler of `short` for an event of `int` would
receive a wrong value for a large argument, so it does not compile. A writable reference `T&` must
match exactly.

There is one exception to this strict matching rule: a handler may take a parameter by `const T&`
for an event that passes it by value, or by value for an event that passes it by `const T&`. A
handler thus takes each argument as any C++ function does, whatever the event declares, and
existing functions subscribe unchanged. A handler of an `Event` or a `Delegate` that takes a class
as `const T&` reads the emitted argument without a copy of its own. Either way, the handler sees the
argument's value, and cannot change the caller's object.

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:const-ref"
```

## Functions, lambdas and function objects

`subscribe()` takes any callable whose parameters fit the event:

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:free-function"

--8<-- "examples/guide/subscribe_handlers.cpp:callables"
```

- **Mutable lambdas** keep their state from call to call.
- **Generic lambdas** are accepted if they can be called with the event's arguments, and return
  `void` for an event.
- **Function objects** are copied: the event stores a copy. To see their state from outside, let
  them share it, as `Accumulator` does:

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:function-object"

--8<-- "examples/guide/subscribe_handlers.cpp:function-object-state"
```

A handler must be copyable, because the event stores it in a `std::function`. A lambda that takes
over a `std::unique_ptr` with `[p = std::move(p)]` is move-only and does not compile. Capture a
`std::shared_ptr` instead.

## Overloaded functions

Pass an overloaded name as it is. `subscribe()` picks the overload that fits the event, without a
cast:

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:overloads"

--8<-- "examples/guide/subscribe_handlers.cpp:overloaded"
```

An overload fits if it has the event's return type and one of two parameter lists: the event's own,
or the one most code declares, following C++ Core Guidelines F.16: each trivially copyable type by
value, each other type as `const T&`. An overload that mixes `T` and `const T&` otherwise fits only
if you cast the name to its function type first. Declare a large trivially copyable parameter as
`const T&` in the event: both forms of overload then fit.

If no overload fits, or several fit equally, the compiler rejects the subscription. Its error
message then names `FittingFunctionOf` or `FittingMemberOf` with the event's signature.

## Subscribe on behalf of a caller

A function that subscribes on behalf of its callers must pass its caller's source location on to
`subscribe()`:

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:wrapper"
```

When a handler fails, its report names the source location where it was subscribed. `subscribe()`
takes that location as a defaulted last argument. Passed on, it names the caller's line instead of
the line in the function.

## Events and Delegates

### Member functions

Pass a plain pointer to the receiver object and the member function to `subscribe()`:

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:member"

--8<-- "examples/guide/subscribe_handlers.cpp:members"
```

- **A `const` object takes a `const` member function only.** The compiler rejects a non-`const` one.
- **Qualifiers:** a member function may be `const`, `noexcept`, or qualified `&` or `const&`. A
  member function qualified `&&` is rejected: it may only be called on a temporary object.
- **Base classes:** a member function of a base class works as well.

The event keeps the object's address and calls the member function on it. A receiver must
therefore not move while it is subscribed: the event would still call the old object. A receiver
that keeps its `Subscription` as a member must delete its move operations, as the `Display`
of the [tutorial](../tutorial.md) does.

An `Event` or a `Delegate` rejects a `shared_ptr` or `weak_ptr` to the object;
[Architecture](../explanation/design.md#tracking-the-receivers-of-an-asyncevent) explains why.

### A delegate that returns a value

A `Delegate` has one handler at a time, so it can return the handler's result (in contrast to an
event that typically has multiple handlers). Subscribing again replaces the handler:

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:delegate"
```

- **The replaced handler is unsubscribed:** its `Subscription` reports `connected() == false` once
  no call of it runs any more.
- **Replacing does not wait.** A call of the old handler that another thread started just before may
  still run when `subscribe()` returns. Waiting could deadlock if the caller holds a lock that the
  old handler needs. To be sure the call has ended, reset the old handler's `Subscription`: its
  `reset()` waits for that call.
- **Calling an empty delegate** does nothing if it returns `void`. Otherwise, it throws
  `std::logic_error`, since there is no value to return. `empty()` returns `true` while no handler
  is subscribed.

## `AsyncEvent`

### Member functions and lambdas of a receiver

A member function of a receiver can handle an `AsyncEvent` only if a `shared_ptr` owns the
receiver. The [tutorial](../tutorial.md#async-event) explains why, and shows a
factory that subscribes the receiver. Pass the receiver to `subscribe()` in one of three forms:

- **a `std::shared_ptr`**, as the tutorial's `Recorder` does;
- **a `std::weak_ptr`**;
- **`this`**, inside a class that derives publicly from `std::enable_shared_from_this`.

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:tracked"
```

The event keeps only a `std::weak_ptr` to the receiver. It neither copies nor moves your
`shared_ptr`, and does not keep the receiver alive between calls. Once the last `shared_ptr` is
gone, the receiver is destroyed, and the event skips its handler.

A **tracked lambda** takes the receiver as its first parameter, by reference, followed by the
event's arguments. It needs no capture of `this`:

```cpp
--8<-- "examples/guide/subscribe_handlers.cpp:tracked-lambda"
```

**Never capture the receiver in a lambda**, in any form: not `this`, nor a pointer, a reference or
a `shared_ptr` to it. Such a lambda compiles, but the event cannot see the object behind it, so it
does not track it, even if its class derives from `std::enable_shared_from_this`. Make it a tracked
lambda instead, and pass the receiver as the first argument, in one of the three forms shown above.

Each `subscribe()` of an `AsyncEvent` takes an executor as an optional argument after the handler.
The handler then runs where the executor says, for example on a UI thread. Without one, it runs
on the library's shared thread pool. See
[Run handlers on a thread of your choice](custom-executor.md).
