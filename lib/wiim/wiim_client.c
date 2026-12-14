#include "wiim_client.h"

#include <cjson/cJSON.h>

#include <stdarg.h>

#define TAG "WiimClient"

#define WIIM_CLIENT_HTTP_STATUS_OK     (200)
#define WIIM_CLIENT_API_PATH_FORMAT    "/httpapi.asp?command=%s"
#define WIIM_CLIENT_COMMAND_STATUS     "getStatusEx"
#define WIIM_CLIENT_COMMAND_PRESET     "MCUKeyShortClick:%lu"
#define WIIM_CLIENT_COMMAND_SIZE       (32)
#define WIIM_CLIENT_REPLY_OK           "OK"
#define WIIM_CLIENT_UPNP_HOST_FORMAT   "%s:%u"
#define WIIM_CLIENT_UPNP_HOST_SIZE     (24)
#define WIIM_CLIENT_SOAP_CONTENT_TYPE  "text/xml; charset=\"utf-8\""
#define WIIM_CLIENT_SOAP_ACTION_FORMAT "SOAPACTION: \"%s#%s\"\r\n"
#define WIIM_CLIENT_SOAP_FORMAT                                                  \
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"                                 \
    "<s:Envelope s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\" " \
    "xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body>"             \
    "<u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>"
#define WIIM_CLIENT_ARGS_INSTANCE     "<InstanceID>0</InstanceID>"
#define WIIM_CLIENT_ARGS_CHANNEL      WIIM_CLIENT_ARGS_INSTANCE "<Channel>Master</Channel>"
#define WIIM_CLIENT_ARGS_PLAY         WIIM_CLIENT_ARGS_INSTANCE "<Speed>1</Speed>"
#define WIIM_CLIENT_ARGS_VOLUME       WIIM_CLIENT_ARGS_CHANNEL "<DesiredVolume>%lu</DesiredVolume>"
#define WIIM_CLIENT_ARGS_KEY_MAPPING  ""
#define WIIM_CLIENT_ARGS_SIZE         (128)
#define WIIM_CLIENT_QUEUE_FIRST_INDEX (1U)
#define WIIM_CLIENT_MS_PER_SECOND     (1000U)

typedef struct {
    const char* type;
    const char* control_path;
} WiimClientUpnpServiceInfo;

struct WiimClient {
    LanHttp* http;
    uint32_t timeout_ms;
    FuriString* body;
    FuriString* error;
    FuriString* headers;
    FuriString* soap;
    WiimClientProgressCallback progress_callback;
    void* progress_context;
};

static const WiimClientUpnpServiceInfo wiim_client_upnp_services[] = {
    [WiimUpnpServiceAvTransport] =
        {"urn:schemas-upnp-org:service:AVTransport:1", "/upnp/control/rendertransport1"},
    [WiimUpnpServiceRenderingControl] =
        {"urn:schemas-upnp-org:service:RenderingControl:1", "/upnp/control/rendercontrol1"},
    [WiimUpnpServicePlayQueue] =
        {"urn:schemas-wiimu-com:service:PlayQueue:1", "/upnp/control/PlayQueue1"},
};

static_assert(COUNT_OF(wiim_client_upnp_services) == WiimUpnpServiceMax);

static const uint16_t wiim_client_upnp_ports[] = {
    WIIM_CONFIG_UPNP_PORT_PRIMARY,
    WIIM_CONFIG_UPNP_PORT_FALLBACK,
};

static void wiim_client_report(WiimClient* instance, const char* format, ...) {
    if(instance->progress_callback == NULL) {
        return;
    }

    va_list args;
    va_start(args, format);
    FuriString* message = furi_string_alloc_vprintf(format, args);
    va_end(args);

    instance->progress_callback(furi_string_get_cstr(message), instance->progress_context);
    furi_string_free(message);
}

static bool wiim_client_run(WiimClient* instance, const LanHttpRequest* request) {
    const char* scheme = (request->security == LanHttpSecurityPlain) ? "http" : "https";
    wiim_client_report(
        instance, "%s %s://%s%s ...", request->method, scheme, request->host, request->path);

    const uint32_t started_ticks = furi_get_tick();
    int http_status = 0;
    const LanHttpStatus status =
        lan_http_request(instance->http, request, &http_status, instance->body, instance->error);
    const uint32_t elapsed_ms = (furi_get_tick() - started_ticks) * WIIM_CLIENT_MS_PER_SECOND /
                                furi_kernel_get_tick_frequency();

    if(status != LanHttpStatusOk) {
        wiim_client_report(
            instance,
            "  failed after %lu ms: %s",
            elapsed_ms,
            furi_string_get_cstr(instance->error));
    } else {
        wiim_client_report(
            instance,
            "  HTTP %d after %lu ms, %zu bytes",
            http_status,
            elapsed_ms,
            furi_string_size(instance->body));
    }

    bool success = false;
    if(status != LanHttpStatusOk) {
        FURI_LOG_W(
            TAG,
            "%s %s failed: %s",
            request->host,
            request->path,
            furi_string_get_cstr(instance->error));
    } else if(http_status != WIIM_CLIENT_HTTP_STATUS_OK) {
        furi_string_printf(instance->error, "HTTP %d", http_status);
        FURI_LOG_W(TAG, "%s %s: HTTP %d", request->host, request->path, http_status);
    } else {
        success = true;
    }

    return success;
}

