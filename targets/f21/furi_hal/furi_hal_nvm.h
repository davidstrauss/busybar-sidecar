#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    FuriHalNvmFlagDebug,
    FuriHalNvmFlagDetailedFilename,
    FuriHalNvmFlagStorageFormatInternal,
    FuriHalNvmFlagRebootIntoShippingMode,
    FuriHalNvmFlagCount, /**< Keep this last */
} FuriHalNvmFlag;

typedef enum {
    FuriHalNvmBootModeNormal, /**< Normal boot mode, default value */
    FuriHalNvmBootModeUpdate, /**< Update boot mode */
} FuriHalNvmBootMode;

/** Perform early NVM initialization and state verification
 */
void furi_hal_nvm_init_early(void);

/** Perform NVM initialization
 *
 * This function is called after the system is initialized.
 */
void furi_hal_nvm_init(void);

/** Discard ALL NVM contents */
void furi_hal_nvm_reset(void);

/** Set NVM Flag
 *
 * @param[in]  flag  The flag to set
 */
void furi_hal_nvm_set_flag(FuriHalNvmFlag flag);

/** Clear NVM Flag
 *
 * @param[in]  flag  The flag to clear
 */
void furi_hal_nvm_reset_flag(FuriHalNvmFlag flag);

/** Check if NVM Flag is set
 *
 * @param[in]  flag  The flag to check
 *
 * @return     true if set
 */
bool furi_hal_nvm_is_flag_set(FuriHalNvmFlag flag);

/** Get NVM boot mode
 *
 * @return     The NVM boot mode.
 */
FuriHalNvmBootMode furi_hal_nvm_get_boot_mode(void);

/** Set NVM boot mode
 *
 * @param[in]  mode  The boot mode to set
 */
void furi_hal_nvm_set_boot_mode(FuriHalNvmBootMode mode);

/** Store fault data
 *
 * @return     The fault data.
 */
void furi_hal_nvm_set_fault_data(uint32_t value);

#define FURI_HAL_NVM_CRASH_THREAD_SIZE (16) /**< Thread name, terminator included. */

/** Where the last crash happened. Kept in backup RAM across the reset. */
typedef struct {
    uint32_t message; /**< Crash message address, 0 if unknown. Valid only in flash. */
    uint32_t ipsr; /**< Exception number, 0 if the crash came from a furi_check. */
    uint32_t pc; /**< Faulting PC from the thread's exception frame, 0 if none. */
    uint32_t lr; /**< LR from that frame, or the furi_check caller. */
    uint32_t cfsr; /**< SCB->CFSR at the crash. */
    uint32_t hfsr; /**< SCB->HFSR at the crash. */
    uint32_t mmfar; /**< SCB->MMFAR at the crash. */
    uint32_t bfar; /**< SCB->BFAR at the crash. */
    char thread[FURI_HAL_NVM_CRASH_THREAD_SIZE]; /**< Thread that was running. */
} FuriHalNvmCrashRecord;

/** Store the crash record; called by the crash handler with interrupts off.
 *
 * @param[in]  record  what to keep
 */
void furi_hal_nvm_store_crash_record(const FuriHalNvmCrashRecord* record);

/** Read the crash record of the last crash.
 *
 * @param[out] record  receives the record; message is the stored fault data
 *
 * @return     true if a crash was recorded since the last clear
 */
bool furi_hal_nvm_get_crash_record(FuriHalNvmCrashRecord* record);

/** Forget the crash record. */
void furi_hal_nvm_clear_crash_record(void);

void furi_hal_nvm_store_switch_pos(uint32_t pos);

uint32_t furi_hal_nvm_get_switch_pos(void);
