/**
 * @file display_sleep_tracker.h
 * @brief Pure inactivity timeout state machine used by the DisplaySleep service.
 *
 * The tracker does not touch hardware or read the clock: callers pass the current
 * time in milliseconds (wrapping @c uint32_t) and apply the returned action.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Timeout value meaning that the display never sleeps */
#define DISPLAY_SLEEP_TRACKER_TIMEOUT_NEVER_MS (0UL)

/** Value returned by @c display_sleep_tracker_get_delay_ms when no timer is needed */
#define DISPLAY_SLEEP_TRACKER_NO_DELAY (UINT32_MAX)

/** What the caller must do after feeding an event to the tracker */
typedef enum {
    DisplaySleepActionNone, /**< Nothing to do */
    DisplaySleepActionSleep, /**< Put the display to sleep */
    DisplaySleepActionWake, /**< Wake the display up */
    DisplaySleepActionMax, /**< Special value for internal use */
} DisplaySleepAction;

typedef struct {
    uint32_t
        timeout_ms; /**< Inactivity timeout, @c DISPLAY_SLEEP_TRACKER_TIMEOUT_NEVER_MS to disable */
    uint32_t awake_until_ms; /**< Time at which the display falls asleep if nothing happens */
    bool is_asleep; /**< Whether the last returned action left the display asleep */
} DisplaySleepTracker;

/**
 * @brief Initialize a tracker with an awake display.
 *
 * @param[out] instance tracker to initialize
 * @param[in] timeout_ms inactivity timeout
 * @param[in] now_ms current time
 */
void display_sleep_tracker_init(
    DisplaySleepTracker* instance,
    uint32_t timeout_ms,
    uint32_t now_ms);

/**
 * @brief Register user input: restart the inactivity timeout.
 *
 * @param[in,out] instance tracker
 * @param[in] now_ms current time
 * @returns @c DisplaySleepActionWake if the display was asleep, otherwise @c DisplaySleepActionNone
 */
DisplaySleepAction
    display_sleep_tracker_on_activity(DisplaySleepTracker* instance, uint32_t now_ms);

/**
 * @brief Keep the display awake for at least @p hold_ms, without shortening a longer pending period.
 *
 * @param[in,out] instance tracker
 * @param[in] now_ms current time
 * @param[in] hold_ms minimal time the display stays awake from now on
 * @returns @c DisplaySleepActionWake if the display was asleep, otherwise @c DisplaySleepActionNone
 */
DisplaySleepAction display_sleep_tracker_on_wake_hold(
    DisplaySleepTracker* instance,
    uint32_t now_ms,
    uint32_t hold_ms);

/**
 * @brief Change the timeout. This counts as user activity.
 *
 * @param[in,out] instance tracker
 * @param[in] timeout_ms new inactivity timeout
 * @param[in] now_ms current time
 * @returns @c DisplaySleepActionWake if the display was asleep, otherwise @c DisplaySleepActionNone
 */
DisplaySleepAction display_sleep_tracker_set_timeout(
    DisplaySleepTracker* instance,
    uint32_t timeout_ms,
    uint32_t now_ms);

/**
 * @brief Evaluate the timeout, to be called when the timer from @c display_sleep_tracker_get_delay_ms fires.
 *
 * @param[in,out] instance tracker
 * @param[in] now_ms current time
 * @returns @c DisplaySleepActionSleep if the display must be put to sleep, otherwise @c DisplaySleepActionNone
 */
DisplaySleepAction display_sleep_tracker_on_tick(DisplaySleepTracker* instance, uint32_t now_ms);

/**
 * @brief Get the time until the display must be put to sleep.
 *
 * @param[in] instance tracker
 * @param[in] now_ms current time
 * @returns delay in milliseconds, or @c DISPLAY_SLEEP_TRACKER_NO_DELAY if the display is asleep or never sleeps
 */
uint32_t display_sleep_tracker_get_delay_ms(const DisplaySleepTracker* instance, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
