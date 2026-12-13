#include "http_api.h"

#include <furi.h>

#include <busy_automations/busy_automations.h>
#include <hue/hue_bridge.h>
#include <wiim/wiim_config.h>
#include <cjson/cJSON.h>

#define TAG "HttpAutomations"

#define API_AUTOMATIONS_KEY_ENABLED     "enabled"
#define API_AUTOMATIONS_KEY_TRIGGERS    "triggers"
#define API_AUTOMATIONS_KEY_HUE_SWITCH  "hue_switch"
#define API_AUTOMATIONS_KEY_HUE_SCENE   "hue_scene"
#define API_AUTOMATIONS_KEY_WIIM        "wiim"
#define API_AUTOMATIONS_KEY_WIIM_PRESET "wiim_preset"
#define API_AUTOMATIONS_KEY_BUTTON_ID   "button_id"
#define API_AUTOMATIONS_KEY_EVENT       "event"
#define API_AUTOMATIONS_KEY_ACTION      "action"

#define API_AUTOMATIONS_KEY_HUE_PAIRED       "hue_paired"
#define API_AUTOMATIONS_KEY_WIIM_CONFIGURED  "wiim_configured"
#define API_AUTOMATIONS_KEY_WORKER_RUNNING   "worker_running"
#define API_AUTOMATIONS_KEY_STREAM_CONNECTED "hue_stream_connected"
#define API_AUTOMATIONS_KEY_ACTIONS_OK       "actions_ok"
#define API_AUTOMATIONS_KEY_ACTIONS_FAILED   "actions_failed"
#define API_AUTOMATIONS_KEY_ACTIONS_SKIPPED  "actions_skipped"
#define API_AUTOMATIONS_KEY_SWITCH_PRESSES   "switch_presses"
#define API_AUTOMATIONS_KEY_LAST_ERROR       "last_error"

static const char* const api_automations_root_keys[] = {
    API_AUTOMATIONS_KEY_ENABLED,
    API_AUTOMATIONS_KEY_TRIGGERS,
    API_AUTOMATIONS_KEY_HUE_SWITCH,
};

static const char* const api_automations_trigger_keys[] = {
    API_AUTOMATIONS_KEY_HUE_SCENE,
    API_AUTOMATIONS_KEY_WIIM,
    API_AUTOMATIONS_KEY_WIIM_PRESET,
};

static const char* const api_automations_switch_keys[] = {
    API_AUTOMATIONS_KEY_BUTTON_ID,
    API_AUTOMATIONS_KEY_EVENT,
    API_AUTOMATIONS_KEY_ACTION,
};

// Request parsing

static bool
    api_automations_has_only_keys(const cJSON* object, const char* const* keys, size_t keys_count) {
    bool is_valid = cJSON_IsObject(object);
    const cJSON* child = NULL;

    cJSON_ArrayForEach(child, object) {
        bool is_known = false;
        for(size_t i = 0; (i < keys_count) && !is_known; ++i) {
            is_known = (strcmp(child->string, keys[i]) == 0);
        }
        if(!is_known) {
            FURI_LOG_W(TAG, "Unknown property: %s", child->string);
            is_valid = false;
        }
    }

    return is_valid;
}

static bool api_automations_parse_name(
    const cJSON* item,
    const char* const* names,
    size_t names_count,
    uint32_t* out_index) {
    bool is_found = false;

    if(cJSON_IsString(item)) {
        for(size_t i = 0; (i < names_count) && !is_found; ++i) {
            if(strcmp(item->valuestring, names[i]) == 0) {
                *out_index = (uint32_t)i;
                is_found = true;
            }
        }
    }

    if(!is_found) {
        FURI_LOG_W(TAG, "%s is not one of the allowed names", item->string);
    }

    return is_found;
}

static bool api_automations_parse_hue_id(const cJSON* item, char* out, size_t out_size) {
    const bool is_valid =
        cJSON_IsString(item) &&
        ((item->valuestring[0] == '\0') || ((strlen(item->valuestring) < out_size) &&
                                            hue_bridge_is_valid_resource_id(item->valuestring)));

    if(is_valid) {
        strlcpy(out, item->valuestring, out_size);
    } else {
        FURI_LOG_W(TAG, "%s is not empty or a lowercase Hue resource id", item->string);
    }

    return is_valid;
}

