// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#pragma once
#include <atomic>
#include <exception>
#include <format>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "Event.h"
#include "detail/EventHandler.h"
#include "detail/PlatformDefs.h"

// ===========================================================================
// Part of the Event Framework.
// This part provides AsyncEvent, whose handlers run later on an executor,
// by default on the shared thread pool.
// ===========================================================================
namespace rose_events::inline ROSE_EVENTS_ABI_NAMESPACE
{
/// The unit of work an `Executor` runs; it knows nothing about the event's arguments.
///
/// An `Executor` receives tasks and calls each at most once, on a thread of its choice.
using Task = std::function<void()>;

/// Where a subscription to an `AsyncEvent` runs its handler.
///
/// Pass one to `subscribe()` to run a handler somewhere other than the shared thread pool, for
/// example on a UI thread.
///
/// It runs each task it is given at most once, on a thread of its choice:
///
/// - as soon as it can: the time a task waits adds to the delay from an emission to its handler call;
/// - never inside the call, which may hold locks of its emitter;
/// - possibly several tasks at the same time;
/// - it stays usable until every task posted to it has run or has been destroyed.
///
/// It may reject a task by throwing; that exception goes to the exception hook.
/// A task that it does not run, with or without throwing, loses the emissions queued for its handler;
/// the exception hook gets their number.
using Executor = std::function<void(Task)>;

/// Limits the number of threads of the shared thread pool.
///
/// The pool never has more threads than the hardware runs concurrently. The limit takes effect only
/// before the pool's first use, which builds the pool.
///
/// @param maxThreads The most threads the pool may have, by default 4.
/// @return `true` if the limit takes effect; `false` once the pool is built.
/// @throws std::invalid_argument for 0.
ROSE_EVENTS_API bool setThreadPoolMaxThreads(unsigned maxThreads);

namespace Internal
{
/// Runs task on the shared thread pool; the default executor of a subscription
ROSE_EVENTS_API void postToThreadPool(Task task);

/// Runs task, which calls the handler of connection and keeps it alive, on the shared thread pool.
/// At exit, the pool names that handler if it is still connected, and its task in progress or queued.
ROSE_EVENTS_API void postToThreadPool(Task task, const ConnectionBase& connection);

/// The executor that posts to the shared thread pool, shared by every subscription made without one
ROSE_EVENTS_API const std::shared_ptr<const Executor>& defaultExecutor();

// -----------------------------------------------------------------------------
// Argument checks
// -----------------------------------------------------------------------------
// A const lvalue reference is fine: the handler refers to the copy made at emission.
// Through any other reference, the handler could only change that copy, not the caller's object.
template <typename TArg>
concept IsWritableReference =
   std::is_rvalue_reference_v<TArg> ||
   (std::is_lvalue_reference_v<TArg> && !std::is_const_v<std::remove_reference_t<TArg>>);

template <typename... Ts>
concept AnyWritableReference = (IsWritableReference<Ts> || ...);

// A pointer to a class, struct or union: the emission copies the pointer without the object
template <typename TArg>
concept IsClassPointer =
   std::is_pointer_v<std::decay_t<TArg>> && (std::is_class_v<std::remove_pointer_t<std::decay_t<TArg>>> ||
                                             std::is_union_v<std::remove_pointer_t<std::decay_t<TArg>>>);

template <typename... Ts>
concept AnyClassPointer = (IsClassPointer<Ts> || ...);

// A move that may throw makes std::vector relocate its elements by copying, under the event's lock
template <typename TArg>
concept HasThrowingMove = !std::is_nothrow_move_constructible_v<TArg>;

template <typename... Ts>
concept AnyThrowingMove = (HasThrowingMove<Ts> || ...);

// Diagnostic helper that reports first writable reference type with position and type name
template <size_t Index, typename TArg, typename... Rest>
consteval void locate_reference_arg()
{
   if constexpr (IsWritableReference<TArg>) {
      // This is the first writable reference argument; provide detailed explanation and solution
      static_assert(DependentFalse<TArg>,
                    "AsyncEvent supports no reference argument types but const T&.\n"
                    "====================================================================\n"
                    "See 'locate_reference_arg<idx, type>' in the error messages below:\n"
                    "  idx  = index of first rejected reference argument in argument list,\n"
                    "  type = type of first rejected reference argument.\n"
                    "---------------------------------------------------------------\n"
                    "REASON: Each handler receives a copy of the arguments, made when\n"
                    "        the event is emitted. Through a non-const or rvalue\n"
                    "        reference, it could change only that copy.\n"
                    "---------------------------------------------------------------\n"
                    "SOLUTION: Use a value type or const T&.\n"
                    "          For shared ownership, use std::shared_ptr.\n"
                    "====================================================================");
   }
   else if constexpr (sizeof...(Rest) > 0) {
      // continue with checking the next argument
      locate_reference_arg<Index + 1, Rest...>();
   }
}

// Diagnostic helper that reports the first pointer to a class type with position and type name
template <size_t Index, typename TArg, typename... Rest>
consteval void locate_class_pointer_arg()
{
   if constexpr (IsClassPointer<TArg>) {
      static_assert(DependentFalse<TArg>,
                    "AsyncEvent rejects a pointer to a class, struct or union.\n"
                    "====================================================================\n"
                    "See 'locate_class_pointer_arg<idx, type>' in the error messages below:\n"
                    "  idx  = index of first rejected pointer argument in argument list,\n"
                    "  type = type of first rejected pointer argument.\n"
                    "---------------------------------------------------------------\n"
                    "REASON: The emission copies the pointer, not the object. The\n"
                    "        object may be gone when the handler runs.\n"
                    "---------------------------------------------------------------\n"
                    "SOLUTION: Pass a value or a std::shared_ptr. If the object\n"
                    "          outlives every handler, pass std::ref(object).\n"
                    "====================================================================");
   }
   else if constexpr (sizeof...(Rest) > 0) {
      locate_class_pointer_arg<Index + 1, Rest...>();
   }
}

// Diagnostic helper that reports the first argument type whose move constructor may throw
template <size_t Index, typename TArg, typename... Rest>
consteval void locate_throwing_move_arg()
{
   if constexpr (HasThrowingMove<TArg>) {
      static_assert(DependentFalse<TArg>,
                    "AsyncEvent requires argument types whose move constructor is noexcept.\n"
                    "====================================================================\n"
                    "See 'locate_throwing_move_arg<idx, type>' in the error messages below:\n"
                    "  idx  = index of first rejected argument in argument list,\n"
                    "  type = type of first rejected argument.\n"
                    "---------------------------------------------------------------\n"
                    "REASON: The arguments are moved into each handler's queue under\n"
                    "        the event's lock. If the move may throw, the queue copies\n"
                    "        them instead, and a copy constructor must not run there.\n"
                    "---------------------------------------------------------------\n"
                    "SOLUTION: Declare the move constructor noexcept. If you cannot\n"
                    "          change the type, pass a std::shared_ptr<const T>.\n"
                    "====================================================================");
   }
   else if constexpr (sizeof...(Rest) > 0) {
      locate_throwing_move_arg<Index + 1, Rest...>();
   }
}

// -----------------------------------------------------------------------------
// Connections
// -----------------------------------------------------------------------------
template <typename Signature>
class AsyncConnection;

ROSE_EVENTS_DISABLE_WARNING_PUSH
ROSE_EVENTS_DISABLE_WARNING_PADDING   // AsyncConnection aligns groups of members with cache lines

/// One subscription to an AsyncEvent. Queues its emissions and runs them on the executor
/// in the order they were queued, one at a time; skips them once disconnected or once the tracked
/// receiver is gone.
template <typename... Args>
class AsyncConnection<void(Args...)> final : public Connection<void(Args...)>
{
public:
   /// One queued emission: its own copy of the arguments
   using Arguments = std::tuple<std::decay_t<Args>...>;

