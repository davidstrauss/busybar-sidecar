#include "busy_automations_interface_v1.h"

#include <hue/hue_bridge.h>

#define BUSY_AUTOMATIONS_V1_WIIM_PRESET_DEFAULT  (BUSY_AUTOMATIONS_WIIM_PRESET_MIN)
#define BUSY_AUTOMATIONS_V1_SWITCH_EVENT_DEFAULT (BusyAutomationsSwitchEventShortRelease)

static const char* const busy_automations_v1_wiim_action_names[] = {
    [BusyAutomationsWiimActionNone] = "none",
    [BusyAutomationsWiimActionPreset] = "preset",
    [BusyAutomationsWiimActionPlay] = "play",
    [BusyAutomationsWiimActionPause] = "pause",
};

static_assert(COUNT_OF(busy_automations_v1_wiim_action_names) == BusyAutomationsWiimActionMax);

static const char* const busy_automations_v1_switch_event_names[] = {
    [BusyAutomationsSwitchEventInitialPress] = "initial_press",
    [BusyAutomationsSwitchEventShortRelease] = "short_release",
    [BusyAutomationsSwitchEventLongPress] = "long_press",
    [BusyAutomationsSwitchEventLongRelease] = "long_release",
};

static_assert(COUNT_OF(busy_automations_v1_switch_event_names) == BusyAutomationsSwitchEventMax);

static const char* const busy_automations_v1_switch_action_names[] = {
    [BusyAutomationsSwitchActionNone] = "none",
    [BusyAutomationsSwitchActionStart] = "start",
    [BusyAutomationsSwitchActionStop] = "stop",
    [BusyAutomationsSwitchActionStartStop] = "start_stop",
    [BusyAutomationsSwitchActionPauseResume] = "pause_resume",
};

static_assert(COUNT_OF(busy_automations_v1_switch_action_names) == BusyAutomationsSwitchActionMax);

static bool
    busy_automations_v1_is_valid_hue_id(const SettingProviderSetting* setting, const char* value) {
    UNUSED(setting);
    return (value[0] == '\0') || hue_bridge_is_valid_resource_id(value);
}

static bool busy_automations_v1_is_valid_preset(const SettingProviderSetting* setting, int value) {
    UNUSED(setting);
    return (value >= BUSY_AUTOMATIONS_WIIM_PRESET_MIN) &&
           (value <= BUSY_AUTOMATIONS_WIIM_PRESET_MAX);
}

static const SettingProviderStringInterface busy_automations_v1_hue_id_interface = {
    .is_valid_callback = busy_automations_v1_is_valid_hue_id,
    .default_value = "",
    .max_size = BUSY_AUTOMATIONS_HUE_ID_SIZE,
};

static const SettingProviderSetting busy_automations_v1_trigger_settings[] = {
    {
        .name = "hue_scene",
        .interface = &busy_automations_v1_hue_id_interface,
        .field_offset = offsetof(BusyAutomationsTriggerConfig, hue_scene_id),
        .type = SettingProviderSettingTypeString,
    },
    {
        .name = "wiim",
        .interface =
            &(const SettingProviderEnumInterface){
                .string_map = busy_automations_v1_wiim_action_names,
                .string_map_length = COUNT_OF(busy_automations_v1_wiim_action_names),
                .type_size = SIZEOF_MEMBER(BusyAutomationsTriggerConfig, wiim_action),
                .default_value = &(const BusyAutomationsWiimAction){BusyAutomationsWiimActionNone},
            },
        .field_offset = offsetof(BusyAutomationsTriggerConfig, wiim_action),
        .type = SettingProviderSettingTypeEnum,
    },
    {
        .name = "wiim_preset",
        .interface =
            &(const SettingProviderIntInterface){
                .is_valid_callback = busy_automations_v1_is_valid_preset,
                .default_value = BUSY_AUTOMATIONS_V1_WIIM_PRESET_DEFAULT,
            },
        .field_offset = offsetof(BusyAutomationsTriggerConfig, wiim_preset),
        .type = SettingProviderSettingTypeInt,
    },
};

static const SettingProviderStructInterface busy_automations_v1_trigger_interface = {
    .inner_settings = busy_automations_v1_trigger_settings,
    .inner_settings_count = COUNT_OF(busy_automations_v1_trigger_settings),
};

