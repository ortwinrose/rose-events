// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <format>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <version>
#include "detail/EventHandler.h"
#include "detail/PlatformDefs.h"   // Suppress warnings across various compilers in uniform way

// Marks the functions of the compiled part, which holds the process-wide state.
// ROSE_EVENTS_SHARED: the compiled part is a shared library;
// ROSE_EVENTS_BUILDING: this is that library.
// NOLINTBEGIN(cppcoreguidelines-macro-usage)
#if !defined(ROSE_EVENTS_SHARED)
#  define ROSE_EVENTS_API
#elif defined(_WIN32)
#  if defined(ROSE_EVENTS_BUILDING)
#    define ROSE_EVENTS_API __declspec(dllexport)
#  else
#    define ROSE_EVENTS_API __declspec(dllimport)
#  endif
#else
#  define ROSE_EVENTS_API __attribute__((visibility("default")))
#endif
// NOLINTEND(cppcoreguidelines-macro-usage)

ROSE_EVENTS_DISABLE_WARNING_PUSH
ROSE_EVENTS_DISABLE_WARNINGNR(26446)   // We do not use gsl::at() for efficiency reasons
ROSE_EVENTS_DISABLE_WARNINGNR(26482)   // Can't always index into arrays using constant expressions

// ===========================================================================
// Part of the Event Framework.
//
// This part provides Delegates and Events, and their subscriptions: the
// Subscription a receiver keeps, and the connection it shares with the event.
// Only one handler can be subscribed to a Delegate at any time. Therefore,
// a Delegate may return a value.
// Any number of handlers can be subscribed to an Event. Their return type
// thus must be void.
//
// subscribe() takes a callable, or an object and a member function of it.
//
// setExceptionHook() installs the function that receives the failures during
// event delivery.
//
// Passkey<T> restricts a constructor to T, typically to the factory method of a
// receiver.
// ===========================================================================

