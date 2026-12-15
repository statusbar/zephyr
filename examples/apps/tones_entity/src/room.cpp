// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

#include "room.hpp"

#include "alloc_guard.hpp"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

namespace app {

auto Room::do_allocate(size_t const bytes, size_t const alignment) -> void*
{
    own::alloc_guard_check("the entity's room", bytes, __builtin_return_address(0));
    size_t const start = (next_ + alignment - 1) & ~(alignment - 1);
    if (start > bytes_.size() || bytes > bytes_.size() - start) {
        printk("room: %zu bytes asked for, %zu of %zu taken: the room is too small\n", bytes, next_, bytes_.size());
        k_panic();
    }
    next_ = start + bytes;
    return bytes_.data() + start;
}

}  // namespace app
