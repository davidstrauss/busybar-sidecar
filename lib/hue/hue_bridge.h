/**
 * @file hue_bridge.h
 * @brief Paired Hue bridge record and input validation.
 *
 * The record (bridge address, bridge id and the application key returned by
 * pairing) is stored as JSON on the SD card under the app data directory,
 * never in the firmware image. The keys are secrets: do not log or print them.
 */
#pragma once

#include <lan_http/lan_http.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HUE_BRIDGE_HOST_SIZE       LAN_HTTP_IPV4_SIZE /**< IPv4 address plus terminator. */
#define HUE_BRIDGE_ID_LEN          (16) /**< Bridge id: 16 hex digits. */
#define HUE_BRIDGE_ID_SIZE         (HUE_BRIDGE_ID_LEN + 1)
#define HUE_BRIDGE_APP_KEY_SIZE    (64) /**< Hue issues 40-character keys. */
#define HUE_BRIDGE_CLIENT_KEY_SIZE (64) /**< Hue issues 32-character client keys. */

/** Paired bridge record. All members are zero-terminated strings. */
typedef struct {
    char host[HUE_BRIDGE_HOST_SIZE]; /**< IPv4 address in dotted form. */
    char bridge_id[HUE_BRIDGE_ID_SIZE]; /**< Lowercase bridge id, the certificate CN. */
    char app_key[HUE_BRIDGE_APP_KEY_SIZE]; /**< `hue-application-key` value (secret). */
    char client_key
        [HUE_BRIDGE_CLIENT_KEY_SIZE]; /**< Entertainment client key (secret, may be empty). */
} HueBridge;

/**
 * @brief Load the paired bridge record.
 *
 * @param[out] out pointer to the record to fill
 * @returns @c true if a valid record was loaded
 */
bool hue_bridge_load(HueBridge* out);

/**
 * @brief Save the paired bridge record, replacing any previous one.
 *
 * @param[in] bridge pointer to a valid record
 * @returns @c true on success
 */
bool hue_bridge_save(const HueBridge* bridge);

/**
 * @brief Delete the paired bridge record.
 *
 * @returns @c true if no record remains
 */
bool hue_bridge_remove(void);

/**
 * @brief Check that a string is a dotted IPv4 address.
 *
 * @param[in] host zero-terminated string
 * @returns @c true if valid and short enough for @ref HueBridge.host
 */
bool hue_bridge_is_valid_host(const char* host);

/**
 * @brief Validate a bridge id and convert it to lowercase.
 *
 * @param[in] source zero-terminated bridge id, any case
 * @param[out] out buffer of @ref HUE_BRIDGE_ID_SIZE bytes, written only on success
 * @returns @c true if @p source is exactly 16 hex digits
 */
bool hue_bridge_parse_id(const char* source, char* out);

/**
 * @brief Check that a string can be used as an application or client key.
 *
 * @param[in] key zero-terminated string
 * @param[in] key_size size of the buffer it will be stored in
 * @returns @c true if non-empty, fits, and only uses letters, digits, `-` and `_`
 */
bool hue_bridge_is_valid_key(const char* key, size_t key_size);

/**
 * @brief Check that a string is a CLIP v2 resource id (lowercase UUID).
 *
 * @param[in] id zero-terminated string
 * @returns @c true if it has the form xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx
 */
bool hue_bridge_is_valid_resource_id(const char* id);

/**
 * @brief Point a request at the bridge with the Hue trust settings.
 *
 * Sets the host, @c LanHttpSecurityPinnedCa with the Signify roots, and the
 * expected CN to the bridge id when it is known (before pairing it is not, and
 * only the chain is checked). Method, path and body are left to the caller.
 *
 * @param[in] bridge pointer to the record; must stay valid while @p out is used
 * @param[in] is_authenticated @c true to send the application key
 * @param[out] headers receives the header line for the key; must stay valid while @p out is used
 * @param[out] out request to fill (cleared first)
 */
void hue_bridge_prepare_request(
    const HueBridge* bridge,
    bool is_authenticated,
    FuriString* headers,
    LanHttpRequest* out);

#ifdef __cplusplus
}
#endif
