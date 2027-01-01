// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// The tutorial's asynchronous part: docs/tutorial.md shows the sections between the markers.

// --8<-- [start:decl]
#include <atomic>
#include <chrono>
#include <iostream>
#include <latch>
#include <memory>
#include <thread>
#include <utility>
#include <vector>
#include <rose-events/AsyncEvent.h>

using rose_events::AsyncEvent;
using rose_events::Subscription;
// --8<-- [end:decl]

// --8<-- [start:emitter]
constexpr double Broken = -9999;

class Thermometer {
public:
   AsyncEvent<void(double)> tempChanged;

   Thermometer() {
      myThread = std::thread([this] { run(); });
   }

   ~Thermometer() {
      myStop = true;
      myThread.join();
   }

private:
   void run() {
      while (tempChanged.empty() && !myStop) {   // nobody has subscribed yet
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      for (double celsius = 20.5; !myStop; celsius += 0.5) {
         tempChanged(celsius < 22 ? celsius : Broken);   // breaks after three readings
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
   }

   std::atomic<bool> myStop { false };
   std::thread myThread;
};
// --8<-- [end:emitter]

// --8<-- [start:receiver]
class Recorder {
   using Passkey = rose_events::Passkey<Recorder>;

public:
   // Create an instance of Recorder, subscribed to its thermometer
   static std::shared_ptr<Recorder> create(std::unique_ptr<Thermometer> thermometer) {
      auto recorder = std::make_shared<Recorder>(Passkey {}, std::move(thermometer));
      recorder->mySubs =
         recorder->myThermometer->tempChanged.subscribe(recorder, &Recorder::record);
      return recorder;
   }

   // Callable only with a valid Passkey (i.e. from inside this class only - Passkey idiom)
   Recorder(Passkey, std::unique_ptr<Thermometer> thermometer)
      : myThermometer(std::move(thermometer)) {}

   // Waits until the thermometer has broken
   const std::vector<double>& readings() {
      myDone.wait();
      return myReadings;
   }

private:
   void record(double celsius) {   // runs on a thread of the pool, one call at a time
      if (celsius != Broken) {
         myReadings.push_back(celsius);
      }
      else if (myThermometer) {
         myThermometer.reset();   // deletes the thermometer and thus
                                  // joins the thread of the thermometer
         myDone.count_down();
      }
   }

   std::unique_ptr<Thermometer> myThermometer;
   std::vector<double> myReadings;
   std::latch myDone { 1 };
   Subscription mySubs;
};
// --8<-- [end:receiver]

int main() {
   // --8<-- [start:emit]
   auto recorder = Recorder::create(std::make_unique<Thermometer>());

   for (double celsius : recorder->readings()) {
      std::cout << "Recorded: " << celsius << '\n';
   }
   std::cout << "Broken thermometer removed\n";
   // --8<-- [end:emit]
}
