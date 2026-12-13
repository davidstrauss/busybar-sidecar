#include "lan_http.h"

#include <mongoose.h>
#include <mongoose_dns.h>
#include <network/network.h>
#include <psa/crypto.h>
#include <mbedtls/sha256.h>

#include <fetch/fetch_chunked.h>

#include <ctype.h>

#define TAG "LanHttp"

#define LAN_HTTP_POLL_INTERVAL_MS  (100)
#define LAN_HTTP_URL_FORMAT        "%s://%s"
#define LAN_HTTP_SCHEME_PLAIN      "http"
#define LAN_HTTP_SCHEME_TLS        "https"
#define LAN_HTTP_ACCEPT_DEFAULT    "*/*"
#define LAN_HTTP_ACCEPT_STREAM     "text/event-stream"
#define LAN_HTTP_CONTENT_TYPE_DEF  "application/json"
#define LAN_HTTP_STATUS_OK         (200)
#define LAN_HTTP_SHA256_IS_224     (0)
#define LAN_HTTP_HEX_BASE          (16)
#define LAN_HTTP_HEX_LETTER_OFFSET (10)
#define LAN_HTTP_DECIMAL_BASE      (10)

#define LAN_HTTP_IPV4_OCTET_COUNT      (4)
#define LAN_HTTP_IPV4_OCTET_DIGITS_MAX (3)
#define LAN_HTTP_IPV4_OCTET_MAX        (255)

typedef enum {
    LanHttpModeBuffered,
    LanHttpModeStream,
} LanHttpMode;

typedef struct {
    uint32_t flag;
    const char* name;
} LanHttpVerifyFlagName;

struct LanHttp {
    struct mg_mgr mgr;
    const LanHttpRequest* request;
    LanHttpMode mode;
    LanHttpStatus status;
    bool is_finished;
    bool is_response_complete;
    int http_status;
    size_t response_size_max;

    FuriString* body;
    FuriString* error;

    LanHttpStreamCallback stream_callback;
    void* stream_context;
    FetchChunked* chunked;

    LanHttpShouldStopCallback should_stop_callback;
    void* should_stop_context;

    LanHttpHeapStats heap_stats;
    FuriThreadId thread_id;
    bool is_thread_trace_owned;
};

static const LanHttpVerifyFlagName lan_http_verify_flag_names[] = {
    {MBEDTLS_X509_BADCERT_EXPIRED, "expired"},
    {MBEDTLS_X509_BADCERT_FUTURE, "not yet valid"},
    {MBEDTLS_X509_BADCERT_CN_MISMATCH, "CN mismatch"},
    {MBEDTLS_X509_BADCERT_NOT_TRUSTED, "not signed by a trusted CA"},
    {MBEDTLS_X509_BADCERT_KEY_USAGE, "bad key usage"},
    {MBEDTLS_X509_BADCERT_EXT_KEY_USAGE, "bad extended key usage"},
};

static void lan_http_fail(LanHttp* instance, LanHttpStatus status, const char* message) {
    if(instance->status == LanHttpStatusOk) {
        instance->status = status;
        furi_string_set_str(instance->error, message);
        FURI_LOG_W(TAG, "Request failed: %s", message);
    }
    instance->is_finished = true;
}

static bool lan_http_is_tls(const LanHttp* instance) {
    return instance->request->security != LanHttpSecurityPlain;
}

// Heap accounting

static void lan_http_heap_trace_begin(LanHttp* instance) {
    LanHttpHeapStats* stats = &instance->heap_stats;
    memset(stats, 0, sizeof(LanHttpHeapStats));

    instance->thread_id = furi_thread_get_current_id();
    instance->is_thread_trace_owned =
        (memmgr_heap_get_thread_memory(instance->thread_id) == MEMMGR_HEAP_UNKNOWN);
    if(instance->is_thread_trace_owned) {
        memmgr_heap_enable_thread_trace(instance->thread_id);
    }

    stats->free_before = memmgr_get_free_heap();
    stats->free_min = stats->free_before;
}

