// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// The tutorial's part on threads: docs/tutorial.md shows the sections between the markers.

// --8<-- [start:decl]
#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>
#include <rose-events/Event.h>

using rose_events::Event;
using rose_events::Subscription;
// --8<-- [end:decl]

// --8<-- [start:emitter]
class Thermometer {
public:
   Event<void(double)> tempChanged;

   explicit Thermometer(double celsius) {
      myThread = std::thread([this, celsius] {
         while (!myStop) {
            tempChanged(celsius);   // measures without a pause
         }
      });
   }

   ~Thermometer() {
      myStop = true;
      myThread.join();
   }

private:
   std::atomic<bool> myStop { false };
   std::thread myThread;
};
// --8<-- [end:emitter]

// --8<-- [start:receiver]
class Display final {
public:
   Display() = default;

   // Stays put: its handler is bound to this object
   Display(const Display&) = delete;
   Display& operator= (const Display&) = delete;
   Display(Display&&) = delete;
   Display& operator= (Display&&) = delete;
   ~Display() = default;

   void watch(Thermometer& thermometer) {
      mySubs.reset();        // from here on, the old thermometer does not call
      myHighest = -273.15;   // so this needs no lock
      mySubs = thermometer.tempChanged.subscribe(this, &Display::show);
   }

   // Stops watching; returns the highest temperature of the last thermometer
   double stop() {
      mySubs.reset();
      return myHighest;
   }

private:
   void show(double celsius) {   // runs on the thread of the thermometer
      myHighest = std::max(myHighest, celsius);
   }

   double myHighest = -273.15;
   Subscription mySubs;   // last member, so it unsubscribes first
};
// --8<-- [end:receiver]

// --8<-- [start:room]
class Room final {
public:
   Room() { mySubs = myThermometer.tempChanged.subscribe(this, &Room::adjustHeating); }

private:
   void adjustHeating(double celsius) { myHeating = celsius < 20; }

   bool myHeating = false;
   Thermometer myThermometer { 21.5 };
   Subscription mySubs;   // last member, so it unsubscribes first
};
// --8<-- [end:room]

int main() {
   // --8<-- [start:switch]
   Thermometer indoors(21.5);
   Thermometer outdoors(-3);
   Display display;

   double highest = -273.15;
   for (int i = 0; i < 1000; ++i) {
      display.watch(indoors);
      // give it some time to receive measurements
      std::this_thread::sleep_for(std::chrono::microseconds(100));

      display.watch(outdoors);
      std::this_thread::sleep_for(std::chrono::microseconds(100));
      highest = std::max(highest, display.stop());
   }
   std::cout << "Highest outdoors: " << highest << '\n';
   // --8<-- [end:switch]

   // --8<-- [start:rooms]
   for (int i = 0; i < 1000; ++i) {
      Room room;
      std::this_thread::sleep_for(std::chrono::microseconds(100));
   }   // waits here if the thermometer is currently calling the room
   std::cout << "All rooms are gone\n";
   // --8<-- [end:rooms]
}
