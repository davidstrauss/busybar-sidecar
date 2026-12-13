#pragma once

#include <setting_provider/setting_provider.h>

#include "wiim_config.h"

#define WIIM_CONFIG_V1_FINGERPRINT_SIZE (LAN_HTTP_FINGERPRINT_SIZE * 2 + 1)
#define WIIM_CONFIG_V1_VERSION          (1)

typedef enum {
    WiimConfigV1IdxHost,
    WiimConfigV1IdxScheme,
    WiimConfigV1IdxFingerprint,
    WiimConfigV1IdxUpnpPort,

    WiimConfigV1IdxCount,
} WiimConfigV1Idx;

typedef struct {
    char host[LAN_HTTP_IPV4_SIZE];
    WiimScheme scheme;
    char fingerprint[WIIM_CONFIG_V1_FINGERPRINT_SIZE];
    int upnp_port;
} WiimConfigV1;

extern const SettingProviderSetting wiim_config_v1_root;
