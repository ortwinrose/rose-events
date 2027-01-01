// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <thread>
#include <rose-events/Event.h>

using namespace std::chrono_literals;

class Counter final {
public:
   explicit Counter(rose_events::Event<void()>& tick) {
      mySubs = tick.subscribe(this, &Counter::onTick);
   }

   // Stays put: its handler is bound to this object
   Counter(const Counter&) = delete;
   Counter& operator= (const Counter&) = delete;
   Counter(Counter&&) = delete;
   Counter& operator= (Counter&&) = delete;
   ~Counter() = default;

private:
   void onTick() {
      std::this_thread::sleep_for(100us);   // a handler that takes a moment
      ++myTicks;                            // ... and then uses its object
   }

   int myTicks = 0;
   rose_events::Subscription mySubs;        // unsubscribes when this object is destroyed
};

int main() {
   rose_events::Event<void()> tick;
   std::atomic<bool> running { true };
   std::thread emitter([&] { while (running) { tick(); } });

   for (int i = 0; i < 1000; ++i) {
      auto counter = std::make_unique<Counter>(tick);
      std::this_thread::sleep_for(200us);
   }   // each Counter is deleted while the other thread is calling it

   running = false;
   emitter.join();
   std::cout << "1000 receivers deleted during emissions, none called afterwards\n";
}
