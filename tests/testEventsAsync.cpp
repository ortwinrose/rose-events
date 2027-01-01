// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>   // included transitively otherwise
#include <exception>
#include <format>
#include <latch>
#include <memory>
#include <mutex>
#include <numeric>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#include <gtest/gtest.h>
#include "JoiningThread.h"
#include "TestWarnings.h"
#include "Waiting.h"
#include "rose-events/AsyncEvent.h"
#include "rose-events/Event.h"

// We disable some warnings, since this is unit-test code
ROSE_EVENTS_DISABLE_WARNING_PUSH
DISABLE_WARNING_GTEST_CORE_CHECK
ROSE_EVENTS_DISABLE_WARNINGNR(26440)   // ... can be declared 'noexcept'
ROSE_EVENTS_DISABLE_WARNINGNR(26456)   // ... hides a non-virtual operator=
                                       // Handlers take a shared_ptr by value to match the event's signature
ROSE_EVENTS_DISABLE_WARNINGNR(26415 26418)
ROSE_EVENTS_DISABLE_WARNINGNR(26446)   // Indices bounded by the test's own containers
ROSE_EVENTS_DISABLE_WARNINGNR(26414)   // Receivers live in a shared_ptr, which tracked handlers require
// Not in tests/.clang-tidy: that would also silence them in the headers analysed through this file
// NOLINTBEGIN(performance-unnecessary-value-param,bugprone-easily-swappable-parameters)
// NOLINTBEGIN(cppcoreguidelines-pro-bounds-*)

// Parameters of events should be carried by value, not by reference
// (avoid dangling reference in case of async. events)
// ReSharper disable CppPassValueParameterByConstReference
// ReSharper disable CppClangTidyClangDiagnosticPadded
// ReSharper disable CppClangTidyClangDiagnosticUnusedMemberFunction
// ReSharper disable CppClangTidyClangDiagnosticUnneededMemberFunction
// ReSharper disable CppClangTidyPerformanceUnnecessaryValueParam
// ReSharper disable CppClangTidyPerformanceEnumSize

// ===========================================================================
// Unit-Tests for AsyncEvent.
// Tests asynchronous event emission, unsubscription of queued deliveries,
// exception handling, and thread safety.
// ===========================================================================

using namespace rose_events;
using namespace std::chrono_literals;

namespace
{
// Handlers may run on several pool threads at once, so the payload they share is atomic
using Payload = std::shared_ptr<std::atomic<int>>;

int payload(const Payload& val)
{
   return val->load();
}

void resetPayload(const Payload& val)
{
   val->store(0);
}

// Polling rather than a fixed sleep: the handler counts itself before it touches the
// payload, so a counter that has arrived does not mean the payload has.
bool waitForPayload(const Payload& val, const int expected)
{
   return waitUntil([&val, expected] { return payload(val) >= expected; }) && payload(val) == expected;
}

// Synchronization helpers for async tests
struct SyncHelper
{
   std::atomic<int> counter { 0 };
   std::atomic<int> value { 0 };
   std::atomic<bool> done { false };

   /// <summary>
   /// Resets counter and value to zero, done to false
   /// </summary>
   void reset()
   {
      counter = 0;
      value = 0;
      done = false;
   }

   [[nodiscard]] bool waitForCompletion() const
   {
      return waitUntil([this] { return done.load(); });
   }

   void signalCompletion() { done = true; }

   // administrative stuff to avoid warnings (rule of 6)
   SyncHelper() = default;
   SyncHelper(const SyncHelper&) = delete;
   SyncHelper(SyncHelper&&) noexcept = delete;
   SyncHelper& operator=(const SyncHelper&) = delete;
   SyncHelper& operator=(SyncHelper&&) noexcept = delete;
   ~SyncHelper() = default;
};

SyncHelper syncHelper;

// Receiver of the events; its tests keep the Subscription
class AsyncHandler
{
public:
   std::atomic<int> callCount { 0 };

   /// <summary>
   /// Increases the value provided by 1
   /// </summary>
   void onEvent(Payload val)
   {
      ++callCount;

      // Other subscriptions sharing the payload may run at the same time, so it is
      // read-modify-written atomically; a plain += loses increments.
      *val += 1;
   }

   void onEventWithLatches(Payload val, std::shared_ptr<std::latch> startedLatch,
                           std::shared_ptr<std::latch> proceedLatch)
   {
      // Signal we've started
      startedLatch->count_down();

      // Wait for permission to proceed
      proceedLatch->wait();

      ++callCount;
      *val += 1;
   }

   /// <summary>
   /// Increases callCount and then throws
   /// </summary>
   [[noreturn]] void onEventThrows()
   {
      ++callCount;
      throw std::runtime_error("Test exception from async handler");
   }

   AsyncHandler() = default;
   AsyncHandler(const AsyncHandler&) = delete;
   AsyncHandler& operator=(const AsyncHandler&) = delete;
   AsyncHandler(AsyncHandler&&) noexcept = delete;
   AsyncHandler& operator=(AsyncHandler&&) = delete;

   ~AsyncHandler() = default;
};

// Receiver that subscribes itself through subscribe(this, ...)
class SelfTrackingHandler : public std::enable_shared_from_this<SelfTrackingHandler>
{
public:
   using EventType = AsyncEvent<void(Payload)>;

   // ReSharper disable once CppMemberFunctionMayBeStatic
   void onEvent(Payload val) { *val += 1; }
   // ReSharper disable once CppMemberFunctionMayBeStatic
   void onEventConst(Payload val) const { *val += 10; }

   Subscription subscribeMember(EventType& evt) { return evt.subscribe(this, &SelfTrackingHandler::onEvent); }

   Subscription subscribeLambda(EventType& evt)
   {
      return evt.subscribe(this,
                           [](SelfTrackingHandler& self, Payload val) { self.onEvent(std::move(val)); });
   }

   SelfTrackingHandler() = default;
   SelfTrackingHandler(const SelfTrackingHandler&) = delete;
   SelfTrackingHandler& operator=(const SelfTrackingHandler&) = delete;
   SelfTrackingHandler(SelfTrackingHandler&&) noexcept = delete;
   SelfTrackingHandler& operator=(SelfTrackingHandler&&) noexcept = delete;
   ~SelfTrackingHandler() = default;
};

// Its weak_from_this() names the base class, not the class itself
class SharedBase : public std::enable_shared_from_this<SharedBase>
{
public:
   SharedBase() = default;
   SharedBase(const SharedBase&) = delete;
   SharedBase& operator=(const SharedBase&) = delete;
   SharedBase(SharedBase&&) noexcept = delete;
   SharedBase& operator=(SharedBase&&) noexcept = delete;
   virtual ~SharedBase() = default;
};

class DerivedHandler : public SharedBase
{
public:
   // ReSharper disable once CppMemberFunctionMayBeStatic
   void onEvent(Payload val) { *val += 1; }

   DerivedHandler() = default;
   DerivedHandler(const DerivedHandler&) = delete;
   DerivedHandler& operator=(const DerivedHandler&) = delete;
   DerivedHandler(DerivedHandler&&) noexcept = delete;
   DerivedHandler& operator=(DerivedHandler&&) noexcept = delete;
   ~DerivedHandler() override = default;
};

/// <summary>
/// Increases val by 3
/// </summary>
void freeHandler(Payload val)
{
   *val += 3;
}

/// <summary>
/// Increases syncHelper's counter and signals completion
/// </summary>
void freeHandlerWithSync()
{
   ++syncHelper.counter;
   syncHelper.signalCompletion();
}

/// <summary>
/// Just throws, no side effects
/// </summary>
[[noreturn]] void freeHandlerThrows(Payload)
{
   throw std::logic_error("Test exception from free handler");
}

// Executor that keeps the tasks until the test runs them on its own thread
class ManualExecutor
{
public:
   Executor executor()
   {
      return [this](Task task) {
         std::lock_guard lock(myMutex);
         const Next next = std::exchange(myNext, Next::Keep);
         if (next == Next::Keep || next == Next::KeepAndReject) {
            myTasks.push_back(std::move(task));
         }
         if (next == Next::Reject || next == Next::KeepAndReject) {
            throw std::runtime_error("ManualExecutor rejected the task");
         }
      };
   }

   // The next task posted is rejected with std::runtime_error, and not kept
   void rejectNext() { setNext(Next::Reject); }

   // The next task posted is kept, and yet std::runtime_error is thrown
   void keepAndRejectNext() { setNext(Next::KeepAndReject); }

   // The next task posted is destroyed without running and without an exception
   void dropNext() { setNext(Next::Drop); }

   size_t numTasks()
   {
      std::lock_guard lock(myMutex);
      return myTasks.size();
   }

   // Runs the tasks posted so far, not those they post; returns their number
   size_t runAll()
   {
      std::vector<Task> tasks;
      {
         std::lock_guard lock(myMutex);
         tasks.swap(myTasks);
      }
      for (const auto& task : tasks) {
         task();
      }
      return tasks.size();
   }

   ManualExecutor() = default;
   ~ManualExecutor() = default;

   // Rule of 6 - not copyable or movable (mutex)
   ManualExecutor(const ManualExecutor&) = delete;
   ManualExecutor& operator=(const ManualExecutor&) = delete;
   ManualExecutor(ManualExecutor&&) noexcept = delete;
   ManualExecutor& operator=(ManualExecutor&&) noexcept = delete;

private:
   enum class Next : std::uint8_t
   {
      Keep,
      Reject,
      KeepAndReject,
      Drop
   };

   void setNext(const Next next)
   {
      std::lock_guard lock(myMutex);
      myNext = next;
   }

   std::mutex myMutex;
   std::vector<Task> myTasks;   // Guarded by myMutex
   Next myNext = Next::Keep;    // Guarded by myMutex
};

// A static object built before the shared pool, so it is destroyed after any static built later.
// Its destructor emits to a handler whose queue is idle, which posts a task.
class EmitsWhenDestroyed
{
public:
   EmitsWhenDestroyed() : mySub(myEvt.subscribe([] {})) {}
   // Emitting during static destruction is what the test checks
   ROSE_EVENTS_SUPPRESS_WARNINGNR(26447)
   ~EmitsWhenDestroyed() { myEvt(); }   // NOLINT(bugprone-exception-escape)

   // Rule of 6 - not copyable or movable (holds a subscription to its own event)
   EmitsWhenDestroyed(const EmitsWhenDestroyed&) = delete;
   EmitsWhenDestroyed& operator=(const EmitsWhenDestroyed&) = delete;
   EmitsWhenDestroyed(EmitsWhenDestroyed&&) noexcept = delete;
   EmitsWhenDestroyed& operator=(EmitsWhenDestroyed&&) noexcept = delete;

private:
   AsyncEvent<void()> myEvt;
   Subscription mySub;
};

// A static object built before the default executor, so it is destroyed after it.
// Its destructor subscribes, which copies the default executor.
class SubscribesWhenDestroyed
{
public:
   SubscribesWhenDestroyed() = default;
   // Subscribing during static destruction is what the test checks
   ROSE_EVENTS_SUPPRESS_WARNINGNR(26447)
   ~SubscribesWhenDestroyed()   // NOLINT(bugprone-exception-escape)
   {
      AsyncEvent<void()> evt;
      const auto sub = evt.subscribe([] {});
   }

   // Rule of 6 - not copyable or movable (a static object)
   SubscribesWhenDestroyed(const SubscribesWhenDestroyed&) = delete;
   SubscribesWhenDestroyed& operator=(const SubscribesWhenDestroyed&) = delete;
   SubscribesWhenDestroyed(SubscribesWhenDestroyed&&) noexcept = delete;
   SubscribesWhenDestroyed& operator=(SubscribesWhenDestroyed&&) noexcept = delete;
};
}   // namespace

/// <summary>
/// Test move constructor of AsyncEvent
/// Validates that moving an async event transfers all handlers correctly
/// </summary>
TEST(TestEventEmitterAsync, MoveConstructor)
{
   syncHelper.reset();
   AsyncEvent<void()> evt1;

   // Add handlers to evt1; they run in either order, so whichever counts last signals
   const auto sub1 = evt1.subscribe(+[]() {
      ++syncHelper.counter;
      if (syncHelper.counter >= 2) {
         syncHelper.signalCompletion();
      }
   });
   const auto sub2 = evt1.subscribe(+[]() {
      ++syncHelper.counter;
      if (syncHelper.counter >= 2) {
         syncHelper.signalCompletion();
      }
   });
   EXPECT_EQ(2, evt1.numHandlers());

   // Move construct new event
   AsyncEvent<void()> evt2 { std::move(evt1) };

   // New event should have the handlers
   EXPECT_EQ(2, evt2.numHandlers());

   // Original event should be empty (moved-from state)
   // NOLINTNEXTLINE(bugprone-use-after-move) - checks the moved-from state
   EXPECT_TRUE(evt1.empty());

   // New event should work correctly (async)
   evt2();

   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(2, syncHelper.counter);
}

