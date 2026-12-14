#include "room_catalog.h"
#include "room_config.h"

#include <cjson/cJSON.h>
#include <lutron/lutron_leap.h>
#include <lutron/lutron_pairing.h>
#include <lutron/lutron_zone.h>
#include <hue/hue_bridge.h>
#include <hue/hue_clip.h>
#include <lan_http/lan_http.h>

#define TAG "RoomCatalog"

// TLS handshakes and the Hue light list.
#define ROOM_CATALOG_STACK_SIZE       (16U * 1024U)
#define ROOM_CATALOG_CONNECT_MS       (20000U)
#define ROOM_CATALOG_READ_MS          (10000U)
#define ROOM_CATALOG_HUE_RESPONSE_MAX (64U * 1024U)
#define ROOM_CATALOG_URL_SIZE         (48)
#define ROOM_CATALOG_PLACE_SEPARATOR  " › "
#define ROOM_CATALOG_EMPTY            "{\"error\":null,\"devices\":[]}"

#define ROOM_CATALOG_HUE_PATH_ROOM "/clip/v2/resource/room"
#define ROOM_CATALOG_HUE_PATH_ZONE "/clip/v2/resource/zone"

struct RoomCatalog {
    FuriMutex* mutex;
    FuriThread* thread;
    volatile bool should_stop;
    volatile bool is_loading;
    bool is_started;
    FuriString* lutron; // the "lutron" member, as JSON
    FuriString* hue; // the "hue" member, as JSON
};

static bool room_catalog_should_stop_callback(void* context) {
    RoomCatalog* instance = context;
    return instance->should_stop;
}

static const char* room_catalog_get_string(const cJSON* object, const char* name) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, name);
    return cJSON_IsString(item) ? item->valuestring : "";
}

static cJSON* room_catalog_add_device(
    cJSON* devices,
    const char* name,
    const char* place,
    const char* kind,
    bool is_shade,
    bool is_light) {
    cJSON* device = cJSON_CreateObject();
    cJSON_AddStringToObject(device, "name", name);
    cJSON_AddStringToObject(device, "place", place);
    cJSON_AddStringToObject(device, "kind", kind);
    cJSON_AddBoolToObject(device, "is_shade", is_shade);
    cJSON_AddBoolToObject(device, "is_light", is_light);
    cJSON_AddItemToArray(devices, device);
    return device;
}

// Publishes a system's part of the catalog.
static void room_catalog_publish(
    RoomCatalog* instance,
    FuriString* target,
    cJSON* devices,
    const char* error) {
    cJSON* part = cJSON_CreateObject();
    if(error != NULL) {
        cJSON_AddStringToObject(part, "error", error);
    } else {
        cJSON_AddNullToObject(part, "error");
    }
    cJSON_AddItemToObject(part, "devices", devices);
    char* text = cJSON_PrintUnformatted(part);
    cJSON_Delete(part);

    furi_check(furi_mutex_acquire(instance->mutex, FuriWaitForever) == FuriStatusOk);
    furi_string_set_str(target, (text != NULL) ? text : ROOM_CATALOG_EMPTY);
    furi_mutex_release(instance->mutex);
    cJSON_free(text);
}

// Lutron: every zone in every leaf area, with where it is.

static cJSON* room_catalog_lutron_read(LutronLeap* leap, const char* url) {
    cJSON* response = lutron_leap_request(leap, "ReadRequest", url, NULL, ROOM_CATALOG_READ_MS);
    if(lutron_leap_get_status(response) != LUTRON_LEAP_STATUS_OK) {
        FURI_LOG_W(TAG, "%s: %s", url, lutron_leap_get_error(leap));
        cJSON_Delete(response);
        response = NULL;
    }
    return response;
}

static const char* room_catalog_area_name(const cJSON* areas, uint32_t id) {
    const cJSON* area = NULL;
    cJSON_ArrayForEach(area, areas) {
        if((id != 0) && (lutron_leap_get_href_id(area) == id)) {
            return room_catalog_get_string(area, "Name");
        }
    }
    return "";
}

