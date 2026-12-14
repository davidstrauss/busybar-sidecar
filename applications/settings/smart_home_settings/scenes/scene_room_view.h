#pragma once

#include "../smart_home_settings_i.h"

#include <gui/modules/status_view.h>
#include <gui/modules/submenu.h>

/** Either a status (loading, error) or a menu, on both displays. */
typedef struct {
    StatusView* statuses[GuiDisplayIdMax];
    Submenu* submenus[GuiDisplayIdMax];
} SceneRoomView;

/** Before a device that is in the symbol; the menu font has no check mark. */
#define SCENE_ROOM_CHECK "√"
/** Before a row that adds devices. */
#define SCENE_ROOM_PLUS  "+"

/** The icon of a status. */
typedef enum {
    SceneRoomStatusBusy, /**< A spinner. */
    SceneRoomStatusError, /**< Something is wrong or missing. */
    SceneRoomStatusDone, /**< A check mark: it worked. */
} SceneRoomStatus;

void scene_room_view_clear(SmartHomeSettings* app, SceneRoomView* view);

void scene_room_view_show_status(
    SmartHomeSettings* app,
    SceneRoomView* view,
    SceneRoomStatus kind,
    const char* front_text,
    const char* back_text,
    const char* auxiliary_text);

/** Start a menu, replacing what is shown. */
void scene_room_view_begin_menu(SmartHomeSettings* app, SceneRoomView* view);

/** Add an item to both displays; the callback is set on the back display only. */
void scene_room_view_add(
    SmartHomeSettings* app,
    SceneRoomView* view,
    const char* primary,
    const char* auxiliary,
    uint32_t index,
    SubmenuItemCallback callback);

/** Finish the menu, selecting the item whose index is @p selected (if any). */
void scene_room_view_end_menu(SmartHomeSettings* app, SceneRoomView* view, uint32_t selected);

/** Index given to the selected item, 0 when no menu is shown. */
uint32_t scene_room_view_get_selected(SceneRoomView* view);
