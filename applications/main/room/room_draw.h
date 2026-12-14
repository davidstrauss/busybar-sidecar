/**
 * @file room_draw.h
 * @brief Paints the room screen into pixel buffers, one per display.
 *
 * The front display is 72x16 RGB, the back display 160x80 greyscale. Both
 * show the targets as a row of symbols, the selected one lit, and its level
 * (or colour) as a bar; text (the time, the level in %, the colour) is left
 * to labels on top.
 *
 * Pure pixel work: no allocation, no locking, no LVGL.
 */
#pragma once

#include "room_worker.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROOM_DRAW_FRONT_W   (72U)
#define ROOM_DRAW_FRONT_H   (16U)
#define ROOM_DRAW_FRONT_BPP (3U) /**< LVGL RGB888: blue, green, red. */
#define ROOM_DRAW_BACK_W    (160U)
#define ROOM_DRAW_BACK_H    (80U)
#define ROOM_DRAW_BACK_BPP  (1U) /**< L8. */

#define ROOM_DRAW_FPS (10U) /**< Frames per second the animations assume. */

/** What the knob does. */
typedef enum {
    RoomDrawModeSelect, /**< The knob picks a target, or a part of one. */
    RoomDrawModeAdjust, /**< The knob sets the selected target's level or colour. */
    RoomDrawModeIdle, /**< Screensaver: only what is on is shown, faintly. */
} RoomDrawMode;

/** Everything one frame shows. */
typedef struct {
    const RoomConfig* config;
    const RoomState* state;
    size_t selected;
    RoomDrawMode mode;
    uint8_t level; /**< Level shown for the selected target. */
    /** The colour half of the selected target is selected, not its brightness half. */
    bool is_color_part;
    RoomColor color; /**< Colour shown for the selected target. */
    uint32_t kelvin_min; /**< Warmest white the colour knob reaches. */
    uint32_t kelvin_max; /**< Coolest white the colour knob reaches. */
    uint32_t frame; /**< Animation frame counter. */
} RoomDrawScene;

/**
 * @brief Whether a target has a colour to set, besides its brightness.
 *
 * Such a target is selected in two halves: brightness, then colour.
 *
 * @param[in] target the target's state
 * @return true for lights that take a colour temperature or a hue
 */
bool room_draw_target_has_color(const RoomTargetState* target);

/**
 * @brief Paint the front display.
 *
 * @param[in] scene what to show
 * @param[out] pixels ROOM_DRAW_FRONT_W * ROOM_DRAW_FRONT_H * ROOM_DRAW_FRONT_BPP bytes
 */
void room_draw_front(const RoomDrawScene* scene, uint8_t* pixels);

/**
 * @brief Paint the back display.
 *
 * Leaves the bottom rows (from y = 60) for labels.
 *
 * @param[in] scene what to show
 * @param[out] pixels ROOM_DRAW_BACK_W * ROOM_DRAW_BACK_H bytes
 */
void room_draw_back(const RoomDrawScene* scene, uint8_t* pixels);

/**
 * @brief The colour of white light at a colour temperature.
 *
 * @param[in] kelvin 1400..10000; 0 for the default warm white
 * @param[out] red red, 0..255
 * @param[out] green green, 0..255
 * @param[out] blue blue, 0..255
 */
void room_draw_kelvin_rgb(uint32_t kelvin, uint8_t* red, uint8_t* green, uint8_t* blue);

#ifdef __cplusplus
}
#endif
