#include "room_config.h"

#include <cjson/cJSON.h>
#include <storage/storage.h>
#include <hue/hue_bridge.h>

#define TAG "RoomConfig"

#define ROOM_CONFIG_DIR_PATH  EXT_PATH("apps_data/room")
#define ROOM_CONFIG_FILE_PATH ROOM_CONFIG_DIR_PATH "/room.json"
#define ROOM_CONFIG_FILE_MAX  (16U * 1024U) // every device named and placed
#define ROOM_CONFIG_READ_SIZE (256U)

#define ROOM_CONFIG_KELVIN_MIN   (1400)
#define ROOM_CONFIG_KELVIN_MAX   (10000)
#define ROOM_CONFIG_IDLE_DEFAULT (30U)
#define ROOM_CONFIG_IDLE_MIN     (5)
#define ROOM_CONFIG_IDLE_MAX     (3600)

// The main suite: the two blackout shades, then the bedroom's tunable lights,
// the closet, the vestibule and the bath (without its exhaust fan).
static const char room_config_default[] =
    "{\n"
    "  \"targets\": [\n"
    "    {\"icon\": \"shade_left\", \"lutron\": [2572]},\n"
    "    {\"icon\": \"shade_right\", \"lutron\": [4136]},\n"
    "    {\"icon\": \"bed\", \"lutron\": [3948, 3965, 3977, 3989, 4000, 4012, 4024, 5197, 4036, 4048]},\n"
    "    {\"icon\": \"closet\", \"lutron\": [1856, 1880]},\n"
    "    {\"icon\": \"door\", \"lutron\": [2012]},\n"
    "    {\"icon\": \"bath\", \"lutron\": [1720, 1736, 5031]}\n"
    "  ],\n"
    "  \"kelvins\": [2200, 2700, 3000, 3500, 4000, 5000, 6500],\n"
    "  \"idle_seconds\": 30\n"
    "}\n";

static const char* const room_config_icon_names[RoomIconCount] = {
    [RoomIconShadeLeft] = "shade_left",
    [RoomIconShadeRight] = "shade_right",
    [RoomIconShades] = "shades",
    [RoomIconBed] = "bed",
    [RoomIconCloset] = "closet",
    [RoomIconDoor] = "door",
    [RoomIconBath] = "bath",
    [RoomIconLamp] = "lamp",
};

static const char* const room_config_icon_labels[RoomIconCount] = {
    [RoomIconShadeLeft] = "Left shade",
    [RoomIconShadeRight] = "Right shade",
    [RoomIconShades] = "Both shades",
    [RoomIconBed] = "Bed",
    [RoomIconCloset] = "Closet",
    [RoomIconDoor] = "Door",
    [RoomIconBath] = "Bath",
    [RoomIconLamp] = "Lamp",
};

static const char* const room_config_front_off_names[RoomFrontOffCount] = {
    [RoomFrontOffNever] = "never",
    [RoomFrontOffDark] = "dark",
    [RoomFrontOffAlways] = "always",
};

static const char* const room_config_front_off_labels[RoomFrontOffCount] = {
    [RoomFrontOffNever] = "Stays on",
    [RoomFrontOffDark] = "Fades in the dark after 30 s",
    [RoomFrontOffAlways] = "Fades after 5 min, 30 s in the dark",
};

static bool room_config_read(FuriString* out) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    char chunk[ROOM_CONFIG_READ_SIZE + 1];

    bool success = storage_file_open(file, ROOM_CONFIG_FILE_PATH, FSAM_READ, FSOM_OPEN_EXISTING) &&
                   (storage_file_size(file) <= ROOM_CONFIG_FILE_MAX);
    furi_string_reset(out);
    size_t size = 0;
    while(success && ((size = storage_file_read(file, chunk, ROOM_CONFIG_READ_SIZE)) > 0)) {
        chunk[size] = '\0';
        furi_string_cat_str(out, chunk);
    }

    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return success;
}