static bool wiim_client_api_request(
    WiimClient* instance,
    const char* host,
    WiimScheme scheme,
    LanHttpFingerprint* fingerprint,
    const char* command) {
    FuriString* path = furi_string_alloc_printf(WIIM_CLIENT_API_PATH_FORMAT, command);

    const LanHttpRequest request = {
        .host = host,
        .security = (scheme == WiimSchemeHttps) ? LanHttpSecurityTofu : LanHttpSecurityPlain,
        .fingerprint = fingerprint,
        .method = "GET",
        .path = furi_string_get_cstr(path),
        .timeout_ms = instance->timeout_ms,
    };
    const bool success = wiim_client_run(instance, &request);

    furi_string_free(path);
    return success;
}

static bool wiim_client_is_json_object(const FuriString* body) {
    cJSON* json = cJSON_Parse(furi_string_get_cstr(body));
    const bool is_object = cJSON_IsObject(json);
    cJSON_Delete(json);
    return is_object;
}

static bool wiim_client_probe_scheme(WiimClient* instance, WiimConfig* config, WiimScheme scheme) {
    config->scheme = scheme;
    memset(&config->fingerprint, 0, sizeof(LanHttpFingerprint));

    bool is_found = wiim_client_api_request(
        instance, config->host, scheme, &config->fingerprint, WIIM_CLIENT_COMMAND_STATUS);
    if(is_found) {
        wiim_client_report(instance, "  parsing the answer as JSON");
        if(!wiim_client_is_json_object(instance->body)) {
            furi_string_set_str(instance->error, "getStatusEx did not return JSON");
            is_found = false;
        } else {
            wiim_client_report(instance, "  JSON object, OK");
        }
    }

    if(!is_found || (scheme != WiimSchemeHttps)) {
        memset(&config->fingerprint, 0, sizeof(LanHttpFingerprint));
    }

    return is_found;
}

static void wiim_client_probe_upnp(WiimClient* instance, WiimConfig* config) {
    FuriString* status_json = furi_string_alloc_set(instance->body);

    wiim_client_report(instance, "Looking for the UPnP port");
    config->upnp_port = 0;
    wiim_client_upnp(
        instance,
        config,
        WiimUpnpServiceAvTransport,
        "GetTransportInfo",
        WIIM_CLIENT_ARGS_INSTANCE);

    furi_string_set(instance->body, status_json);
    furi_string_free(status_json);
}

WiimClient* wiim_client_alloc(LanHttp* http, uint32_t timeout_ms) {
    furi_check(http);

    WiimClient* instance = malloc(sizeof(WiimClient));
    instance->http = http;
    instance->timeout_ms = timeout_ms;
    instance->body = furi_string_alloc();
    instance->error = furi_string_alloc();
    instance->headers = furi_string_alloc();
    instance->soap = furi_string_alloc();
    instance->progress_callback = NULL;
    instance->progress_context = NULL;
    return instance;
}

void wiim_client_set_progress_callback(
    WiimClient* instance,
    WiimClientProgressCallback callback,
    void* context) {
    furi_check(instance);
    instance->progress_callback = callback;
    instance->progress_context = context;
}

void wiim_client_free(WiimClient* instance) {
    furi_check(instance);

    furi_string_free(instance->soap);
    furi_string_free(instance->headers);
    furi_string_free(instance->error);
    furi_string_free(instance->body);
    free(instance);
}

bool wiim_client_probe(WiimClient* instance, const char* host, WiimConfig* out) {
    furi_check(instance);
    furi_check(host);
    furi_check(out);

    memset(out, 0, sizeof(WiimConfig));
    strlcpy(out->host, host, sizeof(out->host));

    bool is_found = wiim_client_probe_scheme(instance, out, WiimSchemeHttps);
    if(!is_found) {
        FuriString* https_error = furi_string_alloc_set(instance->error);
        is_found = wiim_client_probe_scheme(instance, out, WiimSchemeHttp);
        if(!is_found) {
            furi_string_printf(
                instance->error,
                "HTTPS: %s; HTTP: %s",
                furi_string_get_cstr(https_error),
                furi_string_get_cstr(instance->error));
        }
        furi_string_free(https_error);
    }

    if(is_found) {
        wiim_client_probe_upnp(instance, out);
    }

    return is_found;
}

