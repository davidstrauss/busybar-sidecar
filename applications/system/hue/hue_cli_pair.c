#include "hue_cli_i.h"

#include <cli/args.h>

#define HUE_CLI_PAIR_BODY              "{\"devicetype\":\"busybar#sidecar\",\"generateclientkey\":true}"
#define HUE_CLI_PAIR_WAIT_MS           (30000UL)
#define HUE_CLI_PAIR_RETRY_MS          (2000UL)
#define HUE_CLI_PAIR_SLEEP_STEP_MS     (100UL)
#define HUE_CLI_PAIR_ERROR_LINK_BUTTON (101)

typedef enum {
    HueCliPairResultPaired,
    HueCliPairResultWaiting,
    HueCliPairResultFailed,
} HueCliPairResult;

static bool hue_cli_pair_fetch_bridge_id(HueCli* instance) {
    bool success = false;
    cJSON* json = NULL;

    // The bridge id is not known yet: this first request only checks that the
    // certificate chains to a Signify Hue root. Later requests pin its CN.
    const HueClientRequest request = {
        .host = instance->bridge.host,
        .method = "GET",
        .path = HUE_CLI_PATH_PUBLIC_CONFIG,
    };

    int http_status = 0;
    const HueClientStatus status = hue_client_request(
        instance->client, &request, &http_status, instance->body, instance->error);
    hue_cli_print_heap(instance);

    do {
        if(status != HueClientStatusOk) {
            printf("Cannot reach a Hue bridge: %s\r\n", furi_string_get_cstr(instance->error));
            break;
        }

        json = cJSON_Parse(furi_string_get_cstr(instance->body));
        const cJSON* bridge_id = cJSON_GetObjectItemCaseSensitive(json, "bridgeid");
        if((http_status != HUE_CLI_HTTP_STATUS_OK) || !cJSON_IsString(bridge_id)) {
            printf("Unexpected answer from the bridge (HTTP %d)\r\n", http_status);
            break;
        }

        if(!hue_bridge_parse_id(bridge_id->valuestring, instance->bridge.bridge_id)) {
            printf("Invalid bridge id\r\n");
            break;
        }

        const cJSON* name = cJSON_GetObjectItemCaseSensitive(json, "name");
        const cJSON* sw_version = cJSON_GetObjectItemCaseSensitive(json, "swversion");
        printf(
            "Found bridge %s \"%s\", software %s\r\n",
            instance->bridge.bridge_id,
            cJSON_IsString(name) ? name->valuestring : "?",
            cJSON_IsString(sw_version) ? sw_version->valuestring : "?");

        success = true;
    } while(false);

    cJSON_Delete(json);
    furi_string_reset(instance->body);

    return success;
}

static HueCliPairResult hue_cli_pair_handle_error(const cJSON* error) {
    HueCliPairResult result = HueCliPairResultFailed;

    const cJSON* type = cJSON_GetObjectItemCaseSensitive(error, "type");
    const cJSON* description = cJSON_GetObjectItemCaseSensitive(error, "description");

    if(cJSON_IsNumber(type) && (type->valueint == HUE_CLI_PAIR_ERROR_LINK_BUTTON)) {
        result = HueCliPairResultWaiting;
    } else {
        printf(
            "Bridge refused pairing: %s\r\n",
            cJSON_IsString(description) ? description->valuestring : "(no description)");
    }

    return result;
}

static HueCliPairResult hue_cli_pair_handle_success(HueCli* instance, const cJSON* success) {
    HueCliPairResult result = HueCliPairResultFailed;

    const cJSON* username = cJSON_GetObjectItemCaseSensitive(success, "username");
    const cJSON* client_key = cJSON_GetObjectItemCaseSensitive(success, "clientkey");
    HueBridge* bridge = &instance->bridge;

    do {
        if(!cJSON_IsString(username) ||
           !hue_bridge_is_valid_key(username->valuestring, sizeof(bridge->app_key))) {
            printf("Bridge returned an invalid application key\r\n");
            break;
        }
        strlcpy(bridge->app_key, username->valuestring, sizeof(bridge->app_key));

        if(cJSON_IsString(client_key) &&
           hue_bridge_is_valid_key(client_key->valuestring, sizeof(bridge->client_key))) {
            strlcpy(bridge->client_key, client_key->valuestring, sizeof(bridge->client_key));
        }

        result = HueCliPairResultPaired;
    } while(false);

    return result;
}

