// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The allocation guard: see alloc_guard.hpp.

#include "alloc_guard.hpp"

#include "own_loop.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <new>

#include <zephyr/kernel.h>

extern "C" {
void* __real_malloc(size_t size);
void* __real_calloc(size_t count, size_t size);
void* __real_realloc(void* old, size_t size);
void* __real_reallocarray(void* old, size_t count, size_t size);
void* __real_aligned_alloc(size_t alignment, size_t size);
void __real_free(void* p);
}

namespace own {

namespace {

std::atomic<bool> armed{false};
std::atomic<uint32_t> frees_after{0};

/// The count policy's record: each distinct caller, kept under an interrupt
/// lock, as any thread may allocate.
constexpr size_t CALLERS = 16;
struct Caught
{
    void const* caller{nullptr};
    char const* what{nullptr};
    char const* thread{nullptr};
    uint32_t count{0};
    uint32_t last_bytes{0};
};
std::array<Caught, CALLERS> caught{};
uint32_t caught_total{0};

void record(char const* const what, size_t const bytes, void const* const caller)
{
    unsigned int const key = irq_lock();
    ++caught_total;
    auto* const slot =
        std::find_if(caught.begin(), caught.end(), [caller](Caught const& c) { return c.caller == caller || c.count == 0; });
    if (slot != caught.end()) {
        *slot = Caught{
            .caller = caller,
            .what = what,
            .thread = k_thread_name_get(k_current_get()),
            .count = slot->count + 1,
            .last_bytes = static_cast<uint32_t>(bytes)};
    }
    irq_unlock(key);
}

void note_free(void const* const p)
{
    if (p != nullptr && armed.load(std::memory_order_relaxed)) {
        (void)frees_after.fetch_add(1, std::memory_order_relaxed);  // the old count is not wanted
    }
}

[[nodiscard]] auto new_or_panic(size_t const bytes, size_t const alignment, void const* const caller) -> void*
{
    alloc_guard_check("operator new", bytes, caller);
    void* const p = alignment <= alignof(std::max_align_t)
        ? __real_malloc(bytes != 0 ? bytes : 1)
        : __real_aligned_alloc(alignment, (bytes + alignment - 1) & ~(alignment - 1));
    if (p == nullptr) {
        printk("operator new: %zu bytes not there\n", bytes);
        k_panic();
    }
    return p;
}

[[nodiscard]] auto new_or_null(size_t const bytes, size_t const alignment, void const* const caller) noexcept -> void*
{
    alloc_guard_check("operator new (nothrow)", bytes, caller);
    return alignment <= alignof(std::max_align_t) ? __real_malloc(bytes != 0 ? bytes : 1)
                                                  : __real_aligned_alloc(alignment, (bytes + alignment - 1) & ~(alignment - 1));
}

void delete_it(void* const p) noexcept
{
    note_free(p);
    __real_free(p);
}

}  // namespace

void alloc_guard_arm() noexcept
{
    armed.store(true, std::memory_order_relaxed);
}

auto alloc_guard_armed() noexcept -> bool
{
    return armed.load(std::memory_order_relaxed);
}

void alloc_guard_trip(char const* const what, size_t const bytes, void const* const caller) noexcept
{
    if (OWN_LOOP_ALLOC_GUARD_COUNT != 0) {
        record(what, bytes, caller);
        return;
    }
    char const* const name = k_thread_name_get(k_current_get());
    printk("alloc guard: %s of %zu bytes after init, thread %s, caller %p\n", what, bytes, name != nullptr ? name : "?", caller);
    k_panic();
}

}  // namespace own

// ------------------------------------------------------------ the C library's allocators

extern "C" auto __wrap_malloc(size_t const size) -> void*
{
    own::alloc_guard_check("malloc", size, __builtin_return_address(0));
    return __real_malloc(size);
}

extern "C" auto __wrap_calloc(size_t const count, size_t const size) -> void*
{
    own::alloc_guard_check("calloc", count * size, __builtin_return_address(0));
    return __real_calloc(count, size);
}

extern "C" auto __wrap_realloc(void* const old, size_t const size) -> void*
{
    own::alloc_guard_check("realloc", size, __builtin_return_address(0));
    return __real_realloc(old, size);
}

extern "C" auto __wrap_reallocarray(void* const old, size_t const count, size_t const size) -> void*
{
    own::alloc_guard_check("reallocarray", count * size, __builtin_return_address(0));
    return __real_reallocarray(old, count, size);
}

