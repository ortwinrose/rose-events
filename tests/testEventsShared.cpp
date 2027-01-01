// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include "testEventsSharedPlugin.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <gtest/gtest.h>
#include "rose-events/AsyncEvent.h"
#include "rose-events/Event.h"

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

// ===========================================================================
// Unit-Tests for the event framework's process-wide state, with the framework
// built as a shared library: the program and a plug-in it loads at run time
// must share the emission depth, the exception hook and the shared thread pool.
// At exit, the pool must behave as in a static build.
// ===========================================================================

using namespace rose_events;
using namespace std::chrono_literals;

namespace
{

// Loaded once and never unloaded: the pool may still run the plug-in's tasks
const TestEventsPluginApi& plugin()
{
   static const TestEventsPluginApi* const Instance = []() -> const TestEventsPluginApi* {
#if defined(_WIN32)
      const HMODULE module = LoadLibraryA(TEST_EVENTS_PLUGIN);
      void* symbol =
         module ? reinterpret_cast<void*>(GetProcAddress(module, "testEventsPluginApi")) : nullptr;
#else
      void* module = dlopen(TEST_EVENTS_PLUGIN, RTLD_NOW | RTLD_LOCAL);
      void* symbol = module ? dlsym(module, "testEventsPluginApi") : nullptr;
#endif
      if (!symbol) {
         throw std::runtime_error(std::string("cannot load the plug-in ") + TEST_EVENTS_PLUGIN);
      }
      return reinterpret_cast<TestEventsPluginApiFct>(symbol)();
   }();

   return *Instance;
}

std::atomic<int> theHookCalls { 0 };

void countingHook(const std::exception_ptr&) noexcept
{
   theHookCalls.fetch_add(1);
}

// The wait of reset() does not end, so the test cannot fail by an assertion; it ends the process
void abortingHook [[noreturn]] (const std::exception_ptr&) noexcept
{
   std::ignore = std::fputs("reset() inside an emission from the plug-in waits for itself\n", stderr);
   std::_Exit(EXIT_FAILURE);
}

std::atomic<bool> exitBegun { false };

// Registered after the pool's own function, so it runs before the pool stops
[[noreturn]] void exitAndTell()
{
   std::ignore = std::atexit([]() noexcept { exitBegun = true; });
   std::exit(0);   // NOLINT(concurrency-mt-unsafe)
}

// Keeps a handler running until the exit has begun, and for duration from then on
void runIntoExit(const std::chrono::milliseconds duration)
{
   while (!exitBegun) {
      std::this_thread::yield();
   }
   std::this_thread::sleep_for(duration);
}

// Exits while a handler runs, which returns the given time after the exit has begun
[[noreturn]] void exitWhileHandlerRuns(const std::chrono::milliseconds duration)
{
   static std::atomic<bool> started { false };
   // Never destroyed: their destruction would wait for the handler
   static auto& evt = *new AsyncEvent<void()>;
   [[maybe_unused]] static const auto& subscription = *new Subscription(evt.subscribe([duration] {
      started = true;
      runIntoExit(duration);
   }));
   evt();
   while (!started) {
      std::this_thread::yield();
   }
   exitAndTell();
}

// Exits while a handler runs on the pool's only thread, and the emission of another one waits for it
[[noreturn]] void exitWithEmissionQueued()
{
   if (!setThreadPoolMaxThreads(1)) {
      std::_Exit(2);
   }
   static std::atomic<bool> started { false };
   // Never destroyed: their destruction would wait for the handlers
   static auto& busy = *new AsyncEvent<void()>;
   static auto& waiting = *new AsyncEvent<void()>;
   [[maybe_unused]] static const auto& busySubscription = *new Subscription(busy.subscribe([] {
      started = true;
      runIntoExit(300ms);
   }));
   [[maybe_unused]] static const auto& waitingSubscription = *new Subscription(waiting.subscribe([] {}));
   busy();
   while (!started) {
      std::this_thread::yield();
   }
   waiting();
   exitAndTell();
}

// At exit, the hook must not hear about a subscription that was reset
void exitingHook [[noreturn]] (const std::exception_ptr&) noexcept
{
   std::_Exit(3);
}

// Exits while the handler of a reset subscription runs on the pool's only thread, and the emission
// of another reset subscription waits for it
[[noreturn]] void exitAfterReset()
{
   if (!setThreadPoolMaxThreads(1)) {
      std::_Exit(2);
   }
   std::ignore = setExceptionHook(&exitingHook);
   static std::atomic<bool> started { false };
   static auto& first = *new AsyncEvent<void()>;
   static auto& second = *new AsyncEvent<void()>;
   static auto& running = *new Subscription;
   running = first.subscribe([] {
      running.reset();   // Inside its own handler: does not wait
      started = true;
      runIntoExit(300ms);
   });
   static auto& waiting = *new Subscription(second.subscribe([] {}));
   first();
   while (!started) {
      std::this_thread::yield();
   }
   second();
   waiting.reset();
   exitAndTell();
}

// Exits while the handler of a reset subscription runs on the pool's only thread, and two
// subscriptions made at one place wait with an emission each
[[noreturn]] void exitWithTwoQueuedAtOnePlace()
{
   if (!setThreadPoolMaxThreads(1)) {
      std::_Exit(2);
   }
   static std::atomic<bool> started { false };
   // Never destroyed: their destruction would wait for the handlers
   static auto& busy = *new AsyncEvent<void()>;
   static auto& waiting = *new AsyncEvent<void()>;
   static auto& running = *new Subscription;
   running = busy.subscribe([] {
      running.reset();   // Inside its own handler: does not wait, and leaves this handler unreported
      started = true;
      runIntoExit(300ms);
   });
   static auto& waitingSubscriptions = *new std::array<Subscription, 2>;
   for (auto& subscription : waitingSubscriptions) {
      subscription = waiting.subscribe([] {});
   }
   busy();
   while (!started) {
      std::this_thread::yield();
   }
   waiting();
   exitAndTell();
}

}   // namespace

