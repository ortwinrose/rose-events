// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#if defined(_MSC_VER)
#  include <process.h>   // _crt_atexit
#  define WIN32_LEAN_AND_MEAN
#  define NOMINMAX
#  include <windows.h>
#else
#  include <cstdlib>
#endif
#include <utility>
#include <vector>
#include "rose-events/AsyncEvent.h"
#include "rose-events/Event.h"
#include "rose-events/detail/PlatformDefs.h"   // Suppress warnings across various compilers in uniform way

// ===========================================================================
// Part of the Event Framework.
// The compiled part: the process-wide state and the shared thread pool.
// A program in which more than one DLL uses the framework must build it as
// a shared library, so that this state exists once.
// ===========================================================================
namespace rose_events::inline ROSE_EVENTS_ABI_NAMESPACE
{
namespace Internal
{
namespace
{
// Constant-initialized, so they are valid before and after any static object uses them
// NOLINTBEGIN(*-avoid-non-const-global-variables,*-static-initialization,cert-err58-cpp) - process-wide state
constinit std::atomic<ExceptionHook> theExceptionHook { &printException };
constinit std::atomic<std::chrono::milliseconds> theMaxWaitOnDisconnect { std::chrono::seconds(10) };
constinit thread_local int theEmissionDepth = 0;
// NOLINTEND(*-avoid-non-const-global-variables,*-static-initialization,cert-err58-cpp)
}   // namespace

std::atomic<ExceptionHook>& exceptionHook() noexcept
{
   return theExceptionHook;
}

std::atomic<std::chrono::milliseconds>& maxWaitOnDisconnect() noexcept
{
   return theMaxWaitOnDisconnect;
}

int& emissionDepth() noexcept
{
   return theEmissionDepth;
}
}   // namespace Internal

namespace
{
// Upper limit of the shared pool's threads, until the pool takes it; then PoolBuilt.
// Constant-initialized, so it may be set before any static object is built.
constexpr unsigned PoolBuilt = 0;
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables) - process-wide state
constinit std::atomic<unsigned> theMaxThreads { 4 };

// How long the exit waits for running handlers: one that never returns must not hang the process
constexpr std::chrono::seconds MaxWaitAtExit { 2 };

// True if functions registered with atexit() run only when this module detaches, after Windows has ended
// every other thread: a DLL with a static C runtime (/MT)
bool stopsAtDetach() noexcept
{
#if defined(_MSC_VER) && !defined(_DLL)
   HMODULE self = nullptr;
   constexpr DWORD Flags =
      GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
   return GetModuleHandleExW(Flags, reinterpret_cast<LPCWSTR>(&theMaxThreads), &self) &&
          self != GetModuleHandleW(nullptr);
#else
   return false;
#endif
}

#if defined(_MSC_VER)
// Keeps this module loaded until the process ends, whatever FreeLibrary() calls follow
void pinThisModule() noexcept
{
   HMODULE pinned = nullptr;   // Unused, but the call fails without it
   (void)GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&theMaxThreads), &pinned);
}
#endif

// "file:line", or a placeholder for a task of no subscription
std::string sayWhere(const std::source_location& subscribedAt)
{
   return *subscribedAt.file_name() == '\0' ? std::string("a task of no subscription")
                                            : Internal::sayLocation(subscribedAt);
}

/// <summary>
/// The shared pool. A post wakes a sleeping worker only if no wake-up is under way; a worker that
/// takes a task while more are queued wakes the next one. The poster thus pays at most one
/// wake-up per burst, however many tasks it posts.
/// stop() lets each worker finish its current task, waiting at most MaxWaitAtExit; queued tasks never run.
/// It reports the handlers of connected subscriptions that were then in progress or queued.
/// </summary>
class ThreadPool
{
public:
   explicit ThreadPool(const unsigned numThreads) : myStopsAtDetach(stopsAtDetach()), myWorkers(numThreads)
   {
      try {
         for (unsigned i = 0; i < numThreads; ++i) {
            myThreads.emplace_back([this, i] { run(i); });
         }
      }
      catch (...) {
         stop();
         throw;
      }
   }

   // Never called: the pool is never destroyed (see threadPool()). MSVC needs it for the new-expression.
   [[maybe_unused]] ~ThreadPool() = default;

   // Rule of 6 - not copyable or movable (mutex, threads running on this)
   ThreadPool(const ThreadPool&) = delete;
   ThreadPool& operator=(const ThreadPool&) = delete;
   ThreadPool(ThreadPool&&) noexcept = delete;
   ThreadPool& operator=(ThreadPool&&) noexcept = delete;

   // connection: the subscription whose handler task runs, kept alive by task; nullptr for any other task
   void post(Task task, const Internal::ConnectionBase* connection)
   {
      if (enqueue(Job { .task = std::move(task), .connection = connection })) {
         myWakeUp.notify_one();
      }
   }

