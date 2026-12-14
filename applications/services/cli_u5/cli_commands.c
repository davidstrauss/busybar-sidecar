#include "cli_command_gpio.h"
#include "cli_command_otp.h"

#include <furi_hal.h>
#include <furi_hal_nvm.h>
#include <furi_hal_flash.h>
#include <cli/cli_commands.h>
#include <cli/cli_registry.h>
#include <applications.h>

#include "cli_debug_mode.h"

void cli_command_update_debug_mode(void) {
    CliRegistry* registry = furi_record_open(RECORD_CLI);

    // Check if debug is enabled
    if(furi_hal_nvm_is_flag_set(FuriHalNvmFlagDebug)) {
        // Re-register debug commands
        cli_registry_add_command(registry, "gpio", CliCommandFlagDefault, cli_command_gpio, NULL);
        cli_registry_add_command(registry, "otp", CliCommandFlagDefault, cli_command_otp, NULL);
    } else {
        // Remove debug commands
        cli_registry_delete_command(registry, "gpio");
        cli_registry_delete_command(registry, "otp");
    }

    furi_record_close(RECORD_CLI);
}

static const char* cli_command_crash_message(uint32_t address) {
    const bool is_in_flash = (address >= (uint32_t)furi_hal_flash_get_base()) &&
                             (address < (uint32_t)furi_hal_flash_get_free_end_address());
    return is_in_flash ? (const char*)address : "(not kept)";
}

// Shows where the last crash happened; `crash clear` forgets it.
static void cli_command_crash(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(pipe);
    UNUSED(context);

    FuriHalNvmCrashRecord record;
    if(furi_string_cmp_str(args, "clear") == 0) {
        furi_hal_nvm_clear_crash_record();
        printf("Cleared\r\n");
    } else if(!furi_hal_nvm_get_crash_record(&record)) {
        printf("No crash recorded\r\n");
    } else {
        printf(
            "Last crash: %s\r\n"
            "  thread %s, exception %lu\r\n"
            "  pc 0x%08lx lr 0x%08lx\r\n"
            "  cfsr 0x%08lx hfsr 0x%08lx mmfar 0x%08lx bfar 0x%08lx\r\n",
            cli_command_crash_message(record.message),
            record.thread,
            record.ipsr,
            record.pc,
            record.lr,
            record.cfsr,
            record.hfsr,
            record.mmfar,
            record.bfar);
    }
}

static void cli_commands_init(CliRegistry* registry) {
    cli_registry_add_command(registry, "crash", CliCommandFlagDefault, cli_command_crash, NULL);

    // commands from `.fam`s
    for(size_t i = 0; i < FLIPPER_CLI_COMMANDS_COUNT; i++) {
        const FlipperInternalCommandApplication* command = &FLIPPER_CLI_COMMANDS[i];
        cli_registry_add_command_ex(
            registry, command->name, command->flags, command->callback, NULL, command->stack_size);
    }
}

void cli_on_system_start(void) {
    CliRegistry* registry = cli_registry_alloc();
    cli_commands_init(registry);
    furi_record_create(RECORD_CLI, registry);

    cli_command_update_debug_mode();
}
