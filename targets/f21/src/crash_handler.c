#include <furi/core/check.h>
#include <furi_hal_nvm.h>

#include <stm32u5xx.h>

#include <FreeRTOS.h>
#include <task.h>

#include <string.h>

// Basic exception frame: r0, r1, r2, r3, r12, lr, pc, xpsr.
#define CRASH_FRAME_LR    (5U)
#define CRASH_FRAME_PC    (6U)
#define CRASH_FRAME_WORDS (8U)

// SRAM1..SRAM5 of the STM32U595 are contiguous from SRAM1_BASE.
#define CRASH_SRAM_SIZE (0x00280000U)

static bool crash_handler_is_in_sram(uint32_t address, size_t size) {
    const uint32_t start = SRAM1_BASE;
    const uint32_t end = SRAM1_BASE + CRASH_SRAM_SIZE;
    return (address >= start) && (address <= end - size) && ((address & 0x3U) == 0);
}

// Keeps where the crash happened for `crash` to show after the reset. Faults
// interrupt a thread, whose registers are in the exception frame on its stack.
static void crash_handler_store_record(void) {
    FuriHalNvmCrashRecord record = {0};
    record.ipsr = __get_IPSR();
    record.cfsr = SCB->CFSR;
    record.hfsr = SCB->HFSR;
    record.mmfar = SCB->MMFAR;
    record.bfar = SCB->BFAR;

    if(record.ipsr != 0) {
        const uint32_t psp = __get_PSP();
        if(crash_handler_is_in_sram(psp, CRASH_FRAME_WORDS * sizeof(uint32_t))) {
            const uint32_t* frame = (const uint32_t*)psp;
            record.pc = frame[CRASH_FRAME_PC];
            record.lr = frame[CRASH_FRAME_LR];
        }
    }

    const char* name = pcTaskGetName(NULL);
    if(name != NULL) {
        strlcpy(record.thread, name, sizeof(record.thread));
    }

    furi_hal_nvm_store_crash_record(&record);
}

bool furi_crash_handler(bool dap_debug) {
    crash_handler_store_record();

    // 1. If debug adapter is connected, halt
    // 2. If debug build and debug flag is set, halt
    // 3. Otherwise reboot
    if(dap_debug) {
        return false;
    } else {
#if defined(FURI_DEBUG)
        bool sysctl_debug = furi_hal_nvm_is_flag_set(FuriHalNvmFlagDebug);
        return !sysctl_debug;
#else
        return true;
#endif
    }
}