static void lan_http_heap_trace_sample(LanHttp* instance) {
    LanHttpHeapStats* stats = &instance->heap_stats;

    const size_t free_heap = memmgr_get_free_heap();
    if(free_heap < stats->free_min) {
        stats->free_min = free_heap;
    }

    const size_t thread_memory = memmgr_heap_get_thread_memory(instance->thread_id);
    if(thread_memory != MEMMGR_HEAP_UNKNOWN) {
        stats->has_thread_peak = true;
        if(thread_memory > stats->thread_peak) {
            stats->thread_peak = thread_memory;
        }
    }
}

static void lan_http_heap_trace_end(LanHttp* instance) {
    LanHttpHeapStats* stats = &instance->heap_stats;
    stats->free_after = memmgr_get_free_heap();

    if(instance->is_thread_trace_owned) {
        memmgr_heap_disable_thread_trace(instance->thread_id);
        instance->is_thread_trace_owned = false;
    }

    FURI_LOG_I(
        TAG,
        "Heap: before %zu, after handshake %zu, min %zu, after %zu, thread peak %zu",
        stats->free_before,
        stats->free_after_handshake,
        stats->free_min,
        stats->free_after,
        stats->thread_peak);
}

// TLS

static bool lan_http_init_tls(LanHttp* instance, struct mg_connection* conn) {
    const LanHttpRequest* request = instance->request;
    psa_crypto_init();

    struct mg_tls_opts opts = {0};
    if(request->security == LanHttpSecurityPinnedCa) {
        opts.ca = mg_str(request->ca_pem);
        if(request->expected_cn != NULL) {
            opts.name = mg_str(request->expected_cn);
        }
    }

    mg_tls_init(conn, &opts);

    return conn->tls != NULL;
}

static void lan_http_describe_verify_flags(struct mg_connection* conn, FuriString* out) {
    const struct mg_tls* tls = conn->tls;
    if(tls == NULL) {
        return;
    }

    const uint32_t flags = mbedtls_ssl_get_verify_result(&tls->ssl);
    if((flags == 0) || (flags == UINT32_MAX)) {
        return;
    }

    furi_string_cat_printf(out, " (certificate 0x%08lx:", flags);
    for(size_t i = 0; i < COUNT_OF(lan_http_verify_flag_names); ++i) {
        if(flags & lan_http_verify_flag_names[i].flag) {
            furi_string_cat_printf(out, " %s;", lan_http_verify_flag_names[i].name);
        }
    }
    furi_string_cat_str(out, ")");
}

static bool lan_http_check_fingerprint(LanHttp* instance, struct mg_connection* conn) {
    bool is_trusted = false;
    const struct mg_tls* tls = conn->tls;
    LanHttpFingerprint* pin = instance->request->fingerprint;

    do {
        const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&tls->ssl);
        if((peer == NULL) || (peer->raw.p == NULL)) {
            lan_http_fail(instance, LanHttpStatusErrorConnection, "No server certificate");
            break;
        }

        uint8_t digest[LAN_HTTP_FINGERPRINT_SIZE];
        if(mbedtls_sha256(peer->raw.p, peer->raw.len, digest, LAN_HTTP_SHA256_IS_224) != 0) {
            lan_http_fail(instance, LanHttpStatusErrorConnection, "Hashing failed");
            break;
        }

        if(!pin->is_set) {
            memcpy(pin->sha256, digest, sizeof(digest));
            pin->is_set = true;
            FURI_LOG_I(TAG, "Recorded server certificate fingerprint on first use");
        } else if(memcmp(pin->sha256, digest, sizeof(digest)) != 0) {
            lan_http_fail(
                instance,
                LanHttpStatusErrorPinMismatch,
                "Server certificate does not match the pinned fingerprint");
            break;
        }

        is_trusted = true;
    } while(false);

    return is_trusted;
}

// Request writing

