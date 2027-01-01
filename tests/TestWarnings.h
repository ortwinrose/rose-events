// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#pragma once
#include "rose-events/detail/PlatformDefs.h"

// Code analysis (C++ Core Check) rules that gtest's TEST and EXPECT/ASSERT macros trigger once per test
// or assertion: explicit new (r.11), global initializer (i.22), throwing default constructor (f.6), switch
// without default (es.79)
#if defined(_MSC_VER)
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#  define DISABLE_WARNING_GTEST_CORE_CHECK __pragma(warning(disable : 26409 26426 26446 26455 26818))
#else
#  define DISABLE_WARNING_GTEST_CORE_CHECK   // NOLINT(cppcoreguidelines-macro-usage)
#endif