static void room_config_write_default(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    const size_t size = strlen(room_config_default);

    const bool success =
        storage_simply_mkpath(storage, ROOM_CONFIG_DIR_PATH) &&
        storage_file_open(file, ROOM_CONFIG_FILE_PATH, FSAM_WRITE, FSOM_CREATE_NEW) &&
        (storage_file_write(file, room_config_default, size) == size);
    if(success) {
        FURI_LOG_I(TAG, "Wrote the default %s", ROOM_CONFIG_FILE_PATH);
    }

    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

static bool room_config_parse_icon(const cJSON* item, RoomIcon* out) {
    bool is_known = false;
    for(size_t i = 0; cJSON_IsString(item) && (i < RoomIconCount) && !is_known; ++i) {
        if(strcmp(item->valuestring, room_config_icon_names[i]) == 0) {
            *out = (RoomIcon)i;
            is_known = true;
        }
    }
    return is_known;
}

static bool room_config_parse_target(const cJSON* item, RoomTarget* out, FuriString* error) {
    const cJSON* zones = cJSON_GetObjectItemCaseSensitive(item, "lutron");
    const cJSON* zone = NULL;
    bool is_valid =
        room_config_parse_icon(cJSON_GetObjectItemCaseSensitive(item, "icon"), &out->icon);

    if(!is_valid) {
        furi_string_set_str(error, "A target has no known icon");
    }

    out->zone_count = 0;
    cJSON_ArrayForEach(zone, zones) {
        if(!is_valid) {
            break;
        }
        if(!cJSON_IsNumber(zone) || (zone->valuedouble < 1) ||
           (out->zone_count >= ROOM_CONFIG_ZONES_MAX)) {
            furi_string_set_str(error, "A target has a bad zone or too many zones");
            is_valid = false;
        } else {
            out->zones[out->zone_count++] = (uint32_t)zone->valuedouble;
        }
    }

    const cJSON* hue_ids = cJSON_GetObjectItemCaseSensitive(item, "hue");
    const cJSON* hue_id = NULL;
    out->hue_count = 0;
    cJSON_ArrayForEach(hue_id, hue_ids) {
        if(!is_valid) {
            break;
        }
        if(!cJSON_IsString(hue_id) || !hue_bridge_is_valid_resource_id(hue_id->valuestring) ||
           (out->hue_count >= ROOM_CONFIG_HUE_MAX)) {
            furi_string_set_str(error, "A target has a bad Hue id or too many Hue ids");
            is_valid = false;
        } else {
            strlcpy(out->hue[out->hue_count++], hue_id->valuestring, ROOM_CONFIG_HUE_ID_SIZE);
        }
    }

    // Names and places are for the editor only; a missing or odd one is left
    // empty.
    const cJSON* names = cJSON_GetObjectItemCaseSensitive(item, "names");
    const cJSON* places = cJSON_GetObjectItemCaseSensitive(item, "places");
    char key[ROOM_CONFIG_HUE_ID_SIZE];
    for(size_t i = 0; is_valid && (i < out->zone_count); ++i) {
        snprintf(key, sizeof(key), "%lu", out->zones[i]);
        const cJSON* name = cJSON_GetObjectItemCaseSensitive(names, key);
        if(cJSON_IsString(name)) {
            strlcpy(out->zone_names[i], name->valuestring, ROOM_CONFIG_NAME_SIZE);
        }
        const cJSON* place = cJSON_GetObjectItemCaseSensitive(places, key);
        if(cJSON_IsString(place)) {
            strlcpy(out->zone_places[i], place->valuestring, ROOM_CONFIG_PLACE_SIZE);
        }
    }
    for(size_t i = 0; is_valid && (i < out->hue_count); ++i) {
        const cJSON* name = cJSON_GetObjectItemCaseSensitive(names, out->hue[i]);
        if(cJSON_IsString(name)) {
            strlcpy(out->hue_names[i], name->valuestring, ROOM_CONFIG_NAME_SIZE);
        }
        const cJSON* place = cJSON_GetObjectItemCaseSensitive(places, out->hue[i]);
        if(cJSON_IsString(place)) {
            strlcpy(out->hue_places[i], place->valuestring, ROOM_CONFIG_PLACE_SIZE);
        }
    }

    return is_valid;
}

static bool room_config_parse(const cJSON* json, RoomConfig* out, FuriString* error) {
    const cJSON* targets = cJSON_GetObjectItemCaseSensitive(json, "targets");
    const cJSON* kelvins = cJSON_GetObjectItemCaseSensitive(json, "kelvins");
    const cJSON* idle = cJSON_GetObjectItemCaseSensitive(json, "idle_seconds");
    const cJSON* item = NULL;
    bool is_valid = cJSON_IsArray(targets) &&
                    (cJSON_GetArraySize(targets) <= (int)ROOM_CONFIG_TARGETS_MAX);

    memset(out, 0, sizeof(RoomConfig));
    if(!is_valid) {
        furi_string_printf(error, "Need up to %u targets", ROOM_CONFIG_TARGETS_MAX);
    }

    cJSON_ArrayForEach(item, targets) {
        if(!is_valid) {
            break;
        }
        is_valid = room_config_parse_target(item, &out->targets[out->target_count], error);
        out->target_count += is_valid ? 1 : 0;
    }

    cJSON_ArrayForEach(item, kelvins) {
        const bool is_kelvin = cJSON_IsNumber(item) &&
                               (item->valuedouble >= ROOM_CONFIG_KELVIN_MIN) &&
                               (item->valuedouble <= ROOM_CONFIG_KELVIN_MAX);
        const bool is_ascending =
            (out->kelvin_count == 0) ||
            ((uint32_t)item->valuedouble > out->kelvins[out->kelvin_count - 1]);
        if(is_valid && is_kelvin && is_ascending &&
           (out->kelvin_count < ROOM_CONFIG_KELVINS_MAX)) {
            out->kelvins[out->kelvin_count++] = (uint32_t)item->valuedouble;
        } else if(is_valid) {
            furi_string_printf(
                error,
                "kelvins: up to %u ascending values in %d..%d",
                ROOM_CONFIG_KELVINS_MAX,
                ROOM_CONFIG_KELVIN_MIN,
                ROOM_CONFIG_KELVIN_MAX);
            is_valid = false;
        }
    }

    out->idle_seconds = ROOM_CONFIG_IDLE_DEFAULT;
    if(cJSON_IsNumber(idle) && (idle->valuedouble >= ROOM_CONFIG_IDLE_MIN) &&
       (idle->valuedouble <= ROOM_CONFIG_IDLE_MAX)) {
        out->idle_seconds = (uint32_t)idle->valuedouble;
    }

    // An unknown value turns it off in the dark, the default.
    const cJSON* front_off = cJSON_GetObjectItemCaseSensitive(json, "front_off");
    out->front_off = RoomFrontOffDark;
    for(size_t i = 0; cJSON_IsString(front_off) && (i < RoomFrontOffCount); ++i) {
        if(strcmp(front_off->valuestring, room_config_front_off_names[i]) == 0) {
            out->front_off = (RoomFrontOff)i;
        }
    }

    return is_valid;
}

bool room_config_load(RoomConfig* out, FuriString* error) {
    furi_check(out);
    furi_check(error);

    FuriString* text = furi_string_alloc();
    bool is_loaded = false;

    if(!room_config_read(text)) {
        room_config_write_default();
        furi_string_set_str(text, room_config_default);
    }

    cJSON* json = cJSON_ParseWithLength(furi_string_get_cstr(text), furi_string_size(text));
    if(json == NULL) {
        furi_string_set_str(error, ROOM_CONFIG_FILE_PATH " is not valid JSON");
    } else {
        is_loaded = room_config_parse(json, out, error);
    }

    cJSON_Delete(json);
    furi_string_free(text);
    return is_loaded;
}

static cJSON* room_config_target_to_json(const RoomTarget* target) {
    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "icon", room_config_icon_names[target->icon]);

    cJSON* zones = cJSON_AddArrayToObject(item, "lutron");
    cJSON* hue = cJSON_AddArrayToObject(item, "hue");
    cJSON* names = cJSON_AddObjectToObject(item, "names");
    cJSON* places = cJSON_AddObjectToObject(item, "places");
    char key[ROOM_CONFIG_HUE_ID_SIZE];

    for(size_t i = 0; i < target->zone_count; ++i) {
        cJSON_AddItemToArray(zones, cJSON_CreateNumber(target->zones[i]));
        snprintf(key, sizeof(key), "%lu", target->zones[i]);
        if(target->zone_names[i][0] != '\0') {
            cJSON_AddStringToObject(names, key, target->zone_names[i]);
        }
        if(target->zone_places[i][0] != '\0') {
            cJSON_AddStringToObject(places, key, target->zone_places[i]);
        }
    }
    for(size_t i = 0; i < target->hue_count; ++i) {
        cJSON_AddItemToArray(hue, cJSON_CreateString(target->hue[i]));
        if(target->hue_names[i][0] != '\0') {
            cJSON_AddStringToObject(names, target->hue[i], target->hue_names[i]);
        }
        if(target->hue_places[i][0] != '\0') {
            cJSON_AddStringToObject(places, target->hue[i], target->hue_places[i]);
        }
    }

    return item;
}

