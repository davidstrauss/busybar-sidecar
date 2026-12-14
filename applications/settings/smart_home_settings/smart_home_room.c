#include "smart_home_room.h"

#include <cjson/cJSON.h>
#include <lutron/lutron_leap.h>
#include <lutron/lutron_pairing.h>
#include <lutron/lutron_zone.h>
#include <hue/hue_bridge.h>
#include <hue/hue_clip.h>
#include <storage/storage.h>

#define TAG "SmartHomeRoom"

// TLS handshakes and the Hue light list.
#define SMART_HOME_ROOM_STACK_SIZE       (16U * 1024U)
#define SMART_HOME_ROOM_CONNECT_MS       (20000U)
#define SMART_HOME_ROOM_GRACE_MS         (30000U)
#define SMART_HOME_ROOM_GRACE_RETRY_MS   (2000U)
#define SMART_HOME_ROOM_READ_MS          (10000U)
#define SMART_HOME_ROOM_HUE_RESPONSE_MAX (64U * 1024U)
#define SMART_HOME_ROOM_URL_SIZE         (48)
#define SMART_HOME_ROOM_HUE_PATH_ROOM    "/clip/v2/resource/room"
#define SMART_HOME_ROOM_HUE_PATH_ZONE    "/clip/v2/resource/zone"
#define SMART_HOME_ROOM_HUE_CHILDREN_MAX (48U)
#define SMART_HOME_ROOM_HUE_LIGHTS_MAX   (128U)
#define SMART_HOME_ROOM_LUTRON_CERT_PATH EXT_PATH("apps_data/lutron/client.crt")
#define SMART_HOME_ROOM_HUE_BRIDGE_PATH  EXT_PATH("apps_data/hue/bridge.json")

#define SMART_HOME_ROOM_FLASH_COUNT    (2U)
#define SMART_HOME_ROOM_FLASH_MS       (700U)
#define SMART_HOME_ROOM_JOG_LEVEL      (15) // percent the shade moves and comes back
#define SMART_HOME_ROOM_JOG_MS         (3000U)
#define SMART_HOME_ROOM_LEVEL_FULL     (100)
#define SMART_HOME_ROOM_HUE_PATH_GROUP "/clip/v2/resource/grouped_light"
#define SMART_HOME_ROOM_HUE_BREATHE    "{\"alert\":{\"action\":\"breathe\"}}"

typedef enum {
    SmartHomeRoomJobGroups,
    SmartHomeRoomJobItems,
    SmartHomeRoomJobStatus,
    SmartHomeRoomJobIndicate,
} SmartHomeRoomJob;

struct SmartHomeRoom {
    SmartHomeRoomCallback callback;
    void* context;

    RoomConfig config;
    size_t target;
    SmartHomeRoomSource source;
    size_t group;
    // The group last opened from each source, to select it again.
    SmartHomeRoomEntry last_groups[SmartHomeRoomSourceCount];
    bool has_last_group[SmartHomeRoomSourceCount];

    FuriThread* thread;
    volatile bool should_stop;
    SmartHomeRoomJob job;

    SmartHomeRoomList groups;
    SmartHomeRoomList items;
    size_t item;
    SmartHomeRoomDevice device;
};

// Lists

static void smart_home_room_list_init(SmartHomeRoomList* list, size_t capacity) {
    list->entries = malloc(capacity * sizeof(SmartHomeRoomEntry));
    list->capacity = capacity;
    list->count = 0;
}

static void smart_home_room_list_start(SmartHomeRoomList* list) {
    list->count = 0;
    list->is_loading = true;
    list->is_ok = false;
    list->error[0] = '\0';
}

static SmartHomeRoomEntry* smart_home_room_list_add(SmartHomeRoomList* list) {
    if(list->count >= list->capacity) {
        return NULL;
    }
    SmartHomeRoomEntry* entry = &list->entries[list->count++];
    memset(entry, 0, sizeof(SmartHomeRoomEntry));
    return entry;
}

static void smart_home_room_list_finish(SmartHomeRoomList* list, const char* error) {
    list->is_loading = false;
    list->is_ok = (error == NULL);
    strlcpy(list->error, (error != NULL) ? error : "", sizeof(list->error));
}

static const char* smart_home_room_get_string(const cJSON* object, const char* name) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, name);
    return cJSON_IsString(item) ? item->valuestring : "";
}

static bool smart_home_room_should_stop_callback(void* context) {
    SmartHomeRoom* instance = context;
    return instance->should_stop;
}

// Lutron

typedef struct {
    LutronLeap* leap;
    LutronPairing* pairing;
    LutronLeapTls tls;
} SmartHomeRoomLutron;

