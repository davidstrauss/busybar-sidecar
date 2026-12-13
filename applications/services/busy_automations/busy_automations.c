#include "busy_automations_i.h"

typedef void (*BusyAutomationsMessageHandler)(
    BusyAutomations* instance,
    const BusyAutomationsMessage* message);

// Configuration

static bool busy_automations_trigger_has_actions(const BusyAutomationsTriggerConfig* trigger) {
    return (trigger->hue_scene_id[0] != '\0') ||
           (trigger->wiim_action != BusyAutomationsWiimActionNone);
}

static bool busy_automations_is_active(const BusyAutomationsConfig* config) {
    bool is_active = (config->hue_switch.action != BusyAutomationsSwitchActionNone) &&
                     (config->hue_switch.button_id[0] != '\0');

    for(size_t i = 0; (i < BusyAutomationsTriggerMax) && !is_active; ++i) {
        is_active = busy_automations_trigger_has_actions(&config->triggers[i]);
    }

    return config->is_enabled && is_active;
}

static void busy_automations_set_error(BusyAutomations* instance, const char* error) {
    if(error[0] != '\0') {
        strlcpy(instance->status.last_error, error, sizeof(instance->status.last_error));
    }
}

// Worker

static void busy_automations_worker_report_callback(
    const BusyAutomationsWorkerReport* report,
    void* context) {
    BusyAutomations* instance = context;
    furi_assert(instance);

    BusyAutomationsMessage message = {.type = BusyAutomationsMessageTypeWorkerReport};
    message.worker_report.report = *report;
    if(furi_message_queue_put(
           instance->queue, &message, furi_ms_to_ticks(BUSY_AUTOMATIONS_REPORT_PUT_MS)) !=
       FuriStatusOk) {
        FURI_LOG_W(TAG, "Worker report %d dropped", report->type);
    }
}

static void busy_automations_apply_worker(BusyAutomations* instance) {
    const bool is_wanted = busy_automations_is_active(&instance->config);

    if(is_wanted && (instance->worker == NULL)) {
        instance->worker = busy_automations_worker_alloc(
            &instance->config.hue_switch, busy_automations_worker_report_callback, instance);
    } else if(!is_wanted && (instance->worker != NULL)) {
        busy_automations_worker_free(instance->worker);
        instance->worker = NULL;
        instance->status.is_hue_stream_connected = false;
    } else if(is_wanted) {
        busy_automations_worker_set_switch(instance->worker, &instance->config.hue_switch);
    }
}

static void busy_automations_fire(BusyAutomations* instance, BusyAutomationsTrigger trigger) {
    const BusyAutomationsTriggerConfig* actions = &instance->config.triggers[trigger];

    if((instance->worker != NULL) && busy_automations_trigger_has_actions(actions)) {
        FURI_LOG_I(TAG, "Trigger %s", busy_automations_get_trigger_names()[trigger]);
        if(!busy_automations_worker_run_actions(instance->worker, actions)) {
            ++instance->status.actions_skipped;
            busy_automations_set_error(instance, "Action queue full");
            FURI_LOG_W(
                TAG,
                "Action queue full, %s dropped",
                busy_automations_get_trigger_names()[trigger]);
        }
    }
}

// Busy timer events

static void busy_automations_busy_timer_callback(const void* message, void* context) {
    furi_assert(message);
    BusyAutomations* instance = context;
    furi_assert(instance);

    const BusyTimerEvent* event = message;
    if(event->type == BusyTimerEventTypeStateChanged) {
        const BusyAutomationsMessage state = {
            .type = BusyAutomationsMessageTypeBusyState,
            .busy_state.state = event->state_changed.state,
        };
        if(furi_message_queue_put(
               instance->queue, &state, furi_ms_to_ticks(BUSY_AUTOMATIONS_EVENT_PUT_MS)) !=
           FuriStatusOk) {
            FURI_LOG_W(TAG, "Busy timer state dropped");
        }
    }
}

static void busy_automations_busy_state_handler(
    BusyAutomations* instance,
    const BusyAutomationsMessage* message) {
    const BusyTimerState previous = instance->busy_state;
    const BusyTimerState state = message->busy_state.state;
    instance->busy_state = state;

    if(state != previous) {
        if(previous == BusyTimerStateIdle) {
            busy_automations_fire(instance, BusyAutomationsTriggerSessionStart);
        }
        if(state == BusyTimerStateWork) {
            busy_automations_fire(instance, BusyAutomationsTriggerWork);
        } else if(state == BusyTimerStateRest) {
            busy_automations_fire(instance, BusyAutomationsTriggerRest);
        } else {
            busy_automations_fire(instance, BusyAutomationsTriggerSessionEnd);
        }
    }
}

// Worker reports

static void busy_automations_apply_switch(BusyAutomations* instance) {
    const BusyAutomationsSwitchAction action = instance->config.hue_switch.action;
    const bool is_idle = (instance->busy_state == BusyTimerStateIdle);

    if(action == BusyAutomationsSwitchActionStart) {
        busy_timer_start(instance->busy_timer, BUSY_AUTOMATIONS_SWITCH_PROFILE);
    } else if(action == BusyAutomationsSwitchActionStop) {
        busy_timer_stop(instance->busy_timer);
    } else if(action == BusyAutomationsSwitchActionStartStop) {
        if(is_idle) {
            busy_timer_start(instance->busy_timer, BUSY_AUTOMATIONS_SWITCH_PROFILE);
        } else {
            busy_timer_stop(instance->busy_timer);
        }
    } else if((action == BusyAutomationsSwitchActionPauseResume) && !is_idle) {
        busy_timer_toggle(instance->busy_timer);
    }

    ++instance->status.switch_presses;
}