static void lan_http_send_request(LanHttp* instance, struct mg_connection* conn) {
    const LanHttpRequest* request = instance->request;
    const bool is_stream = (instance->mode == LanHttpModeStream);
    const char* accept = (request->accept != NULL) ? request->accept : LAN_HTTP_ACCEPT_DEFAULT;

    mg_printf(
        conn,
        "%s %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "Accept: %s\r\n"
        "Connection: %s\r\n",
        request->method,
        request->path,
        request->host,
        is_stream ? LAN_HTTP_ACCEPT_STREAM : accept,
        is_stream ? "keep-alive" : "close");

    if(request->headers != NULL) {
        mg_printf(conn, "%s", request->headers);
    }

    const size_t body_len = (request->body != NULL) ? strlen(request->body) : 0;
    if(body_len > 0) {
        mg_printf(
            conn,
            "Content-Type: %s\r\n"
            "Content-Length: %zu\r\n\r\n",
            (request->content_type != NULL) ? request->content_type : LAN_HTTP_CONTENT_TYPE_DEF,
            body_len);
        mg_send(conn, request->body, body_len);
    } else {
        mg_printf(conn, "\r\n");
    }
}

// Stream body handling

static void lan_http_on_stream_data(SizedBufferConst data, void* context) {
    LanHttp* instance = context;
    furi_assert(instance);

    if(data.size > 0) {
        instance->stream_callback((const char*)data.buffer, data.size, instance->stream_context);
    }
}

static void lan_http_on_stream_error(void* context) {
    LanHttp* instance = context;
    furi_assert(instance);
    lan_http_fail(instance, LanHttpStatusErrorConnection, "Invalid chunked encoding");
}

static void lan_http_consume_stream(LanHttp* instance, struct mg_connection* conn) {
    struct mg_iobuf* recv = &conn->recv;
    if(recv->len == 0) {
        return;
    }

    const SizedBufferConst packet = {.buffer = recv->buf, .size = recv->len};

    if(instance->chunked != NULL) {
        if(fetch_chunked_process(instance->chunked, packet)) {
            instance->is_finished = true;
        }
    } else {
        lan_http_on_stream_data(packet, instance);
    }

    mg_iobuf_del(recv, 0, recv->len);
}

static void lan_http_open_stream(
    LanHttp* instance,
    struct mg_connection* conn,
    struct mg_http_message* msg) {
    instance->http_status = mg_http_status(msg);

    const struct mg_str* transfer_encoding = mg_http_get_header(msg, "Transfer-Encoding");
    if((transfer_encoding != NULL) &&
       (mg_strcasecmp(*transfer_encoding, mg_str("chunked")) == 0)) {
        instance->chunked =
            fetch_chunked_alloc(lan_http_on_stream_data, lan_http_on_stream_error, instance);
    }

    // Removing the head from the buffer makes Mongoose detach its HTTP parser,
    // so the endless body is passed through as raw reads.
    mg_iobuf_del(&conn->recv, 0, msg->head.len);
    conn->pfn = NULL;

    if(instance->http_status != LAN_HTTP_STATUS_OK) {
        lan_http_fail(instance, LanHttpStatusErrorConnection, "Stream refused");
        conn->is_draining = 1;
    } else {
        lan_http_consume_stream(instance, conn);
    }
}

// Mongoose event handlers

static void lan_http_on_connect(LanHttp* instance, struct mg_connection* conn) {
    if(!lan_http_is_tls(instance)) {
        lan_http_send_request(instance, conn);
    } else if(!lan_http_init_tls(instance, conn)) {
        lan_http_fail(instance, LanHttpStatusErrorConnection, "TLS setup failed");
        conn->is_draining = 1;
    }
}

