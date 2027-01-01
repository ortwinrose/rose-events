// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#pragma once
#include <concepts>
#include <thread>
#include <type_traits>
#include <utility>

/// A thread that joins when destroyed, so a test that returns early through ASSERT_* still joins it.
/// Not std::jthread: the tests require no more of the standard library than the library does.
class JoiningThread
{
public:
   template <class TFct>
      requires(!std::same_as<std::remove_cvref_t<TFct>, JoiningThread>)
   explicit JoiningThread(TFct&& fct) : myThread(std::forward<TFct>(fct))
   {}

   // Rule of 6 - movable, so a std::vector can hold it
   JoiningThread(const JoiningThread&) = delete;
   JoiningThread& operator=(const JoiningThread&) = delete;
   JoiningThread(JoiningThread&&) noexcept = default;
   JoiningThread& operator=(JoiningThread&&) = delete;
   ~JoiningThread()
   {
      if (myThread.joinable()) {
         myThread.join();
      }
   }

   void join() { myThread.join(); }

private:
   std::thread myThread;
};