bool wiim_client_command(WiimClient* instance, const WiimConfig* config, const char* command) {
    furi_check(instance);
    furi_check(config);
    furi_check(command);

    LanHttpFingerprint fingerprint = config->fingerprint;
    bool success = false;

    if((config->scheme == WiimSchemeHttps) && !fingerprint.is_set) {
        furi_string_set_str(instance->error, "No pinned certificate; run wiim set again");
    } else {
        success =
            wiim_client_api_request(instance, config->host, config->scheme, &fingerprint, command);
    }

    return success;
}

bool wiim_client_preset(WiimClient* instance, const WiimConfig* config, uint32_t number) {
    furi_check(instance);
    furi_check(config);
    furi_check((number > 0) && (number <= WIIM_CLIENT_PRESET_NUMBER_MAX));

    char command[WIIM_CLIENT_COMMAND_SIZE];
    snprintf(command, sizeof(command), WIIM_CLIENT_COMMAND_PRESET, number);

    bool success = wiim_client_command(instance, config, command);
    if(success && (furi_string_cmp_str(instance->body, WIIM_CLIENT_REPLY_OK) != 0)) {
        furi_string_printf(
            instance->error, "Player answered \"%s\"", furi_string_get_cstr(instance->body));
        success = false;
    }

    return success;
}

static bool wiim_client_upnp_on_port(
    WiimClient* instance,
    const char* host,
    uint16_t port,
    const WiimClientUpnpServiceInfo* service) {
    char upnp_host[WIIM_CLIENT_UPNP_HOST_SIZE];
    snprintf(upnp_host, sizeof(upnp_host), WIIM_CLIENT_UPNP_HOST_FORMAT, host, port);

    const LanHttpRequest request = {
        .host = upnp_host,
        .security = LanHttpSecurityPlain,
        .method = "POST",
        .path = service->control_path,
        .headers = furi_string_get_cstr(instance->headers),
        .content_type = WIIM_CLIENT_SOAP_CONTENT_TYPE,
        .body = furi_string_get_cstr(instance->soap),
        .timeout_ms = instance->timeout_ms,
    };

    return wiim_client_run(instance, &request);
}

bool wiim_client_upnp(
    WiimClient* instance,
    WiimConfig* config,
    WiimUpnpService service,
    const char* action,
    const char* arguments) {
    furi_check(instance);
    furi_check(config);
    furi_check(service < WiimUpnpServiceMax);
    furi_check(action);
    furi_check(arguments);

    const WiimClientUpnpServiceInfo* info = &wiim_client_upnp_services[service];
    furi_string_printf(instance->headers, WIIM_CLIENT_SOAP_ACTION_FORMAT, info->type, action);
    furi_string_printf(
        instance->soap, WIIM_CLIENT_SOAP_FORMAT, action, info->type, arguments, action);

    const bool is_fallback_first = (config->upnp_port == WIIM_CONFIG_UPNP_PORT_FALLBACK);
    bool success = false;

    for(size_t i = 0; (i < COUNT_OF(wiim_client_upnp_ports)) && !success; ++i) {
        const size_t index = is_fallback_first ? (COUNT_OF(wiim_client_upnp_ports) - 1 - i) : i;
        const uint16_t port = wiim_client_upnp_ports[index];
        success = wiim_client_upnp_on_port(instance, config->host, port, info);
        if(success) {
            config->upnp_port = port;
        }
    }

    return success;
}

bool wiim_client_play(WiimClient* instance, WiimConfig* config) {
    return wiim_client_upnp(
        instance, config, WiimUpnpServiceAvTransport, "Play", WIIM_CLIENT_ARGS_PLAY);
}

bool wiim_client_pause(WiimClient* instance, WiimConfig* config) {
    return wiim_client_upnp(
        instance, config, WiimUpnpServiceAvTransport, "Pause", WIIM_CLIENT_ARGS_INSTANCE);
}

bool wiim_client_set_volume(WiimClient* instance, WiimConfig* config, uint32_t volume) {
    furi_check(volume <= WIIM_CLIENT_VOLUME_MAX);

    char arguments[WIIM_CLIENT_ARGS_SIZE];
    snprintf(arguments, sizeof(arguments), WIIM_CLIENT_ARGS_VOLUME, volume);
    return wiim_client_upnp(
        instance, config, WiimUpnpServiceRenderingControl, "SetVolume", arguments);
}