/// Thread-safe events for C++20.
///
/// This library provides an event framework for multithreaded programs.
/// It offers three types, which differ in how they call their handlers:
/// - `Event` calls each handler at once, on the emitting thread.
/// - `AsyncEvent` calls each handler later, on the executor of its subscription.
/// - `Delegate` calls at most one handler, which may return a value.
///
/// A `Subscription` keeps its handler subscribed until it is reset or destroyed.
///
/// Link the shared build (`BUILD_SHARED_LIBS=ON`) if several binaries of a program use rose-events.
/// Linked statically, a handler that resets its own subscription can deadlock, and the exception
/// hook covers only the binary that set it.
namespace rose_events
{
inline namespace ROSE_EVENTS_ABI_NAMESPACE
{
/// Receives the failures during event delivery.
///
/// Install one with `setExceptionHook()` to send the failures that no caller can catch to the
/// program's own log.
///
/// The failures are:
///
/// - exceptions from handlers of an `Event` or `AsyncEvent`,
/// - rejected or lost tasks,
/// - failed argument copies, and
/// - long waits when unsubscribing (see `setResetReportDelay()`).
///
/// A report about a handler names where it subscribed. For its exception or a rejected task,
/// `std::rethrow_if_nested` gives the original exception. The default hook writes each report to
/// `stderr`; `setExceptionHook()` installs another one. A hook:
///
/// - runs on the thread where the failure occurred, possibly on several threads at once, so it must
///   be thread-safe;
/// - should not throw; if it does, the original failure is written to `stderr` instead;
/// - must not emit, subscribe or unsubscribe, nor destroy a receiver: it may be called again, or
///   run inside a `reset()` that waits;
/// - may lock a mutex only if no thread emits an event or waits while holding it;
/// - may run at exit, after `main()` has returned.
using ExceptionHook = void (*)(const std::exception_ptr&);

namespace Internal
{
// -----------------------------------------------------------------------------
// Failure reports
// -----------------------------------------------------------------------------
inline void printException(const std::exception_ptr& exc) noexcept
{
   try {
      std::rethrow_exception(exc);
   }
   catch (const std::exception& e) {
      ROSE_EVENTS_SUPPRESS_WARNINGNR(26447)   // MSVC declares std::exception::what() without noexcept
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg) - cannot throw, unlike std::format
      std::ignore = std::fprintf(stderr, "rose-events: %s\n", e.what());
   }
   catch (...) {
      std::ignore = std::fputs("rose-events: an exception not derived from std::exception\n", stderr);
   }
}

/// The installed exception hook; valid before and after any static object uses it
ROSE_EVENTS_API std::atomic<ExceptionHook>& exceptionHook() noexcept;

/// How long disconnect() waits for running handlers before it tells the exception hook; the wait
/// continues. Zero or negative: no report.
ROSE_EVENTS_API std::atomic<std::chrono::milliseconds>& maxWaitOnDisconnect() noexcept;

// Passes exc to the exception hook; writes it to stderr if the hook throws
inline void reportException(const std::exception_ptr& exc) noexcept
{
   try {
      exceptionHook().load(std::memory_order_acquire)(exc);
   }
   catch (...) {
      // The hook failed; the exception still must not go unreported
      printException(exc);
   }
}

/// what() of exc, or a fixed text for an exception not derived from std::exception
inline std::string describeException(const std::exception_ptr& exc)
{
   try {
      std::rethrow_exception(exc);
   }
   catch (const std::exception& e) {
      return e.what();
   }
   catch (...) {
      return "an exception not derived from std::exception";
   }
}

/// The location as "file:line"
inline std::string sayLocation(const std::source_location& loc)
{
   return std::format("{}:{}", loc.file_name(), loc.line());
}

inline void reportLongWait(const std::chrono::milliseconds delay,
                           const std::source_location& subscribedAt) noexcept
{
   try {
      throw std::runtime_error(
         std::format("unsubscribing the handler subscribed at {} has waited {} ms for "
                     "the calls in progress, and keeps waiting: a handler is slow or deadlocked",
                     sayLocation(subscribedAt), delay.count()));
   }
   catch (...) {
      reportException(std::current_exception());
   }
}

/// Calls done() until it returns true. If that takes longer than some threshold, tells the
/// exception hook once, naming where the subscription was made, and keeps waiting.
// Polls rather than blocks: a timed mutex would slow down every handler call on some platforms,
// and a wait for a counter has nothing to block on. A collision with a running handler is rare.
template <typename Fct>
void pollUntil(const Fct& done, const std::source_location& subscribedAt) noexcept
{
   if (done()) {
      return;
   }
   using std::chrono::duration_cast, std::chrono::milliseconds, std::chrono::steady_clock;
   constexpr int numYields = 100;
   const auto maxWait = maxWaitOnDisconnect().load(std::memory_order_relaxed);
   const auto start = steady_clock::now();

   bool reported = maxWait <= milliseconds::zero();
   for (int attempt = 0; !done(); ++attempt) {
      if (attempt < numYields) {
         // Fast path: a yield keeps the thread scheduled
         std::this_thread::yield();
      }
      else {
         // The scheduler may run other threads meanwhile
         // sleep_for of 1 ms does not throw in practice; terminate if it does
         ROSE_EVENTS_SUPPRESS_WARNINGNR(26447)
         std::this_thread::sleep_for(milliseconds(1));
      }

      // Compared in milliseconds: converting maxWait to the clock's nanoseconds may overflow
      if (!reported && duration_cast<milliseconds>(steady_clock::now() - start) >= maxWait) {
         reportLongWait(maxWait, subscribedAt);
         reported = true;
      }
   }
}

// -----------------------------------------------------------------------------
// Argument checks
// -----------------------------------------------------------------------------
// Concept to check for move-only types
template <typename TArg>
concept MoveOnly = !std::is_copy_assignable_v<TArg> && !std::is_copy_constructible_v<TArg>;

template <typename... Ts>
concept AnyMoveOnly = (MoveOnly<Ts> || ...);

template <typename... Ts>
concept AnyRvalueReference = (std::is_rvalue_reference_v<Ts> || ...);

// Diagnostic helper that reports first move-only type with position and type name
template <size_t Index, typename TArg, typename... Rest>
consteval void locate_move_only_arg()
{
   if constexpr (MoveOnly<TArg>) {
      // This is the first move-only type argument; provide detailed explanation and solution
      static_assert(DependentFalse<TArg>,
                    "Event and AsyncEvent do not support move-only argument types.\n"
                    "==================================================================\n"
                    "See 'locate_move_only_arg<idx, type>' in the error messages:\n"
                    "  idx  = index of first move-only argument in argument list,\n"
                    "  type = type of first move-only argument.\n"
                    "-----------------------------------------------------\n"
                    "SOLUTION: Use std::shared_ptr<const T>: all handlers read one object,\n"
                    "          and a std::unique_ptr<T> argument converts to it.\n"
                    "          A Delegate<>, which has one handler, carries move-only types.\n"
                    "==================================================================");
   }
   else if constexpr (sizeof...(Rest) > 0) {
      // continue with checking the next argument
      locate_move_only_arg<Index + 1, Rest...>();
   }
}

// Diagnostic helper that reports first rvalue-reference type with position and type name
template <size_t Index, typename TArg, typename... Rest>
consteval void locate_rvalue_reference_arg()
{
   if constexpr (std::is_rvalue_reference_v<TArg>) {
      static_assert(DependentFalse<TArg>,
                    "Event does not support rvalue-reference argument types.\n"
                    "==================================================================\n"
                    "See 'locate_rvalue_reference_arg<idx, type>' in the error messages:\n"
                    "  idx  = index of first rvalue-reference argument in argument list,\n"
                    "  type = type of first rvalue-reference argument.\n"
                    "-----------------------------------------------------\n"
                    "REASON: Every handler would receive the same object,\n"
                    "        and the first to move from it empties it.\n"
                    "-----------------------------------------------------\n"
                    "SOLUTION: Pass by value or by reference.\n"
                    "          A Delegate<>, which has one handler, carries rvalue references.\n"
                    "==================================================================");
   }
   else if constexpr (sizeof...(Rest) > 0) {
      locate_rvalue_reference_arg<Index + 1, Rest...>();
   }
}

// -----------------------------------------------------------------------------
// Emission tracking
// -----------------------------------------------------------------------------
/// Number of emissions and asynchronous handler calls in progress on the calling thread
ROSE_EVENTS_API int& emissionDepth() noexcept;

/// Marks the current thread as inside an emission (an Event emission, a Delegate call or an
/// asynchronous handler call) while it lives. A reset() of an Event or Delegate subscription
/// inside the scope does not wait.
// nodiscard: catches EmissionScope(); — a temporary ends the scope in the same statement
class [[nodiscard]] EmissionScope
{
public:
   EmissionScope() noexcept : myDepth(emissionDepth()) { ++myDepth; }
   ~EmissionScope() { --myDepth; }

   // Rule of 6 - not copyable or movable: it marks the scope of one call on one thread
   EmissionScope(const EmissionScope&) = delete;
   EmissionScope& operator=(const EmissionScope&) = delete;
   EmissionScope(EmissionScope&&) = delete;
   EmissionScope& operator=(EmissionScope&&) = delete;

private:
   int& myDepth;   // One call to reach it per scope
};

[[nodiscard]] inline bool insideEmission() noexcept
{
   return emissionDepth() > 0;
}

// NOLINTBEGIN(cppcoreguidelines-pro-bounds-*) - efficiency accessing myActive
/// Counts the emissions of one Event, or the calls of one Delegate, in progress,
/// so that unsubscribing can wait for them. Shared by the event and its connections:
/// a Subscription may outlive its event.
// Two counters take turns: a wait drains one while new emissions register on the other,
// so a stream of emissions cannot starve the wait.
class EmissionTracker
{
public:
   /// Marks one emission or Delegate call as in progress while it lives;
   /// the thread counts as inside an emission meanwhile.
   class [[nodiscard]] Registration
   {
   public:
      explicit Registration(EmissionTracker& tracker) noexcept
         : myCounter(tracker.myActive[tracker.myEpoch.load(std::memory_order_relaxed)])
      {
         // seq_cst: the emission's later tests of "connected" either see a disconnection,
         // or the waiting reset sees this registration (both sides are sequentially consistent)
         myCounter.fetch_add(1, std::memory_order_seq_cst);
      }

      ~Registration() { myCounter.fetch_sub(1, std::memory_order_release); }

      // Rule of 6 - not copyable or movable: it stands for one emission in progress
      Registration(const Registration&) = delete;
      Registration& operator=(const Registration&) = delete;
      Registration(Registration&&) = delete;
      Registration& operator=(Registration&&) = delete;

   private:
      std::atomic<int>& myCounter;
      EmissionScope myScope;
   };

   EmissionTracker() = default;
   ~EmissionTracker() = default;

   // Rule of 6 - not copyable or movable (mutex, atomics; registrations refer to the counters)
   EmissionTracker(const EmissionTracker&) = delete;
   EmissionTracker& operator=(const EmissionTracker&) = delete;
   EmissionTracker(EmissionTracker&&) = delete;
   EmissionTracker& operator=(EmissionTracker&&) = delete;

   /// Notes that a connection sharing this tracker was disconnected, so its event's list looks for it
   void noteDisconnection() noexcept { myDisconnections.fetch_add(1, std::memory_order_release); }

   /// Number of disconnections noted so far; it only grows (and may wrap around)
   // Acquire: whoever sees a count also sees those connections disconnected
   [[nodiscard]] unsigned disconnections() const noexcept
   {
      return myDisconnections.load(std::memory_order_acquire);
   }

   /// Returns once every emission that registered before the call has finished. The caller has
   /// marked its connection disconnected before, so an emission that registers later skips it.
   // A failed lock leaves no safe way out: noexcept terminates
   void waitForEmissions(const std::source_location& subscribedAt) noexcept
   {
      // Nothing in progress: an emission that registers from now on sees the disconnection
      if (myActive[0].load(std::memory_order_seq_cst) == 0 &&
          myActive[1].load(std::memory_order_seq_cst) == 0) {
         return;
      }

      // One waiter at a time switches the counters
      std::lock_guard lock(myWaitMutex);
      unsigned draining = switchCounters();
      bool otherDrained = false;
      pollUntil(
         [this, &draining, &otherDrained]() noexcept {
            if (myActive[draining].load(std::memory_order_seq_cst) != 0) {
               return false;
            }
            if (otherDrained) {
               return true;
            }
            // The other counter may still hold emissions that registered before this wait began
            otherDrained = true;
            draining = switchCounters();
            return myActive[draining].load(std::memory_order_seq_cst) == 0;
         },
         subscribedAt);
   }

private:
   // New emissions register on the other counter from now on; returns the one to drain.
   // Relaxed: finality rests on the counters and "connected"; the switch only keeps a wait from starving.
   unsigned switchCounters() noexcept
   {
      const unsigned current = myEpoch.load(std::memory_order_relaxed);
      myEpoch.store(current ^ 1U, std::memory_order_relaxed);
      return current;
   }

   std::mutex myWaitMutex;
   std::atomic<unsigned> myEpoch { 0 };
   std::array<std::atomic<int>, 2> myActive {};
   std::atomic<unsigned> myDisconnections { 0 };
};
// NOLINTEND(cppcoreguidelines-pro-bounds-*)

// -----------------------------------------------------------------------------
// Connections
// -----------------------------------------------------------------------------
/// One subscription, owned by its event and by each emission or queued call in progress; its
/// Subscription refers to it without owning it.
class ConnectionBase
{
public:
   explicit ConnectionBase(const std::source_location& subscribedAt) noexcept : mySubscribedAt(subscribedAt)
   {}
   virtual ~ConnectionBase() = default;

   // Rule of 6 - not copyable or movable (atomic; shared by event and Subscription)
   ConnectionBase(const ConnectionBase&) = delete;
   ConnectionBase& operator=(const ConnectionBase&) = delete;
   ConnectionBase(ConnectionBase&&) noexcept = delete;
   ConnectionBase& operator=(ConnectionBase&&) noexcept = delete;

   /// The handler is never called again once this call completes. What it waits for depends on the
   /// kind of event; called from within a handler, the current call completes.
   virtual void disconnect() noexcept = 0;

   /// Where the handler was subscribed
   [[nodiscard]] const std::source_location& subscribedAt() const noexcept { return mySubscribedAt; }

   // Sequentially consistent, as markDisconnected(): see EmissionTracker::Registration
   [[nodiscard]] bool connected() const noexcept { return myConnected.load(std::memory_order_seq_cst); }

protected:
   void markDisconnected() noexcept { myConnected.store(false, std::memory_order_seq_cst); }

private:
   // Provide information where the subscription was created
   const std::source_location mySubscribedAt;

   // Read without a lock by the emissions and by the event's clean-up
   std::atomic<bool> myConnected { true };
};

// How an emission passes an argument to its handlers: a class by value as a reference to the
// emission's own object, which a handler taking const T& reads without a copy
template <class T>
using PassedAs = std::conditional_t<std::is_class_v<T>, T&, T>;

// How a handler that must leave the arguments intact receives them
template <class T>
using SharedAs = std::conditional_t<std::is_class_v<T>, const T&, T>;

// Declare the primary template first, so the following partial specialization is allowed
template <typename Signature>
class Connection;

/// Connection for a callable returning some value (any for Delegates, void for events)
template <typename RetType, typename... Args>
class Connection<RetType(Args...)> : public ConnectionBase
{
public:
   /// Called with mayMove set only for the last handler of an emission, which may take the arguments over
   using HandlerType = std::function<RetType(bool mayMove, PassedAs<Args>...)>;

   /// The handler for callable: a by-value parameter gets its own copy, unless mayMove allows a move
   template <class TCallable>
   static HandlerType wrap(TCallable callable)
   {
      return [fct = std::move(callable)]([[maybe_unused]] const bool mayMove,
                                         PassedAs<Args>... args) mutable -> RetType {
         // Only a Delegate takes arguments that cannot be shared; it always passes mayMove
         if constexpr (!AnyMoveOnly<Args...> && !AnyRvalueReference<Args...>) {
            if (!mayMove) {
               return std::invoke(fct, static_cast<SharedAs<Args>>(args)...);
            }
         }
         return std::invoke(fct, std::forward<Args>(args)...);
      };
   }

   Connection(HandlerType handler, const std::source_location& subscribedAt) noexcept
      : ConnectionBase(subscribedAt), myHandler(std::move(handler))
   {}
   ~Connection() override = default;

   // Rule of 6 - not copyable or movable (see ConnectionBase)
   Connection(const Connection&) = delete;
   Connection& operator=(const Connection&) = delete;
   Connection(Connection&&) noexcept = delete;
   Connection& operator=(Connection&&) noexcept = delete;

   [[nodiscard]] const HandlerType& handler() const noexcept { return myHandler; }

   /// Call from a catch block: forwards it to the exception hook, naming this handler
   void reportCurrentException(const std::string_view failure) const noexcept
   {
      auto exc = std::current_exception();
      try {
         // throw a nested_exception, which also contains std::current_exception(), so the original
         // is preserved and can get extracted using std::rethrow_if_nested(nested_exception).
         std::throw_with_nested(
            std::runtime_error(std::format("{} of the handler subscribed at {}: {}", failure,
                                           sayLocation(subscribedAt()), describeException(exc))));
      }
      catch (const std::nested_exception&) {
         // Overwrite so we get both the runtime_error with its details and the original exception
         exc = std::current_exception();
      }
      catch (...) {   // NOLINT(bugprone-empty-catch)
         // any problem (such as out-of-memory) leaves us with the original exception
      }
      reportException(exc);
   }

private:
   // Kept until the last owner lets go, so a call in progress never loses it
   const HandlerType myHandler;
};

/// A subscription to a Delegate or Event. Its handler may run on several threads at once;
/// unsubscribing waits for the emissions in progress through the tracker.
template <typename Signature>
class SyncConnection final : public Connection<Signature>
{
public:
   SyncConnection(Connection<Signature>::HandlerType handler, std::shared_ptr<EmissionTracker> tracker,
                  const std::source_location& subscribedAt) noexcept
      : Connection<Signature>(std::move(handler), subscribedAt), myTracker(std::move(tracker))
   {}
   ~SyncConnection() override = default;

   // Rule of 6 - not copyable or movable (see ConnectionBase)
   SyncConnection(const SyncConnection&) = delete;
   SyncConnection& operator=(const SyncConnection&) = delete;
   SyncConnection(SyncConnection&&) noexcept = delete;
   SyncConnection& operator=(SyncConnection&&) noexcept = delete;

   /// Waits for the emissions in progress, unless called within an emission: there, it only
   /// stops new calls, since waiting could close a cycle with another thread's emission.
   void disconnect() noexcept override
   {
      this->markDisconnected();
      myTracker->noteDisconnection();
      if (!insideEmission()) {
         myTracker->waitForEmissions(this->subscribedAt());
      }
   }

   [[nodiscard]] EmissionTracker& tracker() const noexcept { return *myTracker; }

private:
   const std::shared_ptr<EmissionTracker> myTracker;
};

#if defined(__cpp_lib_atomic_shared_ptr)
template <class T>
using AtomicSharedPtr = std::atomic<std::shared_ptr<T>>;
#else
/// The operations of std::atomic<std::shared_ptr<T>> that Delegate uses,
/// for a standard library without that specialization (libc++).
// A failed lock leaves no safe way out: noexcept terminates
template <class T>
class AtomicSharedPtr
{
public:
   AtomicSharedPtr() noexcept = default;
   explicit AtomicSharedPtr(std::shared_ptr<T> desired) noexcept : myPtr(std::move(desired)) {}
   ~AtomicSharedPtr() = default;

   // Rule of 6 - not copyable or movable, as std::atomic (mutex)
   AtomicSharedPtr(const AtomicSharedPtr&) = delete;
   AtomicSharedPtr& operator=(const AtomicSharedPtr&) = delete;
   AtomicSharedPtr(AtomicSharedPtr&&) = delete;
   AtomicSharedPtr& operator=(AtomicSharedPtr&&) = delete;

   [[nodiscard]] std::shared_ptr<T> load() const noexcept
   {
      std::lock_guard lock(myMutex);
      return myPtr;
   }

   // The pointer replaced is released after the lock
   void store(std::shared_ptr<T> desired) noexcept { std::ignore = exchange(std::move(desired)); }

   std::shared_ptr<T> exchange(std::shared_ptr<T> desired) noexcept
   {
      std::lock_guard lock(myMutex);
      myPtr.swap(desired);
      return desired;
   }

private:
   mutable std::mutex myMutex;
   std::shared_ptr<T> myPtr;   // Guarded by myMutex
};
#endif

// GCC defines __SANITIZE_THREAD__; Clang only answers __has_feature
#if defined(__SANITIZE_THREAD__)
inline constexpr bool UnderThreadSanitizer = true;
#elif defined(__has_feature)
#  if __has_feature(thread_sanitizer)
inline constexpr bool UnderThreadSanitizer = true;
#  else
inline constexpr bool UnderThreadSanitizer = false;
#  endif
#else
inline constexpr bool UnderThreadSanitizer = false;
#endif

/// The subscriptions of one multicast event; shared by Event and AsyncEvent.
/// Copy-on-write: an emission shares the current list instead of copying it.
template <class TConnection>
class ConnectionList
{
public:
   using ConnectionType = TConnection;
   using List = std::vector<std::shared_ptr<ConnectionType>>;

   ConnectionList() = default;
   ~ConnectionList() = default;

   ConnectionList(ConnectionList&& obj) noexcept
   {
      std::lock_guard lock(obj.myMutex);
      // NOLINTBEGIN(cppcoreguidelines-prefer-member-initializer) - obj must be locked first
      myConnections = std::move(obj.myConnections);
      myDisconnectionsSeen = obj.myDisconnectionsSeen;
      // NOLINTEND(cppcoreguidelines-prefer-member-initializer)
   }

   ConnectionList& operator=(ConnectionList&& rhs) noexcept
   {
      // Released after the locks: the last reference to a connection may run application code
      // ReSharper disable once CppEntityAssignedButNoRead - replaced is deleted when method is left
      std::shared_ptr<List> replaced;
      if (this != &rhs) {
         std::scoped_lock lock(myMutex, rhs.myMutex);
         replaced = std::exchange(myConnections, std::move(rhs.myConnections));
         myDisconnectionsSeen = rhs.myDisconnectionsSeen;
      }
      return *this;
   }

   // Rule of 6 - not copyable (mutex)
   ConnectionList(const ConnectionList&) = delete;
   ConnectionList& operator=(const ConnectionList&) = delete;

   /// Appends a connection for handler; extra goes to the connection's constructor. Returns a reference
   /// to it that does not keep it, for its Subscription
   template <typename... Extra>
   std::weak_ptr<ConnectionBase> add(ConnectionType::HandlerType handler, Extra&&... extra)
   {
      auto connection = std::make_shared<ConnectionType>(std::move(handler), std::forward<Extra>(extra)...);
      // Referred to first, so the connection itself moves into the list without a further reference count
      std::weak_ptr<ConnectionBase> subscribed { connection };
      std::optional<Dropped> dropped;
      std::lock_guard lock(myMutex);
      if (listIsExclusive()) {
         if (!myConnections->empty() && mayHoldDisconnected()) {
            const auto first = std::ranges::find_if(*myConnections, isDisconnected);
            if (first != myConnections->end()) {
               eraseDisconnected(first, dropped.emplace());
            }
         }
         myConnections->push_back(std::move(connection));
         return subscribed;
      }
      // Dropping subscriptions reset meanwhile costs nothing extra here, as the list is rebuilt anyway
      List connections = connectedOnly();
      connections.push_back(std::move(connection));
      dropped.emplace().list = std::exchange(myConnections, std::make_shared<List>(std::move(connections)));
      return subscribed;
   }

   /// The current connections, to call them without the lock; nullptr or empty if there are none.
   /// The list does not change while it is shared: a subscription made meanwhile goes into a new one.
   ///
   /// @note Modifies myConnections (marked mutable) during const event emission, to drop
   /// unsubscribed ones. This preserves logical const-ness: they are already "gone" from
   /// the observer's perspective. Physical removal is internal bookkeeping.
   [[nodiscard]] std::shared_ptr<const List> snapshot() const
   {
      std::optional<Dropped> dropped;
      std::lock_guard lock(myMutex);
      removeDisconnected(dropped);
      return myConnections;
   }

   /// Calls fct(connections) under the lock, after removing the ones unsubscribed meanwhile.
   /// fct runs under the lock: it must not call back into this list.
   /// Returns the list fct got, to use it after the lock (see snapshot);
   /// nullptr or empty if there are none.
   // A callback rather than an exposed lock: the mutex stays private, the lock is held for
   // exactly this call, and fct gets a span it cannot keep beyond it.
   template <typename Fct>
   std::shared_ptr<const List> withLockedConnections(Fct&& fct) const
   {
      std::optional<Dropped> dropped;
      std::lock_guard lock(myMutex);
      removeDisconnected(dropped);
      using Span = std::span<const std::shared_ptr<ConnectionType>>;
      std::forward<Fct>(fct)(myConnections ? Span(*myConnections) : Span());
      return myConnections;
   }

   /// Number of connected handlers; drops the disconnected ones first
   [[nodiscard]] size_t numConnected() const
   {
      std::optional<Dropped> dropped;
      std::lock_guard lock(myMutex);
      removeDisconnected(dropped);
      return myConnections ? myConnections->size() : 0;
   }

private:
   /// Connections the list lets go under its lock. Declared before the lock, so they are released
   /// after it: the last reference destroys the handler, which may run application code.
   /// Held in a std::optional, built only when something is dropped.
   struct Dropped
   {
      // The usual case, a few at a time, needs no allocation
      std::array<std::shared_ptr<ConnectionType>, 4> few;
      std::size_t numFew = 0;
      List more;
      std::shared_ptr<List> list;

      [[nodiscard]] bool hasRoom() const noexcept
      {
         return numFew < few.size() || more.size() < more.capacity();
      }

      // Does not throw while hasRoom()
      void add(std::shared_ptr<ConnectionType> connection)
      {
         if (numFew < few.size()) {
            ROSE_EVENTS_SUPPRESS_WARNINGNR(26482)   // numFew < few.size() is checked on the line before
            few[numFew] = std::move(connection);    // NOLINT(cppcoreguidelines-pro-bounds-*)
            ++numFew;
         }
         else {
            more.push_back(std::move(connection));
         }
      }
   };

   // Expects myMutex to be held
   [[nodiscard]] List connectedOnly() const
   {
      List connections;
      if (myConnections) {
         connections.reserve(myConnections->size() + 1);
         std::ranges::copy_if(*myConnections, std::back_inserter(connections), &ConnectionType::connected);
      }
      return connections;
   }

   // Expects myMutex to be held. True if no emission holds the list, so it may change in place.
   // Only this lock hands out new references, so the count cannot rise meanwhile.
   [[nodiscard]] bool listIsExclusive() const noexcept
   {
      if constexpr (UnderThreadSanitizer) {
         // TSan ignores the fence below and would report each change in place as a race
         return false;
      }
      else {
         if (myConnections.use_count() != 1) {
            return false;
         }
         // use_count() is a relaxed load: this pairs with the release of the last emission's reference
         std::atomic_thread_fence(std::memory_order_acquire);
         return true;
      }
   }

   // Expects myMutex to be held and the list to be non-empty. False if no connection can have been
   // disconnected since the last look. An Event's connections share its tracker, which counts their
   // disconnections; an AsyncEvent's are not counted, so its list always looks.
   [[nodiscard]] bool mayHoldDisconnected() const noexcept
   {
      if constexpr (requires(const ConnectionType& connection) { connection.tracker().disconnections(); }) {
         const unsigned disconnections = myConnections->front()->tracker().disconnections();
         return std::exchange(myDisconnectionsSeen, disconnections) != disconnections;
      }
      else {
         return true;
      }
   }

   ROSE_EVENTS_SUPPRESS_WARNINGNR(26415 26418)   // Signature required since used as predicate
   [[nodiscard]] static bool isDisconnected(const std::shared_ptr<ConnectionType>& connection) noexcept
   {
      return !connection->connected();
   }

   // Expects myMutex to be held and the list to be exclusive; moves the disconnected ones from first on
   // to dropped
   void eraseDisconnected(const List::iterator first, Dropped& dropped) const
   {
      auto& connections = *myConnections;

      // Reserved first: once the loop moves elements, nothing may throw
      ROSE_EVENTS_SUPPRESS_WARNINGNR(26472)   // The result of std::count_if is never negative
      const auto numDropped = static_cast<size_t>(std::count_if(first, connections.end(), isDisconnected));
      if (numDropped > dropped.few.size()) {
         dropped.more.reserve(numDropped - dropped.few.size());
      }
      auto kept = first;
      for (auto it = first; it != connections.end(); ++it) {
         // One disconnected on another thread since the count finds no room: it stays until the next look,
         // which sees its disconnection counted
         if ((*it)->connected() || !dropped.hasRoom()) {
            *kept = std::move(*it);
            ++kept;
         }
         else {
            dropped.add(std::move(*it));
         }
      }
      connections.erase(kept, connections.end());
   }

   // Expects myMutex to be held; a list that emissions are reading is replaced, not changed.
   void removeDisconnected(std::optional<Dropped>& dropped) const
   {
      if (!myConnections || myConnections->empty() || !mayHoldDisconnected()) {
         return;
      }
      const auto first = std::ranges::find_if(*myConnections, isDisconnected);
      if (first != myConnections->end()) {
         if (listIsExclusive()) {
            eraseDisconnected(first, dropped.emplace());
            return;
         }
         List connections = connectedOnly();
         auto replacement = connections.empty() ? nullptr : std::make_shared<List>(std::move(connections));
         dropped.emplace().list = std::exchange(myConnections, std::move(replacement));
      }
   }

   // Changed in place only while no emission holds it; otherwise replaced as a whole. Mutable: dropping
   // unsubscribed ones during const event emission is internal bookkeeping, not a change to observable state
   mutable std::shared_ptr<List> myConnections;

   // Mutable: Standard pattern - mutexes are always mutable (locked in const methods)
   mutable std::mutex myMutex;

   // The tracker's count of disconnections when the list last looked for them; moves with the list
   mutable unsigned myDisconnectionsSeen = 0;
};
}   // namespace Internal

/// Installs the function that receives the failures during event delivery.
///
/// Thread-safe.
///
/// @param hook The new hook; `nullptr` restores the default, which writes the failures to `stderr`.
/// @return The hook installed before.
inline ExceptionHook setExceptionHook(const ExceptionHook hook) noexcept
{
   return Internal::exceptionHook().exchange(hook ? hook : ExceptionHook { &Internal::printException },
                                             std::memory_order_acq_rel);
}

/// Sets how long unsubscribing waits for a running handler before it tells the exception hook.
///
/// Unsubscribing keeps waiting afterward: the report means a slow handler or a deadlock.
/// Thread-safe.
///
/// @param delay The new delay, by default 10 s; 0 or a negative delay turns the report off.
/// @return The delay set before.
inline std::chrono::milliseconds setResetReportDelay(const std::chrono::milliseconds delay) noexcept
{
   return Internal::maxWaitOnDisconnect().exchange(delay, std::memory_order_relaxed);
}

/// A key that only `T` can create (passkey idiom).
///
/// Use it to make a factory the only way to create a receiver, so that the factory can subscribe it
/// with a `shared_ptr`.
///
/// A constructor taking a `Passkey<T>` is callable only with a key that `T` made, typically in its
/// factory method. The key may be passed on, e.g. to the constructor of a base class.
///
/// @tparam T The only class that can create the key.
template <class T>
class Passkey
{
   friend T;
   explicit Passkey() = default;
};

template <class Signature>
class Delegate;

template <class Signature>
class Event;

template <class Signature>
class AsyncEvent;

/// Keeps one handler subscribed to a `Delegate`, `Event` or `AsyncEvent`, and unsubscribes it when
/// reset or destroyed.
///
/// Each `subscribe()` returns one; the receiver keeps it as a member for as long as its handler
/// should be called.
///
/// The receiver owns its Subscriptions, so the receiver's lifetime needs no further tracking.
/// A Subscription may outlive its event; it then has nothing left to unsubscribe.
/// Not thread-safe itself: its owner serializes access, as for any other member.
/// A receiver holding the Subscription of a handler bound to itself must delete its move operations.
/// The class is marked `[[nodiscard]]`, so the owner does not forget to keep a Subscription.
class [[nodiscard]] Subscription
{
public:
   /// Holds no handler.
   Subscription() noexcept = default;

