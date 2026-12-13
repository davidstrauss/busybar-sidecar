#include "interface_v1.h"

#define DISPLAY_SLEEP_TIMEOUT_DEFAULT DisplaySleepTimeout30s

static const char* const timeout_string_map[] = {
    [DisplaySleepTimeout15s] = "15s",
    [DisplaySleepTimeout30s] = "30s",
    [DisplaySleepTimeout1min] = "1min",
    [DisplaySleepTimeout5min] = "5min",
    [DisplaySleepTimeoutNever] = "never",
};

static_assert(COUNT_OF(timeout_string_map) == DisplaySleepTimeoutMax);

const SettingProviderSetting display_sleep_v1_settings[] = {
    [DisplaySleepSettingV1IdxTimeout] =
        {
            .name = "timeout",
            .interface =
                &(const SettingProviderEnumInterface){
                    .string_map = timeout_string_map,
                    .string_map_length = COUNT_OF(timeout_string_map),
                    .type_size = SIZEOF_MEMBER(DisplaySleepSettingsV1, timeout),
                    .default_value = &(const DisplaySleepTimeout){DISPLAY_SLEEP_TIMEOUT_DEFAULT},
                },
            .field_offset = offsetof(DisplaySleepSettingsV1, timeout),
            .type = SettingProviderSettingTypeEnum,
        },
};

static_assert(COUNT_OF(display_sleep_v1_settings) == DisplaySleepSettingV1IdxCount);

const SettingProviderSetting display_sleep_v1_settings_root = {
    .name = NULL,
    .interface =
        &(const SettingProviderStructInterface){
            .inner_settings = display_sleep_v1_settings,
            .inner_settings_count = COUNT_OF(display_sleep_v1_settings),
        },
    .field_offset = 0,
    .type = SettingProviderSettingTypeStruct,
};