/// An AsyncEvent in a std::vector that grows keeps its subscriptions,
/// and each Subscription still unsubscribes
TEST(TestEventEmitterAsync, MovedByGrowingVectorKeepsSubscriptions)
{
   syncHelper.reset();
   std::vector<AsyncEvent<void()>> events(1);
   auto sub = events[0].subscribe(+[]() {
      ++syncHelper.counter;
      syncHelper.signalCompletion();
   });

   events.resize(events.capacity() + 1);   // reallocates, so the event moves
   events[0]();
   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(1, syncHelper.counter);

   sub.reset();
   EXPECT_TRUE(events[0].empty());
}

/// A moved-from AsyncEvent has no handlers and may be used again
TEST(TestEventEmitterAsync, MovedFromEventIsUsable)
{
   syncHelper.reset();
   AsyncEvent<void()> evt1;
   const auto sub1 = evt1.subscribe(+[]() {});
   AsyncEvent<void()> evt2 { std::move(evt1) };
   // NOLINTNEXTLINE(bugprone-use-after-move) - the moved-from event is used again
   EXPECT_TRUE(evt1.empty());
   const auto sub2 = evt1.subscribe(+[]() {
      ++syncHelper.counter;
      syncHelper.signalCompletion();
   });

   evt1();
   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(1, syncHelper.counter);
   EXPECT_EQ(1, evt2.numHandlers());
}

/// <summary>
/// Test move assignment of AsyncEvent
/// Validates that move assignment transfers all handlers correctly
/// </summary>
TEST(TestEventEmitterAsync, MoveAssignment)
{
   syncHelper.reset();
   AsyncEvent<void()> evt1;
   AsyncEvent<void()> evt2;

   // Add handlers to evt1; they run in either order, so whichever counts last signals
   auto sub1 = evt1.subscribe(+[]() {
      ++syncHelper.counter;
      if (syncHelper.counter >= 2) {
         syncHelper.signalCompletion();
      }
   });
   auto sub2 = evt1.subscribe(+[]() {
      ++syncHelper.counter;
      if (syncHelper.counter >= 2) {
         syncHelper.signalCompletion();
      }
   });
   EXPECT_EQ(2, evt1.numHandlers());

   // Add different handler to evt2
   const auto sub3 = evt2.subscribe(+[]() { syncHelper.counter += 100; });
   EXPECT_EQ(1, evt2.numHandlers());

   // Move assign evt1 to evt2
   evt2 = std::move(evt1);

   // evt2 should now have evt1's handlers
   EXPECT_EQ(2, evt2.numHandlers());

   // evt1 should be empty (moved-from state)
   // NOLINTNEXTLINE(bugprone-use-after-move) - checks the moved-from state
   EXPECT_TRUE(evt1.empty());

   // evt2 should work correctly with evt1's original handlers
   evt2();

   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(2, syncHelper.counter);   // Should be 2, not 102

   // Test self-move-assignment (edge case)
   syncHelper.reset();

   // Recreate handlers for evt2 since we need to test self-move
   sub1.reset();
   sub2.reset();
   const auto sub4 = evt2.subscribe(+[]() {
      ++syncHelper.counter;
      syncHelper.signalCompletion();
   });

   auto& ref = evt2;
   evt2 = std::move(ref);
   EXPECT_EQ(1, evt2.numHandlers());

   evt2();
   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(1, syncHelper.counter);
}

/// <summary>
/// Test basic async event emission
/// Validates that the handler runs on the thread pool
/// </summary>
TEST(TestEventEmitterAsync, BasicAsyncEmission)
{
   syncHelper.reset();
   AsyncEvent<void()> evt;

   const auto sub = evt.subscribe(&freeHandlerWithSync);
   EXPECT_EQ(1, evt.numHandlers());

   evt();

   // Wait for handler to complete
   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(1, syncHelper.counter);
}

/// <summary>
/// Test multiple async handlers
/// Validates all handlers are called asynchronously and modify the shared value
/// Note: Handlers may run at the same time; each adds its value before it counts itself
/// </summary>
TEST(TestEventEmitterAsync, MultipleAsyncHandlers)
{
   syncHelper.reset();
   AsyncEvent<void()> evt;

   // Add multiple handlers that modify the value
   const auto sub1 = evt.subscribe(+[]() {
      syncHelper.value.fetch_add(1);
      ++syncHelper.counter;
      if (syncHelper.counter >= 3) {
         syncHelper.signalCompletion();
      }
   });

   const auto sub2 = evt.subscribe(+[]() {
      syncHelper.value.fetch_add(10);
      ++syncHelper.counter;
      if (syncHelper.counter >= 3) {
         syncHelper.signalCompletion();
      }
   });

   const auto sub3 = evt.subscribe(+[]() {
      syncHelper.value.fetch_add(100);
      ++syncHelper.counter;
      if (syncHelper.counter >= 3) {
         syncHelper.signalCompletion();
      }
   });

   EXPECT_EQ(3, evt.numHandlers());

   // Emit event
   evt();

   // Wait for all handlers to complete
   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(3, syncHelper.counter);   // All 3 handlers called
   EXPECT_EQ(111, syncHelper.value);   // 1 + 10 + 100 = 111
}

/// <summary>
/// reset() returns only after the handler running on the pool has completed
/// </summary>
TEST(TestEventEmitterAsync, ResetWaitsForRunningHandler)
{
   const ResetWaitWatch watch;
   AsyncEvent<void(Payload, std::shared_ptr<std::latch>, std::shared_ptr<std::latch>)> evt;
   const auto handler = std::make_shared<AsyncHandler>();
   auto value = std::make_shared<std::atomic<int>>(0);
   auto startedLatch = std::make_shared<std::latch>(1);
   auto proceedLatch = std::make_shared<std::latch>(1);
   std::atomic<bool> resetReturned { false };

   auto sub = evt.subscribe(handler, &AsyncHandler::onEventWithLatches);
   evt(value, startedLatch, proceedLatch);
   startedLatch->wait();

   JoiningThread resetter([&sub, &resetReturned]() {
      sub.reset();
      resetReturned = true;
   });

   EXPECT_TRUE(watch.resetWaits());
   EXPECT_FALSE(resetReturned);

   proceedLatch->count_down();
   resetter.join();

   EXPECT_EQ(1, handler->callCount);
   EXPECT_EQ(1, payload(value));
}

/// reset() waits for the call in progress only, not for the emissions queued behind it
TEST(TestEventEmitterAsync, ResetDuringBacklogWaitsForCallInProgressOnly)
{
   AsyncEvent<void()> evt;
   std::latch firstStarted { 1 };
   std::latch firstProceed { 1 };
   std::atomic<int> calls { 0 };
   auto sub = evt.subscribe([&firstStarted, &firstProceed, &calls]() {
      if (++calls == 1) {
         firstStarted.count_down();
         firstProceed.wait();
      }
   });
   constexpr int numQueued = 1000;
   for (int i = 0; i < numQueued; ++i) {
      evt();
   }
   firstStarted.wait();

   JoiningThread resetter([&sub]() { sub.reset(); });
   const bool disconnected = waitUntil([&evt]() { return evt.empty(); });
   firstProceed.count_down();
   resetter.join();

   EXPECT_TRUE(disconnected);
   EXPECT_EQ(1, calls);
}

namespace
{
// Subscribes to an AsyncEvent, tracked, and to an Event; resets both in its destructor
class MixedReceiver : public std::enable_shared_from_this<MixedReceiver>
{
public:
   struct State
   {
      std::latch asyncStarted { 1 };
      std::latch asyncProceed { 1 };
      std::latch syncStarted { 1 };
      std::latch syncProceed { 1 };
      std::atomic<bool> destroyed { false };

      // Rule of 6 - not copyable or movable (latches)
      State() = default;
      State(const State&) = delete;
      State& operator=(const State&) = delete;
      State(State&&) = delete;
      State& operator=(State&&) = delete;
      ~State() = default;
   };

   explicit MixedReceiver(std::shared_ptr<State> state) : myState(std::move(state)) {}

   ~MixedReceiver()
   {
      myAsyncSubscription.reset();
      mySyncSubscription.reset();
      myState->destroyed = true;
   }

   MixedReceiver(const MixedReceiver&) = delete;
   MixedReceiver& operator=(const MixedReceiver&) = delete;
   MixedReceiver(MixedReceiver&&) = delete;
   MixedReceiver& operator=(MixedReceiver&&) = delete;

   void subscribe(AsyncEvent<void()>& asyncEvt, Event<void()>& syncEvt)
   {
      myAsyncSubscription = asyncEvt.subscribe(this, &MixedReceiver::onAsync);
      // Captures the state, not the receiver: a defect must not turn into a use after free here
      mySyncSubscription = syncEvt.subscribe([state = myState]() {
         state->syncStarted.count_down();
         state->syncProceed.wait();
      });
   }

private:
   void onAsync()
   {
      myState->asyncStarted.count_down();
      myState->asyncProceed.wait();
   }

   std::shared_ptr<State> myState;
   Subscription myAsyncSubscription;
   Subscription mySyncSubscription;
};
}   // namespace

/// A receiver whose last owner lets go while a tracked call runs is destroyed after that call, outside
/// any handler: the reset of its Event subscription waits for the Event's call on another thread
TEST(TestEventEmitterAsync, TrackedReceiverReleasedDuringCallIsDestroyedOutsideIt)
{
   const ResetWaitWatch watch;
   AsyncEvent<void()> asyncEvt;
   Event<void()> syncEvt;
   const auto state = std::make_shared<MixedReceiver::State>();
   auto receiver = std::make_shared<MixedReceiver>(state);
   receiver->subscribe(asyncEvt, syncEvt);

   asyncEvt();
   state->asyncStarted.wait();
   JoiningThread emitter([&syncEvt]() { syncEvt(); });
   state->syncStarted.wait();

   receiver.reset();   // outside any handler; the tracked call keeps the receiver
   state->asyncProceed.count_down();

   // A destruction finishing now would free the receiver under the Event's call
   EXPECT_TRUE(watch.resetWaits());
   EXPECT_FALSE(state->destroyed);

   state->syncProceed.count_down();
   emitter.join();
   EXPECT_TRUE(waitUntil([&state] { return state->destroyed.load(); }));
}

/// <summary>
/// A handler running on the pool may reset its own Subscription
/// </summary>
TEST(TestEventEmitterAsync, ResetFromWithinHandler)
{
   syncHelper.reset();
   AsyncEvent<void()> evt;
   std::atomic<int> tasksPosted { 0 };
   const auto countingPool = [&tasksPosted](Task task) {
      ++tasksPosted;
      Internal::postToThreadPool(std::move(task));
   };
   Subscription sub;

   // Subscribed before the first emission, so the handler is the only one touching sub meanwhile
   sub = evt.subscribe(
      [&sub]() {
         ++syncHelper.counter;
         sub.reset();
         syncHelper.signalCompletion();
      },
      countingPool);

   evt();
   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_TRUE(evt.empty());

   // Further emissions do not reach the handler
   evt();
   EXPECT_EQ(1, tasksPosted);
   EXPECT_EQ(1, syncHelper.counter);
}

/// <summary>
/// Test receiver destroyed AFTER handler runs successfully
/// Validates normal case where the receiver outlives the async operation
/// </summary>
TEST(TestEventEmitterAsync, ResetAfterHandlerRuns)
{
   ManualExecutor manual;
   AsyncEvent<void(Payload)> evt;
   auto value = std::make_shared<std::atomic<int>>(0);

   const auto handler = std::make_shared<AsyncHandler>();
   auto sub = evt.subscribe(handler, &AsyncHandler::onEvent, manual.executor());

   evt(value);
   EXPECT_EQ(1U, manual.runAll());

   // Handler should have executed successfully
   EXPECT_EQ(1, handler->callCount);
   EXPECT_EQ(1, payload(value));

   // Now unsubscribe
   sub.reset();
   EXPECT_EQ(0, evt.numHandlers());

   // Emit again - no handler called
   resetPayload(value);
   evt(value);
   EXPECT_EQ(0U, manual.runAll());
   EXPECT_EQ(0, payload(value));
   EXPECT_EQ(1, handler->callCount);
}

