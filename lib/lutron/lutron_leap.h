/**
 * @file lutron_leap.h
 * @brief One LEAP connection to a Lutron processor.
 *
 * LEAP is JSON over mutual TLS: each message is one JSON object on one line,
 * ended by CR LF, in both directions. The processor serves the paired API on
 * port @ref LUTRON_LEAP_PORT and the pairing service on
 * @ref LUTRON_LEAP_PAIRING_PORT; both want a client certificate.
 *
 * Requests carry a client tag that the matching response repeats; anything
 * else the processor sends in between (status it was subscribed to) is
 * skipped by lutron_leap_request().
 *
 * All calls block, run Mongoose in the calling thread, and must come from the
 * thread that opened the connection.
 */
#pragma once

#include <furi.h>
#include <cjson/cJSON.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LUTRON_LEAP_PORT         (8081) /**< Paired LEAP API. */
#define LUTRON_LEAP_PAIRING_PORT (8083) /**< Pairing service (LAP). */

#define LUTRON_LEAP_STATUS_OK      (200) /**< ReadResponse succeeded. */
#define LUTRON_LEAP_STATUS_CREATED (201) /**< CreateRequest accepted. */

/** PEM texts for the TLS session; each is NUL-terminated. */
typedef struct {
    const char* ca_pem; /**< Accepted server roots; several PEM blocks may follow each other. */
    const char* cert_pem; /**< Our certificate. */
    const char* key_pem; /**< Our private key. */
} LutronLeapTls;

/** Returns true when the user asked to stop. */
typedef bool (*LutronLeapShouldStopCallback)(void* context);

/** Receives a message that answers no pending request, e.g. subscribed status. */
typedef void (*LutronLeapEventCallback)(const cJSON* message, void* context);

typedef struct LutronLeap LutronLeap;

/** @brief Allocate a closed connection. */
LutronLeap* lutron_leap_alloc(void);

/** @brief Close if open, and free. */
void lutron_leap_free(LutronLeap* instance);

/**
 * @brief Set a callback polled while waiting, to cancel a call.
 *
 * @param[in,out] instance connection
 * @param[in] callback callback, or NULL for none
 * @param[in] context passed to @p callback
 */
void lutron_leap_set_should_stop_callback(
    LutronLeap* instance,
    LutronLeapShouldStopCallback callback,
    void* context);

/**
 * @brief Set a callback for messages that answer no pending request.
 *
 * Called from lutron_leap_request() and lutron_leap_poll().
 *
 * @param[in,out] instance connection
 * @param[in] callback callback, or NULL to drop such messages
 * @param[in] context passed to @p callback
 */
void lutron_leap_set_event_callback(
    LutronLeap* instance,
    LutronLeapEventCallback callback,
    void* context);

/**
 * @brief Connect and complete the TLS handshake.
 *
 * The server certificate must chain to one of @c tls->ca_pem; its name is not
 * checked, as processors are reached by address.
 *
 * @param[in,out] instance closed connection
 * @param[in] host IPv4 address
 * @param[in] port TCP port
 * @param[in] tls credentials; must stay valid until lutron_leap_close()
 * @param[in] timeout_ms longest time for connecting and the handshake
 * @return true when the session is up; see lutron_leap_get_error() otherwise
 */
bool lutron_leap_open(
    LutronLeap* instance,
    const char* host,
    uint16_t port,
    const LutronLeapTls* tls,
    uint32_t timeout_ms);

/** @brief Close the session; harmless when already closed. */
void lutron_leap_close(LutronLeap* instance);

/**
 * @brief Send one message.
 *
 * @param[in,out] instance open connection
 * @param[in] message JSON object to send
 * @return true when queued
 */
bool lutron_leap_send(LutronLeap* instance, const cJSON* message);

/**
 * @brief Wait for the next message.
 *
 * @param[in,out] instance open connection
 * @param[in] timeout_ms longest wait
 * @return the parsed message, to be freed with cJSON_Delete(), or NULL on
 *         timeout, close, cancel or a line that is not JSON
 */
cJSON* lutron_leap_receive(LutronLeap* instance, uint32_t timeout_ms);

/**
 * @brief Send a request and wait for its response.
 *
 * @param[in,out] instance open connection
 * @param[in] communique_type e.g. "ReadRequest", "CreateRequest"
 * @param[in] url e.g. "/zone/12/status"
 * @param[in] body message body, or NULL; ownership passes to this call
 * @param[in] timeout_ms longest wait for the response
 * @return the response, to be freed with cJSON_Delete(), or NULL; a response
 *         with an error status is returned as well
 */
cJSON* lutron_leap_request(
    LutronLeap* instance,
    const char* communique_type,
    const char* url,
    cJSON* body,
    uint32_t timeout_ms);

/**
 * @brief Send a request without waiting for its response.
 *
 * The response arrives later as an event, if an event callback is set.
 *
 * @param[in,out] instance open connection
 * @param[in] communique_type e.g. "CreateRequest"
 * @param[in] url e.g. "/zone/12/commandprocessor"
 * @param[in] body message body, or NULL; ownership passes to this call
 * @return true when queued
 */
bool lutron_leap_post(
    LutronLeap* instance,
    const char* communique_type,
    const char* url,
    cJSON* body);

/**
 * @brief Pass every message that arrives within @p timeout_ms to the event
 *        callback, and flush what was posted.
 *
 * @param[in,out] instance open connection
 * @param[in] timeout_ms how long to listen
 * @return false if the connection broke or the call was stopped
 */
bool lutron_leap_poll(LutronLeap* instance, uint32_t timeout_ms);

/** @brief True while the session is up. */
bool lutron_leap_is_connected(const LutronLeap* instance);

/**
 * @brief The numeric status of a response, e.g. 200 for "200 OK".
 *
 * @param[in] response a LEAP message
 * @return the status, or 0 if there is none
 */
int lutron_leap_get_status(const cJSON* response);

/**
 * @brief The member @p name of the response body.
 *
 * @param[in] response a LEAP message
 * @param[in] name member of "Body", e.g. "ZoneStatus"
 * @return the member, or NULL
 */
const cJSON* lutron_leap_get_body_item(const cJSON* response, const char* name);

/**
 * @brief The number at the end of an href such as "/zone/2131".
 *
 * @param[in] object an object with an "href" member
 * @return the number, or 0 if there is none
 */
uint32_t lutron_leap_get_href_id(const cJSON* object);

/**
 * @brief Why the last call failed.
 *
 * @param[in] instance connection
 * @return a description, empty after success
 */
const char* lutron_leap_get_error(const LutronLeap* instance);

#ifdef __cplusplus
}
#endif
