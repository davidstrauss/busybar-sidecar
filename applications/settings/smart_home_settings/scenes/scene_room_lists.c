#include "scene_room_view.h"

// What a source offers: its groups (Lutron areas, Hue rooms and zones), then
// the devices of one group, each added to or removed from the symbol being
// edited when selected.

typedef enum {
    SceneRoomListsEventClicked = AppEventSceneEventsStart,
} SceneRoomListsEvent;

typedef struct {
    SceneRoomView view;
    _Atomic uint32_t clicked;
    bool is_restored; /**< Groups: the last group has been selected. */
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
        scene_room_view_show_status(app, view, true, "Loading", loading_text, NULL);
    } else if(!list->is_ok) {
        scene_room_view_show_status(app, view, false, "Failed", list->error, NULL);
    } else if(list->count == 0) {
        scene_room_view_show_status(app, view, false, "Empty", empty_text, NULL);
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

    const uint32_t selected = scene_room_view_get_selected(&scene->view);
    scene_room_view_begin_menu(app, &scene->view);
    for(size_t i = 0; i < list->count; ++i) {
        const bool is_added = smart_home_room_item_is_added(app->room, i);
        scene_room_view_add(
            app,
            &scene->view,
            list->entries[i].name,
            is_added ? "Added: select to remove" : list->entries[i].detail,
            i,
            scene_room_items_item_callback);
    }
    scene_room_view_end_menu(app, &scene->view, selected);
}

static void scene_room_items_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoomList* scene = scene_room_lists_data(app, SceneIdRoomItems);
    memset(&scene->view, 0, sizeof(scene->view));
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
                if(!smart_home_room_toggle_item(app->room, scene->clicked)) {
                    FURI_LOG_W("SmartHomeRoom", "The symbol is full or saving failed");
                }
                scene_room_items_show(app, scene);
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