static const char*
    smart_home_room_lutron_open(SmartHomeRoom* instance, SmartHomeRoomLutron* lutron) {
    lutron->leap = lutron_leap_alloc();
    lutron->pairing = lutron_pairing_alloc();
    lutron_leap_set_should_stop_callback(
        lutron->leap, smart_home_room_should_stop_callback, instance);

    if(!lutron_pairing_load(lutron->pairing)) {
        return "No Lutron processor is paired";
    }
    lutron_pairing_get_tls(lutron->pairing, &lutron->tls);

    // Wi-Fi may still be coming up: keep trying for a while before giving up.
    const uint32_t started_tick = furi_get_tick();
    while(!lutron_leap_open(
        lutron->leap,
        lutron->pairing->host,
        LUTRON_LEAP_PORT,
        &lutron->tls,
        SMART_HOME_ROOM_CONNECT_MS)) {
        FURI_LOG_W(TAG, "LEAP: %s", lutron_leap_get_error(lutron->leap));
        const bool is_late = (furi_get_tick() - started_tick) >=
                             furi_ms_to_ticks(SMART_HOME_ROOM_GRACE_MS);
        if(instance->should_stop || is_late) {
            return "Cannot reach the processor";
        }
        lutron_leap_close(lutron->leap);
        furi_delay_ms(SMART_HOME_ROOM_GRACE_RETRY_MS);
    }
    return NULL;
}

static void smart_home_room_lutron_close(SmartHomeRoomLutron* lutron) {
    lutron_leap_free(lutron->leap);
    lutron_pairing_free(lutron->pairing);
}

static cJSON* smart_home_room_lutron_read(SmartHomeRoomLutron* lutron, const char* url) {
    cJSON* response =
        lutron_leap_request(lutron->leap, "ReadRequest", url, NULL, SMART_HOME_ROOM_READ_MS);
    if(lutron_leap_get_status(response) != LUTRON_LEAP_STATUS_OK) {
        FURI_LOG_W(TAG, "%s: %s", url, lutron_leap_get_error(lutron->leap));
        cJSON_Delete(response);
        response = NULL;
    }
    return response;
}

// Whether a zone is of the kind being browsed: a shade, or a light. A light is
// what the processor calls one (Category.IsLight), so an exhaust fan on a
// switch is neither; without a category, anything but a shade is a light.
static bool smart_home_room_lutron_is_match(SmartHomeRoom* instance, const cJSON* zone) {
    const bool is_shade =
        lutron_zone_control_type_is_shade(smart_home_room_get_string(zone, "ControlType"));
    if(smart_home_room_is_shade_target(instance)) {
        return is_shade;
    }
    const cJSON* is_light = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(zone, "Category"), "IsLight");
    return cJSON_IsBool(is_light) ? cJSON_IsTrue(is_light) : !is_shade;
}

static bool smart_home_room_lutron_area_has_match(
    SmartHomeRoom* instance,
    SmartHomeRoomLutron* lutron,
    uint32_t area) {
    char url[SMART_HOME_ROOM_URL_SIZE];
    snprintf(url, sizeof(url), "/area/%lu/associatedzone", area);

    cJSON* response = smart_home_room_lutron_read(lutron, url);
    const cJSON* zone = NULL;
    bool has_match = false;
    cJSON_ArrayForEach(zone, lutron_leap_get_body_item(response, "Zones")) {
        if(smart_home_room_lutron_is_match(instance, zone)) {
            has_match = true;
            break;
        }
    }
    cJSON_Delete(response);
    return has_match;
}

// Areas that hold zones of the kind being browsed (the leaves), named with
// their parent area.
static const char* smart_home_room_lutron_areas(SmartHomeRoom* instance) {
    SmartHomeRoomLutron lutron;
    const char* error = smart_home_room_lutron_open(instance, &lutron);

    if(error == NULL) {
        cJSON* response = smart_home_room_lutron_read(&lutron, "/area");
        const cJSON* areas = lutron_leap_get_body_item(response, "Areas");
        const cJSON* area = NULL;

        if(response == NULL) {
            error = "The processor did not list its areas";
        }
        cJSON_ArrayForEach(area, areas) {
            if(instance->should_stop) {
                break;
            }
            if(!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(area, "IsLeaf")) ||
               !smart_home_room_lutron_area_has_match(
                   instance, &lutron, lutron_leap_get_href_id(area))) {
                continue;
            }
            SmartHomeRoomEntry* entry = smart_home_room_list_add(&instance->groups);
            if(entry == NULL) {
                break;
            }
            entry->number = lutron_leap_get_href_id(area);
            strlcpy(entry->name, smart_home_room_get_string(area, "Name"), sizeof(entry->name));

            const uint32_t parent_id =
                lutron_leap_get_href_id(cJSON_GetObjectItemCaseSensitive(area, "Parent"));
            const cJSON* parent = NULL;
            cJSON_ArrayForEach(parent, areas) {
                if((parent_id != 0) && (lutron_leap_get_href_id(parent) == parent_id)) {
                    strlcpy(
                        entry->detail,
                        smart_home_room_get_string(parent, "Name"),
                        sizeof(entry->detail));
                    break;
                }
            }
        }
        cJSON_Delete(response);
    }

    smart_home_room_lutron_close(&lutron);
    return error;
}

