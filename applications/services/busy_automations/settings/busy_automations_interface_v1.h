#pragma once

#include "../busy_automations.h"

#include <setting_provider.h>

typedef enum {
    BusyAutomationsSettingV1IdxEnabled,
    BusyAutomationsSettingV1IdxSessionStart,
    BusyAutomationsSettingV1IdxWork,
    BusyAutomationsSettingV1IdxRest,
    BusyAutomationsSettingV1IdxSessionEnd,
    BusyAutomationsSettingV1IdxHueSwitch,

    BusyAutomationsSettingV1IdxCount
} BusyAutomationsSettingV1Idx;

typedef BusyAutomationsConfig BusyAutomationsSettingsV1;

extern const SettingProviderSetting busy_automations_v1_settings_root;
