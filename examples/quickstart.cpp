// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include <iostream>
#include <rose-events/Event.h>

struct Thermostat {
   void onTemperature(double celsius) { heating = celsius < 20.0; }
   bool heating = false;
};

int main() {
   using namespace rose_events;
   Event<void(double)> temperature;
   Thermostat thermostat;

   // Any callable can be a handler: here a member function and a lambda
   Subscription control = temperature.subscribe(&thermostat, &Thermostat::onTemperature);
   Subscription display = temperature.subscribe([](const double celsius) {
      std::cout << "Temperature: " << celsius << '\n';
   });

   temperature(18.5);   // calls both handlers
   std::cout << "Heating: " << (thermostat.heating ? "on" : "off") << '\n';
}   // the Subscriptions unsubscribe here
