/**
 * @file lan_http.h
 * @brief Minimal HTTP/1.1 client for devices on the local network, with or without TLS.
 *
 * Talks to a device given by its IPv4 address (optionally with a port) through
 * Mongoose, using mbedTLS for HTTPS. Three security modes:
 *
 * - @c LanHttpSecurityPlain: plain HTTP, nothing is authenticated.
 * - @c LanHttpSecurityPinnedCa: the server certificate must chain to the given
 *   CA bundle, and optionally its CN must equal a given name. No public CA is
 *   trusted. This is how a Philips Hue bridge is checked: Signify roots plus
 *   CN = bridge id, since the certificate does not name the IP address.
 * - @c LanHttpSecurityTofu: trust on first use. The chain is not verified.
 *   On the first contact the SHA-256 of the server certificate (DER) is
 *   recorded; afterwards the certificate must have exactly that fingerprint or
 *   the request fails with @c LanHttpStatusErrorPinMismatch before any request
 *   byte is sent.
 *
 * @warning TOFU only proves that the server holds the private key of the
 * certificate seen first. Devices that share one vendor certificate, such as
 * every WiiM / LinkPlay unit (self-signed CN=www.linkplay.com), all match the
 * same pin, so the pin only detects a different kind of host taking over the
 * address, not an attacker who has the vendor key. A man in the middle during
 * the first contact is not detected either.
 *
 * Every call is blocking and runs the network loop in the calling thread,
 * which needs at least 10 KiB of free stack for a TLS handshake. One session
 * at a time per instance; the connection is closed when the call returns.
 * A TLS session takes about 50 KiB of heap with the firmware mbedTLS
 * configuration (see @ref LanHttpHeapStats, recorded for every session).
 */
#pragma once

#include <furi.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LAN_HTTP_FINGERPRINT_SIZE (32) /**< SHA-256 digest size in bytes. */

/** Opaque client instance. */
typedef struct LanHttp LanHttp;

/** Result of a request. */
typedef enum {
    LanHttpStatusOk, /**< A complete HTTP response was received (any HTTP status). */
    LanHttpStatusErrorConnection, /**< TCP or TLS failure, or the server closed early. */
    LanHttpStatusErrorPinMismatch, /**< TOFU: the certificate is not the pinned one. */
    LanHttpStatusErrorTimeout, /**< No complete response before the timeout. */
    LanHttpStatusErrorTooLarge, /**< The response exceeded the size limit. */
    LanHttpStatusAborted, /**< The caller asked to stop. */
    LanHttpStatusMax, /**< Special value for internal use. */
} LanHttpStatus;

/** How the server is authenticated. */
typedef enum {
    LanHttpSecurityPlain, /**< Plain HTTP, no TLS. */
    LanHttpSecurityPinnedCa, /**< HTTPS, chain to a given CA bundle, optional CN check. */
    LanHttpSecurityTofu, /**< HTTPS, trust on first use of the certificate SHA-256. */
    LanHttpSecurityMax, /**< Special value for internal use. */
} LanHttpSecurity;

/** Server certificate fingerprint for @c LanHttpSecurityTofu. */
typedef struct {
    uint8_t sha256[LAN_HTTP_FINGERPRINT_SIZE]; /**< SHA-256 of the DER certificate. */
    bool is_set; /**< @c false until the first contact recorded a fingerprint. */
} LanHttpFingerprint;

/** Request description. All strings are zero-terminated and owned by the caller. */
typedef struct {
    const char* host; /**< IPv4 address in dotted form, optionally followed by `:port`; required. */
    LanHttpSecurity security; /**< How the server is authenticated. */
    const char* ca_pem; /**< @c LanHttpSecurityPinnedCa: trusted PEM bundle, required. */
    const char*
        expected_cn; /**< @c LanHttpSecurityPinnedCa: expected certificate CN; @c NULL checks the chain only. */
    LanHttpFingerprint*
        fingerprint; /**< @c LanHttpSecurityTofu: pin to check, or filled in on first use; required. */
    const char* method; /**< HTTP method, required. */
    const char* path; /**< Request target starting with `/`, required. */
    const char*
        headers; /**< Extra header lines, each ending in CRLF, already validated; @c NULL for none. */
    const char* accept; /**< `Accept` header value; @c NULL sends a wildcard. */
    const char* content_type; /**< `Content-Type` of @ref body; @c NULL means JSON. */
    const char* body; /**< Request body; @c NULL for none. */
    uint32_t timeout_ms; /**< Request timeout; 0 uses @ref LAN_HTTP_TIMEOUT_DEFAULT_MS. */
    size_t
        response_size_max; /**< Response size limit; 0 uses @ref LAN_HTTP_RESPONSE_SIZE_DEFAULT_MAX. */
} LanHttpRequest;

