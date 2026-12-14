#include "hue_pairing.h"
#include "hue_clip.h"

#include <furi.h>
#include <cjson/cJSON.h>

#define TAG "HuePairing"

#define HUE_PAIRING_BODY              "{\"devicetype\":\"busybar#sidecar\",\"generateclientkey\":true}"
#define HUE_PAIRING_WAIT_MS           (30000UL)
#define HUE_PAIRING_RETRY_MS          (2000UL)
#define HUE_PAIRING_SLEEP_STEP_MS     (100UL)
#define HUE_PAIRING_ERROR_LINK_BUTTON (101)

typedef enum {
    HuePairingResultPaired,
    HuePairingResultWaiting,
    HuePairingResultFailed,
} HuePairingResult;

typedef struct {
    LanHttp* http;
    const HuePairingCallbacks* callbacks;
    HueBridge* bridge;
    FuriString* body;
    FuriString* headers;
    FuriString* error;
} HuePairing;

static void hue_pairing_report(HuePairing* pairing, HuePairingStep step, const char* message) {
    FURI_LOG_I(TAG, "%s", message);
    if(pairing->callbacks->progress != NULL) {
        pairing->callbacks->progress(step, message, pairing->callbacks->context);
    }
}

static bool hue_pairing_should_stop(const HuePairing* pairing) {
    return (pairing->callbacks->should_stop != NULL) &&
           pairing->callbacks->should_stop(pairing->callbacks->context);
}

static LanHttpStatus hue_pairing_send(
    HuePairing* pairing,
    const char* method,
    const char* path,
    const char* body,
    int* http_status) {
    LanHttpRequest request;
    hue_bridge_prepare_request(pairing->bridge, false, pairing->headers, &request);
    request.method = method;
    request.path = path;
    request.body = body;

    FuriString* error = furi_string_alloc();
    const LanHttpStatus status =
        lan_http_request(pairing->http, &request, http_status, pairing->body, error);
    if(status != LanHttpStatusOk) {
        furi_string_set(pairing->error, error);
    }
    furi_string_free(error);

    return status;
}

static bool hue_pairing_fetch_bridge_id(HuePairing* pairing) {
    bool success = false;
    cJSON* json = NULL;

    // The bridge id is not known yet: this first request only checks that the
    // certificate chains to a Signify Hue root. Later requests pin its CN.
    int http_status = 0;
    const LanHttpStatus status =
        hue_pairing_send(pairing, "GET", HUE_CLIP_PATH_PUBLIC_CONFIG, NULL, &http_status);

    do {
        if(status != LanHttpStatusOk) {
            furi_string_printf(
                pairing->error,
                "Cannot reach a Hue bridge: %s",
                furi_string_get_cstr(pairing->error));
            break;
        }

        json = cJSON_Parse(furi_string_get_cstr(pairing->body));
        const cJSON* bridge_id = cJSON_GetObjectItemCaseSensitive(json, "bridgeid");
        if((http_status != HUE_CLIP_HTTP_STATUS_OK) || !cJSON_IsString(bridge_id)) {
            furi_string_printf(
                pairing->error, "Unexpected answer from the bridge (HTTP %d)", http_status);
            break;
        }

        if(!hue_bridge_parse_id(bridge_id->valuestring, pairing->bridge->bridge_id)) {
            furi_string_set_str(pairing->error, "Invalid bridge id");
            break;
        }

        const cJSON* name = cJSON_GetObjectItemCaseSensitive(json, "name");
        const cJSON* sw_version = cJSON_GetObjectItemCaseSensitive(json, "swversion");
        FuriString* message = furi_string_alloc_printf(
            "Found bridge %s \"%s\", software %s",
            pairing->bridge->bridge_id,
            cJSON_IsString(name) ? name->valuestring : "?",
            cJSON_IsString(sw_version) ? sw_version->valuestring : "?");
        hue_pairing_report(pairing, HuePairingStepFound, furi_string_get_cstr(message));
        furi_string_free(message);

        success = true;
    } while(false);

    cJSON_Delete(json);
    furi_string_reset(pairing->body);

    return success;
}

static HuePairingResult hue_pairing_handle_success(HuePairing* pairing, const cJSON* success) {
    const cJSON* username = cJSON_GetObjectItemCaseSensitive(success, "username");
    const cJSON* client_key = cJSON_GetObjectItemCaseSensitive(success, "clientkey");
    HueBridge* bridge = pairing->bridge;

    if(!cJSON_IsString(username) ||
       !hue_bridge_is_valid_key(username->valuestring, sizeof(bridge->app_key))) {
        furi_string_set_str(pairing->error, "Bridge returned an invalid application key");
        return HuePairingResultFailed;
    }
    strlcpy(bridge->app_key, username->valuestring, sizeof(bridge->app_key));

    if(cJSON_IsString(client_key) &&
       hue_bridge_is_valid_key(client_key->valuestring, sizeof(bridge->client_key))) {
        strlcpy(bridge->client_key, client_key->valuestring, sizeof(bridge->client_key));
    }

    return HuePairingResultPaired;
}