   /// Unsubscribes the handler, as `reset()` does.
   ~Subscription() { reset(); }

   /// Takes over the handler of `obj`, which holds none afterward.
   ///
   /// @param obj The Subscription whose handler moves.
   Subscription(Subscription&& obj) noexcept = default;

   /// Unsubscribes the handler held so far, then takes over the one of `rhs`.
   ///
   /// Inside a handler of an `Event` or `Delegate` that may run on other threads, assign no new
   /// subscription to a Subscription: reset it, and subscribe again after the handler has returned.
   ///
   /// @param rhs The Subscription whose handler moves; it holds none afterward.
   /// @return `*this`.
   Subscription& operator=(Subscription&& rhs) noexcept
   {
      if (this != &rhs) {
         reset();
         myConnection = std::move(rhs.myConnection);
      }
      return *this;
   }

   Subscription(const Subscription&) = delete;
   Subscription& operator=(const Subscription&) = delete;

   /// Unsubscribes the handler; it is never called again, also not by an emission queued before.
   ///
   /// It returns once no call of the handler runs, so never call it while holding a lock. Two cases
   /// inside a handler differ:
   ///
   /// - A handler that resets its own Subscription completes its current call.
   /// - Inside any handler, the reset of an `Event` or `Delegate` subscription does not wait for
   ///   calls on other threads; a later `reset()` or the destructor outside any handler does.
   void reset() noexcept
   {
      if (const auto connection = myConnection.lock()) {
         connection->disconnect();
      }
      // Within a handler, the disconnection may not have waited: kept, so a later reset() waits
      if (!Internal::insideEmission()) {
         myConnection.reset();
      }
   }

