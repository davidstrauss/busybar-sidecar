#include <furi.h>
#include <cli/cli_command.h>
#include <cli/args.h>
#include <cjson/cJSON.h>

#include <lutron/lutron_leap.h>
#include <lutron/lutron_pairing.h>
#include <lutron/lutron_zone.h>

#define TAG "LutronCli"

#define LUTRON_CLI_CONNECT_TIMEOUT_MS (20000U)
#define LUTRON_CLI_READ_TIMEOUT_MS    (10000U)
#define LUTRON_CLI_URL_SIZE           (48)
#define LUTRON_CLI_AREA_DEPTH_MAX     (8U)
#define LUTRON_CLI_INDENT             (2)

typedef struct {
    PipeSide* pipe;
    LutronLeap* leap;
    LutronPairing* pairing;
    LutronLeapTls tls;
    FuriString* error;
    FuriString* text;
} LutronCli;

typedef void (*LutronCliCommandHandler)(LutronCli* instance, FuriString* args);

typedef struct {
    const char* name;
    const char* usage;
    LutronCliCommandHandler handler;
} LutronCliCommand;

static void
    lutron_cli_progress_callback(LutronPairingStep step, const char* message, void* context) {
    UNUSED(context);
    printf("%s%s\r\n", message, (step == LutronPairingStepPressButton) ? " (Ctrl+C cancels)" : "");
    fflush(stdout);
}

static bool lutron_cli_connect(LutronCli* instance) {
    bool is_connected = false;

    if(!lutron_pairing_load(instance->pairing)) {
        printf("Not paired with a processor. Run: lutron pair <ip>\r\n");
    } else {
        lutron_pairing_get_tls(instance->pairing, &instance->tls);
        is_connected = lutron_leap_open(
            instance->leap,
            instance->pairing->host,
            LUTRON_LEAP_PORT,
            &instance->tls,
            LUTRON_CLI_CONNECT_TIMEOUT_MS);
        if(!is_connected) {
            printf(
                "Connecting to %s failed: %s\r\n",
                instance->pairing->host,
                lutron_leap_get_error(instance->leap));
        }
    }

    return is_connected;
}

// A ReadRequest that must answer 200; prints why not and returns NULL.
static cJSON* lutron_cli_read(LutronCli* instance, const char* url) {
    cJSON* response =
        lutron_leap_request(instance->leap, "ReadRequest", url, NULL, LUTRON_CLI_READ_TIMEOUT_MS);

    if(response == NULL) {
        printf("Reading %s failed: %s\r\n", url, lutron_leap_get_error(instance->leap));
    } else if(lutron_leap_get_status(response) != LUTRON_LEAP_STATUS_OK) {
        printf("Reading %s refused (status %d)\r\n", url, lutron_leap_get_status(response));
        cJSON_Delete(response);
        response = NULL;
    }

    return response;
}

static const char* lutron_cli_get_string(const cJSON* object, const char* name) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, name);
    return cJSON_IsString(item) ? item->valuestring : "?";
}

static bool lutron_cli_read_zone_id(FuriString* args, uint32_t* out) {
    int value = 0;
    const bool is_valid = args_read_int_and_trim(args, &value) && (value > 0);
    *out = (uint32_t)value;
    return is_valid;
}

// pair

static void lutron_cli_command_pair(LutronCli* instance, FuriString* args) {
    FuriString* host = furi_string_alloc();

    if(!args_read_string_and_trim(args, host)) {
        printf("Usage: lutron pair <ip>, e.g. lutron pair 192.168.1.40\r\n");
    } else if(lutron_pairing_pair(
                  instance->pairing,
                  instance->leap,
                  furi_string_get_cstr(host),
                  lutron_cli_progress_callback,
                  NULL,
                  instance->error)) {
        if(lutron_pairing_save(instance->pairing)) {
            printf("Paired with %s and stored on the SD card\r\n", instance->pairing->host);
        } else {
            printf("Paired, but storing the certificate on the SD card failed\r\n");
        }
    } else {
        printf("Pairing failed: %s\r\n", furi_string_get_cstr(instance->error));
    }

    furi_string_free(host);
}

// info

