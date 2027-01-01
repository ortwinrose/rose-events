// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#pragma once
// ReSharper disable once CppUnusedIncludeDirective
#include <stddef.h>   // VCIC-Excluded: provides the global size_t

// Compiler and hardware definitions without any further dependency,
// for headers that must compile on embedded toolchains as well.

// Unfortunately, to control the preprocessor, macros are required, so we permit them in this header.
// NOLINTBEGIN(cppcoreguidelines-macro-usage)

// Cache-line size for alignas against false sharing. Not std::hardware_destructive_interference_size:
// that varies with compiler and -mtune/-mcpu, and a class layout in a header must not
// (GCC -Winterference-size). The build fixes it, and passes it on to every consumer of the target.
#if !defined(ROSE_EVENTS_CACHE_LINE_SIZE)
#  if defined(__APPLE__) && (defined(__arm64__) || defined(__aarch64__))
#    define ROSE_EVENTS_CACHE_LINE_SIZE 128   // Apple silicon
#  else
#    define ROSE_EVENTS_CACHE_LINE_SIZE 64   // x86-64 and most ARM cores
#  endif
#endif

// Inline namespace of the ABI: two versions that differ in it fail to link in one program instead of
// misbehaving. Renamed with each minor release of 0.x that breaks compatibility; v1 from 1.0 on.
#define ROSE_EVENTS_ABI_NAMESPACE v0_1

namespace rose_events::inline ROSE_EVENTS_ABI_NAMESPACE::Internal
{
inline constexpr size_t CacheLineSize = ROSE_EVENTS_CACHE_LINE_SIZE;
}   // namespace rose_events::inline ROSE_EVENTS_ABI_NAMESPACE::Internal

#if defined(_MSC_VER)
#  define ROSE_EVENTS_DISABLE_WARNING_PUSH __pragma(warning(push))
#  define ROSE_EVENTS_DISABLE_WARNING_POP __pragma(warning(pop))
// NOLINTBEGIN(bugprone-macro-parentheses)
#  define ROSE_EVENTS_DISABLE_WARNINGNR(warningNumber) __pragma(warning(disable : warningNumber))
#  define ROSE_EVENTS_SUPPRESS_WARNINGNR(warningNumber) __pragma(warning(suppress : warningNumber))
// NOLINTEND(bugprone-macro-parentheses)
#  define ROSE_EVENTS_DISABLE_WARNING_PADDING ROSE_EVENTS_DISABLE_WARNINGNR(4324)

#elif defined(__clang__)
#  define ROSE_EVENTS_DO_PRAGMA(X) _Pragma(#X)
#  define ROSE_EVENTS_DISABLE_WARNING_PUSH ROSE_EVENTS_DO_PRAGMA(clang diagnostic push)
#  define ROSE_EVENTS_DISABLE_WARNING_POP ROSE_EVENTS_DO_PRAGMA(clang diagnostic pop)
#  define ROSE_EVENTS_DISABLE_WARNINGNR(warningNumber)
#  define ROSE_EVENTS_SUPPRESS_WARNINGNR(warningNumber)
#  define ROSE_EVENTS_DISABLE_WARNING_PADDING

#elif defined(__GNUC__)
#  define ROSE_EVENTS_DO_PRAGMA(X) _Pragma(#X)
#  define ROSE_EVENTS_DISABLE_WARNING_PUSH ROSE_EVENTS_DO_PRAGMA(GCC diagnostic push)
#  define ROSE_EVENTS_DISABLE_WARNING_POP ROSE_EVENTS_DO_PRAGMA(GCC diagnostic pop)
#  define ROSE_EVENTS_DISABLE_WARNINGNR(warningNumber)
#  define ROSE_EVENTS_SUPPRESS_WARNINGNR(warningNumber)
#  define ROSE_EVENTS_DISABLE_WARNING_PADDING

#else
#  define ROSE_EVENTS_DISABLE_WARNING_PUSH
#  define ROSE_EVENTS_DISABLE_WARNING_POP
#  define ROSE_EVENTS_DISABLE_WARNINGNR(warningNumber)
#  define ROSE_EVENTS_SUPPRESS_WARNINGNR(warningNumber)
#  define ROSE_EVENTS_DISABLE_WARNING_PADDING
#endif
// NOLINTEND(cppcoreguidelines-macro-usage)