extern "C" auto __wrap_aligned_alloc(size_t const alignment, size_t const size) -> void*
{
    own::alloc_guard_check("aligned_alloc", size, __builtin_return_address(0));
    return __real_aligned_alloc(alignment, size);
}

extern "C" void __wrap_free(void* const p)
{
    own::note_free(p);
    __real_free(p);
}

extern "C" auto app_alloc_guard_armed() -> bool
{
    return own::alloc_guard_armed();
}

extern "C" auto app_alloc_guard_frees_after() -> uint32_t
{
    return own::frees_after.load(std::memory_order_relaxed);
}

extern "C" auto app_alloc_guard_caught(uint32_t const index, app_alloc_caught* const out) -> bool
{
    if (index >= own::caught.size() || own::caught[index].count == 0) {
        return false;
    }
    auto const& c = own::caught[index];
    *out = app_alloc_caught{.caller = c.caller, .what = c.what, .thread = c.thread, .count = c.count, .last_bytes = c.last_bytes};
    return true;
}

extern "C" auto app_alloc_guard_counting() -> bool
{
    return OWN_LOOP_ALLOC_GUARD_COUNT != 0;
}

// ------------------------------------------------------------ every form of operator new and delete

constexpr size_t PLAIN = alignof(std::max_align_t);

auto operator new(size_t const bytes) -> void*
{
    return own::new_or_panic(bytes, PLAIN, __builtin_return_address(0));
}

auto operator new[](size_t const bytes) -> void*
{
    return own::new_or_panic(bytes, PLAIN, __builtin_return_address(0));
}

auto operator new(size_t const bytes, std::align_val_t const alignment) -> void*
{
    return own::new_or_panic(bytes, static_cast<size_t>(alignment), __builtin_return_address(0));
}

auto operator new[](size_t const bytes, std::align_val_t const alignment) -> void*
{
    return own::new_or_panic(bytes, static_cast<size_t>(alignment), __builtin_return_address(0));
}

auto operator new(size_t const bytes, std::nothrow_t const& /*unused*/) noexcept -> void*
{
    return own::new_or_null(bytes, PLAIN, __builtin_return_address(0));
}

auto operator new[](size_t const bytes, std::nothrow_t const& /*unused*/) noexcept -> void*
{
    return own::new_or_null(bytes, PLAIN, __builtin_return_address(0));
}

auto operator new(size_t const bytes, std::align_val_t const alignment, std::nothrow_t const& /*unused*/) noexcept -> void*
{
    return own::new_or_null(bytes, static_cast<size_t>(alignment), __builtin_return_address(0));
}

auto operator new[](size_t const bytes, std::align_val_t const alignment, std::nothrow_t const& /*unused*/) noexcept -> void*
{
    return own::new_or_null(bytes, static_cast<size_t>(alignment), __builtin_return_address(0));
}

void operator delete(void* const p) noexcept
{
    own::delete_it(p);
}

void operator delete[](void* const p) noexcept
{
    own::delete_it(p);
}

void operator delete(void* const p, size_t /*bytes*/) noexcept
{
    own::delete_it(p);
}

void operator delete[](void* const p, size_t /*bytes*/) noexcept
{
    own::delete_it(p);
}

void operator delete(void* const p, std::align_val_t /*alignment*/) noexcept
{
    own::delete_it(p);
}

void operator delete[](void* const p, std::align_val_t /*alignment*/) noexcept
{
    own::delete_it(p);
}

void operator delete(void* const p, size_t /*bytes*/, std::align_val_t /*alignment*/) noexcept
{
    own::delete_it(p);
}

void operator delete[](void* const p, size_t /*bytes*/, std::align_val_t /*alignment*/) noexcept
{
    own::delete_it(p);
}

void operator delete(void* const p, std::nothrow_t const& /*unused*/) noexcept
{
    own::delete_it(p);
}

void operator delete[](void* const p, std::nothrow_t const& /*unused*/) noexcept
{
    own::delete_it(p);
}

void operator delete(void* const p, std::align_val_t /*alignment*/, std::nothrow_t const& /*unused*/) noexcept
{
    own::delete_it(p);
}

void operator delete[](void* const p, std::align_val_t /*alignment*/, std::nothrow_t const& /*unused*/) noexcept
{
    own::delete_it(p);
}