// The request is written only now, so that nothing is sent to a server whose
// certificate fails the TOFU check.
static void lan_http_on_handshake(LanHttp* instance, struct mg_connection* conn) {
    const struct mg_tls* tls = conn->tls;
    instance->heap_stats.free_after_handshake = memmgr_get_free_heap();
    FURI_LOG_I(
        TAG,
        "TLS handshake done: %s, %s",
        mbedtls_ssl_get_version(&tls->ssl),
        mbedtls_ssl_get_ciphersuite(&tls->ssl));

    const bool is_trusted = (instance->request->security != LanHttpSecurityTofu) ||
                            lan_http_check_fingerprint(instance, conn);

    if(is_trusted) {
        lan_http_send_request(instance, conn);
    } else {
        conn->is_closing = 1;
    }
}

static void lan_http_on_http_headers(
    LanHttp* instance,
    struct mg_connection* conn,
    struct mg_http_message* msg) {
    if(instance->mode == LanHttpModeStream) {
        lan_http_open_stream(instance, conn, msg);
    }
}

static void lan_http_on_http_message(
    LanHttp* instance,
    struct mg_connection* conn,
    const struct mg_http_message* msg) {
    // mg_mgr_free() makes Mongoose deliver whatever is buffered as a message
    // after a failure; that partial body is not wanted.
    if(instance->is_finished) {
        return;
    }

    instance->http_status = mg_http_status((struct mg_http_message*)msg);
    furi_string_set_strn(instance->body, msg->body.buf, msg->body.len);
    instance->is_response_complete = true;
    instance->is_finished = true;
    conn->is_draining = 1;
}

static void lan_http_on_read(LanHttp* instance, struct mg_connection* conn) {
    if(instance->mode == LanHttpModeStream) {
        if(conn->pfn == NULL) {
            lan_http_consume_stream(instance, conn);
        }
    } else if(conn->recv.len > instance->response_size_max) {
        lan_http_fail(instance, LanHttpStatusErrorTooLarge, "Response too large");
        conn->is_draining = 1;
    }
}

static void lan_http_on_error(LanHttp* instance, struct mg_connection* conn, void* ev_data) {
    FuriString* message = furi_string_alloc_set_str(ev_data ? (const char*)ev_data : "Error");
    lan_http_describe_verify_flags(conn, message);
    lan_http_fail(instance, LanHttpStatusErrorConnection, furi_string_get_cstr(message));
    furi_string_free(message);
}

static void lan_http_on_close(LanHttp* instance) {
    if(!instance->is_response_complete && (instance->mode == LanHttpModeBuffered)) {
        lan_http_fail(instance, LanHttpStatusErrorConnection, "Connection closed");
    }
    instance->is_finished = true;
}

static void lan_http_mg_handler(struct mg_connection* conn, int event, void* ev_data) {
    LanHttp* instance = conn->fn_data;

    if(event == MG_EV_CONNECT) {
        lan_http_on_connect(instance, conn);
    } else if(event == MG_EV_TLS_HS) {
        lan_http_on_handshake(instance, conn);
    } else if(event == MG_EV_HTTP_HDRS) {
        lan_http_on_http_headers(instance, conn, ev_data);
    } else if(event == MG_EV_HTTP_MSG) {
        lan_http_on_http_message(instance, conn, ev_data);
    } else if(event == MG_EV_READ) {
        lan_http_on_read(instance, conn);
    } else if(event == MG_EV_ERROR) {
        lan_http_on_error(instance, conn, ev_data);
    } else if(event == MG_EV_CLOSE) {
        lan_http_on_close(instance);
    }
}

// Session loop

static bool lan_http_should_stop(const LanHttp* instance) {
    return (instance->should_stop_callback != NULL) &&
           instance->should_stop_callback(instance->should_stop_context);
}

static void lan_http_on_timeout(LanHttp* instance) {
    if((instance->mode == LanHttpModeStream) && (instance->status == LanHttpStatusOk) &&
       (instance->http_status == LAN_HTTP_STATUS_OK)) {
        instance->is_response_complete = true;
        instance->is_finished = true;
    } else {
        lan_http_fail(instance, LanHttpStatusErrorTimeout, "Timed out");
    }
}