   /// receiver: the object a tracked handler calls, which each call keeps alive; none for another handler
   AsyncConnection(Connection<void(Args...)>::HandlerType handler,
                   std::optional<std::weak_ptr<const void>> receiver,
                   std::shared_ptr<const Executor> executor, const std::source_location& subscribedAt)
      : Connection<void(Args...)>(std::move(handler), subscribedAt), myReceiver(std::move(receiver)),
        myExecutor(std::move(executor)), myOnSharedPool(myExecutor == defaultExecutor())
   {}
   ~AsyncConnection() override = default;

   // Rule of 6 - not copyable or movable (see ConnectionBase)
   AsyncConnection(const AsyncConnection&) = delete;
   AsyncConnection& operator=(const AsyncConnection&) = delete;
   AsyncConnection(AsyncConnection&&) noexcept = delete;
   AsyncConnection& operator=(AsyncConnection&&) noexcept = delete;

   /// When this call completes, the handler is neither running nor will it be called again, queued
   /// emissions included (when called from within the handler, its current call completes).
   // Marked first: a queued call skips the handler, so the drain frees the mutex between calls at once.
   // The lock then waits for the call in progress, which holds the mutex until it returns.
   // A failed lock leaves no safe way out: noexcept terminates
   void disconnect() noexcept override
   {
      this->markDisconnected();
      if (!myHandlerMutex.try_lock()) {
         pollUntil([this]() noexcept { return myHandlerMutex.try_lock(); }, this->subscribedAt());
      }
      myHandlerMutex.unlock();
   }

