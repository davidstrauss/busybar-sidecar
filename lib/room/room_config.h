/**
 * @file room_config.h
 * @brief What a room screen controls, from a JSON file on the SD card.
 *
 * The file lists the symbols that are set; each is an icon and the devices it
 * drives together: Lutron zone numbers, Hue resource ids, or both. A Hue id
 * may be a light or a grouped light (a Hue room or zone); `hue lights` lists
 * the light ids. Each target may also name its devices and say where they are
 * ("names", "places"), for the editor in Settings > Smart home > Room
 * devices, which writes this file. The screen
 * shows the symbols in a fixed order and adds "Both shades" itself (see
 * room_config_arrange()). A default for the main suite is written on first
 * use.
 *
 * @code{.json}
 * {
 *   "targets": [
 *     {"icon": "shade_left", "lutron": [2572]},
 *     {"icon": "bed", "lutron": [3948, 3965]},
 *     {"icon": "lamp", "hue": ["0b8d2a8e-6e4c-4c5e-9a39-3f3f1d2c4b5a"],
 *      "names": {"0b8d2a8e-6e4c-4c5e-9a39-3f3f1d2c4b5a": "Reading lamp"}}
 *   ],
 *   "kelvins": [2200, 2700, 3000, 3500, 4000, 5000, 6500],
 *   "idle_seconds": 30,
 *   "front_off": "dark"
 * }
 * @endcode
 */
#pragma once

#include <furi.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROOM_CONFIG_TARGETS_MAX (8U)
#define ROOM_CONFIG_ZONES_MAX   (16U) /**< Zones in one target. */
#define ROOM_CONFIG_KELVINS_MAX (8U)
#define ROOM_CONFIG_HUE_MAX     (8U) /**< Hue lights or groups in one target. */
#define ROOM_CONFIG_HUE_ID_SIZE (37U) /**< UUID plus terminator. */
#define ROOM_CONFIG_NAME_SIZE   (24U) /**< Device name kept for the editor. */
#define ROOM_CONFIG_PLACE_SIZE  (40U) /**< Where a device is, kept for the editor. */

/** Symbol of a target. */
typedef enum {
    RoomIconShadeLeft,
    RoomIconShadeRight,
    RoomIconShades,
    RoomIconBed,
    RoomIconCloset,
    RoomIconDoor,
    RoomIconBath,
    RoomIconLamp,
    RoomIconCount,
} RoomIcon;

/** One selectable target. */
typedef struct {
    RoomIcon icon;
    uint32_t zones[ROOM_CONFIG_ZONES_MAX]; /**< Lutron zone numbers. */
    char zone_names[ROOM_CONFIG_ZONES_MAX][ROOM_CONFIG_NAME_SIZE]; /**< Empty if unknown. */
    char zone_places[ROOM_CONFIG_ZONES_MAX][ROOM_CONFIG_PLACE_SIZE]; /**< Empty if unknown. */
    size_t zone_count;
    char hue[ROOM_CONFIG_HUE_MAX][ROOM_CONFIG_HUE_ID_SIZE]; /**< Hue resource ids. */
    char hue_names[ROOM_CONFIG_HUE_MAX][ROOM_CONFIG_NAME_SIZE]; /**< Empty if unknown. */
    char hue_places[ROOM_CONFIG_HUE_MAX][ROOM_CONFIG_PLACE_SIZE]; /**< Empty if unknown. */
    size_t hue_count;
} RoomTarget;

/** When the room screen turns the front display off, until the next input. */
typedef enum {
    RoomFrontOffNever, /**< It stays on. */
    RoomFrontOffDark, /**< Soon after the last input, when the room is very dim. */
    RoomFrontOffAlways, /**< As in the dark, and a while after the last input in any light. */
    RoomFrontOffCount,
} RoomFrontOff;

#define ROOM_CONFIG_FRONT_OFF_DARK_SECONDS (30U)
#define ROOM_CONFIG_FRONT_OFF_SECONDS      (300U)

/** A room screen. */
typedef struct {
    RoomTarget targets[ROOM_CONFIG_TARGETS_MAX];
    size_t target_count;
    uint32_t kelvins[ROOM_CONFIG_KELVINS_MAX]; /**< Ascending, warmest first. */
    size_t kelvin_count;
    uint32_t idle_seconds; /**< Leave the screen after this long without input. */
    RoomFrontOff front_off;
} RoomConfig;

/**
 * @brief Load the room, writing the default file first if there is none.
 *
 * @param[out] out the room
 * @param[out] error why it failed
 * @return true on success
 */
bool room_config_load(RoomConfig* out, FuriString* error);

/**
 * @brief Write the room, replacing the file.
 *
 * @param[in] config the room; targets may be empty while it is being edited
 * @return true on success
 */
bool room_config_save(const RoomConfig* config);

/**
 * @brief Read a room from JSON text, in the file's form.
 *
 * @param[out] error why it is not valid
 * @return true if it is valid
 */
bool room_config_parse_text(const char* text, size_t size, RoomConfig* out, FuriString* error);

/** The room as compact JSON text, in the file's form; false if out of memory. */
bool room_config_to_text(const RoomConfig* config, FuriString* out);

/** A symbol's name in the file: "shade_left", "bed", ... */
const char* room_config_get_icon_name(RoomIcon icon);

/** When the front display turns off, as named in the file: "never", ... */
const char* room_config_get_front_off_name(RoomFrontOff front_off);

/** Words for a symbol, for menus: "Left shade", "Bed", ... */
const char* room_config_get_icon_label(RoomIcon icon);

/** Words for when the front display turns off, for menus. */
const char* room_config_get_front_off_label(RoomFrontOff front_off);

/**
 * @brief Add a Lutron zone to a target unless it is there.
 *
 * @return false if the target is full
 */
bool room_config_add_zone(RoomTarget* target, uint32_t zone, const char* name, const char* place);

/** Remove a Lutron zone from a target; returns false if it was not there. */
bool room_config_remove_zone(RoomTarget* target, uint32_t zone);

/** Index of a zone in a target, or -1. */
int room_config_find_zone(const RoomTarget* target, uint32_t zone);

/**
 * @brief Add a Hue light or group to a target unless it is there.
 *
 * @return false if the target is full
 */
bool room_config_add_hue(RoomTarget* target, const char* id, const char* name, const char* place);

/** Remove a Hue id from a target; returns false if it was not there. */
bool room_config_remove_hue(RoomTarget* target, const char* id);

/** Index of a Hue id in a target, or -1. */
int room_config_find_hue(const RoomTarget* target, const char* id);

/** Lutron zones plus Hue ids in a target. */
size_t room_config_get_device_count(const RoomTarget* target);

/** Whether a symbol is set in the editor: all but "Both shades", which is derived. */
bool room_config_is_editable_icon(RoomIcon icon);

/**
 * @brief The editor's form: one target for each editable symbol, in symbol
 * order, possibly empty. Targets of the same symbol are merged; "Both shades"
 * is dropped.
 */
void room_config_spread(RoomConfig* config);

/**
 * @brief The screen's form: the symbols that have devices, in symbol order,
 * and "Both shades" after the right shade when both shades are set.
 */
void room_config_arrange(RoomConfig* config);

#ifdef __cplusplus
}
#endif