   /// Tells whether the handler may still be called.
   ///
   /// @return `false` once this Subscription is reset (after a reset within a handler, calls on other
   /// threads may still finish), or once its event is destroyed or a later `subscribe()` replaced a
   /// `Delegate`'s handler, and no call of it runs or is queued anymore; `true` before.
   [[nodiscard]] bool connected() const noexcept
   {
      const auto connection = myConnection.lock();
      return connection && connection->connected();
   }

private:
   // Only the events create connected Subscriptions
   template <class Signature>
   friend class Delegate;
   template <class Signature>
   friend class Event;
   template <class Signature>
   friend class AsyncEvent;

   explicit Subscription(std::weak_ptr<Internal::ConnectionBase> connection) noexcept
      : myConnection(std::move(connection))
   {}

   // Does not keep the connection: the event, and each call in progress or queued, do.
   // So the handler, and what it captures, go with the last of them, not with
   // the receiver's Subscription.
   std::weak_ptr<Internal::ConnectionBase> myConnection;
};

/// A thread-safe delegate: it calls at most one handler, which may return a value.
///
/// Use it when one receiver answers a call, such as a request for a value, and the caller needs the
/// answer.
///
/// The handler runs on the calling thread. It may run on several threads at once, as any function
/// called from several threads, and must then protect its own state. The program must hold no lock
/// while it calls the Delegate, and must destroy a receiver outside any handler if its handler may
/// run on other threads.
///
/// @tparam Signature The handler's signature, `RetType(Args...)`.
template <class Signature>
class Delegate;

/// A `Delegate` whose handler has the signature `RetType(Args...)`.
///
/// Use it when one receiver answers a call, such as a request for a value, and the caller needs the
/// answer.
///
/// @tparam RetType The handler's return type.
/// @tparam Args The handler's parameter types.
template <typename RetType, typename... Args>
class Delegate<RetType(Args...)>
{
   using ConnectionType = Internal::SyncConnection<RetType(Args...)>;

public:
   /// Holds no handler.
   Delegate() = default;
   ~Delegate() = default;

