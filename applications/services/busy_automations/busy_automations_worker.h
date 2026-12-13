#pragma once

#include "busy_automations.h"

typedef struct BusyAutomationsWorker BusyAutomationsWorker;

typedef enum {
    BusyAutomationsWorkerReportTypeResult,
    BusyAutomationsWorkerReportTypeStream,
    BusyAutomationsWorkerReportTypeSwitch,
    BusyAutomationsWorkerReportTypeMax,
} BusyAutomationsWorkerReportType;

typedef enum {
    BusyAutomationsWorkerOutcomeOk,
    BusyAutomationsWorkerOutcomeFailed,
    BusyAutomationsWorkerOutcomeSkipped,
    BusyAutomationsWorkerOutcomeMax,
} BusyAutomationsWorkerOutcome;

typedef struct {
    BusyAutomationsWorkerOutcome outcome;
    char error[BUSY_AUTOMATIONS_ERROR_SIZE];
} BusyAutomationsWorkerReportResult;

typedef struct {
    bool is_connected;
    char error[BUSY_AUTOMATIONS_ERROR_SIZE];
} BusyAutomationsWorkerReportStream;

typedef struct {
    BusyAutomationsWorkerReportType type;
    union {
        BusyAutomationsWorkerReportResult result;
        BusyAutomationsWorkerReportStream stream;
    };
} BusyAutomationsWorkerReport;

// Called on the worker thread; must not block for long.
typedef void (*BusyAutomationsWorkerReportCallback)(
    const BusyAutomationsWorkerReport* report,
    void* context);

// Starts the worker thread. The Hue event stream runs while the switch config has an action.
BusyAutomationsWorker* busy_automations_worker_alloc(
    const BusyAutomationsSwitchConfig* switch_config,
    BusyAutomationsWorkerReportCallback callback,
    void* context);

// Aborts the current request, stops and joins the thread.
void busy_automations_worker_free(BusyAutomationsWorker* instance);

// Never blocks; returns false if the queue is full and the actions were dropped.
bool busy_automations_worker_run_actions(
    BusyAutomationsWorker* instance,
    const BusyAutomationsTriggerConfig* actions);

void busy_automations_worker_set_switch(
    BusyAutomationsWorker* instance,
    const BusyAutomationsSwitchConfig* switch_config);
