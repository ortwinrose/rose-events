// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#pragma once
#include "rose-events/Event.h"

/// What the plug-in offers: an event it owns, and a way to emit it from inside the plug-in
struct ConsumerPluginApi
{
   rose_events::Event<void(int)>& (*event)();
   void (*emit)(int value);
};

/// Type of the one function the plug-in exports, by the name "consumerPluginApi"
using ConsumerPluginApiFct = const ConsumerPluginApi* (*)() noexcept;
