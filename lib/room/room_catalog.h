/**
 * @file room_catalog.h
 * @brief Everything the paired Lutron processor and Hue bridge offer to put
 * in the room, for the web editor.
 *
 * A worker thread reads both systems and keeps the result as JSON:
 *
 * @code{.json}
 * {
 *   "is_loading": false,
 *   "lutron": {"error": null, "devices": [
 *     {"zone": 2572, "name": "Blackout", "place": "Main Suite › Bedroom",
 *      "kind": "Shade", "is_shade": true, "is_light": false}]},
 *   "hue": {"error": "No Hue bridge is paired", "devices": [
 *     {"id": "0b8d…", "name": "Reading lamp", "place": "Bedroom",
 *      "kind": "Light", "is_shade": false, "is_light": true}]}
 * }
 * @endcode
 *
 * A Hue room or zone is listed too, as its grouped light ("All of Bedroom").
 */
#pragma once

#include <furi.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RoomCatalog RoomCatalog;

RoomCatalog* room_catalog_alloc(void);

/** Stops a read in progress and frees everything. */
void room_catalog_free(RoomCatalog* instance);

/** Read both systems again in the background, unless a read is in progress. */
void room_catalog_refresh(RoomCatalog* instance);

/** Whether anything was ever read or is being read. */
bool room_catalog_is_started(RoomCatalog* instance);

/**
 * @brief The catalog as JSON (see above); while loading, what is known so far.
 *
 * @param[out] out the JSON text
 */
void room_catalog_get_json(RoomCatalog* instance, FuriString* out);

#ifdef __cplusplus
}
#endif