static void lutron_cli_command_info(LutronCli* instance, FuriString* args) {
    UNUSED(args);

    if(lutron_cli_connect(instance)) {
        cJSON* response = lutron_cli_read(instance, "/server/1/status/ping");
        const cJSON* ping = lutron_leap_get_body_item(response, "PingResponse");
        const cJSON* version = cJSON_GetObjectItemCaseSensitive(ping, "LEAPVersion");

        if(response != NULL) {
            printf("Processor %s answers", instance->pairing->host);
            if(cJSON_IsNumber(version)) {
                printf(", LEAP %.3f", version->valuedouble);
            }
            printf("\r\n");
        }
        cJSON_Delete(response);
    }
}

// areas

static void
    lutron_cli_print_area_children(const cJSON* areas, uint32_t parent_id, uint32_t depth) {
    const cJSON* area = NULL;

    cJSON_ArrayForEach(area, areas) {
        const cJSON* parent = cJSON_GetObjectItemCaseSensitive(area, "Parent");
        if(lutron_leap_get_href_id(parent) == parent_id) {
            const uint32_t id = lutron_leap_get_href_id(area);
            printf(
                "  %6lu  %*s%s\r\n",
                id,
                (int)(depth * LUTRON_CLI_INDENT),
                "",
                lutron_cli_get_string(area, "Name"));
            if((depth + 1 < LUTRON_CLI_AREA_DEPTH_MAX) && (id != 0)) {
                lutron_cli_print_area_children(areas, id, depth + 1);
            }
        }
    }
}

static void lutron_cli_command_areas(LutronCli* instance, FuriString* args) {
    UNUSED(args);

    if(lutron_cli_connect(instance)) {
        cJSON* response = lutron_cli_read(instance, "/area");
        if(response != NULL) {
            // The root area has no parent, which reads as parent 0.
            lutron_cli_print_area_children(lutron_leap_get_body_item(response, "Areas"), 0, 0);
        }
        cJSON_Delete(response);
    }
}

// zones

static bool lutron_cli_print_area_zones(LutronCli* instance, uint32_t area_id) {
    char url[LUTRON_CLI_URL_SIZE];
    snprintf(url, sizeof(url), "/area/%lu/associatedzone", area_id);

    cJSON* response = lutron_cli_read(instance, url);
    const cJSON* zone = NULL;

    cJSON_ArrayForEach(zone, lutron_leap_get_body_item(response, "Zones")) {
        printf(
            "  %6lu  %-13s %s\r\n",
            lutron_leap_get_href_id(zone),
            lutron_cli_get_string(zone, "ControlType"),
            lutron_cli_get_string(zone, "Name"));
    }

    cJSON_Delete(response);
    return response != NULL;
}

static void lutron_cli_command_zones(LutronCli* instance, FuriString* args) {
    uint32_t area_id = 0;
    const bool has_area = !furi_string_empty(args);

    if(has_area && !lutron_cli_read_zone_id(args, &area_id)) {
        printf("Usage: lutron zones [area]\r\n");
    } else if(lutron_cli_connect(instance)) {
        if(has_area) {
            lutron_cli_print_area_zones(instance, area_id);
        } else {
            cJSON* response = lutron_cli_read(instance, "/area");
            const cJSON* area = NULL;
            bool is_ok = true;

            cJSON_ArrayForEach(area, lutron_leap_get_body_item(response, "Areas")) {
                if(is_ok && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(area, "IsLeaf"))) {
                    printf("%s:\r\n", lutron_cli_get_string(area, "Name"));
                    is_ok = lutron_cli_print_area_zones(instance, lutron_leap_get_href_id(area));
                }
            }
            cJSON_Delete(response);
        }
    }
}

// get

static void lutron_cli_print_zone_status(const cJSON* status) {
    const cJSON* level = cJSON_GetObjectItemCaseSensitive(status, "Level");
    const cJSON* switched = cJSON_GetObjectItemCaseSensitive(status, "SwitchedLevel");
    const cJSON* color = cJSON_GetObjectItemCaseSensitive(status, "ColorTuningStatus");
    const cJSON* white = cJSON_GetObjectItemCaseSensitive(color, "WhiteTuningLevel");
    const cJSON* kelvin = cJSON_GetObjectItemCaseSensitive(white, "Kelvin");

    if(cJSON_IsNumber(level)) {
        printf("  level %d%%\r\n", level->valueint);
    }
    if(cJSON_IsString(switched)) {
        printf("  switched %s\r\n", switched->valuestring);
    }
    if(cJSON_IsNumber(kelvin)) {
        printf("  white %d K\r\n", kelvin->valueint);
    }
}

