#include <furi.h>
#include <cli/cli_command.h>
#include <cli/args.h>
#include <cjson/cJSON.h>

#include <wiim/wiim_client.h>
#include <wiim/wiim_discovery.h>

#include <storage/storage.h>
#include <network/network.h>
#include <lwip/tcpip.h>
#include <lwip/apps/mdns.h>

#define TAG "WiimCli"

#define WIIM_CLI_SCAN_DURATION_MS (3000U)
#define WIIM_CLI_SCAN_REPEAT_MS   (1000U)
#define WIIM_CLI_SCAN_STEP_MS     (100U)
#define WIIM_CLI_SCAN_QUERIES     (2U)

#define WIIM_CLI_MS_PER_SECOND  (1000U)
#define WIIM_CLI_TRACE_DIR_PATH EXT_PATH("apps_data/wiim")
#define WIIM_CLI_TRACE_PATH     WIIM_CLI_TRACE_DIR_PATH "/trace.log"
#define WIIM_CLI_TRACE_CHUNK    (64U)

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

// Appends one line and closes the file, so the trace survives a crash.
static void wiim_cli_trace_append(const char* message) {
    const uint32_t stack_free = furi_thread_get_stack_space(furi_thread_get_current_id());
    FuriString* line = furi_string_alloc_printf(
        "%lu ms, stack free %lu: %s\n",
        furi_get_tick() * WIIM_CLI_MS_PER_SECOND / furi_kernel_get_tick_frequency(),
        stack_free,
        message);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    if(storage_file_open(file, WIIM_CLI_TRACE_PATH, FSAM_WRITE, FSOM_OPEN_APPEND)) {
        storage_file_write(file, furi_string_get_cstr(line), furi_string_size(line));
    }
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    furi_string_free(line);
}

static void wiim_cli_trace_reset(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkpath(storage, WIIM_CLI_TRACE_DIR_PATH);
    storage_simply_remove(storage, WIIM_CLI_TRACE_PATH);
    furi_record_close(RECORD_STORAGE);
}

static void wiim_cli_progress_callback(const char* message, void* context) {
    UNUSED(context);
    wiim_cli_trace_append(message);
    FURI_LOG_I(TAG, "%s", message);
    printf("%s\r\n", message);
    fflush(stdout);
}

static void wiim_cli_print_failure(const WiimCli* instance, const char* what) {
    printf("%s failed: %s\r\n", what, wiim_client_get_error(instance->client));
}

