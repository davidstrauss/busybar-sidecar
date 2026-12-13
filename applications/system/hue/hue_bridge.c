#include "hue_bridge.h"
#include "hue_root_ca.h"

#include <furi.h>
#include <storage/storage.h>
#include <cjson/cJSON.h>

#include <ctype.h>

#define TAG "HueBridge"

// Not APP_DATA_PATH(): CLI commands run in threads without an app id, so "/data" would not map here.
#define HUE_BRIDGE_DIR_PATH  EXT_PATH("apps_data/hue")
#define HUE_BRIDGE_FILE_PATH HUE_BRIDGE_DIR_PATH "/bridge.json"

#define HUE_BRIDGE_FILE_SIZE_MAX (1024UL)

#define HUE_BRIDGE_JSON_KEY_HOST       "host"
#define HUE_BRIDGE_JSON_KEY_BRIDGE_ID  "bridge_id"
#define HUE_BRIDGE_JSON_KEY_APP_KEY    "app_key"
#define HUE_BRIDGE_JSON_KEY_CLIENT_KEY "client_key"

#define HUE_BRIDGE_IPV4_OCTET_COUNT      (4)
#define HUE_BRIDGE_IPV4_OCTET_DIGITS_MAX (3)
#define HUE_BRIDGE_IPV4_OCTET_MAX        (255)

#define HUE_BRIDGE_UUID_LEN (36)

#define HUE_BRIDGE_HEADER_APP_KEY "hue-application-key"
#define HUE_BRIDGE_ACCEPT         "application/json"

static bool hue_bridge_is_uuid_dash_position(size_t index) {
    return (index == 8) || (index == 13) || (index == 18) || (index == 23);
}

bool hue_bridge_is_valid_host(const char* host) {
    furi_check(host);

    bool is_valid = (strlen(host) < HUE_BRIDGE_HOST_SIZE);
    const char* cursor = host;

    for(size_t octet = 0; is_valid && (octet < HUE_BRIDGE_IPV4_OCTET_COUNT); ++octet) {
        uint32_t value = 0;
        size_t digits = 0;

        while(isdigit((unsigned char)*cursor) && (digits < HUE_BRIDGE_IPV4_OCTET_DIGITS_MAX)) {
            value = value * 10 + (uint32_t)(*cursor - '0');
            ++digits;
            ++cursor;
        }

        const char expected_separator = (octet + 1 < HUE_BRIDGE_IPV4_OCTET_COUNT) ? '.' : '\0';
        is_valid = (digits > 0) && (value <= HUE_BRIDGE_IPV4_OCTET_MAX) &&
                   (*cursor == expected_separator);
        ++cursor;
    }

    return is_valid;
}

bool hue_bridge_parse_id(const char* source, char* out) {
    furi_check(source);
    furi_check(out);

    bool is_valid = (strlen(source) == HUE_BRIDGE_ID_LEN);

    for(size_t i = 0; is_valid && (i < HUE_BRIDGE_ID_LEN); ++i) {
        is_valid = isxdigit((unsigned char)source[i]);
    }

    if(is_valid) {
        for(size_t i = 0; i < HUE_BRIDGE_ID_LEN; ++i) {
            out[i] = (char)tolower((unsigned char)source[i]);
        }
        out[HUE_BRIDGE_ID_LEN] = '\0';
    }

    return is_valid;
}

bool hue_bridge_is_valid_key(const char* key, size_t key_size) {
    furi_check(key);

    const size_t key_len = strlen(key);
    bool is_valid = (key_len > 0) && (key_len < key_size);

    for(size_t i = 0; is_valid && (i < key_len); ++i) {
        const unsigned char c = key[i];
        is_valid = isalnum(c) || (c == '-') || (c == '_');
    }

    return is_valid;
}

bool hue_bridge_is_valid_resource_id(const char* id) {
    furi_check(id);

    bool is_valid = (strlen(id) == HUE_BRIDGE_UUID_LEN);

    for(size_t i = 0; is_valid && (i < HUE_BRIDGE_UUID_LEN); ++i) {
        const unsigned char c = id[i];
        if(hue_bridge_is_uuid_dash_position(i)) {
            is_valid = (c == '-');
        } else {
            is_valid = isdigit(c) || ((c >= 'a') && (c <= 'f'));
        }
    }

    return is_valid;
}

// Storage

