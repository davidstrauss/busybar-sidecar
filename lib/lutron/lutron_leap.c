#include "lutron_leap.h"

#include <mongoose.h>
#include <mongoose_dns.h>
#include <network/network.h>
#include <psa/crypto.h>

#include <stdlib.h>

#define TAG "LutronLeap"

#define LUTRON_LEAP_POLL_MS      (50)
#define LUTRON_LEAP_MESSAGE_MAX  (64U * 1024U)
#define LUTRON_LEAP_URL_FORMAT   "tcp://%s:%u"
#define LUTRON_LEAP_TAG_FORMAT   "bb-%lu"
#define LUTRON_LEAP_TAG_SIZE     (16)
#define LUTRON_LEAP_LINE_END     "\r\n"
#define LUTRON_LEAP_DECIMAL_BASE (10)

typedef struct {
    uint32_t flag;
    const char* name;
} LutronLeapVerifyFlagName;

struct LutronLeap {
    struct mg_mgr mgr;
    struct mg_connection* conn;
    const LutronLeapTls* tls;
    Network* network;

    bool is_open;
    bool is_ready;
    bool is_broken;
    uint32_t tag_counter;
    FuriString* error;

    LutronLeapShouldStopCallback should_stop_callback;
    void* should_stop_context;

    LutronLeapEventCallback event_callback;
    void* event_context;
};

typedef bool (*LutronLeapCondition)(const LutronLeap* instance);

static const LutronLeapVerifyFlagName lutron_leap_verify_flag_names[] = {
    {MBEDTLS_X509_BADCERT_EXPIRED, "expired"},
    {MBEDTLS_X509_BADCERT_FUTURE, "not yet valid"},
    {MBEDTLS_X509_BADCERT_NOT_TRUSTED, "not signed by a trusted CA"},
    {MBEDTLS_X509_BADCERT_KEY_USAGE, "bad key usage"},
    {MBEDTLS_X509_BADCERT_EXT_KEY_USAGE, "bad extended key usage"},
};

// The first problem of a call is the one worth reporting.
static void lutron_leap_set_error(LutronLeap* instance, const char* message) {
    if(furi_string_empty(instance->error)) {
        furi_string_set_str(instance->error, message);
        FURI_LOG_W(TAG, "%s", message);
    }
}

static void lutron_leap_describe_verify_flags(struct mg_connection* conn, FuriString* out) {
    const struct mg_tls* tls = conn->tls;
    if(tls == NULL) {
        return;
    }

    const uint32_t flags = mbedtls_ssl_get_verify_result(&tls->ssl);
    if((flags == 0) || (flags == UINT32_MAX)) {
        return;
    }

    furi_string_cat_printf(out, " (certificate 0x%08lx:", flags);
    for(size_t i = 0; i < COUNT_OF(lutron_leap_verify_flag_names); ++i) {
        if(flags & lutron_leap_verify_flag_names[i].flag) {
            furi_string_cat_printf(out, " %s;", lutron_leap_verify_flag_names[i].name);
        }
    }
    furi_string_cat_str(out, ")");
}

// Mongoose events

static void lutron_leap_on_connect(LutronLeap* instance, struct mg_connection* conn) {
    const struct mg_tls_opts opts = {
        .ca = mg_str(instance->tls->ca_pem),
        .cert = mg_str(instance->tls->cert_pem),
        .key = mg_str(instance->tls->key_pem),
    };
    mg_tls_init(conn, &opts);

    if(conn->tls == NULL) {
        lutron_leap_set_error(instance, "TLS setup failed (bad certificate or key?)");
        instance->is_broken = true;
        conn->is_closing = 1;
    }
}

static void lutron_leap_on_handshake(LutronLeap* instance, struct mg_connection* conn) {
    const struct mg_tls* tls = conn->tls;
    FURI_LOG_I(
        TAG,
        "TLS handshake done: %s, %s",
        mbedtls_ssl_get_version(&tls->ssl),
        mbedtls_ssl_get_ciphersuite(&tls->ssl));
    instance->is_ready = true;
}

static void lutron_leap_on_read(LutronLeap* instance, struct mg_connection* conn) {
    const struct mg_iobuf* recv = &conn->recv;
    if((recv->len > LUTRON_LEAP_MESSAGE_MAX) && (memchr(recv->buf, '\n', recv->len) == NULL)) {
        lutron_leap_set_error(instance, "Message too large");
        instance->is_broken = true;
        conn->is_closing = 1;
    }
}

