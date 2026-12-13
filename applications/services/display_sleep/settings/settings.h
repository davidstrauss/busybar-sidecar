#pragma once

#include "interface_v1.h"
#include <storage/storage.h>

typedef DisplaySleepSettingsV1 DisplaySleepSettings;

extern const SettingProviderSetting display_sleep_v1_settings_root;

#define DISPLAY_SLEEP_SETTINGS_FILE_PATH APP_DATA_PATH("config.json")
#define DISPLAY_SLEEP_SETTINGS_VERSION   1
#define DISPLAY_SLEEP_SETTINGS_ROOT      display_sleep_v1_settings_root
