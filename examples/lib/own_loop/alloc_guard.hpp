// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// The allocation guard: nothing may allocate once the board has started.
///
/// One flag, false at boot, set once by the app when its init is done
/// (alloc_guard_arm()). Every way to allocate checks it: malloc, calloc,
/// realloc, reallocarray and aligned_alloc through the linker's --wrap
/// (own_loop.cmake), every form of operator new (defined here, so the C++
/// library's are not linked), and any memory resource the app keeps, which
/// calls alloc_guard_check() itself.
///
/// What an allocation after the flag is set does is a build choice
/// (OWN_LOOP_ALLOC_GUARD in own_loop.cmake):
/// - panic, the default: it prints the thread's name, the caller's address
///   and the size, then calls k_panic(), so Zephyr dumps the fault and the
///   stack; the caller's address names the function in the map file;
/// - count: it is counted and goes ahead, and each distinct caller is kept
///   with its count, its last size and its thread (`eth alloc`), so a
///   build can stay up and report it.
/// A free after the flag is set is counted, not stopped.

#include <cstddef>
#include <cstdint>

namespace own {

/// Sets the flag: from here on, any allocation panics.
void alloc_guard_arm() noexcept;

[[nodiscard]] auto alloc_guard_armed() noexcept -> bool;

/// An allocation after init: by the build's choice, panics (printing
/// @p what, @p bytes, @p caller and the thread's name) or counts it.
void alloc_guard_trip(char const* what, size_t bytes, void const* caller) noexcept;

/// For an allocator of the app's own: trips when the flag is set.
inline void alloc_guard_check(char const* const what, size_t const bytes, void const* const caller) noexcept
{
    if (alloc_guard_armed()) {
        alloc_guard_trip(what, bytes, caller);
    }
}

}  // namespace own
