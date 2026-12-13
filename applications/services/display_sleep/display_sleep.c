#include "display_sleep_i.h"

typedef DisplaySleepAction (*DisplaySleepMessageHandler)(
    DisplaySleep* instance,
    const DisplaySleepMessage* message,
    uint32_t now_ms);

static const char* display_sleep_timeout_names[] = {
    [DisplaySleepTimeout15s] = "15 s",
    [DisplaySleepTimeout30s] = "30 s",
    [DisplaySleepTimeout1min] = "1 min",
    [DisplaySleepTimeout5min] = "5 min",
    [DisplaySleepTimeoutNever] = "Never",
};

static_assert(COUNT_OF(display_sleep_timeout_names) == DisplaySleepTimeoutMax);

static const uint32_t display_sleep_timeout_ms[] = {
    [DisplaySleepTimeout15s] = 15UL * 1000UL,
    [DisplaySleepTimeout30s] = 30UL * 1000UL,
    [DisplaySleepTimeout1min] = 60UL * 1000UL,
    [DisplaySleepTimeout5min] = 5UL * 60UL * 1000UL,
    [DisplaySleepTimeoutNever] = DISPLAY_SLEEP_TRACKER_TIMEOUT_NEVER_MS,
};

static_assert(COUNT_OF(display_sleep_timeout_ms) == DisplaySleepTimeoutMax);

static void display_sleep_send_message(
    DisplaySleep* instance,
    const DisplaySleepMessage* message,
    uint32_t timeout_ms) {
    const FuriStatus status =
        furi_message_queue_put(instance->queue, message, furi_ms_to_ticks(timeout_ms));
    if(status != FuriStatusOk) {
        FURI_LOG_D(TAG, "Message %d dropped", message->type);
    }
}

static void display_sleep_input_callback(const void* message, void* context) {
    furi_assert(message);
    DisplaySleep* instance = context;
    furi_assert(instance);

    const DisplaySleepMessage activity = {.type = DisplaySleepMessageTypeActivity};
    display_sleep_send_message(instance, &activity, DISPLAY_SLEEP_ACTIVITY_PUT_MS);
}

static void display_sleep_busy_timer_callback(const void* message, void* context) {
    furi_assert(message);
    DisplaySleep* instance = context;
    furi_assert(instance);

    const BusyTimerEvent* event = message;
    const bool is_phase_change = (event->type == BusyTimerEventTypeStateChanged) ||
                                 (event->type == BusyTimerEventTypeIntervalEnded);

    if(is_phase_change) {
        const DisplaySleepMessage wake = {.type = DisplaySleepMessageTypeBusyTimerEvent};
        display_sleep_send_message(instance, &wake, DISPLAY_SLEEP_ACTIVITY_PUT_MS);
    }
}

static void display_sleep_apply_action(DisplaySleep* instance, DisplaySleepAction action) {
    if(action == DisplaySleepActionSleep) {
        FURI_LOG_D(TAG, "Back display off");
        back_display_sleep_mode(instance->back_display, true);
    } else if(action == DisplaySleepActionWake) {
        FURI_LOG_D(TAG, "Back display on");
        back_display_sleep_mode(instance->back_display, false);
    }
}

static void display_sleep_schedule_timer(DisplaySleep* instance, uint32_t now_ms) {
    const uint32_t delay_ms = display_sleep_tracker_get_delay_ms(&instance->tracker, now_ms);

    if(delay_ms == DISPLAY_SLEEP_TRACKER_NO_DELAY) {
        furi_event_loop_timer_stop(instance->timer);
    } else {
        furi_event_loop_timer_start(
            instance->timer, furi_ms_to_ticks(MAX(delay_ms, DISPLAY_SLEEP_TIMER_MIN_DELAY_MS)));
    }
}

static DisplaySleepTimeout display_sleep_load_timeout(DisplaySleep* instance) {
    DisplaySleepSettings settings;
    setting_provider_load(instance->setting_provider, &DISPLAY_SLEEP_SETTINGS_ROOT, &settings);
    return settings.timeout;
}

static void display_sleep_save_timeout(DisplaySleep* instance, DisplaySleepTimeout timeout) {
    const DisplaySleepSettings settings = {.timeout = timeout};
    setting_provider_save(instance->setting_provider, &DISPLAY_SLEEP_SETTINGS_ROOT, &settings);
}

static DisplaySleepAction display_sleep_activity_handler(
    DisplaySleep* instance,
    const DisplaySleepMessage* message,
    uint32_t now_ms) {
    UNUSED(message);
    return display_sleep_tracker_on_activity(&instance->tracker, now_ms);
}

static DisplaySleepAction display_sleep_busy_timer_event_handler(
    DisplaySleep* instance,
    const DisplaySleepMessage* message,
    uint32_t now_ms) {
    UNUSED(message);
    return display_sleep_tracker_on_wake_hold(
        &instance->tracker, now_ms, DISPLAY_SLEEP_WAKE_HOLD_MS);
}