static void room_catalog_lutron_area(
    RoomCatalog* instance,
    LutronLeap* leap,
    const cJSON* areas,
    const cJSON* area,
    cJSON* devices) {
    char url[ROOM_CATALOG_URL_SIZE];
    snprintf(url, sizeof(url), "/area/%lu/associatedzone", lutron_leap_get_href_id(area));

    char place[ROOM_CONFIG_PLACE_SIZE];
    const char* parent = room_catalog_area_name(
        areas, lutron_leap_get_href_id(cJSON_GetObjectItemCaseSensitive(area, "Parent")));
    strlcpy(place, parent, sizeof(place));
    if(parent[0] != '\0') {
        strlcat(place, ROOM_CATALOG_PLACE_SEPARATOR, sizeof(place));
    }
    strlcat(place, room_catalog_get_string(area, "Name"), sizeof(place));

    cJSON* response = room_catalog_lutron_read(leap, url);
    const cJSON* zone = NULL;
    cJSON_ArrayForEach(zone, lutron_leap_get_body_item(response, "Zones")) {
        if(instance->should_stop) {
            break;
        }
        const char* control_type = room_catalog_get_string(zone, "ControlType");
        const bool is_shade = lutron_zone_control_type_is_shade(control_type);
        // A light is what the processor calls one, so an exhaust fan on a
        // switch is neither; without a category, anything but a shade is.
        const cJSON* is_light = cJSON_GetObjectItemCaseSensitive(
            cJSON_GetObjectItemCaseSensitive(zone, "Category"), "IsLight");
        cJSON* device = room_catalog_add_device(
            devices,
            room_catalog_get_string(zone, "Name"),
            place,
            control_type,
            is_shade,
            cJSON_IsBool(is_light) ? cJSON_IsTrue(is_light) : !is_shade);
        cJSON_AddNumberToObject(device, "zone", lutron_leap_get_href_id(zone));
    }
    cJSON_Delete(response);
}

static const char* room_catalog_lutron(RoomCatalog* instance, cJSON* devices) {
    LutronLeap* leap = lutron_leap_alloc();
    LutronPairing* pairing = lutron_pairing_alloc();
    LutronLeapTls tls;
    const char* error = NULL;
    lutron_leap_set_should_stop_callback(leap, room_catalog_should_stop_callback, instance);

    do {
        if(!lutron_pairing_load(pairing)) {
            error = "No Lutron processor is paired";
            break;
        }
        lutron_pairing_get_tls(pairing, &tls);
        if(!lutron_leap_open(
               leap, pairing->host, LUTRON_LEAP_PORT, &tls, ROOM_CATALOG_CONNECT_MS)) {
            FURI_LOG_W(TAG, "LEAP: %s", lutron_leap_get_error(leap));
            error = "Cannot reach the Lutron processor";
            break;
        }

        cJSON* response = room_catalog_lutron_read(leap, "/area");
        const cJSON* areas = lutron_leap_get_body_item(response, "Areas");
        const cJSON* area = NULL;
        if(response == NULL) {
            error = "The Lutron processor did not list its areas";
        }
        cJSON_ArrayForEach(area, areas) {
            if(instance->should_stop) {
                break;
            }
            if(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(area, "IsLeaf"))) {
                room_catalog_lutron_area(instance, leap, areas, area, devices);
            }
        }
        cJSON_Delete(response);
    } while(false);

    lutron_leap_free(leap);
    lutron_pairing_free(pairing);
    return error;
}

// Hue: each room and zone as a whole, then each light, placed in its room.

typedef struct {
    LanHttp* http;
    HueBridge* bridge;
    FuriString* headers;
    FuriString* body;
    FuriString* error;
} RoomCatalogHue;

