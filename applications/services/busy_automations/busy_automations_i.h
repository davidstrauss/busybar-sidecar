#pragma once

#include <furi.h>
#include <toolbox/api_lock.h>

#include <busy_timer/busy_timer.h>

#include "busy_automations.h"
#include "busy_automations_worker.h"
#include "settings/busy_automations_settings.h"

#define TAG "BusyAutomations"

#define BUSY_AUTOMATIONS_QUEUE_SIZE     (12)
#define BUSY_AUTOMATIONS_EVENT_PUT_MS   (0)
#define BUSY_AUTOMATIONS_REPORT_PUT_MS  (100)
#define BUSY_AUTOMATIONS_SWITCH_PROFILE (BusyTimerProfileIdBusy)

typedef enum {
    BusyAutomationsMessageTypeBusyState,
    BusyAutomationsMessageTypeWorkerReport,
    BusyAutomationsMessageTypeGetConfig,
    BusyAutomationsMessageTypeSetConfig,
    BusyAutomationsMessageTypeGetStatus,
    BusyAutomationsMessageTypeMax,
} BusyAutomationsMessageType;

typedef struct {
    BusyTimerState state;
} BusyAutomationsMessageBusyState;

typedef struct {
    BusyAutomationsWorkerReport report;
} BusyAutomationsMessageWorkerReport;

typedef struct {
    BusyAutomationsConfig* out;
    FuriApiLock lock;
} BusyAutomationsMessageGetConfig;

typedef struct {
    const BusyAutomationsConfig* config;
    bool* out_is_applied;
    FuriApiLock lock;
} BusyAutomationsMessageSetConfig;

typedef struct {
    BusyAutomationsStatus* out;
    FuriApiLock lock;
} BusyAutomationsMessageGetStatus;

typedef struct {
    BusyAutomationsMessageType type;
    union {
        BusyAutomationsMessageBusyState busy_state;
        BusyAutomationsMessageWorkerReport worker_report;
        BusyAutomationsMessageGetConfig get_config;
        BusyAutomationsMessageSetConfig set_config;
        BusyAutomationsMessageGetStatus get_status;
    };
} BusyAutomationsMessage;

struct BusyAutomations {
    FuriEventLoop* event_loop;
    FuriMessageQueue* queue;

    BusyTimer* busy_timer;
    FuriPubSubSubscription* busy_timer_subscription;
    SettingProvider* setting_provider;

    BusyAutomationsConfig config;
    BusyAutomationsStatus status;
    BusyTimerState busy_state;

    BusyAutomationsWorker* worker;
};

// Message sending (busy_automations_api.c)

void busy_automations_send_message(
    BusyAutomations* instance,
    const BusyAutomationsMessage* message);