   /// Takes over the handler of `obj`, also when moved inside the handler.
   ///
   /// @param obj The moved-from Delegate; it has no handler afterward and may be used again.
   Delegate(Delegate&& obj) noexcept : myConnection(obj.myConnection.exchange(nullptr)) {}

   /// Replaces the handler with the one of `rhs`.
   ///
   /// @param rhs The moved-from Delegate; it has no handler afterward and may be used again.
   /// @return `*this`.
   Delegate& operator=(Delegate&& rhs) noexcept
   {
      if (this != &rhs) {
         myConnection.store(rhs.myConnection.exchange(nullptr));
      }
      return *this;
   }

   // Prevent copying delegates
   Delegate(const Delegate&) = delete;
   Delegate& operator=(const Delegate&) = delete;

   /// Calls the handler subscribed to this Delegate.
   ///
   /// Without a handler, it does nothing if `RetType` is `void`. An exception of the handler passes to
   /// the caller unchanged; the exception hook does not see it. The handler may destroy this Delegate;
   /// the call still returns the handler's result.
   ///
   /// @param args The arguments passed to the handler.
   /// @return The value the handler returns.
   /// @throws std::logic_error if no handler is subscribed and `RetType` is not `void`.
   // ReSharper disable once CppNotAllPathsReturnValue
   RetType operator()(Args... args) const
   {
      // The handler may destroy this Delegate: after the call, only locals are used
      if (const auto connection = myConnection.load()) [[likely]] {
         const Internal::EmissionTracker::Registration registration(connection->tracker());
         if (connection->connected()) [[likely]] {
            return connection->handler()(true, static_cast<Internal::PassedAs<Args>>(args)...);
         }
      }
      if constexpr (!std::is_void_v<RetType>) {
         throw std::logic_error("Attempt to call empty Delegate with non-void return type");
      }
   }

