#pragma once

#include "../display_sleep.h"

#include <setting_provider.h>

typedef enum {
    DisplaySleepSettingV1IdxTimeout,

    DisplaySleepSettingV1IdxCount
} DisplaySleepSettingV1Idx;

typedef struct {
    DisplaySleepTimeout timeout;
} DisplaySleepSettingsV1;
