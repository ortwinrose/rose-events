// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// The how-to guide "Choose argument types": docs/how-to/pass-arguments.md shows the sections
// between the markers.
#include <functional>
#include <iostream>
#include <latch>
#include <memory>
#include <string>
#include <vector>
#include <rose-events/AsyncEvent.h>
#include <rose-events/Event.h>

using rose_events::AsyncEvent;
using rose_events::Delegate;
using rose_events::Event;
using rose_events::Subscription;

namespace {
// --8<-- [start:vote]
struct Vote {
   int yes = 0;
   int no = 0;
};
// --8<-- [end:vote]

// --8<-- [start:image]
struct Image {
   std::vector<unsigned char> pixels;
};
// --8<-- [end:image]

// --8<-- [start:settings]
struct Settings {
   int volume = 7;
};
// --8<-- [end:settings]

struct Job {
   std::string name;
};
}   // namespace

int main() {
   {
      // --8<-- [start:collect]
      Event<void(Vote&)> pollTaken;
      Subscription alice = pollTaken.subscribe([](Vote& vote) { ++vote.yes; });
      Subscription bob = pollTaken.subscribe([](Vote& vote) { ++vote.no; });
      Subscription carol = pollTaken.subscribe([](Vote& vote) { ++vote.yes; });

      Vote vote;
      pollTaken(vote);   // every handler sees the caller's object
      std::cout << "Yes " << vote.yes << ", no " << vote.no << '\n';
      // --8<-- [end:collect]
   }

   // --8<-- [start:converted]
   AsyncEvent<void(std::string)> lineRead;
   std::latch printed { 1 };
   Subscription printer = lineRead.subscribe([&printed](const std::string& line) {
      std::cout << "Read " << line << '\n';
      printed.count_down();
   });

   {
      char buffer[] = "first line";
      lineRead(buffer);   // becomes a std::string here, before buffer goes
   }

   // wait until the handler was called by a thread of the pool
   printed.wait();
   // --8<-- [end:converted]

   // --8<-- [start:shared]
   AsyncEvent<void(std::shared_ptr<const Image>)> imageReady;
   std::latch shown { 1 };
   Subscription viewer = imageReady.subscribe([&shown](const std::shared_ptr<const Image>& image) {
      std::cout << "Image of " << image->pixels.size() << " bytes\n";
      shown.count_down();
   });

   auto image = std::make_unique<Image>();
   image->pixels.resize(640 * 480);
   imageReady(std::move(image));   // the unique_ptr converts to a shared_ptr<const Image>
   shown.wait();
   // --8<-- [end:shared]

   // --8<-- [start:reference-wrapper]
   static const Settings settings;   // outlives every handler
   AsyncEvent<void(std::reference_wrapper<const Settings>)> settingsChanged;
   std::latch mixed { 1 };
   Subscription mixer =
      settingsChanged.subscribe([&mixed](std::reference_wrapper<const Settings> current) {
         std::cout << "Volume " << current.get().volume << '\n';
         mixed.count_down();
      });
   settingsChanged(std::cref(settings));
   mixed.wait();
   // --8<-- [end:reference-wrapper]

   // --8<-- [start:move-only]
   Delegate<void(std::unique_ptr<Job>)> jobSubmitted;
   Subscription worker = jobSubmitted.subscribe([](std::unique_ptr<Job> job) {
      std::cout << "Running " << job->name << '\n';
   });
   jobSubmitted(std::make_unique<Job>(Job { "backup" }));
   // --8<-- [end:move-only]
}