static const char* smart_home_room_lutron_zones(SmartHomeRoom* instance) {
    SmartHomeRoomLutron lutron;
    const char* error = smart_home_room_lutron_open(instance, &lutron);

    if(error == NULL) {
        char url[SMART_HOME_ROOM_URL_SIZE];
        snprintf(
            url,
            sizeof(url),
            "/area/%lu/associatedzone",
            instance->groups.entries[instance->group].number);

        cJSON* response = smart_home_room_lutron_read(&lutron, url);
        const cJSON* zone = NULL;
        if(response == NULL) {
            error = "The processor did not list the zones";
        }
        cJSON_ArrayForEach(zone, lutron_leap_get_body_item(response, "Zones")) {
            const char* control_type = smart_home_room_get_string(zone, "ControlType");
            if(!smart_home_room_lutron_is_match(instance, zone)) {
                continue;
            }
            SmartHomeRoomEntry* entry = smart_home_room_list_add(&instance->items);
            if(entry == NULL) {
                break;
            }
            entry->number = lutron_leap_get_href_id(zone);
            strlcpy(entry->name, smart_home_room_get_string(zone, "Name"), sizeof(entry->name));
            strlcpy(entry->detail, control_type, sizeof(entry->detail));
        }
        cJSON_Delete(response);
    }

    smart_home_room_lutron_close(&lutron);
    return error;
}

// Hue

typedef struct {
    LanHttp* http;
    HueBridge* bridge;
    FuriString* headers;
    FuriString* body;
    FuriString* error;
} SmartHomeRoomHue;

static const char* smart_home_room_hue_open(SmartHomeRoom* instance, SmartHomeRoomHue* hue) {
    hue->http = lan_http_alloc();
    hue->bridge = malloc(sizeof(HueBridge));
    hue->headers = furi_string_alloc();
    hue->body = furi_string_alloc();
    hue->error = furi_string_alloc();
    lan_http_set_should_stop_callback(hue->http, smart_home_room_should_stop_callback, instance);

    return hue_bridge_load(hue->bridge) ? NULL : "No Hue bridge is paired";
}

static void smart_home_room_hue_close(SmartHomeRoomHue* hue) {
    furi_string_free(hue->error);
    furi_string_free(hue->body);
    furi_string_free(hue->headers);
    // The application key is a secret.
    memset(hue->bridge, 0, sizeof(HueBridge));
    free(hue->bridge);
    lan_http_free(hue->http);
}

// Send a CLIP v2 request; returns the response (with its "data" array), or NULL.
static cJSON* smart_home_room_hue_request(
    SmartHomeRoomHue* hue,
    const char* method,
    const char* path,
    const char* body) {
    LanHttpRequest request;
    hue_bridge_prepare_request(hue->bridge, true, hue->headers, &request);
    request.method = method;
    request.path = path;
    request.body = body;
    request.timeout_ms = SMART_HOME_ROOM_READ_MS;
    request.response_size_max = SMART_HOME_ROOM_HUE_RESPONSE_MAX;

    int http_status = 0;
    const LanHttpStatus status =
        lan_http_request(hue->http, &request, &http_status, hue->body, hue->error);
    cJSON* json = NULL;
    if((status == LanHttpStatusOk) && (http_status == HUE_CLIP_HTTP_STATUS_OK)) {
        json = cJSON_ParseWithLength(furi_string_get_cstr(hue->body), furi_string_size(hue->body));
    } else {
        FURI_LOG_W(
            TAG, "%s %s: HTTP %d, %s", method, path, http_status, furi_string_get_cstr(hue->error));
    }
    furi_string_reset(hue->body);
    return json;
}

static cJSON* smart_home_room_hue_get(SmartHomeRoomHue* hue, const char* path) {
    return smart_home_room_hue_request(hue, "GET", path, NULL);
}

static const char* smart_home_room_hue_service(const cJSON* resource, const char* rtype) {
    const cJSON* service = NULL;
    cJSON_ArrayForEach(service, cJSON_GetObjectItemCaseSensitive(resource, "services")) {
        if(strcmp(smart_home_room_get_string(service, "rtype"), rtype) == 0) {
            return smart_home_room_get_string(service, "rid");
        }
    }
    return "";
}

static const char* smart_home_room_get_name(const cJSON* resource) {
    return smart_home_room_get_string(
        cJSON_GetObjectItemCaseSensitive(resource, "metadata"), "name");
}

