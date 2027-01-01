// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// The how-to guide "Receivers in class hierarchies": docs/how-to/class-hierarchies.md shows the
// sections between the markers.
#include <iostream>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
#include <rose-events/Event.h>

using rose_events::Event;
using rose_events::Passkey;
using rose_events::Subscription;

namespace {
// --8<-- [start:factory]
class Monitor {
public:
   // The deleter takes a Monitor*, so a Ptr<LimitMonitor> converts to a Ptr<Monitor>
   template <class TMonitor>
   using Ptr = std::unique_ptr<TMonitor, void (*)(Monitor*)>;

   // The only way to a monitor: only Monitor can make a Passkey<Monitor>.
   template <class TMonitor, class... Args>
   static Ptr<TMonitor> create(Args&&... args) {
      // new TMonitor, not make_unique: make_unique takes no deleter
      return Ptr<TMonitor>(new TMonitor(Passkey<Monitor>(), std::forward<Args>(args)...),

               // The deleter unsubscribes before deleting, while the derived part is still whole
               [](Monitor* released) noexcept {
                  released->resetEvents();
                  delete released;
      });
   }

   // Attach to the given event(s)
   void attach(Event<void(double)>& measurements) {
      mySubscription = measurements.subscribe(this, &Monitor::onMeasurement);
   }

   // Not copied: a polymorphic class would slice (C.67).
   Monitor(const Monitor&) = delete;
   Monitor& operator= (const Monitor&) = delete;

   // Not moved: its handler is bound to this.
   Monitor(Monitor&&) = delete;
   Monitor& operator= (Monitor&&) = delete;
   virtual ~Monitor() = default;

protected:
   explicit Monitor(Passkey<Monitor> /*key*/) {}

   // An override must reset the Subscriptions of its own class, then call this one
   virtual void resetEvents() noexcept { mySubscription.reset(); }

private:
   // Called when a measurement arrives; the derived class implements it
   virtual void check(const double value) = 0;

   // The event handler: calls into the derived class
   void onMeasurement(const double value) { check(value); }

   Subscription mySubscription;
};

class LimitMonitor : public Monitor {
public:
   LimitMonitor(Passkey<Monitor> key, const double limit) : Monitor(key), myLimit(limit) {}

private:
   void check(const double value) override {
      if (value > myLimit) {
         std::cout << "Over the limit: " << value << '\n';
      }
   }

   double myLimit;
};
// --8<-- [end:factory]

// --8<-- [start:last-member]
class History final {
public:
   explicit History(Event<void(double)>& measurements) {
      mySubscription = measurements.subscribe(this, &History::add);
   }

   // Stays put: its handler is bound to this object
   History(const History&) = delete;
   History& operator= (const History&) = delete;
   History(History&&) = delete;
   History& operator= (History&&) = delete;
   ~History() = default;

   std::size_t size() const {
      std::lock_guard lock(myMutex);
      return myValues.size();
   }

private:
   // May run on several emitting threads at once
   void add(const double value) {
      std::lock_guard lock(myMutex);
      myValues.push_back(value);
   }

   mutable std::mutex myMutex;
   std::vector<double> myValues;

   // the last member -> destroyed first, before what the handler uses
   Subscription mySubscription;
};
// --8<-- [end:last-member]
}   // namespace

int main() {
   Event<void(double)> measurements;
   History history(measurements);
   // --8<-- [start:factory-use]
   {
      auto monitor = Monitor::create<LimitMonitor>(30.0);
      monitor->attach(measurements);
      measurements(32.0);
   }   // the deleter unsubscribes first, then deletes
   // --8<-- [end:factory-use]

   measurements(33.0);
   std::cout << "History: " << history.size() << " values\n";
}
