# Test Coverage

**Status:** Draft — subject to review. No version yet.

## Purpose

Which paths of the library do the tests run, and which do they leave out, and why? Each path the
tests leave out is listed here with a verdict. A new measurement must find no path missing from
that list; one that it finds is a regression, or a new path that needs a verdict.

Not here: what each test checks, which the test files say, and the cost of the operations, which
the [Performance](explanation/performance.md) page owns.

## Measuring

The measurement runs on Linux with GCC 14 and gcovr. gcovr 8.6 was used. From the repository root:

```bash
cmake --preset coverage
cmake --build out/build/coverage
find out/build/coverage -name '*.gcda' -delete   # counters of an earlier run
ctest --preset coverage
gcovr --config tests/gcovr.cfg
```

The presets and `tests/gcovr.cfg` hold five rules. Each one fails quietly when broken:

- **The tests run one at a time.** CTest starts a process for each test case, and every process
  writes the counters of the same object files. Parallel processes would lose counts.
- **The counters are updated atomically** (`-fprofile-update=atomic`). The tests call handlers on
  several threads at once.
- **A header line counts once**, as covered when any template instantiation runs it
  (`merge-lines`). Counted per instantiation, a path that a test takes for one instantiation would
  count as missed for every other. A new test with its own helper types would then lower the figure.
  The function figure that gcovr prints is still counted per instantiation; this document does not
  use it.
- **Branches that the compiler adds for exceptions are left out** (`exclude-throw-branches`), as
  are branches of lines without code. Every call that may throw has such a branch.
- **gcov 14 reads the counters** (`gcov-executable`), of a build with GCC 14. gcovr reads the JSON
  output of gcov 14, but the text output of gcov 13, which loses the lines inside the lambdas of
  templates: they count as missed although they ran.

> Rem.: gcovr merges the branches of a line's template instances by the numbers of their blocks.
> Instances that number their blocks differently keep branches of their own, so a direction that
> one instance takes still counts as missed for another. The branch figure is therefore lower than
> the coverage of the source code. Each place where this happens is listed below.

## Result

Measured on 2026-12-20, with GCC 14.2 and gcov 14. All 197 tests passed. The paths that depend on
how threads interleave make the figures vary by a few lines and branches from run to run.

| File | Lines | Branches |
| --- | --- | --- |
| `AsyncEvent.h` | 97 % (196 of 202) | 85 % (147 of 172) |
| `Event.h` | 99 % (319 of 321) | 97 % (205 of 211) |
| `detail/EventHandler.h` | 100 % (91 of 91) | 100 % (35 of 35) |
| `EventState.cpp` | 94 % (147 of 156) | 83 % (132 of 158) |
| **Total** | **97 % (753 of 770)** | **90 % (519 of 576)** |

## Paths that no test takes

**Accepted, because a test would need a failure that it cannot cause reliably:**

- **Allocation failures:** wrapping a handler's exception into a `std::nested_exception`,
  copying the connected handlers of an `Event`, noting which handlers of an `AsyncEvent` missed an
  emission, queueing an emission or a task of the shared pool, and destroying the temporary string
  of the exit report after `std::format()` failed.
- **A mutex operation that throws:** `lockIfConnected()` of an `AsyncEvent`'s connection.
- **A thread that cannot be started:** the construction of the shared pool, and the rollback that
  lets the next use try again.
- **A thread the pool's stop must not join:** one joined already, or the worker that called
  `exit()` and runs the stop itself.
- **Static initialisation that fails or runs on two threads at once:** the pool and the default
  executor.

**Accepted, because the direction depends on how threads interleave.** A run may take any of these
directions or not, so a change among them is no regression:

- `postIfDue()`: another emitter has posted the task first.
- Dropping a task that never ran: a newer task was counted meanwhile.
- Waiting for emissions in progress while only the second counter is active.
- `setThreadPoolMaxThreads()`: a failed compare-exchange that retries.

**Accepted, because no caller produces it:**

- The copy of an `AsyncEvent` task whose guard holds no connection. An executor would have to copy
  a task after moving it away.
- A task of no subscription on the shared pool, and its name in the exit report. Only a call of the
  executor that `Internal::defaultExecutor()` returns posts one: a subscription posts its tasks
  together with itself.

**Accepted, because only Windows takes it:** the stop of the pool when a DLL with a static C
runtime (`/MT`) is unloaded, after Windows has ended the pool's threads.

**Accepted, because the compiler adds the branch, and no path of the source leads there:**

- The return of a named `Subscription` from `Delegate::subscribe()`. GCC builds the object in the
  caller's place, and tests a flag that is always set before it would destroy the object.
- Branches that gcovr counts per template instance (see the remark above): in `AsyncEvent`,
  making a task due when none is posted, the emission to one handler or to several, preparing the
  copies of the arguments and queueing them, and reporting a failed copy; in `Event`, the check for
  disconnected handlers when a handler is subscribed.
