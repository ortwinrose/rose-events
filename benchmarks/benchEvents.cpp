// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <benchmark/benchmark.h>
#include "rose-events/AsyncEvent.h"
#include "rose-events/Event.h"
#include "rose-events/detail/PlatformDefs.h"
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <Windows.h>
#  ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#    define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#  endif
#endif

using namespace rose_events;

namespace
{
struct Receiver
{
   void onEvent(int& value) { value += 1; }
   int onCall(int value) const { return value + 1; }
};

void onEventFree(int& value)
{
   value += 1;
}

// libstdc++ skips atomic reference counting until a process starts its first thread.
// Start one, so every benchmark measures what a multi-threaded program pays.
[[maybe_unused]] const bool theMultiThreaded = [] {
   std::thread([] {}).join();
   return true;
}();

// Range of the number of subscriptions an emitter holds
void subscriptionCounts(benchmark::Benchmark* bm)
{
   bm->Arg(1)->Arg(10)->Arg(100);
}

// ===========================================================================
// Baselines without the framework: a direct call, a call through std::function,
// and a task posted to a thread pool
// ===========================================================================
void bm_directCall(benchmark::State& state)
{
   Receiver receiver;
   int value = 0;
   for (auto _ : state) {
      receiver.onEvent(value);
      benchmark::DoNotOptimize(value);
   }
}
BENCHMARK(bm_directCall);

void bm_stdFunctionCall(benchmark::State& state)
{
   Receiver receiver;
   const std::function<void(int&)> fct = [&receiver](int& value) { receiver.onEvent(value); };
   benchmark::DoNotOptimize(&fct);

   int value = 0;
   for (auto _ : state) {
      fct(value);
   }
   benchmark::DoNotOptimize(value);
}
BENCHMARK(bm_stdFunctionCall);

// The framework's shared pool, which AsyncEvent uses by default
void bm_sharedPoolPost(benchmark::State& state)
{
   std::atomic<std::int64_t> calls { 0 };

   std::int64_t expected = 0;
   for (auto _ : state) {
      Internal::postToThreadPool([&calls] { calls.fetch_add(1, std::memory_order_release); });
      ++expected;
      while (calls.load(std::memory_order_acquire) < expected) {
         std::this_thread::yield();
      }
   }
}
BENCHMARK(bm_sharedPoolPost)->UseRealTime();

// ===========================================================================
// Subscribe and unsubscribe one handler while n others stay subscribed.
// numHandlers() drops the disconnected subscription, as the next emission would.
// ===========================================================================
void bm_subscribeUnsubscribe(benchmark::State& state)
{
   const auto n = static_cast<std::size_t>(state.range(0));
   Event<void(int&)> evt;
   std::vector<Receiver> receivers(n + 1);
   std::vector<Subscription> subs;
   for (std::size_t i = 0; i < n; ++i) {
      subs.push_back(evt.subscribe(&receivers[i], &Receiver::onEvent));
   }

   for (auto _ : state) {
      auto sub = evt.subscribe(&receivers[n], &Receiver::onEvent);
      sub.reset();
      benchmark::DoNotOptimize(evt.numHandlers());
   }
}
BENCHMARK(bm_subscribeUnsubscribe)->Apply(subscriptionCounts);

// ===========================================================================
// Subscribe and unsubscribe one handler while n threads emit the event without pause.
// Shows how long unsubscribing waits for the emissions in progress.
// ===========================================================================
void bm_subscribeUnsubscribeWhileEmitting(benchmark::State& state)
{
   const auto numEmitters = static_cast<std::size_t>(state.range(0));
   alignas(rose_events::Internal::CacheLineSize) Event<void(int&)> evt;
   Receiver permanent;
   Receiver changing;
   const auto sub = evt.subscribe(&permanent, &Receiver::onEvent);

   alignas(rose_events::Internal::CacheLineSize) std::atomic<bool> stop { false };
   std::vector<std::thread> emitters;
   for (std::size_t i = 0; i < numEmitters; ++i) {
      emitters.emplace_back([&evt, &stop]() {
         int value = 0;
         while (!stop.load(std::memory_order_relaxed)) {
            evt(value);
         }
         benchmark::DoNotOptimize(value);
      });
   }

   for (auto _ : state) {
      auto changingSub = evt.subscribe(&changing, &Receiver::onEvent);
      changingSub.reset();
   }
   stop = true;
   for (auto& emitter : emitters) {
      emitter.join();
   }
}
BENCHMARK(bm_subscribeUnsubscribeWhileEmitting)->Arg(1)->Arg(4)->UseRealTime();

// ===========================================================================
// Synchronous emission to n handlers, by handler type
// ===========================================================================
void bm_emitMember(benchmark::State& state)
{
   const auto n = static_cast<std::size_t>(state.range(0));
   Event<void(int&)> evt;
   std::vector<Receiver> receivers(n);
   std::vector<Subscription> subs;
   for (auto& receiver : receivers) {
      subs.push_back(evt.subscribe(&receiver, &Receiver::onEvent));
   }

   int value = 0;
   for (auto _ : state) {
      evt(value);
   }
   benchmark::DoNotOptimize(value);
}
BENCHMARK(bm_emitMember)->Apply(subscriptionCounts);

void bm_emitLambda(benchmark::State& state)
{
   const auto n = static_cast<std::size_t>(state.range(0));
   Event<void(int&)> evt;
   std::vector<Subscription> subs;
   for (std::size_t i = 0; i < n; ++i) {
      subs.push_back(evt.subscribe([i](int& value) { value += static_cast<int>(i); }));
   }

   int value = 0;
   for (auto _ : state) {
      evt(value);
   }
   benchmark::DoNotOptimize(value);
}
BENCHMARK(bm_emitLambda)->Apply(subscriptionCounts);

void bm_emitFree(benchmark::State& state)
{
   Event<void(int&)> evt;
   const auto sub = evt.subscribe(&onEventFree);

   int value = 0;
   for (auto _ : state) {
      evt(value);
   }
   benchmark::DoNotOptimize(value);
}
BENCHMARK(bm_emitFree);

// ===========================================================================
// Synchronous emission of a string to n handlers, by the handlers' parameter type.
// A by-value handler gets a copy, the last one the emitted string; a const& handler reads it.
// Too long for the small-string buffer: each copy allocates.
// ===========================================================================
template <typename Param>
void emitString(benchmark::State& state)
{
   const auto n = static_cast<std::size_t>(state.range(0));
   Event<void(std::string)> evt;
   std::size_t length = 0;
   std::vector<Subscription> subs;
   for (std::size_t i = 0; i < n; ++i) {
      subs.push_back(evt.subscribe([&length](Param text) { length += text.size(); }));
   }

   const std::string text(64, 'x');
   for (auto _ : state) {
      evt(text);   // copies text into the emission's argument, for either parameter type
   }
   benchmark::DoNotOptimize(length);
}

void bm_emitStringByValue(benchmark::State& state)
{
   emitString<std::string>(state);
}
BENCHMARK(bm_emitStringByValue)->Apply(subscriptionCounts);

void bm_emitStringConstRef(benchmark::State& state)
{
   emitString<const std::string&>(state);
}
BENCHMARK(bm_emitStringConstRef)->Apply(subscriptionCounts);

// ===========================================================================
// Delegate call, one member handler
// ===========================================================================
void bm_delegateCall(benchmark::State& state)
{
   Delegate<int(int)> delegate;
   Receiver receiver;
   const auto sub = delegate.subscribe(&receiver, &Receiver::onCall);

   int value = 0;
   for (auto _ : state) {
      value = delegate(value);
   }
   benchmark::DoNotOptimize(value);
}
BENCHMARK(bm_delegateCall);

// ===========================================================================
// Asynchronous emission to n handlers, until the last handler has run.
// In the asynchronous benchmarks, the event and the counter get cache lines
// of their own: otherwise, the size of the event decides whether the handlers'
// increments slow down the emitter.
// ===========================================================================
void bm_asyncEmit(benchmark::State& state)
{
   const auto n = static_cast<std::size_t>(state.range(0));
   alignas(rose_events::Internal::CacheLineSize) AsyncEvent<void(int)> evt;

   // ensure it is on its own cache line, so the handlers' increments don't slow down the emitter
   alignas(rose_events::Internal::CacheLineSize) std::atomic<std::int64_t> calls { 0 };

   std::vector<Subscription> subs;
   for (std::size_t i = 0; i < n; ++i) {
      subs.push_back(evt.subscribe([&calls](int) { calls.fetch_add(1, std::memory_order_release); }));
   }

   std::int64_t expected = 0;
   for (auto _ : state) {
      evt(1);
      expected += static_cast<std::int64_t>(n);
      while (calls.load(std::memory_order_acquire) < expected) {
         std::this_thread::yield();
      }
   }
}
BENCHMARK(bm_asyncEmit)->Arg(1)->Arg(10)->UseRealTime();

// ===========================================================================
// Asynchronous emission to n handlers, each working for 100 us, until the last has run.
// Shows how the handlers of one emission share the pool's threads.
// ===========================================================================
void workFor(const std::chrono::microseconds duration)
{
   const auto end = std::chrono::steady_clock::now() + duration;
   while (std::chrono::steady_clock::now() < end) {}
}

void bm_asyncEmitWork(benchmark::State& state)
{
   const auto n = static_cast<std::size_t>(state.range(0));
   alignas(rose_events::Internal::CacheLineSize) AsyncEvent<void(int)> evt;
   alignas(rose_events::Internal::CacheLineSize) std::atomic<std::int64_t> calls { 0 };
   std::vector<Subscription> subs;
   for (std::size_t i = 0; i < n; ++i) {
      subs.push_back(evt.subscribe([&calls](int) {
         workFor(std::chrono::microseconds(100));
         calls.fetch_add(1, std::memory_order_release);
      }));
   }

   std::int64_t expected = 0;
   for (auto _ : state) {
      evt(1);
      expected += static_cast<std::int64_t>(n);
      while (calls.load(std::memory_order_acquire) < expected) {
         std::this_thread::yield();
      }
   }
}
BENCHMARK(bm_asyncEmitWork)->Arg(1)->Arg(4)->Arg(10)->UseRealTime();

// ===========================================================================
// A pause of a few hundred microseconds in which the calling thread sleeps.
// On Windows, std::this_thread::sleep_for rounds up to the timer tick of about 15.6 ms,
// which stretched bm_asyncEmitterTime to more than an hour per run. A high-resolution
// waitable timer (Windows 10 1803 and later) sleeps about 0.5 ms for a 200 us request;
// where it is unavailable, the pause falls back to sleep_for.
// ===========================================================================
class ShortPause
{
public:
   ShortPause() = default;
   // Rule of 6 - Copy deleted: the pause owns its timer handle
   ShortPause(const ShortPause&) = delete;
   ShortPause& operator=(const ShortPause&) = delete;
   ShortPause(ShortPause&&) noexcept = default;
   ShortPause& operator=(ShortPause&&) noexcept = default;
   ~ShortPause() = default;

