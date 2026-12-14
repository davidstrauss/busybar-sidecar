/**
 * @brief The room screen's editor: the room being edited, and what the paired
 * Lutron processor and Hue bridge offer to put in it.
 *
 * Lists are fetched, and a device's status read or the device indicated, by a
 * worker thread, which reports with the app's custom event
 * AppEventRoomCatalogDone. Every edit is saved to room.json at once.
 */
#pragma once

#include <furi.h>
#include <room/room_config.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SMART_HOME_ROOM_NAME_SIZE  (32U)
#define SMART_HOME_ROOM_GROUPS_MAX (96U)
#define SMART_HOME_ROOM_ITEMS_MAX  (64U)
#define SMART_HOME_ROOM_ERROR_SIZE (64U)

/** Where devices come from. */
typedef enum {
    SmartHomeRoomSourceLutron,
    SmartHomeRoomSourceHue,
    SmartHomeRoomSourceCount,
} SmartHomeRoomSource;

/** One entry of a list: a Lutron area or zone, or a Hue room, zone or light. */
typedef struct {
    uint32_t number; /**< Lutron area or zone number. */
    char id[ROOM_CONFIG_HUE_ID_SIZE]; /**< Hue: the grouped light or the light. */
    char source_id[ROOM_CONFIG_HUE_ID_SIZE]; /**< Hue group: its room or zone resource. */
    bool is_hue_zone; /**< Hue group: a zone rather than a room. */
    bool is_hue_group; /**< Hue item: a whole room or zone (a grouped light). */
    char name[SMART_HOME_ROOM_NAME_SIZE];
    char detail[SMART_HOME_ROOM_NAME_SIZE]; /**< Parent area, load type or kind. */
} SmartHomeRoomEntry;

/** A fetched list. */
typedef struct {
    SmartHomeRoomEntry* entries;
    size_t count;
    size_t capacity;
    bool is_loading;
    bool is_ok;
    char error[SMART_HOME_ROOM_ERROR_SIZE];
} SmartHomeRoomList;

/** The item being looked at: its status, read or being read. */
typedef struct {
    bool is_loading; /**< Reading the status, or indicating. */
    bool is_indicating; /**< Flashing the light or jogging the shade. */
    bool is_known; /**< @ref status holds the status; else the error, if any. */
    char status[SMART_HOME_ROOM_NAME_SIZE]; /**< "On, 45%", "30% open", or why it failed. */
} SmartHomeRoomDevice;

typedef struct SmartHomeRoom SmartHomeRoom;

/** Called from the worker thread when a list has been fetched. */
typedef void (*SmartHomeRoomCallback)(void* context);

SmartHomeRoom* smart_home_room_alloc(SmartHomeRoomCallback callback, void* context);

/** Stops and waits for the worker. */
void smart_home_room_free(SmartHomeRoom* instance);

/** The room being edited; load it with smart_home_room_load_config(). */
RoomConfig* smart_home_room_get_config(SmartHomeRoom* instance);

/** Read room.json (writing the default if missing); false if it is broken. */
bool smart_home_room_load_config(SmartHomeRoom* instance, FuriString* error);

/** Write room.json. */
bool smart_home_room_save_config(SmartHomeRoom* instance);

/** The symbol being edited; the room is held with one symbol per target. */
size_t smart_home_room_get_target(const SmartHomeRoom* instance);
void smart_home_room_set_target(SmartHomeRoom* instance, size_t target);

/** Whether the symbol being edited is a shade: browsing lists shades, else lights. */
bool smart_home_room_is_shade_target(const SmartHomeRoom* instance);

/** The source being browsed. */
SmartHomeRoomSource smart_home_room_get_source(const SmartHomeRoom* instance);

/** Whether a source is paired. */
bool smart_home_room_is_paired(SmartHomeRoomSource source);

/** Start fetching the areas (Lutron) or rooms and zones (Hue) of a source. */
void smart_home_room_load_groups(SmartHomeRoom* instance, SmartHomeRoomSource source);

/** Start fetching the zones or lights of one entry of the group list. */
void smart_home_room_load_items(SmartHomeRoom* instance, size_t group);

/** Ask the worker to stop; returns at once. */
void smart_home_room_cancel(SmartHomeRoom* instance);

/** The group list and the item list; read only after AppEventRoomCatalogDone. */
const SmartHomeRoomList* smart_home_room_get_groups(const SmartHomeRoom* instance);
const SmartHomeRoomList* smart_home_room_get_items(const SmartHomeRoom* instance);

/**
 * @brief The group of the group list last opened from this source, kept while
 * the settings are open, so browsing again starts there.
 *
 * @return its index in the group list, or -1
 */
int smart_home_room_get_last_group(const SmartHomeRoom* instance);

/** The group whose items are listed. */
const SmartHomeRoomEntry* smart_home_room_get_group(const SmartHomeRoom* instance);

/** Look at one item of the item list: start reading its status. */
void smart_home_room_select_item(SmartHomeRoom* instance, size_t item);

/** The item looked at last (0 after the item list is loaded). */
size_t smart_home_room_get_selected_item(const SmartHomeRoom* instance);

/** Flash the selected light, or jog the shade, then read its status again. */
void smart_home_room_indicate(SmartHomeRoom* instance);

/** The selected item's status; read only after AppEventRoomCatalogDone. */
const SmartHomeRoomDevice* smart_home_room_get_device(const SmartHomeRoom* instance);

/** Whether an item of the item list is in the symbol being edited. */
bool smart_home_room_item_is_added(SmartHomeRoom* instance, size_t item);

/**
 * @brief Add or remove an item of the item list, and save.
 *
 * @return false if it could not be added (the symbol is full) or saving failed
 */
bool smart_home_room_toggle_item(SmartHomeRoom* instance, size_t item);

#ifdef __cplusplus
}
#endif