// A light, and the device it belongs to: a room lists devices, a zone lights.
typedef struct {
    char id[ROOM_CONFIG_HUE_ID_SIZE];
    char owner[ROOM_CONFIG_HUE_ID_SIZE];
} SmartHomeRoomHueLight;

static bool smart_home_room_hue_read_lights(
    SmartHomeRoomHue* hue,
    SmartHomeRoomHueLight* lights,
    size_t capacity,
    size_t* out_count) {
    cJSON* json = smart_home_room_hue_get(hue, HUE_CLIP_PATH_LIGHT);
    const bool is_read = (json != NULL);
    const cJSON* light = NULL;
    size_t count = 0;
    cJSON_ArrayForEach(light, cJSON_GetObjectItemCaseSensitive(json, "data")) {
        if(count >= capacity) {
            break;
        }
        strlcpy(
            lights[count].id, smart_home_room_get_string(light, "id"), ROOM_CONFIG_HUE_ID_SIZE);
        strlcpy(
            lights[count].owner,
            smart_home_room_get_string(cJSON_GetObjectItemCaseSensitive(light, "owner"), "rid"),
            ROOM_CONFIG_HUE_ID_SIZE);
        ++count;
    }
    cJSON_Delete(json);
    *out_count = count;
    return is_read;
}

// Whether a room or zone holds any of the lights.
static bool smart_home_room_hue_has_light(
    const cJSON* resource,
    const SmartHomeRoomHueLight* lights,
    size_t light_count) {
    const cJSON* child = NULL;
    cJSON_ArrayForEach(child, cJSON_GetObjectItemCaseSensitive(resource, "children")) {
        const char* rid = smart_home_room_get_string(child, "rid");
        for(size_t i = 0; i < light_count; ++i) {
            if((strcmp(lights[i].id, rid) == 0) || (strcmp(lights[i].owner, rid) == 0)) {
                return true;
            }
        }
    }
    return false;
}

// Rooms, then zones, that hold lights; each controlled through its grouped light.
static const char* smart_home_room_hue_groups(SmartHomeRoom* instance) {
    SmartHomeRoomHue hue;
    const char* error = smart_home_room_hue_open(instance, &hue);
    static const struct {
        const char* path;
        bool is_zone;
    } kinds[] = {
        {SMART_HOME_ROOM_HUE_PATH_ROOM, false},
        {SMART_HOME_ROOM_HUE_PATH_ZONE, true},
    };
    SmartHomeRoomHueLight* lights =
        malloc(SMART_HOME_ROOM_HUE_LIGHTS_MAX * sizeof(SmartHomeRoomHueLight));
    size_t light_count = 0;

    if((error == NULL) && !smart_home_room_hue_read_lights(
                              &hue, lights, SMART_HOME_ROOM_HUE_LIGHTS_MAX, &light_count)) {
        error = "Cannot read the Hue lights";
    }

    for(size_t k = 0; (k < COUNT_OF(kinds)) && (error == NULL); ++k) {
        cJSON* json = smart_home_room_hue_get(&hue, kinds[k].path);
        const cJSON* resource = NULL;
        if(json == NULL) {
            error = "Cannot read the Hue bridge";
        }
        cJSON_ArrayForEach(resource, cJSON_GetObjectItemCaseSensitive(json, "data")) {
            const char* group_id = smart_home_room_hue_service(resource, "grouped_light");
            if(!hue_bridge_is_valid_resource_id(group_id) ||
               !smart_home_room_hue_has_light(resource, lights, light_count)) {
                continue;
            }
            SmartHomeRoomEntry* entry = smart_home_room_list_add(&instance->groups);
            if(entry == NULL) {
                break;
            }
            strlcpy(entry->id, group_id, sizeof(entry->id));
            strlcpy(
                entry->source_id,
                smart_home_room_get_string(resource, "id"),
                sizeof(entry->source_id));
            entry->is_hue_zone = kinds[k].is_zone;
            strlcpy(entry->name, smart_home_room_get_name(resource), sizeof(entry->name));
            strlcpy(
                entry->detail, kinds[k].is_zone ? "Hue zone" : "Hue room", sizeof(entry->detail));
        }
        cJSON_Delete(json);
    }

    free(lights);
    smart_home_room_hue_close(&hue);
    return error;
}

static bool smart_home_room_hue_is_child(
    char children[][ROOM_CONFIG_HUE_ID_SIZE],
    size_t count,
    const char* id) {
    for(size_t i = 0; i < count; ++i) {
        if(strcmp(children[i], id) == 0) {
            return true;
        }
    }
    return false;
}

