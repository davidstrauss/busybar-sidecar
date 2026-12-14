#include "scene_room_view.h"

// What a source offers: its groups (Lutron areas, Hue rooms and zones), then
// the devices of one group, then one device: add it to (or remove it from)
// the symbol being edited, see its status, or have it show itself.

#define SCENE_ROOM_LISTS_TEXT_SIZE  (48)
#define SCENE_ROOM_LISTS_CONFIRM_MS (1200U)

typedef enum {
    SceneRoomListsEventClicked = AppEventSceneEventsStart,
    SceneRoomListsEventConfirmShown,
} SceneRoomListsEvent;

typedef struct {
    SceneRoomView view;
    _Atomic uint32_t clicked;
    bool is_restored; /**< Groups and items: the last one opened has been selected. */
    FuriTimer* timer; /**< Device: how long the confirmation shows. */
    bool is_confirming; /**< Device: the confirmation is shown. */
    bool is_saved; /**< Device: the change was saved. */
} SmartHomeSceneRoomList;

static SmartHomeSceneRoomList* scene_room_lists_data(SmartHomeSettings* app, SceneId id) {
    return scene_manager_get_scene_data(app->scene_manager, id);
}

static bool scene_room_lists_is_lutron(SmartHomeSettings* app) {
    return smart_home_room_get_source(app->room) == SmartHomeRoomSourceLutron;
}

// Shows the spinner or the error of a list; returns true if it is ready to show.
static bool scene_room_lists_show_state(
    SmartHomeSettings* app,
    SceneRoomView* view,
    const SmartHomeRoomList* list,
    const char* loading_text,
    const char* empty_text) {
    if(list->is_loading) {
        scene_room_view_show_status(app, view, SceneRoomStatusBusy, "Loading", loading_text, NULL);
    } else if(!list->is_ok) {
        scene_room_view_show_status(app, view, SceneRoomStatusError, "Failed", list->error, NULL);
    } else if(list->count == 0) {
        scene_room_view_show_status(app, view, SceneRoomStatusError, "Empty", empty_text, NULL);
    } else {
        return true;
    }
    return false;
}

static void scene_room_lists_pop_location(SmartHomeSettings* app) {
    with_gui(app->gui, { nav_bar_pop_location(app->back_nav_bar); });
}

// Groups

static void scene_room_groups_item_callback(uint32_t index, void* context) {
    SmartHomeSettings* app = context;
    scene_room_lists_data(app, SceneIdRoomGroups)->clicked = index;
    smart_home_settings_send_custom_event(app, SceneRoomListsEventClicked);
}

static void scene_room_groups_show(SmartHomeSettings* app, SmartHomeSceneRoomList* scene) {
    const SmartHomeRoomList* list = smart_home_room_get_groups(app->room);
    const bool is_lutron = scene_room_lists_is_lutron(app);

    if(!scene_room_lists_show_state(
           app,
           &scene->view,
           list,
           is_lutron ? "Reading the processor's areas" : "Reading the bridge's rooms",
           !is_lutron                                 ? "No rooms or zones with lights" :
           smart_home_room_is_shade_target(app->room) ? "No areas with shades" :
                                                        "No areas with lights")) {
        return;
    }

    // The first time the list is shown, start at the group last opened.
    uint32_t selected = scene_room_view_get_selected(&scene->view);
    if(!scene->is_restored) {
        const int last = smart_home_room_get_last_group(app->room);
        selected = (last >= 0) ? (uint32_t)last : 0;
        scene->is_restored = true;
    }
    scene_room_view_begin_menu(app, &scene->view);
    for(size_t i = 0; i < list->count; ++i) {
        scene_room_view_add(
            app,
            &scene->view,
            list->entries[i].name,
            list->entries[i].detail,
            i,
            scene_room_groups_item_callback);
    }
    scene_room_view_end_menu(app, &scene->view, selected);
}

