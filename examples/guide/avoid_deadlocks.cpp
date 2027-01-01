// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// The how-to guide "Avoid deadlocks": docs/how-to/avoid-deadlocks.md shows the sections between
// the markers.
#include <chrono>
#include <iostream>
#include <mutex>
#include <utility>
#include <rose-events/Event.h>

using rose_events::Event;
using rose_events::Subscription;

namespace {
// --8<-- [start:emit-unlocked]
class Device {
public:
   Event<void(int)> stateChanged;

   void setState(const int state) {
      {
         std::lock_guard lock(myMutex);
         myState = state;
      }
      stateChanged(state);   // after unlock: a handler may call state()
   }

   int state() const {
      std::lock_guard lock(myMutex);
      return myState;
   }

private:
   mutable std::mutex myMutex;
   int myState = 0;
};
// --8<-- [end:emit-unlocked]

// --8<-- [start:reset-unlocked]
class Session final {
public:
   explicit Session(Event<void(int)>& received) {
      mySubscription = received.subscribe(this, &Session::onReceived);
   }

   // Stays put: its handler is bound to this object
   Session(const Session&) = delete;
   Session& operator= (const Session&) = delete;
   Session(Session&&) = delete;
   Session& operator= (Session&&) = delete;
   ~Session() = default;

   void stop() {
      Subscription subscription;
      {
         std::lock_guard lock(myMutex);
         subscription = std::move(mySubscription);
         myOpen = false;
      }

      // May wait for onReceived on another thread: no lock held
      subscription.reset();
   }

private:
   void onReceived(int bytes) {
      std::lock_guard lock(myMutex);
      if (myOpen) {
         myBytes += bytes;
      }
   }

   std::mutex myMutex;
   bool myOpen = true;
   int myBytes = 0;
   Subscription mySubscription;
};
// --8<-- [end:reset-unlocked]
}   // namespace

int main() {
   // --8<-- [start:emit-use]
   Device device;
   Subscription display = device.stateChanged.subscribe(
      [&device](int) { std::cout << "State " << device.state() << '\n'; });

   device.setState(3);
   // --8<-- [end:emit-use]

   // --8<-- [start:reset-use]
   Event<void(int)> received;
   Session session(received);
   received(100);
   session.stop();
   received(200);
   // --8<-- [end:reset-use]

   // --8<-- [start:report-delay]
   // Handlers that are slow by design: report a wait in reset() after 30 s, not 10 s
   rose_events::setResetReportDelay(std::chrono::seconds(30));
   // --8<-- [end:report-delay]
}
