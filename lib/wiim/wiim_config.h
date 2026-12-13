/**
 * @file wiim_config.h
 * @brief Stored address and trust settings of the WiiM / LinkPlay player.
 *
 * Written by `wiim set` after probing the device, read by every other user.
 * Persisted with setting_provider (versioned JSON) on the SD card at
 * `/ext/apps_data/wiim/config.json`. It holds no secret: the LinkPlay HTTP API
 * and UPnP have no authentication.
 */
#pragma once

#include <lan_http/lan_http.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIIM_CONFIG_UPNP_PORT_PRIMARY  (59152) /**< UPnP port of current firmware. */
#define WIIM_CONFIG_UPNP_PORT_FALLBACK (49152) /**< UPnP port some builds use instead. */

/** How the LinkPlay HTTP API (`/httpapi.asp`) is reached. */
typedef enum {
    WiimSchemeHttps, /**< HTTPS on 443 with the certificate pinned on first use. */
    WiimSchemeHttp, /**< Plain HTTP on 80 (older firmware). */
    WiimSchemeMax, /**< Special value for internal use. */
} WiimScheme;

/** Player settings. */
typedef struct {
    char host[LAN_HTTP_IPV4_SIZE]; /**< IPv4 address; empty if not configured. */
    WiimScheme scheme; /**< HTTP API scheme found by the probe. */
    LanHttpFingerprint fingerprint; /**< Pinned certificate for @c WiimSchemeHttps. */
    uint16_t upnp_port; /**< UPnP port that answered last, 0 if not known yet. */
} WiimConfig;

/**
 * @brief Load the settings.
 *
 * @param[out] out receives the settings (all zero if none are stored)
 * @returns @c true if a player is configured
 */
bool wiim_config_load(WiimConfig* out);

/**
 * @brief Store the settings, replacing any previous ones.
 *
 * @param[in] config settings with a valid host
 * @returns @c true on success
 */
bool wiim_config_save(const WiimConfig* config);

/**
 * @brief Delete the stored settings.
 *
 * @returns @c true if no settings remain
 */
bool wiim_config_remove(void);

#ifdef __cplusplus
}
#endif