static HuePairingResult hue_pairing_parse_response(HuePairing* pairing) {
    HuePairingResult result = HuePairingResultFailed;

    cJSON* json = cJSON_Parse(furi_string_get_cstr(pairing->body));
    const cJSON* first = cJSON_GetArrayItem(json, 0);
    const cJSON* success = cJSON_GetObjectItemCaseSensitive(first, "success");
    const cJSON* error = cJSON_GetObjectItemCaseSensitive(first, "error");

    if(cJSON_IsArray(json) && cJSON_IsObject(success)) {
        result = hue_pairing_handle_success(pairing, success);
    } else if(cJSON_IsArray(json) && cJSON_IsObject(error)) {
        const cJSON* type = cJSON_GetObjectItemCaseSensitive(error, "type");
        const cJSON* description = cJSON_GetObjectItemCaseSensitive(error, "description");

        if(cJSON_IsNumber(type) && (type->valueint == HUE_PAIRING_ERROR_LINK_BUTTON)) {
            result = HuePairingResultWaiting;
        } else {
            furi_string_printf(
                pairing->error,
                "Bridge refused pairing: %s",
                cJSON_IsString(description) ? description->valuestring : "(no description)");
        }
    } else {
        furi_string_set_str(pairing->error, "Unexpected pairing answer");
    }

    cJSON_Delete(json);
    furi_string_reset(pairing->body);

    return result;
}

static HuePairingResult hue_pairing_attempt(HuePairing* pairing) {
    HuePairingResult result = HuePairingResultFailed;

    int http_status = 0;
    const LanHttpStatus status =
        hue_pairing_send(pairing, "POST", HUE_CLIP_PATH_PAIR, HUE_PAIRING_BODY, &http_status);

    if(status != LanHttpStatusOk) {
        furi_string_printf(
            pairing->error, "Pairing request failed: %s", furi_string_get_cstr(pairing->error));
    } else if(http_status != HUE_CLIP_HTTP_STATUS_OK) {
        furi_string_printf(pairing->error, "Pairing request failed: HTTP %d", http_status);
    } else {
        result = hue_pairing_parse_response(pairing);
    }

    return result;
}

// Returns false if cancelled.
static bool hue_pairing_sleep(const HuePairing* pairing, uint32_t duration_ms) {
    bool is_stopped = false;

    for(uint32_t slept_ms = 0; (slept_ms < duration_ms) && !is_stopped;
        slept_ms += HUE_PAIRING_SLEEP_STEP_MS) {
        furi_delay_ms(HUE_PAIRING_SLEEP_STEP_MS);
        is_stopped = hue_pairing_should_stop(pairing);
    }

    return !is_stopped;
}

static bool hue_pairing_wait_for_link_button(HuePairing* pairing) {
    hue_pairing_report(
        pairing,
        HuePairingStepPressButton,
        "Press the round link button on top of the bridge now (within 30 seconds)");

    HuePairingResult result = HuePairingResultWaiting;
    const uint32_t started_ticks = furi_get_tick();
    bool is_cancelled = false;

    while((result == HuePairingResultWaiting) && !is_cancelled &&
          ((furi_get_tick() - started_ticks) < furi_ms_to_ticks(HUE_PAIRING_WAIT_MS))) {
        result = hue_pairing_attempt(pairing);
        if(result == HuePairingResultWaiting) {
            is_cancelled = !hue_pairing_sleep(pairing, HUE_PAIRING_RETRY_MS);
        }
    }

    if(result == HuePairingResultWaiting) {
        furi_string_set_str(
            pairing->error,
            is_cancelled ? "Cancelled" : "The link button was not pressed in time");
    }

    return result == HuePairingResultPaired;
}

bool hue_pairing_pair(
    LanHttp* http,
    const char* host,
    const HuePairingCallbacks* callbacks,
    HueBridge* out,
    FuriString* error) {
    furi_check(http);
    furi_check(host);
    furi_check(callbacks);
    furi_check(out);
    furi_check(error);

    HuePairing pairing = {
        .http = http,
        .callbacks = callbacks,
        .bridge = out,
        .body = furi_string_alloc(),
        .headers = furi_string_alloc(),
        .error = error,
    };

    furi_string_reset(error);
    memset(out, 0, sizeof(HueBridge));
    bool is_paired = false;

    if(!hue_bridge_is_valid_host(host)) {
        furi_string_set_str(error, "Not an IPv4 address");
    } else {
        strlcpy(out->host, host, sizeof(out->host));
        hue_pairing_report(&pairing, HuePairingStepConnecting, "Connecting to the bridge");
        is_paired = hue_pairing_fetch_bridge_id(&pairing) &&
                    hue_pairing_wait_for_link_button(&pairing);
    }

    if(!is_paired) {
        // Keep no half-filled secrets around.
        memset(out, 0, sizeof(HueBridge));
    }

    furi_string_free(pairing.headers);
    furi_string_free(pairing.body);

    return is_paired;
}