/// <summary>
/// Subscriptions reset at different times are removed, the others keep being called
/// </summary>
TEST(TestEventEmitterAsync, ResetSubscriptionsAreRemoved)
{
   ManualExecutor manual;
   AsyncEvent<void(Payload)> evt;

   const auto handler1 = std::make_shared<AsyncHandler>();
   const auto handler2 = std::make_shared<AsyncHandler>();
   const auto handler3 = std::make_shared<AsyncHandler>();

   auto sub1 = evt.subscribe(handler1, &AsyncHandler::onEvent, manual.executor());
   auto sub2 = evt.subscribe(handler2, &AsyncHandler::onEvent, manual.executor());
   auto sub3 = evt.subscribe(handler3, &AsyncHandler::onEvent, manual.executor());
   EXPECT_EQ(3, evt.numHandlers());

   // All handlers work
   auto value = std::make_shared<std::atomic<int>>(0);
   evt(value);
   EXPECT_EQ(3U, manual.runAll());
   EXPECT_EQ(3, payload(value));
   EXPECT_EQ(1, handler1->callCount);
   EXPECT_EQ(1, handler2->callCount);
   EXPECT_EQ(1, handler3->callCount);

   // Unsubscribe first handler
   sub1.reset();
   EXPECT_EQ(2, evt.numHandlers());

   evt(value);
   EXPECT_EQ(2U, manual.runAll());
   EXPECT_EQ(5, payload(value));
   EXPECT_EQ(1, handler1->callCount);   // not called again
   EXPECT_EQ(2, handler2->callCount);
   EXPECT_EQ(2, handler3->callCount);

   // Unsubscribe second handler
   sub2.reset();
   evt(value);
   EXPECT_EQ(1U, manual.runAll());
   EXPECT_EQ(6, payload(value));
   EXPECT_EQ(3, handler3->callCount);   // Only handler3 called
   EXPECT_EQ(1, evt.numHandlers());

   // Unsubscribe last handler
   sub3.reset();
   resetPayload(value);
   evt(value);
   EXPECT_EQ(0U, manual.runAll());

   EXPECT_TRUE(evt.empty());
   EXPECT_EQ(0, payload(value));   // no handler called
}

/// <summary>
/// Test exception handling in async handlers - member function throws
/// Exceptions should be logged but not rethrown (thread pool must remain stable)
/// </summary>
TEST(TestEventEmitterAsync, ExceptionHandling_MemberFunction)
{
   syncHelper.reset();
   AsyncEvent<void()> evt;
   const auto handler = std::make_shared<AsyncHandler>();

   // Add throwing handler
   const auto sub1 = evt.subscribe(handler, &AsyncHandler::onEventThrows);

   // Add normal handler after throwing one
   const auto sub2 = evt.subscribe(+[]() {
      ++syncHelper.counter;
      syncHelper.signalCompletion();
   });

   EXPECT_EQ(2, evt.numHandlers());

   // Emit event - should NOT throw (async)
   EXPECT_NO_THROW(evt());

   // Handlers run in either order; wait for both
   ASSERT_TRUE(syncHelper.waitForCompletion());
   ASSERT_TRUE(waitUntil([&handler] { return handler->callCount == 1; }));

   // Both handlers should have been called (exception logged, not propagated)
   EXPECT_EQ(1, syncHelper.counter);
}

/// <summary>
/// Test exception handling with free function handler
/// Validates exceptions from free functions are also handled safely
/// </summary>
TEST(TestEventEmitterAsync, ExceptionHandling_FreeFunction)
{
   syncHelper.reset();
   AsyncEvent<void(Payload)> evt;
   auto value = std::make_shared<std::atomic<int>>(0);

   // Add free function that throws
   const auto sub1 = evt.subscribe(&freeHandlerThrows);

   // Add normal handler before throwing one
   const auto sub2 = evt.subscribe(&freeHandler);

   // Add handler that signals completion
   const auto sub3 = evt.subscribe(+[](Payload val) {
      *val += 10;
      ++syncHelper.counter;
      syncHelper.signalCompletion();
   });

   EXPECT_EQ(3, evt.numHandlers());

   // Emit event - should NOT throw (async)
   EXPECT_NO_THROW(evt(value));

   // All handlers should have been called despite exception
   // freeHandler adds 3 (+1), lambda adds 10 (+10)
   // freeHandlerThrows doesn't modify value before throwing
   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_TRUE(waitForPayload(value, 13));
   EXPECT_EQ(1, syncHelper.counter);
}

/// <summary>
/// An exception not derived from std::exception is logged; later handlers still run, and the pool survives
/// </summary>
TEST(TestEventEmitterAsync, ExceptionHandling_NonStdException)
{
   syncHelper.reset();
   AsyncEvent<void()> evt;
   const auto sub1 = evt.subscribe(+[]() { throw 42; });   // NOLINT(bugprone-std-exception-baseclass)
   const auto sub2 = evt.subscribe(+[]() {
      ++syncHelper.counter;
      syncHelper.signalCompletion();
   });

   EXPECT_NO_THROW(evt());
   ASSERT_TRUE(syncHelper.waitForCompletion());

   syncHelper.done = false;
   evt();
   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(2, syncHelper.counter);
}

/// An exception thrown on the pool reaches the exception hook
TEST(TestEventEmitterAsync, ExceptionHookReceivesHandlerException)
{
   static std::atomic<int> hookCalls { 0 };
   hookCalls = 0;
   // Counts its own report only: a pool thread may still report for an earlier test
   const auto previous = setExceptionHook(+[](const std::exception_ptr& exc) {
      try {
         std::rethrow_exception(exc);
      }
      catch (const std::exception& e) {
         if (std::string_view(e.what()).find("hook test failure") != std::string_view::npos) ++hookCalls;
      }
      catch (...) {   // NOLINT(bugprone-empty-catch)
      }
   });
   {
      AsyncEvent<void()> evt;
      const auto sub = evt.subscribe(+[]() { throw std::runtime_error("hook test failure"); });

      evt();
      EXPECT_TRUE(waitUntil([] { return hookCalls == 1; }));
   }
   setExceptionHook(previous);
}

/// <summary>
/// Test non-blocking emission
/// Validates that an emission returns without waiting for the handler
/// </summary>
TEST(TestEventEmitterAsync, NonBlockingEmission)
{
   AsyncEvent<void()> evt;
   std::atomic<bool> emissionReturned { false };
   std::atomic<bool> handlerSawReturn { false };

   const auto sub = evt.subscribe([&emissionReturned, &handlerSawReturn]() {
      handlerSawReturn = waitUntil([&emissionReturned]() { return emissionReturned.load(); });
   });

   evt();
   emissionReturned = true;

   EXPECT_TRUE(waitUntil([&handlerSawReturn]() { return handlerSawReturn.load(); }));
}

/// <summary>
/// Test mixed handler types (free function + member function)
/// Verifies all handler types work together and modify the value correctly
/// </summary>
TEST(TestEventEmitterAsync, MixedHandlerTypes)
{
   syncHelper.reset();
   AsyncEvent<void(Payload)> evt;
   auto value = std::make_shared<std::atomic<int>>(0);

   // Free function lambda
   const auto sub1 = evt.subscribe(+[](Payload val) {
      *val += 1;
      ++syncHelper.counter;
      if (syncHelper.counter >= 3) {
         syncHelper.signalCompletion();
      }
   });

   // Member function handler
   class TestHandler
   {
   public:
      std::atomic<int> callCount { 0 };

      void onEvent(Payload val)
      {
         *val += 1;
         ++callCount;
         ++syncHelper.counter;
         if (syncHelper.counter >= 3) {
            syncHelper.signalCompletion();
         }
      }

      // Rule of 6
      TestHandler() = default;
      TestHandler(const TestHandler&) = delete;   // Not copyable/movable - holds std::atomic
      TestHandler& operator=(const TestHandler&) = delete;
      TestHandler(TestHandler&&) noexcept = delete;
      TestHandler& operator=(TestHandler&&) noexcept = delete;
      ~TestHandler() = default;
   };

   const auto handler = std::make_shared<TestHandler>();
   const auto sub2 = evt.subscribe(handler, &TestHandler::onEvent);

   // Another lambda
   const auto sub3 = evt.subscribe(+[](Payload val) {
      *val += 10;
      ++syncHelper.counter;
      if (syncHelper.counter >= 3) {
         syncHelper.signalCompletion();
      }
   });

   EXPECT_EQ(3, evt.numHandlers());

   evt(value);

   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(3, syncHelper.counter);   // All handlers called
   EXPECT_EQ(1, handler->callCount);
   EXPECT_EQ(12, payload(value));   // 1 + 1 + 10 = 12
}

/// <summary>
/// Test const-correctness of async emission
/// Validates const methods can emit async events
/// </summary>
TEST(TestEventEmitterAsync, ConstAsyncEmission)
{
   class EventSource
   {
   public:
      EventSource() = default;
      EventSource(const EventSource& obj) = delete;
      EventSource& operator=(const EventSource& rhs) = delete;
      EventSource(EventSource&& obj) noexcept = default;
      EventSource& operator=(EventSource&& rhs) = default;
      ~EventSource() = default;

      AsyncEvent<void()> valueChanged;

      // Const method emits async event (logically const)
      void notifyObserversAsync() const
      {
         valueChanged();   // Should compile (mutable members)
      }
   };

   syncHelper.reset();
   EventSource source;

   const auto sub = source.valueChanged.subscribe(+[]() {
      ++syncHelper.counter;
      syncHelper.signalCompletion();
   });
   source.notifyObserversAsync();

   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(1, syncHelper.counter);
}

/// <summary>
/// Test emitter destroyed before handlers execute
/// Validates handlers have independent lifetime (copied into lambda)
/// </summary>
TEST(TestEventEmitterAsync, EmitterDestroyedBeforeHandlerRuns)
{
   syncHelper.reset();
   const auto handler = std::make_shared<AsyncHandler>();

   // Use latch to ensure emitter is destroyed before handler proceeds
   auto handlerStartLatch = std::make_shared<std::latch>(1);
   auto emitterDestroyedLatch = std::make_shared<std::latch>(1);

   // Outlives the emitter: resetting it would wait for the handler, which waits for the emitter's end
   // ReSharper disable once CppTooWideScope
   // ReSharper disable once CppJoinDeclarationAndAssignment
   Subscription sub;
   {
      AsyncEvent<void(Payload, std::shared_ptr<std::latch>, std::shared_ptr<std::latch>)> evt;
      sub = evt.subscribe([&handler](Payload val, std::shared_ptr<std::latch> startLatch,
                                     std::shared_ptr<std::latch> destroyedLatch) {
         // Signal we've started, then wait for emitter to be destroyed
         startLatch->count_down();
         destroyedLatch->wait();

         handler->onEvent(val);
         syncHelper.signalCompletion();
      });

      auto value = std::make_shared<std::atomic<int>>(0);
      evt(value, handlerStartLatch, emitterDestroyedLatch);

      // Wait for handler to start (ensuring it's in the thread pool)
      handlerStartLatch->wait();
   }   // evt destroyed here

   // Now allow handler to proceed
   emitterDestroyedLatch->count_down();

   // Handler should still execute (subscriptions copied into async task)
   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(1, handler->callCount);   // Handler executed successfully
}

/// <summary>
/// Test subscription/unsubscription
/// Validates subscribe/unsubscribe operations work correctly
/// </summary>
TEST(TestEventEmitterAsync, SubscriptionManagement)
{
   AsyncEvent<void(Payload)> evt;

   const auto handler1 = std::make_shared<AsyncHandler>();
   const auto handler2 = std::make_shared<AsyncHandler>();

   // Subscribe
   auto sub1 = evt.subscribe(handler1, &AsyncHandler::onEvent);
   auto sub2 = evt.subscribe(handler2, &AsyncHandler::onEvent);
   EXPECT_EQ(2, evt.numHandlers());

   // Emit
   auto value = std::make_shared<std::atomic<int>>(0);
   evt(value);
   EXPECT_TRUE(waitForPayload(value, 2));
   EXPECT_EQ(1, handler1->callCount);
   EXPECT_EQ(1, handler2->callCount);

   // Unsubscribe first handler
   sub1.reset();
   EXPECT_EQ(1, evt.numHandlers());

   // Emit again
   evt(value);
   EXPECT_TRUE(waitForPayload(value, 3));
   EXPECT_EQ(1, handler1->callCount);   // Not called again
   EXPECT_EQ(2, handler2->callCount);   // Called again

   // Unsubscribe the other one
   sub2.reset();
   EXPECT_TRUE(evt.empty());
}

