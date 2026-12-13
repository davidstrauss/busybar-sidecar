/**
 * @file display_sleep.h
 * @brief Back display inactivity sleep.
 *
 * Turns the back display off after a configurable period without user input
 * (buttons, wheel, mode lever) and turns it on again on the next input. It also
 * wakes the display briefly when the busy timer changes phase or ends a session.
 * The front display is not affected.
 *
 * The service takes a sleep hold on the back display service for the time the
 * display is off, so it composes with other holders such as the low power
 * service.
 */
#pragma once

#include <furi/core/state.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RECORD_DISPLAY_SLEEP "display_sleep"

/** Inactivity timeout before the back display is turned off */
typedef enum {
    DisplaySleepTimeout15s, /**< 15 seconds */
    DisplaySleepTimeout30s, /**< 30 seconds, the default */
    DisplaySleepTimeout1min, /**< 1 minute */
    DisplaySleepTimeout5min, /**< 5 minutes */
    DisplaySleepTimeoutNever, /**< The display is never turned off */
    DisplaySleepTimeoutMax, /**< Special value for internal use */
} DisplaySleepTimeout;

typedef struct DisplaySleep DisplaySleep;

/**
 * @brief Get the human-readable names of all timeout values, suitable for a UI.
 *
 * @returns static array of @c DisplaySleepTimeoutMax zero-terminated strings, indexed by @c DisplaySleepTimeout
 * @warning The array must not be modified.
 */
const char** display_sleep_get_timeout_names(void);

/**
 * @brief Set the inactivity timeout. The new value is persisted and counts as user activity.
 *
 * @param[in] instance DisplaySleep service instance
 * @param[in] timeout new timeout, must be less than @c DisplaySleepTimeoutMax
 * @note Blocks until the service has applied and saved the new timeout.
 */
void display_sleep_set_timeout(DisplaySleep* instance, DisplaySleepTimeout timeout);

/**
 * @brief Get the state holding the current timeout.
 *
 * @param[in] instance DisplaySleep service instance
 * @returns a @c FuriState storing a @c DisplaySleepTimeout, owned by the service
 */
FuriState* display_sleep_get_state(const DisplaySleep* instance);

#ifdef __cplusplus
}
#endif
