/**
 * @file wiim_queue.h
 * @brief Play queues for a WiiM / LinkPlay player's UPnP PlayQueue service.
 *
 * A queue is a `PlayList` XML document passed as the `QueueContext` argument
 * of `PlayQueue#CreateQueue` and started with `PlayQueue#PlayQueueWithIndex`,
 * which takes the queue's `ListName` and a 1-based track index.
 *
 * A YouTube Music queue carries no tracks. It names a YouTube Music resource
 * in `SearchUrl` and the player loads the tracks with the YouTube Music
 * account it is signed in to, the same way it plays a stored preset. The
 * player must be signed in to YouTube Music; the queue holds no credentials.
 *
 * Pure string processing; no allocation outlives the call.
 */
#pragma once

#include <furi.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIIM_QUEUE_RESOURCE_SIZE (128) /**< Longest accepted resource name, terminator included. */
#define WIIM_QUEUE_NAME_SIZE     (128) /**< Longest accepted queue name, terminator included. */

/**
 * @brief Check a YouTube Music resource name.
 *
 * Accepted: `playlists/<id>`, `albums/<id>` and `artists/<id>`, where the id
 * is made of letters, digits, `-` and `_`. `playlists/LM` is the account's
 * liked music.
 *
 * @param[in] resource zero-terminated resource name
 * @returns @c true if the name is accepted
 */
bool wiim_queue_is_youtube_music_resource(const char* resource);

/**
 * @brief Check a queue name.
 *
 * @param[in] name zero-terminated name, 1 .. @ref WIIM_QUEUE_NAME_SIZE - 1 bytes,
 *                 without control characters
 * @returns @c true if the name is accepted
 */
bool wiim_queue_is_valid_name(const char* name);

/**
 * @brief Build the `PlayList` document of a YouTube Music queue.
 *
 * Albums and playlists play in order, artists play their top tracks.
 *
 * @param[in] resource resource name, see wiim_queue_is_youtube_music_resource()
 * @param[in] name queue name shown by the player, see wiim_queue_is_valid_name()
 * @param[out] out receives the document, not escaped for SOAP (cleared first)
 * @returns @c true on success, @c false if @p resource or @p name is not accepted
 */
bool wiim_queue_youtube_music(const char* resource, const char* name, FuriString* out);

/**
 * @brief Append @p text to @p out with the five XML special characters escaped.
 *
 * @param[in,out] out string to append to
 * @param[in] text zero-terminated text
 */
void wiim_queue_cat_escaped(FuriString* out, const char* text);

#ifdef __cplusplus
}
#endif