/// <summary>
/// Test empty event emission
/// Validates emitting event with no handlers doesn't crash
/// </summary>
TEST(TestEventEmitterAsync, EmptyEventEmission)
{
   AsyncEvent<void()> evt;
   EXPECT_TRUE(evt.empty());

   EXPECT_NO_THROW(evt());
}

/// <summary>
/// Test rapid consecutive emissions
/// Validates multiple emissions work correctly
/// </summary>
TEST(TestEventEmitterAsync, RapidConsecutiveEmissions)
{
   AsyncEvent<void(Payload)> evt;
   const auto handler = std::make_shared<AsyncHandler>();
   const auto sub = evt.subscribe(handler, &AsyncHandler::onEvent);

   // Emit multiple times rapidly
   auto value = std::make_shared<std::atomic<int>>(0);
   constexpr int numEmissions = 100;
   for (int i = 0; i < numEmissions; ++i) {
      evt(value);
   }

   // All emissions should have been processed
   EXPECT_TRUE(waitForPayload(value, numEmissions)) << "not every emission reached the payload";
   EXPECT_EQ(numEmissions, handler->callCount);
   EXPECT_EQ(numEmissions, payload(value));
}

/// <summary>
/// Each handler receives the emissions in the order they were emitted
/// </summary>
TEST(TestEventEmitterAsync, DeliveriesInEmissionOrderPerHandler)
{
   AsyncEvent<void(int)> evt;
   constexpr size_t numEmissions = 500;
   constexpr size_t numHandlers = 3;
   std::mutex resultMutex;
   std::condition_variable resultCv;
   std::array<std::vector<int>, numHandlers> received;

   std::vector<Subscription> subs;
   subs.reserve(received.size());
   for (auto& sequence : received) {
      subs.push_back(evt.subscribe([&sequence, &resultMutex, &resultCv](int v) {
         std::lock_guard lock(resultMutex);
         sequence.push_back(v);
         resultCv.notify_all();
      }));
   }

   for (size_t i = 0; i < numEmissions; i++) {
      ROSE_EVENTS_SUPPRESS_WARNINGNR(26472)   // i < numEmissions fits into int
      evt(static_cast<int>(i));
   }

   std::unique_lock lock(resultMutex);
   ASSERT_TRUE(resultCv.wait_for(lock, WaitLimit, [&received] {
      return std::ranges::all_of(received,
                                 [](const auto& sequence) { return sequence.size() == numEmissions; });
   }));

   std::vector<int> expected(numEmissions);
   std::iota(expected.begin(), expected.end(), 0);
   for (const auto& sequence : received) {
      EXPECT_EQ(expected, sequence);
   }
}

namespace
{
// Several threads emit one event at the same time; expects all handlers to receive the same sequence
template <class T, class MakeArgument>
void expectCommonOrder(MakeArgument makeArgument)
{
   constexpr int numEmitters = 4;
   constexpr int emissionsPerThread = 500;
   constexpr size_t numEmissions = size_t { numEmitters } * emissionsPerThread;

   // An AsyncEvent never calls a handler concurrently with itself, so each sequence needs no lock.
   // Declared before the event's subscriptions, which wait for running handlers when they go.
   std::array<std::vector<T>, 3> received;
   std::atomic<size_t> numReceived { 0 };

   AsyncEvent<void(T)> evt;
   std::vector<Subscription> subs;
   subs.reserve(received.size());
   for (auto& sequence : received) {
      sequence.reserve(numEmissions);
      subs.push_back(evt.subscribe([&sequence, &numReceived](T value) {
         sequence.push_back(std::move(value));
         ++numReceived;
      }));
   }

   {
      std::latch start(numEmitters);
      std::vector<JoiningThread> emitters;
      emitters.reserve(numEmitters);
      for (int thread = 0; thread < numEmitters; ++thread) {
         emitters.emplace_back([&evt, &start, &makeArgument, thread]() {
            start.arrive_and_wait();
            for (int i = 0; i < emissionsPerThread; ++i) {
               evt(makeArgument((thread * emissionsPerThread) + i));
            }
         });
      }
   }

   ASSERT_TRUE(waitUntil([&] { return numReceived == numEmissions * received.size(); }));
   EXPECT_EQ(received[0], received[1]);
   EXPECT_EQ(received[0], received[2]);
}
}   // namespace

/// <summary>
/// All handlers receive the emissions of several threads in the same order.
/// Trivially copyable arguments are queued on a path of their own.
/// </summary>
TEST(TestEventEmitterAsync, ConcurrentEmissionsReachAllHandlersInSameOrder)
{
   expectCommonOrder<int>([](const int value) { return value; });
}

/// <summary>
/// The same order also holds for arguments that are copied before they are queued
/// </summary>
TEST(TestEventEmitterAsync, ConcurrentEmissionsOfCopiedArgumentsReachAllHandlersInSameOrder)
{
   expectCommonOrder<std::string>([](const int value) { return std::to_string(value); });
}

/// <summary>
/// A handler blocked on the pool does not delay the other handlers of the same event
/// </summary>
TEST(TestEventEmitterAsync, BlockedHandlerDoesNotDelayOthers)
{
   if (std::thread::hardware_concurrency() < 2) {
      GTEST_SKIP() << "Needs a thread pool of at least two threads";
   }

   AsyncEvent<void()> evt;
   std::latch blockedStarted(1);
   std::latch release(1);
   std::atomic<bool> otherCalled { false };

   const auto blockedSub = evt.subscribe([&blockedStarted, &release]() {
      blockedStarted.count_down();
      release.wait();
   });
   const auto otherSub = evt.subscribe([&otherCalled]() {
      otherCalled = true;
      syncHelper.signalCompletion();
   });

   syncHelper.reset();
   evt();
   blockedStarted.wait();

   const bool completed = syncHelper.waitForCompletion();
   release.count_down();

   EXPECT_TRUE(completed) << "The other handler waited for the blocked one";
   EXPECT_TRUE(otherCalled);
}

/// <summary>
/// Arguments are converted to the parameter types when the event is emitted, not when the
/// handler runs: a buffer the caller reuses afterward does not change what the handler receives
/// </summary>
TEST(TestEventEmitterAsync, ArgumentsConvertedAtEmission)
{
   AsyncEvent<void(std::string)> evt;
   std::latch release(1);
   std::mutex resultMutex;
   std::vector<std::string> received;

   const auto sub = evt.subscribe([&release, &resultMutex, &received](std::string v) {
      if (v == "gate") {
         release.wait();
      }
      std::lock_guard lock(resultMutex);
      received.push_back(std::move(v));
      if (received.size() == 2) {
         syncHelper.signalCompletion();
      }
   });

   syncHelper.reset();
   evt("gate");   // Blocks the handler, so the next delivery stays queued

   char buffer[] = "original";   // NOLINT(cppcoreguidelines-avoid-c-arrays) - the event takes a char*
   ROSE_EVENTS_SUPPRESS_WARNINGNR(26485)
   evt(buffer);
   std::ranges::fill(std::span(buffer).first(sizeof(buffer) - 1), 'x');
   release.count_down();

   ASSERT_TRUE(syncHelper.waitForCompletion());
   std::lock_guard lock(resultMutex);
   EXPECT_EQ((std::vector<std::string> { "gate", "original" }), received);
}

/// <summary>
/// A const T& parameter refers to the copy made at emission: the caller may change or destroy
/// its object while the delivery is still queued
/// </summary>
TEST(TestEventEmitterAsync, ConstReferenceArgumentRefersToCopy)
{
   AsyncEvent<void(const std::string&)> evt;
   std::latch release(1);
   std::mutex resultMutex;
   std::vector<std::string> received;

   const auto sub = evt.subscribe([&release, &resultMutex, &received](const std::string& v) {
      if (v == "gate") {
         release.wait();
      }
      std::lock_guard lock(resultMutex);
      received.push_back(v);
      if (received.size() == 2) {
         syncHelper.signalCompletion();
      }
   });

   syncHelper.reset();
   evt("gate");   // Blocks the handler, so the next delivery stays queued

   auto text = std::make_unique<std::string>("original");
   evt(*text);
   *text = "changed";
   text.reset();
   release.count_down();

   ASSERT_TRUE(syncHelper.waitForCompletion());
   std::lock_guard lock(resultMutex);
   EXPECT_EQ((std::vector<std::string> { "gate", "original" }), received);
}

/// <summary>
/// Test with complex parameter types
/// Validates std::string parameter work correctly
/// </summary>
TEST(TestEventEmitterAsync, ComplexParameterTypes)
{
   syncHelper.reset();
   AsyncEvent<void(std::string)> evt;

   const auto sub = evt.subscribe(+[](std::string text) {
      ++syncHelper.counter;
      ROSE_EVENTS_SUPPRESS_WARNINGNR(26472)   // a short test string
      syncHelper.value = static_cast<int>(text.size());
      syncHelper.signalCompletion();
   });

   std::string text = "Hello";
   evt(text);

   ASSERT_TRUE(syncHelper.waitForCompletion());
   EXPECT_EQ(1, syncHelper.counter);
   EXPECT_EQ(text.size(), syncHelper.value);
}

/// <summary>
/// A tracked handler needs an object owned by a shared_ptr: otherwise it would never be called
/// </summary>
TEST(TestEventEmitterAsync, TrackedHandlerRejectsUnownedObject)
{
   // weak_from_this() of an object on the stack, as in a constructor, is empty
   struct Unowned : std::enable_shared_from_this<Unowned>
   {
      // ReSharper disable once CppMemberFunctionMayBeStatic
      void onEvent() {}
   };
   Unowned unowned;
   AsyncEvent<void()> evt;
   EXPECT_THROW(static_cast<void>(evt.subscribe(unowned.weak_from_this(), &Unowned::onEvent)),
                std::logic_error);
}

/// subscribe(this, &Class::method) calls the member of an object owned by a shared_ptr
TEST(TestEventEmitterAsync, AsyncHandlerCallsMemberFunction)
{
   SelfTrackingHandler::EventType evt;
   const auto receiver = std::make_shared<SelfTrackingHandler>();
   const auto sub = receiver->subscribeMember(evt);
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_TRUE(waitForPayload(value, 1));
}

/// subscribe(this, lambda) passes the object to the lambda, which captures nothing
TEST(TestEventEmitterAsync, AsyncHandlerCallsLambdaWithObject)
{
   SelfTrackingHandler::EventType evt;
   const auto receiver = std::make_shared<SelfTrackingHandler>();
   const auto sub = receiver->subscribeLambda(evt);
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_TRUE(waitForPayload(value, 1));
}

/// A const member function and a generic lambda are accepted as well
TEST(TestEventEmitterAsync, AsyncHandlerAcceptsConstMemberAndGenericLambda)
{
   SelfTrackingHandler::EventType evt;
   const auto receiver = std::make_shared<SelfTrackingHandler>();
   const auto sub1 = evt.subscribe(receiver.get(), &SelfTrackingHandler::onEventConst);
   const auto sub2 = evt.subscribe(receiver.get(), [](auto& self, auto val) { self.onEvent(val); });
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_TRUE(waitForPayload(value, 11));
}

/// Without a shared_ptr owning the object, as in its constructor, the handler would never be called
TEST(TestEventEmitterAsync, AsyncHandlerRejectsUnownedObject)
{
   SelfTrackingHandler unowned;
   SelfTrackingHandler::EventType evt;

   EXPECT_THROW(static_cast<void>(evt.subscribe(&unowned, &SelfTrackingHandler::onEvent)), std::logic_error);
   EXPECT_THROW(static_cast<void>(evt.subscribe(&unowned, [](SelfTrackingHandler&, Payload) {})),
                std::logic_error);
}

