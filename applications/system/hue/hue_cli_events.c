#include "hue_cli_i.h"

#include <cli/args.h>

#define HUE_CLI_EVENTS_DURATION_DEFAULT_S (60)
#define HUE_CLI_EVENTS_DURATION_MAX_S     (3600)
#define HUE_CLI_EVENTS_LINE_SIZE_MAX      (16UL * 1024UL)
#define HUE_CLI_EVENTS_DATA_PREFIX        "data:"

typedef struct {
    FuriString* line;
    bool is_line_overflow;
    uint32_t event_count;
} HueCliEvents;

static const char* hue_cli_events_get_string(const cJSON* item) {
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

static void hue_cli_events_describe_button(const cJSON* item, FuriString* out) {
    const cJSON* button = cJSON_GetObjectItemCaseSensitive(item, "button");
    const cJSON* report = cJSON_GetObjectItemCaseSensitive(button, "button_report");
    const char* event =
        hue_cli_events_get_string(cJSON_GetObjectItemCaseSensitive(report, "event"));
    if(event == NULL) {
        event = hue_cli_events_get_string(cJSON_GetObjectItemCaseSensitive(button, "last_event"));
    }

    const cJSON* owner = cJSON_GetObjectItemCaseSensitive(item, "owner");
    const char* owner_id =
        hue_cli_events_get_string(cJSON_GetObjectItemCaseSensitive(owner, "rid"));

    furi_string_cat_printf(
        out, " event=%s device=%s", event ? event : "?", owner_id ? owner_id : "?");
}

static void hue_cli_events_describe_rotary(const cJSON* item, FuriString* out) {
    const cJSON* rotary = cJSON_GetObjectItemCaseSensitive(item, "relative_rotary");
    const cJSON* report = cJSON_GetObjectItemCaseSensitive(rotary, "rotary_report");
    const cJSON* rotation = cJSON_GetObjectItemCaseSensitive(report, "rotation");
    const char* action =
        hue_cli_events_get_string(cJSON_GetObjectItemCaseSensitive(report, "action"));
    const char* direction =
        hue_cli_events_get_string(cJSON_GetObjectItemCaseSensitive(rotation, "direction"));

    furi_string_cat_printf(
        out, " action=%s direction=%s", action ? action : "?", direction ? direction : "?");
}

static void hue_cli_events_describe_light(const cJSON* item, FuriString* out) {
    const cJSON* on =
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(item, "on"), "on");
    const cJSON* brightness = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(item, "dimming"), "brightness");

    if(cJSON_IsBool(on)) {
        furi_string_cat_printf(out, " on=%s", cJSON_IsTrue(on) ? "true" : "false");
    }
    if(cJSON_IsNumber(brightness)) {
        furi_string_cat_printf(out, " brightness=%.0f", brightness->valuedouble);
    }
}

static void hue_cli_events_print_item(const char* container_type, const cJSON* item) {
    const char* type = hue_cli_events_get_string(cJSON_GetObjectItemCaseSensitive(item, "type"));
    const char* id = hue_cli_events_get_string(cJSON_GetObjectItemCaseSensitive(item, "id"));
    FuriString* line =
        furi_string_alloc_printf("%s %s %s", container_type, type ? type : "?", id ? id : "?");

    if(type != NULL) {
        if(strcmp(type, "button") == 0) {
            hue_cli_events_describe_button(item, line);
        } else if(strcmp(type, "relative_rotary") == 0) {
            hue_cli_events_describe_rotary(item, line);
        } else if((strcmp(type, "light") == 0) || (strcmp(type, "grouped_light") == 0)) {
            hue_cli_events_describe_light(item, line);
        }
    }

    printf("%s\r\n", furi_string_get_cstr(line));
    furi_string_free(line);
}