// The whole group first, then each light in it. A room lists devices, a zone
// lists lights; a light matches either itself or its device.
static const char* smart_home_room_hue_lights(SmartHomeRoom* instance) {
    const SmartHomeRoomEntry* group = &instance->groups.entries[instance->group];
    SmartHomeRoomHue hue;
    const char* error = smart_home_room_hue_open(instance, &hue);
    char(*children)[ROOM_CONFIG_HUE_ID_SIZE] =
        malloc(SMART_HOME_ROOM_HUE_CHILDREN_MAX * ROOM_CONFIG_HUE_ID_SIZE);
    size_t child_count = 0;

    if(error == NULL) {
        SmartHomeRoomEntry* whole = smart_home_room_list_add(&instance->items);
        strlcpy(whole->id, group->id, sizeof(whole->id));
        whole->is_hue_group = true;
        // A long room name is cut short.
        strlcpy(whole->name, "All of ", sizeof(whole->name));
        strlcat(whole->name, group->name, sizeof(whole->name));
        strlcpy(whole->detail, group->detail, sizeof(whole->detail));

        char path[HUE_CLIP_PATH_RESOURCE_SIZE];
        snprintf(
            path,
            sizeof(path),
            "%s/%s",
            group->is_hue_zone ? SMART_HOME_ROOM_HUE_PATH_ZONE : SMART_HOME_ROOM_HUE_PATH_ROOM,
            group->source_id);
        cJSON* json = smart_home_room_hue_get(&hue, path);
        const cJSON* child = NULL;
        const cJSON* resource =
            cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(json, "data"), 0);
        if(json == NULL) {
            error = "Cannot read the Hue bridge";
        }
        cJSON_ArrayForEach(child, cJSON_GetObjectItemCaseSensitive(resource, "children")) {
            if(child_count < SMART_HOME_ROOM_HUE_CHILDREN_MAX) {
                strlcpy(
                    children[child_count++],
                    smart_home_room_get_string(child, "rid"),
                    ROOM_CONFIG_HUE_ID_SIZE);
            }
        }
        cJSON_Delete(json);
    }

    if(error == NULL) {
        cJSON* json = smart_home_room_hue_get(&hue, HUE_CLIP_PATH_LIGHT);
        const cJSON* light = NULL;
        if(json == NULL) {
            error = "Cannot read the Hue lights";
        }
        cJSON_ArrayForEach(light, cJSON_GetObjectItemCaseSensitive(json, "data")) {
            const char* id = smart_home_room_get_string(light, "id");
            const char* owner = smart_home_room_get_string(
                cJSON_GetObjectItemCaseSensitive(light, "owner"), "rid");
            const bool is_member = smart_home_room_hue_is_child(children, child_count, id) ||
                                   smart_home_room_hue_is_child(children, child_count, owner);
            if(!is_member || !hue_bridge_is_valid_resource_id(id)) {
                continue;
            }
            SmartHomeRoomEntry* entry = smart_home_room_list_add(&instance->items);
            if(entry == NULL) {
                break;
            }
            strlcpy(entry->id, id, sizeof(entry->id));
            strlcpy(entry->name, smart_home_room_get_name(light), sizeof(entry->name));
            strlcpy(entry->detail, "Hue light", sizeof(entry->detail));
        }
        cJSON_Delete(json);
    }

    free(children);
    smart_home_room_hue_close(&hue);
    return error;
}

// One device: its status, and showing which one it is

static void
    smart_home_room_format_status(SmartHomeRoom* instance, bool is_shade, bool is_on, int level) {
    char* out = instance->device.status;
    const size_t size = sizeof(instance->device.status);
    if(is_shade) {
        if(level <= 0) {
            snprintf(out, size, "Closed");
        } else if(level >= SMART_HOME_ROOM_LEVEL_FULL) {
            snprintf(out, size, "Open");
        } else {
            snprintf(out, size, "%d%% open", level);
        }
    } else if(!is_on || (level <= 0)) {
        snprintf(out, size, "Off");
    } else if(level >= SMART_HOME_ROOM_LEVEL_FULL) {
        snprintf(out, size, "On, full");
    } else {
        snprintf(out, size, "On, %d%%", level);
    }
    instance->device.is_known = true;
}

// A zone's level 0..100, or -1.
static int smart_home_room_lutron_read_level(SmartHomeRoomLutron* lutron, uint32_t zone) {
    char url[SMART_HOME_ROOM_URL_SIZE];
    snprintf(url, sizeof(url), "/zone/%lu/status", zone);

    cJSON* response = smart_home_room_lutron_read(lutron, url);
    const cJSON* status = lutron_leap_get_body_item(response, "ZoneStatus");
    const cJSON* level = cJSON_GetObjectItemCaseSensitive(status, "Level");
    const cJSON* switched = cJSON_GetObjectItemCaseSensitive(status, "SwitchedLevel");
    int out = -1;
    if(cJSON_IsNumber(level)) {
        out = CLAMP(level->valueint, SMART_HOME_ROOM_LEVEL_FULL, 0);
    } else if(cJSON_IsString(switched)) {
        out = (strcmp(switched->valuestring, "On") == 0) ? SMART_HOME_ROOM_LEVEL_FULL : 0;
    }
    cJSON_Delete(response);
    return out;
}

