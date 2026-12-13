#include "busy_automations_worker_i.h"

#define BUSY_AUTOMATIONS_WORKER_THREAD_NAME "BusyAutomationsWorker"

bool busy_automations_worker_is_stopping(void) {
    return (furi_thread_flags_get() & BUSY_AUTOMATIONS_WORKER_FLAG_STOP) != 0;
}

bool busy_automations_worker_sleep_ticks(uint32_t duration_ticks) {
    if(duration_ticks > 0) {
        furi_thread_flags_wait(
            BUSY_AUTOMATIONS_WORKER_FLAG_STOP, FuriFlagWaitAny | FuriFlagNoClear, duration_ticks);
    }
    return !busy_automations_worker_is_stopping();
}

void busy_automations_worker_report_result(
    BusyAutomationsWorker* instance,
    BusyAutomationsWorkerOutcome outcome,
    const char* error) {
    BusyAutomationsWorkerReport report = {
        .type = BusyAutomationsWorkerReportTypeResult,
        .result.outcome = outcome,
    };
    strlcpy(report.result.error, error, sizeof(report.result.error));
    instance->callback(&report, instance->context);
}

bool busy_automations_worker_should_stop_callback(void* context) {
    UNUSED(context);
    return busy_automations_worker_is_stopping();
}

static void busy_automations_worker_set_switch_internal(
    BusyAutomationsWorker* instance,
    const BusyAutomationsSwitchConfig* switch_config) {
    instance->switch_config = *switch_config;
    busy_automations_stream_reset_backoff(instance);
    instance->stream_retry_tick = furi_get_tick();
}

static bool busy_automations_worker_handle_job(
    BusyAutomationsWorker* instance,
    const BusyAutomationsJob* job) {
    furi_check(job->type < BusyAutomationsJobTypeMax);
    bool is_running = true;

    if(job->type == BusyAutomationsJobTypeActions) {
        busy_automations_actions_run(instance, &job->actions);
    } else if(job->type == BusyAutomationsJobTypeSetSwitch) {
        busy_automations_worker_set_switch_internal(instance, &job->switch_config);
    } else {
        is_running = false;
    }

    return is_running;
}

static int32_t busy_automations_worker_thread_callback(void* context) {
    BusyAutomationsWorker* instance = context;
    furi_assert(instance);

    bool is_running = true;
    while(is_running && !busy_automations_worker_is_stopping()) {
        BusyAutomationsJob job;
        const uint32_t wait_ticks = busy_automations_stream_is_wanted(instance) ?
                                        busy_automations_stream_get_wait_ticks(instance) :
                                        FuriWaitForever;

        if(furi_message_queue_get(instance->jobs, &job, wait_ticks) == FuriStatusOk) {
            is_running = busy_automations_worker_handle_job(instance, &job);
        } else if(busy_automations_stream_is_wanted(instance)) {
            busy_automations_stream_run(instance);
        }
    }

    FURI_LOG_I(TAG, "Stopped");
    return 0;
}

BusyAutomationsWorker* busy_automations_worker_alloc(
    const BusyAutomationsSwitchConfig* switch_config,
    BusyAutomationsWorkerReportCallback callback,
    void* context) {
    furi_check(switch_config);
    furi_check(callback);

    BusyAutomationsWorker* instance = malloc(sizeof(BusyAutomationsWorker));
    instance->callback = callback;
    instance->context = context;
    instance->jobs =
        furi_message_queue_alloc(BUSY_AUTOMATIONS_WORKER_QUEUE_SIZE, sizeof(BusyAutomationsJob));

    instance->http = lan_http_alloc();
    lan_http_set_should_stop_callback(
        instance->http, busy_automations_worker_should_stop_callback, instance);
    instance->wiim = wiim_client_alloc(instance->http, BUSY_AUTOMATIONS_REQUEST_TIMEOUT_MS);
    instance->headers = furi_string_alloc();
    instance->body = furi_string_alloc();
    instance->error = furi_string_alloc();
    busy_automations_worker_set_switch_internal(instance, switch_config);

    instance->thread = furi_thread_alloc_ex(
        BUSY_AUTOMATIONS_WORKER_THREAD_NAME,
        BUSY_AUTOMATIONS_WORKER_STACK_SIZE,
        busy_automations_worker_thread_callback,
        instance);
    furi_thread_start(instance->thread);

    FURI_LOG_I(TAG, "Started");
    return instance;
}

void busy_automations_worker_free(BusyAutomationsWorker* instance) {
    furi_check(instance);

    furi_thread_flags_set(furi_thread_get_id(instance->thread), BUSY_AUTOMATIONS_WORKER_FLAG_STOP);
    const BusyAutomationsJob stop = {.type = BusyAutomationsJobTypeStop};
    furi_check(furi_message_queue_put(instance->jobs, &stop, FuriWaitForever) == FuriStatusOk);
    furi_thread_join(instance->thread);
    furi_thread_free(instance->thread);

    furi_string_free(instance->error);
    furi_string_free(instance->body);
    furi_string_free(instance->headers);
    wiim_client_free(instance->wiim);
    lan_http_free(instance->http);
    furi_message_queue_free(instance->jobs);

    memset(&instance->bridge, 0, sizeof(HueBridge));
    free(instance);
}

bool busy_automations_worker_run_actions(
    BusyAutomationsWorker* instance,
    const BusyAutomationsTriggerConfig* actions) {
    furi_check(instance);
    furi_check(actions);

    BusyAutomationsJob job = {.type = BusyAutomationsJobTypeActions};
    job.actions = *actions;
    return furi_message_queue_put(instance->jobs, &job, 0) == FuriStatusOk;
}

void busy_automations_worker_set_switch(
    BusyAutomationsWorker* instance,
    const BusyAutomationsSwitchConfig* switch_config) {
    furi_check(instance);
    furi_check(switch_config);

    BusyAutomationsJob job = {.type = BusyAutomationsJobTypeSetSwitch};
    job.switch_config = *switch_config;
    furi_check(furi_message_queue_put(instance->jobs, &job, FuriWaitForever) == FuriStatusOk);
}