static bool api_automations_parse_preset(const cJSON* item, int* out) {
    // Compare as double so that fractions are rejected instead of truncated
    const bool is_valid = cJSON_IsNumber(item) &&
                          (item->valuedouble >= BUSY_AUTOMATIONS_WIIM_PRESET_MIN) &&
                          (item->valuedouble <= BUSY_AUTOMATIONS_WIIM_PRESET_MAX) &&
                          (item->valuedouble == (double)(int)item->valuedouble);

    if(is_valid) {
        *out = (int)item->valuedouble;
    } else {
        FURI_LOG_W(TAG, API_AUTOMATIONS_KEY_WIIM_PRESET " is not an integer in range");
    }

    return is_valid;
}

static bool
    api_automations_parse_trigger(const cJSON* object, BusyAutomationsTriggerConfig* inout) {
    bool is_valid = api_automations_has_only_keys(
        object, api_automations_trigger_keys, COUNT_OF(api_automations_trigger_keys));

    const cJSON* scene = cJSON_GetObjectItemCaseSensitive(object, API_AUTOMATIONS_KEY_HUE_SCENE);
    const cJSON* wiim = cJSON_GetObjectItemCaseSensitive(object, API_AUTOMATIONS_KEY_WIIM);
    const cJSON* preset =
        cJSON_GetObjectItemCaseSensitive(object, API_AUTOMATIONS_KEY_WIIM_PRESET);
    uint32_t wiim_action = inout->wiim_action;

    if(is_valid && (scene != NULL)) {
        is_valid =
            api_automations_parse_hue_id(scene, inout->hue_scene_id, sizeof(inout->hue_scene_id));
    }
    if(is_valid && (wiim != NULL)) {
        is_valid = api_automations_parse_name(
            wiim,
            busy_automations_get_wiim_action_names(),
            BusyAutomationsWiimActionMax,
            &wiim_action);
        inout->wiim_action = (BusyAutomationsWiimAction)wiim_action;
    }
    if(is_valid && (preset != NULL)) {
        is_valid = api_automations_parse_preset(preset, &inout->wiim_preset);
    }

    return is_valid;
}

static bool api_automations_parse_triggers(const cJSON* object, BusyAutomationsConfig* inout) {
    const char* const* names = busy_automations_get_trigger_names();
    bool is_valid = api_automations_has_only_keys(object, names, BusyAutomationsTriggerMax);

    for(size_t i = 0; (i < BusyAutomationsTriggerMax) && is_valid; ++i) {
        const cJSON* trigger = cJSON_GetObjectItemCaseSensitive(object, names[i]);
        if(trigger != NULL) {
            is_valid = api_automations_parse_trigger(trigger, &inout->triggers[i]);
        }
    }

    return is_valid;
}

static bool api_automations_parse_switch(const cJSON* object, BusyAutomationsSwitchConfig* inout) {
    bool is_valid = api_automations_has_only_keys(
        object, api_automations_switch_keys, COUNT_OF(api_automations_switch_keys));

    const cJSON* button = cJSON_GetObjectItemCaseSensitive(object, API_AUTOMATIONS_KEY_BUTTON_ID);
    const cJSON* event = cJSON_GetObjectItemCaseSensitive(object, API_AUTOMATIONS_KEY_EVENT);
    const cJSON* action = cJSON_GetObjectItemCaseSensitive(object, API_AUTOMATIONS_KEY_ACTION);
    uint32_t event_index = inout->event;
    uint32_t action_index = inout->action;

    if(is_valid && (button != NULL)) {
        is_valid =
            api_automations_parse_hue_id(button, inout->button_id, sizeof(inout->button_id));
    }
    if(is_valid && (event != NULL)) {
        is_valid = api_automations_parse_name(
            event,
            busy_automations_get_switch_event_names(),
            BusyAutomationsSwitchEventMax,
            &event_index);
        inout->event = (BusyAutomationsSwitchEvent)event_index;
    }
    if(is_valid && (action != NULL)) {
        is_valid = api_automations_parse_name(
            action,
            busy_automations_get_switch_action_names(),
            BusyAutomationsSwitchActionMax,
            &action_index);
        inout->action = (BusyAutomationsSwitchAction)action_index;
    }

    return is_valid;
}