static cJSON* room_config_to_json(const RoomConfig* config) {
    cJSON* json = cJSON_CreateObject();
    cJSON* targets = cJSON_AddArrayToObject(json, "targets");
    for(size_t i = 0; i < config->target_count; ++i) {
        if(room_config_get_device_count(&config->targets[i]) > 0) {
            cJSON_AddItemToArray(targets, room_config_target_to_json(&config->targets[i]));
        }
    }
    cJSON* kelvins = cJSON_AddArrayToObject(json, "kelvins");
    for(size_t i = 0; i < config->kelvin_count; ++i) {
        cJSON_AddItemToArray(kelvins, cJSON_CreateNumber(config->kelvins[i]));
    }
    cJSON_AddNumberToObject(json, "idle_seconds", config->idle_seconds);
    furi_check(config->front_off < RoomFrontOffCount);
    cJSON_AddStringToObject(json, "front_off", room_config_front_off_names[config->front_off]);
    return json;
}

bool room_config_parse_text(const char* text, size_t size, RoomConfig* out, FuriString* error) {
    furi_check(text);
    furi_check(out);
    furi_check(error);

    cJSON* json = cJSON_ParseWithLength(text, size);
    bool is_parsed = false;
    if(!cJSON_IsObject(json)) {
        furi_string_set_str(error, "Not a JSON object");
    } else {
        is_parsed = room_config_parse(json, out, error);
    }
    cJSON_Delete(json);
    return is_parsed;
}

