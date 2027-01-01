// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// The tutorial's synchronous part: docs/tutorial.md shows the sections between the markers.

// --8<-- [start:decl]
#include <iostream>
#include <rose-events/Event.h>

using rose_events::Delegate;
using rose_events::Event;
using rose_events::Subscription;
// --8<-- [end:decl]

// --8<-- [start:emitter]
class Thermometer {
public:
   Event<void(double)> tempChanged;

   void measure(double val) const { tempChanged(val); }
};
// --8<-- [end:emitter]

// --8<-- [start:receiver]
class Display final {
public:
   explicit Display(Thermometer& thermometer) {
      mySubs = thermometer.tempChanged.subscribe(this, &Display::show);
   }

   // Stays put: its handler is bound to this object
   Display(const Display&) = delete;
   Display& operator= (const Display&) = delete;
   Display(Display&&) = delete;
   Display& operator= (Display&&) = delete;
   ~Display() = default;

private:
   void show(double celsius) { std::cout << "Display: " << celsius << " degrees\n"; }

   Subscription mySubs;   // unsubscribes when the Display goes
};
// --8<-- [end:receiver]

int main() {
   // --8<-- [start:lambda]
   Thermometer thermometer;
   Subscription logger = thermometer.tempChanged.subscribe(
      [](double celsius) { std::cout << "Log: " << celsius << '\n'; });

   thermometer.measure(21.5);      // calls the lambda
   // --8<-- [end:lambda]

   // --8<-- [start:lifetime]
   {
      Display display(thermometer);
      thermometer.measure(22.0);   // calls the lambda, then Display::show
   }                               // display unsubscribes here

   thermometer.measure(22.5);      // calls the lambda only
   logger.reset();                 // unsubscribes the lambda
   thermometer.measure(23.0);      // calls nobody
   // --8<-- [end:lifetime]

   // --8<-- [start:event-goes-first]
   Subscription late;
   {
      Thermometer shortLived;
      late = shortLived.tempChanged.subscribe([](double) {});
   }   // the event goes first

   std::cout << "Still connected: " << std::boolalpha << late.connected() << '\n';
   // --8<-- [end:event-goes-first]

   // --8<-- [start:delegate]
   Delegate<double(double)> convert;
   Subscription fahrenheit = convert.subscribe(
      [](double celsius) { return celsius * 9 / 5 + 32; });

   std::cout << "Fahrenheit: " << convert(21.5) << '\n';
   // --8<-- [end:delegate]
}   // late is reset here, which does nothing