static void lutron_leap_on_error(LutronLeap* instance, struct mg_connection* conn, void* ev_data) {
    FuriString* message = furi_string_alloc_set_str(ev_data ? (const char*)ev_data : "Error");
    lutron_leap_describe_verify_flags(conn, message);
    lutron_leap_set_error(instance, furi_string_get_cstr(message));
    furi_string_free(message);
    instance->is_broken = true;
}

static void lutron_leap_mg_handler(struct mg_connection* conn, int event, void* ev_data) {
    LutronLeap* instance = conn->fn_data;

    if(event == MG_EV_CONNECT) {
        lutron_leap_on_connect(instance, conn);
    } else if(event == MG_EV_TLS_HS) {
        lutron_leap_on_handshake(instance, conn);
    } else if(event == MG_EV_READ) {
        lutron_leap_on_read(instance, conn);
    } else if(event == MG_EV_ERROR) {
        lutron_leap_on_error(instance, conn, ev_data);
    } else if(event == MG_EV_CLOSE) {
        lutron_leap_set_error(instance, "Connection closed");
        instance->is_broken = true;
        instance->conn = NULL;
    }
}

// Waiting

static bool lutron_leap_is_ready(const LutronLeap* instance) {
    return instance->is_ready;
}

static bool lutron_leap_has_line(const LutronLeap* instance) {
    const struct mg_connection* conn = instance->conn;
    return (conn != NULL) && (conn->recv.len > 0) &&
           (memchr(conn->recv.buf, '\n', conn->recv.len) != NULL);
}

static bool lutron_leap_should_stop(const LutronLeap* instance) {
    return (instance->should_stop_callback != NULL) &&
           instance->should_stop_callback(instance->should_stop_context);
}

static uint32_t lutron_leap_elapsed_ms(uint32_t started_ticks) {
    return (furi_get_tick() - started_ticks) * 1000U / furi_kernel_get_tick_frequency();
}

static bool
    lutron_leap_wait(LutronLeap* instance, LutronLeapCondition is_done, uint32_t timeout_ms) {
    const uint32_t started_ticks = furi_get_tick();
    bool is_met = false;

    while(true) {
        if(is_done(instance)) {
            is_met = true;
            break;
        }
        if(instance->is_broken) {
            lutron_leap_set_error(instance, "Connection lost");
            break;
        }
        if(lutron_leap_should_stop(instance)) {
            lutron_leap_set_error(instance, "Stopped");
            break;
        }
        if(lutron_leap_elapsed_ms(started_ticks) >= timeout_ms) {
            lutron_leap_set_error(instance, "Timed out");
            break;
        }
        mg_mgr_poll(&instance->mgr, LUTRON_LEAP_POLL_MS);
    }

    return is_met;
}

static bool lutron_leap_is_blank(const char* text, size_t size) {
    bool is_blank = true;
    for(size_t i = 0; (i < size) && is_blank; ++i) {
        is_blank = (text[i] == ' ') || (text[i] == '\t') || (text[i] == '\r');
    }
    return is_blank;
}

// Public API

LutronLeap* lutron_leap_alloc(void) {
    LutronLeap* instance = malloc(sizeof(LutronLeap));
    memset(instance, 0, sizeof(LutronLeap));
    instance->error = furi_string_alloc();
    return instance;
}

void lutron_leap_free(LutronLeap* instance) {
    furi_check(instance);
    lutron_leap_close(instance);
    furi_string_free(instance->error);
    free(instance);
}

void lutron_leap_set_should_stop_callback(
    LutronLeap* instance,
    LutronLeapShouldStopCallback callback,
    void* context) {
    furi_check(instance);
    instance->should_stop_callback = callback;
    instance->should_stop_context = context;
}

void lutron_leap_set_event_callback(
    LutronLeap* instance,
    LutronLeapEventCallback callback,
    void* context) {
    furi_check(instance);
    instance->event_callback = callback;
    instance->event_context = context;
}

static void lutron_leap_dispatch_event(LutronLeap* instance, cJSON* message) {
    if(instance->event_callback != NULL) {
        instance->event_callback(message, instance->event_context);
    }
    cJSON_Delete(message);
}

