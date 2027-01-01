// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
// The how-to guide "Make failures visible": docs/how-to/handle-failures.md shows the sections between
// the markers.
#include <exception>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <rose-events/Event.h>

using rose_events::Delegate;
using rose_events::Event;
using rose_events::Subscription;

namespace {
// --8<-- [start:error]
class DeviceError : public std::runtime_error {
public:
   explicit DeviceError(int device) : std::runtime_error("device failed"), myDevice(device) {}

   int device() const noexcept { return myDevice; }

private:
   int myDevice;
};
// --8<-- [end:error]

// --8<-- [start:hook]
// Only necessary if you need more than the message of the handler's exception,
// such as the data of your own exception types.
void analyzeInnerException(const std::exception& report) {
   try {
      std::rethrow_if_nested(report);   // does nothing if the report carries no inner exception
   }
   catch (const DeviceError& inner) {   // use your own exception types here
      std::cout << "Device " << inner.device() << " failed\n";
   }
   catch (...) {
      // for any other type, the message (already part of report.what()) is enough
   }
}

std::mutex logMutex;   // failures may occur on several threads at once

void logFailure(const std::exception_ptr& failure) {
   const std::lock_guard lock(logMutex);
   try {
      std::rethrow_exception(failure);
   }
   catch (const std::exception& report) {
      std::cerr << "rose-events: " << report.what() << '\n';
      analyzeInnerException(report);
   }
   catch (...) {
      std::cerr << "rose-events: an exception not derived from std::exception\n";
   }
}
// --8<-- [end:hook]
}   // namespace

int main() {
   // --8<-- [start:install]
   rose_events::setExceptionHook(&logFailure);
   // --8<-- [end:install]

   // --8<-- [start:event]
   Event<void(int)> sampled;
   Subscription failing = sampled.subscribe([](int) { throw DeviceError(3); });
   Subscription working = sampled.subscribe([](int value) {
      std::cout << "Second handler got " << value << '\n';
   });

   try {
      sampled(42);   // calls both handlers, then rethrows the DeviceError
   }
   catch (const DeviceError& error) {
      std::cout << "Emitter caught DeviceError for device " << error.device() << '\n';
   }
   // --8<-- [end:event]

   // --8<-- [start:delegate]
   Delegate<int()> readLevel;
   Subscription reader = readLevel.subscribe([]() -> int { throw DeviceError(5); });
   try {
      std::cout << readLevel() << " returned from readLevel()\n";
   }
   catch (const DeviceError& error) {
      std::cout << "Caller caught DeviceError for device " << error.device() << '\n';
   }
   // --8<-- [end:delegate]

   // --8<-- [start:subscribe-error]
   try {
      Subscription none = sampled.subscribe(std::function<void(int)> {});
   }
   catch (const std::logic_error& error) {
      std::cout << "subscribe() refused: " << error.what() << '\n';
   }
   // --8<-- [end:subscribe-error]
}
