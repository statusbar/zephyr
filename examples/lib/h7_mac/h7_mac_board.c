/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* The board's part of the MAC: see h7_mac_board.h. */

#include "h7_mac_board.h"

#include <soc.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/stm32_clock_control.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/linker/devicetree_regions.h>
#include <zephyr/toolchain.h>

#define MAC_NODE DT_NODELABEL(mac)
#define MDIO_NODE DT_NODELABEL(mdio)

BUILD_ASSERT(DT_NODE_HAS_STATUS_OKAY(MAC_NODE), "the mac node gives the pins and clocks");
BUILD_ASSERT(sizeof(struct h7_mac_descriptor) == 16, "the DMA reads 16-octet descriptors");
BUILD_ASSERT(
    (H7_MAC_RX_DESCRIPTORS + H7_MAC_TX_DESCRIPTORS) * 16 <= 512, "the descriptors fit SRAM3's device-memory window (sections.ld)");

PINCTRL_DT_DEFINE(MAC_NODE);
PINCTRL_DT_DEFINE(MDIO_NODE);

static const struct stm32_pclken mac_clocks[] = STM32_DT_CLOCKS(MAC_NODE);

/* The section soc/st/stm32/stm32h7x/sections.ld places at SRAM3's start. */
static struct h7_mac_descriptor descriptors[H7_MAC_RX_DESCRIPTORS + H7_MAC_TX_DESCRIPTORS]
    __attribute__((section(".eth_stm32_desc"), aligned(16)));

/* The receive buffers: SRAM1, which the app's overlay makes non-cacheable,
 * so the DMA and the CPU see the same octets with no cache maintenance.
 */
static uint8_t rx_buffers[H7_MAC_RX_DESCRIPTORS * H7_MAC_BUFFER_BYTES] __aligned(32)
    Z_GENERIC_SECTION(LINKER_DT_NODE_REGION_NAME(DT_NODELABEL(sram1)));

/* The send buffers: the rest of SRAM3 after the descriptors, where
 * sections.ld puts .eth_stm32_buf and the MPU makes all 32 KB
 * non-cacheable (mpu_regions.c). The region is Zephyr's for its Ethernet
 * driver, which this program does not build, and its 31.5 KB would sit
 * empty otherwise. The receive ring, at 36 KB, does not fit there.
 */
#define H7_MAC_SRAM3_BUFFER_ROOM ((32 * 1024) - 512)
BUILD_ASSERT(
    (H7_MAC_TX_DESCRIPTORS * H7_MAC_BUFFER_BYTES) <= H7_MAC_SRAM3_BUFFER_ROOM, "the send buffers fit SRAM3 after the descriptors");
static uint8_t tx_buffers[H7_MAC_TX_DESCRIPTORS * H7_MAC_BUFFER_BYTES] __attribute__((section(".eth_stm32_buf"), aligned(32)));

uint8_t const* h7_mac_board_rx_buffers(void)
{
    return rx_buffers;
}

uint32_t h7_mac_board_mmc_tx_good(void)
{
    return ETH->MMCTPCGR;
}

static int clocks_on(uint32_t* ahb_hz)
{
    const struct device* rcc = DEVICE_DT_GET(STM32_CLOCK_CONTROL_NODE);
    int ret = 0;

    for (size_t n = 0; n < ARRAY_SIZE(mac_clocks) && ret == 0; n++) {
        ret = clock_control_on(rcc, (clock_control_subsys_t)&mac_clocks[n]);
    }
    if (ret == 0) {
        ret = clock_control_get_rate(rcc, (clock_control_subsys_t)&mac_clocks[0], ahb_hz);
    }
    return ret;
}

static void select_rmii(void)
{
    RCC->APB4ENR |= RCC_APB4ENR_SYSCFGEN;
    RCC->AHB2ENR |= RCC_AHB2ENR_SRAM1EN;
    (void)RCC->AHB2ENR; /* the read lets the enables settle before use */
    SYSCFG->PMCR = (SYSCFG->PMCR & ~SYSCFG_PMCR_EPIS_SEL) | SYSCFG_PMCR_EPIS_SEL_2;
    (void)SYSCFG->PMCR; /* as ST's HAL does after the selection */
}

int h7_mac_board_start(struct h7_mac_memory* memory, uint32_t* ahb_hz)
{
    select_rmii();
    int ret = clocks_on(ahb_hz);

    if (ret == 0) {
        ret = pinctrl_apply_state(PINCTRL_DT_DEV_CONFIG_GET(MAC_NODE), PINCTRL_STATE_DEFAULT);
    }
    if (ret == 0) {
        ret = pinctrl_apply_state(PINCTRL_DT_DEV_CONFIG_GET(MDIO_NODE), PINCTRL_STATE_DEFAULT);
    }
    *memory = (struct h7_mac_memory){.rx_descriptors = &descriptors[0],
                                     .tx_descriptors = &descriptors[H7_MAC_RX_DESCRIPTORS],
                                     .rx_buffers = rx_buffers,
                                     .tx_buffers = tx_buffers};
    return ret;
}

void h7_mac_board_unique_id(uint32_t id[3])
{
    uint32_t const volatile* uid = (uint32_t const volatile*)UID_BASE;

    id[0] = uid[0];
    id[1] = uid[1];
    id[2] = uid[2];
}