   /// Queues one emission of args; unless a task is already posted, a new one becomes due (see postIfDue).
   /// It does not post here: it runs under the event's lock, and a post may take microseconds, which
   /// would delay further enqueues.
   template <typename... Values>
   void enqueue(Values&&... args)
   {
      std::lock_guard lock(myQueueMutex);
      myPending.emplace_back(std::forward<Values>(args)...);
      if (!std::exchange(myScheduled, true)) {
         countNewTask();
         myPostDue.store(true, std::memory_order_release);
      }
   }

   /// Posts the task that enqueue() made due, if no other emitter has posted it yet.
   /// Called without the event's lock: a post may wake a thread, which takes microseconds.
   static void postIfDue(const std::shared_ptr<AsyncConnection>& self) noexcept
   {
      if (self->myPostDue.load(std::memory_order_relaxed) &&
          self->myPostDue.exchange(false, std::memory_order_acquire)) {
         schedule(self);
      }
   }

   /// Tells the exception hook which handlers miss an emission because copying its arguments failed.
   /// subscribedAt is empty if recording it failed; numFailed is always right.
   static void reportFailedCopies(const size_t numFailed,
                                  const std::vector<std::source_location>& subscribedAt) noexcept
   {
      try {
         std::string message =
            std::format("copying the arguments of an emission failed; {} handler(s) miss it:", numFailed);

         for (const auto& location : subscribedAt) {
            std::format_to(std::back_inserter(message), "\n  {}", sayLocation(location));
         }
         throw std::runtime_error(message);
      }
      catch (...) {
         reportException(std::current_exception());
      }
   }

private:
   /// Held by each copy of a posted task; answers "can any copy of this task still run?".
   /// If the last copy is destroyed before the task started, the executor dropped it: the queued
   /// emissions are lost, and the next emission posts again. Without it, an executor that
   /// - drops a task without throwing would stop the handler forever, while its queue grows without bound;
   /// - throws, yet keeps the task, would let a second task run the handler concurrently with itself.
   class TaskGuard
   {
   public:
      // Takes over the count of countNewTask()
      explicit TaskGuard(const std::shared_ptr<AsyncConnection>& connection) noexcept
         : myConnection(connection)
      {}

      TaskGuard(const TaskGuard& rhs) noexcept : myConnection(rhs.myConnection)
      {
         if (myConnection) {
            // The executor copied the task
            myConnection->myTaskCopies.fetch_add(1, std::memory_order_relaxed);
         }
      }

      // Moving leaves rhs with myConnection empty, so the destructor will do nothing
      TaskGuard(TaskGuard&& rhs) noexcept = default;

      ~TaskGuard()
      {
         if (myConnection) {
            myConnection->releaseTaskCopy();
         }
      }

      // Rule of 6 - not assignable: each guard stands for one copy of the task
      TaskGuard& operator=(const TaskGuard&) = delete;
      TaskGuard& operator=(TaskGuard&&) noexcept = delete;

      [[nodiscard]] const std::shared_ptr<AsyncConnection>& connection() const noexcept
      {
         return myConnection;
      }

   private:
      std::shared_ptr<AsyncConnection> myConnection;
   };