   void operator()(const std::chrono::microseconds duration) const
   {
#ifdef _WIN32
      if (m_timer) {
         LARGE_INTEGER due {};
         due.QuadPart = -static_cast<LONGLONG>(duration.count()) * 10;   // relative, in units of 100 ns
         if (::SetWaitableTimer(m_timer.get(), &due, 0, nullptr, nullptr, FALSE) != 0) {
            ::WaitForSingleObject(m_timer.get(), INFINITE);
            return;
         }
      }
#endif
      std::this_thread::sleep_for(duration);
   }

private:
#ifdef _WIN32
   std::unique_ptr<void, decltype(&::CloseHandle)> m_timer {
      ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS),
      &::CloseHandle
   };
#endif
};

// ===========================================================================
// The emitter's own time for an emission to n idle handlers: the call of the event only.
// The pause lets the pool's threads go back to sleep.
// ===========================================================================
void bm_asyncEmitterTime(benchmark::State& state)
{
   const ShortPause pause;
   const auto n = static_cast<std::size_t>(state.range(0));
   alignas(rose_events::Internal::CacheLineSize) AsyncEvent<void(int)> evt;
   alignas(rose_events::Internal::CacheLineSize) std::atomic<std::int64_t> calls { 0 };
   std::vector<Subscription> subs;
   for (std::size_t i = 0; i < n; ++i) {
      subs.push_back(evt.subscribe([&calls](int) { calls.fetch_add(1, std::memory_order_release); }));
   }

   std::int64_t expected = 0;
   for (auto _ : state) {
      const auto start = std::chrono::steady_clock::now();
      evt(1);
      const auto elapsed = std::chrono::steady_clock::now() - start;
      state.SetIterationTime(std::chrono::duration<double>(elapsed).count());

      expected += static_cast<std::int64_t>(n);
      while (calls.load(std::memory_order_acquire) < expected) {
         std::this_thread::yield();
      }
      pause(std::chrono::microseconds(200));
   }
}
// Fixed iterations: calibrating on the short manual time would run for minutes because of the pause
BENCHMARK(bm_asyncEmitterTime)->Arg(1)->Arg(10)->Iterations(5000)->UseManualTime();