   void stop() noexcept
   {
      // A worker that calls exit() runs this itself, inside its task
      const auto self = std::this_thread::get_id();
      {
         std::lock_guard lock(myMutex);
         myStopped.store(true, std::memory_order_relaxed);
         if (myStopsAtDetach) {
            return;   // No worker can return, and nothing can read a report
         }
         for (std::size_t i = 0; i < myThreads.size(); ++i) {
            myWorkers[i].inTaskAtStop = myWorkers[i].inTask && myThreads[i].get_id() != self;
         }
      }
      myWakeUp.notify_all();
      {
         std::unique_lock lock(myMutex);
         myReturned.wait_for(lock, MaxWaitAtExit, [this, self] { return workersInRun(self) == 0; });
      }
      // The end of the process ends the others
      for (std::size_t i = 0; i < myThreads.size(); ++i) {
         if (hasReturned(i) && myThreads[i].joinable()) {
            myThreads[i].join();
         }
      }
      reportBusyHandlers();
   }

private:
   struct Job
   {
      Task task;
      // Kept alive by task; nullptr for a task of no subscription
      const Internal::ConnectionBase* connection;
   };

   // Guarded by myMutex
   struct Worker
   {
      bool hasReturned = false;   // From run()
      bool inTask = false;
      bool inTaskAtStop = false;           // When stop() began, unless the worker called it
      bool returnedConnected = false;      // Its task returned after stop(), its subscription still connected
      std::source_location subscribedAt;   // Of the handler of the task taken last; empty for no subscription
   };

   // Expects myMutex to be held; true if the caller must wake a sleeping worker
   [[nodiscard]] bool claimWakeUp() noexcept
   {
      if (myQueue.empty() || mySleepers == 0 || myWakeUpPending) {
         return false;
      }
      myWakeUpPending = true;
      return true;
   }

   // Expects myMutex to be held; the workers other than caller that have not returned from run()
   [[nodiscard]] unsigned workersInRun(const std::thread::id caller) const noexcept
   {
      unsigned count = 0;
      for (std::size_t i = 0; i < myThreads.size(); ++i) {
         if (!myWorkers[i].hasReturned && myThreads[i].get_id() != caller) {
            ++count;
         }
      }
      return count;
   }

   [[nodiscard]] bool hasReturned(const std::size_t worker)
   {
      std::lock_guard lock(myMutex);
      return myWorkers[worker].hasReturned;
   }

   // True if the caller must wake a worker, without the lock
   [[nodiscard]] bool enqueue(Job job)
   {
      std::lock_guard lock(myMutex);
      myQueue.push_back(std::move(job));
      return claimWakeUp();
   }

   struct NextJob
   {
      Job job;
      bool wakeAnother;   // The caller must wake another worker, without the lock
   };

   // Waits for a job; none once the pool has stopped
   [[nodiscard]] std::optional<NextJob> takeJob(Worker& worker)
   {
      std::unique_lock lock(myMutex);
      worker.inTask = false;
      while (!myStopped.load(std::memory_order_relaxed) && myQueue.empty()) {
         ++mySleepers;
         myWakeUp.wait(lock);
         --mySleepers;
         // Reset on every return, also without a task: a pending wake-up that no worker
         // clears would keep posts from waking anyone
         myWakeUpPending = false;
      }
      if (myStopped.load(std::memory_order_relaxed)) {
         worker.hasReturned = true;
         myReturned.notify_all();
         return std::nullopt;
      }
      Job job = std::move(myQueue.front());
      myQueue.pop_front();
      worker.inTask = true;
      worker.subscribedAt = job.connection ? job.connection->subscribedAt() : std::source_location {};
      return NextJob { std::move(job), claimWakeUp() };
   }

   void run(const std::size_t index)
   {
      Worker& worker = myWorkers[index];
      while (const auto next = takeJob(worker)) {
         // The worker, not the poster, pays for waking the next one
         if (next->wakeAnother) {
            myWakeUp.notify_one();
         }
         try {
            next->job.task();
         }
         catch (...) {
            // Escaping, it would end the worker and the process
            Internal::reportException(std::current_exception());
         }
         if (myStopped.load(std::memory_order_relaxed)) [[unlikely]] {
            noteReturnAfterStop(worker, next->job.connection);
         }
      }
   }

   // Called while the task still keeps connection alive
   void noteReturnAfterStop(Worker& worker, const Internal::ConnectionBase* connection) noexcept
   {
      std::lock_guard lock(myMutex);
      worker.inTask = false;
      worker.returnedConnected = worker.inTaskAtStop && connection && connection->connected();
   }

