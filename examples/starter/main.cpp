// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// A thermometer measures on its own thread. Displays come and go meanwhile.
#include <atomic>
#include <chrono>
#include <format>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <rose-events/Event.h>

using namespace std::chrono_literals;
using rose_events::Event;
using rose_events::Subscription;

namespace {
// Emits an event for each temperature it measures
class Thermometer {
public:
   Event<void(double)> tempChanged;

   Thermometer() {
      myThread = std::thread([this] { measure(); });
   }

   // Stays put: its thread uses this object
   Thermometer(const Thermometer&) = delete;
   Thermometer& operator= (const Thermometer&) = delete;
   Thermometer(Thermometer&&) = delete;
   Thermometer& operator= (Thermometer&&) = delete;

   ~Thermometer() {
      myStop = true;
      myThread.join();
   }

private:
   void measure() const {
      for (double celsius = 18.0; !myStop; celsius += 0.5) {
         tempChanged(celsius);   // calls every subscribed handler
         std::this_thread::sleep_for(100ms);
      }
   }

   std::atomic<bool> myStop { false };
   std::thread myThread;
};

// Shows each temperature for as long as it exists
class Display final {
public:
   Display(std::string name, Thermometer& thermometer) : myName(std::move(name)) {
      mySubs = thermometer.tempChanged.subscribe(this, &Display::show);
   }

   // Stays put: its handler is bound to this object
   Display(const Display&) = delete;
   Display& operator= (const Display&) = delete;
   Display(Display&&) = delete;
   Display& operator= (Display&&) = delete;
   ~Display() = default;

private:
   void show(double celsius) {   // runs on the thread of the thermometer
      std::cout << std::format("{}: {:.1f} degrees\n", myName, celsius);
   }

   std::string myName;
   Subscription mySubs;   // last member, so it unsubscribes first
};
}   // namespace

int main() {
   Thermometer thermometer;
   const Display kitchen("Kitchen", thermometer);
   std::this_thread::sleep_for(250ms);

   {
      const Display bedroom("Bedroom", thermometer);
      std::this_thread::sleep_for(300ms);
   }   // destroyed while the thermometer measures: no lock, no shared_ptr

   std::this_thread::sleep_for(250ms);

   // Try it yourself: subscribe a lambda that warns above 20 degrees
}