bool wiim_client_play_youtube_music(
    WiimClient* instance,
    WiimConfig* config,
    const char* resource,
    const char* name) {
    furi_check(instance);
    furi_check(config);
    furi_check(resource);
    furi_check(name);

    FuriString* queue = furi_string_alloc();
    FuriString* arguments = furi_string_alloc();
    bool success = wiim_queue_youtube_music(resource, name, queue);

    if(!success) {
        furi_string_set_str(instance->error, "Invalid YouTube Music resource or queue name");
    } else {
        furi_string_set_str(arguments, "<QueueContext>");
        wiim_queue_cat_escaped(arguments, furi_string_get_cstr(queue));
        furi_string_cat_str(arguments, "</QueueContext>");
        success = wiim_client_upnp(
            instance,
            config,
            WiimUpnpServicePlayQueue,
            "CreateQueue",
            furi_string_get_cstr(arguments));
    }

    if(success) {
        furi_string_set_str(arguments, "<QueueName>");
        wiim_queue_cat_escaped(arguments, name);
        furi_string_cat_printf(
            arguments, "</QueueName><Index>%u</Index>", WIIM_CLIENT_QUEUE_FIRST_INDEX);
        success = wiim_client_upnp(
            instance,
            config,
            WiimUpnpServicePlayQueue,
            "PlayQueueWithIndex",
            furi_string_get_cstr(arguments));
    }

    furi_string_free(arguments);
    furi_string_free(queue);
    return success;
}

bool wiim_client_get_presets(
    WiimClient* instance,
    WiimConfig* config,
    WiimPresetsCallback callback,
    void* context,
    uint32_t* out_max_number) {
    furi_check(callback);
    furi_check(out_max_number);

    *out_max_number = 0;
    bool success = wiim_client_upnp(
        instance, config, WiimUpnpServicePlayQueue, "GetKeyMapping", WIIM_CLIENT_ARGS_KEY_MAPPING);

    if(success) {
        success = wiim_presets_parse(
            furi_string_get_cstr(instance->body), callback, context, out_max_number);
        if(!success) {
            furi_string_set_str(instance->error, "No preset list in the answer");
        }
    }

    return success;
}

static bool
    wiim_client_get_element(const WiimClient* instance, const char* element, FuriString* out) {
    furi_string_reset(out);
    FuriString* open_tag = furi_string_alloc_printf("<%s>", element);
    FuriString* close_tag = furi_string_alloc_printf("</%s>", element);

    const size_t open = furi_string_search(instance->body, open_tag, 0);
    const size_t start = open + furi_string_size(open_tag);
    const size_t close = (open != FURI_STRING_FAILURE) ?
                             furi_string_search(instance->body, close_tag, start) :
                             FURI_STRING_FAILURE;
    const bool is_found = (close != FURI_STRING_FAILURE);

    if(is_found) {
        furi_string_set_n(out, instance->body, start, close - start);
    }

    furi_string_free(close_tag);
    furi_string_free(open_tag);
    return is_found;
}

static bool wiim_client_upnp_read(
    WiimClient* instance,
    WiimConfig* config,
    WiimUpnpService service,
    const char* action,
    const char* arguments,
    const char* element,
    FuriString* out) {
    furi_check(out);

    bool success = wiim_client_upnp(instance, config, service, action, arguments);
    if(success && !wiim_client_get_element(instance, element, out)) {
        furi_string_printf(instance->error, "No %s in the answer", element);
        success = false;
    }

    return success;
}

bool wiim_client_get_transport_state(WiimClient* instance, WiimConfig* config, FuriString* out) {
    return wiim_client_upnp_read(
        instance,
        config,
        WiimUpnpServiceAvTransport,
        "GetTransportInfo",
        WIIM_CLIENT_ARGS_INSTANCE,
        "CurrentTransportState",
        out);
}

bool wiim_client_get_volume(WiimClient* instance, WiimConfig* config, FuriString* out) {
    return wiim_client_upnp_read(
        instance,
        config,
        WiimUpnpServiceRenderingControl,
        "GetVolume",
        WIIM_CLIENT_ARGS_CHANNEL,
        "CurrentVolume",
        out);
}

const char* wiim_client_get_body(const WiimClient* instance) {
    furi_check(instance);
    return furi_string_get_cstr(instance->body);
}

const char* wiim_client_get_error(const WiimClient* instance) {
    furi_check(instance);
    return furi_string_get_cstr(instance->error);
}