bool room_config_to_text(const RoomConfig* config, FuriString* out) {
    furi_check(config);
    furi_check(out);

    cJSON* json = room_config_to_json(config);
    char* text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    furi_string_set_str(out, (text != NULL) ? text : "");
    cJSON_free(text);
    return text != NULL;
}

const char* room_config_get_icon_name(RoomIcon icon) {
    furi_check(icon < RoomIconCount);
    return room_config_icon_names[icon];
}

const char* room_config_get_front_off_name(RoomFrontOff front_off) {
    furi_check(front_off < RoomFrontOffCount);
    return room_config_front_off_names[front_off];
}

bool room_config_save(const RoomConfig* config) {
    furi_check(config);

    cJSON* json = room_config_to_json(config);
    char* text = cJSON_Print(json);
    cJSON_Delete(json);
    if(text == NULL) {
        return false;
    }

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    const size_t size = strlen(text);
    const bool success =
        storage_simply_mkpath(storage, ROOM_CONFIG_DIR_PATH) &&
        storage_file_open(file, ROOM_CONFIG_FILE_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS) &&
        (storage_file_write(file, text, size) == size);
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    cJSON_free(text);
    if(!success) {
        FURI_LOG_E(TAG, "Writing %s failed", ROOM_CONFIG_FILE_PATH);
    }
    return success;
}

const char* room_config_get_icon_label(RoomIcon icon) {
    furi_check(icon < RoomIconCount);
    return room_config_icon_labels[icon];
}

const char* room_config_get_front_off_label(RoomFrontOff front_off) {
    furi_check(front_off < RoomFrontOffCount);
    return room_config_front_off_labels[front_off];
}

static void room_config_set_text(char* out, const char* text, size_t size) {
    strlcpy(out, (text != NULL) ? text : "", size);
}

int room_config_find_zone(const RoomTarget* target, uint32_t zone) {
    furi_check(target);
    for(size_t i = 0; i < target->zone_count; ++i) {
        if(target->zones[i] == zone) {
            return (int)i;
        }
    }
    return -1;
}

bool room_config_add_zone(RoomTarget* target, uint32_t zone, const char* name, const char* place) {
    furi_check(target);
    if(room_config_find_zone(target, zone) >= 0) {
        return true;
    }
    if(target->zone_count >= ROOM_CONFIG_ZONES_MAX) {
        return false;
    }
    target->zones[target->zone_count] = zone;
    room_config_set_text(target->zone_names[target->zone_count], name, ROOM_CONFIG_NAME_SIZE);
    room_config_set_text(target->zone_places[target->zone_count], place, ROOM_CONFIG_PLACE_SIZE);
    ++target->zone_count;
    return true;
}

bool room_config_remove_zone(RoomTarget* target, uint32_t zone) {
    const int index = room_config_find_zone(target, zone);
    if(index < 0) {
        return false;
    }
    for(size_t i = (size_t)index; i + 1 < target->zone_count; ++i) {
        target->zones[i] = target->zones[i + 1];
        memcpy(target->zone_names[i], target->zone_names[i + 1], ROOM_CONFIG_NAME_SIZE);
        memcpy(target->zone_places[i], target->zone_places[i + 1], ROOM_CONFIG_PLACE_SIZE);
    }
    --target->zone_count;
    return true;
}