static void hue_cli_events_handle_data(HueCliEvents* events, const char* data) {
    cJSON* json = cJSON_Parse(data);

    if(!cJSON_IsArray(json)) {
        FURI_LOG_W(TAG, "Event data is not a JSON array");
    } else {
        const cJSON* container = NULL;
        cJSON_ArrayForEach(container, json) {
            const char* container_type =
                hue_cli_events_get_string(cJSON_GetObjectItemCaseSensitive(container, "type"));
            const cJSON* items = cJSON_GetObjectItemCaseSensitive(container, "data");
            const cJSON* item = NULL;

            cJSON_ArrayForEach(item, items) {
                hue_cli_events_print_item(container_type ? container_type : "?", item);
                ++events->event_count;
            }
        }
    }

    cJSON_Delete(json);
}

static void hue_cli_events_handle_line(HueCliEvents* events) {
    furi_string_trim(events->line, "\r");

    if(furi_string_start_with_str(events->line, HUE_CLI_EVENTS_DATA_PREFIX)) {
        const char* data = furi_string_get_cstr(events->line) + strlen(HUE_CLI_EVENTS_DATA_PREFIX);
        hue_cli_events_handle_data(events, data);
    }
}

static void hue_cli_events_stream_callback(const char* data, size_t data_size, void* context) {
    HueCliEvents* events = context;
    furi_assert(events);

    for(size_t i = 0; i < data_size; ++i) {
        const char c = data[i];

        if(c == '\n') {
            if(events->is_line_overflow) {
                FURI_LOG_W(TAG, "Dropped event line over %lu bytes", HUE_CLI_EVENTS_LINE_SIZE_MAX);
            } else {
                hue_cli_events_handle_line(events);
            }
            furi_string_reset(events->line);
            events->is_line_overflow = false;
        } else if(furi_string_size(events->line) >= HUE_CLI_EVENTS_LINE_SIZE_MAX) {
            events->is_line_overflow = true;
        } else if(!events->is_line_overflow) {
            furi_string_push_back(events->line, c);
        }
    }
}

static bool hue_cli_events_parse_duration(FuriString* args, uint32_t* out_duration_s) {
    bool is_valid = true;
    int duration_s = HUE_CLI_EVENTS_DURATION_DEFAULT_S;

    if(args_length(args) > 0) {
        is_valid = args_read_int_and_trim(args, &duration_s) && (duration_s > 0) &&
                   (duration_s <= HUE_CLI_EVENTS_DURATION_MAX_S);
    }

    *out_duration_s = (uint32_t)duration_s;
    return is_valid;
}

void hue_cli_command_events(HueCli* instance, FuriString* args) {
    uint32_t duration_s = 0;

    do {
        if(!hue_cli_events_parse_duration(args, &duration_s)) {
            printf("Usage: hue events [seconds], 1..%d\r\n", HUE_CLI_EVENTS_DURATION_MAX_S);
            break;
        }

        if(!hue_cli_load_bridge(instance)) {
            break;
        }

        printf(
            "Listening for %lu s. Press a Hue switch or change a light (Ctrl+C stops)\r\n",
            duration_s);

        HueCliEvents events = {.line = furi_string_alloc()};
        const HueClientRequest request = {
            .host = instance->bridge.host,
            .bridge_id = instance->bridge.bridge_id,
            .app_key = instance->bridge.app_key,
            .method = "GET",
            .path = HUE_CLI_PATH_EVENT_STREAM,
        };

        int http_status = 0;
        const HueClientStatus status = hue_client_stream(
            instance->client,
            &request,
            duration_s * 1000UL,
            hue_cli_events_stream_callback,
            &events,
            &http_status,
            instance->error);

        if(status == HueClientStatusOk) {
            printf("Stream stayed open; %lu events\r\n", events.event_count);
        } else {
            printf(
                "Stream ended: %s (HTTP %d, %lu events)\r\n",
                furi_string_get_cstr(instance->error),
                http_status,
                events.event_count);
        }

        hue_cli_print_heap(instance);
        furi_string_free(events.line);
    } while(false);
}