static void scene_room_groups_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoomList* scene = scene_room_lists_data(app, SceneIdRoomGroups);
    memset(&scene->view, 0, sizeof(scene->view));
    scene->is_restored = false;
    scene_room_groups_show(app, scene);
}

static void scene_room_groups_on_exit(void* context) {
    SmartHomeSettings* app = context;
    scene_room_view_clear(app, &scene_room_lists_data(app, SceneIdRoomGroups)->view);
}

static bool scene_room_groups_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoomList* scene = scene_room_lists_data(app, SceneIdRoomGroups);
    bool consumed = false;

    if(event->type == SceneManagerEventTypeCustom) {
        if(event->event == AppEventRoomCatalogDone) {
            scene_room_groups_show(app, scene);
            consumed = true;
        } else if(event->event == SceneRoomListsEventClicked) {
            const SmartHomeRoomList* list = smart_home_room_get_groups(app->room);
            if(!list->is_loading && (scene->clicked < list->count)) {
                smart_home_room_load_items(app->room, scene->clicked);
                with_gui(app->gui, {
                    nav_bar_push_location(
                        app->back_nav_bar,
                        smart_home_room_is_shade_target(app->room) ? "SHADES" : "LIGHTS");
                });
                scene_manager_next_scene(app->scene_manager, SceneIdRoomItems);
            }
            consumed = true;
        }
    } else if(event->type == SceneManagerEventTypeBack) {
        smart_home_room_cancel(app->room);
        scene_room_lists_pop_location(app);
    }

    return consumed;
}

const Scene smart_home_scene_room_groups = {
    .enter_callback = scene_room_groups_on_enter,
    .exit_callback = scene_room_groups_on_exit,
    .event_callback = scene_room_groups_on_event,
    .data_size = sizeof(SmartHomeSceneRoomList),
};

// Items of one group

static void scene_room_items_item_callback(uint32_t index, void* context) {
    SmartHomeSettings* app = context;
    scene_room_lists_data(app, SceneIdRoomItems)->clicked = index;
    smart_home_settings_send_custom_event(app, SceneRoomListsEventClicked);
}

static void scene_room_items_show(SmartHomeSettings* app, SmartHomeSceneRoomList* scene) {
    const SmartHomeRoomList* list = smart_home_room_get_items(app->room);
    const bool is_shades = smart_home_room_is_shade_target(app->room);

    if(!scene_room_lists_show_state(
           app,
           &scene->view,
           list,
           is_shades ? "Reading the shades" : "Reading the lights",
           is_shades ? "No shades in this area" : "No lights here")) {
        return;
    }

    // The first time the list is shown, start at the device last opened.
    uint32_t selected = scene_room_view_get_selected(&scene->view);
    if(!scene->is_restored) {
        selected = smart_home_room_get_selected_item(app->room);
        scene->is_restored = true;
    }
    char name[SCENE_ROOM_LISTS_TEXT_SIZE];
    scene_room_view_begin_menu(app, &scene->view);
    for(size_t i = 0; i < list->count; ++i) {
        const bool is_added = smart_home_room_item_is_added(app->room, i);
        snprintf(
            name,
            sizeof(name),
            "%s%s",
            is_added ? SCENE_ROOM_CHECK " " : "",
            list->entries[i].name);
        scene_room_view_add(
            app,
            &scene->view,
            name,
            is_added ? "Added" : list->entries[i].detail,
            i,
            scene_room_items_item_callback);
    }
    scene_room_view_end_menu(app, &scene->view, selected);
}

static void scene_room_items_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoomList* scene = scene_room_lists_data(app, SceneIdRoomItems);
    memset(&scene->view, 0, sizeof(scene->view));
    scene->is_restored = false;
    scene_room_items_show(app, scene);
}

static void scene_room_items_on_exit(void* context) {
    SmartHomeSettings* app = context;
    scene_room_view_clear(app, &scene_room_lists_data(app, SceneIdRoomItems)->view);
}

