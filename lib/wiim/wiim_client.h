/**
 * @file wiim_client.h
 * @brief Local control of a WiiM / LinkPlay player: presets, play/pause, volume, status.
 *
 * Two transports, both on the LAN and without authentication:
 * - the LinkPlay HTTP API `/httpapi.asp?command=…`, over HTTPS on 443 on current
 *   firmware (self-signed certificate, pinned on first use, see lan_http.h for
 *   what that pin does and does not protect) or plain HTTP on 80 on older
 *   firmware. Used for presets (`MCUKeyShortClick:N`) and `getStatusEx`;
 * - UPnP SOAP over plain HTTP on port 59152 (some builds use 49152), used for
 *   play, pause, volume, transport state, the preset list and play queues.
 *
 * Port 4443, which needs LinkPlay's client certificate, is not used.
 *
 * All calls block and run the network loop in the calling thread (see
 * lan_http.h for stack and heap needs). The instance keeps the last response
 * body and error text for the caller to inspect.
 */
#pragma once

#include "wiim_config.h"
#include "wiim_presets.h"
#include "wiim_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WIIM_CLIENT_PRESET_NUMBER_MAX \
    (33) /**< Highest preset slot (`MaxNumber` of the KeyList). */
#define WIIM_CLIENT_VOLUME_MAX (100) /**< Highest UPnP volume. */

/** Opaque client instance. */
typedef struct WiimClient WiimClient;

/**
 * @brief Called before and after each network request.
 *
 * @param[in] message zero-terminated one-line description, valid only during the call
 * @param[in,out] context user context
 */
typedef void (*WiimClientProgressCallback)(const char* message, void* context);

/** UPnP services of the player. */
typedef enum {
    WiimUpnpServiceAvTransport, /**< Play, pause, transport state. */
    WiimUpnpServiceRenderingControl, /**< Volume and mute. */
    WiimUpnpServicePlayQueue, /**< WiiM-specific queues and presets. */
    WiimUpnpServiceMax, /**< Special value for internal use. */
} WiimUpnpService;

/**
 * @brief Allocate a client.
 *
 * @param[in] http HTTP client to use, owned by the caller, must outlive the instance
 * @param[in] timeout_ms timeout of each request, 0 for the lan_http default
 * @returns pointer to the new instance, free with wiim_client_free()
 */
WiimClient* wiim_client_alloc(LanHttp* http, uint32_t timeout_ms);

/**
 * @brief Free a client.
 *
 * @param[in,out] instance pointer to the instance
 */
void wiim_client_free(WiimClient* instance);

/**
 * @brief Report each network request as it starts and ends.
 *
 * The callback runs in the calling thread, inside the client's calls.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] callback callback, or @c NULL to stop reporting
 * @param[in,out] context context passed to @p callback
 */
void wiim_client_set_progress_callback(
    WiimClient* instance,
    WiimClientProgressCallback callback,
    void* context);

/**
 * @brief Find how a player at @p host answers and record it.
 *
 * Tries `getStatusEx` over HTTPS on 443, recording the certificate fingerprint
 * on first use, then over plain HTTP on 80. Then looks for UPnP on 59152 and
 * 49152. The `getStatusEx` JSON stays available from wiim_client_get_body().
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] host IPv4 address
 * @param[out] out receives the settings to store (cleared first)
 * @returns @c true if the HTTP API answered with a JSON object
 */
bool wiim_client_probe(WiimClient* instance, const char* host, WiimConfig* out);

/**
 * @brief Send a LinkPlay HTTP API command.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] config stored settings
 * @param[in] command command without the `command=` prefix, URL-safe, e.g. `getStatusEx`
 * @returns @c true on HTTP 200; the body is in wiim_client_get_body()
 */
bool wiim_client_command(WiimClient* instance, const WiimConfig* config, const char* command);

/**
 * @brief Start preset @p number, like pressing its button in the WiiM app.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in] config stored settings
 * @param[in] number 1 .. @ref WIIM_CLIENT_PRESET_NUMBER_MAX
 * @returns @c true if the player answered `OK`
 */
bool wiim_client_preset(WiimClient* instance, const WiimConfig* config, uint32_t number);