static cJSON* room_catalog_hue_get(RoomCatalogHue* hue, const char* path) {
    LanHttpRequest request;
    hue_bridge_prepare_request(hue->bridge, true, hue->headers, &request);
    request.method = "GET";
    request.path = path;
    request.body = NULL;
    request.timeout_ms = ROOM_CATALOG_READ_MS;
    request.response_size_max = ROOM_CATALOG_HUE_RESPONSE_MAX;

    int http_status = 0;
    const LanHttpStatus status =
        lan_http_request(hue->http, &request, &http_status, hue->body, hue->error);
    cJSON* json = NULL;
    if((status == LanHttpStatusOk) && (http_status == HUE_CLIP_HTTP_STATUS_OK)) {
        json = cJSON_ParseWithLength(furi_string_get_cstr(hue->body), furi_string_size(hue->body));
    } else {
        FURI_LOG_W(
            TAG, "GET %s: HTTP %d, %s", path, http_status, furi_string_get_cstr(hue->error));
    }
    furi_string_reset(hue->body);
    return json;
}

static const char* room_catalog_hue_name(const cJSON* resource) {
    return room_catalog_get_string(cJSON_GetObjectItemCaseSensitive(resource, "metadata"), "name");
}

static const char* room_catalog_hue_service(const cJSON* resource, const char* rtype) {
    const cJSON* service = NULL;
    cJSON_ArrayForEach(service, cJSON_GetObjectItemCaseSensitive(resource, "services")) {
        if(strcmp(room_catalog_get_string(service, "rtype"), rtype) == 0) {
            return room_catalog_get_string(service, "rid");
        }
    }
    return "";
}

static bool room_catalog_hue_has_child(const cJSON* resource, const char* id) {
    const cJSON* child = NULL;
    cJSON_ArrayForEach(child, cJSON_GetObjectItemCaseSensitive(resource, "children")) {
        if((id[0] != '\0') && (strcmp(room_catalog_get_string(child, "rid"), id) == 0)) {
            return true;
        }
    }
    return false;
}

// Rooms and zones as wholes; the rooms are kept to place the lights.
static void room_catalog_hue_groups(
    RoomCatalogHue* hue,
    const char* path,
    bool is_zone,
    cJSON* devices,
    cJSON** out_rooms) {
    cJSON* json = room_catalog_hue_get(hue, path);
    const cJSON* resource = NULL;
    cJSON_ArrayForEach(resource, cJSON_GetObjectItemCaseSensitive(json, "data")) {
        const char* group_id = room_catalog_hue_service(resource, "grouped_light");
        if(!hue_bridge_is_valid_resource_id(group_id)) {
            continue;
        }
        char name[ROOM_CONFIG_NAME_SIZE + 8];
        snprintf(name, sizeof(name), "All of %s", room_catalog_hue_name(resource));
        cJSON* device = room_catalog_add_device(
            devices, name, room_catalog_hue_name(resource), is_zone ? "Zone" : "Room", false, true);
        cJSON_AddStringToObject(device, "id", group_id);
    }
    if(out_rooms != NULL) {
        *out_rooms = json;
    } else {
        cJSON_Delete(json);
    }
}