static HueCliPairResult hue_cli_pair_parse_response(HueCli* instance) {
    HueCliPairResult result = HueCliPairResultFailed;

    cJSON* json = cJSON_Parse(furi_string_get_cstr(instance->body));
    const cJSON* first = cJSON_GetArrayItem(json, 0);
    const cJSON* success = cJSON_GetObjectItemCaseSensitive(first, "success");
    const cJSON* error = cJSON_GetObjectItemCaseSensitive(first, "error");

    if(!cJSON_IsArray(json)) {
        printf("Unexpected pairing answer\r\n");
    } else if(cJSON_IsObject(success)) {
        result = hue_cli_pair_handle_success(instance, success);
    } else if(cJSON_IsObject(error)) {
        result = hue_cli_pair_handle_error(error);
    } else {
        printf("Unexpected pairing answer\r\n");
    }

    cJSON_Delete(json);
    furi_string_reset(instance->body);

    return result;
}

static HueCliPairResult hue_cli_pair_attempt(HueCli* instance) {
    HueCliPairResult result = HueCliPairResultFailed;

    const HueClientRequest request = {
        .host = instance->bridge.host,
        .bridge_id = instance->bridge.bridge_id,
        .method = "POST",
        .path = HUE_CLI_PATH_PAIR,
        .body = HUE_CLI_PAIR_BODY,
    };

    int http_status = 0;
    const HueClientStatus status = hue_client_request(
        instance->client, &request, &http_status, instance->body, instance->error);

    if(status != HueClientStatusOk) {
        printf("Pairing request failed: %s\r\n", furi_string_get_cstr(instance->error));
        hue_cli_print_heap(instance);
    } else if(http_status != HUE_CLI_HTTP_STATUS_OK) {
        printf("Pairing request failed: HTTP %d\r\n", http_status);
    } else {
        result = hue_cli_pair_parse_response(instance);
    }

    return result;
}

static bool hue_cli_pair_sleep(HueCli* instance, uint32_t duration_ms) {
    bool is_stopped = false;

    for(uint32_t slept_ms = 0; (slept_ms < duration_ms) && !is_stopped;
        slept_ms += HUE_CLI_PAIR_SLEEP_STEP_MS) {
        furi_delay_ms(HUE_CLI_PAIR_SLEEP_STEP_MS);
        is_stopped = hue_cli_should_stop(instance);
    }

    return !is_stopped;
}

static bool hue_cli_pair_wait_for_link_button(HueCli* instance) {
    printf(
        "Press the round link button on top of the bridge now. Waiting up to %lu s (Ctrl+C cancels)\r\n",
        HUE_CLI_PAIR_WAIT_MS / 1000UL);

    HueCliPairResult result = HueCliPairResultWaiting;
    const uint32_t started_ticks = furi_get_tick();
    bool is_cancelled = false;

    while((result == HueCliPairResultWaiting) && !is_cancelled &&
          ((furi_get_tick() - started_ticks) < furi_ms_to_ticks(HUE_CLI_PAIR_WAIT_MS))) {
        result = hue_cli_pair_attempt(instance);
        if(result == HueCliPairResultWaiting) {
            printf(".");
            fflush(stdout);
            is_cancelled = !hue_cli_pair_sleep(instance, HUE_CLI_PAIR_RETRY_MS);
        }
    }
    printf("\r\n");

    if(result == HueCliPairResultWaiting) {
        printf(is_cancelled ? "Cancelled\r\n" : "Link button was not pressed in time\r\n");
    }

    hue_cli_print_heap(instance);

    return result == HueCliPairResultPaired;
}

void hue_cli_command_pair(HueCli* instance, FuriString* args) {
    FuriString* host = furi_string_alloc();

    do {
        if(!args_read_string_and_trim(args, host) ||
           !hue_bridge_is_valid_host(furi_string_get_cstr(host))) {
            printf("Usage: hue pair <bridge_ip>, e.g. hue pair 192.168.1.20\r\n");
            break;
        }

        memset(&instance->bridge, 0, sizeof(HueBridge));
        strlcpy(instance->bridge.host, furi_string_get_cstr(host), sizeof(instance->bridge.host));

        if(!hue_cli_pair_fetch_bridge_id(instance)) {
            break;
        }

        if(!hue_cli_pair_wait_for_link_button(instance)) {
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

        cJSON* json = hue_cli_clip_request(instance, "GET", HUE_CLI_PATH_BRIDGE, NULL);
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