static bool scene_room_items_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoomList* scene = scene_room_lists_data(app, SceneIdRoomItems);
    bool consumed = false;

    if(event->type == SceneManagerEventTypeCustom) {
        if(event->event == AppEventRoomCatalogDone) {
            scene_room_items_show(app, scene);
            consumed = true;
        } else if(event->event == SceneRoomListsEventClicked) {
            const SmartHomeRoomList* list = smart_home_room_get_items(app->room);
            if(!list->is_loading && (scene->clicked < list->count)) {
                smart_home_room_select_item(app->room, scene->clicked);
                with_gui(app->gui, { nav_bar_push_location(app->back_nav_bar, "DEVICE"); });
                scene_manager_next_scene(app->scene_manager, SceneIdRoomDevice);
            }
            consumed = true;
        }
    } else if(event->type == SceneManagerEventTypeBack) {
        smart_home_room_cancel(app->room);
        scene_room_lists_pop_location(app);
    }

    return consumed;
}

const Scene smart_home_scene_room_items = {
    .enter_callback = scene_room_items_on_enter,
    .exit_callback = scene_room_items_on_exit,
    .event_callback = scene_room_items_on_event,
    .data_size = sizeof(SmartHomeSceneRoomList),
};

// One device: add or remove it, its status, and have it show itself.

typedef enum {
    SceneRoomDeviceIndexConfirm,
    SceneRoomDeviceIndexStatus,
    SceneRoomDeviceIndexIndicate,
} SceneRoomDeviceIndex;

static void scene_room_device_item_callback(uint32_t index, void* context) {
    SmartHomeSettings* app = context;
    scene_room_lists_data(app, SceneIdRoomDevice)->clicked = index;
    smart_home_settings_send_custom_event(app, SceneRoomListsEventClicked);
}

static void scene_room_device_timer_callback(void* context) {
    smart_home_settings_send_custom_event(context, SceneRoomListsEventConfirmShown);
}

static const char* scene_room_device_symbol(SmartHomeSettings* app) {
    const RoomConfig* config = smart_home_room_get_config(app->room);
    return room_config_get_icon_label(config->targets[smart_home_room_get_target(app->room)].icon);
}

static void scene_room_device_show(SmartHomeSettings* app, SmartHomeSceneRoomList* scene) {
    const SmartHomeRoomList* list = smart_home_room_get_items(app->room);
    const size_t item = smart_home_room_get_selected_item(app->room);
    const SmartHomeRoomDevice* device = smart_home_room_get_device(app->room);
    const bool is_shade = smart_home_room_is_shade_target(app->room);
    const bool is_added = smart_home_room_item_is_added(app->room, item);
    char confirm[SCENE_ROOM_LISTS_TEXT_SIZE];
    snprintf(
        confirm,
        sizeof(confirm),
        "%s %s",
        is_added ? "Remove from" : "Add to",
        scene_room_device_symbol(app));

    const char* status = device->status;
    const char* status_detail = device->is_known ? "Now" : "Select to try again";
    if(device->is_loading && !device->is_indicating) {
        status = "Reading";
        status_detail = "Its status";
    } else if(status[0] == '\0') {
        status = "Status unknown";
    }

    const char* indicate_detail = NULL;
    if(device->is_indicating) {
        indicate_detail = is_shade ? "Jogging" : "Flashing";
    }

    const uint32_t selected = scene_room_view_get_selected(&scene->view);
    scene_room_view_begin_menu(app, &scene->view);
    scene_room_view_add(
        app,
        &scene->view,
        confirm,
        list->entries[item].name,
        SceneRoomDeviceIndexConfirm,
        scene_room_device_item_callback);
    scene_room_view_add(
        app,
        &scene->view,
        status,
        status_detail,
        SceneRoomDeviceIndexStatus,
        scene_room_device_item_callback);
    scene_room_view_add(
        app,
        &scene->view,
        is_shade ? "Jog the shade" : "Flash the light",
        indicate_detail,
        SceneRoomDeviceIndexIndicate,
        scene_room_device_item_callback);
    scene_room_view_end_menu(app, &scene->view, selected);
}