   // Names, by where they were subscribed, the handlers of connected subscriptions that were in progress
   // when stop() began, and those whose emissions are still queued
   void reportBusyHandlers() noexcept
   {
      try {
         std::string inProgress;
         // Subscriptions per place
         std::map<std::pair<std::string_view, std::uint_least32_t>, unsigned> queued;
         {
            std::lock_guard lock(myMutex);
            for (const auto& worker : myWorkers) {
               // A task that is still in progress may be gone already: its subscription's state is unknown
               if (worker.inTaskAtStop && (worker.inTask || worker.returnedConnected)) {
                  const auto outcome =
                     worker.inTask ? std::format("cut off after {} s", MaxWaitAtExit.count()) : "returned";
                  inProgress += std::format("\n  {} ({})", sayWhere(worker.subscribedAt), outcome);
               }
            }
            for (const auto& job : myQueue) {
               if (job.connection && job.connection->connected()) {
                  const auto& at = job.connection->subscribedAt();
                  ++queued[{ at.file_name(), at.line() }];
               }
            }
         }
         if (inProgress.empty() && queued.empty()) {
            return;
         }
         std::string message =
            "at exit, the shared pool stopped while handlers were busy, named by where they were subscribed.";
         if (!inProgress.empty()) {
            message += "\nIn progress:";
            message += inProgress;
         }
         if (!queued.empty()) {
            message += "\nQueued, never delivered:";
            for (const auto& [at, subscriptions] : queued) {
               message += std::format("\n  {}:{}", at.first, at.second);
               if (subscriptions > 1) {
                  message += std::format(" ({} subscriptions)", subscriptions);
               }
            }
         }
         throw std::runtime_error(message);
      }
      catch (...) {
         Internal::reportException(std::current_exception());
      }
   }

   std::mutex myMutex;
   std::condition_variable myWakeUp;
   std::condition_variable myReturned;      // A worker has returned from run()
   std::deque<Job> myQueue;                 // Guarded by myMutex
   unsigned mySleepers { 0 };               // Guarded by myMutex; workers waiting for a task
   bool myWakeUpPending { false };          // Guarded by myMutex; a worker is notified, not yet awake
   std::atomic<bool> myStopped { false };   // Written under myMutex; a worker reads it after each task
   const bool myStopsAtDetach;              // stop() runs after Windows has ended the workers
   std::vector<Worker> myWorkers;           // Per thread
   std::vector<std::thread> myThreads;
};

ThreadPool& createThreadPool()
{
   // Taking the limit closes it for setThreadPoolMaxThreads()
   const unsigned maxThreads = theMaxThreads.exchange(PoolBuilt);
   try {
      // NOLINTNEXTLINE(cppcoreguidelines-owning-memory) - intentionally never destroyed
      return *new ThreadPool(std::clamp(std::thread::hardware_concurrency(), 1u, maxThreads));
   }
   catch (...) {
      // The next use tries again
      theMaxThreads.store(maxThreads);
      throw;
   }
}

// Built on first use (Meyer's singleton): avoids the static initialization order fiasco.
// Never destroyed: a static object destroyed after it may still post. It stops at exit, where
// functions registered with atexit run among the destructors of static objects.
ThreadPool& threadPool()
{
   static ThreadPool& instance = []() -> ThreadPool& {
      ThreadPool& pool = createThreadPool();

#if defined(_MSC_VER)
      // With the dynamic C runtime (/MD), the process-wide list, where exit() runs it. In a DLL,
      // atexit() would choose the DLL's own list, which runs only after Windows has ended the pool's threads.
      // Pinned, so this module stays loaded until exit() calls it: otherwise the last of the pool's threads,
      // which keep it loaded, would unload it in the middle of exit()
      pinThisModule();
      (void)_crt_atexit([]() noexcept { threadPool().stop(); });

#else
      (void)std::atexit([]() noexcept { threadPool().stop(); });
#endif
      return pool;
   }();
   return instance;
}
}   // namespace

bool setThreadPoolMaxThreads(const unsigned maxThreads)
{
   if (maxThreads == 0) {
      throw std::invalid_argument("rose-events: the thread pool needs at least one thread");
   }
   unsigned current = theMaxThreads.load();
   do {
      if (current == PoolBuilt) {
         return false;
      }
   } while (!theMaxThreads.compare_exchange_weak(current, maxThreads));
   return true;
}

namespace Internal
{
void postToThreadPool(Task task)
{
   threadPool().post(std::move(task), nullptr);
}

void postToThreadPool(Task task, const ConnectionBase& connection)
{
   threadPool().post(std::move(task), &connection);
}

const std::shared_ptr<const Executor>& defaultExecutor()
{
   // Never destroyed, as the pool: a static object destroyed after it may still subscribe
   static const auto& Instance = *new std::shared_ptr<const Executor>(
      std::make_shared<const Executor>([](Task task) { postToThreadPool(std::move(task)); }));
   return Instance;
}
}   // namespace Internal
}   // namespace rose_events::inline ROSE_EVENTS_ABI_NAMESPACE
