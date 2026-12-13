#include "busy_automations_worker_i.h"

#include <hue/hue_clip.h>

static const char* const busy_automations_device_names[] = {
    [BusyAutomationsDeviceHue] = "Hue",
    [BusyAutomationsDeviceWiim] = "WiiM",
};

static_assert(COUNT_OF(busy_automations_device_names) == BusyAutomationsDeviceMax);

static bool busy_automations_actions_is_tick_before(uint32_t tick, uint32_t deadline_tick) {
    return (int32_t)(tick - deadline_tick) < 0;
}

static void busy_automations_actions_report(
    BusyAutomationsWorker* instance,
    BusyAutomationsDevice device,
    BusyAutomationsWorkerOutcome outcome,
    const char* detail) {
    FuriString* error = furi_string_alloc();

    if(outcome != BusyAutomationsWorkerOutcomeOk) {
        furi_string_printf(error, "%s: %s", busy_automations_device_names[device], detail);
        FURI_LOG_W(TAG, "%s", furi_string_get_cstr(error));
    } else {
        FURI_LOG_I(TAG, "%s: done", busy_automations_device_names[device]);
    }

    busy_automations_worker_report_result(instance, outcome, furi_string_get_cstr(error));
    furi_string_free(error);
}

// Returns false if the device is cooling down after a failure.
static bool
    busy_automations_actions_begin(BusyAutomationsWorker* instance, BusyAutomationsDevice device) {
    BusyAutomationsDeviceState* state = &instance->devices[device];
    const uint32_t now = furi_get_tick();
    bool can_run = true;

    if(state->is_cooling_down &&
       busy_automations_actions_is_tick_before(now, state->cooldown_until_tick)) {
        can_run = false;
    } else {
        state->is_cooling_down = false;
        if(state->has_requested) {
            const uint32_t next_tick = state->last_request_tick +
                                       furi_ms_to_ticks(BUSY_AUTOMATIONS_DEVICE_MIN_INTERVAL_MS);
            if(busy_automations_actions_is_tick_before(now, next_tick)) {
                can_run = busy_automations_worker_sleep_ticks(next_tick - now);
            }
        }
    }

    return can_run;
}

static void busy_automations_actions_end(
    BusyAutomationsWorker* instance,
    BusyAutomationsDevice device,
    bool success,
    const char* error) {
    BusyAutomationsDeviceState* state = &instance->devices[device];
    state->last_request_tick = furi_get_tick();
    state->has_requested = true;

    if(!success) {
        state->is_cooling_down = true;
        state->cooldown_until_tick =
            state->last_request_tick + furi_ms_to_ticks(BUSY_AUTOMATIONS_DEVICE_COOLDOWN_MS);
    }

    busy_automations_actions_report(
        instance,
        device,
        success ? BusyAutomationsWorkerOutcomeOk : BusyAutomationsWorkerOutcomeFailed,
        error);
}

static bool
    busy_automations_actions_recall_scene(BusyAutomationsWorker* instance, const char* scene_id) {
    bool success = false;
    char path[HUE_CLIP_PATH_RESOURCE_SIZE];
    snprintf(path, sizeof(path), "%s/%s", HUE_CLIP_PATH_SCENE, scene_id);

    LanHttpRequest request;
    hue_bridge_prepare_request(&instance->bridge, true, instance->headers, &request);
    request.method = "PUT";
    request.path = path;
    request.body = HUE_CLIP_BODY_RECALL;
    request.timeout_ms = BUSY_AUTOMATIONS_REQUEST_TIMEOUT_MS;

    int http_status = 0;
    const LanHttpStatus status =
        lan_http_request(instance->http, &request, &http_status, instance->body, instance->error);

    if((status == LanHttpStatusOk) && (http_status != HUE_CLIP_HTTP_STATUS_OK)) {
        furi_string_printf(instance->error, "HTTP %d", http_status);
    } else if(status == LanHttpStatusOk) {
        success = true;
    }

    furi_string_reset(instance->body);
    return success;
}

static void
    busy_automations_actions_run_hue(BusyAutomationsWorker* instance, const char* scene_id) {
    if(!hue_bridge_load(&instance->bridge)) {
        busy_automations_actions_report(
            instance, BusyAutomationsDeviceHue, BusyAutomationsWorkerOutcomeSkipped, "not paired");
    } else if(!busy_automations_actions_begin(instance, BusyAutomationsDeviceHue)) {
        busy_automations_actions_report(
            instance,
            BusyAutomationsDeviceHue,
            BusyAutomationsWorkerOutcomeSkipped,
            "cooling down");
    } else {
        const bool success = busy_automations_actions_recall_scene(instance, scene_id);
        busy_automations_actions_end(
            instance, BusyAutomationsDeviceHue, success, furi_string_get_cstr(instance->error));
    }
}

static bool busy_automations_actions_wiim_request(
    BusyAutomationsWorker* instance,
    WiimConfig* config,
    const BusyAutomationsTriggerConfig* actions) {
    bool success = false;

    if(actions->wiim_action == BusyAutomationsWiimActionPreset) {
        success = wiim_client_preset(instance->wiim, config, (uint32_t)actions->wiim_preset);
    } else if(actions->wiim_action == BusyAutomationsWiimActionPlay) {
        success = wiim_client_play(instance->wiim, config);
    } else if(actions->wiim_action == BusyAutomationsWiimActionPause) {
        success = wiim_client_pause(instance->wiim, config);
    } else {
        furi_crash("Unexpected WiiM action");
    }

    return success;
}

static void busy_automations_actions_run_wiim(
    BusyAutomationsWorker* instance,
    const BusyAutomationsTriggerConfig* actions) {
    WiimConfig config;

    if(!wiim_config_load(&config)) {
        busy_automations_actions_report(
            instance, BusyAutomationsDeviceWiim, BusyAutomationsWorkerOutcomeSkipped, "not set up");
    } else if(!busy_automations_actions_begin(instance, BusyAutomationsDeviceWiim)) {
        busy_automations_actions_report(
            instance,
            BusyAutomationsDeviceWiim,
            BusyAutomationsWorkerOutcomeSkipped,
            "cooling down");
    } else {
        const bool success = busy_automations_actions_wiim_request(instance, &config, actions);
        busy_automations_actions_end(
            instance, BusyAutomationsDeviceWiim, success, wiim_client_get_error(instance->wiim));
    }
}

void busy_automations_actions_run(
    BusyAutomationsWorker* instance,
    const BusyAutomationsTriggerConfig* actions) {
    if(actions->hue_scene_id[0] != '\0') {
        busy_automations_actions_run_hue(instance, actions->hue_scene_id);
    }

    if(actions->wiim_action != BusyAutomationsWiimActionNone) {
        busy_automations_actions_run_wiim(instance, actions);
    }
}
