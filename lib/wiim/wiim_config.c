#include "wiim_config.h"
#include "wiim_config_v1.h"

#include <storage/storage.h>

#define TAG "WiimConfig"

// Not APP_DATA_PATH(): the CLI and the automations service share this file.
#define WIIM_CONFIG_DIR_PATH  EXT_PATH("apps_data/wiim")
#define WIIM_CONFIG_FILE_PATH WIIM_CONFIG_DIR_PATH "/config.json"

static void wiim_config_from_v1(const WiimConfigV1* stored, WiimConfig* out) {
    memset(out, 0, sizeof(WiimConfig));
    strlcpy(out->host, stored->host, sizeof(out->host));
    out->scheme = stored->scheme;
    out->upnp_port = (uint16_t)stored->upnp_port;
    if(stored->fingerprint[0] != '\0') {
        lan_http_fingerprint_from_hex(stored->fingerprint, &out->fingerprint);
    }
}

static void wiim_config_to_v1(const WiimConfig* config, WiimConfigV1* out) {
    memset(out, 0, sizeof(WiimConfigV1));
    strlcpy(out->host, config->host, sizeof(out->host));
    out->scheme = config->scheme;
    out->upnp_port = config->upnp_port;

    if(config->fingerprint.is_set) {
        FuriString* hex = furi_string_alloc();
        lan_http_fingerprint_to_hex(&config->fingerprint, hex);
        strlcpy(out->fingerprint, furi_string_get_cstr(hex), sizeof(out->fingerprint));
        furi_string_free(hex);
    }
}

static bool wiim_config_is_valid(const WiimConfig* config) {
    return lan_http_is_valid_ipv4(config->host) && (config->scheme < WiimSchemeMax) &&
           ((config->scheme != WiimSchemeHttps) || config->fingerprint.is_set);
}

bool wiim_config_load(WiimConfig* out) {
    furi_check(out);

    WiimConfigV1 stored;
    bool is_configured = false;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    const bool has_file = storage_file_exists(storage, WIIM_CONFIG_FILE_PATH);
    furi_record_close(RECORD_STORAGE);

    memset(out, 0, sizeof(WiimConfig));
    if(has_file) {
        SettingProvider* provider =
            setting_provider_alloc(WIIM_CONFIG_FILE_PATH, WIIM_CONFIG_V1_VERSION, NULL, 0);
        if(setting_provider_load(provider, &wiim_config_v1_root, &stored)) {
            wiim_config_from_v1(&stored, out);
            is_configured = wiim_config_is_valid(out);
        }
        setting_provider_free(provider);
    }

    if(has_file && !is_configured) {
        FURI_LOG_W(TAG, "Stored WiiM settings are incomplete");
        memset(out, 0, sizeof(WiimConfig));
    }

    return is_configured;
}

bool wiim_config_save(const WiimConfig* config) {
    furi_check(config);
    furi_check(wiim_config_is_valid(config));

    bool success = false;
    WiimConfigV1 stored;
    wiim_config_to_v1(config, &stored);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    const bool has_dir = storage_simply_mkdir(storage, WIIM_CONFIG_DIR_PATH);
    furi_record_close(RECORD_STORAGE);

    if(has_dir) {
        SettingProvider* provider =
            setting_provider_alloc(WIIM_CONFIG_FILE_PATH, WIIM_CONFIG_V1_VERSION, NULL, 0);
        success = setting_provider_save(provider, &wiim_config_v1_root, &stored);
        setting_provider_free(provider);
    } else {
        FURI_LOG_E(TAG, "Failed to create %s", WIIM_CONFIG_DIR_PATH);
    }

    return success;
}

bool wiim_config_remove(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    const bool success = storage_simply_remove(storage, WIIM_CONFIG_FILE_PATH);
    furi_record_close(RECORD_STORAGE);

    return success;
}
