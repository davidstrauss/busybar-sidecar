#include "hue_cli_i.h"

#include <cli/args.h>

typedef struct {
    const char* name;
    const char* usage;
    HueCliCommandHandler handler;
} HueCliCommand;

static const HueCliCommand hue_cli_commands[] = {
    {"pair", "pair <bridge_ip>    pair using the bridge link button", hue_cli_command_pair},
    {"status", "status              check the stored pairing over CLIP v2", hue_cli_command_status},
    {"lights", "lights              list lights", hue_cli_command_lights},
    {"scenes", "scenes              list scenes", hue_cli_command_scenes},
    {"recall", "recall <scene_id>   activate a scene", hue_cli_command_recall},
    {"light", "light <id> on|off   switch a light", hue_cli_command_light},
    {"events", "events [seconds]    print bridge events (default 60 s)", hue_cli_command_events},
    {"unpair", "unpair              forget the stored bridge and key", hue_cli_command_unpair},
};

static void hue_cli_print_usage(void) {
    printf("Usage: hue <command>\r\n");
    for(size_t i = 0; i < COUNT_OF(hue_cli_commands); ++i) {
        printf("  %s\r\n", hue_cli_commands[i].usage);
    }
}

static bool hue_cli_should_stop_callback(void* context) {
    HueCli* instance = context;
    furi_assert(instance);
    return hue_cli_should_stop(instance);
}

bool hue_cli_should_stop(HueCli* instance) {
    return cli_is_pipe_broken_or_is_etx_next_char(instance->pipe);
}

bool hue_cli_load_bridge(HueCli* instance) {
    const bool is_loaded = hue_bridge_load(&instance->bridge);
    if(!is_loaded) {
        printf("Not paired. Run: hue pair <bridge_ip>\r\n");
    }
    return is_loaded;
}

void hue_cli_print_heap(const HueCli* instance) {
    const LanHttpHeapStats* stats = lan_http_get_heap_stats(instance->client);

    printf(
        "Heap: free %zu before, %zu after handshake, %zu lowest, %zu after; session took up to %zu\r\n",
        stats->free_before,
        stats->free_after_handshake,
        stats->free_min,
        stats->free_after,
        stats->free_before - stats->free_min);

    if(stats->has_thread_peak) {
        printf("Heap: this thread held up to %zu bytes\r\n", stats->thread_peak);
    }
}

static void hue_cli_print_clip_errors(const cJSON* json) {
    const cJSON* errors = cJSON_GetObjectItemCaseSensitive(json, "errors");
    const cJSON* error = NULL;

    cJSON_ArrayForEach(error, errors) {
        const cJSON* description = cJSON_GetObjectItemCaseSensitive(error, "description");
        printf(
            "Bridge error: %s\r\n",
            cJSON_IsString(description) ? description->valuestring : "(no description)");
    }
}

LanHttpStatus hue_cli_send(
    HueCli* instance,
    bool is_authenticated,
    const char* method,
    const char* path,
    const char* body,
    int* out_http_status) {
    LanHttpRequest request;
    hue_bridge_prepare_request(&instance->bridge, is_authenticated, instance->headers, &request);
    request.method = method;
    request.path = path;
    request.body = body;

    return lan_http_request(
        instance->client, &request, out_http_status, instance->body, instance->error);
}

cJSON*
    hue_cli_clip_request(HueCli* instance, const char* method, const char* path, const char* body) {
    cJSON* json = NULL;

    int http_status = 0;
    const LanHttpStatus status = hue_cli_send(instance, true, method, path, body, &http_status);

    hue_cli_print_heap(instance);

    do {
        if(status != LanHttpStatusOk) {
            printf("Request failed: %s\r\n", furi_string_get_cstr(instance->error));
            break;
        }

        json = cJSON_Parse(furi_string_get_cstr(instance->body));
        if(!cJSON_IsObject(json)) {
            printf("HTTP %d, response is not a JSON object\r\n", http_status);
            cJSON_Delete(json);
            json = NULL;
            break;
        }

        hue_cli_print_clip_errors(json);

        if(http_status != HUE_CLIP_HTTP_STATUS_OK) {
            printf("HTTP %d\r\n", http_status);
            cJSON_Delete(json);
            json = NULL;
            break;
        }
    } while(false);

    furi_string_reset(instance->body);

    return json;
}

static HueCli* hue_cli_alloc(PipeSide* pipe) {
    HueCli* instance = malloc(sizeof(HueCli));

    instance->pipe = pipe;
    instance->client = lan_http_alloc();
    instance->body = furi_string_alloc();
    instance->error = furi_string_alloc();
    instance->headers = furi_string_alloc();

    lan_http_set_should_stop_callback(instance->client, hue_cli_should_stop_callback, instance);

    return instance;
}

static void hue_cli_free(HueCli* instance) {
    furi_string_free(instance->headers);
    furi_string_free(instance->error);
    furi_string_free(instance->body);
    lan_http_free(instance->client);

    memset(&instance->bridge, 0, sizeof(HueBridge));
    free(instance);
}

static const HueCliCommand* hue_cli_find_command(const FuriString* name) {
    const HueCliCommand* command = NULL;

    for(size_t i = 0; i < COUNT_OF(hue_cli_commands); ++i) {
        if(furi_string_cmp_str(name, hue_cli_commands[i].name) == 0) {
            command = &hue_cli_commands[i];
            break;
        }
    }

    return command;
}

void hue_cli_command(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);

    FuriString* name = furi_string_alloc();
    const HueCliCommand* command = NULL;

    if(args_read_string_and_trim(args, name)) {
        command = hue_cli_find_command(name);
    }

    if(command != NULL) {
        HueCli* instance = hue_cli_alloc(pipe);
        command->handler(instance, args);
        hue_cli_free(instance);
    } else {
        hue_cli_print_usage();
    }

    furi_string_free(name);
}