int room_config_find_hue(const RoomTarget* target, const char* id) {
    furi_check(target);
    furi_check(id);
    for(size_t i = 0; i < target->hue_count; ++i) {
        if(strcmp(target->hue[i], id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

bool room_config_add_hue(RoomTarget* target, const char* id, const char* name, const char* place) {
    if(room_config_find_hue(target, id) >= 0) {
        return true;
    }
    if(target->hue_count >= ROOM_CONFIG_HUE_MAX) {
        return false;
    }
    strlcpy(target->hue[target->hue_count], id, ROOM_CONFIG_HUE_ID_SIZE);
    room_config_set_text(target->hue_names[target->hue_count], name, ROOM_CONFIG_NAME_SIZE);
    room_config_set_text(target->hue_places[target->hue_count], place, ROOM_CONFIG_PLACE_SIZE);
    ++target->hue_count;
    return true;
}

bool room_config_remove_hue(RoomTarget* target, const char* id) {
    const int index = room_config_find_hue(target, id);
    if(index < 0) {
        return false;
    }
    for(size_t i = (size_t)index; i + 1 < target->hue_count; ++i) {
        memcpy(target->hue[i], target->hue[i + 1], ROOM_CONFIG_HUE_ID_SIZE);
        memcpy(target->hue_names[i], target->hue_names[i + 1], ROOM_CONFIG_NAME_SIZE);
        memcpy(target->hue_places[i], target->hue_places[i + 1], ROOM_CONFIG_PLACE_SIZE);
    }
    --target->hue_count;
    return true;
}

size_t room_config_get_device_count(const RoomTarget* target) {
    furi_check(target);
    return target->zone_count + target->hue_count;
}

bool room_config_is_editable_icon(RoomIcon icon) {
    return (icon < RoomIconCount) && (icon != RoomIconShades);
}

static void room_config_merge(RoomTarget* into, const RoomTarget* from) {
    for(size_t i = 0; i < from->zone_count; ++i) {
        room_config_add_zone(into, from->zones[i], from->zone_names[i], from->zone_places[i]);
    }
    for(size_t i = 0; i < from->hue_count; ++i) {
        room_config_add_hue(into, from->hue[i], from->hue_names[i], from->hue_places[i]);
    }
}

void room_config_spread(RoomConfig* config) {
    furi_check(config);

    RoomTarget* targets = malloc(sizeof(RoomTarget) * ROOM_CONFIG_TARGETS_MAX);
    memset(targets, 0, sizeof(RoomTarget) * ROOM_CONFIG_TARGETS_MAX);
    size_t count = 0;

    for(size_t icon = 0; icon < RoomIconCount; ++icon) {
        if(!room_config_is_editable_icon((RoomIcon)icon)) {
            continue;
        }
        furi_check(count < ROOM_CONFIG_TARGETS_MAX);
        RoomTarget* target = &targets[count++];
        target->icon = (RoomIcon)icon;
        for(size_t i = 0; i < config->target_count; ++i) {
            if(config->targets[i].icon == (RoomIcon)icon) {
                room_config_merge(target, &config->targets[i]);
            }
        }
    }

    memcpy(config->targets, targets, sizeof(RoomTarget) * count);
    config->target_count = count;
    free(targets);
}

void room_config_arrange(RoomConfig* config) {
    room_config_spread(config);

    size_t count = 0;
    int left = -1;
    int right = -1;
    for(size_t i = 0; i < config->target_count; ++i) {
        if(room_config_get_device_count(&config->targets[i]) == 0) {
            continue;
        }
        if(count != i) {
            config->targets[count] = config->targets[i];
        }
        if(config->targets[count].icon == RoomIconShadeLeft) {
            left = (int)count;
        } else if(config->targets[count].icon == RoomIconShadeRight) {
            right = (int)count;
        }
        ++count;
    }
    config->target_count = count;

    // Both shades together, selected after the right one.
    if((left >= 0) && (right >= 0) && (count < ROOM_CONFIG_TARGETS_MAX)) {
        RoomTarget* both = malloc(sizeof(RoomTarget));
        memset(both, 0, sizeof(RoomTarget));
        both->icon = RoomIconShades;
        room_config_merge(both, &config->targets[left]);
        room_config_merge(both, &config->targets[right]);

        const size_t at = (size_t)MAX(left, right) + 1;
        for(size_t i = count; i > at; --i) {
            config->targets[i] = config->targets[i - 1];
        }
        config->targets[at] = *both;
        config->target_count = count + 1;
        free(both);
    }
}