bool lutron_leap_open(
    LutronLeap* instance,
    const char* host,
    uint16_t port,
    const LutronLeapTls* tls,
    uint32_t timeout_ms) {
    furi_check(instance);
    furi_check(host);
    furi_check(tls && tls->ca_pem && tls->cert_pem && tls->key_pem);
    furi_check(!instance->is_open);

    furi_string_reset(instance->error);
    instance->tls = tls;
    instance->is_ready = false;
    instance->is_broken = false;

    psa_crypto_init();

    instance->network = furi_record_open(RECORD_NETWORK);
    network_init_current_thread(instance->network);
    mg_mgr_init(&instance->mgr);
    mongoose_dns_init(&instance->mgr);
    instance->is_open = true;

    FuriString* url = furi_string_alloc_printf(LUTRON_LEAP_URL_FORMAT, host, port);
    instance->conn =
        mg_connect(&instance->mgr, furi_string_get_cstr(url), lutron_leap_mg_handler, instance);
    furi_string_free(url);

    bool is_up = false;
    if(instance->conn == NULL) {
        lutron_leap_set_error(instance, "Failed to connect");
    } else {
        is_up = lutron_leap_wait(instance, lutron_leap_is_ready, timeout_ms);
    }

    if(!is_up) {
        lutron_leap_close(instance);
    }

    return is_up;
}

void lutron_leap_close(LutronLeap* instance) {
    furi_check(instance);

    if(instance->is_open) {
        mongoose_dns_deinit(&instance->mgr);
        mg_mgr_free(&instance->mgr);
        network_deinit_current_thread(instance->network);
        furi_record_close(RECORD_NETWORK);

        instance->network = NULL;
        instance->conn = NULL;
        instance->tls = NULL;
        instance->is_open = false;
        instance->is_ready = false;
    }
}

bool lutron_leap_send(LutronLeap* instance, const cJSON* message) {
    furi_check(instance);
    furi_check(message);

    furi_string_reset(instance->error);
    char* text = cJSON_PrintUnformatted(message);
    bool is_sent = false;

    if(text == NULL) {
        lutron_leap_set_error(instance, "Out of memory");
    } else if((instance->conn == NULL) || !instance->is_ready || instance->is_broken) {
        lutron_leap_set_error(instance, "Not connected");
    } else {
        is_sent = mg_send(instance->conn, text, strlen(text)) &&
                  mg_send(instance->conn, LUTRON_LEAP_LINE_END, strlen(LUTRON_LEAP_LINE_END));
        if(!is_sent) {
            lutron_leap_set_error(instance, "Send failed");
        }
    }

    cJSON_free(text);
    return is_sent;
}

cJSON* lutron_leap_receive(LutronLeap* instance, uint32_t timeout_ms) {
    furi_check(instance);

    furi_string_reset(instance->error);
    const uint32_t started_ticks = furi_get_tick();
    cJSON* message = NULL;
    bool is_done = false;

    while(!is_done) {
        const uint32_t elapsed_ms = lutron_leap_elapsed_ms(started_ticks);
        const uint32_t remaining_ms = (elapsed_ms < timeout_ms) ? (timeout_ms - elapsed_ms) : 0;

        if(!lutron_leap_wait(instance, lutron_leap_has_line, remaining_ms)) {
            break;
        }

        struct mg_iobuf* recv = &instance->conn->recv;
        const char* text = (const char*)recv->buf;
        const size_t line_size = (size_t)((const char*)memchr(text, '\n', recv->len) - text);

        if(!lutron_leap_is_blank(text, line_size)) {
            message = cJSON_ParseWithLength(text, line_size);
            if(message == NULL) {
                lutron_leap_set_error(instance, "Received a line that is not JSON");
            }
            is_done = true;
        }

        mg_iobuf_del(recv, 0, line_size + 1);
    }

    return message;
}

static bool lutron_leap_send_request(
    LutronLeap* instance,
    const char* communique_type,
    const char* url,
    cJSON* body,
    char tag[LUTRON_LEAP_TAG_SIZE]) {
    furi_check(instance);
    furi_check(communique_type);
    furi_check(url);

    snprintf(tag, LUTRON_LEAP_TAG_SIZE, LUTRON_LEAP_TAG_FORMAT, ++instance->tag_counter);

    cJSON* message = cJSON_CreateObject();
    cJSON_AddStringToObject(message, "CommuniqueType", communique_type);
    cJSON* header = cJSON_AddObjectToObject(message, "Header");
    cJSON_AddStringToObject(header, "ClientTag", tag);
    cJSON_AddStringToObject(header, "Url", url);
    if(body != NULL) {
        cJSON_AddItemToObject(message, "Body", body);
    }

    const bool is_sent = lutron_leap_send(instance, message);
    cJSON_Delete(message);
    return is_sent;
}

