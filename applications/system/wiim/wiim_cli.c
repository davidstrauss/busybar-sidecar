#include <furi.h>
#include <cli/cli_command.h>
#include <cli/args.h>
#include <cjson/cJSON.h>

#include <wiim/wiim_client.h>

#define TAG "WiimCli"

typedef struct {
    PipeSide* pipe;
    LanHttp* http;
    WiimClient* client;
    WiimConfig config;
    FuriString* text;
} WiimCli;

typedef void (*WiimCliCommandHandler)(WiimCli* instance, FuriString* args);

typedef struct {
    const char* name;
    const char* usage;
    WiimCliCommandHandler handler;
} WiimCliCommand;

static const char* const wiim_cli_status_keys[] = {
    "DeviceName",
    "project",
    "firmware",
    "security",
    "preset_key",
};

static void wiim_cli_print_heap(const WiimCli* instance) {
    const LanHttpHeapStats* stats = lan_http_get_heap_stats(instance->http);
    printf(
        "Heap: free %zu before, %zu lowest, %zu after; last session took up to %zu\r\n",
        stats->free_before,
        stats->free_min,
        stats->free_after,
        stats->free_before - stats->free_min);
}

static void wiim_cli_print_failure(const WiimCli* instance, const char* what) {
    printf("%s failed: %s\r\n", what, wiim_client_get_error(instance->client));
}

static bool wiim_cli_load(WiimCli* instance) {
    const bool is_loaded = wiim_config_load(&instance->config);
    if(!is_loaded) {
        printf("No WiiM configured. Run: wiim set <ip>\r\n");
    }
    return is_loaded;
}

static void wiim_cli_save_upnp_port(WiimCli* instance, uint16_t port_before) {
    if((instance->config.upnp_port != port_before) && !wiim_config_save(&instance->config)) {
        printf("Failed to store the UPnP port\r\n");
    }
}

static void wiim_cli_print_status_json(const char* body) {
    cJSON* json = cJSON_Parse(body);

    for(size_t i = 0; i < COUNT_OF(wiim_cli_status_keys); ++i) {
        const cJSON* item = cJSON_GetObjectItemCaseSensitive(json, wiim_cli_status_keys[i]);
        printf(
            "  %-11s %s\r\n",
            wiim_cli_status_keys[i],
            cJSON_IsString(item) ? item->valuestring : "?");
    }

    cJSON_Delete(json);
}

static void wiim_cli_print_trust(WiimCli* instance) {
    const WiimConfig* config = &instance->config;

    if(config->scheme == WiimSchemeHttps) {
        lan_http_fingerprint_to_hex(&config->fingerprint, instance->text);
        printf(
            "HTTP API: HTTPS on 443, certificate SHA-256 pinned:\r\n  %s\r\n",
            furi_string_get_cstr(instance->text));
        printf("Note: every WiiM shares one LinkPlay certificate, so the pin only detects a\r\n"
               "different kind of device at this address, not an impersonating WiiM.\r\n");
    } else {
        printf("HTTP API: plain HTTP on 80 (no TLS)\r\n");
    }

    if(config->upnp_port != 0) {
        printf("UPnP: port %u\r\n", config->upnp_port);
    } else {
        printf(
            "UPnP: no answer on %u or %u; play, pause, vol and presets will not work\r\n",
            WIIM_CONFIG_UPNP_PORT_PRIMARY,
            WIIM_CONFIG_UPNP_PORT_FALLBACK);
    }
}

static void wiim_cli_command_set(WiimCli* instance, FuriString* args) {
    FuriString* host = furi_string_alloc();

    do {
        if(!args_read_string_and_trim(args, host) ||
           !lan_http_is_valid_ipv4(furi_string_get_cstr(host))) {
            printf("Usage: wiim set <ip>, e.g. wiim set 192.168.1.30\r\n");
            break;
        }

        if(!wiim_client_probe(instance->client, furi_string_get_cstr(host), &instance->config)) {
            wiim_cli_print_failure(instance, "Probe");
            break;
        }

        printf("Found a LinkPlay device at %s:\r\n", instance->config.host);
        wiim_cli_print_status_json(wiim_client_get_body(instance->client));
        wiim_cli_print_trust(instance);

        if(!wiim_config_save(&instance->config)) {
            printf("Failed to store the settings on the SD card\r\n");
            break;
        }
        printf("Stored.\r\n");
    } while(false);

    wiim_cli_print_heap(instance);
    furi_string_free(host);
}