   // Expects myQueueMutex to be held. Counting under the lock keeps the last copy of an earlier
   // task from taking the new one for dropped.
   void countNewTask() noexcept
   {
      myTaskStarted.store(false, std::memory_order_relaxed);
      myTaskCopies.fetch_add(1, std::memory_order_relaxed);
   }

   void releaseTaskCopy() noexcept
   {
      // Only the last copy of a task that never started takes the lock
      if (myTaskCopies.fetch_sub(1, std::memory_order_acq_rel) != 1 ||
          myTaskStarted.load(std::memory_order_acquire)) {
         return;
      }
      std::vector<Arguments> lost;   // Destroyed outside the lock
      {
         std::lock_guard lock(myQueueMutex);
         // A newer task counted meanwhile handles its own drop; once it has, nothing is scheduled
         if (myTaskCopies.load(std::memory_order_relaxed) != 0 ||
             myTaskStarted.load(std::memory_order_relaxed) || !myScheduled) {
            return;
         }
         // Discard myPending, so the queue stays bounded in case the executor keeps refusing
         lost.swap(myPending);
         myScheduled = false;
      }
      reportLoss(lost.size());
   }

   void reportLoss(const size_t numLost) const noexcept
   {
      try {
         throw std::runtime_error(std::format("the executor did not run a task we posted to it; "
                                              "{} emission(s) lost for the handler subscribed at {}",
                                              numLost, sayLocation(this->subscribedAt())));
      }
      catch (...) {
         reportException(std::current_exception());
      }
   }

   static void schedule(const std::shared_ptr<AsyncConnection>& self) noexcept
   {
      try {
         // The task holds the connection, which keeps the executor alive while the task may already run
         auto task = [guard = TaskGuard(self)] { drain(guard.connection()); };
         if (self->myOnSharedPool) {
            postToThreadPool(std::move(task), *self);
         }
         else {
            (*self->myExecutor)(std::move(task));
         }
      }
      catch (...) {
         // The TaskGuard reports lost emissions, so we report the exception here only.
         // Not rethrown: in an emission, the remaining handlers would miss it; in drain(), which runs
         // as a task, the exception would escape to the executor (which may terminate the process)
         self->reportCurrentException("rejected task");
      }
   }

   // Runs what is queued; if more arrived meanwhile, posts a new task instead of looping, so other
   // tasks get the thread in between
   static void drain(const std::shared_ptr<AsyncConnection>& self)
   {
      {
         std::lock_guard lock(self->myQueueMutex);
         self->myTaskStarted.store(true, std::memory_order_relaxed);
         // Swapping back and forth keeps both buffers' capacity
         self->myRunning.swap(self->myPending);
      }

      for (auto& args : self->myRunning) {
         self->callHandler(args);
      }
      self->myRunning.clear();

      {
         std::lock_guard lock(self->myQueueMutex);
         if (self->myPending.empty()) {
            self->myScheduled = false;
            return;
         }
         self->countNewTask();
      }
      schedule(self);
   }

   /// The handler lock if the subscription is connected, else an unlocked one; the caller holds it
   /// across the call of the handler.
   [[nodiscard]] std::unique_lock<std::recursive_mutex> lockIfConnected() const
   {
      std::unique_lock lock(myHandlerMutex);
      if (!this->connected()) {
         lock.unlock();
      }
      return lock;
   }

   void callHandler(Arguments& args) const noexcept
   {
      // Declared before the scope and the lock, so released after them: if it is the last owner, the
      // receiver's destructor resets its subscriptions as outside any handler, and waits for their calls.
      // ReSharper disable once CppJoinDeclarationAndAssignment - keep receiver alive until EmissionScope ended
      std::shared_ptr<const void> receiver;
      try {
         // A reset() from within the handler must not wait for synchronous emissions elsewhere
         const EmissionScope scope;
         if (const auto lock = lockIfConnected()) {
            if (myReceiver) {
               receiver = myReceiver->lock();
               if (!receiver) {
                  return;   // The tracked object is gone
               }
            }
            // Each queued emission owns its arguments, so the handler may take them over
            std::apply([this](auto&... arg) { this->handler()(true, arg...); }, args);
         }
      }
      catch (...) {
         // Escaping the task would terminate the process
         this->reportCurrentException("exception");
      }
   }

