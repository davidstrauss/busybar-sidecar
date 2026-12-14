/**
 * @file room_worker.h
 * @brief Keeps a LEAP session to the Lutron processor for the room screen.
 *
 * Runs its own thread: connects with the stored pairing, reads the zones of
 * the room, subscribes to their status and sends what the screen asks for.
 * Requests from the screen never block; a level request replaces any level
 * not yet sent for the same target, so turning the knob fast sends only what
 * the network can keep up with.
 */
#pragma once

#include <room/room_config.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Connection to the processor. */
typedef enum {
    RoomLinkConnecting,
    RoomLinkOnline,
    RoomLinkUnpaired, /**< No stored pairing: pair in Settings > Smart home. */
    RoomLinkOffline, /**< Connecting failed; retrying. */
} RoomLink;

/** Last commanded movement of a shade target. */
typedef enum {
    RoomMotionStill,
    RoomMotionUp,
    RoomMotionDown,
} RoomMotion;

#define ROOM_HUE_COUNT (360U) /**< Hues of the spectrum are 0..359 degrees. */

/** A light's colour: a white by its temperature, or a saturated hue. */
typedef struct {
    bool is_hue; /**< A hue from the spectrum rather than a white. */
    uint16_t kelvin; /**< White: colour temperature, 0 if unknown. */
    uint16_t hue; /**< Spectrum: 0..ROOM_HUE_COUNT - 1 degrees. */
} RoomColor;

/** State of one target, merged from its zones. */
typedef struct {
    bool is_known; /**< Statuses have been read. */
    bool is_shade; /**< Moving loads, not lights. */
    bool has_kelvin; /**< Some light takes a colour temperature. */
    uint8_t level; /**< Lights: the brightest zone; shades: the average, as reported. */
    bool has_goal; /**< Shades: sent to a level they have not reported reaching yet. */
    uint8_t goal_level; /**< That level. */
    uint16_t kelvin; /**< Colour temperature, 0 if unknown. */
    RoomMotion motion;
    bool has_hue; /**< Some light takes a colour from the spectrum (Ketra, Hue colour). */
    bool is_hue; /**< The lights show a hue rather than a white. */
    uint16_t hue; /**< That hue, 0..ROOM_HUE_COUNT - 1 degrees. */
} RoomTargetState;

/** Everything the screen shows. */
typedef struct {
    RoomLink link;
    RoomTargetState targets[ROOM_CONFIG_TARGETS_MAX];
} RoomState;

/** Called from the worker thread when the state changed. */
typedef void (*RoomWorkerCallback)(void* context);

typedef struct RoomWorker RoomWorker;

/**
 * @brief Start the worker.
 *
 * @param[in] config the room; must outlive the worker
 * @param[in] callback state change callback
 * @param[in] context passed to @p callback
 * @return the worker
 */
RoomWorker*
    room_worker_alloc(const RoomConfig* config, RoomWorkerCallback callback, void* context);

/** @brief Stop the worker and free it. */
void room_worker_free(RoomWorker* instance);

/**
 * @brief Copy the current state.
 *
 * @param[in] instance worker
 * @param[out] out state
 */
void room_worker_get_state(RoomWorker* instance, RoomState* out);

/**
 * @brief Dim a light target or move a shade target to a level.
 *
 * @param[in,out] instance worker
 * @param[in] target target index
 * @param[in] level 0..100
 */
void room_worker_set_level(RoomWorker* instance, size_t target, uint8_t level);

/**
 * @brief Set the colour of a light target, turning its lights on if off.
 *
 * Each light takes what it can: a white goes to the lights that take a
 * colour temperature, a hue to those that take a colour.
 *
 * @param[in,out] instance worker
 * @param[in] target target index
 * @param[in] color the colour
 */
void room_worker_set_color(RoomWorker* instance, size_t target, const RoomColor* color);

/**
 * @brief The big button on a target.
 *
 * Shades step through down, stop, up, stop (up first when already closed).
 * Lights toggle.
 *
 * @param[in,out] instance worker
 * @param[in] target target index
 */
void room_worker_press(RoomWorker* instance, size_t target);

#ifdef __cplusplus
}
#endif
