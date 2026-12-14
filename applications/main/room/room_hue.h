/**
 * @file room_hue.h
 * @brief The Hue lights of a room screen, driven from their own thread.
 *
 * Talks to the paired bridge (Settings > Smart home > Philips Hue) over the
 * CLIP v2 API. Requests never block: the latest level and colour asked for
 * each light are sent by the thread. Between commands the thread holds the
 * bridge's event stream open, so changes made elsewhere (the Hue app, a
 * switch, a schedule) show within a moment. It uses one TLS session at a time
 * (about 50 KiB of heap): a command closes the stream, which reopens half a
 * second after the last one. Every 10 minutes, and if the stream cannot be
 * opened, the lights are read in full; without the stream they are read every
 * 15 s for a minute before it is tried again. Without Hue ids in the room no
 * thread is started.
 */
#pragma once

#include <room/room_config.h>
#include "room_worker.h"

#ifdef __cplusplus
extern "C" {
#endif

/** What a target's Hue lights show. */
typedef struct {
    bool has_lights; /**< The target lists Hue ids. */
    bool is_known; /**< Some light has been read. */
    bool has_kelvin; /**< Some light takes a colour temperature. */
    bool has_hue; /**< Some light takes a colour. */
    uint8_t level; /**< Brightest light, 0 when all are off. */
    // The colour of the first light that reports one:
    bool is_hue; /**< A colour rather than a white. */
    uint16_t kelvin; /**< Colour temperature, 0 if none. */
    uint16_t hue; /**< Hue of the colour, 0..ROOM_HUE_COUNT - 1. */
} RoomHueTargetState;

typedef struct RoomHue RoomHue;

/** Called from the thread when what the lights show has changed. */
typedef void (*RoomHueCallback)(void* context);

RoomHue* room_hue_alloc(const RoomConfig* config, RoomHueCallback callback, void* context);

void room_hue_free(RoomHue* instance);

/** @c false when the room lists no Hue ids. */
bool room_hue_has_lights(const RoomHue* instance);

/** Connection to the bridge; meaningful only with lights. */
RoomLink room_hue_get_link(RoomHue* instance);

void room_hue_get_target(RoomHue* instance, size_t target, RoomHueTargetState* out);

/** Set every light of a target to @p level (0 switches off). */
void room_hue_set_level(RoomHue* instance, size_t target, uint8_t level);

/** Set every light of a target that can take it to @p color, switching it on. */
void room_hue_set_color(RoomHue* instance, size_t target, const RoomColor* color);

#ifdef __cplusplus
}
#endif
