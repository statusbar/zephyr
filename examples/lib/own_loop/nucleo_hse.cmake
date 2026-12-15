# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# The NUCLEO-H753ZI's HSE, which the ST-LINK's clock output (MCO) gives:
# included before find_package(Zephyr), as it picks a devicetree overlay.
#
# NUCLEO_HSE_MHZ: 8, the ST-LINK's default MCO (HSI / 2, an RC), as the
# board file has it; or 5, after the ST-LINK's MCO is set to HSE / 5 (its
# 25 MHz crystal): docs/NUCLEO_H753ZI_CLOCK.md, option 1. A build for 5 MHz
# on a board still giving 8 runs at 768 MHz, and one for 8 on a board giving
# 5 at 300 MHz: flash the build that matches the ST-LINK.

set(NUCLEO_HSE_MHZ
    8
    CACHE STRING "the MHz the ST-LINK's MCO gives the HSE: 8 or 5")
set_property(CACHE NUCLEO_HSE_MHZ PROPERTY STRINGS 8 5)
if(NUCLEO_HSE_MHZ EQUAL 5)
  list(APPEND EXTRA_DTC_OVERLAY_FILE
       ${CMAKE_CURRENT_LIST_DIR}/nucleo_h753zi_hse_5mhz.overlay)
elseif(NOT NUCLEO_HSE_MHZ EQUAL 8)
  message(FATAL_ERROR "NUCLEO_HSE_MHZ is 8 or 5, not ${NUCLEO_HSE_MHZ}")
endif()
