#include "hue_events.h"

#define TAG "HueEvents"

#define HUE_EVENTS_DATA_PREFIX    "data:"
#define HUE_EVENTS_TYPE_UNKNOWN   "?"
#define HUE_EVENTS_KEY_TYPE       "type"
#define HUE_EVENTS_KEY_DATA       "data"
#define HUE_EVENTS_KEY_BUTTON     "button"
#define HUE_EVENTS_KEY_REPORT     "button_report"
#define HUE_EVENTS_KEY_EVENT      "event"
#define HUE_EVENTS_KEY_LAST_EVENT "last_event"

struct HueEvents {
    HueEventsItemCallback callback;
    void* context;
    FuriString* line;
    bool is_line_overflow;
    uint32_t item_count;
};

static void hue_events_handle_data(HueEvents* instance, const char* data) {
    cJSON* json = cJSON_Parse(data);

    if(!cJSON_IsArray(json)) {
        FURI_LOG_W(TAG, "Event data is not a JSON array");
    } else {
        const cJSON* container = NULL;
        cJSON_ArrayForEach(container, json) {
            const char* container_type = hue_events_get_string(container, HUE_EVENTS_KEY_TYPE);
            const cJSON* items = cJSON_GetObjectItemCaseSensitive(container, HUE_EVENTS_KEY_DATA);
            const cJSON* item = NULL;

            cJSON_ArrayForEach(item, items) {
                if(cJSON_IsObject(item)) {
                    ++instance->item_count;
                    instance->callback(
                        container_type ? container_type : HUE_EVENTS_TYPE_UNKNOWN,
                        item,
                        instance->context);
                }
            }
        }
    }

    cJSON_Delete(json);
}

static void hue_events_handle_line(HueEvents* instance) {
    furi_string_trim(instance->line, "\r");

    if(furi_string_start_with_str(instance->line, HUE_EVENTS_DATA_PREFIX)) {
        const char* data = furi_string_get_cstr(instance->line) + strlen(HUE_EVENTS_DATA_PREFIX);
        hue_events_handle_data(instance, data);
    }
}

HueEvents* hue_events_alloc(HueEventsItemCallback callback, void* context) {
    furi_check(callback);

    HueEvents* instance = malloc(sizeof(HueEvents));
    instance->callback = callback;
    instance->context = context;
    instance->line = furi_string_alloc();
    return instance;
}

void hue_events_free(HueEvents* instance) {
    furi_check(instance);
    furi_string_free(instance->line);
    free(instance);
}

void hue_events_reset(HueEvents* instance) {
    furi_check(instance);
    furi_string_reset(instance->line);
    instance->is_line_overflow = false;
}

void hue_events_feed(const char* data, size_t data_size, void* context) {
    HueEvents* instance = context;
    furi_check(instance);
    furi_check(data || (data_size == 0));

    for(size_t i = 0; i < data_size; ++i) {
        const char c = data[i];

        if(c == '\n') {
            if(instance->is_line_overflow) {
                FURI_LOG_W(TAG, "Dropped event line over %lu bytes", HUE_EVENTS_LINE_SIZE_MAX);
            } else {
                hue_events_handle_line(instance);
            }
            hue_events_reset(instance);
        } else if(furi_string_size(instance->line) >= HUE_EVENTS_LINE_SIZE_MAX) {
            instance->is_line_overflow = true;
        } else if(!instance->is_line_overflow) {
            furi_string_push_back(instance->line, c);
        }
    }
}

uint32_t hue_events_get_item_count(const HueEvents* instance) {
    furi_check(instance);
    return instance->item_count;
}

const char* hue_events_get_string(const cJSON* item, const char* key) {
    furi_check(key);
    const cJSON* member = cJSON_GetObjectItemCaseSensitive(item, key);
    return cJSON_IsString(member) ? member->valuestring : NULL;
}

const char* hue_events_get_button_event(const cJSON* item) {
    const cJSON* button = cJSON_GetObjectItemCaseSensitive(item, HUE_EVENTS_KEY_BUTTON);
    const cJSON* report = cJSON_GetObjectItemCaseSensitive(button, HUE_EVENTS_KEY_REPORT);

    const char* event = hue_events_get_string(report, HUE_EVENTS_KEY_EVENT);
    if(event == NULL) {
        event = hue_events_get_string(button, HUE_EVENTS_KEY_LAST_EVENT);
    }

    return event;
}