/// A null object is rejected as well
TEST(TestEventEmitterAsync, AsyncHandlerRejectsNullObject)
{
   SelfTrackingHandler* none = nullptr;
   SelfTrackingHandler::EventType evt;

   EXPECT_THROW(static_cast<void>(evt.subscribe(none, &SelfTrackingHandler::onEvent)), std::logic_error);
}

/// The class naming enable_shared_from_this may be a base of the object's class
TEST(TestEventEmitterAsync, AsyncHandlerTracksThroughInheritedSharedFromThis)
{
   AsyncEvent<void(Payload)> evt;
   const auto receiver = std::make_shared<DerivedHandler>();
   const auto sub = evt.subscribe(receiver.get(), &DerivedHandler::onEvent);
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_TRUE(waitForPayload(value, 1));
}

/// subscribe(weak_ptr, lambda) tracks an object whose class does not derive from enable_shared_from_this
TEST(TestEventEmitterAsync, TrackedLambdaCallsObject)
{
   AsyncEvent<void(Payload)> evt;
   const auto receiver = std::make_shared<AsyncHandler>();
   const auto sub = evt.subscribe(std::weak_ptr(receiver),
                                  [](AsyncHandler& self, Payload val) { self.onEvent(std::move(val)); });
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_TRUE(waitForPayload(value, 1));
   EXPECT_EQ(1, receiver->callCount);
}

/// subscribe() tracks an object through its shared_ptr or weak_ptr;
/// its class need not derive from enable_shared_from_this
TEST(TestEventEmitterAsync, SubscribeTracksThroughSharedOrWeakPtr)
{
   AsyncEvent<void(Payload)> evt;
   const auto receiver = std::make_shared<AsyncHandler>();
   const auto sub1 = evt.subscribe(receiver, &AsyncHandler::onEvent);
   const auto sub2 = evt.subscribe(std::weak_ptr(receiver), &AsyncHandler::onEvent);
   const auto sub3 =
      evt.subscribe(receiver, [](AsyncHandler& self, Payload val) { self.onEvent(std::move(val)); });
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_TRUE(waitForPayload(value, 3));
   EXPECT_EQ(3, receiver->callCount);
}

/// The handler does not keep the object alive, and is skipped once it is gone
TEST(TestEventEmitterAsync, SubscriptionThroughSharedPtrDoesNotOwnObject)
{
   ManualExecutor manual;
   AsyncEvent<void(Payload)> evt;
   auto receiver = std::make_shared<AsyncHandler>();
   const std::weak_ptr observer(receiver);
   const auto sub = evt.subscribe(receiver, &AsyncHandler::onEvent, manual.executor());
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);
   receiver.reset();
   EXPECT_TRUE(observer.expired());
   manual.runAll();

   EXPECT_EQ(0, payload(value));
}

/// A pointer that holds no object cannot be tracked
TEST(TestEventEmitterAsync, SubscribeRejectsEmptyPointers)
{
   AsyncEvent<void(Payload)> evt;
   EXPECT_THROW(static_cast<void>(evt.subscribe(std::shared_ptr<AsyncHandler>(), &AsyncHandler::onEvent)),
                std::logic_error);
   EXPECT_THROW(static_cast<void>(evt.subscribe(std::weak_ptr<AsyncHandler>(), &AsyncHandler::onEvent)),
                std::logic_error);
   const auto receiver = std::make_shared<AsyncHandler>();
   ROSE_EVENTS_SUPPRESS_WARNINGNR(26477)   // strange warning: Use 'nullptr' rather than 0 or NULL
   void (AsyncHandler::* const noMethod)(Payload) = nullptr;
   EXPECT_THROW(static_cast<void>(evt.subscribe(receiver, noMethod)), std::logic_error);
}

/// An object reached through weak_ptr<const T> is passed as const T&
TEST(TestEventEmitterAsync, TrackedLambdaOnConstObject)
{
   AsyncEvent<void(Payload)> evt;
   const std::shared_ptr<const AsyncHandler> receiver = std::make_shared<AsyncHandler>();
   const auto sub = evt.subscribe(std::weak_ptr(receiver),
                                  [](const AsyncHandler& self, Payload val) { *val += self.callCount + 5; });
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_TRUE(waitForPayload(value, 5));
}

/// A tracked lambda is skipped once its object is destroyed, though the Subscription is kept
TEST(TestEventEmitterAsync, TrackedLambdaSkipsDestroyedObject)
{
   ManualExecutor manual;
   SelfTrackingHandler::EventType evt;
   auto receiver = std::make_shared<SelfTrackingHandler>();
   const auto sub = evt.subscribe(
      receiver.get(), [](SelfTrackingHandler& self, Payload val) { self.onEvent(std::move(val)); },
      manual.executor());
   auto value = std::make_shared<std::atomic<int>>(0);

   receiver.reset();
   evt(value);

   EXPECT_EQ(1U, manual.runAll());
   EXPECT_EQ(0, payload(value));
   EXPECT_EQ(1, evt.numHandlers());
}

/// A tracked generic lambda is skipped as well once its object is destroyed
TEST(TestEventEmitterAsync, TrackedGenericLambdaSkipsDestroyedObject)
{
   ManualExecutor manual;
   SelfTrackingHandler::EventType evt;
   auto receiver = std::make_shared<SelfTrackingHandler>();
   const auto sub =
      evt.subscribe(receiver.get(), [](auto& self, auto val) { self.onEvent(val); }, manual.executor());
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);
   receiver.reset();

   EXPECT_EQ(1U, manual.runAll());
   EXPECT_EQ(0, payload(value));
}

/// <summary>
/// An object destroyed while its delivery is queued is not called, even with its Subscription
/// still subscribed
/// </summary>
TEST(TestEventEmitterAsync, DestroyedObjectSkipsQueuedDelivery)
{
   ManualExecutor manual;
   AsyncEvent<void(Payload)> evt;
   auto value = std::make_shared<std::atomic<int>>(0);
   auto receiver = std::make_shared<AsyncHandler>();

   // Kept beyond the receiver, so only the tracking can skip the delivery
   const auto sub = evt.subscribe(receiver, &AsyncHandler::onEvent, manual.executor());

   evt(value);
   receiver.reset();

   EXPECT_EQ(1U, manual.runAll());
   EXPECT_EQ(0, payload(value));
}

/// <summary>
/// An object cannot be destroyed while its handler runs: releasing the last owner meanwhile
/// destroys it once the handler returns
/// </summary>
TEST(TestEventEmitterAsync, ObjectKeptAliveWhileHandlerRuns)
{
   struct Receiver : AsyncHandler
   {
      explicit Receiver(std::atomic<bool>& destroyed) : myDestroyed(destroyed) {}
      ~Receiver() { myDestroyed = true; }

      // Rule of 6 - holds a reference
      Receiver(const Receiver&) = delete;
      Receiver& operator=(const Receiver&) = delete;
      Receiver(Receiver&&) noexcept = delete;
      Receiver& operator=(Receiver&&) noexcept = delete;

      std::atomic<bool>& myDestroyed;
   };

   AsyncEvent<void(Payload, std::shared_ptr<std::latch>, std::shared_ptr<std::latch>)> evt;
   std::atomic<bool> destroyed { false };
   auto receiver = std::make_shared<Receiver>(destroyed);
   const auto sub = evt.subscribe(receiver, &AsyncHandler::onEventWithLatches);

   auto value = std::make_shared<std::atomic<int>>(0);
   auto startedLatch = std::make_shared<std::latch>(1);
   auto proceedLatch = std::make_shared<std::latch>(1);
   evt(value, startedLatch, proceedLatch);
   startedLatch->wait();

   receiver.reset();
   EXPECT_FALSE(destroyed);

   proceedLatch->count_down();
   EXPECT_TRUE(waitUntil([&destroyed] { return destroyed.load(); }));
   EXPECT_EQ(1, payload(value));
}

/// <summary>
/// A base class may subscribe a handler that calls into its derived class: no call reaches the
/// object once its destruction has begun, so the derived class needs to know nothing about it
/// </summary>
TEST(TestEventEmitterAsync, DerivedPartNeverCalledDuringDestruction)
{
   class Base : public std::enable_shared_from_this<Base>
   {
   public:
      Base() = default;
      virtual ~Base() = default;

      // Rule of 6 - polymorphic base
      Base(const Base&) = delete;
      Base& operator=(const Base&) = delete;
      Base(Base&&) noexcept = delete;
      Base& operator=(Base&&) noexcept = delete;

      void subscribeTo(AsyncEvent<void()>& evt) { mySub = evt.subscribe(weak_from_this(), &Base::onEvent); }

   protected:
      virtual void hook() = 0;

   private:
      void onEvent() { hook(); }
      Subscription mySub;
   };

   struct Observed
   {
      Observed() = default;
      // Rule of 6 - not copyable or movable (atomics)
      Observed(const Observed&) = delete;
      Observed& operator=(const Observed&) = delete;
      Observed(Observed&&) = delete;
      Observed& operator=(Observed&&) = delete;
      ~Observed() = default;

      std::atomic<int> emissions { 0 };
      std::atomic<int> calls { 0 };
      std::atomic<int> violations { 0 };
      std::atomic<bool> destroyed { false };
   };

   class Derived final : public Base
   {
   public:
      explicit Derived(Observed& observed) : myObserved(observed) {}
      ~Derived() override
      {
         tearingDown = true;
         // A call for one of these emissions would see the derived part ending
         const int seen = myObserved.emissions;
         ROSE_EVENTS_SUPPRESS_WARNINGNR(26447)   // waitUntil does not throw in practice
         (void)waitUntil([this, seen] { return myObserved.emissions >= seen + 5; });
         myObserved.destroyed = true;
      }

      // Rule of 6 - holds a reference
      Derived(const Derived&) = delete;
      Derived& operator=(const Derived&) = delete;
      Derived(Derived&&) noexcept = delete;
      Derived& operator=(Derived&&) noexcept = delete;

   protected:
      void hook() override
      {
         ++myObserved.calls;
         if (tearingDown) {
            ++myObserved.violations;
         }
      }

   private:
      Observed& myObserved;
      std::atomic<bool> tearingDown { false };
   };

   AsyncEvent<void()> evt;
   Observed observed;
   std::shared_ptr<Base> receiver = std::make_shared<Derived>(observed);
   receiver->subscribeTo(evt);

   std::atomic<bool> emitting { true };
   JoiningThread emitter([&evt, &emitting, &observed] {
      while (emitting) {
         evt();
         ++observed.emissions;
         std::this_thread::sleep_for(100us);
      }
   });
   EXPECT_TRUE(waitUntil([&observed] { return observed.calls > 0; }));

   receiver.reset();
   EXPECT_TRUE(waitUntil([&observed] { return observed.destroyed.load(); }));
   emitting = false;
   emitter.join();

   EXPECT_EQ(0, observed.violations);
}

/// <summary>
/// An event built with an executor runs its handlers there, never inside the emission
/// </summary>
TEST(TestEventEmitterAsync, ExecutorRunsHandlers)
{
   ManualExecutor manual;
   AsyncEvent<void(int)> evt;
   std::vector<int> received;
   const auto sub = evt.subscribe([&received](int value) { received.push_back(value); }, manual.executor());

   evt(1);
   EXPECT_TRUE(received.empty());

   EXPECT_EQ(1U, manual.runAll());
   EXPECT_EQ(std::vector { 1 }, received);
}

/// <summary>
/// Each handler's queue posts one task, which runs all emissions queued until then, in order
/// </summary>
TEST(TestEventEmitterAsync, ExecutorGetsOneTaskPerHandlerQueue)
{
   ManualExecutor manual;
   AsyncEvent<void(int)> evt;
   std::vector<int> receivedA;
   std::vector<int> receivedB;
   const auto subA =
      evt.subscribe([&receivedA](int value) { receivedA.push_back(value); }, manual.executor());
   const auto subB =
      evt.subscribe([&receivedB](int value) { receivedB.push_back(value); }, manual.executor());

   evt(1);
   evt(2);
   evt(3);
   EXPECT_EQ(2U, manual.numTasks());

   manual.runAll();
   EXPECT_EQ((std::vector { 1, 2, 3 }), receivedA);
   EXPECT_EQ((std::vector { 1, 2, 3 }), receivedB);
   EXPECT_EQ(0U, manual.numTasks());
}

