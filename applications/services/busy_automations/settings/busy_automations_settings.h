#pragma once

#include "busy_automations_interface_v1.h"
#include <storage/storage.h>

typedef BusyAutomationsSettingsV1 BusyAutomationsSettings;

#define BUSY_AUTOMATIONS_SETTINGS_FILE_PATH APP_DATA_PATH("config.json")
#define BUSY_AUTOMATIONS_SETTINGS_VERSION   (1)
#define BUSY_AUTOMATIONS_SETTINGS_ROOT      busy_automations_v1_settings_root
