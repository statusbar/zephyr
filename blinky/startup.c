// Minimal startup for STM32H753ZI (Cortex-M7): vector table + reset handler.
// No assembly needed — on reset the core loads the initial MSP from the first
// vector word, so by the time Reset_Handler runs the stack is already valid.

#include <stdint.h>

extern uint32_t _sidata;  // .data init image (in FLASH)
extern uint32_t _sdata;   // .data start (in RAM)
extern uint32_t _edata;   // .data end   (in RAM)
extern uint32_t _sbss;    // .bss  start (in RAM)
extern uint32_t _ebss;    // .bss  end   (in RAM)
extern uint32_t _estack;  // top of stack (linker symbol)

int main(void);

void Reset_Handler(void)
{
    // Copy initialised data from FLASH to RAM.
    uint32_t *src = &_sidata;
    for (uint32_t *dst = &_sdata; dst < &_edata;) {
        *dst++ = *src++;
    }
    // Zero the .bss.
    for (uint32_t *bss = &_sbss; bss < &_ebss;) {
        *bss++ = 0u;
    }
    main();
    for (;;) {
    }
}

void Default_Handler(void)
{
    for (;;) {
    }
}

// System exception handlers default to a trap loop; override as needed.
#define ALIAS __attribute__((weak, alias("Default_Handler")))
void NMI_Handler(void) ALIAS;
void HardFault_Handler(void) ALIAS;
void MemManage_Handler(void) ALIAS;
void BusFault_Handler(void) ALIAS;
void UsageFault_Handler(void) ALIAS;
void SVC_Handler(void) ALIAS;
void DebugMon_Handler(void) ALIAS;
void PendSV_Handler(void) ALIAS;
void SysTick_Handler(void) ALIAS;

typedef void (*vector_t)(void);

// Cortex-M core vector table. Peripheral IRQ vectors are omitted — not needed
// for a polled blinky. Placed at 0x08000000 by the linker (.isr_vector).
__attribute__((section(".isr_vector"), used)) const vector_t isr_vector[] = {
    (vector_t)(&_estack),  // 0x00  initial stack pointer
    Reset_Handler,         // 0x04  reset
    NMI_Handler,           // 0x08
    HardFault_Handler,     // 0x0C
    MemManage_Handler,     // 0x10
    BusFault_Handler,      // 0x14
    UsageFault_Handler,    // 0x18
    0, 0, 0, 0,            // 0x1C-0x28 reserved
    SVC_Handler,           // 0x2C
    DebugMon_Handler,      // 0x30
    0,                     // 0x34 reserved
    PendSV_Handler,        // 0x38
    SysTick_Handler,       // 0x3C
};