static void lutron_cli_command_get(LutronCli* instance, FuriString* args) {
    uint32_t zone_id = 0;

    if(!lutron_cli_read_zone_id(args, &zone_id)) {
        printf("Usage: lutron get <zone>\r\n");
    } else if(lutron_cli_connect(instance)) {
        char url[LUTRON_CLI_URL_SIZE];
        snprintf(url, sizeof(url), "/zone/%lu", zone_id);
        cJSON* definition = lutron_cli_read(instance, url);

        if(definition != NULL) {
            const cJSON* zone = lutron_leap_get_body_item(definition, "Zone");
            printf(
                "Zone %lu, %s (%s)\r\n",
                zone_id,
                lutron_cli_get_string(zone, "Name"),
                lutron_cli_get_string(zone, "ControlType"));

            snprintf(url, sizeof(url), "/zone/%lu/status", zone_id);
            cJSON* status = lutron_cli_read(instance, url);
            lutron_cli_print_zone_status(lutron_leap_get_body_item(status, "ZoneStatus"));
            cJSON_Delete(status);
        }
        cJSON_Delete(definition);
    }
}

// read: any resource, as JSON. Only ever a ReadRequest, so nothing changes.

static void lutron_cli_print_json(const cJSON* item) {
    char* text = cJSON_Print(item);
    if(text == NULL) {
        printf("(out of memory)\r\n");
        return;
    }
    for(const char* c = text; *c != '\0'; ++c) {
        if(*c == '\n') {
            putchar('\r');
        }
        putchar(*c);
    }
    printf("\r\n");
    cJSON_free(text);
}

static void lutron_cli_command_read(LutronCli* instance, FuriString* args) {
    FuriString* url = furi_string_alloc();

    if(!args_read_string_and_trim(args, url) || (furi_string_get_char(url, 0) != '/')) {
        printf("Usage: lutron read <url>, e.g. lutron read /area/537/associatedareascene\r\n");
    } else if(lutron_cli_connect(instance)) {
        cJSON* response = lutron_leap_request(
            instance->leap,
            "ReadRequest",
            furi_string_get_cstr(url),
            NULL,
            LUTRON_CLI_READ_TIMEOUT_MS);
        if(response == NULL) {
            printf("Reading failed: %s\r\n", lutron_leap_get_error(instance->leap));
        } else {
            printf("Status %d\r\n", lutron_leap_get_status(response));
            const cJSON* body = cJSON_GetObjectItemCaseSensitive(response, "Body");
            if(body != NULL) {
                lutron_cli_print_json(body);
            }
        }
        cJSON_Delete(response);
    }

    furi_string_free(url);
}

// scenes: what can change several zones at once. Not every processor offers
// every list, so a missing one is reported, not an error.

// A ReadRequest whose refusal is expected; returns NULL quietly unless 200.
static cJSON* lutron_cli_try_read(LutronCli* instance, const char* url) {
    cJSON* response =
        lutron_leap_request(instance->leap, "ReadRequest", url, NULL, LUTRON_CLI_READ_TIMEOUT_MS);
    if(lutron_leap_get_status(response) != LUTRON_LEAP_STATUS_OK) {
        if(response == NULL) {
            printf("    %s: %s\r\n", url, lutron_leap_get_error(instance->leap));
        }
        cJSON_Delete(response);
        response = NULL;
    }
    return response;
}

// The first array in a response body, whatever it is called.
static const cJSON* lutron_cli_get_body_array(const cJSON* response) {
    const cJSON* item = NULL;
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(response, "Body")) {
        if(cJSON_IsArray(item)) {
            return item;
        }
    }
    return NULL;
}

static const char* lutron_cli_get_label(const cJSON* object) {
    const char* name = lutron_cli_get_string(object, "Name");
    if(strcmp(name, "?") == 0) {
        name =
            lutron_cli_get_string(cJSON_GetObjectItemCaseSensitive(object, "Engraving"), "Text");
    }
    return name;
}