#define LAN_HTTP_TIMEOUT_DEFAULT_MS        (15000UL) /**< Default request timeout. */
#define LAN_HTTP_RESPONSE_SIZE_DEFAULT_MAX (64UL * 1024UL) /**< Default response size limit. */

/** Heap figures for the last session, in bytes. */
typedef struct {
    size_t free_before; /**< System free heap before connecting. */
    size_t free_after_handshake; /**< System free heap right after the TLS handshake (0 if none). */
    size_t free_min; /**< Lowest system free heap seen while the session was open. */
    size_t free_after; /**< System free heap after the session was closed. */
    size_t thread_peak; /**< Peak heap held by the calling thread during the session. */
    bool has_thread_peak; /**< @c false if per-thread tracing was unavailable. */
} LanHttpHeapStats;

/**
 * @brief Decoded body data callback for streams.
 *
 * @param[in] data body bytes, valid only during the call
 * @param[in] data_size number of bytes
 * @param[in,out] context user context
 */
typedef void (*LanHttpStreamCallback)(const char* data, size_t data_size, void* context);

/**
 * @brief Polled between network events to let the caller stop a request.
 *
 * @param[in,out] context user context
 * @returns @c true to abort
 */
typedef bool (*LanHttpShouldStopCallback)(void* context);

/**
 * @brief Allocate a client.
 *
 * @returns pointer to the new instance, free with lan_http_free()
 */
LanHttp* lan_http_alloc(void);

/**
 * @brief Free a client.
 *
 * @param[in,out] instance pointer to the instance
 */
void lan_http_free(LanHttp* instance);

/**
 * @brief Set the callback polled to abort requests.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] callback callback, or @c NULL for none
 * @param[in,out] context context passed to @p callback
 */
void lan_http_set_should_stop_callback(
    LanHttp* instance,
    LanHttpShouldStopCallback callback,
    void* context);

/**
 * @brief Perform one request and buffer the whole response body.
 *
 * With @c LanHttpSecurityTofu and an unset @ref LanHttpRequest.fingerprint,
 * the fingerprint is filled in and marked set once the handshake succeeds,
 * even if the request fails later. The caller decides whether to store it.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] request pointer to the request
 * @param[out] out_http_status HTTP status code, valid if @c LanHttpStatusOk is returned
 * @param[out] out_body receives the response body (cleared first)
 * @param[out] out_error receives a short error description on failure (cleared first)
 * @returns @c LanHttpStatusOk when a complete response was received
 */
LanHttpStatus lan_http_request(
    LanHttp* instance,
    const LanHttpRequest* request,
    int* out_http_status,
    FuriString* out_body,
    FuriString* out_error);

/**
 * @brief Open a long-lived request (e.g. Server-Sent Events) and pass the body through.
 *
 * Returns when @p duration_ms has passed, the server closes the stream, the
 * should-stop callback returns @c true, or on error. Reaching @p duration_ms
 * counts as success. @ref LanHttpRequest.timeout_ms is not used.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] request pointer to the request
 * @param[in] duration_ms how long to keep the stream open
 * @param[in] callback receives decoded (de-chunked) body data, only for HTTP 200
 * @param[in,out] context context passed to @p callback
 * @param[out] out_http_status HTTP status code of the stream response (0 if none)
 * @param[out] out_error receives a short error description on failure (cleared first)
 * @returns @c LanHttpStatusOk if the stream was open until the end
 */
LanHttpStatus lan_http_stream(
    LanHttp* instance,
    const LanHttpRequest* request,
    uint32_t duration_ms,
    LanHttpStreamCallback callback,
    void* context,
    int* out_http_status,
    FuriString* out_error);

/**
 * @brief Get the heap figures of the last request or stream.
 *
 * @param[in] instance pointer to the instance
 * @returns pointer to the figures, valid until the next call or lan_http_free()
 */
const LanHttpHeapStats* lan_http_get_heap_stats(const LanHttp* instance);

/**
 * @brief Format a fingerprint as 64 lowercase hex digits.
 *
 * @param[in] fingerprint pointer to a fingerprint
 * @param[out] out receives the hex string (replaced)
 */
void lan_http_fingerprint_to_hex(const LanHttpFingerprint* fingerprint, FuriString* out);

/**
 * @brief Parse a fingerprint from 64 hex digits (any case).
 *
 * @param[in] hex zero-terminated string
 * @param[out] out receives the fingerprint, marked set; written only on success
 * @returns @c true if @p hex is exactly 64 hex digits
 */
bool lan_http_fingerprint_from_hex(const char* hex, LanHttpFingerprint* out);

#define LAN_HTTP_IPV4_SIZE (16) /**< "255.255.255.255" plus terminator. */

/**
 * @brief Check that a string is a dotted IPv4 address without a port.
 *
 * @param[in] host zero-terminated string
 * @returns @c true if valid and shorter than @ref LAN_HTTP_IPV4_SIZE
 */
bool lan_http_is_valid_ipv4(const char* host);

#ifdef __cplusplus
}
#endif