/**
 * @brief Call a UPnP action.
 *
 * Tries the port in @p config first, then the other known port, and stores
 * the one that answered in @p config.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in,out] config stored settings; @ref WiimConfig.upnp_port may change
 * @param[in] service service of the action
 * @param[in] action action name, e.g. `Pause`
 * @param[in] arguments XML-escaped argument elements, e.g. `<InstanceID>0</InstanceID>`
 * @returns @c true on HTTP 200; the SOAP response is in wiim_client_get_body()
 */
bool wiim_client_upnp(
    WiimClient* instance,
    WiimConfig* config,
    WiimUpnpService service,
    const char* action,
    const char* arguments);

/**
 * @brief Resume playback (AVTransport Play).
 *
 * @param[in,out] instance pointer to the instance
 * @param[in,out] config stored settings, see wiim_client_upnp()
 * @returns @c true on success
 */
bool wiim_client_play(WiimClient* instance, WiimConfig* config);

/**
 * @brief Pause playback (AVTransport Pause).
 *
 * @param[in,out] instance pointer to the instance
 * @param[in,out] config stored settings, see wiim_client_upnp()
 * @returns @c true on success
 */
bool wiim_client_pause(WiimClient* instance, WiimConfig* config);

/**
 * @brief Set the master volume (RenderingControl SetVolume).
 *
 * @param[in,out] instance pointer to the instance
 * @param[in,out] config stored settings, see wiim_client_upnp()
 * @param[in] volume 0 .. @ref WIIM_CLIENT_VOLUME_MAX
 * @returns @c true on success
 */
bool wiim_client_set_volume(WiimClient* instance, WiimConfig* config, uint32_t volume);

/**
 * @brief List the named presets (PlayQueue GetKeyMapping).
 *
 * @param[in,out] instance pointer to the instance
 * @param[in,out] config stored settings, see wiim_client_upnp()
 * @param[in] callback receives each named preset
 * @param[in,out] context context passed to @p callback
 * @param[out] out_max_number receives the number of slots the player reports
 * @returns @c true if a preset list was received
 */
bool wiim_client_get_presets(
    WiimClient* instance,
    WiimConfig* config,
    WiimPresetsCallback callback,
    void* context,
    uint32_t* out_max_number);

/**
 * @brief Replace the queue with a YouTube Music album, playlist or artist and start it.
 *
 * Sends PlayQueue CreateQueue with the queue from wiim_queue_youtube_music(),
 * then PlayQueue PlayQueueWithIndex for its first track. The player loads the
 * tracks itself, so it must be signed in to YouTube Music.
 *
 * @param[in,out] instance pointer to the instance
 * @param[in,out] config stored settings, see wiim_client_upnp()
 * @param[in] resource e.g. `playlists/PL…`, `albums/MPREb_…`, `artists/UC…`
 *                     or `playlists/LM` (liked music)
 * @param[in] name queue name the player shows
 * @returns @c true if the player accepted both actions; a player that is not
 *          signed in may still accept them and then not play
 */
bool wiim_client_play_youtube_music(
    WiimClient* instance,
    WiimConfig* config,
    const char* resource,
    const char* name);

/**
 * @brief Read the transport state (AVTransport GetTransportInfo).
 *
 * @param[in,out] instance pointer to the instance
 * @param[in,out] config stored settings, see wiim_client_upnp()
 * @param[out] out receives the state, e.g. `PLAYING` or `PAUSED_PLAYBACK` (cleared first)
 * @returns @c true on success
 */
bool wiim_client_get_transport_state(WiimClient* instance, WiimConfig* config, FuriString* out);

/**
 * @brief Read the master volume (RenderingControl GetVolume).
 *
 * @param[in,out] instance pointer to the instance
 * @param[in,out] config stored settings, see wiim_client_upnp()
 * @param[out] out receives the volume as text (cleared first)
 * @returns @c true on success
 */
bool wiim_client_get_volume(WiimClient* instance, WiimConfig* config, FuriString* out);

/**
 * @brief Get the body of the last response.
 *
 * @param[in] instance pointer to the instance
 * @returns zero-terminated body, valid until the next call or wiim_client_free()
 */
const char* wiim_client_get_body(const WiimClient* instance);

/**
 * @brief Get a short description of the last failure.
 *
 * @param[in] instance pointer to the instance
 * @returns zero-terminated text, valid until the next call or wiim_client_free()
 */
const char* wiim_client_get_error(const WiimClient* instance);

#ifdef __cplusplus
}
#endif