static DisplaySleepAction display_sleep_set_timeout_handler(
    DisplaySleep* instance,
    const DisplaySleepMessage* message,
    uint32_t now_ms) {
    const DisplaySleepTimeout timeout = message->set_timeout.timeout;

    furi_state_set(instance->state, &timeout);
    display_sleep_save_timeout(instance, timeout);

    const DisplaySleepAction action = display_sleep_tracker_set_timeout(
        &instance->tracker, display_sleep_timeout_ms[timeout], now_ms);

    api_lock_unlock(message->set_timeout.lock);
    return action;
}

static const DisplaySleepMessageHandler display_sleep_message_handlers[] = {
    [DisplaySleepMessageTypeActivity] = display_sleep_activity_handler,
    [DisplaySleepMessageTypeBusyTimerEvent] = display_sleep_busy_timer_event_handler,
    [DisplaySleepMessageTypeSetTimeout] = display_sleep_set_timeout_handler,
};

static_assert(COUNT_OF(display_sleep_message_handlers) == DisplaySleepMessageTypeMax);

static void display_sleep_queue_callback(FuriEventLoopObject* object, void* context) {
    UNUSED(object);
    DisplaySleep* instance = context;
    furi_assert(instance);

    DisplaySleepMessage message;
    while(furi_message_queue_get(instance->queue, &message, 0) == FuriStatusOk) {
        furi_check(message.type < DisplaySleepMessageTypeMax);

        const uint32_t now_ms = furi_get_tick();
        display_sleep_apply_action(
            instance, display_sleep_message_handlers[message.type](instance, &message, now_ms));
        display_sleep_schedule_timer(instance, now_ms);
    }
}

static void display_sleep_timer_callback(void* context) {
    DisplaySleep* instance = context;
    furi_assert(instance);

    const uint32_t now_ms = furi_get_tick();
    display_sleep_apply_action(
        instance, display_sleep_tracker_on_tick(&instance->tracker, now_ms));
    display_sleep_schedule_timer(instance, now_ms);
}

static DisplaySleep* display_sleep_alloc(void) {
    DisplaySleep* instance = malloc(sizeof(DisplaySleep));

    instance->event_loop = furi_event_loop_alloc();
    instance->queue =
        furi_message_queue_alloc(DISPLAY_SLEEP_QUEUE_SIZE, sizeof(DisplaySleepMessage));
    furi_event_loop_subscribe_message_queue(
        instance->event_loop,
        instance->queue,
        FuriEventLoopEventIn,
        display_sleep_queue_callback,
        instance);
    instance->timer = furi_event_loop_timer_alloc(
        instance->event_loop, display_sleep_timer_callback, FuriEventLoopTimerTypeOnce, instance);

    instance->back_display = furi_record_open(RECORD_BACK_DISPLAY);
    instance->setting_provider = setting_provider_alloc(
        DISPLAY_SLEEP_SETTINGS_FILE_PATH, DISPLAY_SLEEP_SETTINGS_VERSION, NULL, 0);

    const DisplaySleepTimeout timeout = display_sleep_load_timeout(instance);
    instance->state = furi_state_alloc(sizeof(DisplaySleepTimeout));
    furi_state_set(instance->state, &timeout);

    const uint32_t now_ms = furi_get_tick();
    display_sleep_tracker_init(&instance->tracker, display_sleep_timeout_ms[timeout], now_ms);
    display_sleep_schedule_timer(instance, now_ms);

    FuriPubSub* input_events = furi_record_open(RECORD_INPUT_EVENTS);
    furi_pubsub_subscribe(input_events, display_sleep_input_callback, instance);

    const BusyTimer* busy_timer = furi_record_open(RECORD_BUSY_TIMER);
    furi_pubsub_subscribe(
        busy_timer_get_pubsub(busy_timer), display_sleep_busy_timer_callback, instance);

    return instance;
}

int32_t display_sleep_srv(void* arg) {
    UNUSED(arg);

    DisplaySleep* instance = display_sleep_alloc();
    furi_record_create(RECORD_DISPLAY_SLEEP, instance);
    furi_event_loop_run(instance->event_loop);

    return 0;
}

const char** display_sleep_get_timeout_names(void) {
    return display_sleep_timeout_names;
}

void display_sleep_set_timeout(DisplaySleep* instance, DisplaySleepTimeout timeout) {
    furi_check(instance);
    furi_check(timeout < DisplaySleepTimeoutMax);

    const DisplaySleepMessage message = {
        .type = DisplaySleepMessageTypeSetTimeout,
        .set_timeout = {.timeout = timeout, .lock = api_lock_alloc_locked()},
    };
    furi_check(furi_message_queue_put(instance->queue, &message, FuriWaitForever) == FuriStatusOk);
    api_lock_wait_unlock_and_free(message.set_timeout.lock);
}

FuriState* display_sleep_get_state(const DisplaySleep* instance) {
    furi_check(instance);
    return instance->state;
}