   /// Subscribes a function, lambda or function object, replacing any handler subscribed before.
   ///
   /// @param fct The handler.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error for a null function or an empty function object.
   template <Internal::PlainCallable TCallable>
   Subscription subscribe(TCallable&& fct,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return connect(Internal::makeHandler(std::forward<TCallable>(fct)), subscribedAt);
   }

   /// Subscribes a member function bound to `obj`, replacing any handler subscribed before.
   ///
   /// A const `obj` takes a const member function only. The handler stays bound to `obj`: if `obj`
   /// holds its Subscription, `obj` must delete its move operations.
   ///
   /// @param obj The object, a plain pointer; the compiler rejects a `shared_ptr` or `weak_ptr`.
   /// @param fct The member function.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error if `obj` or `fct` is null.
   template <Internal::ObjectHandle TObject, class TFct>
   Subscription subscribe(TObject&& obj, TFct&& fct,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return connect(Internal::makeBoundHandler(std::forward<TObject>(obj), std::forward<TFct>(fct)),
                     subscribedAt);
   }

   /// Subscribes the overload of an overloaded function that fits this Delegate.
   ///
   /// An overload fits if it returns `RetType`, and takes the Delegate's parameter types, or takes
   /// each trivially copyable type by value and any other as `const T&`.
   ///
   /// @param fct The overloaded name, passed as it is.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   template <class TFct = Internal::FittingFunctionOf<RetType(Args...)>>
      requires Internal::OverloadedFunction<TFct, RetType(Args...)>
   Subscription subscribe(TFct fct, std::source_location subscribedAt = std::source_location::current())
   {
      return std::visit([&](auto overload) { return subscribe(overload, subscribedAt); }, fct.overload);
   }