// At exit, the pool waits for a handler in progress, and names it to the hook by where it was subscribed.
// Each exit test runs in a process of its own, which exits.
TEST(EventsSharedTest, ExitWaitsForHandlerInProgress)
{
   GTEST_FLAG_SET(death_test_style, "threadsafe");
   EXPECT_EXIT(exitWhileHandlerRuns(300ms), ::testing::ExitedWithCode(0),
               "\nIn progress:\n  .*testEventsShared.cpp:.* \\(returned\\)");
}

// At exit, the pool waits for a handler that does not return 2 s only, and names it to the hook
TEST(EventsSharedTest, ExitStopsWaitingForHandlerAfterTwoSeconds)
{
   GTEST_FLAG_SET(death_test_style, "threadsafe");
   EXPECT_EXIT(exitWhileHandlerRuns(1h), ::testing::ExitedWithCode(0),
               "\nIn progress:\n  .*testEventsShared.cpp:.* \\(cut off after 2 s\\)");
}

// At exit, the pool names a handler whose emission is still queued, and will never reach it
TEST(EventsSharedTest, ExitNamesHandlerWithEmissionQueued)
{
   GTEST_FLAG_SET(death_test_style, "threadsafe");
   EXPECT_EXIT(exitWithEmissionQueued(), ::testing::ExitedWithCode(0),
               "\\(returned\\)\nQueued, never delivered:\n  .*testEventsShared.cpp:");
}

// At exit, the pool counts the queued subscriptions made at one place, and leaves out the section
// of handlers in progress when none of them is still subscribed
TEST(EventsSharedTest, ExitCountsQueuedSubscriptionsOfOnePlace)
{
   GTEST_FLAG_SET(death_test_style, "threadsafe");
   EXPECT_EXIT(exitWithTwoQueuedAtOnePlace(), ::testing::ExitedWithCode(0),
               "were subscribed.\nQueued, never delivered:\n"
               "  .*testEventsShared.cpp:.* \\(2 subscriptions\\)");
}

// At exit, the pool does not report a subscription that was reset
TEST(EventsSharedTest, ExitAfterResetReportsNothing)
{
   GTEST_FLAG_SET(death_test_style, "threadsafe");
   EXPECT_EXIT(exitAfterReset(), ::testing::ExitedWithCode(0), "");
}

// A reset() inside an emission does not wait, also if the emission runs in the plug-in
TEST(EventsSharedTest, ResetInsideEmissionFromPluginDoesNotWait)
{
   const auto previousHook = setExceptionHook(&abortingHook);
   const auto previousDelay = setResetReportDelay(500ms);
   Subscription subscription;
   int calls = 0;
   subscription = plugin().event().subscribe([&subscription, &calls](int) {
      ++calls;
      subscription.reset();
   });

   plugin().emit(1);
   plugin().emit(2);

   EXPECT_EQ(1, calls);
   setResetReportDelay(previousDelay);
   setExceptionHook(previousHook);
}

// The hook installed by the program receives the failures of an emission in the plug-in
TEST(EventsSharedTest, HookReceivesFailureOfEmissionInPlugin)
{
   theHookCalls = 0;
   const auto previousHook = setExceptionHook(&countingHook);
   const auto subscription =
      plugin().event().subscribe([](int) { throw std::runtime_error("handler failed"); });

   EXPECT_THROW(plugin().emit(1), std::runtime_error);

   EXPECT_EQ(1, theHookCalls.load());
   setExceptionHook(previousHook);
}

// The pool the plug-in builds is the one of the program: its limit is closed for the program
TEST(EventsSharedTest, PluginAndProgramShareThePool)
{
   std::promise<void> ran;
   plugin().post([&ran] { ran.set_value(); });
   ASSERT_EQ(std::future_status::ready, ran.get_future().wait_for(10s));

   EXPECT_FALSE(setThreadPoolMaxThreads(1));
}