static const SettingProviderSetting busy_automations_v1_switch_settings[] = {
    {
        .name = "button_id",
        .interface = &busy_automations_v1_hue_id_interface,
        .field_offset = offsetof(BusyAutomationsSwitchConfig, button_id),
        .type = SettingProviderSettingTypeString,
    },
    {
        .name = "event",
        .interface =
            &(const SettingProviderEnumInterface){
                .string_map = busy_automations_v1_switch_event_names,
                .string_map_length = COUNT_OF(busy_automations_v1_switch_event_names),
                .type_size = SIZEOF_MEMBER(BusyAutomationsSwitchConfig, event),
                .default_value =
                    &(const BusyAutomationsSwitchEvent){BUSY_AUTOMATIONS_V1_SWITCH_EVENT_DEFAULT},
            },
        .field_offset = offsetof(BusyAutomationsSwitchConfig, event),
        .type = SettingProviderSettingTypeEnum,
    },
    {
        .name = "action",
        .interface =
            &(const SettingProviderEnumInterface){
                .string_map = busy_automations_v1_switch_action_names,
                .string_map_length = COUNT_OF(busy_automations_v1_switch_action_names),
                .type_size = SIZEOF_MEMBER(BusyAutomationsSwitchConfig, action),
                .default_value =
                    &(const BusyAutomationsSwitchAction){BusyAutomationsSwitchActionNone},
            },
        .field_offset = offsetof(BusyAutomationsSwitchConfig, action),
        .type = SettingProviderSettingTypeEnum,
    },
};

#define BUSY_AUTOMATIONS_V1_TRIGGER_OFFSET(trigger)  \
    (offsetof(BusyAutomationsSettingsV1, triggers) + \
     (trigger) * sizeof(BusyAutomationsTriggerConfig))

#define BUSY_AUTOMATIONS_V1_TRIGGER_SETTING(setting_name, trigger)   \
    {                                                                \
        .name = (setting_name),                                      \
        .interface = &busy_automations_v1_trigger_interface,         \
        .field_offset = BUSY_AUTOMATIONS_V1_TRIGGER_OFFSET(trigger), \
        .type = SettingProviderSettingTypeStruct,                    \
    }

static const SettingProviderSetting busy_automations_v1_settings[] = {
    [BusyAutomationsSettingV1IdxEnabled] =
        {
            .name = "enabled",
            .interface = &(const SettingProviderBoolInterface){.default_value = false},
            .field_offset = offsetof(BusyAutomationsSettingsV1, is_enabled),
            .type = SettingProviderSettingTypeBool,
        },
    [BusyAutomationsSettingV1IdxSessionStart] =
        BUSY_AUTOMATIONS_V1_TRIGGER_SETTING("session_start", BusyAutomationsTriggerSessionStart),
    [BusyAutomationsSettingV1IdxWork] =
        BUSY_AUTOMATIONS_V1_TRIGGER_SETTING("work", BusyAutomationsTriggerWork),
    [BusyAutomationsSettingV1IdxRest] =
        BUSY_AUTOMATIONS_V1_TRIGGER_SETTING("rest", BusyAutomationsTriggerRest),
    [BusyAutomationsSettingV1IdxSessionEnd] =
        BUSY_AUTOMATIONS_V1_TRIGGER_SETTING("session_end", BusyAutomationsTriggerSessionEnd),
    [BusyAutomationsSettingV1IdxHueSwitch] =
        {
            .name = "hue_switch",
            .interface =
                &(const SettingProviderStructInterface){
                    .inner_settings = busy_automations_v1_switch_settings,
                    .inner_settings_count = COUNT_OF(busy_automations_v1_switch_settings),
                },
            .field_offset = offsetof(BusyAutomationsSettingsV1, hue_switch),
            .type = SettingProviderSettingTypeStruct,
        },
};

static_assert(COUNT_OF(busy_automations_v1_settings) == BusyAutomationsSettingV1IdxCount);

const SettingProviderSetting busy_automations_v1_settings_root = {
    .name = NULL,
    .interface =
        &(const SettingProviderStructInterface){
            .inner_settings = busy_automations_v1_settings,
            .inner_settings_count = COUNT_OF(busy_automations_v1_settings),
        },
    .field_offset = 0,
    .type = SettingProviderSettingTypeStruct,
};
