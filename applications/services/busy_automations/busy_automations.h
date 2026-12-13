/**
 * @file busy_automations.h
 * @brief Local smart home automations driven by the busy timer.
 *
 * On busy timer transitions (session start, work phase, rest phase, session
 * end) the service can recall a Philips Hue scene and start a WiiM preset,
 * resume or pause the WiiM. It can also hold the Hue bridge event stream open
 * and map one Hue switch button event to starting, stopping, or pausing and
 * resuming the busy timer. Everything stays on the local network; nothing goes
 * through a cloud.
 *
 * The Hue bridge must be paired with the `hue pair` CLI command, and the WiiM
 * set with `wiim set`. Their addresses, the Hue application key and the WiiM
 * certificate pin stay in those commands' files on the SD card; this service
 * stores only the mapping (scene ids, preset numbers, button id), with
 * setting_provider in its app data directory.
 *
 * Threads and memory: the service thread is small and never touches the
 * network. While the configuration has anything to do, a worker thread with a
 * 12 KiB stack runs every network call, one at a time, so at most one TLS
 * session (about 50 KiB of heap with the firmware mbedTLS settings) is open.
 * When the Hue switch is configured, the worker keeps the event stream open
 * between actions and closes it for the length of each action, so button
 * presses during an action (a few seconds) are missed. Failed devices are
 * skipped for a cool-down period, requests to one device are spaced out, and
 * actions that do not fit the queue are dropped and counted. With nothing
 * configured, no worker exists and no network call is made.
 *
 * Expected heap use, from the host test with the firmware mbedTLS
 * configuration (scripts/hue_host_test), on top of the service thread's 3 KiB
 * stack and its context:
 * - idle or nothing configured: no worker, so no extra heap;
 * - worker running: its 12 KiB stack plus a job queue of 8 entries;
 * - one HTTPS request (Hue, or WiiM over TLS): about 46 to 50 KiB at peak,
 *   freed when the request ends; a failed handshake peaks near 39 KiB;
 * - one plain HTTP request (WiiM over HTTP or UPnP): about 4 KiB;
 * - Hue event stream: about 50 KiB for as long as it is open, plus the current
 *   event line, which is capped at @ref HUE_EVENTS_LINE_SIZE_MAX.
 * A response is capped at @ref LAN_HTTP_RESPONSE_SIZE_DEFAULT_MAX; the string
 * holding it can briefly need about twice that while it grows. The `hue` and
 * `wiim` CLI commands run their own sessions, so a CLI command during an
 * action can briefly hold a second TLS session.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RECORD_BUSY_AUTOMATIONS "busy_automations"

#define BUSY_AUTOMATIONS_HUE_ID_SIZE     (37) /**< CLIP v2 resource id (UUID) plus terminator. */
#define BUSY_AUTOMATIONS_WIIM_PRESET_MIN (1) /**< Lowest WiiM preset number. */
#define BUSY_AUTOMATIONS_WIIM_PRESET_MAX (33) /**< Highest WiiM preset number. */
#define BUSY_AUTOMATIONS_ERROR_SIZE      (80) /**< Size of @ref BusyAutomationsStatus.last_error. */

/** Busy timer transition that can start actions. */
typedef enum {
    BusyAutomationsTriggerSessionStart, /**< The timer leaves idle. Fires before @c BusyAutomationsTriggerWork. */
    BusyAutomationsTriggerWork, /**< A work phase starts, including the first one. */
    BusyAutomationsTriggerRest, /**< A rest phase starts (interval mode). */
    BusyAutomationsTriggerSessionEnd, /**< The timer returns to idle (finished or stopped). */
    BusyAutomationsTriggerMax, /**< Special value for internal use. */
} BusyAutomationsTrigger;

/** What to do with the WiiM on a trigger. */
typedef enum {
    BusyAutomationsWiimActionNone, /**< Leave the WiiM alone. */
    BusyAutomationsWiimActionPreset, /**< Start preset @ref BusyAutomationsTriggerConfig.wiim_preset. */
    BusyAutomationsWiimActionPlay, /**< Resume playback. */
    BusyAutomationsWiimActionPause, /**< Pause playback. */
    BusyAutomationsWiimActionMax, /**< Special value for internal use. */
} BusyAutomationsWiimAction;

/** Hue switch button event that triggers the switch action. */
typedef enum {
    BusyAutomationsSwitchEventInitialPress, /**< Hue `initial_press`. */
    BusyAutomationsSwitchEventShortRelease, /**< Hue `short_release`, the default. */
    BusyAutomationsSwitchEventLongPress, /**< Hue `long_press`. */
    BusyAutomationsSwitchEventLongRelease, /**< Hue `long_release`. */
    BusyAutomationsSwitchEventMax, /**< Special value for internal use. */
} BusyAutomationsSwitchEvent;

