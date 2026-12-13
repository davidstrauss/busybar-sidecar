#include "hue_cli_i.h"

#include <cli/args.h>

#define HUE_CLI_BODY_RECALL    "{\"recall\":{\"action\":\"active\"}}"
#define HUE_CLI_BODY_LIGHT_ON  "{\"on\":{\"on\":true}}"
#define HUE_CLI_BODY_LIGHT_OFF "{\"on\":{\"on\":false}}"

typedef void (*HueCliResourcePrinter)(const cJSON* resource);

static const char* hue_cli_get_string(const cJSON* item) {
    return cJSON_IsString(item) ? item->valuestring : "?";
}

static const char* hue_cli_get_name(const cJSON* resource) {
    const cJSON* metadata = cJSON_GetObjectItemCaseSensitive(resource, "metadata");
    return hue_cli_get_string(cJSON_GetObjectItemCaseSensitive(metadata, "name"));
}

static void hue_cli_print_light(const cJSON* resource) {
    const cJSON* on =
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(resource, "on"), "on");

    printf(
        "%s  %-3s  %s\r\n",
        hue_cli_get_string(cJSON_GetObjectItemCaseSensitive(resource, "id")),
        cJSON_IsTrue(on) ? "on" : "off",
        hue_cli_get_name(resource));
}

static void hue_cli_print_scene(const cJSON* resource) {
    const cJSON* group = cJSON_GetObjectItemCaseSensitive(resource, "group");

    printf(
        "%s  %s (%s %s)\r\n",
        hue_cli_get_string(cJSON_GetObjectItemCaseSensitive(resource, "id")),
        hue_cli_get_name(resource),
        hue_cli_get_string(cJSON_GetObjectItemCaseSensitive(group, "rtype")),
        hue_cli_get_string(cJSON_GetObjectItemCaseSensitive(group, "rid")));
}

static void hue_cli_list(HueCli* instance, const char* path, HueCliResourcePrinter printer) {
    do {
        if(!hue_cli_load_bridge(instance)) {
            break;
        }

        cJSON* json = hue_cli_clip_request(instance, "GET", path, NULL);
        if(json == NULL) {
            break;
        }

        const cJSON* data = cJSON_GetObjectItemCaseSensitive(json, "data");
        const cJSON* resource = NULL;
        size_t count = 0;

        cJSON_ArrayForEach(resource, data) {
            printer(resource);
            ++count;
        }
        printf("%zu found\r\n", count);

        cJSON_Delete(json);
    } while(false);
}

static void
    hue_cli_put(HueCli* instance, const char* collection, const char* id, const char* body) {
    char path[HUE_CLI_PATH_RESOURCE_SIZE];
    snprintf(path, sizeof(path), "%s/%s", collection, id);

    cJSON* json = hue_cli_clip_request(instance, "PUT", path, body);
    if(json != NULL) {
        printf("OK\r\n");
        cJSON_Delete(json);
    }
}

void hue_cli_command_lights(HueCli* instance, FuriString* args) {
    UNUSED(args);
    hue_cli_list(instance, HUE_CLI_PATH_LIGHT, hue_cli_print_light);
}

void hue_cli_command_scenes(HueCli* instance, FuriString* args) {
    UNUSED(args);
    hue_cli_list(instance, HUE_CLI_PATH_SCENE, hue_cli_print_scene);
}

void hue_cli_command_recall(HueCli* instance, FuriString* args) {
    FuriString* id = furi_string_alloc();

    do {
        if(!args_read_string_and_trim(args, id) ||
           !hue_bridge_is_valid_resource_id(furi_string_get_cstr(id))) {
            printf("Usage: hue recall <scene_id> (an id from `hue scenes`)\r\n");
            break;
        }

        if(!hue_cli_load_bridge(instance)) {
            break;
        }

        hue_cli_put(instance, HUE_CLI_PATH_SCENE, furi_string_get_cstr(id), HUE_CLI_BODY_RECALL);
    } while(false);

    furi_string_free(id);
}

void hue_cli_command_light(HueCli* instance, FuriString* args) {
    FuriString* id = furi_string_alloc();
    FuriString* state = furi_string_alloc();

    do {
        if(!args_read_string_and_trim(args, id) || !args_read_string_and_trim(args, state) ||
           !hue_bridge_is_valid_resource_id(furi_string_get_cstr(id))) {
            printf("Usage: hue light <light_id> on|off (an id from `hue lights`)\r\n");
            break;
        }

        const char* body = NULL;
        if(furi_string_cmp_str(state, "on") == 0) {
            body = HUE_CLI_BODY_LIGHT_ON;
        } else if(furi_string_cmp_str(state, "off") == 0) {
            body = HUE_CLI_BODY_LIGHT_OFF;
        } else {
            printf("State must be on or off\r\n");
            break;
        }

        if(!hue_cli_load_bridge(instance)) {
            break;
        }

        hue_cli_put(instance, HUE_CLI_PATH_LIGHT, furi_string_get_cstr(id), body);
    } while(false);

    furi_string_free(state);
    furi_string_free(id);
}
