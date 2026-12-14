#include "hue_cli_i.h"

#include <cli/args.h>
#include <hue/hue_pairing.h>

static void
    hue_cli_pair_progress_callback(HuePairingStep step, const char* message, void* context) {
    UNUSED(context);
    printf("%s%s\r\n", message, (step == HuePairingStepPressButton) ? " (Ctrl+C cancels)" : "");
    fflush(stdout);
}

static bool hue_cli_pair_should_stop_callback(void* context) {
    return hue_cli_should_stop(context);
}

void hue_cli_command_pair(HueCli* instance, FuriString* args) {
    FuriString* host = furi_string_alloc();

    do {
        if(!args_read_string_and_trim(args, host) ||
           !hue_bridge_is_valid_host(furi_string_get_cstr(host))) {
            printf("Usage: hue pair <bridge_ip>, e.g. hue pair 192.168.1.20\r\n");
            break;
        }

        const HuePairingCallbacks callbacks = {
            .progress = hue_cli_pair_progress_callback,
            .should_stop = hue_cli_pair_should_stop_callback,
            .context = instance,
        };
        const bool is_paired = hue_pairing_pair(
            instance->client,
            furi_string_get_cstr(host),
            &callbacks,
            &instance->bridge,
            instance->error);
        hue_cli_print_heap(instance);

        if(!is_paired) {
            printf("Pairing failed: %s\r\n", furi_string_get_cstr(instance->error));
            break;
        }

        if(!hue_bridge_save(&instance->bridge)) {
            printf("Paired, but failed to store the key on the SD card\r\n");
            break;
        }

        printf(
            "Paired with bridge %s at %s. Key stored on the SD card.\r\n",
            instance->bridge.bridge_id,
            instance->bridge.host);
    } while(false);

    furi_string_free(host);
}

void hue_cli_command_status(HueCli* instance, FuriString* args) {
    UNUSED(args);

    do {
        if(!hue_cli_load_bridge(instance)) {
            break;
        }

        printf(
            "Bridge %s at %s, application key stored (%zu chars)\r\n",
            instance->bridge.bridge_id,
            instance->bridge.host,
            strlen(instance->bridge.app_key));

        cJSON* json = hue_cli_clip_request(instance, "GET", HUE_CLIP_PATH_BRIDGE, NULL);
        if(json == NULL) {
            break;
        }

        const cJSON* bridge =
            cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(json, "data"), 0);
        const cJSON* bridge_id = cJSON_GetObjectItemCaseSensitive(bridge, "bridge_id");

        printf(
            "OK: CLIP v2 answered over TLS verified against the Hue root CA with CN %s (bridge reports %s)\r\n",
            instance->bridge.bridge_id,
            cJSON_IsString(bridge_id) ? bridge_id->valuestring : "?");

        cJSON_Delete(json);
    } while(false);
}

void hue_cli_command_unpair(HueCli* instance, FuriString* args) {
    UNUSED(instance);
    UNUSED(args);

    if(hue_bridge_remove()) {
        printf(
            "Forgotten. Also remove \"busybar#sidecar\" in the Hue app if you no longer need it.\r\n");
    } else {
        printf("Failed to remove the stored pairing\r\n");
    }
}
