#pragma once

#include <furi.h>
#include <toolbox/api_lock.h>

#include <back_display/back_display.h>
#include <busy_timer/busy_timer.h>
#include <input/input.h>

#include "display_sleep.h"
#include "display_sleep_tracker.h"
#include "settings/settings.h"

#define TAG "DisplaySleep"

#define DISPLAY_SLEEP_QUEUE_SIZE         (8)
#define DISPLAY_SLEEP_ACTIVITY_PUT_MS    (0)
#define DISPLAY_SLEEP_WAKE_HOLD_MS       (5000UL)
#define DISPLAY_SLEEP_TIMER_MIN_DELAY_MS (1UL)

typedef enum {
    DisplaySleepMessageTypeActivity,
    DisplaySleepMessageTypeBusyTimerEvent,
    DisplaySleepMessageTypeSetTimeout,
    DisplaySleepMessageTypeMax,
} DisplaySleepMessageType;

typedef struct {
    DisplaySleepTimeout timeout;
    FuriApiLock lock;
} DisplaySleepMessageSetTimeout;

typedef struct {
    DisplaySleepMessageType type;
    union {
        DisplaySleepMessageSetTimeout set_timeout;
    };
} DisplaySleepMessage;

struct DisplaySleep {
    FuriEventLoop* event_loop;
    FuriMessageQueue* queue;
    FuriEventLoopTimer* timer;

    BackDisplaySrv* back_display;
    SettingProvider* setting_provider;
    FuriState* state;

    DisplaySleepTracker tracker;
};
