// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

#pragma once

/// The entity's room: a fixed block of RAM the entity is made in, handed
/// out front to back and never given back. The entity takes all of it it
/// needs when it is made (the kit sizes every table from its model then),
/// so what it holds is what was taken, and a request past the end is a
/// build sized wrong: the board stops and says so, at once.

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>

namespace app {

class Room final : public std::pmr::memory_resource
{
  public:
    explicit Room(std::span<std::byte> bytes) noexcept
        : bytes_{bytes}
    {}

    /// The bytes handed out so far, alignment included.
    [[nodiscard]] auto taken() const noexcept -> size_t { return next_; }
    /// The bytes handed out that were given back: not used again.
    [[nodiscard]] auto given_back() const noexcept -> size_t { return given_back_; }
    [[nodiscard]] auto capacity() const noexcept -> size_t { return bytes_.size(); }

  private:
    auto do_allocate(size_t bytes, size_t alignment) -> void* override;
    void do_deallocate(void* /*p*/, size_t bytes, size_t /*alignment*/) override { given_back_ += bytes; }
    [[nodiscard]] auto do_is_equal(std::pmr::memory_resource const& other) const noexcept -> bool override
    {
        return this == &other;
    }

    std::span<std::byte> bytes_;
    size_t next_{0};
    size_t given_back_{0};
};

}  // namespace app