bool lutron_leap_post(
    LutronLeap* instance,
    const char* communique_type,
    const char* url,
    cJSON* body) {
    char tag[LUTRON_LEAP_TAG_SIZE];
    return lutron_leap_send_request(instance, communique_type, url, body, tag);
}

bool lutron_leap_poll(LutronLeap* instance, uint32_t timeout_ms) {
    furi_check(instance);

    const uint32_t started_ticks = furi_get_tick();
    bool is_alive = (instance->conn != NULL) && !instance->is_broken;

    while(is_alive) {
        const uint32_t elapsed_ms = lutron_leap_elapsed_ms(started_ticks);
        if(elapsed_ms >= timeout_ms) {
            break;
        }

        cJSON* message = lutron_leap_receive(instance, timeout_ms - elapsed_ms);
        if(message != NULL) {
            lutron_leap_dispatch_event(instance, message);
        }
        is_alive = !instance->is_broken && !lutron_leap_should_stop(instance);
    }

    // A timeout with nothing received is not a failure.
    if(is_alive) {
        furi_string_reset(instance->error);
    }
    return is_alive;
}

bool lutron_leap_is_connected(const LutronLeap* instance) {
    furi_check(instance);
    return instance->is_ready && (instance->conn != NULL) && !instance->is_broken;
}

cJSON* lutron_leap_request(
    LutronLeap* instance,
    const char* communique_type,
    const char* url,
    cJSON* body,
    uint32_t timeout_ms) {
    char tag[LUTRON_LEAP_TAG_SIZE];
    const bool is_sent = lutron_leap_send_request(instance, communique_type, url, body, tag);

    const uint32_t started_ticks = furi_get_tick();
    cJSON* response = NULL;

    while(is_sent && (response == NULL)) {
        const uint32_t elapsed_ms = lutron_leap_elapsed_ms(started_ticks);
        const uint32_t remaining_ms = (elapsed_ms < timeout_ms) ? (timeout_ms - elapsed_ms) : 0;

        cJSON* received = lutron_leap_receive(instance, remaining_ms);
        if(received == NULL) {
            break;
        }

        const cJSON* received_header = cJSON_GetObjectItemCaseSensitive(received, "Header");
        const cJSON* received_tag = cJSON_GetObjectItemCaseSensitive(received_header, "ClientTag");
        if(cJSON_IsString(received_tag) && (strcmp(received_tag->valuestring, tag) == 0)) {
            response = received;
        } else {
            lutron_leap_dispatch_event(instance, received);
        }
    }

    return response;
}

int lutron_leap_get_status(const cJSON* response) {
    const cJSON* header = cJSON_GetObjectItemCaseSensitive(response, "Header");
    const cJSON* status = cJSON_GetObjectItemCaseSensitive(header, "StatusCode");
    return cJSON_IsString(status) ?
               (int)strtol(status->valuestring, NULL, LUTRON_LEAP_DECIMAL_BASE) :
               0;
}

const cJSON* lutron_leap_get_body_item(const cJSON* response, const char* name) {
    furi_check(name);
    const cJSON* body = cJSON_GetObjectItemCaseSensitive(response, "Body");
    return cJSON_GetObjectItemCaseSensitive(body, name);
}

uint32_t lutron_leap_get_href_id(const cJSON* object) {
    const cJSON* href = cJSON_GetObjectItemCaseSensitive(object, "href");
    uint32_t id = 0;

    if(cJSON_IsString(href)) {
        const char* slash = strrchr(href->valuestring, '/');
        if(slash != NULL) {
            id = (uint32_t)strtoul(slash + 1, NULL, LUTRON_LEAP_DECIMAL_BASE);
        }
    }

    return id;
}

const char* lutron_leap_get_error(const LutronLeap* instance) {
    furi_check(instance);
    return furi_string_get_cstr(instance->error);
}