// Merges the properties present in the body into inout.
static bool api_automations_parse(const struct mg_str body, BusyAutomationsConfig* inout) {
    cJSON* json = cJSON_ParseWithLength(body.buf, body.len);
    bool is_valid = false;

    do {
        if(!api_automations_has_only_keys(
               json, api_automations_root_keys, COUNT_OF(api_automations_root_keys)) ||
           (cJSON_GetArraySize(json) == 0)) {
            FURI_LOG_W(TAG, "Request body is not a non-empty object with known properties");
            break;
        }

        const cJSON* enabled = cJSON_GetObjectItemCaseSensitive(json, API_AUTOMATIONS_KEY_ENABLED);
        const cJSON* triggers =
            cJSON_GetObjectItemCaseSensitive(json, API_AUTOMATIONS_KEY_TRIGGERS);
        const cJSON* hue_switch =
            cJSON_GetObjectItemCaseSensitive(json, API_AUTOMATIONS_KEY_HUE_SWITCH);

        if(enabled != NULL) {
            if(!cJSON_IsBool(enabled)) {
                FURI_LOG_W(TAG, API_AUTOMATIONS_KEY_ENABLED " is not a boolean");
                break;
            }
            inout->is_enabled = cJSON_IsTrue(enabled);
        }
        if((triggers != NULL) && !api_automations_parse_triggers(triggers, inout)) {
            break;
        }
        if((hue_switch != NULL) && !api_automations_parse_switch(hue_switch, &inout->hue_switch)) {
            break;
        }

        is_valid = true;
    } while(false);

    cJSON_Delete(json);
    return is_valid;
}

// Response building

static cJSON* api_automations_trigger_to_json(const BusyAutomationsTriggerConfig* trigger) {
    cJSON* json = cJSON_CreateObject();
    cJSON_AddStringToObject(json, API_AUTOMATIONS_KEY_HUE_SCENE, trigger->hue_scene_id);
    cJSON_AddStringToObject(
        json,
        API_AUTOMATIONS_KEY_WIIM,
        busy_automations_get_wiim_action_names()[trigger->wiim_action]);
    cJSON_AddNumberToObject(json, API_AUTOMATIONS_KEY_WIIM_PRESET, trigger->wiim_preset);
    return json;
}

static cJSON* api_automations_config_to_json(const BusyAutomationsConfig* config) {
    cJSON* json = cJSON_CreateObject();
    cJSON_AddBoolToObject(json, API_AUTOMATIONS_KEY_ENABLED, config->is_enabled);

    cJSON* triggers = cJSON_AddObjectToObject(json, API_AUTOMATIONS_KEY_TRIGGERS);
    for(size_t i = 0; i < BusyAutomationsTriggerMax; ++i) {
        cJSON_AddItemToObject(
            triggers,
            busy_automations_get_trigger_names()[i],
            api_automations_trigger_to_json(&config->triggers[i]));
    }

    const BusyAutomationsSwitchConfig* hue_switch = &config->hue_switch;
    cJSON* switch_json = cJSON_AddObjectToObject(json, API_AUTOMATIONS_KEY_HUE_SWITCH);
    cJSON_AddStringToObject(switch_json, API_AUTOMATIONS_KEY_BUTTON_ID, hue_switch->button_id);
    cJSON_AddStringToObject(
        switch_json,
        API_AUTOMATIONS_KEY_EVENT,
        busy_automations_get_switch_event_names()[hue_switch->event]);
    cJSON_AddStringToObject(
        switch_json,
        API_AUTOMATIONS_KEY_ACTION,
        busy_automations_get_switch_action_names()[hue_switch->action]);

    return json;
}

static bool api_automations_is_hue_paired(void) {
    HueBridge bridge;
    const bool is_paired = hue_bridge_load(&bridge);
    memset(&bridge, 0, sizeof(HueBridge));
    return is_paired;
}

static cJSON* api_automations_status_to_json(const BusyAutomationsStatus* status) {
    WiimConfig wiim_config;

    cJSON* json = cJSON_CreateObject();
    cJSON_AddBoolToObject(json, API_AUTOMATIONS_KEY_HUE_PAIRED, api_automations_is_hue_paired());
    cJSON_AddBoolToObject(
        json, API_AUTOMATIONS_KEY_WIIM_CONFIGURED, wiim_config_load(&wiim_config));
    cJSON_AddBoolToObject(json, API_AUTOMATIONS_KEY_WORKER_RUNNING, status->is_worker_running);
    cJSON_AddBoolToObject(
        json, API_AUTOMATIONS_KEY_STREAM_CONNECTED, status->is_hue_stream_connected);
    cJSON_AddNumberToObject(json, API_AUTOMATIONS_KEY_ACTIONS_OK, status->actions_ok);
    cJSON_AddNumberToObject(json, API_AUTOMATIONS_KEY_ACTIONS_FAILED, status->actions_failed);
    cJSON_AddNumberToObject(json, API_AUTOMATIONS_KEY_ACTIONS_SKIPPED, status->actions_skipped);
    cJSON_AddNumberToObject(json, API_AUTOMATIONS_KEY_SWITCH_PRESSES, status->switch_presses);
    cJSON_AddStringToObject(json, API_AUTOMATIONS_KEY_LAST_ERROR, status->last_error);
    return json;
}