static void wiim_cli_command_status(WiimCli* instance, FuriString* args) {
    UNUSED(args);

    do {
        if(!wiim_cli_load(instance)) {
            break;
        }

        printf("WiiM at %s\r\n", instance->config.host);
        wiim_cli_print_trust(instance);

        if(wiim_client_command(instance->client, &instance->config, "getStatusEx")) {
            wiim_cli_print_status_json(wiim_client_get_body(instance->client));
        } else {
            wiim_cli_print_failure(instance, "getStatusEx");
        }

        const uint16_t port_before = instance->config.upnp_port;
        if(wiim_client_get_transport_state(instance->client, &instance->config, instance->text)) {
            printf("Transport: %s\r\n", furi_string_get_cstr(instance->text));
        } else {
            wiim_cli_print_failure(instance, "GetTransportInfo");
        }

        if(wiim_client_get_volume(instance->client, &instance->config, instance->text)) {
            printf("Volume: %s\r\n", furi_string_get_cstr(instance->text));
        } else {
            wiim_cli_print_failure(instance, "GetVolume");
        }
        wiim_cli_save_upnp_port(instance, port_before);
    } while(false);

    wiim_cli_print_heap(instance);
}

static bool wiim_cli_read_number(FuriString* args, int min, int max, int* out) {
    return args_read_int_and_trim(args, out) && (*out >= min) && (*out <= max);
}

static void wiim_cli_command_preset(WiimCli* instance, FuriString* args) {
    int number = 0;

    do {
        if(!wiim_cli_read_number(args, 1, WIIM_CLIENT_PRESET_NUMBER_MAX, &number)) {
            printf("Usage: wiim preset <1..%d>\r\n", WIIM_CLIENT_PRESET_NUMBER_MAX);
            break;
        }

        if(!wiim_cli_load(instance)) {
            break;
        }

        if(wiim_client_preset(instance->client, &instance->config, (uint32_t)number)) {
            printf("OK, preset %d started\r\n", number);
        } else {
            wiim_cli_print_failure(instance, "Preset");
        }
    } while(false);

    wiim_cli_print_heap(instance);
}

static void wiim_cli_preset_callback(uint32_t number, const char* name, void* context) {
    size_t* count = context;
    furi_assert(count);

    printf("  %2lu  %s\r\n", number, name);
    ++(*count);
}

static void wiim_cli_command_presets(WiimCli* instance, FuriString* args) {
    UNUSED(args);

    do {
        if(!wiim_cli_load(instance)) {
            break;
        }

        const uint16_t port_before = instance->config.upnp_port;
        size_t count = 0;
        uint32_t max_number = 0;
        if(wiim_client_get_presets(
               instance->client, &instance->config, wiim_cli_preset_callback, &count, &max_number)) {
            printf("%zu named presets, %lu slots\r\n", count, max_number);
        } else {
            wiim_cli_print_failure(instance, "GetKeyMapping");
        }
        wiim_cli_save_upnp_port(instance, port_before);
    } while(false);

    wiim_cli_print_heap(instance);
}

static void wiim_cli_run_transport(WiimCli* instance, bool is_play) {
    do {
        if(!wiim_cli_load(instance)) {
            break;
        }

        const uint16_t port_before = instance->config.upnp_port;
        const bool success = is_play ? wiim_client_play(instance->client, &instance->config) :
                                       wiim_client_pause(instance->client, &instance->config);
        if(success) {
            printf("OK\r\n");
        } else {
            wiim_cli_print_failure(instance, is_play ? "Play" : "Pause");
        }
        wiim_cli_save_upnp_port(instance, port_before);
    } while(false);
}

