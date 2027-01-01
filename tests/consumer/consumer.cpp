// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include <chrono>
#include <cstdio>
#include <exception>
#include <future>
#include <stdexcept>
#include "rose-events/AsyncEvent.h"
#include "rose-events/Event.h"
#include "rose-events/Version.h"

#ifdef CONSUMER_PLUGIN
#  include "plugin.h"
#  if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#      define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#      define NOMINMAX
#    endif
#    include <windows.h>
#  else
#    include <dlfcn.h>
#  endif
#endif

// ===========================================================================
// Checks that a user's project builds and runs against the installed,
// fetched or embedded library. With the shared build, it also checks that a
// plug-in uses the program's state.
// ===========================================================================

using namespace rose_events;
using namespace std::chrono_literals;

namespace
{

bool check(const bool condition, const char* what)
{
   if (!condition) {
      std::ignore = std::fprintf(stderr, "FAILED: %s\n", what);
   }
   return condition;
}

bool useEachKindOfEvent()
{
   Event<void(int)> event;
   int sum = 0;
   const Subscription eventSubscription = event.subscribe([&sum](const int value) { sum += value; });
   event(2);

   Delegate<int(int)> twice;
   const Subscription delegateSubscription = twice.subscribe([](const int value) { return 2 * value; });

   AsyncEvent<void(int)> asyncEvent;
   std::promise<int> received;
   auto delivered = received.get_future();
   const Subscription asyncSubscription =
      asyncEvent.subscribe([&received](const int value) { received.set_value(value); });
   asyncEvent(3);

   const bool asyncDelivered = delivered.wait_for(10s) == std::future_status::ready && delivered.get() == 3;
   return check(sum == 2, "Event") && check(twice(4) == 8, "Delegate") && check(asyncDelivered, "AsyncEvent");
}

#ifdef CONSUMER_PLUGIN

int theHookCalls = 0;

void countingHook(const std::exception_ptr&) noexcept
{
   ++theHookCalls;
}

const ConsumerPluginApi* loadPlugin()
{
#  if defined(_WIN32)
   const HMODULE module = LoadLibraryA(CONSUMER_PLUGIN);
   void* symbol = module ? reinterpret_cast<void*>(GetProcAddress(module, "consumerPluginApi")) : nullptr;
#  else
   void* module = dlopen(CONSUMER_PLUGIN, RTLD_NOW | RTLD_LOCAL);
   void* symbol = module ? dlsym(module, "consumerPluginApi") : nullptr;
#  endif
   return symbol ? reinterpret_cast<ConsumerPluginApiFct>(symbol)() : nullptr;
}

// The hook that the program installs receives the failure of an emission inside the plug-in
bool pluginUsesTheProgramsState()
{
   const ConsumerPluginApi* const plugin = loadPlugin();
   if (!check(plugin != nullptr, "loading the plug-in " CONSUMER_PLUGIN)) {
      return false;
   }
   const ExceptionHook previousHook = setExceptionHook(&countingHook);
   {
      const Subscription subscription =
         plugin->event().subscribe([](int) { throw std::runtime_error("handler failed"); });
      try {
         plugin->emit(1);
      }
      catch (const std::runtime_error&) {
         // Rethrown by the emission after the hook received it
      }
   }
   setExceptionHook(previousHook);
   return check(theHookCalls == 1, "the plug-in uses the program's exception hook");
}

#endif

}   // namespace

int main()
{
   bool passed = useEachKindOfEvent();
#ifdef CONSUMER_PLUGIN
   passed = pluginUsesTheProgramsState() && passed;
#endif
   std::printf("rose-events %s: %s\n", ROSE_EVENTS_VERSION, passed ? "passed" : "FAILED");
   return passed ? 0 : 1;
}