static void api_automations_reply_json(struct mg_connection* conn, cJSON* json) {
    char* text = cJSON_PrintUnformatted(json);
    MG_REPLY_OK_BODY(conn, "%s\n", text);
    cJSON_free(text);
    cJSON_Delete(json);
}

// Handlers

static void api_automations_get(struct mg_connection* conn) {
    BusyAutomationsConfig config;

    BusyAutomations* automations = furi_record_open(RECORD_BUSY_AUTOMATIONS);
    busy_automations_get_config(automations, &config);
    furi_record_close(RECORD_BUSY_AUTOMATIONS);

    api_automations_reply_json(conn, api_automations_config_to_json(&config));
}

static void api_automations_put(struct mg_connection* conn, struct mg_http_message* msg) {
    BusyAutomationsConfig config;

    BusyAutomations* automations = furi_record_open(RECORD_BUSY_AUTOMATIONS);
    busy_automations_get_config(automations, &config);

    const bool is_applied = api_automations_parse(msg->body, &config) &&
                            busy_automations_set_config(automations, &config);
    furi_record_close(RECORD_BUSY_AUTOMATIONS);

    if(is_applied) {
        MG_REPLY_OK(conn);
    } else {
        MG_REPLY_BAD_REQUEST(conn);
    }
}

static bool api_automations_config_callback(
    FuriString* path,
    HttpMethod method,
    struct mg_connection* conn,
    struct mg_http_message* msg,
    void* ctx) {
    UNUSED(ctx);
    if(!IS_HTTP_ENDPOINT(path)) return false;

    if(method == HttpMethodGet) {
        api_automations_get(conn);
    } else if(method == HttpMethodPut) {
        api_automations_put(conn, msg);
    } else {
        http_reply_405_method_not_allowed(conn, HttpMethodGet | HttpMethodPut, false);
    }

    return true;
}

static bool api_automations_status_callback(
    FuriString* path,
    HttpMethod method,
    struct mg_connection* conn,
    struct mg_http_message* msg,
    void* ctx) {
    UNUSED(method);
    UNUSED(msg);
    UNUSED(ctx);
    if(!IS_HTTP_ENDPOINT(path)) return false;

    BusyAutomationsStatus status;
    BusyAutomations* automations = furi_record_open(RECORD_BUSY_AUTOMATIONS);
    busy_automations_get_status(automations, &status);
    furi_record_close(RECORD_BUSY_AUTOMATIONS);

    api_automations_reply_json(conn, api_automations_status_to_json(&status));
    return true;
}

static const HttpHandler handlers_automations[] = {
    {
        .uri = "status",
        .method = HttpMethodGet,
        .type = HttpHandlerCustom,
        .on_request = api_automations_status_callback,
    },
    {
        .uri = "",
        .method = HttpMethodGet | HttpMethodPut,
        .type = HttpHandlerCustom,
        .on_request = api_automations_config_callback,
    },
};

typedef struct {
    HttpHandlersList_t handlers;
} ApiAutomationsCtx;

void* http_api_automations_alloc(void) {
    ApiAutomationsCtx* context = malloc(sizeof(ApiAutomationsCtx));
    HttpHandlersList_init(context->handlers);

    for(size_t i = COUNT_OF(handlers_automations); i > 0; i--) {
        http_handler_add(context->handlers, &handlers_automations[i - 1]);
    }
    return context;
}

void http_api_automations_free(void* ctx) {
    furi_assert(ctx);
    ApiAutomationsCtx* context = ctx;
    HttpHandlersList_clear(context->handlers);
    free(context);
}

bool http_api_automations_callback(
    FuriString* path,
    HttpMethod method,
    struct mg_connection* conn,
    struct mg_http_message* msg,
    void* ctx) {
    ApiAutomationsCtx* context = ctx;
    return http_handle_request(path, method, context->handlers, conn, msg);
}