   /// Subscribes the overload of an overloaded member function of `obj` that fits this Delegate.
   ///
   /// A const `obj` takes a const overload only. The handler stays bound to `obj`: if `obj` holds its
   /// Subscription, `obj` must delete its move operations.
   ///
   /// @param obj The object, a plain pointer.
   /// @param fct The overloaded member function, passed as it is.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   template <Internal::ObjectHandle TObject,
             class TFct = Internal::FittingMemberOf<Internal::ObjectClass<TObject>, RetType(Args...)>>
      requires Internal::OverloadedMember<TFct, TObject, RetType(Args...)>
   Subscription subscribe(TObject&& obj, TFct fct,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return std::visit(
         [&](auto overload) { return subscribe(std::forward<TObject>(obj), overload, subscribedAt); },
         fct.overload);
   }

   /// Tells whether no handler is subscribed.
   ///
   /// @return `true` if no handler is subscribed to this Delegate.
   [[nodiscard]] bool empty() const noexcept
   {
      const auto connection = myConnection.load();
      return !(connection && connection->connected());
   }

private:
   template <Internal::HandlerKind Kind, class Signature, class TCallable>
   // NOLINTNEXTLINE(performance-unnecessary-value-param) - handler is moved from
   Subscription connect(Internal::Handler<Kind, Signature, TCallable> handler,
                        const std::source_location& subscribedAt)
   {
      // A synchronous call could destroy the tracked object on the caller's thread
      static_assert(Kind != Internal::HandlerKind::Tracked,
                    "A Delegate does not support tracked handlers (a shared_ptr or weak_ptr); "
                    "subscribe a plain pointer: subscribe(this, &Class::method)");
      if constexpr (Internal::checkHandler<RetType(Args...), Signature, TCallable>()) {
         // A tracker of its own: unsubscribing waits for the calls of this handler only
         auto connection =
            std::make_shared<ConnectionType>(ConnectionType::wrap(std::move(handler.callable)),
                                             std::make_shared<Internal::EmissionTracker>(), subscribedAt);
         // Referred to first, so the connection itself moves into place without a further reference count
         Subscription subscription { connection };
         myConnection.store(std::move(connection));
         return subscription;
      }
      else {
         // Only compiled when checkHandler() has already failed;
         // the return keeps the discarded branch well-formed
         return Subscription {};
      }
   }

   // Subscribed handler; atomic, as any thread may call, subscribe or move
   Internal::AtomicSharedPtr<ConnectionType> myConnection;
};

/// A thread-safe synchronous event: emitting it calls each of its handlers.
///
/// Use it when the handlers may run on the emitter's thread, and the emitter may wait until they have
/// run.
///
/// The handlers run on the emitter's thread, in the order they subscribed. Each handler receives the
/// emissions of one thread in the order they were emitted. A handler that emits the event again
/// breaks this order: the nested emission reaches all handlers before the outer one reaches those
/// behind it. A handler may run on several threads at once, as any function called from several
/// threads, and must then protect its own state.
///
/// The program must hold no lock while it emits, and must destroy a receiver outside any handler if
/// its handlers may run on other threads.
///
/// @note A handler returns `void`.
/// @note The arguments must be copyable: the compiler rejects move-only types and rvalue
/// references.
///
/// @tparam Signature The handlers' signature, `void(Args...)`.
template <class Signature>
class Event
{
   static_assert(Internal::DependentFalse<Signature>,
                 "Event takes a signature that returns void, e.g. Event<void(int)>; "
                 "use a Delegate for a handler that returns a value");
};

/// An `Event` whose handlers have the signature `void(Args...)`.
///
/// Use it when the handlers may run on the emitter's thread, and the emitter may wait until they have
/// run.
///
/// @tparam Args The handlers' parameter types.
template <typename... Args>
class Event<void(Args...)>
{
   // Compile-time check for move-only types with detailed diagnostic;
   // a class-scope static_assert is evaluated whenever the class is instantiated
   static_assert([] {
      if constexpr (Internal::AnyMoveOnly<Args...>) {
         Internal::locate_move_only_arg<0, Args...>();
      }
      return true;
   }());

   static_assert([] {
      if constexpr (Internal::AnyRvalueReference<Args...>) {
         Internal::locate_rvalue_reference_arg<0, Args...>();
      }
      return true;
   }());

   using ConnectionType = Internal::SyncConnection<void(Args...)>;

public:
   /// Has no handlers.
   Event() = default;
   ~Event() = default;

   /// Takes over the subscriptions of `obj`, also when moved inside a handler.
   ///
   /// @param obj The moved-from event; it has no handlers afterward and may be used again.
   // Both keep the tracker, so a moved-from event needs no new one; a reset of either's subscription
   // then also waits for the other's emissions
   // NOLINTNEXTLINE(cert-oop11-cpp,performance-move-constructor-init) - both keep the tracker
   Event(Event&& obj) noexcept : myConnections(std::move(obj.myConnections)), myTracker(obj.myTracker) {}