static void lutron_cli_print_device_buttons(LutronCli* instance, uint32_t device_id) {
    char url[LUTRON_CLI_URL_SIZE];
    snprintf(url, sizeof(url), "/device/%lu/buttongroup/expanded", device_id);

    cJSON* response = lutron_cli_try_read(instance, url);
    const cJSON* group = NULL;
    cJSON_ArrayForEach(group, lutron_cli_get_body_array(response)) {
        const cJSON* button = NULL;
        cJSON_ArrayForEach(button, cJSON_GetObjectItemCaseSensitive(group, "Buttons")) {
            printf(
                "      button %6lu  %s\r\n",
                lutron_leap_get_href_id(button),
                lutron_cli_get_label(button));
        }
    }
    cJSON_Delete(response);
}

static void lutron_cli_print_area_scenes(LutronCli* instance, uint32_t area_id) {
    char url[LUTRON_CLI_URL_SIZE];

    snprintf(url, sizeof(url), "/area/%lu/associatedareascene", area_id);
    cJSON* scenes = lutron_cli_try_read(instance, url);
    const cJSON* scene = NULL;
    cJSON_ArrayForEach(scene, lutron_cli_get_body_array(scenes)) {
        printf(
            "    scene %6lu  %s\r\n", lutron_leap_get_href_id(scene), lutron_cli_get_label(scene));
    }
    cJSON_Delete(scenes);

    snprintf(url, sizeof(url), "/area/%lu/associatedcontrolstation", area_id);
    cJSON* stations = lutron_cli_try_read(instance, url);
    const cJSON* station = NULL;
    cJSON_ArrayForEach(station, lutron_cli_get_body_array(stations)) {
        printf("    keypad %s\r\n", lutron_cli_get_label(station));
        const cJSON* ganged = NULL;
        cJSON_ArrayForEach(
            ganged, cJSON_GetObjectItemCaseSensitive(station, "AssociatedGangedDevices")) {
            lutron_cli_print_device_buttons(
                instance,
                lutron_leap_get_href_id(cJSON_GetObjectItemCaseSensitive(ganged, "Device")));
        }
    }
    cJSON_Delete(stations);
}

static void lutron_cli_command_scenes(LutronCli* instance, FuriString* args) {
    uint32_t area_id = 0;
    const bool has_area = !furi_string_empty(args);

    if(has_area && !lutron_cli_read_zone_id(args, &area_id)) {
        printf("Usage: lutron scenes [area]\r\n");
        return;
    }
    if(!lutron_cli_connect(instance)) {
        return;
    }

    if(has_area) {
        lutron_cli_print_area_scenes(instance, area_id);
    } else {
        cJSON* areas = lutron_cli_read(instance, "/area");
        const cJSON* area = NULL;
        cJSON_ArrayForEach(area, lutron_leap_get_body_item(areas, "Areas")) {
            if(cli_is_pipe_broken_or_is_etx_next_char(instance->pipe)) {
                break;
            }
            if(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(area, "IsLeaf"))) {
                printf(
                    "%s (area %lu):\r\n",
                    lutron_cli_get_string(area, "Name"),
                    lutron_leap_get_href_id(area));
                lutron_cli_print_area_scenes(instance, lutron_leap_get_href_id(area));
            }
        }
        cJSON_Delete(areas);
    }

    // Whole-home scenes: buttons with no keypad.
    cJSON* virtuals = lutron_cli_try_read(instance, "/virtualbutton");
    if(virtuals != NULL) {
        printf("Virtual buttons:\r\n");
    }
    const cJSON* button = NULL;
    cJSON_ArrayForEach(button, lutron_cli_get_body_array(virtuals)) {
        const cJSON* is_programmed = cJSON_GetObjectItemCaseSensitive(button, "IsProgrammed");
        if(!cJSON_IsFalse(is_programmed)) {
            printf(
                "    button %6lu  %s\r\n",
                lutron_leap_get_href_id(button),
                lutron_cli_get_label(button));
        }
    }
    cJSON_Delete(virtuals);
}

// Commands

