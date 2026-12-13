/**
 * @file hue_client.h
 * @brief Minimal HTTPS client for a Philips Hue bridge on the local network.
 *
 * Talks HTTP/1.1 over TLS (mbedTLS through Mongoose) to a bridge given by its
 * IPv4 address. The server certificate must chain to the Signify Hue roots
 * (see hue_root_ca.h); no public CA is trusted. When a bridge id is given, the
 * certificate CN must also equal it, which is the validation Signify
 * recommends, since the certificate does not name the IP address.
 *
 * Every call is blocking and runs the network loop in the calling thread,
 * which needs at least 10 KiB of free stack for the TLS handshake. One TLS
 * session at a time per instance; the session is closed when the call returns.
 *
 * The instance also records heap figures for the last session, for sizing.
 */
#pragma once

#include <furi.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Opaque client instance. */
typedef struct HueClient HueClient;

/** Result of a request. */
typedef enum {
    HueClientStatusOk, /**< A complete HTTP response was received (any HTTP status). */
    HueClientStatusErrorConnection, /**< TCP/TLS failure or the bridge closed early. */
    HueClientStatusErrorTimeout, /**< No complete response before the timeout. */
    HueClientStatusErrorTooLarge, /**< The response exceeded the size limit. */
    HueClientStatusAborted, /**< The caller asked to stop. */
    HueClientStatusMax,
} HueClientStatus;

/** Request description. All strings are zero-terminated and owned by the caller. */
typedef struct {
    const char* host; /**< Bridge IPv4 address in dotted form, required. */
    const char* bridge_id; /**< Expected certificate CN, lowercase; @c NULL checks the chain only. */
    const char* app_key; /**< Sent as `hue-application-key`; @c NULL sends no key. */
    const char* method; /**< HTTP method, required. */
    const char* path; /**< Request path starting with `/`, required. */
    const char* body; /**< JSON request body; @c NULL for none. */
} HueClientRequest;

/** Heap figures for the last session, in bytes. */
typedef struct {
    size_t free_before; /**< System free heap before connecting. */
    size_t free_after_handshake; /**< System free heap right after the TLS handshake (0 if none). */
    size_t free_min; /**< Lowest system free heap seen while the session was open. */
    size_t free_after; /**< System free heap after the session was closed. */
    size_t thread_peak; /**< Peak heap held by the calling thread during the session. */
    bool has_thread_peak; /**< @c false if per-thread tracing was unavailable. */
} HueClientHeapStats;

/**
 * @brief Decoded body data callback for streams.
 *
 * @param[in] data body bytes, valid only during the call
 * @param[in] data_size number of bytes
 * @param[in,out] context user context
 */
typedef void (*HueClientStreamCallback)(const char* data, size_t data_size, void* context);

/**
 * @brief Polled between network events to let the caller stop a request.
 *
 * @param[in,out] context user context
 * @returns @c true to abort
 */
typedef bool (*HueClientShouldStopCallback)(void* context);

/**
 * @brief Allocate a client.
 *
 * @returns pointer to the new instance, free with hue_client_free()
 */
HueClient* hue_client_alloc(void);

/**
 * @brief Free a client.
 *
 * @param[in,out] instance pointer to the instance
 */
void hue_client_free(HueClient* instance);

/**
 * @brief Set the callback polled to abort requests.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] callback callback, or @c NULL for none
 * @param[in,out] context context passed to @p callback
 */
void hue_client_set_should_stop_callback(
    HueClient* instance,
    HueClientShouldStopCallback callback,
    void* context);

/**
 * @brief Perform one request and buffer the whole response body.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] request pointer to the request
 * @param[out] out_http_status HTTP status code, valid if @c HueClientStatusOk is returned
 * @param[out] out_body receives the response body (cleared first)
 * @param[out] out_error receives a short error description on failure (cleared first)
 * @returns @c HueClientStatusOk when a complete response was received
 */
HueClientStatus hue_client_request(
    HueClient* instance,
    const HueClientRequest* request,
    int* out_http_status,
    FuriString* out_body,
    FuriString* out_error);

/**
 * @brief Open a long-lived request (Server-Sent Events) and pass the body through.
 *
 * Returns when @p duration_ms has passed, the bridge closes the stream, the
 * should-stop callback returns @c true, or on error. Reaching @p duration_ms
 * counts as success.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] request pointer to the request
 * @param[in] duration_ms how long to keep the stream open
 * @param[in] callback receives decoded (de-chunked) body data
 * @param[in,out] context context passed to @p callback
 * @param[out] out_http_status HTTP status code of the stream response (0 if none)
 * @param[out] out_error receives a short error description on failure (cleared first)
 * @returns @c HueClientStatusOk if the stream was open until the end
 */
HueClientStatus hue_client_stream(
    HueClient* instance,
    const HueClientRequest* request,
    uint32_t duration_ms,
    HueClientStreamCallback callback,
    void* context,
    int* out_http_status,
    FuriString* out_error);

/**
 * @brief Get the heap figures of the last request or stream.
 *
 * @param[in] instance pointer to the instance
 * @returns pointer to the figures, valid until the next call or hue_client_free()
 */
const HueClientHeapStats* hue_client_get_heap_stats(const HueClient* instance);

#ifdef __cplusplus
}
#endif