static void busy_automations_worker_report_handler(
    BusyAutomations* instance,
    const BusyAutomationsMessage* message) {
    const BusyAutomationsWorkerReport* report = &message->worker_report.report;
    furi_check(report->type < BusyAutomationsWorkerReportTypeMax);

    if(report->type == BusyAutomationsWorkerReportTypeResult) {
        const BusyAutomationsWorkerOutcome outcome = report->result.outcome;
        if(outcome == BusyAutomationsWorkerOutcomeOk) {
            ++instance->status.actions_ok;
        } else if(outcome == BusyAutomationsWorkerOutcomeFailed) {
            ++instance->status.actions_failed;
        } else {
            ++instance->status.actions_skipped;
        }
        busy_automations_set_error(instance, report->result.error);
    } else if(report->type == BusyAutomationsWorkerReportTypeStream) {
        instance->status.is_hue_stream_connected = report->stream.is_connected;
        busy_automations_set_error(instance, report->stream.error);
    } else if(instance->worker != NULL) {
        busy_automations_apply_switch(instance);
    }
}

// API messages

static void busy_automations_get_config_handler(
    BusyAutomations* instance,
    const BusyAutomationsMessage* message) {
    *message->get_config.out = instance->config;
    api_lock_unlock(message->get_config.lock);
}

static void busy_automations_set_config_handler(
    BusyAutomations* instance,
    const BusyAutomationsMessage* message) {
    const BusyAutomationsConfig* config = message->set_config.config;
    const bool is_valid = busy_automations_is_valid_config(config);

    if(is_valid) {
        instance->config = *config;
        if(!setting_provider_save(
               instance->setting_provider, &BUSY_AUTOMATIONS_SETTINGS_ROOT, &instance->config)) {
            FURI_LOG_E(TAG, "Failed to save the configuration");
        }
    } else {
        FURI_LOG_W(TAG, "Rejected an invalid configuration");
    }

    *message->set_config.out_is_applied = is_valid;
    api_lock_unlock(message->set_config.lock);

    if(is_valid) {
        busy_automations_apply_worker(instance);
    }
}

static void busy_automations_get_status_handler(
    BusyAutomations* instance,
    const BusyAutomationsMessage* message) {
    instance->status.is_worker_running = (instance->worker != NULL);
    *message->get_status.out = instance->status;
    api_lock_unlock(message->get_status.lock);
}

static const BusyAutomationsMessageHandler busy_automations_message_handlers[] = {
    [BusyAutomationsMessageTypeBusyState] = busy_automations_busy_state_handler,
    [BusyAutomationsMessageTypeWorkerReport] = busy_automations_worker_report_handler,
    [BusyAutomationsMessageTypeGetConfig] = busy_automations_get_config_handler,
    [BusyAutomationsMessageTypeSetConfig] = busy_automations_set_config_handler,
    [BusyAutomationsMessageTypeGetStatus] = busy_automations_get_status_handler,
};

static_assert(COUNT_OF(busy_automations_message_handlers) == BusyAutomationsMessageTypeMax);

static void busy_automations_queue_callback(FuriEventLoopObject* object, void* context) {
    UNUSED(object);
    BusyAutomations* instance = context;
    furi_assert(instance);

    BusyAutomationsMessage message;
    while(furi_message_queue_get(instance->queue, &message, 0) == FuriStatusOk) {
        furi_check(message.type < BusyAutomationsMessageTypeMax);
        busy_automations_message_handlers[message.type](instance, &message);
    }
}

// Lifecycle

static void busy_automations_load_config(BusyAutomations* instance) {
    if(!setting_provider_load(
           instance->setting_provider, &BUSY_AUTOMATIONS_SETTINGS_ROOT, &instance->config) ||
       !busy_automations_is_valid_config(&instance->config)) {
        FURI_LOG_W(TAG, "Stored configuration is invalid, using defaults");
        setting_provider_reset(
            instance->setting_provider, &BUSY_AUTOMATIONS_SETTINGS_ROOT, &instance->config);
    }
}

static BusyAutomations* busy_automations_alloc(void) {
    BusyAutomations* instance = malloc(sizeof(BusyAutomations));

    instance->event_loop = furi_event_loop_alloc();
    instance->queue =
        furi_message_queue_alloc(BUSY_AUTOMATIONS_QUEUE_SIZE, sizeof(BusyAutomationsMessage));
    furi_event_loop_subscribe_message_queue(
        instance->event_loop,
        instance->queue,
        FuriEventLoopEventIn,
        busy_automations_queue_callback,
        instance);

    instance->setting_provider = setting_provider_alloc(
        BUSY_AUTOMATIONS_SETTINGS_FILE_PATH, BUSY_AUTOMATIONS_SETTINGS_VERSION, NULL, 0);
    busy_automations_load_config(instance);

    instance->busy_timer = furi_record_open(RECORD_BUSY_TIMER);
    BusyTimerRunInfo run_info;
    busy_timer_get_run_info(instance->busy_timer, &run_info);
    instance->busy_state = run_info.state;
    instance->busy_timer_subscription = furi_pubsub_subscribe(
        busy_timer_get_pubsub(instance->busy_timer),
        busy_automations_busy_timer_callback,
        instance);

    busy_automations_apply_worker(instance);

    return instance;
}

int32_t busy_automations_srv(void* arg) {
    UNUSED(arg);

    BusyAutomations* instance = busy_automations_alloc();
    furi_record_create(RECORD_BUSY_AUTOMATIONS, instance);
    furi_event_loop_run(instance->event_loop);

    return 0;
}