   // Members in three groups, by the thread that writes them. The emitter and the drain run on different
   // threads, so a group they do not share starts a cache line of its own; otherwise each write would take
   // the line from the other thread. Read-mostly members need no line of their own: they come first.
   const std::optional<std::weak_ptr<const void>> myReceiver;
   const std::shared_ptr<const Executor> myExecutor;
   const bool myOnSharedPool;   // The default executor: posted directly, so the pool can name the handler

   // Written by every emission, and by the drain once per batch
   alignas(Internal::CacheLineSize) std::mutex myQueueMutex;
   std::vector<Arguments> myPending;      // Guarded by myQueueMutex
   bool myScheduled { false };            // Guarded by myQueueMutex; a drain is posted or running
   std::atomic<int> myTaskCopies { 0 };   // Copies of the posted tasks alive, running ones included
   std::atomic<bool> myTaskStarted {
      false
   };   // The task posted last has started; written under myQueueMutex
   std::atomic<bool> myPostDue { false };   // enqueue() counted a new task, which no emitter has posted yet

   // Written by the drain for every handler call; of the drain, at most one is posted or running.
   // Held across each call of the handler, so unsubscribing can wait for it; recursive, so the handler
   // may disconnect itself
   alignas(Internal::CacheLineSize) mutable std::recursive_mutex myHandlerMutex;
   std::vector<Arguments> myRunning;
};

ROSE_EVENTS_DISABLE_WARNING_POP
}   // namespace Internal

/// A thread-safe event whose handlers run later, each on the executor of its subscription.
///
/// Use it when the emitter must neither wait for its handlers nor run them on its own thread.
/// Emitting queues a copy of the arguments for each handler and returns; by default, the handlers
/// run on the shared thread pool.
///
/// @code
/// rose_events::AsyncEvent<void(int)> changed;
/// rose_events::Subscription subs = changed.subscribe([](int value) { std::cout << value << '\n'; });
/// changed(42);   // returns at once; a pool thread prints 42
/// @endcode
///
/// - The `Subscription` keeps the handler subscribed. Its `reset()` or destructor waits for a running
///   call and drops the queued ones; afterward, the handler is never called again.
/// - Each handler receives the emissions one at a time, all handlers in the same order. Different
///   handlers may run at the same time.
/// - Queued emissions still arrive after the emitter, or the event itself, is gone.
/// - For a member function, subscribe the object: `subscribe(this, &Receiver::onChanged)`, or
///   `subscribe(ptr, ...)` with a `shared_ptr` or `weak_ptr`. Each call then keeps the object alive,
///   and calls stop once it is gone. A lambda that captures the receiver gets neither.
/// - Arguments are copied: pass values, `const T&` or `std::shared_ptr`. The compiler rejects what
///   cannot be copied safely: pointers to classes, non-const and rvalue references, and types whose
///   move may throw. Any other pointer copies only the address; its data must outlive every queued
///   call.
/// - Handlers return `void`; an exception goes to the exception hook (see `setExceptionHook()`).
///
/// @tparam Signature The handlers' signature, `void(Args...)`.
template <class Signature>
class AsyncEvent
{
   static_assert(Internal::DependentFalse<Signature>,
                 "AsyncEvent takes a signature that returns void, e.g. AsyncEvent<void(int)>; "
                 "use a Delegate for a handler that returns a value");
};

/// An `AsyncEvent` whose handlers have the signature `void(Args...)`.
///
/// Use it when the emitter must neither wait for its handlers nor run them on its own thread.
///
/// @tparam Args The handlers' parameter types.
template <typename... Args>
class AsyncEvent<void(Args...)>
{
   // Compile-time check for reference types with detailed diagnostic;
   // a class-scope static_assert is evaluated whenever the class is instantiated
   static_assert([] {
      if constexpr (Internal::AnyWritableReference<Args...>) {
         Internal::locate_reference_arg<0, Args...>();
      }
      return true;
   }());

   // Checked on the decayed types: a const T& argument is copied as a T
   static_assert([] {
      if constexpr (Internal::AnyMoveOnly<std::decay_t<Args>...>) {
         Internal::locate_move_only_arg<0, std::decay_t<Args>...>();
      }
      return true;
   }());

