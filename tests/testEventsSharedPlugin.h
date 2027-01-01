// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#pragma once
#include "rose-events/AsyncEvent.h"

// ===========================================================================
// A plug-in that uses the event framework. testEventsShared loads it at run
// time; both link the framework's shared build and use hidden visibility.
// ===========================================================================

/// What the plug-in offers. C++ functions, so that an exception may pass them.
struct TestEventsPluginApi
{
   rose_events::Event<void(int)>& (*event)();   // The event the plug-in owns
   void (*emit)(int value);                     // Emits event() from inside the plug-in
   void (*post)(rose_events::Task task);   // Posts task to the shared thread pool from inside the plug-in
};

/// Type of the one function the plug-in exports, by the name "testEventsPluginApi"
using TestEventsPluginApiFct = const TestEventsPluginApi* (*)() noexcept;
