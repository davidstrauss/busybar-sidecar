#pragma once

#include "busy_automations_worker.h"

#include <furi.h>
#include <hue/hue_bridge.h>
#include <hue/hue_events.h>
#include <wiim/wiim_client.h>

#define TAG "BusyAutomationsWorker"

#define BUSY_AUTOMATIONS_WORKER_STACK_SIZE (12UL * 1024UL)
#define BUSY_AUTOMATIONS_WORKER_QUEUE_SIZE (8)
#define BUSY_AUTOMATIONS_WORKER_FLAG_STOP  (1UL << 0)

#define BUSY_AUTOMATIONS_REQUEST_TIMEOUT_MS      (5000UL)
#define BUSY_AUTOMATIONS_DEVICE_MIN_INTERVAL_MS  (1000UL)
#define BUSY_AUTOMATIONS_DEVICE_COOLDOWN_MS      (30000UL)
#define BUSY_AUTOMATIONS_STREAM_DURATION_MS      (60UL * 60UL * 1000UL)
#define BUSY_AUTOMATIONS_STREAM_BACKOFF_MIN_MS   (2000UL)
#define BUSY_AUTOMATIONS_STREAM_BACKOFF_MAX_MS   (5UL * 60UL * 1000UL)
#define BUSY_AUTOMATIONS_STREAM_STABLE_MS        (60UL * 1000UL)
#define BUSY_AUTOMATIONS_SWITCH_DEBOUNCE_MS      (1000UL)
#define BUSY_AUTOMATIONS_STREAM_BACKOFF_MULTIPLE (2UL)

typedef enum {
    BusyAutomationsDeviceHue,
    BusyAutomationsDeviceWiim,
    BusyAutomationsDeviceMax,
} BusyAutomationsDevice;

typedef enum {
    BusyAutomationsJobTypeActions,
    BusyAutomationsJobTypeSetSwitch,
    BusyAutomationsJobTypeStop,
    BusyAutomationsJobTypeMax,
} BusyAutomationsJobType;

typedef struct {
    BusyAutomationsJobType type;
    union {
        BusyAutomationsTriggerConfig actions;
        BusyAutomationsSwitchConfig switch_config;
    };
} BusyAutomationsJob;

typedef struct {
    uint32_t last_request_tick;
    uint32_t cooldown_until_tick;
    bool has_requested;
    bool is_cooling_down;
} BusyAutomationsDeviceState;

struct BusyAutomationsWorker {
    FuriThread* thread;
    FuriMessageQueue* jobs;

    BusyAutomationsWorkerReportCallback callback;
    void* context;

    LanHttp* http;
    WiimClient* wiim;
    HueEvents* events;
    HueBridge bridge;
    FuriString* headers;
    FuriString* body;
    FuriString* error;

    BusyAutomationsSwitchConfig switch_config;
    BusyAutomationsDeviceState devices[BusyAutomationsDeviceMax];

    uint32_t stream_retry_tick;
    uint32_t stream_backoff_ms;
    bool is_stream_connected;
    uint32_t last_switch_tick;
    bool has_switched;
};

// Shared helpers (busy_automations_worker.c)

bool busy_automations_worker_is_stopping(void);

bool busy_automations_worker_sleep_ticks(uint32_t duration_ticks);

bool busy_automations_worker_should_stop_callback(void* context);

void busy_automations_worker_report_result(
    BusyAutomationsWorker* instance,
    BusyAutomationsWorkerOutcome outcome,
    const char* error);

// Device actions (busy_automations_actions.c)

void busy_automations_actions_run(
    BusyAutomationsWorker* instance,
    const BusyAutomationsTriggerConfig* actions);

// Hue event stream (busy_automations_stream.c)

bool busy_automations_stream_is_wanted(const BusyAutomationsWorker* instance);

void busy_automations_stream_reset_backoff(BusyAutomationsWorker* instance);

uint32_t busy_automations_stream_get_wait_ticks(const BusyAutomationsWorker* instance);

void busy_automations_stream_run(BusyAutomationsWorker* instance);