   // Other pointers, e.g. const char*, are accepted: the caller must keep their target alive
   static_assert([] {
      if constexpr (Internal::AnyClassPointer<Args...>) {
         Internal::locate_class_pointer_arg<0, Args...>();
      }
      return true;
   }());

   static_assert([] {
      if constexpr (Internal::AnyThrowingMove<std::decay_t<Args>...>) {
         Internal::locate_throwing_move_arg<0, std::decay_t<Args>...>();
      }
      return true;
   }());

   using AsyncConnection = Internal::AsyncConnection<void(Args...)>;

   // By-value arguments: the last handler's copy is made by moving them
   static constexpr bool MovedWithoutCopy = (!std::is_reference_v<Args> && ...);

   // Copying them runs no application code, so it may happen under the list's lock
   static constexpr bool TriviallyCopied = (std::is_trivially_copyable_v<std::decay_t<Args>> && ...);

public:
   /// Has no handlers.
   AsyncEvent() = default;
   ~AsyncEvent() = default;

   /// Takes over the subscriptions of the moved-from event, which has no handlers afterward and may
   /// be used again.
   AsyncEvent(AsyncEvent&&) noexcept = default;

   /// Replaces the subscriptions with those of the moved-from event, which has no handlers afterward
   /// and may be used again.
   ///
   /// @return `*this`.
   AsyncEvent& operator=(AsyncEvent&&) noexcept = default;

   // Prevent copying events
   AsyncEvent(const AsyncEvent&) = delete;
   AsyncEvent& operator=(const AsyncEvent&) = delete;

   /// Subscribes a function, lambda or function object; each call is a subscription of its own.
   ///
   /// The handler runs on the shared thread pool (see `setThreadPoolMaxThreads()`).
   ///
   /// @param fct The handler.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error for a null function or an empty function object.
   template <Internal::PlainCallable TCallable>
   Subscription subscribe(TCallable&& fct,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return connect(Internal::makeHandler(std::forward<TCallable>(fct)), Internal::defaultExecutor(),
                     subscribedAt);
   }

   /// Subscribes a function, lambda or function object that runs on `executor`; each call is a
   /// subscription of its own.
   ///
   /// @param fct The handler.
   /// @param executor Where the handler runs.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error for a null function, an empty function object or an empty executor.
   template <Internal::PlainCallable TCallable>
   Subscription subscribe(TCallable&& fct, Executor executor,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return connect(Internal::makeHandler(std::forward<TCallable>(fct)), sharedExecutor(std::move(executor)),
                     subscribedAt);
   }

   /// Subscribes `fct` tracking `obj`; each call is a subscription of its own.
   ///
   /// Each call keeps the object alive; once it is destroyed, the call is skipped. The handler runs on
   /// the shared thread pool.
   ///
   /// @param obj A `shared_ptr`, a `weak_ptr`, or `this` of a class derived publicly from
   /// `std::enable_shared_from_this`.
   /// @param fct A member function of `obj`, or a lambda that takes the object as its first parameter;
   /// a const object takes a const member function only.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error if no `shared_ptr` owns `obj`, as in its constructor, or if `fct` is
   /// null.
   template <Internal::ObjectHandle TObject, class TFct>
   Subscription subscribe(TObject&& obj, TFct&& fct,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return connect(Internal::makeAsyncHandler(std::forward<TObject>(obj), std::forward<TFct>(fct)),
                     Internal::defaultExecutor(), subscribedAt);
   }

   /// Subscribes `fct` tracking `obj`, to run on `executor`; each call is a subscription of its own.
   ///
   /// Each call keeps the object alive; once it is destroyed, the call is skipped.
   ///
   /// @param obj A `shared_ptr`, a `weak_ptr`, or `this` of a class derived publicly from
   /// `std::enable_shared_from_this`.
   /// @param fct A member function of `obj`, or a lambda that takes the object as its first parameter;
   /// a const object takes a const member function only.
   /// @param executor Where the handler runs.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error if no `shared_ptr` owns `obj`, as in its constructor, or if `fct` is
   /// null or `executor` is empty.
   template <Internal::ObjectHandle TObject, class TFct>
   Subscription subscribe(TObject&& obj, TFct&& fct, Executor executor,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return connect(Internal::makeAsyncHandler(std::forward<TObject>(obj), std::forward<TFct>(fct)),
                     sharedExecutor(std::move(executor)), subscribedAt);
   }