/** What a matching Hue switch event does to the busy timer. */
typedef enum {
    BusyAutomationsSwitchActionNone, /**< Nothing; the event stream is not opened. */
    BusyAutomationsSwitchActionStart, /**< Start a session with the BUSY profile. */
    BusyAutomationsSwitchActionStop, /**< Stop the session. */
    BusyAutomationsSwitchActionStartStop, /**< Start when idle, stop otherwise. */
    BusyAutomationsSwitchActionPauseResume, /**< Pause or resume a running session. */
    BusyAutomationsSwitchActionMax, /**< Special value for internal use. */
} BusyAutomationsSwitchAction;

/** Actions for one trigger. */
typedef struct {
    char hue_scene_id[BUSY_AUTOMATIONS_HUE_ID_SIZE]; /**< Scene to recall, empty for none. */
    BusyAutomationsWiimAction wiim_action; /**< WiiM action. */
    int wiim_preset; /**< Preset number for @c BusyAutomationsWiimActionPreset. */
} BusyAutomationsTriggerConfig;

/** Hue switch mapping. */
typedef struct {
    char button_id[BUSY_AUTOMATIONS_HUE_ID_SIZE]; /**< Hue `button` resource id, empty for none. */
    BusyAutomationsSwitchEvent event; /**< Button event to react to. */
    BusyAutomationsSwitchAction action; /**< Busy timer action. */
} BusyAutomationsSwitchConfig;

/** Complete configuration. */
typedef struct {
    bool is_enabled; /**< Master switch; when @c false nothing runs. */
    BusyAutomationsTriggerConfig triggers[BusyAutomationsTriggerMax]; /**< Per-trigger actions. */
    BusyAutomationsSwitchConfig hue_switch; /**< Hue switch mapping. */
} BusyAutomationsConfig;

/** Runtime counters since boot. */
typedef struct {
    bool is_worker_running; /**< The network worker exists (something is configured). */
    bool is_hue_stream_connected; /**< The Hue event stream is open. */
    uint32_t actions_ok; /**< Device requests that succeeded. */
    uint32_t actions_failed; /**< Device requests that failed. */
    uint32_t actions_skipped; /**< Device requests skipped (cool-down, queue full, not set up). */
    uint32_t switch_presses; /**< Matching Hue switch events acted on. */
    char last_error[BUSY_AUTOMATIONS_ERROR_SIZE]; /**< Last failure, empty if none. */
} BusyAutomationsStatus;

/** Opaque service instance. */
typedef struct BusyAutomations BusyAutomations;

/**
 * @brief Get the names used for an enum in settings and the HTTP API.
 *
 * @returns static array indexed by the enum, @c ...Max entries
 */
const char* const* busy_automations_get_trigger_names(void);

/** @copydoc busy_automations_get_trigger_names */
const char* const* busy_automations_get_wiim_action_names(void);

/** @copydoc busy_automations_get_trigger_names */
const char* const* busy_automations_get_switch_event_names(void);

/** @copydoc busy_automations_get_trigger_names */
const char* const* busy_automations_get_switch_action_names(void);

/**
 * @brief Check a configuration.
 *
 * @param[in] config configuration to check
 * @returns @c true if every id is empty or a lowercase UUID, every enum is in
 *          range and every preset used is within the allowed range
 */
bool busy_automations_is_valid_config(const BusyAutomationsConfig* config);

/**
 * @brief Get the current configuration.
 *
 * @param[in] instance service instance
 * @param[out] out receives the configuration
 * @note Blocks until the service thread has answered.
 */
void busy_automations_get_config(BusyAutomations* instance, BusyAutomationsConfig* out);

/**
 * @brief Replace and persist the configuration.
 *
 * @param[in] instance service instance
 * @param[in] config new configuration
 * @returns @c true if it was valid and applied, @c false if it was rejected
 * @note Blocks until the service thread has validated and saved it.
 */
bool busy_automations_set_config(BusyAutomations* instance, const BusyAutomationsConfig* config);

/**
 * @brief Get the runtime counters.
 *
 * @param[in] instance service instance
 * @param[out] out receives the counters
 * @note Blocks until the service thread has answered.
 */
void busy_automations_get_status(BusyAutomations* instance, BusyAutomationsStatus* out);

#ifdef __cplusplus
}
#endif