// The connection is not closed here: mg_mgr_free() closes it and frees the TLS context.
static void lan_http_poll(LanHttp* instance, uint32_t timeout_ms) {
    const uint32_t started_ticks = furi_get_tick();
    const uint32_t timeout_ticks = furi_ms_to_ticks(timeout_ms);

    while(!instance->is_finished) {
        if(lan_http_should_stop(instance)) {
            lan_http_fail(instance, LanHttpStatusAborted, "Stopped");
        } else if((furi_get_tick() - started_ticks) >= timeout_ticks) {
            lan_http_on_timeout(instance);
        } else {
            mg_mgr_poll(&instance->mgr, LAN_HTTP_POLL_INTERVAL_MS);
            lan_http_heap_trace_sample(instance);
        }
    }
}

static void lan_http_check_request(const LanHttpRequest* request) {
    furi_check(request->host);
    furi_check(request->method);
    furi_check(request->path);
    furi_check(request->security < LanHttpSecurityMax);
    furi_check((request->security != LanHttpSecurityPinnedCa) || (request->ca_pem != NULL));
    furi_check((request->security != LanHttpSecurityTofu) || (request->fingerprint != NULL));
}

static LanHttpStatus lan_http_run(LanHttp* instance, uint32_t timeout_ms) {
    const LanHttpRequest* request = instance->request;
    lan_http_check_request(request);

    instance->status = LanHttpStatusOk;
    instance->is_finished = false;
    instance->is_response_complete = false;
    instance->http_status = 0;
    instance->response_size_max = (request->response_size_max > 0) ?
                                      request->response_size_max :
                                      LAN_HTTP_RESPONSE_SIZE_DEFAULT_MAX;
    furi_string_reset(instance->error);

    lan_http_heap_trace_begin(instance);

    Network* network = furi_record_open(RECORD_NETWORK);
    network_init_current_thread(network);

    mg_mgr_init(&instance->mgr);
    mongoose_dns_init(&instance->mgr);

    FuriString* url = furi_string_alloc_printf(
        LAN_HTTP_URL_FORMAT,
        lan_http_is_tls(instance) ? LAN_HTTP_SCHEME_TLS : LAN_HTTP_SCHEME_PLAIN,
        request->host);
    struct mg_connection* conn =
        mg_http_connect(&instance->mgr, furi_string_get_cstr(url), lan_http_mg_handler, instance);
    furi_string_free(url);

    if(conn != NULL) {
        lan_http_poll(instance, timeout_ms);
    } else {
        lan_http_fail(instance, LanHttpStatusErrorConnection, "Failed to connect");
    }

    mongoose_dns_deinit(&instance->mgr);
    mg_mgr_free(&instance->mgr);

    network_deinit_current_thread(network);
    furi_record_close(RECORD_NETWORK);

    if(instance->chunked != NULL) {
        fetch_chunked_free(instance->chunked);
        instance->chunked = NULL;
    }

    lan_http_heap_trace_end(instance);

    return instance->status;
}

// Public API

LanHttp* lan_http_alloc(void) {
    LanHttp* instance = malloc(sizeof(LanHttp));
    instance->error = furi_string_alloc();
    return instance;
}

void lan_http_free(LanHttp* instance) {
    furi_check(instance);
    furi_string_free(instance->error);
    free(instance);
}

void lan_http_set_should_stop_callback(
    LanHttp* instance,
    LanHttpShouldStopCallback callback,
    void* context) {
    furi_check(instance);
    instance->should_stop_callback = callback;
    instance->should_stop_context = context;
}

LanHttpStatus lan_http_request(
    LanHttp* instance,
    const LanHttpRequest* request,
    int* out_http_status,
    FuriString* out_body,
    FuriString* out_error) {
    furi_check(instance);
    furi_check(request);
    furi_check(out_http_status);
    furi_check(out_body);
    furi_check(out_error);

    furi_string_reset(out_body);

    instance->request = request;
    instance->mode = LanHttpModeBuffered;
    instance->body = out_body;

    const uint32_t timeout_ms = (request->timeout_ms > 0) ? request->timeout_ms :
                                                            LAN_HTTP_TIMEOUT_DEFAULT_MS;
    const LanHttpStatus status = lan_http_run(instance, timeout_ms);

    *out_http_status = instance->http_status;
    furi_string_set(out_error, instance->error);

    instance->body = NULL;
    instance->request = NULL;

    return status;
}