   /// Subscribes the overload of an overloaded function that fits this event.
   ///
   /// An overload fits if it returns `void`, and takes the event's parameter types, or takes each
   /// trivially copyable type by value and any other as `const T&`. The handler runs on the shared
   /// thread pool.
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

   /// Subscribes the overload of an overloaded function that fits this event, to run on `executor`.
   ///
   /// @param fct The overloaded name, passed as it is.
   /// @param executor Where the handler runs.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error if `executor` is empty.
   template <class TFct = Internal::FittingFunctionOf<void(Args...)>>
      requires Internal::OverloadedFunction<TFct, void(Args...)>
   Subscription subscribe(TFct fct, Executor executor,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return std::visit([&](auto overload) { return subscribe(overload, std::move(executor), subscribedAt); },
                        fct.overload);
   }

   /// Subscribes the overload of an overloaded member function of `obj` that fits this event, tracking
   /// `obj`.
   ///
   /// A const `obj` takes a const overload only. The handler runs on the shared thread pool.
   ///
   /// @param obj A `shared_ptr`, a `weak_ptr`, or `this` of a class derived publicly from
   /// `std::enable_shared_from_this`.
   /// @param fct The overloaded member function, passed as it is.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error if no `shared_ptr` owns `obj`, as in its constructor.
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

   /// Subscribes the overload of an overloaded member function of `obj` that fits this event, tracking
   /// `obj`, to run on `executor`.
   ///
   /// @param obj A `shared_ptr`, a `weak_ptr`, or `this` of a class derived publicly from
   /// `std::enable_shared_from_this`.
   /// @param fct The overloaded member function, passed as it is.
   /// @param executor Where the handler runs.
   /// @param subscribedAt Where the handler is subscribed; reports about it name this place.
   /// @return The Subscription that keeps the handler subscribed.
   /// @throws std::logic_error if no `shared_ptr` owns `obj`, as in its constructor, or if
   /// `executor` is empty.
   template <Internal::ObjectHandle TObject,
             class TFct = Internal::FittingMemberOf<Internal::ObjectClass<TObject>, void(Args...)>>
      requires Internal::OverloadedMember<TFct, TObject, void(Args...)>
   Subscription subscribe(TObject&& obj, TFct fct, Executor executor,
                          std::source_location subscribedAt = std::source_location::current())
   {
      return std::visit(
         [&](auto overload) {
            return subscribe(std::forward<TObject>(obj), overload, std::move(executor), subscribedAt);
         },
         fct.overload);
   }