// ===========================================================================
// Sustained emissions to n handlers, without waiting between them: the time per emission,
// until the last handler has run. Queues batch the emissions under this load.
// ===========================================================================
template <typename Arg>
void asyncThroughput(benchmark::State& state, const Arg& value)
{
   constexpr std::int64_t batch = 1000;
   const std::int64_t n = state.range(0);
   alignas(rose_events::Internal::CacheLineSize) AsyncEvent<void(Arg)> evt;
   alignas(rose_events::Internal::CacheLineSize) std::atomic<std::int64_t> calls { 0 };
   std::vector<Subscription> subs;
   for (std::int64_t i = 0; i < n; ++i) {
      subs.push_back(evt.subscribe([&calls](Arg) { calls.fetch_add(1, std::memory_order_release); }));
   }

   std::int64_t expected = 0;
   for (auto _ : state) {
      for (std::int64_t i = 0; i < batch; ++i) {
         evt(value);
      }
      expected += batch * n;
      while (calls.load(std::memory_order_acquire) < expected) {
         std::this_thread::yield();
      }
   }
   state.counters["perEmission"] =
      benchmark::Counter(static_cast<double>(state.iterations()) * static_cast<double>(batch),
                         benchmark::Counter::kIsRate | benchmark::Counter::kInvert);
}