static void lutron_cli_set_level(LutronCli* instance, uint32_t zone_id, uint32_t level) {
    LutronZoneKind kind = LutronZoneKindLevel;

    if(!lutron_cli_connect(instance)) {
        return;
    }

    if(lutron_zone_read_kind(
           instance->leap, zone_id, &kind, NULL, instance->text, instance->error) &&
       lutron_zone_command(
           instance->leap, zone_id, lutron_zone_make_level_body(kind, level), instance->error)) {
        printf("OK: %s to %lu%%\r\n", furi_string_get_cstr(instance->text), level);
    } else {
        printf("Failed: %s\r\n", furi_string_get_cstr(instance->error));
    }
}

static void lutron_cli_command_set(LutronCli* instance, FuriString* args) {
    uint32_t zone_id = 0;
    int level = 0;

    if(!lutron_cli_read_zone_id(args, &zone_id) || !args_read_int_and_trim(args, &level) ||
       (level < 0) || (level > (int)LUTRON_ZONE_LEVEL_MAX)) {
        printf("Usage: lutron set <zone> <0..100>\r\n");
    } else {
        lutron_cli_set_level(instance, zone_id, (uint32_t)level);
    }
}

static void lutron_cli_set_full_or_none(LutronCli* instance, FuriString* args, bool is_full) {
    uint32_t zone_id = 0;

    if(!lutron_cli_read_zone_id(args, &zone_id)) {
        printf("Usage: lutron %s <zone>\r\n", is_full ? "on" : "off");
    } else {
        lutron_cli_set_level(instance, zone_id, is_full ? LUTRON_ZONE_LEVEL_MAX : 0);
    }
}

static void lutron_cli_command_on(LutronCli* instance, FuriString* args) {
    lutron_cli_set_full_or_none(instance, args, true);
}

static void lutron_cli_command_off(LutronCli* instance, FuriString* args) {
    lutron_cli_set_full_or_none(instance, args, false);
}

static void lutron_cli_command_kelvin(LutronCli* instance, FuriString* args) {
    uint32_t zone_id = 0;
    int kelvin = 0;
    LutronZoneKind kind = LutronZoneKindLevel;

    if(!lutron_cli_read_zone_id(args, &zone_id) || !args_read_int_and_trim(args, &kelvin) ||
       (kelvin < (int)LUTRON_ZONE_KELVIN_MIN) || (kelvin > (int)LUTRON_ZONE_KELVIN_MAX)) {
        printf(
            "Usage: lutron kelvin <zone> <%u..%u>\r\n",
            LUTRON_ZONE_KELVIN_MIN,
            LUTRON_ZONE_KELVIN_MAX);
    } else if(lutron_cli_connect(instance)) {
        if(!lutron_zone_read_kind(
               instance->leap, zone_id, &kind, NULL, instance->text, instance->error)) {
            printf("Failed: %s\r\n", furi_string_get_cstr(instance->error));
        } else if(!lutron_zone_kind_has_kelvin(kind)) {
            printf("%s is not a tunable white light\r\n", furi_string_get_cstr(instance->text));
        } else if(lutron_zone_command(
                      instance->leap,
                      zone_id,
                      lutron_zone_make_kelvin_body(kind, (uint32_t)kelvin),
                      instance->error)) {
            printf("OK: %s to %d K\r\n", furi_string_get_cstr(instance->text), kelvin);
        } else {
            printf("Failed: %s\r\n", furi_string_get_cstr(instance->error));
        }
    }
}

static void lutron_cli_move(LutronCli* instance, FuriString* args, LutronZoneMove move) {
    uint32_t zone_id = 0;

    if(!lutron_cli_read_zone_id(args, &zone_id)) {
        printf("Usage: lutron raise|lower|stop <zone>\r\n");
    } else if(lutron_cli_connect(instance)) {
        if(lutron_zone_command(
               instance->leap, zone_id, lutron_zone_make_move_body(move), instance->error)) {
            printf("OK\r\n");
        } else {
            printf("Failed: %s\r\n", furi_string_get_cstr(instance->error));
        }
    }
}

static void lutron_cli_command_raise(LutronCli* instance, FuriString* args) {
    lutron_cli_move(instance, args, LutronZoneMoveRaise);
}

static void lutron_cli_command_lower(LutronCli* instance, FuriString* args) {
    lutron_cli_move(instance, args, LutronZoneMoveLower);
}