static void smart_home_room_lutron_go_to(
    SmartHomeRoomLutron* lutron,
    uint32_t zone,
    LutronZoneKind kind,
    int level,
    FuriString* error) {
    if(!lutron_zone_command(
           lutron->leap, zone, lutron_zone_make_level_body(kind, (uint32_t)level), error)) {
        FURI_LOG_W(TAG, "Zone %lu: %s", zone, furi_string_get_cstr(error));
    }
}

// A light flashes (off and back, or on and back); a shade moves a little and
// back. Always put back, even when asked to stop.
static const char* smart_home_room_lutron_device(SmartHomeRoom* instance, bool is_indicating) {
    const uint32_t zone = instance->items.entries[instance->item].number;
    SmartHomeRoomLutron lutron;
    const char* error = smart_home_room_lutron_open(instance, &lutron);
    FuriString* text = furi_string_alloc();
    LutronZoneKind kind = LutronZoneKindLevel;
    bool is_shade = false;
    int level = -1;

    if((error == NULL) &&
       !lutron_zone_read_kind(lutron.leap, zone, &kind, &is_shade, NULL, text)) {
        FURI_LOG_W(TAG, "%s", furi_string_get_cstr(text));
        error = "Cannot read the zone";
    }
    if(error == NULL) {
        level = smart_home_room_lutron_read_level(&lutron, zone);
        if(level < 0) {
            error = "Cannot read its status";
        }
    }

    if((error == NULL) && is_indicating) {
        if(is_shade) {
            const int jog = (level >= SMART_HOME_ROOM_LEVEL_FULL / 2) ?
                                (level - SMART_HOME_ROOM_JOG_LEVEL) :
                                (level + SMART_HOME_ROOM_JOG_LEVEL);
            smart_home_room_lutron_go_to(&lutron, zone, kind, jog, text);
            furi_delay_ms(SMART_HOME_ROOM_JOG_MS);
            smart_home_room_lutron_go_to(&lutron, zone, kind, level, text);
        } else {
            const int flash = (level > 0) ? 0 : SMART_HOME_ROOM_LEVEL_FULL;
            for(size_t i = 0; i < SMART_HOME_ROOM_FLASH_COUNT; ++i) {
                smart_home_room_lutron_go_to(&lutron, zone, kind, flash, text);
                furi_delay_ms(SMART_HOME_ROOM_FLASH_MS);
                smart_home_room_lutron_go_to(&lutron, zone, kind, level, text);
                furi_delay_ms(SMART_HOME_ROOM_FLASH_MS);
            }
        }
    }

    if(error == NULL) {
        smart_home_room_format_status(instance, is_shade, true, level);
    }
    furi_string_free(text);
    smart_home_room_lutron_close(&lutron);
    return error;
}

// A Hue light or group breathes (the bridge's own way to show which it is).
static const char* smart_home_room_hue_device(SmartHomeRoom* instance, bool is_indicating) {
    const SmartHomeRoomEntry* entry = &instance->items.entries[instance->item];
    SmartHomeRoomHue hue;
    const char* error = smart_home_room_hue_open(instance, &hue);
    char path[HUE_CLIP_PATH_RESOURCE_SIZE];
    snprintf(
        path,
        sizeof(path),
        "%s/%s",
        entry->is_hue_group ? SMART_HOME_ROOM_HUE_PATH_GROUP : HUE_CLIP_PATH_LIGHT,
        entry->id);

    if((error == NULL) && is_indicating) {
        cJSON* json = smart_home_room_hue_request(&hue, "PUT", path, SMART_HOME_ROOM_HUE_BREATHE);
        if(json == NULL) {
            error = "The bridge refused";
        }
        cJSON_Delete(json);
    }

    if(error == NULL) {
        cJSON* json = smart_home_room_hue_get(&hue, path);
        const cJSON* resource =
            cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(json, "data"), 0);
        const cJSON* on = cJSON_GetObjectItemCaseSensitive(
            cJSON_GetObjectItemCaseSensitive(resource, "on"), "on");
        const cJSON* brightness = cJSON_GetObjectItemCaseSensitive(
            cJSON_GetObjectItemCaseSensitive(resource, "dimming"), "brightness");
        if(!cJSON_IsBool(on)) {
            error = "Cannot read its status";
        } else {
            const int level = cJSON_IsNumber(brightness) ? (int)(brightness->valuedouble + 0.5) :
                                                           SMART_HOME_ROOM_LEVEL_FULL;
            smart_home_room_format_status(
                instance, false, cJSON_IsTrue(on), MAX(level, cJSON_IsTrue(on) ? 1 : 0));
        }
        cJSON_Delete(json);
    }

    smart_home_room_hue_close(&hue);
    return error;
}

