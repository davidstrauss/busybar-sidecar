#include "busy_automations_worker_i.h"

#include <hue/hue_clip.h>

#define BUSY_AUTOMATIONS_STREAM_TYPE_BUTTON "button"
#define BUSY_AUTOMATIONS_STREAM_KEY_TYPE    "type"
#define BUSY_AUTOMATIONS_STREAM_KEY_ID      "id"

typedef struct {
    BusyAutomationsWorker* worker;
    bool has_data;
} BusyAutomationsStreamSession;

bool busy_automations_stream_is_wanted(const BusyAutomationsWorker* instance) {
    const BusyAutomationsSwitchConfig* config = &instance->switch_config;
    return (config->action != BusyAutomationsSwitchActionNone) && (config->button_id[0] != '\0');
}

void busy_automations_stream_reset_backoff(BusyAutomationsWorker* instance) {
    instance->stream_backoff_ms = BUSY_AUTOMATIONS_STREAM_BACKOFF_MIN_MS;
}

uint32_t busy_automations_stream_get_wait_ticks(const BusyAutomationsWorker* instance) {
    const int32_t remaining_ticks = (int32_t)(instance->stream_retry_tick - furi_get_tick());
    return (remaining_ticks > 0) ? (uint32_t)remaining_ticks : 0;
}

static void busy_automations_stream_report(
    BusyAutomationsWorker* instance,
    bool is_connected,
    const char* error) {
    if(instance->is_stream_connected == is_connected) {
        return;
    }
    instance->is_stream_connected = is_connected;

    BusyAutomationsWorkerReport report = {
        .type = BusyAutomationsWorkerReportTypeStream,
        .stream.is_connected = is_connected,
    };
    strlcpy(report.stream.error, error, sizeof(report.stream.error));
    instance->callback(&report, instance->context);
}

static bool busy_automations_stream_is_debounced(BusyAutomationsWorker* instance) {
    const uint32_t now = furi_get_tick();
    const bool is_debounced = instance->has_switched &&
                              ((now - instance->last_switch_tick) <
                               furi_ms_to_ticks(BUSY_AUTOMATIONS_SWITCH_DEBOUNCE_MS));

    if(!is_debounced) {
        instance->last_switch_tick = now;
        instance->has_switched = true;
    }

    return is_debounced;
}

static void busy_automations_stream_item_callback(
    const char* container_type,
    const cJSON* item,
    void* context) {
    UNUSED(container_type);
    BusyAutomationsWorker* instance = context;
    furi_assert(instance);

    const BusyAutomationsSwitchConfig* config = &instance->switch_config;
    const char* type = hue_events_get_string(item, BUSY_AUTOMATIONS_STREAM_KEY_TYPE);
    const char* id = hue_events_get_string(item, BUSY_AUTOMATIONS_STREAM_KEY_ID);
    const char* event = hue_events_get_button_event(item);

    const bool is_match =
        (type != NULL) && (strcmp(type, BUSY_AUTOMATIONS_STREAM_TYPE_BUTTON) == 0) &&
        (id != NULL) && (strcmp(id, config->button_id) == 0) && (event != NULL) &&
        (strcmp(event, busy_automations_get_switch_event_names()[config->event]) == 0);

    if(is_match && !busy_automations_stream_is_debounced(instance)) {
        FURI_LOG_I(TAG, "Hue switch %s", event);
        const BusyAutomationsWorkerReport report = {.type = BusyAutomationsWorkerReportTypeSwitch};
        instance->callback(&report, instance->context);
    }
}

static void
    busy_automations_stream_data_callback(const char* data, size_t data_size, void* context) {
    BusyAutomationsStreamSession* session = context;
    furi_assert(session);

    if(!session->has_data) {
        session->has_data = true;
        FURI_LOG_I(TAG, "Hue event stream open");
        busy_automations_stream_report(session->worker, true, "");
    }

    hue_events_feed(data, data_size, session->worker->events);
}

static bool busy_automations_stream_should_stop_callback(void* context) {
    BusyAutomationsWorker* instance = context;
    furi_assert(instance);
    return busy_automations_worker_is_stopping() ||
           (furi_message_queue_get_count(instance->jobs) > 0);
}

static LanHttpStatus busy_automations_stream_open(
    BusyAutomationsWorker* instance,
    BusyAutomationsStreamSession* session) {
    LanHttpRequest request;
    hue_bridge_prepare_request(&instance->bridge, true, instance->headers, &request);
    request.method = "GET";
    request.path = HUE_CLIP_PATH_EVENT_STREAM;

    instance->events = hue_events_alloc(busy_automations_stream_item_callback, instance);
    lan_http_set_should_stop_callback(
        instance->http, busy_automations_stream_should_stop_callback, instance);

    int http_status = 0;
    const LanHttpStatus status = lan_http_stream(
        instance->http,
        &request,
        BUSY_AUTOMATIONS_STREAM_DURATION_MS,
        busy_automations_stream_data_callback,
        session,
        &http_status,
        instance->error);

    lan_http_set_should_stop_callback(
        instance->http, busy_automations_worker_should_stop_callback, instance);
    hue_events_free(instance->events);
    instance->events = NULL;

    return status;
}

static void
    busy_automations_stream_schedule_retry(BusyAutomationsWorker* instance, uint32_t opened_tick) {
    const bool was_stable = (furi_get_tick() - opened_tick) >=
                            furi_ms_to_ticks(BUSY_AUTOMATIONS_STREAM_STABLE_MS);
    if(was_stable) {
        busy_automations_stream_reset_backoff(instance);
    }

    FURI_LOG_W(
        TAG,
        "Hue event stream: %s; retry in %lu ms",
        furi_string_get_cstr(instance->error),
        instance->stream_backoff_ms);
    instance->stream_retry_tick = furi_get_tick() + furi_ms_to_ticks(instance->stream_backoff_ms);
    instance->stream_backoff_ms =
        MIN(instance->stream_backoff_ms * BUSY_AUTOMATIONS_STREAM_BACKOFF_MULTIPLE,
            BUSY_AUTOMATIONS_STREAM_BACKOFF_MAX_MS);
}

void busy_automations_stream_run(BusyAutomationsWorker* instance) {
    const uint32_t opened_tick = furi_get_tick();

    if(!hue_bridge_load(&instance->bridge)) {
        furi_string_set_str(instance->error, "Hue bridge not paired");
        busy_automations_stream_report(instance, false, furi_string_get_cstr(instance->error));
        instance->stream_backoff_ms = BUSY_AUTOMATIONS_STREAM_BACKOFF_MAX_MS;
        busy_automations_stream_schedule_retry(instance, opened_tick);
    } else {
        BusyAutomationsStreamSession session = {.worker = instance};
        const LanHttpStatus status = busy_automations_stream_open(instance, &session);
        const bool is_expected_end = (status == LanHttpStatusOk) ||
                                     (status == LanHttpStatusAborted);

        busy_automations_stream_report(
            instance, false, is_expected_end ? "" : furi_string_get_cstr(instance->error));
        if(is_expected_end) {
            instance->stream_retry_tick = furi_get_tick();
        } else {
            busy_automations_stream_schedule_retry(instance, opened_tick);
        }
    }
}
