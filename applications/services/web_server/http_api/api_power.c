#include "http_api.h"

#include <furi.h>

#include <power/power_service/power.h>
#include <cjson/cJSON.h>

#define TAG "HttpPower"

#define API_POWER_JSON_KEY_CHARGE_LIMIT     "charge_limit"
#define API_POWER_JSON_KEY_CHARGE_FULL_ONCE "charge_full_once"

typedef struct {
    bool has_limit;
    uint32_t limit_percent;
    bool has_full_once;
    bool is_full_once;
} ApiPowerChargingRequest;

static bool api_power_charging_parse_limit(const cJSON* item, uint32_t* out_limit_percent) {
    if(!cJSON_IsNumber(item)) {
        FURI_LOG_W(TAG, API_POWER_JSON_KEY_CHARGE_LIMIT " is not a number");
        return false;
    }

    // Compare as double so that fractions are rejected instead of truncated
    double limit = item->valuedouble;
    if((limit < POWER_CHARGE_LIMIT_MIN) || (limit > POWER_CHARGE_LIMIT_MAX) ||
       (limit != (double)(uint32_t)limit)) {
        FURI_LOG_W(TAG, API_POWER_JSON_KEY_CHARGE_LIMIT " is not an integer in range");
        return false;
    }

    *out_limit_percent = (uint32_t)limit;
    return true;
}

static bool api_power_charging_parse(const struct mg_str body, ApiPowerChargingRequest* out) {
    cJSON* json_root = cJSON_ParseWithLength(body.buf, body.len);

    bool is_valid = false;
    do {
        if(!cJSON_IsObject(json_root)) {
            FURI_LOG_W(TAG, "Request body is not a JSON object");
            break;
        }

        const cJSON* limit_item =
            cJSON_GetObjectItemCaseSensitive(json_root, API_POWER_JSON_KEY_CHARGE_LIMIT);
        const cJSON* full_once_item =
            cJSON_GetObjectItemCaseSensitive(json_root, API_POWER_JSON_KEY_CHARGE_FULL_ONCE);

        out->has_limit = (limit_item != NULL);
        out->has_full_once = (full_once_item != NULL);

        int expected_properties_count = (int)out->has_limit + (int)out->has_full_once;
        if((expected_properties_count == 0) ||
           (cJSON_GetArraySize(json_root) != expected_properties_count)) {
            FURI_LOG_W(TAG, "Request body has missing or unexpected properties");
            break;
        }

        if(out->has_limit && !api_power_charging_parse_limit(limit_item, &out->limit_percent)) {
            break;
        }

        if(out->has_full_once) {
            if(!cJSON_IsBool(full_once_item)) {
                FURI_LOG_W(TAG, API_POWER_JSON_KEY_CHARGE_FULL_ONCE " is not a boolean");
                break;
            }
            out->is_full_once = cJSON_IsTrue(full_once_item);
        }

        is_valid = true;
    } while(false);

    cJSON_Delete(json_root);
    return is_valid;
}

static void api_power_charging_get(struct mg_connection* conn) {
    PowerChargeSettings settings;

    Power* power = furi_record_open(RECORD_POWER);
    power_get_charge_settings(power, &settings);
    furi_record_close(RECORD_POWER);

    MG_REPLY_OK_BODY(
        conn,
        "{\"" API_POWER_JSON_KEY_CHARGE_LIMIT "\":%u,\"" API_POWER_JSON_KEY_CHARGE_FULL_ONCE
        "\":%s}\n",
        settings.limit_percent,
        settings.is_full_once ? "true" : "false");
}

static void api_power_charging_set(struct mg_connection* conn, struct mg_http_message* msg) {
    ApiPowerChargingRequest request = {0};
    if(!api_power_charging_parse(msg->body, &request)) {
        MG_REPLY_BAD_REQUEST(conn);
        return;
    }

    Power* power = furi_record_open(RECORD_POWER);
    if(request.has_full_once && request.is_full_once && !power_is_usb_connected(power)) {
        furi_record_close(RECORD_POWER);
        MG_REPLY_ERROR(conn, 409, "USB is not connected");
        return;
    }

    if(request.has_limit) {
        power_set_charge_limit(power, request.limit_percent);
    }
    if(request.has_full_once) {
        power_set_charge_full_once(power, request.is_full_once);
    }
    furi_record_close(RECORD_POWER);

    MG_REPLY_OK(conn);
}

static bool api_power_charging_callback(
    FuriString* path,
    HttpMethod method,
    struct mg_connection* conn,
    struct mg_http_message* msg,
    void* ctx) {
    UNUSED(ctx);
    if(!IS_HTTP_ENDPOINT(path)) return false;

    if(method == HttpMethodGet) {
        api_power_charging_get(conn);
    } else if(method == HttpMethodPost) {
        api_power_charging_set(conn, msg);
    } else {
        http_reply_405_method_not_allowed(conn, HttpMethodPost | HttpMethodGet, false);
    }

    return true;
}

static const HttpHandler handlers_power[] = {
    {
        .uri = "charging",
        .method = HttpMethodGet | HttpMethodPost,
        .type = HttpHandlerCustom,
        .on_request = api_power_charging_callback,
    },
};

typedef struct {
    HttpHandlersList_t handlers;
} ApiPowerCtx;

void* http_api_power_alloc(void) {
    ApiPowerCtx* context = malloc(sizeof(ApiPowerCtx));
    HttpHandlersList_init(context->handlers);

    for(size_t i = COUNT_OF(handlers_power); i > 0; i--) {
        http_handler_add(context->handlers, &handlers_power[i - 1]);
    }
    return context;
}

void http_api_power_free(void* ctx) {
    furi_assert(ctx);
    ApiPowerCtx* context = ctx;
    HttpHandlersList_clear(context->handlers);
    free(context);
}

bool http_api_power_callback(
    FuriString* path,
    HttpMethod method,
    struct mg_connection* conn,
    struct mg_http_message* msg,
    void* ctx) {
    ApiPowerCtx* context = ctx;
    return http_handle_request(path, method, context->handlers, conn, msg);
}
