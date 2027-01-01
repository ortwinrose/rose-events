// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include "testEventsSharedPlugin.h"
#include <type_traits>
#include <utility>

namespace
{

rose_events::Event<void(int)>& pluginEvent()
{
   static rose_events::Event<void(int)> instance;
   return instance;
}

void emitInPlugin(const int value)
{
   pluginEvent()(value);
}

void postInPlugin(rose_events::Task task)
{
   rose_events::Internal::postToThreadPool(std::move(task));
}

}   // namespace

#if defined(_WIN32)
#  define TEST_PLUGIN_API extern "C" __declspec(dllexport)   // NOLINT(cppcoreguidelines-macro-usage)
#else
#  define TEST_PLUGIN_API \
     extern "C" __attribute__((visibility("default")))   // NOLINT(cppcoreguidelines-macro-usage)
#endif

// The plug-in's only export; the program finds it by name
TEST_PLUGIN_API const TestEventsPluginApi* testEventsPluginApi() noexcept;

const TestEventsPluginApi* testEventsPluginApi() noexcept
{
   static const TestEventsPluginApi api { &pluginEvent, &emitInPlugin, &postInPlugin };
   return &api;
}

static_assert(std::is_same_v<decltype(&testEventsPluginApi), TestEventsPluginApiFct>);
