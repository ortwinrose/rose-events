// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#pragma once
#include <atomic>
#include <chrono>
#include <exception>
#include <thread>
#include "rose-events/Event.h"

/// Turns a hang into a failure; a test that passes never waits this long
inline constexpr std::chrono::milliseconds WaitLimit = std::chrono::seconds(10);

/// Polls until done() holds; false if the limit expires first
template <typename Predicate>
[[nodiscard]] bool waitUntil(const Predicate& done, const std::chrono::milliseconds limit = WaitLimit)
{
   const auto deadline = std::chrono::steady_clock::now() + limit;
   while (!done()) {
      if (std::chrono::steady_clock::now() >= deadline) {
         return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   return true;
}

/// Shows that a reset() is waiting for a running handler. Uses the exception hook and the report delay
/// while it lives, so a test declares it before its threads.
class ResetWaitWatch
{
public:
   ResetWaitWatch()
      : myPreviousHook(rose_events::setExceptionHook(+[](const std::exception_ptr&) { ++ourReports; })),
        myPreviousDelay(rose_events::setResetReportDelay(std::chrono::milliseconds(1)))
   {
      ourReports = 0;
   }
   ~ResetWaitWatch()
   {
      rose_events::setResetReportDelay(myPreviousDelay);
      rose_events::setExceptionHook(myPreviousHook);
   }

   // Rule of 6 - not copyable or movable: it restores process-wide settings once
   ResetWaitWatch(const ResetWaitWatch&) = delete;
   ResetWaitWatch& operator=(const ResetWaitWatch&) = delete;
   ResetWaitWatch(ResetWaitWatch&&) = delete;
   ResetWaitWatch& operator=(ResetWaitWatch&&) = delete;

   /// Returns once a reset() has reported its wait; false if none does
   [[nodiscard]] bool resetWaits() const
   {
      return waitUntil([]() { return ourReports > 0; });
   }

private:
   static inline std::atomic<int> ourReports { 0 };
   rose_events::ExceptionHook myPreviousHook;
   std::chrono::milliseconds myPreviousDelay;
};