// Worker

static int32_t smart_home_room_thread(void* context) {
    SmartHomeRoom* instance = context;
    const bool is_lutron = (instance->source == SmartHomeRoomSourceLutron);
    const char* error = NULL;

    if(instance->job == SmartHomeRoomJobGroups) {
        error = is_lutron ? smart_home_room_lutron_areas(instance) :
                            smart_home_room_hue_groups(instance);
        smart_home_room_list_finish(&instance->groups, error);
    } else if(instance->job == SmartHomeRoomJobItems) {
        error = is_lutron ? smart_home_room_lutron_zones(instance) :
                            smart_home_room_hue_lights(instance);
        smart_home_room_list_finish(&instance->items, error);
    } else {
        const bool is_indicating = (instance->job == SmartHomeRoomJobIndicate);
        error = is_lutron ? smart_home_room_lutron_device(instance, is_indicating) :
                            smart_home_room_hue_device(instance, is_indicating);
        if(error != NULL) {
            strlcpy(instance->device.status, error, sizeof(instance->device.status));
            instance->device.is_known = false;
        }
        instance->device.is_indicating = false;
        instance->device.is_loading = false;
    }

    if(!instance->should_stop) {
        instance->callback(instance->context);
    }
    return 0;
}

static void smart_home_room_join(SmartHomeRoom* instance) {
    if(instance->thread != NULL) {
        instance->should_stop = true;
        furi_thread_join(instance->thread);
        furi_thread_free(instance->thread);
        instance->thread = NULL;
    }
}

static void smart_home_room_start(SmartHomeRoom* instance, SmartHomeRoomJob job) {
    smart_home_room_join(instance);
    instance->job = job;
    instance->should_stop = false;
    instance->thread = furi_thread_alloc_ex(
        "SmartHomeRoom", SMART_HOME_ROOM_STACK_SIZE, smart_home_room_thread, instance);
    furi_thread_start(instance->thread);
}

// Public API

SmartHomeRoom* smart_home_room_alloc(SmartHomeRoomCallback callback, void* context) {
    furi_check(callback);

    SmartHomeRoom* instance = malloc(sizeof(SmartHomeRoom));
    memset(instance, 0, sizeof(SmartHomeRoom));
    instance->callback = callback;
    instance->context = context;
    smart_home_room_list_init(&instance->groups, SMART_HOME_ROOM_GROUPS_MAX);
    smart_home_room_list_init(&instance->items, SMART_HOME_ROOM_ITEMS_MAX);
    return instance;
}

void smart_home_room_free(SmartHomeRoom* instance) {
    furi_check(instance);
    smart_home_room_join(instance);
    free(instance->groups.entries);
    free(instance->items.entries);
    free(instance);
}

RoomConfig* smart_home_room_get_config(SmartHomeRoom* instance) {
    furi_check(instance);
    return &instance->config;
}

bool smart_home_room_load_config(SmartHomeRoom* instance, FuriString* error) {
    furi_check(instance);
    const bool is_loaded = room_config_load(&instance->config, error);
    if(is_loaded) {
        room_config_spread(&instance->config);
    }
    return is_loaded;
}

bool smart_home_room_is_shade_target(const SmartHomeRoom* instance) {
    furi_check(instance);
    const RoomIcon icon = instance->config.targets[instance->target].icon;
    return (icon == RoomIconShadeLeft) || (icon == RoomIconShadeRight);
}

bool smart_home_room_save_config(SmartHomeRoom* instance) {
    furi_check(instance);
    return room_config_save(&instance->config);
}

size_t smart_home_room_get_target(const SmartHomeRoom* instance) {
    furi_check(instance);
    return instance->target;
}

void smart_home_room_set_target(SmartHomeRoom* instance, size_t target) {
    furi_check(instance);
    furi_check(target < instance->config.target_count);
    instance->target = target;
}

SmartHomeRoomSource smart_home_room_get_source(const SmartHomeRoom* instance) {
    furi_check(instance);
    return instance->source;
}

bool smart_home_room_is_paired(SmartHomeRoomSource source) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    const bool is_paired = storage_file_exists(
        storage,
        (source == SmartHomeRoomSourceLutron) ? SMART_HOME_ROOM_LUTRON_CERT_PATH :
                                                SMART_HOME_ROOM_HUE_BRIDGE_PATH);
    furi_record_close(RECORD_STORAGE);
    return is_paired;
}

void smart_home_room_load_groups(SmartHomeRoom* instance, SmartHomeRoomSource source) {
    furi_check(instance);
    smart_home_room_join(instance);
    instance->source = source;
    smart_home_room_list_start(&instance->groups);
    smart_home_room_start(instance, SmartHomeRoomJobGroups);
}

