// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include "plugin.h"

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

}   // namespace

#if defined(_WIN32)
#  define CONSUMER_PLUGIN_API extern "C" __declspec(dllexport)
#else
#  define CONSUMER_PLUGIN_API extern "C" __attribute__((visibility("default")))
#endif

CONSUMER_PLUGIN_API const ConsumerPluginApi* consumerPluginApi() noexcept;

const ConsumerPluginApi* consumerPluginApi() noexcept
{
   static const ConsumerPluginApi api { &pluginEvent, &emitInPlugin };
   return &api;
}
