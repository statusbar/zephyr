// Minimal bare-metal blinky for NUCLEO-H753ZI (STM32H753ZI, Cortex-M7).
//
// Blinks the two user LEDs that sit on GPIOB:
//   LD1 green = PB0,  LD3 red = PB14   (LD2 yellow = PE1, on GPIOE, not used)
//
// Runs on the default HSI clock (~64 MHz) at reset — no PLL/clock setup, no
// HAL, no CMSIS. Peripheral registers are poked directly so the example has
// zero external dependencies. On the STM32H7 the GPIO ports live on the AHB4
// bus and RCC is at 0x58024400.

#include <stdint.h>

#define RCC_BASE 0x58024400u
#define GPIOB_BASE 0x58020400u

#define RCC_AHB4ENR (*(volatile uint32_t *)(RCC_BASE + 0x0E0u))
#define GPIOB_MODER (*(volatile uint32_t *)(GPIOB_BASE + 0x00u))
#define GPIOB_BSRR (*(volatile uint32_t *)(GPIOB_BASE + 0x18u))

#define LED_GREEN 0u  // PB0  = LD1
#define LED_RED 14u   // PB14 = LD3

static void delay(volatile uint32_t n)
{
    while (n--) {
        __asm__ volatile("nop");
    }
}

int main(void)
{
    RCC_AHB4ENR |= (1u << 1);  // enable GPIOB clock (GPIOBEN)

    // PB0 and PB14 -> general-purpose output (MODER = 0b01 per pin).
    GPIOB_MODER &= ~((3u << (LED_GREEN * 2)) | (3u << (LED_RED * 2)));
    GPIOB_MODER |= ((1u << (LED_GREEN * 2)) | (1u << (LED_RED * 2)));

    uint32_t total_dtime = 3000000;
    uint32_t cur_dtime = 2900000;
    for (;;) {
        GPIOB_BSRR = (1u << LED_GREEN) | (1u << LED_RED + 16);
        delay(cur_dtime);
        GPIOB_BSRR = (1u << (LED_GREEN + 16)) | (1u << (LED_RED));
        delay(total_dtime-cur_dtime);
        cur_dtime -= 100000;
        if(cur_dtime > total_dtime) {
            cur_dtime = 2900000;
        }
    }
}
