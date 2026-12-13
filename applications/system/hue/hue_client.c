#include "hue_client.h"
#include "hue_root_ca.h"

#include <mongoose.h>
#include <mongoose_dns.h>
#include <network/network.h>
#include <psa/crypto.h>

#include <fetch/fetch_chunked.h>

#define TAG "HueClient"

#define HUE_CLIENT_POLL_INTERVAL_MS   (100)
#define HUE_CLIENT_REQUEST_TIMEOUT_MS (15000UL)
#define HUE_CLIENT_RESPONSE_SIZE_MAX  (64UL * 1024UL)
#define HUE_CLIENT_URL_FORMAT         "https://%s"

#define HUE_CLIENT_HEADER_APP_KEY "hue-application-key"

typedef enum {
    HueClientModeBuffered,
    HueClientModeStream,
} HueClientMode;

typedef struct {
    uint32_t flag;
    const char* name;
} HueClientVerifyFlagName;

struct HueClient {
    struct mg_mgr mgr;
    const HueClientRequest* request;
    HueClientMode mode;
    HueClientStatus status;
    bool is_finished;
    bool is_response_complete;
    int http_status;

    FuriString* body;
    FuriString* error;

    HueClientStreamCallback stream_callback;
    void* stream_context;
    FetchChunked* chunked;

    HueClientShouldStopCallback should_stop_callback;
    void* should_stop_context;

    HueClientHeapStats heap_stats;
    FuriThreadId thread_id;
    bool is_thread_trace_owned;
};

static const HueClientVerifyFlagName hue_client_verify_flag_names[] = {
    {MBEDTLS_X509_BADCERT_EXPIRED, "expired"},
    {MBEDTLS_X509_BADCERT_FUTURE, "not yet valid"},
    {MBEDTLS_X509_BADCERT_CN_MISMATCH, "CN is not the bridge id"},
    {MBEDTLS_X509_BADCERT_NOT_TRUSTED, "not signed by a Hue root CA"},
    {MBEDTLS_X509_BADCERT_KEY_USAGE, "bad key usage"},
    {MBEDTLS_X509_BADCERT_EXT_KEY_USAGE, "bad extended key usage"},
};

static void hue_client_fail(HueClient* instance, HueClientStatus status, const char* message) {
    if(instance->status == HueClientStatusOk) {
        instance->status = status;
        furi_string_set_str(instance->error, message);
        FURI_LOG_W(TAG, "Request failed: %s", message);
    }
    instance->is_finished = true;
}

// Heap accounting

static void hue_client_heap_trace_begin(HueClient* instance) {
    HueClientHeapStats* stats = &instance->heap_stats;
    memset(stats, 0, sizeof(HueClientHeapStats));

    instance->thread_id = furi_thread_get_current_id();
    instance->is_thread_trace_owned =
        (memmgr_heap_get_thread_memory(instance->thread_id) == MEMMGR_HEAP_UNKNOWN);
    if(instance->is_thread_trace_owned) {
        memmgr_heap_enable_thread_trace(instance->thread_id);
    }

    stats->free_before = memmgr_get_free_heap();
    stats->free_min = stats->free_before;
}

