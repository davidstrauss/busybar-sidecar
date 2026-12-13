#include "hue_cli_i.h"

#include <cli/args.h>
#include <hue/hue_events.h>

#define HUE_CLI_EVENTS_DURATION_DEFAULT_S (60)
#define HUE_CLI_EVENTS_DURATION_MAX_S     (3600)

static const char* hue_cli_events_or_unknown(const char* value) {
    return (value != NULL) ? value : "?";
}

static void hue_cli_events_describe_button(const cJSON* item, FuriString* out) {
    const cJSON* owner = cJSON_GetObjectItemCaseSensitive(item, "owner");

    furi_string_cat_printf(
        out,
        " event=%s device=%s",
        hue_cli_events_or_unknown(hue_events_get_button_event(item)),
        hue_cli_events_or_unknown(hue_events_get_string(owner, "rid")));
}

static void hue_cli_events_describe_rotary(const cJSON* item, FuriString* out) {
    const cJSON* rotary = cJSON_GetObjectItemCaseSensitive(item, "relative_rotary");
    const cJSON* report = cJSON_GetObjectItemCaseSensitive(rotary, "rotary_report");
    const cJSON* rotation = cJSON_GetObjectItemCaseSensitive(report, "rotation");

    furi_string_cat_printf(
        out,
        " action=%s direction=%s",
        hue_cli_events_or_unknown(hue_events_get_string(report, "action")),
        hue_cli_events_or_unknown(hue_events_get_string(rotation, "direction")));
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

static void
    hue_cli_events_item_callback(const char* container_type, const cJSON* item, void* context) {
    UNUSED(context);

    const char* type = hue_events_get_string(item, "type");
    FuriString* line = furi_string_alloc_printf(
        "%s %s %s",
        container_type,
        hue_cli_events_or_unknown(type),
        hue_cli_events_or_unknown(hue_events_get_string(item, "id")));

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

        HueEvents* events = hue_events_alloc(hue_cli_events_item_callback, NULL);
        LanHttpRequest request;
        hue_bridge_prepare_request(&instance->bridge, true, instance->headers, &request);
        request.method = "GET";
        request.path = HUE_CLIP_PATH_EVENT_STREAM;

        int http_status = 0;
        const LanHttpStatus status = lan_http_stream(
            instance->client,
            &request,
            duration_s * 1000UL,
            hue_events_feed,
            events,
            &http_status,
            instance->error);

        const uint32_t event_count = hue_events_get_item_count(events);
        if(status == LanHttpStatusOk) {
            printf("Stream stayed open; %lu events\r\n", event_count);
        } else {
            printf(
                "Stream ended: %s (HTTP %d, %lu events)\r\n",
                furi_string_get_cstr(instance->error),
                http_status,
                event_count);
        }

        hue_cli_print_heap(instance);
        hue_events_free(events);
    } while(false);
}