/// <summary>
/// An emission queued while the task runs is posted to the same executor as a new task
/// </summary>
TEST(TestEventEmitterAsync, ExecutorGetsNewTaskForEmissionDuringHandler)
{
   ManualExecutor manual;
   AsyncEvent<void(int)> evt;
   std::vector<int> received;
   const auto sub = evt.subscribe(
      [&received, &evt](int value) {
         received.push_back(value);
         if (value == 1) {
            evt(2);
         }
      },
      manual.executor());

   evt(1);
   EXPECT_EQ(1U, manual.runAll());
   EXPECT_EQ(std::vector { 1 }, received);
   EXPECT_EQ(1U, manual.numTasks());

   EXPECT_EQ(1U, manual.runAll());
   EXPECT_EQ((std::vector { 1, 2 }), received);
}

/// <summary>
/// The executor is called without the event's lock: it may use the event, here numHandlers(),
/// which takes that lock
/// </summary>
TEST(TestEventEmitterAsync, ExecutorIsCalledWithoutEventLock)
{
   ManualExecutor manual;
   const Executor keep = manual.executor();
   size_t handlersSeenByExecutor = 0;
   AsyncEvent<void(int)> evt;
   std::vector<int> received;
   const auto sub = evt.subscribe([&received](int value) { received.push_back(value); },
                                  [&evt, &handlersSeenByExecutor, keep](Task task) {
                                     handlersSeenByExecutor = evt.numHandlers();
                                     keep(std::move(task));
                                  });

   evt(1);
   EXPECT_EQ(1U, handlersSeenByExecutor);
   EXPECT_EQ(1U, manual.runAll());
   EXPECT_EQ(std::vector { 1 }, received);
}

/// <summary>
/// A handler reset before the executor runs its task is not called
/// </summary>
TEST(TestEventEmitterAsync, ResetBeforeExecutorRunsSkipsHandler)
{
   ManualExecutor manual;
   AsyncEvent<void(int)> evt;
   std::vector<int> received;
   auto sub = evt.subscribe([&received](int value) { received.push_back(value); }, manual.executor());

   evt(1);
   sub.reset();
   manual.runAll();

   EXPECT_TRUE(received.empty());
}

/// <summary>
/// The executor outlives the event in the connections: a queued emission still runs
/// </summary>
TEST(TestEventEmitterAsync, ExecutorRunsEmissionQueuedBeforeEventDestroyed)
{
   ManualExecutor manual;
   std::vector<int> received;
   // Outlives the event: resetting it drops the queued emission
   // ReSharper disable once CppTooWideScope
   // ReSharper disable once CppJoinDeclarationAndAssignment
   Subscription sub;
   {
      AsyncEvent<void(int)> evt;
      sub = evt.subscribe([&received](int value) { received.push_back(value); }, manual.executor());
      evt(1);
   }

   manual.runAll();
   EXPECT_EQ(std::vector { 1 }, received);
}

/// <summary>
/// An empty executor is rejected when the event is built
/// </summary>
TEST(TestEventEmitterAsync, EmptyExecutorThrows)
{
   AsyncEvent<void()> evt;
   EXPECT_THROW((void)evt.subscribe([] {}, Executor {}), std::logic_error);
   EXPECT_TRUE(evt.empty());
}

/// <summary>
/// Moving an event keeps the executor of each subscription
/// </summary>
TEST(TestEventEmitterAsync, MovedEventKeepsExecutorOfSubscription)
{
   ManualExecutor manual;
   AsyncEvent<void(int)> evt1;
   std::vector<int> received;
   const auto sub = evt1.subscribe([&received](int value) { received.push_back(value); }, manual.executor());

   const AsyncEvent<void(int)> evt2(std::move(evt1));
   evt2(1);

   EXPECT_EQ(1U, manual.runAll());
   EXPECT_EQ(std::vector { 1 }, received);
}

/// <summary>
/// Each subscriber chooses its executor: the handlers of one event run where their subscriptions say
/// </summary>
TEST(TestEventEmitterAsync, SubscribersChooseTheirOwnExecutors)
{
   ManualExecutor manualA;
   ManualExecutor manualB;
   AsyncEvent<void(int)> evt;
   std::vector<int> receivedA;
   std::vector<int> receivedB;
   const auto subA =
      evt.subscribe([&receivedA](int value) { receivedA.push_back(value); }, manualA.executor());
   const auto subB =
      evt.subscribe([&receivedB](int value) { receivedB.push_back(value); }, manualB.executor());

   evt(1);

   EXPECT_EQ(1U, manualA.runAll());
   EXPECT_EQ(std::vector { 1 }, receivedA);
   EXPECT_TRUE(receivedB.empty());

   EXPECT_EQ(1U, manualB.runAll());
   EXPECT_EQ(std::vector { 1 }, receivedB);
}

/// <summary>
/// An executor that rejects a task passes the exception to the hook, and the emission still reaches
/// the other handlers; the rejected handler loses the emission, reported to the hook, and the next
/// emission posts again
/// </summary>
TEST(TestEventEmitterAsync, RejectedTaskLosesItsEmission)
{
   static std::atomic<int> hookCalls { 0 };
   hookCalls = 0;
   const auto previous = setExceptionHook(+[](const std::exception_ptr&) { ++hookCalls; });
   {
      ManualExecutor manual;
      AsyncEvent<void(int)> evt;
      std::vector<int> first;
      std::vector<int> second;
      const auto sub1 = evt.subscribe([&first](int value) { first.push_back(value); }, manual.executor());
      const auto sub2 = evt.subscribe([&second](int value) { second.push_back(value); }, manual.executor());

      // Rejects the task of the first handler's queue only
      manual.rejectNext();
      EXPECT_NO_THROW(evt(1));
      EXPECT_EQ(2, hookCalls.load());   // The rejection and the loss
      EXPECT_EQ(1U, manual.runAll());
      EXPECT_TRUE(first.empty());
      EXPECT_EQ(std::vector { 1 }, second);

      evt(2);
      manual.runAll();
      EXPECT_EQ(std::vector { 2 }, first);
      EXPECT_EQ((std::vector { 1, 2 }), second);
   }
   setExceptionHook(previous);
}

namespace
{
// Argument whose copies fail as failMask says: bit 0 stands for the next copy, bit 1 for the one after
struct ThrowingCopy
{
   static inline unsigned failMask { 0 };

   explicit ThrowingCopy(const int val) : value(val) {}
   ~ThrowingCopy() = default;
   ThrowingCopy(const ThrowingCopy& rhs) : value(rhs.value)
   {
      const bool fail = (failMask & 1U) != 0;
      failMask >>= 1U;
      if (fail) throw std::runtime_error("copy failed");
   }
   ThrowingCopy(ThrowingCopy&&) noexcept = default;
   ThrowingCopy& operator=(const ThrowingCopy&) = delete;
   ThrowingCopy& operator=(ThrowingCopy&&) noexcept = delete;

   int value;
};

// Counts the reports to the exception hook and keeps the last message
std::atomic<int> copyHookCalls { 0 };
std::string copyHookMessage;

void recordCopyFailure(const std::exception_ptr& exc)
{
   ++copyHookCalls;
   try {
      std::rethrow_exception(exc);
   }
   catch (const std::exception& e) {
      copyHookMessage = e.what();
   }
}
}   // namespace

/// <summary>
/// The hook learns where the handler that has thrown subscribed, and can reach the original exception
/// </summary>
TEST(TestEventEmitterAsync, HookReportNamesHandlerAndKeepsOriginalException)
{
   copyHookMessage.clear();
   static std::atomic<bool> originalFound { false };
   originalFound = false;
   const auto previous = setExceptionHook(+[](const std::exception_ptr& exc) {
      recordCopyFailure(exc);
      try {
         std::rethrow_exception(exc);
      }
      catch (const std::exception& e) {
         try {
            std::rethrow_if_nested(e);
         }
         catch (const std::invalid_argument&) {
            originalFound = true;
         }
      }
   });
   {
      ManualExecutor manual;
      AsyncEvent<void(int)> evt;
      const auto throwing = [](int) { throw std::invalid_argument("handler failed"); };
      const auto subscribedAt = std::source_location::current().line() + 1;
      const auto sub = evt.subscribe(throwing, manual.executor());

      evt(1);
      EXPECT_EQ(1U, manual.runAll());
      EXPECT_NE(std::string::npos, copyHookMessage.find(std::format("testEventsAsync.cpp:{}", subscribedAt)));
      EXPECT_NE(std::string::npos, copyHookMessage.find("handler failed"));
      EXPECT_TRUE(originalFound.load());
   }
   setExceptionHook(previous);
}

/// <summary>
/// A failed argument copy costs only its own handler the emission; the hook gets the number of
/// handlers missing it, the emitter gets the exception, and the next emission reaches all handlers
/// </summary>
TEST(TestEventEmitterAsync, FailedCopyCostsOnlyItsOwnHandlerTheEmission)
{
   copyHookCalls = 0;
   copyHookMessage.clear();
   const auto previous = setExceptionHook(&recordCopyFailure);
   {
      ManualExecutor manual;
      AsyncEvent<void(ThrowingCopy)> evt;
      std::array<std::vector<int>, 3> received;
      std::vector<Subscription> subs;
      subs.reserve(received.size());
      for (auto& values : received) {
         subs.push_back(
            evt.subscribe([&values](ThrowingCopy arg) { values.push_back(arg.value); }, manual.executor()));
      }

      // The copy for the second handler fails; the last handler takes the original
      ThrowingCopy::failMask = 0b10U;
      EXPECT_THROW(evt(ThrowingCopy(1)), std::runtime_error);
      EXPECT_EQ(1, copyHookCalls.load());
      EXPECT_NE(std::string::npos, copyHookMessage.find("1 handler(s)"));
      EXPECT_EQ(2U, manual.runAll());
      EXPECT_EQ(std::vector { 1 }, received[0]);
      EXPECT_TRUE(received[1].empty());
      EXPECT_EQ(std::vector { 1 }, received[2]);

      EXPECT_NO_THROW(evt(ThrowingCopy(2)));
      manual.runAll();
      EXPECT_EQ((std::vector { 1, 2 }), received[0]);
      EXPECT_EQ(std::vector { 2 }, received[1]);
      EXPECT_EQ((std::vector { 1, 2 }), received[2]);
   }
   setExceptionHook(previous);
}

/// <summary>
/// Several failed copies of one emission lead to one report, which gives their number and where
/// each of their handlers was subscribed
/// </summary>
TEST(TestEventEmitterAsync, FailedCopiesOfOneEmissionAreReportedOnce)
{
   copyHookCalls = 0;
   copyHookMessage.clear();
   const auto previous = setExceptionHook(&recordCopyFailure);
   {
      ManualExecutor manual;
      AsyncEvent<void(ThrowingCopy)> evt;
      std::array<std::vector<int>, 3> received;
      const auto handlerFor = [&received](const size_t index) {
         return [&values = received[index]](ThrowingCopy arg) { values.push_back(arg.value); };
      };
      const auto firstLine = std::source_location::current().line() + 1;
      const auto sub0 = evt.subscribe(handlerFor(0), manual.executor());
      const auto sub1 = evt.subscribe(handlerFor(1), manual.executor());
      const auto sub2 = evt.subscribe(handlerFor(2), manual.executor());

      ThrowingCopy::failMask = 0b11U;
      EXPECT_THROW(evt(ThrowingCopy(1)), std::runtime_error);
      EXPECT_EQ(1, copyHookCalls.load());
      EXPECT_NE(std::string::npos, copyHookMessage.find("2 handler(s)"));
      EXPECT_NE(std::string::npos, copyHookMessage.find(std::format("testEventsAsync.cpp:{}", firstLine)));
      EXPECT_NE(std::string::npos,
                copyHookMessage.find(std::format("testEventsAsync.cpp:{}", firstLine + 1)));
      EXPECT_EQ(std::string::npos,
                copyHookMessage.find(std::format("testEventsAsync.cpp:{}", firstLine + 2)));
      EXPECT_EQ(1U, manual.runAll());
      EXPECT_TRUE(received[0].empty());
      EXPECT_TRUE(received[1].empty());
      EXPECT_EQ(std::vector { 1 }, received[2]);
   }
   setExceptionHook(previous);
}