void bm_asyncThroughput(benchmark::State& state)
{
   asyncThroughput(state, 1);
}
BENCHMARK(bm_asyncThroughput)->Arg(1)->Arg(10)->UseRealTime();

// A string has a copy constructor, so each handler's copy is made outside the list's lock.
// Short enough for the small-string buffer: the copies do not allocate.
void bm_asyncThroughputString(benchmark::State& state)
{
   asyncThroughput(state, std::string("emission"));
}
BENCHMARK(bm_asyncThroughputString)->Arg(1)->Arg(10)->UseRealTime();

// ===========================================================================
// Several threads emit one event whose single handler takes about 1 us.
// Shows whether deliveries to one handler overlap.
// ===========================================================================
struct SlowReceiver
{
   void onEvent(int& value)
   {
      const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(1);
      while (std::chrono::steady_clock::now() < end) {
         ++value;
      }
   }
};

Event<void(int&)>& contendedEvent()
{
   static SlowReceiver receiver;
   static Event<void(int&)> evt;
   static const Subscription sub = evt.subscribe(&receiver, &SlowReceiver::onEvent);
   return evt;
}

void bm_emitContended(benchmark::State& state)
{
   auto& evt = contendedEvent();
   int value = 0;
   for (auto _ : state) {
      evt(value);
   }
   benchmark::DoNotOptimize(value);
}
BENCHMARK(bm_emitContended)->ThreadRange(1, 4)->UseRealTime();

// ===========================================================================
// Several threads emit one event whose single handler is trivial.
// Shows what the threads cost each other through the event's shared state.
// ===========================================================================
Event<void(int&)>& trivialContendedEvent()
{
   static Receiver receiver;
   static Event<void(int&)> evt;
   static const Subscription sub = evt.subscribe(&receiver, &Receiver::onEvent);
   return evt;
}

void bm_emitContendedTrivial(benchmark::State& state)
{
   auto& evt = trivialContendedEvent();
   int value = 0;
   for (auto _ : state) {
      evt(value);
   }
   benchmark::DoNotOptimize(value);
}
BENCHMARK(bm_emitContendedTrivial)->ThreadRange(1, 4)->UseRealTime();
}   // namespace
