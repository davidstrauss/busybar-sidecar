#include "wiim_config_v1.h"

static const char* const wiim_config_v1_scheme_names[] = {
    [WiimSchemeHttps] = "https",
    [WiimSchemeHttp] = "http",
};

static_assert(COUNT_OF(wiim_config_v1_scheme_names) == WiimSchemeMax);

static bool
    wiim_config_v1_is_valid_host(const SettingProviderSetting* setting, const char* value) {
    UNUSED(setting);
    return (value[0] == '\0') || lan_http_is_valid_ipv4(value);
}

static bool
    wiim_config_v1_is_valid_fingerprint(const SettingProviderSetting* setting, const char* value) {
    UNUSED(setting);
    LanHttpFingerprint fingerprint;
    return (value[0] == '\0') || lan_http_fingerprint_from_hex(value, &fingerprint);
}

static bool wiim_config_v1_is_valid_port(const SettingProviderSetting* setting, int value) {
    UNUSED(setting);
    return (value == 0) || (value == WIIM_CONFIG_UPNP_PORT_PRIMARY) ||
           (value == WIIM_CONFIG_UPNP_PORT_FALLBACK);
}

static const SettingProviderSetting wiim_config_v1_settings[] = {
    [WiimConfigV1IdxHost] =
        {
            .name = "host",
            .interface =
                &(const SettingProviderStringInterface){
                    .is_valid_callback = wiim_config_v1_is_valid_host,
                    .default_value = "",
                    .max_size = SIZEOF_MEMBER(WiimConfigV1, host),
                },
            .field_offset = offsetof(WiimConfigV1, host),
            .type = SettingProviderSettingTypeString,
        },
    [WiimConfigV1IdxScheme] =
        {
            .name = "scheme",
            .interface =
                &(const SettingProviderEnumInterface){
                    .string_map = wiim_config_v1_scheme_names,
                    .string_map_length = COUNT_OF(wiim_config_v1_scheme_names),
                    .type_size = SIZEOF_MEMBER(WiimConfigV1, scheme),
                    .default_value = &(const WiimScheme){WiimSchemeHttps},
                },
            .field_offset = offsetof(WiimConfigV1, scheme),
            .type = SettingProviderSettingTypeEnum,
        },
    [WiimConfigV1IdxFingerprint] =
        {
            .name = "fingerprint_sha256",
            .interface =
                &(const SettingProviderStringInterface){
                    .is_valid_callback = wiim_config_v1_is_valid_fingerprint,
                    .default_value = "",
                    .max_size = SIZEOF_MEMBER(WiimConfigV1, fingerprint),
                },
            .field_offset = offsetof(WiimConfigV1, fingerprint),
            .type = SettingProviderSettingTypeString,
        },
    [WiimConfigV1IdxUpnpPort] =
        {
            .name = "upnp_port",
            .interface =
                &(const SettingProviderIntInterface){
                    .is_valid_callback = wiim_config_v1_is_valid_port,
                    .default_value = 0,
                },
            .field_offset = offsetof(WiimConfigV1, upnp_port),
            .type = SettingProviderSettingTypeInt,
        },
};

static_assert(COUNT_OF(wiim_config_v1_settings) == WiimConfigV1IdxCount);

const SettingProviderSetting wiim_config_v1_root = {
    .name = NULL,
    .interface =
        &(const SettingProviderStructInterface){
            .inner_settings = wiim_config_v1_settings,
            .inner_settings_count = COUNT_OF(wiim_config_v1_settings),
        },
    .field_offset = 0,
    .type = SettingProviderSettingTypeStruct,
};