static void hue_client_heap_trace_sample(HueClient* instance) {
    HueClientHeapStats* stats = &instance->heap_stats;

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

static void hue_client_heap_trace_end(HueClient* instance) {
    HueClientHeapStats* stats = &instance->heap_stats;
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

static bool hue_client_init_tls(HueClient* instance, struct mg_connection* conn) {
    psa_crypto_init();

    struct mg_tls_opts opts = {0};
    opts.ca = mg_str(hue_root_ca_pem);

    const char* bridge_id = instance->request->bridge_id;
    if(bridge_id != NULL) {
        opts.name = mg_str(bridge_id);
    }

    mg_tls_init(conn, &opts);

    return conn->tls != NULL;
}

static void hue_client_describe_verify_flags(struct mg_connection* conn, FuriString* out) {
    const struct mg_tls* tls = conn->tls;
    if(tls == NULL) {
        return;
    }

    const uint32_t flags = mbedtls_ssl_get_verify_result(&tls->ssl);
    if((flags == 0) || (flags == UINT32_MAX)) {
        return;
    }

    furi_string_cat_printf(out, " (certificate 0x%08lx:", flags);
    for(size_t i = 0; i < COUNT_OF(hue_client_verify_flag_names); ++i) {
        if(flags & hue_client_verify_flag_names[i].flag) {
            furi_string_cat_printf(out, " %s;", hue_client_verify_flag_names[i].name);
        }
    }
    furi_string_cat_str(out, ")");
}

// Request writing

static void hue_client_send_request(HueClient* instance, struct mg_connection* conn) {
    const HueClientRequest* request = instance->request;
    const bool is_stream = (instance->mode == HueClientModeStream);

    mg_printf(
        conn,
        "%s %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "Accept: %s\r\n"
        "Connection: %s\r\n",
        request->method,
        request->path,
        request->host,
        is_stream ? "text/event-stream" : "application/json",
        is_stream ? "keep-alive" : "close");

    if(request->app_key != NULL) {
        mg_printf(conn, HUE_CLIENT_HEADER_APP_KEY ": %s\r\n", request->app_key);
    }

    const size_t body_len = (request->body != NULL) ? strlen(request->body) : 0;
    if(body_len > 0) {
        mg_printf(
            conn,
            "Content-Type: application/json\r\n"
            "Content-Length: %zu\r\n\r\n",
            body_len);
        mg_send(conn, request->body, body_len);
    } else {
        mg_printf(conn, "\r\n");
    }
}

// Stream body handling

static void hue_client_on_stream_data(SizedBufferConst data, void* context) {
    HueClient* instance = context;
    furi_assert(instance);

    if(data.size > 0) {
        instance->stream_callback((const char*)data.buffer, data.size, instance->stream_context);
    }
}

static void hue_client_on_stream_error(void* context) {
    HueClient* instance = context;
    furi_assert(instance);
    hue_client_fail(instance, HueClientStatusErrorConnection, "Invalid chunked encoding");
}

static void hue_client_consume_stream(HueClient* instance, struct mg_connection* conn) {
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
        hue_client_on_stream_data(packet, instance);
    }

    mg_iobuf_del(recv, 0, recv->len);
}

static void hue_client_open_stream(
    HueClient* instance,
    struct mg_connection* conn,
    struct mg_http_message* msg) {
    instance->http_status = mg_http_status(msg);

    const struct mg_str* transfer_encoding = mg_http_get_header(msg, "Transfer-Encoding");
    if((transfer_encoding != NULL) &&
       (mg_strcasecmp(*transfer_encoding, mg_str("chunked")) == 0)) {
        instance->chunked =
            fetch_chunked_alloc(hue_client_on_stream_data, hue_client_on_stream_error, instance);
    }

    // Removing the head from the buffer makes Mongoose detach its HTTP parser,
    // so the endless body is passed through as raw reads.
    mg_iobuf_del(&conn->recv, 0, msg->head.len);
    conn->pfn = NULL;

    if(instance->http_status != 200) {
        hue_client_fail(instance, HueClientStatusErrorConnection, "Event stream refused");
        conn->is_draining = 1;
    } else {
        hue_client_consume_stream(instance, conn);
    }
}

// Mongoose event handlers

static void hue_client_on_connect(HueClient* instance, struct mg_connection* conn) {
    if(hue_client_init_tls(instance, conn)) {
        hue_client_send_request(instance, conn);
    } else {
        hue_client_fail(instance, HueClientStatusErrorConnection, "TLS setup failed");
        conn->is_draining = 1;
    }
}

static void hue_client_on_handshake(HueClient* instance, struct mg_connection* conn) {
    const struct mg_tls* tls = conn->tls;
    instance->heap_stats.free_after_handshake = memmgr_get_free_heap();
    FURI_LOG_I(
        TAG,
        "TLS handshake done: %s, %s",
        mbedtls_ssl_get_version(&tls->ssl),
        mbedtls_ssl_get_ciphersuite(&tls->ssl));
}

static void hue_client_on_http_headers(
    HueClient* instance,
    struct mg_connection* conn,
    struct mg_http_message* msg) {
    if(instance->mode == HueClientModeStream) {
        hue_client_open_stream(instance, conn, msg);
    }
}

static void hue_client_on_http_message(
    HueClient* instance,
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

static void hue_client_on_read(HueClient* instance, struct mg_connection* conn) {
    if(instance->mode == HueClientModeStream) {
        if(conn->pfn == NULL) {
            hue_client_consume_stream(instance, conn);
        }
    } else if(conn->recv.len > HUE_CLIENT_RESPONSE_SIZE_MAX) {
        hue_client_fail(instance, HueClientStatusErrorTooLarge, "Response too large");
        conn->is_draining = 1;
    }
}

static void hue_client_on_error(HueClient* instance, struct mg_connection* conn, void* ev_data) {
    FuriString* message = furi_string_alloc_set_str(ev_data ? (const char*)ev_data : "Error");
    hue_client_describe_verify_flags(conn, message);
    hue_client_fail(instance, HueClientStatusErrorConnection, furi_string_get_cstr(message));
    furi_string_free(message);
}

static void hue_client_on_close(HueClient* instance) {
    if(!instance->is_response_complete && (instance->mode == HueClientModeBuffered)) {
        hue_client_fail(instance, HueClientStatusErrorConnection, "Connection closed");
    }
    instance->is_finished = true;
}

static void hue_client_mg_handler(struct mg_connection* conn, int event, void* ev_data) {
    HueClient* instance = conn->fn_data;

    if(event == MG_EV_CONNECT) {
        hue_client_on_connect(instance, conn);
    } else if(event == MG_EV_TLS_HS) {
        hue_client_on_handshake(instance, conn);
    } else if(event == MG_EV_HTTP_HDRS) {
        hue_client_on_http_headers(instance, conn, ev_data);
    } else if(event == MG_EV_HTTP_MSG) {
        hue_client_on_http_message(instance, conn, ev_data);
    } else if(event == MG_EV_READ) {
        hue_client_on_read(instance, conn);
    } else if(event == MG_EV_ERROR) {
        hue_client_on_error(instance, conn, ev_data);
    } else if(event == MG_EV_CLOSE) {
        hue_client_on_close(instance);
    }
}

// Session loop

static bool hue_client_should_stop(const HueClient* instance) {
    return (instance->should_stop_callback != NULL) &&
           instance->should_stop_callback(instance->should_stop_context);
}

static void hue_client_on_timeout(HueClient* instance) {
    if(instance->mode == HueClientModeStream) {
        instance->is_response_complete = true;
        instance->is_finished = true;
    } else {
        hue_client_fail(instance, HueClientStatusErrorTimeout, "Timed out");
    }
}

// The connection is not closed here: mg_mgr_free() closes it and frees the TLS context.
static void hue_client_poll(HueClient* instance, uint32_t timeout_ms) {
    const uint32_t started_ticks = furi_get_tick();
    const uint32_t timeout_ticks = furi_ms_to_ticks(timeout_ms);

    while(!instance->is_finished) {
        if(hue_client_should_stop(instance)) {
            hue_client_fail(instance, HueClientStatusAborted, "Stopped");
        } else if((furi_get_tick() - started_ticks) >= timeout_ticks) {
            hue_client_on_timeout(instance);
        } else {
            mg_mgr_poll(&instance->mgr, HUE_CLIENT_POLL_INTERVAL_MS);
            hue_client_heap_trace_sample(instance);
        }
    }
}

static HueClientStatus hue_client_run(HueClient* instance, uint32_t timeout_ms) {
    const HueClientRequest* request = instance->request;
    furi_check(request->host);
    furi_check(request->method);
    furi_check(request->path);

    instance->status = HueClientStatusOk;
    instance->is_finished = false;
    instance->is_response_complete = false;
    instance->http_status = 0;
    furi_string_reset(instance->error);

    hue_client_heap_trace_begin(instance);

    Network* network = furi_record_open(RECORD_NETWORK);
    network_init_current_thread(network);

    mg_mgr_init(&instance->mgr);
    mongoose_dns_init(&instance->mgr);

    FuriString* url = furi_string_alloc_printf(HUE_CLIENT_URL_FORMAT, request->host);
    struct mg_connection* conn = mg_http_connect(
        &instance->mgr, furi_string_get_cstr(url), hue_client_mg_handler, instance);
    furi_string_free(url);

    if(conn != NULL) {
        hue_client_poll(instance, timeout_ms);
    } else {
        hue_client_fail(instance, HueClientStatusErrorConnection, "Failed to connect");
    }

    mongoose_dns_deinit(&instance->mgr);
    mg_mgr_free(&instance->mgr);

    network_deinit_current_thread(network);
    furi_record_close(RECORD_NETWORK);

    if(instance->chunked != NULL) {
        fetch_chunked_free(instance->chunked);
        instance->chunked = NULL;
    }

    hue_client_heap_trace_end(instance);

    return instance->status;
}

// Public API

HueClient* hue_client_alloc(void) {
    HueClient* instance = malloc(sizeof(HueClient));
    instance->error = furi_string_alloc();
    return instance;
}

void hue_client_free(HueClient* instance) {
    furi_check(instance);
    furi_string_free(instance->error);
    free(instance);
}

void hue_client_set_should_stop_callback(
    HueClient* instance,
    HueClientShouldStopCallback callback,
    void* context) {
    furi_check(instance);
    instance->should_stop_callback = callback;
    instance->should_stop_context = context;
}

HueClientStatus hue_client_request(
    HueClient* instance,
    const HueClientRequest* request,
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
    instance->mode = HueClientModeBuffered;
    instance->body = out_body;

    const HueClientStatus status = hue_client_run(instance, HUE_CLIENT_REQUEST_TIMEOUT_MS);

    *out_http_status = instance->http_status;
    furi_string_set(out_error, instance->error);

    instance->body = NULL;
    instance->request = NULL;

    return status;
}

HueClientStatus hue_client_stream(
    HueClient* instance,
    const HueClientRequest* request,
    uint32_t duration_ms,
    HueClientStreamCallback callback,
    void* context,
    int* out_http_status,
    FuriString* out_error) {
    furi_check(instance);
    furi_check(request);
    furi_check(callback);
    furi_check(out_http_status);
    furi_check(out_error);

    instance->request = request;
    instance->mode = HueClientModeStream;
    instance->stream_callback = callback;
    instance->stream_context = context;

    HueClientStatus status = hue_client_run(instance, duration_ms);

    if((status == HueClientStatusOk) && !instance->is_response_complete) {
        status = HueClientStatusErrorConnection;
        furi_string_set_str(instance->error, "Stream closed by the bridge");
    }

    *out_http_status = instance->http_status;
    furi_string_set(out_error, instance->error);

    instance->stream_callback = NULL;
    instance->stream_context = NULL;
    instance->request = NULL;

    return status;
}

const HueClientHeapStats* hue_client_get_heap_stats(const HueClient* instance) {
    furi_check(instance);
    return &instance->heap_stats;
}