static bool wiim_cli_load(WiimCli* instance) {
    const bool is_loaded = wiim_config_load(&instance->config);
    if(!is_loaded) {
        printf("No WiiM configured. Run: wiim set [ip]\r\n");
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

// Runs in the lwIP thread with the core lock held.
static void wiim_cli_mdns_result_callback(
    struct mdns_answer* answer,
    const char* varpart,
    int varlen,
    int flags,
    void* arg) {
    WiimDiscovery* discovery = arg;
    wiim_discovery_add_record(
        discovery,
        answer->info.type,
        (const uint8_t*)varpart,
        (varlen > 0) ? (size_t)varlen : 0,
        (flags & MDNS_SEARCH_RESULT_FIRST) != 0,
        (flags & MDNS_SEARCH_RESULT_LAST) != 0);
}

// Sends a new query, replacing the previous one. Takes the core lock.
static bool wiim_cli_mdns_query(WiimDiscovery* discovery, uint8_t* request_id, bool is_searching) {
    LOCK_TCPIP_CORE();

    if(is_searching) {
        mdns_search_stop(*request_id);
    }

    struct netif* netif = network_find_netif(NetworkNetifWifi);
    const bool is_connected = (netif != NULL) && netif_is_up(netif) && netif_is_link_up(netif) &&
                              !ip4_addr_isany(netif_ip4_addr(netif));
    const err_t err = is_connected ? mdns_search_service(
                                         NULL,
                                         WIIM_DISCOVERY_SERVICE,
                                         DNSSD_PROTO_TCP,
                                         netif,
                                         wiim_cli_mdns_result_callback,
                                         discovery,
                                         request_id) :
                                     ERR_IF;

    UNLOCK_TCPIP_CORE();

    if(!is_connected) {
        printf("Wi-Fi is not connected; discovery only works over Wi-Fi\r\n");
    } else if(err != ERR_OK) {
        printf("mDNS search failed (lwIP error %d)\r\n", err);
    }

    return err == ERR_OK;
}

// Queries twice, a second apart, and collects answers for
// WIIM_CLI_SCAN_DURATION_MS. Returns false if the search could not start or
// was cancelled.
static bool wiim_cli_scan(WiimCli* instance, WiimDiscovery* discovery) {
    wiim_discovery_reset(discovery);

    printf("Searching the Wi-Fi network for WiiM players (Ctrl+C cancels)\r\n");
    fflush(stdout);

    uint8_t request_id = 0;
    bool is_searching = false;
    bool is_failed = false;
    bool is_cancelled = false;

    for(uint32_t elapsed_ms = 0;
        (elapsed_ms < WIIM_CLI_SCAN_DURATION_MS) && !is_failed && !is_cancelled;
        elapsed_ms += WIIM_CLI_SCAN_STEP_MS) {
        const bool is_query_due = ((elapsed_ms % WIIM_CLI_SCAN_REPEAT_MS) == 0) &&
                                  ((elapsed_ms / WIIM_CLI_SCAN_REPEAT_MS) < WIIM_CLI_SCAN_QUERIES);
        if(is_query_due) {
            is_searching = wiim_cli_mdns_query(discovery, &request_id, is_searching);
            is_failed = !is_searching;
        }

        if(!is_failed) {
            furi_delay_ms(WIIM_CLI_SCAN_STEP_MS);
            is_cancelled = cli_is_pipe_broken_or_is_etx_next_char(instance->pipe);
        }
    }

    if(is_searching) {
        LOCK_TCPIP_CORE();
        mdns_search_stop(request_id);
        UNLOCK_TCPIP_CORE();
    }

    // No answer is delivered after the stop, so the list is ours again.
    wiim_discovery_finish(discovery);

    if(is_cancelled) {
        printf("Cancelled\r\n");
    }

    return !is_failed && !is_cancelled;
}

static void wiim_cli_print_players(const WiimDiscovery* discovery) {
    for(size_t i = 0; i < discovery->count; ++i) {
        printf("  %-15s %s\r\n", discovery->players[i].host, discovery->players[i].name);
    }
}

static void wiim_cli_command_scan(WiimCli* instance, FuriString* args) {
    UNUSED(args);
    WiimDiscovery* discovery = malloc(sizeof(WiimDiscovery));

    if(wiim_cli_scan(instance, discovery)) {
        printf("%zu WiiM player(s) found\r\n", discovery->count);
        wiim_cli_print_players(discovery);
    }

    free(discovery);
}

// Fills host with the only player on the network; prints the choices otherwise.
static bool wiim_cli_find_single_player(WiimCli* instance, FuriString* host) {
    WiimDiscovery* discovery = malloc(sizeof(WiimDiscovery));
    bool is_found = false;

    if(wiim_cli_scan(instance, discovery)) {
        if(discovery->count == 1) {
            printf("Found %s\r\n", discovery->players[0].name);
            furi_string_set_str(host, discovery->players[0].host);
            is_found = true;
        } else if(discovery->count == 0) {
            printf("No WiiM player answered. Run: wiim set <ip>\r\n");
        } else {
            printf("%zu WiiM players found, pick one with: wiim set <ip>\r\n", discovery->count);
            wiim_cli_print_players(discovery);
        }
    }

    free(discovery);
    return is_found;
}

static void wiim_cli_command_set(WiimCli* instance, FuriString* args) {
    FuriString* host = furi_string_alloc();

    do {
        if(!args_read_string_and_trim(args, host)) {
            if(!wiim_cli_find_single_player(instance, host)) {
                break;
            }
        } else if(!lan_http_is_valid_ipv4(furi_string_get_cstr(host))) {
            printf("Usage: wiim set [ip], e.g. wiim set 192.168.1.30\r\n");
            break;
        }

        furi_string_printf(
            instance->text, "Probing %s (Ctrl+C cancels)", furi_string_get_cstr(host));
        wiim_cli_progress_callback(furi_string_get_cstr(instance->text), NULL);
        if(!wiim_client_probe(instance->client, furi_string_get_cstr(host), &instance->config)) {
            wiim_cli_print_failure(instance, "Probe");
            break;
        }

        wiim_cli_progress_callback("Probe done, showing the player", NULL);
        printf("Found a LinkPlay device at %s:\r\n", instance->config.host);
        wiim_cli_print_status_json(wiim_client_get_body(instance->client));
        wiim_cli_print_trust(instance);

        wiim_cli_progress_callback("Saving the settings", NULL);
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

static void wiim_cli_command_ytm(WiimCli* instance, FuriString* args) {
    FuriString* resource = furi_string_alloc();

    do {
        furi_string_trim(args);
        if(!args_read_string_and_trim(args, resource) ||
           !wiim_queue_is_youtube_music_resource(furi_string_get_cstr(resource))) {
            printf("Usage: wiim ytm <playlists/ID|albums/ID|artists/ID> [name]\r\n");
            break;
        }

        if(furi_string_empty(args)) {
            furi_string_set(args, resource);
        }
        if(!wiim_queue_is_valid_name(furi_string_get_cstr(args))) {
            printf("The name must be 1..%d characters\r\n", WIIM_QUEUE_NAME_SIZE - 1);
            break;
        }

        if(!wiim_cli_load(instance)) {
            break;
        }

        const uint16_t port_before = instance->config.upnp_port;
        if(wiim_client_play_youtube_music(
               instance->client,
               &instance->config,
               furi_string_get_cstr(resource),
               furi_string_get_cstr(args))) {
            printf("OK, queue \"%s\" started\r\n", furi_string_get_cstr(args));
        } else {
            wiim_cli_print_failure(instance, "YouTube Music queue");
        }
        wiim_cli_save_upnp_port(instance, port_before);
    } while(false);

    wiim_cli_print_heap(instance);
    furi_string_free(resource);
}

static void wiim_cli_command_trace(WiimCli* instance, FuriString* args) {
    UNUSED(instance);
    UNUSED(args);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    if(storage_file_open(file, WIIM_CLI_TRACE_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char chunk[WIIM_CLI_TRACE_CHUNK];
        size_t size = 0;
        while((size = storage_file_read(file, chunk, sizeof(chunk))) > 0) {
            for(size_t i = 0; i < size; ++i) {
                if(chunk[i] == '\n') {
                    putchar('\r');
                }
                putchar(chunk[i]);
            }
        }
    } else {
        printf("No trace yet\r\n");
    }

    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

static void wiim_cli_command_forget(WiimCli* instance, FuriString* args) {
    UNUSED(instance);
    UNUSED(args);
    printf(wiim_config_remove() ? "Forgotten\r\n" : "Failed to remove the settings\r\n");
}

static const WiimCliCommand wiim_cli_commands[] = {
    {"scan", "scan             list the WiiM players on the Wi-Fi network", wiim_cli_command_scan},
    {"set",
     "set [ip]         probe the player (the only one found if no ip) and pin its certificate",
     wiim_cli_command_set},
    {"status", "status           show the player state", wiim_cli_command_status},
    {"preset", "preset <n>       start preset n (1..33)", wiim_cli_command_preset},
    {"presets", "presets          list preset names", wiim_cli_command_presets},
    {"play", "play             resume playback", wiim_cli_command_play},
    {"pause", "pause            pause playback", wiim_cli_command_pause},
    {"vol", "vol <0..100>     set the volume", wiim_cli_command_vol},
    {"ytm",
     "ytm <res> [name] play a YouTube Music playlist, album or artist",
     wiim_cli_command_ytm},
    {"forget", "forget           delete the stored player", wiim_cli_command_forget},
    {"trace", "trace            show the steps of the last command", wiim_cli_command_trace},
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

    wiim_client_set_progress_callback(instance->client, wiim_cli_progress_callback, NULL);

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
        if(command->handler != wiim_cli_command_trace) {
            wiim_cli_trace_reset();
        }

        WiimCli* instance = wiim_cli_alloc(pipe);
        command->handler(instance, args);
        wiim_cli_free(instance);
    } else {
        wiim_cli_print_usage();
    }

    furi_string_free(name);
}
