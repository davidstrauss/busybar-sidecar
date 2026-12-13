#include "display_sleep_tracker.h"

static bool display_sleep_tracker_is_before(uint32_t first_ms, uint32_t second_ms) {
    return (int32_t)(first_ms - second_ms) < 0;
}

static bool display_sleep_tracker_is_enabled(const DisplaySleepTracker* instance) {
    return instance->timeout_ms != DISPLAY_SLEEP_TRACKER_TIMEOUT_NEVER_MS;
}

static DisplaySleepAction display_sleep_tracker_wake(DisplaySleepTracker* instance) {
    const bool was_asleep = instance->is_asleep;
    instance->is_asleep = false;
    return was_asleep ? DisplaySleepActionWake : DisplaySleepActionNone;
}

void display_sleep_tracker_init(
    DisplaySleepTracker* instance,
    uint32_t timeout_ms,
    uint32_t now_ms) {
    instance->timeout_ms = timeout_ms;
    instance->awake_until_ms = now_ms + timeout_ms;
    instance->is_asleep = false;
}

DisplaySleepAction
    display_sleep_tracker_on_activity(DisplaySleepTracker* instance, uint32_t now_ms) {
    instance->awake_until_ms = now_ms + instance->timeout_ms;
    return display_sleep_tracker_wake(instance);
}

DisplaySleepAction display_sleep_tracker_on_wake_hold(
    DisplaySleepTracker* instance,
    uint32_t now_ms,
    uint32_t hold_ms) {
    const uint32_t hold_until_ms = now_ms + hold_ms;
    if(display_sleep_tracker_is_before(instance->awake_until_ms, hold_until_ms)) {
        instance->awake_until_ms = hold_until_ms;
    }
    return display_sleep_tracker_wake(instance);
}

DisplaySleepAction display_sleep_tracker_set_timeout(
    DisplaySleepTracker* instance,
    uint32_t timeout_ms,
    uint32_t now_ms) {
    instance->timeout_ms = timeout_ms;
    return display_sleep_tracker_on_activity(instance, now_ms);
}

DisplaySleepAction display_sleep_tracker_on_tick(DisplaySleepTracker* instance, uint32_t now_ms) {
    DisplaySleepAction action = DisplaySleepActionNone;

    if(!instance->is_asleep && display_sleep_tracker_is_enabled(instance) &&
       !display_sleep_tracker_is_before(now_ms, instance->awake_until_ms)) {
        instance->is_asleep = true;
        action = DisplaySleepActionSleep;
    }

    return action;
}

uint32_t display_sleep_tracker_get_delay_ms(const DisplaySleepTracker* instance, uint32_t now_ms) {
    uint32_t delay_ms = DISPLAY_SLEEP_TRACKER_NO_DELAY;

    if(!instance->is_asleep && display_sleep_tracker_is_enabled(instance)) {
        delay_ms = display_sleep_tracker_is_before(now_ms, instance->awake_until_ms) ?
                       instance->awake_until_ms - now_ms :
                       0;
    }

    return delay_ms;
}