   /// Emits the event: returns once a copy of the arguments is queued for every handler.
   ///
   /// All subscribed handlers are called, even if some throw an exception. Their exceptions go to the
   /// exception hook, and are otherwise ignored, so they do not affect the threads of the pool.
   /// If copying the arguments throws, only that handler misses the emission. The exception hook then
   /// gets one report per emission, naming where the handlers missing it were subscribed, and the
   /// emitter gets the last exception thrown.
   ///
   /// @param args The arguments; each handler receives its own.
   void operator()(Args... args) const
   {
      std::exception_ptr failure;
      size_t numFailed = 0;
      std::vector<std::source_location> failedAt;

      // Records that connection misses the emission; called from a catch block
      const auto recordFailure = [&failure, &numFailed, &failedAt](const auto& connection,
                                                                   const size_t numConnections) {
         ++numFailed;
         failure = std::current_exception();
         try {
            // Allocates only here, once: an emission without a failure must not pay for it
            failedAt.reserve(numConnections);
            failedAt.push_back(connection->subscribedAt());
         }
         catch (...) {
            // Memory is short; the report still gives the number of failures
            failedAt.clear();
         }
      };

      const auto enqueue = [&recordFailure]<class... Values>(
                              const auto& connection, const size_t numConnections, Values&&... values) {
         try {
            connection->enqueue(std::forward<Values>(values)...);
         }
         catch (...) {
            recordFailure(connection, numConnections);
         }
      };

      // Queued under the list's lock in one pass, without a second lock: trivially copyable arguments,
      // and by-value arguments to a single handler, which takes them by move.
      // A move constructor under the list's lock is accepted; a copy constructor is not.
      bool queued = false;
      const auto connections = myConnections.withLockedConnections([&]([[maybe_unused]] const auto& locked) {
         if constexpr (TriviallyCopied) {
            for (const auto& connection : locked) {
               enqueue(connection, locked.size(), args...);
            }
            queued = true;
         }
         else if constexpr (MovedWithoutCopy) {
            if (locked.size() == 1) {
               enqueue(locked.front(), 1, std::move(args)...);
               queued = true;
            }
         }
      });
      if (!connections || connections->empty()) {
         return;
      }

      if (!queued) {
         const size_t numConnections = connections->size();

         // Each handler's copy is made without the list's lock: a copy constructor may touch this event.
         // The last handler takes the arguments themselves. A single handler needs no vector.
         using Prepared = std::optional<typename AsyncConnection::Arguments>;
         Prepared single;
         std::vector<Prepared> several(numConnections > 1 ? numConnections : 0);

         const auto prepared = [&single, &several, numConnections](const size_t i) -> Prepared& {
            ROSE_EVENTS_SUPPRESS_WARNINGNR(26446)               // i < numConnections, the size of several
            return numConnections == 1 ? single : several[i];   // NOLINT(cppcoreguidelines-pro-bounds-*)
         };

         for (size_t i = 0; i < numConnections; ++i) {
            try {
               if (i + 1 < numConnections) {
                  prepared(i).emplace(args...);   // NOLINT(bugprone-use-after-move) - only forwarded last
               }
               else {
                  prepared(i).emplace(std::forward<Args>(args)...);   // NOLINT(bugprone-use-after-move)
               }
            }
            catch (...) {
               ROSE_EVENTS_SUPPRESS_WARNINGNR(26446)   // i < numConnections, the size of *connections
               recordFailure((*connections)[i],
                             numConnections);   // NOLINT(cppcoreguidelines-pro-bounds-*)
            }
         }

         // Queued under the list's lock, in one go: concurrent emissions reach every handler in
         // the same order
         (void)myConnections.withLockedConnections(
            [&connections, &prepared, &enqueue, numConnections](const auto&) {
               for (size_t i = 0; i < numConnections; ++i) {
                  if (auto& arguments = prepared(i)) {
                     // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-*)
                     enqueue((*connections)[i], numConnections, std::move(*arguments));
                  }
               }
            });
      }

      // Posted after the list's lock is released
      for (const auto& connection : *connections) {
         AsyncConnection::postIfDue(connection);
      }

      if (failure) [[unlikely]] {
         AsyncConnection::reportFailedCopies(numFailed, failedAt);
         std::rethrow_exception(failure);
      }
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
   static std::shared_ptr<const Executor> sharedExecutor(Executor executor)
   {
      if (!executor) [[unlikely]] {
         throw std::logic_error("AsyncEvent requires an executor, not an empty one");
      }
      return std::make_shared<const Executor>(std::move(executor));
   }

   template <Internal::HandlerKind Kind, class Signature, class TCallable>
   // NOLINTNEXTLINE(performance-unnecessary-value-param) - handler is moved from
   Subscription connect(Internal::Handler<Kind, Signature, TCallable> handler,
                        std::shared_ptr<const Executor> executor, const std::source_location& subscribedAt)
   {
      if constexpr (Internal::checkHandler<void(Args...), Signature, TCallable>()) {
         std::optional<std::weak_ptr<const void>> receiver;
         if constexpr (Kind == Internal::HandlerKind::Tracked) {
            receiver = std::move(handler.receiver);
         }
         return Subscription(myConnections.add(AsyncConnection::wrap(std::move(handler.callable)),
                                               std::move(receiver), std::move(executor), subscribedAt));
      }
      else {
         // Only compiled when checkHandler() has already failed;
         // the return keeps the discarded branch well-formed
         return Subscription {};
      }
   }

   Internal::ConnectionList<AsyncConnection> myConnections;
};
}   // namespace rose_events::inline ROSE_EVENTS_ABI_NAMESPACE