LanHttpStatus lan_http_stream(
    LanHttp* instance,
    const LanHttpRequest* request,
    uint32_t duration_ms,
    LanHttpStreamCallback callback,
    void* context,
    int* out_http_status,
    FuriString* out_error) {
    furi_check(instance);
    furi_check(request);
    furi_check(callback);
    furi_check(out_http_status);
    furi_check(out_error);

    instance->request = request;
    instance->mode = LanHttpModeStream;
    instance->stream_callback = callback;
    instance->stream_context = context;

    LanHttpStatus status = lan_http_run(instance, duration_ms);

    if((status == LanHttpStatusOk) && !instance->is_response_complete) {
        status = LanHttpStatusErrorConnection;
        furi_string_set_str(instance->error, "Stream closed by the server");
    }

    *out_http_status = instance->http_status;
    furi_string_set(out_error, instance->error);

    instance->stream_callback = NULL;
    instance->stream_context = NULL;
    instance->request = NULL;

    return status;
}

const LanHttpHeapStats* lan_http_get_heap_stats(const LanHttp* instance) {
    furi_check(instance);
    return &instance->heap_stats;
}

void lan_http_fingerprint_to_hex(const LanHttpFingerprint* fingerprint, FuriString* out) {
    furi_check(fingerprint);
    furi_check(out);

    furi_string_reset(out);
    for(size_t i = 0; i < LAN_HTTP_FINGERPRINT_SIZE; ++i) {
        furi_string_cat_printf(out, "%02x", fingerprint->sha256[i]);
    }
}

static uint8_t lan_http_hex_digit_value(char c) {
    const char lower = (char)tolower((unsigned char)c);
    return (lower <= '9') ? (uint8_t)(lower - '0') :
                            (uint8_t)(lower - 'a' + LAN_HTTP_HEX_LETTER_OFFSET);
}

bool lan_http_fingerprint_from_hex(const char* hex, LanHttpFingerprint* out) {
    furi_check(hex);
    furi_check(out);

    const size_t hex_len = LAN_HTTP_FINGERPRINT_SIZE * 2;
    bool is_valid = (strlen(hex) == hex_len);

    for(size_t i = 0; is_valid && (i < hex_len); ++i) {
        is_valid = isxdigit((unsigned char)hex[i]);
    }

    if(is_valid) {
        for(size_t i = 0; i < LAN_HTTP_FINGERPRINT_SIZE; ++i) {
            out->sha256[i] = (uint8_t)(lan_http_hex_digit_value(hex[2 * i]) * LAN_HTTP_HEX_BASE +
                                       lan_http_hex_digit_value(hex[2 * i + 1]));
        }
        out->is_set = true;
    }

    return is_valid;
}

bool lan_http_is_valid_ipv4(const char* host) {
    furi_check(host);

    bool is_valid = (strlen(host) < LAN_HTTP_IPV4_SIZE);
    const char* cursor = host;

    for(size_t octet = 0; is_valid && (octet < LAN_HTTP_IPV4_OCTET_COUNT); ++octet) {
        uint32_t value = 0;
        size_t digits = 0;

        while(isdigit((unsigned char)*cursor) && (digits < LAN_HTTP_IPV4_OCTET_DIGITS_MAX)) {
            value = value * LAN_HTTP_DECIMAL_BASE + (uint32_t)(*cursor - '0');
            ++digits;
            ++cursor;
        }

        const char expected_separator = (octet + 1 < LAN_HTTP_IPV4_OCTET_COUNT) ? '.' : '\0';
        is_valid = (digits > 0) && (value <= LAN_HTTP_IPV4_OCTET_MAX) &&
                   (*cursor == expected_separator);
        ++cursor;
    }

    return is_valid;
}