static void lutron_cli_command_stop(LutronCli* instance, FuriString* args) {
    lutron_cli_move(instance, args, LutronZoneMoveStop);
}

static void lutron_cli_command_forget(LutronCli* instance, FuriString* args) {
    UNUSED(instance);
    UNUSED(args);
    printf(
        lutron_pairing_remove() ? "Forgotten. The processor still lists this client until it\r\n"
                                  "is removed there.\r\n" :
                                  "Failed to remove the stored certificate\r\n");
}

static const LutronCliCommand lutron_cli_commands[] = {
    {"pair",
     "pair <ip>              pair with a processor (press its button when asked)",
     lutron_cli_command_pair},
    {"info", "info                   check the connection", lutron_cli_command_info},
    {"areas", "areas                  list the areas", lutron_cli_command_areas},
    {"zones",
     "zones [area]           list the zones, of one area or of all",
     lutron_cli_command_zones},
    {"get", "get <zone>             show a zone's state", lutron_cli_command_get},
    {"scenes",
     "scenes [area]          list scenes and keypad buttons, of one area or of all",
     lutron_cli_command_scenes},
    {"read",
     "read <url>             show any resource as JSON (reads only)",
     lutron_cli_command_read},
    {"set",
     "set <zone> <0..100>    dim a light or move a shade (100 is open)",
     lutron_cli_command_set},
    {"on", "on <zone>              full on, or open a shade", lutron_cli_command_on},
    {"off", "off <zone>             off, or close a shade", lutron_cli_command_off},
    {"kelvin",
     "kelvin <zone> <K>      set a tunable white light's colour temperature",
     lutron_cli_command_kelvin},
    {"raise", "raise <zone>           start raising a shade", lutron_cli_command_raise},
    {"lower", "lower <zone>           start lowering a shade", lutron_cli_command_lower},
    {"stop", "stop <zone>            stop a moving shade", lutron_cli_command_stop},
    {"forget", "forget                 delete the stored certificate", lutron_cli_command_forget},
};

static void lutron_cli_print_usage(void) {
    printf("Usage: lutron <command>\r\n");
    for(size_t i = 0; i < COUNT_OF(lutron_cli_commands); ++i) {
        printf("  %s\r\n", lutron_cli_commands[i].usage);
    }
    if(!lutron_pairing_is_supported()) {
        printf(
            "This firmware cannot pair: it was built without Lutron's pairing certificate.\r\n");
    }
}

static bool lutron_cli_should_stop_callback(void* context) {
    LutronCli* instance = context;
    furi_assert(instance);
    return cli_is_pipe_broken_or_is_etx_next_char(instance->pipe);
}

static LutronCli* lutron_cli_alloc(PipeSide* pipe) {
    LutronCli* instance = malloc(sizeof(LutronCli));
    instance->pipe = pipe;
    instance->leap = lutron_leap_alloc();
    instance->pairing = lutron_pairing_alloc();
    instance->error = furi_string_alloc();
    instance->text = furi_string_alloc();
    lutron_leap_set_should_stop_callback(
        instance->leap, lutron_cli_should_stop_callback, instance);
    return instance;
}

static void lutron_cli_free(LutronCli* instance) {
    lutron_leap_free(instance->leap);
    lutron_pairing_free(instance->pairing);
    furi_string_free(instance->text);
    furi_string_free(instance->error);
    free(instance);
}

static const LutronCliCommand* lutron_cli_find_command(const FuriString* name) {
    const LutronCliCommand* command = NULL;

    for(size_t i = 0; (i < COUNT_OF(lutron_cli_commands)) && (command == NULL); ++i) {
        if(furi_string_cmp_str(name, lutron_cli_commands[i].name) == 0) {
            command = &lutron_cli_commands[i];
        }
    }

    return command;
}

void lutron_cli_command(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);

    FuriString* name = furi_string_alloc();
    const LutronCliCommand* command = NULL;

    if(args_read_string_and_trim(args, name)) {
        command = lutron_cli_find_command(name);
    }

    if(command != NULL) {
        LutronCli* instance = lutron_cli_alloc(pipe);
        command->handler(instance, args);
        lutron_cli_free(instance);
    } else {
        lutron_cli_print_usage();
    }

    furi_string_free(name);
}
