#include "scene_room_view.h"

static Widget* scene_room_view_window(SmartHomeSettings* app, GuiDisplayId display) {
    return (display == GuiDisplayIdFront) ? app->front_scene_window : app->back_scene_window;
}

void scene_room_view_clear(SmartHomeSettings* app, SceneRoomView* view) {
    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            if(view->statuses[display] != NULL) {
                status_view_free(view->statuses[display]);
                view->statuses[display] = NULL;
            }
            if(view->submenus[display] != NULL) {
                submenu_free(view->submenus[display]);
                view->submenus[display] = NULL;
            }
        }
    });
}

void scene_room_view_show_status(
    SmartHomeSettings* app,
    SceneRoomView* view,
    SceneRoomStatus kind,
    const char* front_text,
    const char* back_text,
    const char* auxiliary_text) {
    static const char* const icons[][GuiDisplayIdMax] = {
        [SceneRoomStatusBusy] =
            {
                [GuiDisplayIdFront] = SHARED_ANIM_PATH("spinner_front_8x8.anim"),
                [GuiDisplayIdBack] = SHARED_ANIM_PATH("spinner_back_16x16.anim"),
            },
        [SceneRoomStatusError] =
            {
                [GuiDisplayIdFront] = SHARED_IMG_PATH("error_front_8x8.image"),
                [GuiDisplayIdBack] = SHARED_IMG_PATH("error_back_11x11.image"),
            },
        [SceneRoomStatusDone] =
            {
                [GuiDisplayIdFront] = SHARED_IMG_PATH("checkmark_front_8x8.image"),
                [GuiDisplayIdBack] = SHARED_IMG_PATH("checkmark_back_11x11.image"),
            },
    };
    furi_check(kind < COUNT_OF(icons));
    const bool is_busy = (kind == SceneRoomStatusBusy);

    scene_room_view_clear(app, view);

    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            StatusView* status = status_view_alloc(scene_room_view_window(app, display));
            status_view_set_icon(status, icons[kind][display], is_busy);
            status_view_set_primary_text(
                status, (display == GuiDisplayIdFront) ? front_text : back_text);
            view->statuses[display] = status;
        }
        if(auxiliary_text != NULL) {
            status_view_set_auxiliary_text(view->statuses[GuiDisplayIdBack], auxiliary_text);
        }
    });
}

void scene_room_view_begin_menu(SmartHomeSettings* app, SceneRoomView* view) {
    scene_room_view_clear(app, view);

    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            view->submenus[display] = submenu_alloc(scene_room_view_window(app, display));
        }
        widget_set_scrollbar_enabled(submenu_get_base(view->submenus[GuiDisplayIdBack]), true);
    });
}

void scene_room_view_add(
    SmartHomeSettings* app,
    SceneRoomView* view,
    const char* primary,
    const char* auxiliary,
    uint32_t index,
    SubmenuItemCallback callback) {
    const char* aux = ((auxiliary != NULL) && (auxiliary[0] != '\0')) ? auxiliary : NULL;

    with_gui(app->gui, {
        // The front display has room for one line: the sub-label goes on the back only.
        submenu_add_item(view->submenus[GuiDisplayIdFront], primary, NULL, index, NULL, app);
        submenu_add_item(view->submenus[GuiDisplayIdBack], primary, aux, index, callback, app);
    });
}

void scene_room_view_end_menu(SmartHomeSettings* app, SceneRoomView* view, uint32_t selected) {
    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            submenu_set_selected_item_index(view->submenus[display], selected);
        }
    });
}

uint32_t scene_room_view_get_selected(SceneRoomView* view) {
    return (view->submenus[GuiDisplayIdBack] != NULL) ?
               submenu_get_selected_item_index(view->submenus[GuiDisplayIdBack]) :
               0;
}