static const char* room_catalog_hue(RoomCatalog* instance, cJSON* devices) {
    RoomCatalogHue hue = {
        .http = lan_http_alloc(),
        .bridge = malloc(sizeof(HueBridge)),
        .headers = furi_string_alloc(),
        .body = furi_string_alloc(),
        .error = furi_string_alloc(),
    };
    lan_http_set_should_stop_callback(hue.http, room_catalog_should_stop_callback, instance);
    const char* error = NULL;
    cJSON* rooms = NULL;

    if(!hue_bridge_load(hue.bridge)) {
        error = "No Hue bridge is paired";
    } else {
        room_catalog_hue_groups(&hue, ROOM_CATALOG_HUE_PATH_ROOM, false, devices, &rooms);
        if(rooms == NULL) {
            error = "Cannot reach the Hue bridge";
        }
    }
    if((error == NULL) && !instance->should_stop) {
        room_catalog_hue_groups(&hue, ROOM_CATALOG_HUE_PATH_ZONE, true, devices, NULL);
    }
    if((error == NULL) && !instance->should_stop) {
        cJSON* json = room_catalog_hue_get(&hue, HUE_CLIP_PATH_LIGHT);
        const cJSON* light = NULL;
        if(json == NULL) {
            error = "Cannot read the Hue lights";
        }
        cJSON_ArrayForEach(light, cJSON_GetObjectItemCaseSensitive(json, "data")) {
            const char* id = room_catalog_get_string(light, "id");
            if(!hue_bridge_is_valid_resource_id(id)) {
                continue;
            }
            // A room lists devices; a light belongs to one.
            const char* owner =
                room_catalog_get_string(cJSON_GetObjectItemCaseSensitive(light, "owner"), "rid");
            const char* place = "";
            const cJSON* room = NULL;
            cJSON_ArrayForEach(room, cJSON_GetObjectItemCaseSensitive(rooms, "data")) {
                if(room_catalog_hue_has_child(room, owner) ||
                   room_catalog_hue_has_child(room, id)) {
                    place = room_catalog_hue_name(room);
                    break;
                }
            }
            const bool has_color =
                cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(light, "color"));
            cJSON* device = room_catalog_add_device(
                devices,
                room_catalog_hue_name(light),
                place,
                has_color ? "Colour light" : "Light",
                false,
                true);
            cJSON_AddStringToObject(device, "id", id);
        }
        cJSON_Delete(json);
    }

    cJSON_Delete(rooms);
    furi_string_free(hue.error);
    furi_string_free(hue.body);
    furi_string_free(hue.headers);
    // The application key is a secret.
    memset(hue.bridge, 0, sizeof(HueBridge));
    free(hue.bridge);
    lan_http_free(hue.http);
    return error;
}

static int32_t room_catalog_thread(void* context) {
    RoomCatalog* instance = context;

    cJSON* devices = cJSON_CreateArray();
    const char* error = room_catalog_lutron(instance, devices);
    room_catalog_publish(instance, instance->lutron, devices, error);

    if(!instance->should_stop) {
        devices = cJSON_CreateArray();
        error = room_catalog_hue(instance, devices);
        room_catalog_publish(instance, instance->hue, devices, error);
    }

    instance->is_loading = false;
    return 0;
}

static void room_catalog_join(RoomCatalog* instance) {
    if(instance->thread != NULL) {
        furi_thread_join(instance->thread);
        furi_thread_free(instance->thread);
        instance->thread = NULL;
    }
}

RoomCatalog* room_catalog_alloc(void) {
    RoomCatalog* instance = malloc(sizeof(RoomCatalog));
    memset(instance, 0, sizeof(RoomCatalog));
    instance->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    instance->lutron = furi_string_alloc_set_str(ROOM_CATALOG_EMPTY);
    instance->hue = furi_string_alloc_set_str(ROOM_CATALOG_EMPTY);
    return instance;
}

void room_catalog_free(RoomCatalog* instance) {
    furi_check(instance);
    instance->should_stop = true;
    room_catalog_join(instance);
    furi_string_free(instance->hue);
    furi_string_free(instance->lutron);
    furi_mutex_free(instance->mutex);
    free(instance);
}

void room_catalog_refresh(RoomCatalog* instance) {
    furi_check(instance);
    if(instance->is_loading) {
        return;
    }
    room_catalog_join(instance);
    instance->should_stop = false;
    instance->is_loading = true;
    instance->is_started = true;
    instance->thread = furi_thread_alloc_ex(
        "RoomCatalog", ROOM_CATALOG_STACK_SIZE, room_catalog_thread, instance);
    furi_thread_start(instance->thread);
}

bool room_catalog_is_started(RoomCatalog* instance) {
    furi_check(instance);
    return instance->is_started;
}

void room_catalog_get_json(RoomCatalog* instance, FuriString* out) {
    furi_check(instance);
    furi_check(out);
    furi_check(furi_mutex_acquire(instance->mutex, FuriWaitForever) == FuriStatusOk);
    furi_string_printf(
        out,
        "{\"is_loading\":%s,\"lutron\":%s,\"hue\":%s}",
        instance->is_loading ? "true" : "false",
        furi_string_get_cstr(instance->lutron),
        furi_string_get_cstr(instance->hue));
    furi_mutex_release(instance->mutex);
}
