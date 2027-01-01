// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// The how-to guide "Subscribe any callable": docs/how-to/subscribe-handlers.md shows the sections
// between the markers.
#include <iostream>
#include <memory>
#include <source_location>
#include <string>
#include <rose-events/AsyncEvent.h>
#include <rose-events/Event.h>

using rose_events::AsyncEvent;
using rose_events::Delegate;
using rose_events::Event;
using rose_events::Subscription;

namespace {
// --8<-- [start:free-function]
int total = 0;

void addToTotal(int value) { total += value; }
// --8<-- [end:free-function]

// --8<-- [start:overloads]
void show(int value) { std::cout << "int " << value << '\n'; }
void show(const std::string& text) { std::cout << "string " << text << '\n'; }
// --8<-- [end:overloads]

// --8<-- [start:function-object]
struct Accumulator {
   void operator()(int value) { *sum += value; }
   std::shared_ptr<int> sum = std::make_shared<int>(0);
};
// --8<-- [end:function-object]

// --8<-- [start:member]
class Gauge {
public:
   void onValue(int value) { myValue = value; }
   void print(int value) const { std::cout << "Gauge " << value << '\n'; }

private:
   int myValue = 0;
};
// --8<-- [end:member]

// --8<-- [start:wrapper]
// Subscribes for its callers: reports about the handler name the caller's line
template <class Handler>
Subscription watchTotal(Event<void(int)>& totalChanged, Handler&& handler,
                        std::source_location subscribedAt = std::source_location::current()) {
   return totalChanged.subscribe(std::forward<Handler>(handler), subscribedAt);
}
// --8<-- [end:wrapper]
}   // namespace

int main() {
   // --8<-- [start:event]
   Event<void(int)> valueChanged;
   Event<void(std::string)> textChanged;
   // --8<-- [end:event]

   // --8<-- [start:callables]
   Subscription function = valueChanged.subscribe(addToTotal);
   Subscription lambda = valueChanged.subscribe([](int value) { total += value; });
   Subscription counter = valueChanged.subscribe([calls = 0](int) mutable {
      std::cout << "Call " << ++calls << '\n';
   });
   Subscription generic = valueChanged.subscribe([](auto value) { total += value; });
   // --8<-- [end:callables]

   // --8<-- [start:members]
   Gauge gauge;
   const Gauge& readOnly = gauge;
   Subscription update = valueChanged.subscribe(&gauge, &Gauge::onValue);
   Subscription print = valueChanged.subscribe(&readOnly, &Gauge::print);   // const: print only
   // --8<-- [end:members]

   // --8<-- [start:overloaded]
   Subscription shownValue = valueChanged.subscribe(show);   // picks show(int)
   Subscription shownText = textChanged.subscribe(show);     // picks show(const std::string&)
   // --8<-- [end:overloaded]

   // --8<-- [start:const-ref]
   Subscription byReference = textChanged.subscribe([](const std::string& text) {   // no copy
      std::cout << "Text " << text << '\n';
   });
   // --8<-- [end:const-ref]

   // --8<-- [start:function-object-state]
   Accumulator accumulator;
   Subscription object = valueChanged.subscribe(accumulator);   // stores a copy
   valueChanged(1);
   std::cout << "Accumulated " << *accumulator.sum << '\n';   // 1: the copy shares the sum
   // --8<-- [end:function-object-state]
   std::cout << "Total " << total << '\n';
   textChanged("hello");

   // --8<-- [start:delegate]
   Delegate<int(int, int)> combine;
   // calling combine() here would throw a std::logic_error because it has no handlers yet

   Subscription adds = combine.subscribe([](int a, int b) { return a + b; });
   std::cout << "Combined " << combine(2, 3) << '\n';                 // 5

   Subscription multiplies = combine.subscribe([](int a, int b) { return a * b; });
   std::cout << "Combined " << combine(2, 3) << '\n';                 // 6: replaced
   std::cout << std::boolalpha << "Adds connected: " << adds.connected() << '\n';
   // --8<-- [end:delegate]

   // --8<-- [start:tracked]
   AsyncEvent<void(int)> readings;
   auto gaugeOwner = std::make_shared<Gauge>();
   Subscription tracked = readings.subscribe(gaugeOwner, &Gauge::onValue);
   // --8<-- [end:tracked]

   // --8<-- [start:tracked-lambda]
   AsyncEvent<void(std::string)> messages;
   Subscription adapted = messages.subscribe(gaugeOwner, [](Gauge& self, const std::string& text) {
      self.onValue(static_cast<int>(text.size()));
   });
   // --8<-- [end:tracked-lambda]

   Event<void(int)> totalChanged;
   Subscription watched = watchTotal(totalChanged, [](int) {});
}
