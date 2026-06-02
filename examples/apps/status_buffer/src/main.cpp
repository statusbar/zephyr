// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
//
// First port of statusbar C++23 code onto the NUCLEO-H753ZI under Zephyr:
// exercises the `status` and `buffer` modules and prints over the console
// (ST-LINK VCP, /dev/ttyACM0). Output uses printk() rather than std::print to
// avoid dragging in libstdc++ iostream/locale machinery.

#include <zephyr/kernel.h>

#include "statusbar/buffer/buffer.hpp"
#include "statusbar/status/status.hpp"

#include <cstdint>

using namespace statusbar;

namespace {

struct Header
{
    uint8_t version{};
    uint8_t type{};
    uint16_t length{};
    uint32_t sequence{};
};

// Tiny function returning a statusbar::Status, to exercise the status module.
auto check_version(uint8_t v) -> Status
{
    if (v == 0) {
        return failure(std::errc::invalid_argument);
    }
    return success();
}

}  // namespace

int main(void)
{
    printk("\n=== statusbar on Zephyr (NUCLEO-H753ZI) ===\n");

    // ---- status module ----
    auto const ok = check_version(1);
    auto const bad = check_version(0);
    printk("status: check_version(1) -> %s\n", is_success(ok) ? "success" : "failure");
    printk("status: check_version(0) -> %s", is_success(bad) ? "success" : "failure");
    if (is_failure(bad)) {
        printk(" (err %d: %s)", bad.error().value(), bad.error().message().c_str());
    }
    printk("\n");

    // ---- buffer module: serialize / deserialize round-trip ----
    Header const original{.version = 1, .type = 0x42, .length = 128, .sequence = 1000};
    printk("buffer: original  v=%u type=0x%02x len=%u seq=%u\n",
           original.version, original.type, original.length, original.sequence);

    auto serializer = make_serializer(
        serialize_field<uint8_t>([&] { return original.version; }),
        serialize_field<uint8_t>([&] { return original.type; }),
        serialize_field<uint16_t>([&] { return original.length; }),
        serialize_field<uint32_t>([&] { return original.sequence; }));

    MutableBufferWithStorage<64> buf;
    if (!serializer.serialize(buf)) {
        printk("buffer: serialize FAILED\n");
        return 0;
    }
    printk("buffer: serialized %u bytes\n", static_cast<unsigned>(buf.size()));

    Header parsed{};
    auto deserializer = make_deserializer(
        field<uint8_t>([&](uint8_t v) { parsed.version = v; }),
        field<uint8_t>([&](uint8_t v) { parsed.type = v; }),
        field<uint16_t>([&](uint16_t v) { parsed.length = v; }),
        field<uint32_t>([&](uint32_t v) { parsed.sequence = v; }));

    if (!deserializer.parse(buf.get_span())) {
        printk("buffer: deserialize FAILED\n");
        return 0;
    }
    printk("buffer: parsed    v=%u type=0x%02x len=%u seq=%u\n",
           parsed.version, parsed.type, parsed.length, parsed.sequence);

    bool const match = original.version == parsed.version && original.type == parsed.type &&
                       original.length == parsed.length && original.sequence == parsed.sequence;
    printk("buffer: round-trip %s\n", match ? "OK" : "MISMATCH");

    printk("=== done ===\n");
    return 0;
}