/// <summary>
/// A task that posts itself again and is rejected passes the exception to the hook; the emissions
/// queued meanwhile are lost, and the next emission posts again
/// </summary>
TEST(TestEventEmitterAsync, RejectedRepostGoesToHook)
{
   static std::atomic<int> hookCalls { 0 };
   hookCalls = 0;
   const auto previous = setExceptionHook(+[](const std::exception_ptr&) { ++hookCalls; });
   {
      ManualExecutor manual;
      AsyncEvent<void(int)> evt;
      std::vector<int> received;
      const auto sub = evt.subscribe(
         [&](int value) {
            received.push_back(value);
            if (value == 1) {
               // Queued while the task runs, so the task posts itself again, which is rejected
               manual.rejectNext();
               evt(2);
            }
         },
         manual.executor());

      evt(1);
      EXPECT_EQ(1U, manual.runAll());
      EXPECT_EQ(2, hookCalls.load());   // The rejection and the loss
      EXPECT_EQ(0U, manual.numTasks());

      evt(3);
      EXPECT_EQ(1U, manual.runAll());
      EXPECT_EQ((std::vector { 1, 3 }), received);
   }
   setExceptionHook(previous);
}

/// <summary>
/// An executor that keeps a task and yet throws runs that task: the exception goes to the hook, and no
/// emission posts a second task while the first is pending, so the handler never runs twice at once
/// </summary>
TEST(TestEventEmitterAsync, TaskKeptByThrowingExecutorRuns)
{
   static std::atomic<int> hookCalls { 0 };
   hookCalls = 0;
   const auto previous = setExceptionHook(+[](const std::exception_ptr&) { ++hookCalls; });
   {
      ManualExecutor manual;
      AsyncEvent<void(int)> evt;
      std::vector<int> received;
      const auto sub =
         evt.subscribe([&received](int value) { received.push_back(value); }, manual.executor());

      manual.keepAndRejectNext();
      evt(1);
      evt(2);
      EXPECT_EQ(1, hookCalls.load());
      EXPECT_EQ(1U, manual.numTasks());

      EXPECT_EQ(1U, manual.runAll());
      evt(3);
      EXPECT_EQ(1U, manual.runAll());
      EXPECT_EQ((std::vector { 1, 2, 3 }), received);
   }
   setExceptionHook(previous);
}

/// <summary>
/// An executor that drops a task without throwing loses the emission; the hook gets the number lost,
/// and the next emission posts again
/// </summary>
TEST(TestEventEmitterAsync, TaskDroppedSilentlyLosesItsEmission)
{
   static std::string lossReport;
   lossReport.clear();
   const auto previous = setExceptionHook(+[](const std::exception_ptr& exc) {
      try {
         std::rethrow_exception(exc);
      }
      catch (const std::exception& e) {
         lossReport = e.what();
      }
   });
   {
      ManualExecutor manual;
      AsyncEvent<void(int)> evt;
      std::vector<int> received;
      const auto receive = [&received](int value) { received.push_back(value); };
      const auto subscribedAt = std::source_location::current().line() + 1;
      const auto sub = evt.subscribe(receive, manual.executor());

      manual.dropNext();
      evt(1);
      EXPECT_EQ(0U, manual.numTasks());
      EXPECT_NE(std::string::npos, lossReport.find("1 emission(s) lost"));
      EXPECT_NE(std::string::npos, lossReport.find(std::format("testEventsAsync.cpp:{}", subscribedAt)));

      evt(2);
      EXPECT_EQ(1U, manual.runAll());
      EXPECT_EQ(std::vector { 2 }, received);
   }
   setExceptionHook(previous);
}

/// <summary>
/// A copy kept by the executor keeps the task alive: destroying the original loses nothing
/// </summary>
TEST(TestEventEmitterAsync, CopiedTaskRunsAfterOriginalIsDestroyed)
{
   static std::atomic<int> hookCalls { 0 };
   hookCalls = 0;
   const auto previous = setExceptionHook(+[](const std::exception_ptr&) { ++hookCalls; });
   {
      std::vector<Task> copies;
      AsyncEvent<void(int)> evt;
      std::vector<int> received;
      const auto sub = evt.subscribe([&received](int value) { received.push_back(value); },
                                     [&copies](Task task) { copies.push_back(task); });

      evt(1);
      evt(2);
      ASSERT_EQ(1U, copies.size());
      EXPECT_EQ(0, hookCalls.load());

      copies.back()();
      EXPECT_EQ((std::vector { 1, 2 }), received);
   }
   EXPECT_EQ(0, hookCalls.load());
   setExceptionHook(previous);
}

/// <summary>
/// The emissions are lost when the last copy of a task is destroyed unrun, and reported once;
/// the next emission posts again
/// </summary>
TEST(TestEventEmitterAsync, AllCopiesDroppedLoseEmissionsOnce)
{
   static std::atomic<int> hookCalls { 0 };
   static std::string lossReport;
   hookCalls = 0;
   lossReport.clear();
   const auto previous = setExceptionHook(+[](const std::exception_ptr& exc) {
      ++hookCalls;
      try {
         std::rethrow_exception(exc);
      }
      catch (const std::exception& e) {
         lossReport = e.what();
      }
   });
   {
      std::vector<Task> copies;
      AsyncEvent<void(int)> evt;
      std::vector<int> received;
      const auto sub = evt.subscribe([&received](int value) { received.push_back(value); },
                                     [&copies](Task task) {
                                        copies.push_back(task);
                                        copies.push_back(task);
                                     });

      evt(1);
      evt(2);
      ASSERT_EQ(2U, copies.size());

      copies.pop_back();
      EXPECT_EQ(0, hookCalls.load());

      copies.pop_back();
      EXPECT_EQ(1, hookCalls.load());
      EXPECT_NE(std::string::npos, lossReport.find("2 emission(s) lost"));

      evt(3);
      ASSERT_EQ(2U, copies.size());
      copies.front()();
      EXPECT_EQ(std::vector { 3 }, received);
   }
   EXPECT_EQ(1, hookCalls.load());
   setExceptionHook(previous);
}

/// <summary>
/// Every task of a burst posted to the shared pool runs
/// </summary>
TEST(TestEventEmitterAsync, SharedPoolRunsEveryTaskOfBurst)
{
   constexpr int NumTasks = 10000;
   const auto ran = std::make_shared<std::atomic<int>>(0);

   for (int i = 0; i < NumTasks; ++i) {
      Internal::postToThreadPool([ran] { ++*ran; });
   }

   EXPECT_TRUE(waitUntil([&ran] { return *ran == NumTasks; }));
}

/// <summary>
/// One burst of posts gets two tasks running at the same time: the shared pool wakes a second worker
/// for the second task, although it wakes at most one per post
/// </summary>
TEST(TestEventEmitterAsync, SharedPoolRunsTasksOfBurstConcurrently)
{
   if (std::thread::hardware_concurrency() < 2) {
      GTEST_SKIP() << "The shared pool has one thread on this machine";
   }
   // Each task waits until the other one has started too
   const auto started = std::make_shared<std::atomic<int>>(0);
   const auto metOther = std::make_shared<std::atomic<int>>(0);
   const auto task = [started, metOther] {
      ++*started;
      if (waitUntil([&started] { return *started == 2; })) {
         ++*metOther;
      }
   };
   // Let the workers fall asleep, so both tasks need a wake-up
   std::this_thread::sleep_for(50ms);

   Internal::postToThreadPool(task);
   Internal::postToThreadPool(task);

   ASSERT_TRUE(waitUntil([&started] { return *started == 2; }));
   EXPECT_TRUE(waitUntil([&metOther] { return *metOther == 2; }));
}

/// <summary>
/// A task posted to the shared pool that throws passes its exception to the hook; the pool keeps running
/// </summary>
TEST(TestEventEmitterAsync, SharedPoolPassesTaskExceptionToHook)
{
   static std::atomic<int> hookCalls { 0 };
   hookCalls = 0;
   const auto previous = setExceptionHook(+[](const std::exception_ptr&) { ++hookCalls; });

   Internal::postToThreadPool([] { throw std::runtime_error("task failed"); });
   EXPECT_TRUE(waitUntil([] { return hookCalls == 1; }));

   const auto ran = std::make_shared<std::atomic<bool>>(false);
   Internal::postToThreadPool([ran] { *ran = true; });
   EXPECT_TRUE(waitUntil([&ran] { return ran->load(); }));

   setExceptionHook(previous);
}

/// <summary>
/// The shared pool's size cannot change once the pool is in use
/// </summary>
TEST(TestEventEmitterAsync, ThreadPoolMaxThreadsRejectedAfterFirstUse)
{
   Internal::postToThreadPool([] {});

   EXPECT_FALSE(setThreadPoolMaxThreads(2));
}

/// <summary>
/// A pool without threads is rejected
/// </summary>
TEST(TestEventEmitterAsync, ThreadPoolMaxThreadsZeroRejected)
{
   EXPECT_THROW(setThreadPoolMaxThreads(0), std::invalid_argument);
}

namespace
{
// Limits the pool to one thread before its first use; 0 if two tasks then ran on the same thread
int runTwoTasksOnOneThread()
{
   if (!setThreadPoolMaxThreads(1)) {
      return 2;
   }
   std::array<std::atomic<std::thread::id>, 2> ranOn;
   std::atomic<int> ran { 0 };
   for (auto& id : ranOn) {
      Internal::postToThreadPool([&id, &ran] {
         id = std::this_thread::get_id();
         ++ran;
      });
   }
   const bool done = waitUntil([&ran] { return ran == 2; });
   return done && ranOn[0].load() == ranOn[1].load() ? 0 : 1;
}
}   // namespace

/// <summary>
/// A limit set before the first use applies: with one thread, all tasks run on the same thread.
/// Runs in a process of its own, whose pool is not built yet.
/// </summary>
TEST(TestEventEmitterAsync, ThreadPoolMaxThreadsLimitsPool)
{
   GTEST_FLAG_SET(death_test_style, "threadsafe");
   // NOLINTNEXTLINE(concurrency-mt-unsafe)
   EXPECT_EXIT(std::exit(runTwoTasksOnOneThread()), ::testing::ExitedWithCode(0), "");
}

/// <summary>
/// An emission late in static destruction, from an object built before the shared pool, does no harm
/// (checked by the sanitizers). Runs in a process of its own, which exits.
/// </summary>
TEST(TestEventEmitterAsync, EmissionDuringStaticDestructionIsSafe)
{
   GTEST_FLAG_SET(death_test_style, "threadsafe");
   EXPECT_EXIT(
      {
         static const EmitsWhenDestroyed emitter;
         Internal::postToThreadPool([] {});   // builds the pool after the emitter
         std::exit(0);                        // NOLINT(concurrency-mt-unsafe)
      },
      ::testing::ExitedWithCode(0), "");
}

/// <summary>
/// A subscription late in static destruction, from an object built before the default executor, does
/// no harm (checked by ASan). Runs in a process of its own, which exits.
/// </summary>
TEST(TestEventEmitterAsync, SubscriptionDuringStaticDestructionIsSafe)
{
   GTEST_FLAG_SET(death_test_style, "threadsafe");
   EXPECT_EXIT(
      {
         static const SubscribesWhenDestroyed subscriber;
         {
            // Builds the default executor after the subscriber. Ends before the exit, so that the
            // default executor holds the only copy.
            AsyncEvent<void()> evt;
            const auto sub = evt.subscribe([] {});
         }
         std::exit(0);   // NOLINT(concurrency-mt-unsafe)
      },
      ::testing::ExitedWithCode(0), "");
}

/// <summary>
/// Test the subscription bookkeeping of AsyncEvent (numHandlers, empty, subscribe)
/// </summary>
TEST(TestEventEmitterAsync, SubscriptionBookkeeping)
{
   AsyncEvent<void(Payload)> evt;

   // Test empty()
   EXPECT_TRUE(evt.empty());
   EXPECT_EQ(0, evt.numHandlers());

   // Add handlers
   const auto handler = std::make_shared<AsyncHandler>();
   auto sub1 = evt.subscribe(handler, &AsyncHandler::onEvent);
   auto sub2 = evt.subscribe(&freeHandler);

   EXPECT_FALSE(evt.empty());
   EXPECT_EQ(2, evt.numHandlers());

   // Unsubscribe both
   sub1.reset();
   sub2.reset();
   EXPECT_TRUE(evt.empty());
   EXPECT_EQ(0, evt.numHandlers());
}