static void scene_room_device_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoomList* scene = scene_room_lists_data(app, SceneIdRoomDevice);
    memset(&scene->view, 0, sizeof(scene->view));
    scene->is_confirming = false;
    scene->timer = furi_timer_alloc(scene_room_device_timer_callback, FuriTimerTypeOnce, app);
    scene_room_device_show(app, scene);
}

static void scene_room_device_on_exit(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoomList* scene = scene_room_lists_data(app, SceneIdRoomDevice);
    furi_timer_stop(scene->timer);
    furi_timer_free(scene->timer);
    scene->timer = NULL;
    scene_room_view_clear(app, &scene->view);
}

// Add or remove, then say so for a moment.
static void scene_room_device_confirm(SmartHomeSettings* app, SmartHomeSceneRoomList* scene) {
    const size_t item = smart_home_room_get_selected_item(app->room);
    const bool was_added = smart_home_room_item_is_added(app->room, item);
    char text[SCENE_ROOM_LISTS_TEXT_SIZE];

    scene->is_saved = smart_home_room_toggle_item(app->room, item);
    if(scene->is_saved) {
        snprintf(
            text,
            sizeof(text),
            "%s %s",
            was_added ? "Removed from" : "Added to",
            scene_room_device_symbol(app));
        scene_room_view_show_status(
            app, &scene->view, SceneRoomStatusDone, was_added ? "Removed" : "Added", text, NULL);
    } else {
        scene_room_view_show_status(
            app,
            &scene->view,
            SceneRoomStatusError,
            "Not saved",
            "The symbol is full, or saving failed",
            NULL);
    }
    scene->is_confirming = true;
    furi_timer_start(scene->timer, furi_ms_to_ticks(SCENE_ROOM_LISTS_CONFIRM_MS));
}

static bool scene_room_device_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoomList* scene = scene_room_lists_data(app, SceneIdRoomDevice);
    const SmartHomeRoomDevice* device = smart_home_room_get_device(app->room);
    bool consumed = false;

    if(event->type == SceneManagerEventTypeCustom) {
        consumed = true;
        if(event->event == AppEventRoomCatalogDone) {
            if(!scene->is_confirming) {
                scene_room_device_show(app, scene);
            }
        } else if(event->event == SceneRoomListsEventConfirmShown) {
            scene->is_confirming = false;
            if(scene->is_saved) {
                // Back to the list, which shows the change.
                scene_room_lists_pop_location(app);
                scene_manager_previous_scene(app->scene_manager);
            } else {
                scene_room_device_show(app, scene);
            }
        } else if((event->event == SceneRoomListsEventClicked) && !scene->is_confirming) {
            switch(scene->clicked) {
            case SceneRoomDeviceIndexConfirm:
                scene_room_device_confirm(app, scene);
                break;
            case SceneRoomDeviceIndexStatus:
                if(!device->is_loading) {
                    smart_home_room_select_item(
                        app->room, smart_home_room_get_selected_item(app->room));
                    scene_room_device_show(app, scene);
                }
                break;
            case SceneRoomDeviceIndexIndicate:
                if(!device->is_loading) {
                    smart_home_room_indicate(app->room);
                    scene_room_device_show(app, scene);
                }
                break;
            default:
                break;
            }
        }
    } else if(event->type == SceneManagerEventTypeBack) {
        // A flash or jog in progress still finishes, putting the device back.
        furi_timer_stop(scene->timer);
        scene_room_lists_pop_location(app);
    }

    return consumed;
}

const Scene smart_home_scene_room_device = {
    .enter_callback = scene_room_device_on_enter,
    .exit_callback = scene_room_device_on_exit,
    .event_callback = scene_room_device_on_event,
    .data_size = sizeof(SmartHomeSceneRoomList),
};
