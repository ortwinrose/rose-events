# Choose argument types

This guide shows which argument types each kind of event accepts, what to use when the compiler
rejects one, and how handlers avoid copies. The compiler checks every argument type when it
instantiates an event. Its error message names the position and the type of the first argument it
rejects, and suggests a remedy.

## Which event accepts which type

| You want to pass | `Event` | `AsyncEvent` | `Delegate` |
| --- | --- | --- | --- |
| a value `T`, or `const T&` | yes | yes | yes |
| `T&`, so that handlers change the caller's object | yes | no | yes |
| a move-only type, such as `std::unique_ptr<T>` | no: use `std::shared_ptr<const T>` | no: use `std::shared_ptr<const T>` | yes |
| `T&&` | no | no | yes |
| a pointer to a class, struct or union | yes | no: use a value, a `std::shared_ptr`, or `std::reference_wrapper<T>` | yes |
| another pointer, or a view such as `std::string_view` | yes | yes, if its target outlives every handler | yes |
| a type whose move constructor may throw | yes | no: declare the move constructor `noexcept`, or use `std::shared_ptr<const T>` | yes |

The differences regarding accepted types follow from how many handlers an event has and when they run:

- **A `Delegate` has one handler.** Its handler receives the arguments as the caller passed them, so
  it may take any type, and may also move it.
- **An `Event` calls its handlers during the emission.** A reference stays valid until they have all
  run. A handler that takes a by-value argument by value gets its own copy, so a move-only type
  cannot be passed, and `T&&` would hand the same object to every handler.
- **An `AsyncEvent` copies the arguments for each handler when it is emitted**, and the handlers run
  later. A reference could refer only to the handler's copy, never to the caller's object.

## Arguments of an `Event`

### Let the handlers fill in a result

An `Event` may pass a writable reference. Its handlers then work on the caller's object, which lives
until the emission returns:

```cpp
--8<-- "examples/guide/pass_arguments.cpp:vote"

--8<-- "examples/guide/pass_arguments.cpp:collect"
```

### Read an argument without a copy

A handler of an `Event` that takes a class argument as `const T&` reads the emission's one
object, without a copy of its own. However many such handlers an emission calls, the argument
exists once. For an event of `T`, that object is the caller's argument moved in, or one copy of
it if the caller passes an lvalue. A handler that takes `T` by value gets its own copy, except
the last one of the emission, which receives the argument moved.

## Arguments of an `AsyncEvent`

### Pass values

The emission converts the arguments to the parameter types, and copies them for each handler. A
`const char*` passed for a `std::string` parameter therefore becomes a string at once. So the
pointer may refer to a buffer that is already gone by the time the handler runs:

```cpp
--8<-- "examples/guide/pass_arguments.cpp:converted"
```

A handler may take a `const T&` parameter for an event of `T`. The reference then refers to the
handler's own copy, which saves a move.

The last handler of an emission receives the caller's arguments moved, not copied, for efficiency.
An event with one handler therefore copies nothing when the emitter passes values that it moves in.

The move constructor of every argument type must be `noexcept`, as rule
[C.66](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines#rc-move-noexcept)
of the C++ Core Guidelines recommends for all types. The compiler rejects other types.

The reason is that an `AsyncEvent` moves the arguments into each handler's queue while it holds a
lock. If a move may throw, a growing queue copies its elements instead (a much more time-consuming
operation), and the lock would block other emitters during these copies.

### Share a large or move-only object

Declare the parameter as `std::shared_ptr<const T>`. All handlers then read one object, and the last
one to release it destroys it. The caller may still pass a `std::unique_ptr<T>`, which converts
implicitly:

```cpp
--8<-- "examples/guide/pass_arguments.cpp:image"

--8<-- "examples/guide/pass_arguments.cpp:shared"
```

Note that `const` protects `T` itself, but not its `mutable` members, nor what a pointer inside
`T` refers to. Since handlers of one emission may run at the same time, operations that modify
the shared object must be made thread-safe.

### Refer to an object that outlives every handler

If you know that the object outlives every handler and you want to grant shared access to it
across all handlers of an emission, declare the parameter as `std::reference_wrapper<T>` or
`std::reference_wrapper<const T>`, and pass `std::ref(object)` or `std::cref(object)`:

```cpp
--8<-- "examples/guide/pass_arguments.cpp:settings"

--8<-- "examples/guide/pass_arguments.cpp:reference-wrapper"
```

> Rem.: An `AsyncEvent` rejects a plain pointer to a class, because it cannot check that the object
> still lives when the handler runs. It thus requires an explicit reference wrapper, to ensure that
> you have thought about the lifetime of the object.

Other pointers and views are accepted, such as a `const char*`, a `std::string_view` or a
`std::span`, in order not to block common use cases. However, the emission copies the pointer, not
its target. So the caller must keep the target alive until every handler has run.

A string literal lives long enough. `str.c_str()` of a local `std::string` does not.