static void wiim_cli_command_play(WiimCli* instance, FuriString* args) {
    UNUSED(args);
    wiim_cli_run_transport(instance, true);
}

static void wiim_cli_command_pause(WiimCli* instance, FuriString* args) {
    UNUSED(args);
    wiim_cli_run_transport(instance, false);
}

static void wiim_cli_command_vol(WiimCli* instance, FuriString* args) {
    int volume = 0;

    do {
        if(!wiim_cli_read_number(args, 0, WIIM_CLIENT_VOLUME_MAX, &volume)) {
            printf("Usage: wiim vol <0..%d>\r\n", WIIM_CLIENT_VOLUME_MAX);
            break;
        }

        if(!wiim_cli_load(instance)) {
            break;
        }

        const uint16_t port_before = instance->config.upnp_port;
        if(wiim_client_set_volume(instance->client, &instance->config, (uint32_t)volume)) {
            printf("OK\r\n");
        } else {
            wiim_cli_print_failure(instance, "SetVolume");
        }
        wiim_cli_save_upnp_port(instance, port_before);
    } while(false);
}

static void wiim_cli_command_forget(WiimCli* instance, FuriString* args) {
    UNUSED(instance);
    UNUSED(args);
    printf(wiim_config_remove() ? "Forgotten\r\n" : "Failed to remove the settings\r\n");
}

static const WiimCliCommand wiim_cli_commands[] = {
    {"set", "set <ip>         probe the player and pin its certificate", wiim_cli_command_set},
    {"status", "status           show the player state", wiim_cli_command_status},
    {"preset", "preset <n>       start preset n (1..33)", wiim_cli_command_preset},
    {"presets", "presets          list preset names", wiim_cli_command_presets},
    {"play", "play             resume playback", wiim_cli_command_play},
    {"pause", "pause            pause playback", wiim_cli_command_pause},
    {"vol", "vol <0..100>     set the volume", wiim_cli_command_vol},
    {"forget", "forget           delete the stored player", wiim_cli_command_forget},
};

static void wiim_cli_print_usage(void) {
    printf("Usage: wiim <command>\r\n");
    for(size_t i = 0; i < COUNT_OF(wiim_cli_commands); ++i) {
        printf("  %s\r\n", wiim_cli_commands[i].usage);
    }
}

static bool wiim_cli_should_stop_callback(void* context) {
    WiimCli* instance = context;
    furi_assert(instance);
    return cli_is_pipe_broken_or_is_etx_next_char(instance->pipe);
}

static WiimCli* wiim_cli_alloc(PipeSide* pipe) {
    WiimCli* instance = malloc(sizeof(WiimCli));
    instance->pipe = pipe;
    instance->http = lan_http_alloc();
    instance->client = wiim_client_alloc(instance->http, 0);
    instance->text = furi_string_alloc();

    lan_http_set_should_stop_callback(instance->http, wiim_cli_should_stop_callback, instance);
    return instance;
}

static void wiim_cli_free(WiimCli* instance) {
    furi_string_free(instance->text);
    wiim_client_free(instance->client);
    lan_http_free(instance->http);
    free(instance);
}

static const WiimCliCommand* wiim_cli_find_command(const FuriString* name) {
    const WiimCliCommand* command = NULL;

    for(size_t i = 0; (i < COUNT_OF(wiim_cli_commands)) && (command == NULL); ++i) {
        if(furi_string_cmp_str(name, wiim_cli_commands[i].name) == 0) {
            command = &wiim_cli_commands[i];
        }
    }

    return command;
}

void wiim_cli_command(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);

    FuriString* name = furi_string_alloc();
    const WiimCliCommand* command = NULL;

    if(args_read_string_and_trim(args, name)) {
        command = wiim_cli_find_command(name);
    }

    if(command != NULL) {
        WiimCli* instance = wiim_cli_alloc(pipe);
        command->handler(instance, args);
        wiim_cli_free(instance);
    } else {
        wiim_cli_print_usage();
    }

    furi_string_free(name);
}