   /// Replaces the subscriptions with those of `rhs`.
   ///
   /// @param rhs The moved-from event; it has no handlers afterward and may be used again.
   /// @return `*this`.
   Event& operator=(Event&& rhs) noexcept
   {
      if (this != &rhs) {
         // Tracker first: assigning the connections destroys the old handlers, which may subscribe to
         // this event. Such a subscription must get the new tracker.
         myTracker = rhs.myTracker;
         myConnections = std::move(rhs.myConnections);
      }
      return *this;
   }

   // Prevent copying events
   Event(const Event&) = delete;
   Event& operator=(const Event&) = delete;

   /// Emits the event: calls every subscribed handler, even if some throw an exception.
   ///
   /// Each exception goes to the exception hook (see `setExceptionHook()`), and the last one is
   /// rethrown once every handler has been called. A handler subscribed during the emission is first
   /// called by the next one; a handler unsubscribed during it is skipped. A handler may destroy this
   /// event; the emission still calls the remaining handlers.
   ///
   /// A handler that takes a parameter by value receives its own copy of the argument; the last
   /// handler's copy may be moved from the argument. A handler that takes `const T&` receives the
   /// argument without a copy.
   ///
   /// @param args The arguments passed to each handler.
   void operator()(Args... args) const
   {
      // Optional: MSVC creates, tests and destroys an exception_ptr through library calls,
      // which every emission would pay; an empty optional costs a flag
      std::optional<std::exception_ptr> excPtr;

      // take a snapshot of the currently subscribed handlers; this permits to
      // subscribe (e.g. from within a handler) while the event is emitted.
      // A handler unsubscribed meanwhile is skipped.
      const auto connections = myConnections.snapshot();
      if (!connections || connections->empty()) {
         return;
      }

      // Unsubscribing waits for this emission, unless it skips the handler.
      // A handler may destroy this event: from here on, only locals are used. The snapshot's
      // connections keep the tracker that registration refers to.
      const Internal::EmissionTracker::Registration registration(*myTracker);
      const auto& last = connections->back();
      for (const auto& connection : *connections) {
         try {
            if (connection->connected()) {
               // Only the last handler may move from the arguments; the others read them,
               // or copy them for a by-value parameter
               connection->handler()(&connection == &last, args...);
            }
         }
         catch (...) {
            // Only the last exception is rethrown, so each is reported; all other handlers are still called
            excPtr = std::current_exception();
            connection->reportCurrentException("exception");
         }
      }

      if (excPtr) [[unlikely]] {
         std::rethrow_exception(*excPtr);
      }
   }

   /// Subscribes a function, lambda or function object; each call is a subscription of its own.
   ///
   /// @param fct The handler.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error for a null function or an empty function object.
   template <Internal::PlainCallable TCallable>
   Subscription subscribe(TCallable&& fct,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return connect(Internal::makeHandler(std::forward<TCallable>(fct)), subscribedAt);
   }

   /// Subscribes a member function bound to `obj`; each call is a subscription of its own.
   ///
   /// A const `obj` takes a const member function only. The handler stays bound to `obj`: if `obj`
   /// holds its Subscription, `obj` must delete its move operations.
   ///
   /// @param obj The object, a plain pointer.
   /// @param fct The member function.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error if `obj` or `fct` is null.
   template <Internal::ObjectHandle TObject, class TFct>
   Subscription subscribe(TObject&& obj, TFct&& fct,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return connect(Internal::makeBoundHandler(std::forward<TObject>(obj), std::forward<TFct>(fct)),
                     subscribedAt);
   }

   /// Subscribes the overload of an overloaded function that fits this event.
   ///
   /// An overload fits if it returns `void`, and takes the event's parameter types, or takes each
   /// trivially copyable type by value and any other as `const T&`.
   ///
   /// @param fct The overloaded name, passed as it is.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   template <class TFct = Internal::FittingFunctionOf<void(Args...)>>
      requires Internal::OverloadedFunction<TFct, void(Args...)>
   Subscription subscribe(TFct fct, std::source_location subscribedAt = std::source_location::current())
   {
      return std::visit([&](auto overload) { return subscribe(overload, subscribedAt); }, fct.overload);
   }

   /// Subscribes the overload of an overloaded member function of `obj` that fits this event.
   ///
   /// A const `obj` takes a const overload only. The handler stays bound to `obj`: if `obj` holds its
   /// Subscription, `obj` must delete its move operations.
   ///
   /// @param obj The object, a plain pointer.
   /// @param fct The overloaded member function, passed as it is.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   template <Internal::ObjectHandle TObject,
             class TFct = Internal::FittingMemberOf<Internal::ObjectClass<TObject>, void(Args...)>>
      requires Internal::OverloadedMember<TFct, TObject, void(Args...)>
   Subscription subscribe(TObject&& obj, TFct fct,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return std::visit(
         [&](auto overload) { return subscribe(std::forward<TObject>(obj), overload, subscribedAt); },
         fct.overload);
   }

   /// Counts the handlers subscribed to this event.
   ///
   /// @return The number of handlers subscribed now.
   [[nodiscard]] size_t numHandlers() const { return myConnections.numConnected(); }

   /// Tells whether no handler is subscribed.
   ///
   /// @return `true` if no handler is subscribed to this event.
   [[nodiscard]] bool empty() const { return numHandlers() == 0; }

private:
   template <Internal::HandlerKind Kind, class Signature, class TCallable>
   // NOLINTNEXTLINE(performance-unnecessary-value-param) - handler is moved from
   Subscription connect(Internal::Handler<Kind, Signature, TCallable> handler,
                        const std::source_location& subscribedAt)
   {
      // A synchronous emission could destroy the tracked object on the emitter's thread
      static_assert(Kind != Internal::HandlerKind::Tracked,
                    "An Event does not support tracked handlers (a shared_ptr or weak_ptr); "
                    "subscribe a plain pointer: subscribe(this, &Class::method)");
      if constexpr (Internal::checkHandler<void(Args...), Signature, TCallable>()) {
         // Every connection of this event shares myTracker, which counts their disconnections for the list
         return Subscription(
            myConnections.add(ConnectionType::wrap(std::move(handler.callable)), myTracker, subscribedAt));
      }
      else {
         // Only compiled when checkHandler() has already failed;
         // the return keeps the discarded branch well-formed
         return Subscription {};
      }
   }

   Internal::ConnectionList<ConnectionType> myConnections;

   // Shared with the connections, so their Subscriptions can wait for this event's emissions;
   // never null, also in a moved-from event
   std::shared_ptr<Internal::EmissionTracker> myTracker { std::make_shared<Internal::EmissionTracker>() };
};
}   // namespace ROSE_EVENTS_ABI_NAMESPACE
}   // namespace rose_events
ROSE_EVENTS_DISABLE_WARNING_POP
