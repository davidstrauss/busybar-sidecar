#include "busy_automations_i.h"

#include <hue/hue_bridge.h>

static const char* const busy_automations_trigger_names[] = {
    [BusyAutomationsTriggerSessionStart] = "session_start",
    [BusyAutomationsTriggerWork] = "work",
    [BusyAutomationsTriggerRest] = "rest",
    [BusyAutomationsTriggerSessionEnd] = "session_end",
};

static_assert(COUNT_OF(busy_automations_trigger_names) == BusyAutomationsTriggerMax);

static const char* const busy_automations_wiim_action_names[] = {
    [BusyAutomationsWiimActionNone] = "none",
    [BusyAutomationsWiimActionPreset] = "preset",
    [BusyAutomationsWiimActionPlay] = "play",
    [BusyAutomationsWiimActionPause] = "pause",
};

static_assert(COUNT_OF(busy_automations_wiim_action_names) == BusyAutomationsWiimActionMax);

static const char* const busy_automations_switch_event_names[] = {
    [BusyAutomationsSwitchEventInitialPress] = "initial_press",
    [BusyAutomationsSwitchEventShortRelease] = "short_release",
    [BusyAutomationsSwitchEventLongPress] = "long_press",
    [BusyAutomationsSwitchEventLongRelease] = "long_release",
};

static_assert(COUNT_OF(busy_automations_switch_event_names) == BusyAutomationsSwitchEventMax);

static const char* const busy_automations_switch_action_names[] = {
    [BusyAutomationsSwitchActionNone] = "none",
    [BusyAutomationsSwitchActionStart] = "start",
    [BusyAutomationsSwitchActionStop] = "stop",
    [BusyAutomationsSwitchActionStartStop] = "start_stop",
    [BusyAutomationsSwitchActionPauseResume] = "pause_resume",
};

static_assert(COUNT_OF(busy_automations_switch_action_names) == BusyAutomationsSwitchActionMax);

const char* const* busy_automations_get_trigger_names(void) {
    return busy_automations_trigger_names;
}

const char* const* busy_automations_get_wiim_action_names(void) {
    return busy_automations_wiim_action_names;
}

const char* const* busy_automations_get_switch_event_names(void) {
    return busy_automations_switch_event_names;
}

const char* const* busy_automations_get_switch_action_names(void) {
    return busy_automations_switch_action_names;
}

static bool busy_automations_is_valid_hue_id(const char* id, size_t id_size) {
    return (memchr(id, '\0', id_size) != NULL) &&
           ((id[0] == '\0') || hue_bridge_is_valid_resource_id(id));
}

static bool busy_automations_is_valid_trigger(const BusyAutomationsTriggerConfig* trigger) {
    const bool is_preset_valid = (trigger->wiim_preset >= BUSY_AUTOMATIONS_WIIM_PRESET_MIN) &&
                                 (trigger->wiim_preset <= BUSY_AUTOMATIONS_WIIM_PRESET_MAX);

    return busy_automations_is_valid_hue_id(
               trigger->hue_scene_id, sizeof(trigger->hue_scene_id)) &&
           (trigger->wiim_action < BusyAutomationsWiimActionMax) && is_preset_valid;
}

bool busy_automations_is_valid_config(const BusyAutomationsConfig* config) {
    furi_check(config);

    const BusyAutomationsSwitchConfig* hue_switch = &config->hue_switch;
    bool is_valid =
        busy_automations_is_valid_hue_id(hue_switch->button_id, sizeof(hue_switch->button_id)) &&
        (hue_switch->event < BusyAutomationsSwitchEventMax) &&
        (hue_switch->action < BusyAutomationsSwitchActionMax);

    for(size_t i = 0; (i < BusyAutomationsTriggerMax) && is_valid; ++i) {
        is_valid = busy_automations_is_valid_trigger(&config->triggers[i]);
    }

    return is_valid;
}

void busy_automations_send_message(
    BusyAutomations* instance,
    const BusyAutomationsMessage* message) {
    furi_check(furi_message_queue_put(instance->queue, message, FuriWaitForever) == FuriStatusOk);
}

void busy_automations_get_config(BusyAutomations* instance, BusyAutomationsConfig* out) {
    furi_check(instance);
    furi_check(out);

    const BusyAutomationsMessage message = {
        .type = BusyAutomationsMessageTypeGetConfig,
        .get_config = {.out = out, .lock = api_lock_alloc_locked()},
    };
    busy_automations_send_message(instance, &message);
    api_lock_wait_unlock_and_free(message.get_config.lock);
}

bool busy_automations_set_config(BusyAutomations* instance, const BusyAutomationsConfig* config) {
    furi_check(instance);
    furi_check(config);

    bool is_applied = false;
    const BusyAutomationsMessage message = {
        .type = BusyAutomationsMessageTypeSetConfig,
        .set_config =
            {.config = config, .out_is_applied = &is_applied, .lock = api_lock_alloc_locked()},
    };
    busy_automations_send_message(instance, &message);
    api_lock_wait_unlock_and_free(message.set_config.lock);

    return is_applied;
}

void busy_automations_get_status(BusyAutomations* instance, BusyAutomationsStatus* out) {
    furi_check(instance);
    furi_check(out);

    const BusyAutomationsMessage message = {
        .type = BusyAutomationsMessageTypeGetStatus,
        .get_status = {.out = out, .lock = api_lock_alloc_locked()},
    };
    busy_automations_send_message(instance, &message);
    api_lock_wait_unlock_and_free(message.get_status.lock);
}