/// <summary>
/// Test AsyncEvent with multiple parameter types by value
/// Validates proper capture and forwarding of various value types
/// </summary>
TEST(TestEventEmitterAsync, MultipleValueParameters)
{
   syncHelper.reset();
   AsyncEvent<void(int, double, std::string)> evt;

   int capturedInt = 0;
   double capturedDouble = 0.0;
   std::string capturedString;
   std::mutex captureMutex;

   const auto sub = evt.subscribe(
      [&capturedInt, &capturedDouble, &capturedString, &captureMutex](int i, double d, std::string s) {
         std::lock_guard lock(captureMutex);
         capturedInt = i;
         capturedDouble = d;
         capturedString = std::move(s);
         syncHelper.signalCompletion();
      });

   // Emit with values
   evt(42, 3.14, std::string("test"));

   ASSERT_TRUE(syncHelper.waitForCompletion());

   std::lock_guard lock(captureMutex);
   EXPECT_EQ(42, capturedInt);
   EXPECT_DOUBLE_EQ(3.14, capturedDouble);
   EXPECT_EQ("test", capturedString);
}

/// <summary>
/// Test AsyncEvent with temporary string values
/// Validates that temporaries are properly captured before async execution
/// </summary>
TEST(TestEventEmitterAsync, TemporaryValueCapture)
{
   syncHelper.reset();
   AsyncEvent<void(std::string)> evt;

   std::string capturedValue;
   std::mutex captureMutex;

   const auto sub = evt.subscribe([&capturedValue, &captureMutex](std::string s) {
      std::lock_guard lock(captureMutex);
      capturedValue = std::move(s);
      syncHelper.signalCompletion();
   });

   // Emit with temporary value - should be captured before emit returns
   {
      std::string tempValue = "temporary string that might be destroyed";
      evt(tempValue);
      // tempValue goes out of scope here, but async handler should still have a copy
   }

   ASSERT_TRUE(syncHelper.waitForCompletion());

   std::lock_guard lock(captureMutex);
   EXPECT_EQ("temporary string that might be destroyed", capturedValue);
}

/// <summary>
/// Test concurrent emit and subscribe/unsubscribe
/// Validates thread-safety of AsyncEvent during concurrent operations
/// </summary>
TEST(TestEventEmitterAsync, ConcurrentEmitAndModify)
{
   AsyncEvent<void(Payload)> evt;
   auto value = std::make_shared<std::atomic<int>>(0);

   // Add initial handler
   const auto handler1 = std::make_shared<AsyncHandler>();
   const auto handler2 = std::make_shared<AsyncHandler>();
   const auto sub1 = evt.subscribe(handler1, &AsyncHandler::onEvent);

   std::atomic<bool> stopFlag { false };
   std::atomic<int> emitCount { 0 };

   // Thread that continuously emits
   JoiningThread emitThread([&evt, &value, &stopFlag, &emitCount]() {
      while (!stopFlag) {
         evt(value);
         ++emitCount;
         std::this_thread::sleep_for(1ms);
      }
   });

   // Thread that subscribes/unsubscribes
   JoiningThread modifyThread([&evt, &handler2, &stopFlag]() {
      for (int i = 0; i < 50 && !stopFlag; ++i) {
         auto sub2 = evt.subscribe(handler2, &AsyncHandler::onEvent);
         std::this_thread::sleep_for(2ms);
         sub2.reset();
         std::this_thread::sleep_for(2ms);
      }
      stopFlag = true;
   });

   // Wait for threads to complete
   modifyThread.join();
   emitThread.join();

   // The handler that stays subscribed receives every emission
   EXPECT_GT(emitCount, 0);
   EXPECT_TRUE(waitUntil([&handler1, &emitCount] { return handler1->callCount == emitCount; }));
}

namespace
{
struct EventTouchingArg;
using TouchedEvent = AsyncEvent<void(const EventTouchingArg&)>;

// Argument whose copy constructor asks its event for the number of handlers
struct EventTouchingArg
{
   EventTouchingArg() = default;
   EventTouchingArg(const EventTouchingArg&)
   {
      if (const auto* const evt = event.load()) {
         std::ignore = evt->numHandlers();
      }
   }
   EventTouchingArg& operator=(const EventTouchingArg&) = default;
   EventTouchingArg(EventTouchingArg&&) noexcept = default;
   EventTouchingArg& operator=(EventTouchingArg&&) noexcept = default;
   ~EventTouchingArg() = default;

   static inline std::atomic<const TouchedEvent*> event { nullptr };
};
}   // namespace

/// The arguments are copied without the list's lock, so a copy constructor may use the event
TEST(TestEventEmitterAsync, ArgumentIsCopiedOutsideTheListLock)
{
   // On a deadlock the blocked thread keeps using it, so it is leaked on purpose then
   struct Scenario
   {
      Scenario() = default;
      // Rule of 6 - not copyable or movable: threads and handlers use it through its address
      Scenario(const Scenario&) = delete;
      Scenario& operator=(const Scenario&) = delete;
      Scenario(Scenario&&) = delete;
      Scenario& operator=(Scenario&&) = delete;
      ~Scenario() = default;

      TouchedEvent evt;
      std::atomic<int> calls { 0 };
      std::atomic<bool> emitted { false };
      Subscription sub1;
      Subscription sub2;
   };
   auto scenario = std::make_unique<Scenario>();
   Scenario* const s = scenario.get();
   EventTouchingArg::event = &s->evt;

   // Two handlers: each gets a copy of its own
   s->sub1 = s->evt.subscribe([s](const EventTouchingArg&) { ++s->calls; });
   s->sub2 = s->evt.subscribe([s](const EventTouchingArg&) { ++s->calls; });

   std::thread emitter([s]() {
      s->evt(EventTouchingArg {});
      s->emitted = true;
   });

   if (!waitUntil([s]() { return s->emitted.load(); })) {
      ADD_FAILURE() << "Copying the argument deadlocked on the list's lock";
      emitter.detach();
      std::ignore = scenario.release();
      return;
   }
   emitter.join();
   EXPECT_TRUE(waitUntil([s]() { return s->calls == 2; }));
   EventTouchingArg::event = nullptr;
}
/// subscribe(obj, fct) tracks obj: through this, or a shared_ptr
TEST(TestEventEmitterAsync, SubscribeTakesObjectAndMemberOrLambda)
{
   SelfTrackingHandler::EventType evt;
   const auto receiver = std::make_shared<SelfTrackingHandler>();
   const auto memberSub =
      evt.subscribe(std::as_const(*receiver).weak_from_this(), &SelfTrackingHandler::onEventConst);
   const auto lambdaSub =
      evt.subscribe(receiver, [](SelfTrackingHandler& self, Payload val) { self.onEvent(std::move(val)); });
   const auto callableSub = evt.subscribe([](Payload val) { *val += 100; });
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_TRUE(waitForPayload(value, 111));
}

/// The short forms take an executor too, and a report names the caller's line
TEST(TestEventEmitterAsync, SubscribeWithExecutorTakesCallableOrObject)
{
   static std::string lossReport;
   lossReport.clear();
   const auto previous = setExceptionHook(+[](const std::exception_ptr& exc) {
      try {
         std::rethrow_exception(exc);
      }
      catch (const std::exception& e) {
         lossReport = e.what();
      }
   });
   {
      struct Collector : std::enable_shared_from_this<Collector>
      {
         std::vector<int> received;
         void onValue(const int value) { received.push_back(value); }
      };
      ManualExecutor manual;
      AsyncEvent<void(int)> evt;
      std::vector<int> received;
      const auto collector = std::make_shared<Collector>();
      const auto callableSub =
         evt.subscribe([&received](int value) { received.push_back(value); }, manual.executor());
      const auto memberSub = evt.subscribe(collector.get(), &Collector::onValue, manual.executor());

      evt(1);
      EXPECT_EQ(2U, manual.runAll());
      EXPECT_EQ(std::vector { 1 }, received);
      EXPECT_EQ(std::vector { 1 }, collector->received);

      AsyncEvent<void(int)> lossyEvent;
      const auto subscribedAt = std::source_location::current().line() + 1;
      const auto lossySub = lossyEvent.subscribe(collector, &Collector::onValue, manual.executor());
      manual.dropNext();
      lossyEvent(2);
      EXPECT_NE(std::string::npos, lossReport.find(std::format("testEventsAsync.cpp:{}", subscribedAt)));
   }
   setExceptionHook(previous);
}
/// A tracked member qualified & takes const T& for a by-value argument; a tracked lambda takes T for const T&
TEST(TestEventEmitterAsync, TrackedHandlerTakesConstRefForValueAndValueForConstRef)
{
   struct Collector : std::enable_shared_from_this<Collector>
   {
      std::vector<std::string> received;
      void onText(const std::string& text) & { received.push_back(text); }
   };
   ManualExecutor manual;
   const auto collector = std::make_shared<Collector>();
   AsyncEvent<void(std::string)> byValueEvent;
   const auto memberSub = byValueEvent.subscribe(collector.get(), &Collector::onText, manual.executor());
   AsyncEvent<void(const std::string&)> constRefEvent;
   const auto lambdaSub = constRefEvent.subscribe(
      collector, [](Collector& self, std::string text) { self.received.push_back(std::move(text)); },
      manual.executor());

   byValueEvent("abc");
   constRefEvent("def");

   EXPECT_EQ(2U, manual.runAll());
   EXPECT_EQ((std::vector<std::string> { "abc", "def" }), collector->received);
}

namespace
{
// Overloads of a free function and of members, of which one each fits an AsyncEvent<void(Payload)>
void addToPayload(const Payload& val)
{
   *val += 1;
}
[[maybe_unused]] void addToPayload(int) {}

// ReSharper disable CppMemberFunctionMayBeStatic - subscribe() must take a member of the base class
struct OverloadBase
{
   // ReSharper disable once CppMemberFunctionMayBeStatic
   void onBase(Payload val) { *val += 10; }
   [[maybe_unused]] void onBase(int) {}
};

struct OverloadReceiver : OverloadBase, std::enable_shared_from_this<OverloadReceiver>
{
   void onEvent(const Payload& val) & { *val += 100; }
   [[maybe_unused]] void onEvent(int) {}
   void onConst(Payload val) const noexcept { *val += 1000; }
   [[maybe_unused]] void onConst(int) const {}
};
}   // namespace

// ReSharper enable CppMemberFunctionMayBeStatic

/// An overloaded name subscribes the overload that fits: a free function,
/// a member of the object's class or of its base class, and a const member for a const object;
/// tracked through this, a shared_ptr or a weak_ptr
TEST(TestEventEmitterAsync, SubscribeTakesOverloadedFunctionOrMember)
{
   AsyncEvent<void(Payload)> evt;
   const auto receiver = std::make_shared<OverloadReceiver>();
   const std::shared_ptr<const OverloadReceiver> constReceiver = receiver;
   const auto functionSub = evt.subscribe(addToPayload);
   const auto baseSub = evt.subscribe(std::weak_ptr(receiver), &OverloadReceiver::onBase);
   const auto memberSub = evt.subscribe(receiver.get(), &OverloadReceiver::onEvent);
   const auto constSub = evt.subscribe(constReceiver, &OverloadReceiver::onConst);
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_TRUE(waitForPayload(value, 1111));
}

/// The overloaded forms take an executor too
TEST(TestEventEmitterAsync, SubscribeWithExecutorTakesOverloadedFunctionOrMember)
{
   ManualExecutor manual;
   AsyncEvent<void(Payload)> evt;
   const auto receiver = std::make_shared<OverloadReceiver>();
   const std::shared_ptr<const OverloadReceiver> constReceiver = receiver;
   const auto functionSub = evt.subscribe(addToPayload, manual.executor());
   const auto baseSub = evt.subscribe(std::weak_ptr(receiver), &OverloadReceiver::onBase, manual.executor());
   const auto memberSub = evt.subscribe(receiver, &OverloadReceiver::onEvent, manual.executor());
   const auto constSub = evt.subscribe(constReceiver, &OverloadReceiver::onConst, manual.executor());
   auto value = std::make_shared<std::atomic<int>>(0);

   evt(value);

   EXPECT_EQ(4U, manual.runAll());
   EXPECT_EQ(1111, payload(value));
}

// NOLINTEND(cppcoreguidelines-pro-bounds-*)
// NOLINTEND(performance-unnecessary-value-param,bugprone-easily-swappable-parameters)
ROSE_EVENTS_DISABLE_WARNING_POP
