/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* What the STM32H7's Ethernet MAC needs from the board before the driver
 * (h7_mac.hpp) runs, in C: Zephyr's devicetree, clock and pin macros are
 * written for C.
 *
 * The board's devicetree must have the mac node enabled (it gives the pins,
 * the clocks and the SRAM3 area the linker places the descriptors in) and
 * SRAM1 as a non-cacheable memory region named "SRAM1" (the app's overlay),
 * where the frame buffers are.
 */

#ifndef H7_MAC_BOARD_H_
#define H7_MAC_BOARD_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/devicetree.h>
#include <zephyr/linker/devicetree_regions.h>
#include <zephyr/toolchain.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Descriptors: 16 bytes each, in the first 512 bytes of SRAM3, which the
 * MPU makes device memory (soc/st/stm32/stm32h7x/mpu_regions.c).
 */
#define H7_MAC_RX_DESCRIPTORS 24
#define H7_MAC_TX_DESCRIPTORS 8

/* One buffer per descriptor, each room for a tagged 1522-octet frame. */
#define H7_MAC_BUFFER_BYTES 1536

/* Places a variable where the MAC's DMA can read it and the CPU's writes
 * reach it with no cache maintenance: SRAM1 (0x30000000, 128 KB), which
 * the DMA reaches through the D2 AHB bus matrix (RM0433 2.1) and the
 * app's overlay makes a non-cacheable MPU region (ATTR_MPU_RAM_NOCACHE).
 * For a buffer the sender gives Mac::send_held(). The section is NOLOAD:
 * nothing there is zeroed or set at start.
 */
#define H7_MAC_DMA_MEMORY Z_GENERIC_SECTION(LINKER_DT_NODE_REGION_NAME(DT_NODELABEL(sram1)))

struct h7_mac_descriptor
{
    uint32_t volatile word[4];
};

struct h7_mac_memory
{
    struct h7_mac_descriptor* rx_descriptors;
    struct h7_mac_descriptor* tx_descriptors;
    uint8_t* rx_buffers;
    uint8_t* tx_buffers;
};

/* Turns on the MAC's clocks and SRAM1's, sets the pins of the MAC and of
 * MDIO, and selects RMII. Gives the descriptor and buffer memory and the
 * AHB clock's rate (the PTP clock's source). 0, or a negative errno.
 */
int h7_mac_board_start(struct h7_mac_memory* memory, uint32_t* ahb_hz);

/* The board's unique ID, 96 bits, for an address derived from it. */
void h7_mac_board_unique_id(uint32_t id[3]);

/* For the bench: where the receive buffers start, so a frame's ring slot can be told from its address. */
uint8_t const* h7_mac_board_rx_buffers(void);

/* For the bench: the MAC's own count of frames it sent well (MMC, since its reset). */
uint32_t h7_mac_board_mmc_tx_good(void);

#ifdef __cplusplus
}
#endif

#endif /* H7_MAC_BOARD_H_ */