static char* hue_bridge_read_file(void) {
    char* data = NULL;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    do {
        if(!storage_file_open(file, HUE_BRIDGE_FILE_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
            break;
        }

        const uint64_t file_size = storage_file_size(file);
        if((file_size == 0) || (file_size > HUE_BRIDGE_FILE_SIZE_MAX)) {
            FURI_LOG_E(TAG, "Bad bridge file size: %llu", file_size);
            break;
        }

        data = malloc(file_size + 1);
        if(storage_file_read(file, data, file_size) != file_size) {
            FURI_LOG_E(TAG, "Failed to read bridge file");
            free(data);
            data = NULL;
            break;
        }
        data[file_size] = '\0';
    } while(false);

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    return data;
}

static bool hue_bridge_copy_json_string(
    const cJSON* json,
    const char* key,
    char* out,
    size_t out_size,
    bool is_required) {
    bool success = false;

    const cJSON* item = cJSON_GetObjectItemCaseSensitive(json, key);

    if(item == NULL) {
        success = !is_required;
        if(is_required) {
            FURI_LOG_E(TAG, "Missing key: %s", key);
        }
    } else if(!cJSON_IsString(item) || (strlen(item->valuestring) >= out_size)) {
        FURI_LOG_E(TAG, "Invalid value for key: %s", key);
    } else {
        strlcpy(out, item->valuestring, out_size);
        success = true;
    }

    return success;
}

static bool hue_bridge_is_valid(const HueBridge* bridge) {
    char bridge_id[HUE_BRIDGE_ID_SIZE];

    return hue_bridge_is_valid_host(bridge->host) &&
           hue_bridge_parse_id(bridge->bridge_id, bridge_id) &&
           (strcmp(bridge_id, bridge->bridge_id) == 0) &&
           hue_bridge_is_valid_key(bridge->app_key, sizeof(bridge->app_key)) &&
           ((bridge->client_key[0] == '\0') ||
            hue_bridge_is_valid_key(bridge->client_key, sizeof(bridge->client_key)));
}

static bool hue_bridge_parse_json(const char* data, HueBridge* out) {
    bool success = false;
    cJSON* json = cJSON_Parse(data);

    do {
        if(!cJSON_IsObject(json)) {
            FURI_LOG_E(TAG, "Bridge file is not a JSON object");
            break;
        }

        if(!hue_bridge_copy_json_string(
               json, HUE_BRIDGE_JSON_KEY_HOST, out->host, sizeof(out->host), true) ||
           !hue_bridge_copy_json_string(
               json, HUE_BRIDGE_JSON_KEY_BRIDGE_ID, out->bridge_id, sizeof(out->bridge_id), true) ||
           !hue_bridge_copy_json_string(
               json, HUE_BRIDGE_JSON_KEY_APP_KEY, out->app_key, sizeof(out->app_key), true) ||
           !hue_bridge_copy_json_string(
               json,
               HUE_BRIDGE_JSON_KEY_CLIENT_KEY,
               out->client_key,
               sizeof(out->client_key),
               false)) {
            break;
        }

        if(!hue_bridge_is_valid(out)) {
            FURI_LOG_E(TAG, "Bridge file has invalid values");
            break;
        }

        success = true;
    } while(false);

    cJSON_Delete(json);
    return success;
}

bool hue_bridge_load(HueBridge* out) {
    furi_check(out);

    bool success = false;
    memset(out, 0, sizeof(HueBridge));

    char* data = hue_bridge_read_file();
    if(data != NULL) {
        success = hue_bridge_parse_json(data, out);
        free(data);
    }

    if(!success) {
        memset(out, 0, sizeof(HueBridge));
    }

    return success;
}

static char* hue_bridge_to_json(const HueBridge* bridge) {
    cJSON* json = cJSON_CreateObject();

    cJSON_AddStringToObject(json, HUE_BRIDGE_JSON_KEY_HOST, bridge->host);
    cJSON_AddStringToObject(json, HUE_BRIDGE_JSON_KEY_BRIDGE_ID, bridge->bridge_id);
    cJSON_AddStringToObject(json, HUE_BRIDGE_JSON_KEY_APP_KEY, bridge->app_key);
    cJSON_AddStringToObject(json, HUE_BRIDGE_JSON_KEY_CLIENT_KEY, bridge->client_key);

    char* data = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);

    return data;
}

bool hue_bridge_save(const HueBridge* bridge) {
    furi_check(bridge);
    furi_check(hue_bridge_is_valid(bridge));

    bool success = false;
    char* data = hue_bridge_to_json(bridge);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    do {
        if(!storage_simply_mkdir(storage, HUE_BRIDGE_DIR_PATH)) {
            FURI_LOG_E(TAG, "Failed to create %s", HUE_BRIDGE_DIR_PATH);
            break;
        }

        if(!storage_file_open(file, HUE_BRIDGE_FILE_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
            FURI_LOG_E(TAG, "Failed to open bridge file for writing");
            break;
        }

        const size_t data_len = strlen(data);
        if(storage_file_write(file, data, data_len) != data_len) {
            FURI_LOG_E(TAG, "Failed to write bridge file");
            break;
        }

        success = true;
    } while(false);

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    cJSON_free(data);

    return success;
}

void hue_bridge_prepare_request(
    const HueBridge* bridge,
    bool is_authenticated,
    FuriString* headers,
    LanHttpRequest* out) {
    furi_check(bridge);
    furi_check(headers);
    furi_check(out);

    memset(out, 0, sizeof(LanHttpRequest));
    out->host = bridge->host;
    out->security = LanHttpSecurityPinnedCa;
    out->ca_pem = hue_root_ca_pem;
    out->expected_cn = (bridge->bridge_id[0] != '\0') ? bridge->bridge_id : NULL;
    out->accept = HUE_BRIDGE_ACCEPT;

    furi_string_reset(headers);
    if(is_authenticated) {
        furi_string_printf(headers, HUE_BRIDGE_HEADER_APP_KEY ": %s\r\n", bridge->app_key);
        out->headers = furi_string_get_cstr(headers);
    }
}

bool hue_bridge_remove(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    const bool success = storage_simply_remove(storage, HUE_BRIDGE_FILE_PATH);
    furi_record_close(RECORD_STORAGE);

    return success;
}