void smart_home_room_load_items(SmartHomeRoom* instance, size_t group) {
    furi_check(instance);
    furi_check(group < instance->groups.count);
    smart_home_room_join(instance);
    instance->group = group;
    instance->last_groups[instance->source] = instance->groups.entries[group];
    instance->has_last_group[instance->source] = true;
    instance->item = 0;
    smart_home_room_list_start(&instance->items);
    smart_home_room_start(instance, SmartHomeRoomJobItems);
}

void smart_home_room_cancel(SmartHomeRoom* instance) {
    furi_check(instance);
    instance->should_stop = true;
}

const SmartHomeRoomList* smart_home_room_get_groups(const SmartHomeRoom* instance) {
    furi_check(instance);
    return &instance->groups;
}

const SmartHomeRoomList* smart_home_room_get_items(const SmartHomeRoom* instance) {
    furi_check(instance);
    return &instance->items;
}

int smart_home_room_get_last_group(const SmartHomeRoom* instance) {
    furi_check(instance);
    if(instance->groups.is_loading || !instance->has_last_group[instance->source]) {
        return -1;
    }
    const SmartHomeRoomEntry* last = &instance->last_groups[instance->source];
    for(size_t i = 0; i < instance->groups.count; ++i) {
        const SmartHomeRoomEntry* entry = &instance->groups.entries[i];
        if((entry->number == last->number) && (strcmp(entry->id, last->id) == 0)) {
            return (int)i;
        }
    }
    return -1;
}

const SmartHomeRoomEntry* smart_home_room_get_group(const SmartHomeRoom* instance) {
    furi_check(instance);
    return &instance->groups.entries[instance->group];
}

static void smart_home_room_start_device(
    SmartHomeRoom* instance,
    SmartHomeRoomJob job,
    bool is_indicating) {
    smart_home_room_join(instance);
    instance->device.is_loading = true;
    instance->device.is_indicating = is_indicating;
    smart_home_room_start(instance, job);
}

void smart_home_room_select_item(SmartHomeRoom* instance, size_t item) {
    furi_check(instance);
    furi_check(item < instance->items.count);
    smart_home_room_join(instance);
    instance->item = item;
    memset(&instance->device, 0, sizeof(instance->device));
    smart_home_room_start_device(instance, SmartHomeRoomJobStatus, false);
}

size_t smart_home_room_get_selected_item(const SmartHomeRoom* instance) {
    furi_check(instance);
    return instance->item;
}

void smart_home_room_indicate(SmartHomeRoom* instance) {
    furi_check(instance);
    furi_check(instance->item < instance->items.count);
    smart_home_room_start_device(instance, SmartHomeRoomJobIndicate, true);
}

const SmartHomeRoomDevice* smart_home_room_get_device(const SmartHomeRoom* instance) {
    furi_check(instance);
    return &instance->device;
}

static bool smart_home_room_is_lutron(const SmartHomeRoom* instance) {
    return instance->source == SmartHomeRoomSourceLutron;
}

bool smart_home_room_item_is_added(SmartHomeRoom* instance, size_t item) {
    furi_check(instance);
    furi_check(item < instance->items.count);
    const SmartHomeRoomEntry* entry = &instance->items.entries[item];
    const RoomTarget* target = &instance->config.targets[instance->target];

    return smart_home_room_is_lutron(instance) ?
               (room_config_find_zone(target, entry->number) >= 0) :
               (room_config_find_hue(target, entry->id) >= 0);
}

bool smart_home_room_toggle_item(SmartHomeRoom* instance, size_t item) {
    furi_check(instance);
    furi_check(item < instance->items.count);
    const SmartHomeRoomEntry* entry = &instance->items.entries[item];
    RoomTarget* target = &instance->config.targets[instance->target];
    bool is_done = false;

    // Where it is, for the editor: "Main Suite › Bedroom", or the Hue room.
    char place[ROOM_CONFIG_PLACE_SIZE] = "";
    if(instance->group < instance->groups.count) {
        const SmartHomeRoomEntry* group = &instance->groups.entries[instance->group];
        if(smart_home_room_is_lutron(instance) && (group->detail[0] != '\0')) {
            strlcpy(place, group->detail, sizeof(place));
            strlcat(place, " › ", sizeof(place));
        }
        strlcat(place, group->name, sizeof(place));
    }

    if(smart_home_room_is_lutron(instance)) {
        is_done = room_config_remove_zone(target, entry->number) ||
                  room_config_add_zone(target, entry->number, entry->name, place);
    } else {
        is_done = room_config_remove_hue(target, entry->id) ||
                  room_config_add_hue(target, entry->id, entry->name, place);
    }

    return is_done && room_config_save(&instance->config);
}
