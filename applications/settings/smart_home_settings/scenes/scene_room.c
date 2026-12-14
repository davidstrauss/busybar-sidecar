#include "scene_room_view.h"

// Room devices: one row for each symbol of the room screen, set to some
// devices or left unset (an unset symbol is not on the screen). Every change
// is saved at once; the room screen reads the file when it starts.

#define SCENE_ROOM_INDEX_START_OVER (1000U)
#define SCENE_ROOM_INDEX_FRONT_OFF  (1001U)
#define SCENE_ROOM_TEXT_SIZE        (48)

typedef enum {
    SceneRoomEventClicked = AppEventSceneEventsStart,
} SceneRoomEvent;

typedef struct {
    SceneRoomView view;
    _Atomic uint32_t clicked;
    bool is_broken;
} SmartHomeSceneRoom;

static SmartHomeSceneRoom* scene_room_data(SmartHomeSettings* app, SceneId id) {
    return scene_manager_get_scene_data(app->scene_manager, id);
}

static void scene_room_click(SmartHomeSettings* app, SceneId id, uint32_t index) {
    scene_room_data(app, id)->clicked = index;
    smart_home_settings_send_custom_event(app, SceneRoomEventClicked);
}

static RoomTarget* scene_room_target(SmartHomeSettings* app) {
    RoomConfig* config = smart_home_room_get_config(app->room);
    return &config->targets[smart_home_room_get_target(app->room)];
}

// "Not set", the one device's name, or how many there are.
static void scene_room_devices_text(char* out, size_t size, const RoomTarget* target) {
    const size_t count = room_config_get_device_count(target);
    const char* name = NULL;
    if(target->zone_count == 1) {
        name = target->zone_names[0];
    } else if(target->hue_count == 1) {
        name = target->hue_names[0];
    }

    if(count == 0) {
        snprintf(out, size, "Not set");
    } else if((count == 1) && (name != NULL) && (name[0] != '\0')) {
        snprintf(out, size, "%s", name);
    } else {
        snprintf(out, size, "%u device%s", (unsigned)count, (count == 1) ? "" : "s");
    }
}

static void scene_room_save(SmartHomeSettings* app) {
    if(!smart_home_room_save_config(app->room)) {
        FURI_LOG_E("SmartHomeRoom", "Saving room.json failed");
    }
}

static void scene_room_pop_location(SmartHomeSettings* app) {
    with_gui(app->gui, { nav_bar_pop_location(app->back_nav_bar); });
}

// Symbols

static void scene_room_list_item_callback(uint32_t index, void* context) {
    scene_room_click(context, SceneIdRoom, index);
}

static void scene_room_list_fill(SmartHomeSettings* app, SmartHomeSceneRoom* scene) {
    const RoomConfig* config = smart_home_room_get_config(app->room);
    const uint32_t selected = scene_room_view_get_selected(&scene->view);
    char text[SCENE_ROOM_TEXT_SIZE];

    scene_room_view_begin_menu(app, &scene->view);
    if(scene->is_broken) {
        scene_room_view_add(
            app,
            &scene->view,
            "Start over",
            "room.json cannot be read",
            SCENE_ROOM_INDEX_START_OVER,
            scene_room_list_item_callback);
    } else {
        for(size_t i = 0; i < config->target_count; ++i) {
            scene_room_devices_text(text, sizeof(text), &config->targets[i]);
            scene_room_view_add(
                app,
                &scene->view,
                room_config_get_icon_label(config->targets[i].icon),
                text,
                i,
                scene_room_list_item_callback);
        }
        scene_room_view_add(
            app,
            &scene->view,
            "Front display",
            room_config_get_front_off_label(config->front_off),
            SCENE_ROOM_INDEX_FRONT_OFF,
            scene_room_list_item_callback);
    }
    scene_room_view_end_menu(app, &scene->view, selected);
}

static void scene_room_list_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoom* scene = scene_room_data(app, SceneIdRoom);
    memset(&scene->view, 0, sizeof(scene->view));

    FuriString* error = furi_string_alloc();
    scene->is_broken = !smart_home_room_load_config(app->room, error);
    if(scene->is_broken) {
        FURI_LOG_W("SmartHomeRoom", "%s", furi_string_get_cstr(error));
    }
    furi_string_free(error);

    scene_room_list_fill(app, scene);
}

static void scene_room_list_on_exit(void* context) {
    SmartHomeSettings* app = context;
    scene_room_view_clear(app, &scene_room_data(app, SceneIdRoom)->view);
}

static bool scene_room_list_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoom* scene = scene_room_data(app, SceneIdRoom);
    RoomConfig* config = smart_home_room_get_config(app->room);
    bool consumed = false;

    if((event->type == SceneManagerEventTypeCustom) && (event->event == SceneRoomEventClicked)) {
        const uint32_t clicked = scene->clicked;
        if(clicked == SCENE_ROOM_INDEX_START_OVER) {
            memset(config, 0, sizeof(RoomConfig));
            static const uint32_t kelvins[] = {2200, 2700, 3000, 3500, 4000, 5000, 6500};
            memcpy(config->kelvins, kelvins, sizeof(kelvins));
            config->kelvin_count = COUNT_OF(kelvins);
            config->idle_seconds = 30;
            config->front_off = RoomFrontOffDark;
            room_config_spread(config);
            scene_room_save(app);
            scene->is_broken = false;
            scene_room_list_fill(app, scene);
        } else if(clicked == SCENE_ROOM_INDEX_FRONT_OFF) {
            config->front_off = (RoomFrontOff)((config->front_off + 1) % RoomFrontOffCount);
            scene_room_save(app);
            scene_room_list_fill(app, scene);
        } else if(clicked < config->target_count) {
            smart_home_room_set_target(app->room, clicked);
            with_gui(app->gui, {
                nav_bar_push_location(
                    app->back_nav_bar,
                    smart_home_room_is_shade_target(app->room) ? "SHADE" : "LIGHTS");
            });
            scene_manager_next_scene(app->scene_manager, SceneIdRoomDevices);
        }
        consumed = true;
    } else if(event->type == SceneManagerEventTypeBack) {
        scene_room_pop_location(app);
    }

    return consumed;
}

const Scene smart_home_scene_room = {
    .enter_callback = scene_room_list_on_enter,
    .exit_callback = scene_room_list_on_exit,
    .event_callback = scene_room_list_on_event,
    .data_size = sizeof(SmartHomeSceneRoom),
};

// Devices of one symbol: browse for more, or select one to remove it. A shade
// takes Lutron shades; a light takes Lutron and Hue lights.

#define SCENE_ROOM_DEVICES_ADD_LUTRON (1000U)
#define SCENE_ROOM_DEVICES_ADD_HUE    (1001U)
#define SCENE_ROOM_DEVICES_HUE_BASE   (100U)

static void scene_room_devices_item_callback(uint32_t index, void* context) {
    scene_room_click(context, SceneIdRoomDevices, index);
}

static void scene_room_devices_fill(SmartHomeSettings* app, SmartHomeSceneRoom* scene) {
    const RoomTarget* target = scene_room_target(app);
    const bool is_shade = smart_home_room_is_shade_target(app->room);
    const uint32_t selected = scene_room_view_get_selected(&scene->view);
    char text[SCENE_ROOM_TEXT_SIZE];

    scene_room_view_begin_menu(app, &scene->view);
    scene_room_view_add(
        app,
        &scene->view,
        is_shade ? "Browse Lutron shades" : "Browse Lutron lights",
        smart_home_room_is_paired(SmartHomeRoomSourceLutron) ? NULL : "Pair a processor first",
        SCENE_ROOM_DEVICES_ADD_LUTRON,
        scene_room_devices_item_callback);
    if(!is_shade) {
        scene_room_view_add(
            app,
            &scene->view,
            "Browse Hue lights",
            smart_home_room_is_paired(SmartHomeRoomSourceHue) ? NULL : "Pair a bridge first",
            SCENE_ROOM_DEVICES_ADD_HUE,
            scene_room_devices_item_callback);
    }

    for(size_t i = 0; i < target->zone_count; ++i) {
        const char* name = target->zone_names[i];
        if(name[0] == '\0') {
            snprintf(text, sizeof(text), "Lutron zone %lu", target->zones[i]);
            name = text;
        }
        scene_room_view_add(
            app,
            &scene->view,
            name,
            "Lutron: select to remove",
            i,
            scene_room_devices_item_callback);
    }
    for(size_t i = 0; i < target->hue_count; ++i) {
        const char* name = (target->hue_names[i][0] != '\0') ? target->hue_names[i] : "Hue light";
        scene_room_view_add(
            app,
            &scene->view,
            name,
            "Hue: select to remove",
            SCENE_ROOM_DEVICES_HUE_BASE + i,
            scene_room_devices_item_callback);
    }
    scene_room_view_end_menu(app, &scene->view, selected);
}

static void scene_room_devices_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoom* scene = scene_room_data(app, SceneIdRoomDevices);
    memset(&scene->view, 0, sizeof(scene->view));
    scene_room_devices_fill(app, scene);
}

static void scene_room_devices_on_exit(void* context) {
    SmartHomeSettings* app = context;
    scene_room_view_clear(app, &scene_room_data(app, SceneIdRoomDevices)->view);
}

static void scene_room_devices_browse(SmartHomeSettings* app, SmartHomeRoomSource source) {
    if(!smart_home_room_is_paired(source)) {
        return;
    }
    if(!smart_home_settings_check_wifi_connectivity(app)) {
        return;
    }
    smart_home_room_load_groups(app->room, source);
    with_gui(app->gui, {
        nav_bar_push_location(
            app->back_nav_bar, (source == SmartHomeRoomSourceLutron) ? "LUTRON" : "HUE");
    });
    scene_manager_next_scene(app->scene_manager, SceneIdRoomGroups);
}

static bool scene_room_devices_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoom* scene = scene_room_data(app, SceneIdRoomDevices);
    RoomTarget* target = scene_room_target(app);
    bool consumed = false;

    if((event->type == SceneManagerEventTypeCustom) && (event->event == SceneRoomEventClicked)) {
        const uint32_t clicked = scene->clicked;
        if(clicked == SCENE_ROOM_DEVICES_ADD_LUTRON) {
            scene_room_devices_browse(app, SmartHomeRoomSourceLutron);
        } else if(clicked == SCENE_ROOM_DEVICES_ADD_HUE) {
            scene_room_devices_browse(app, SmartHomeRoomSourceHue);
        } else {
            bool is_removed = false;
            if(clicked < target->zone_count) {
                is_removed = room_config_remove_zone(target, target->zones[clicked]);
            } else if(
                (clicked >= SCENE_ROOM_DEVICES_HUE_BASE) &&
                (clicked - SCENE_ROOM_DEVICES_HUE_BASE < target->hue_count)) {
                char id[ROOM_CONFIG_HUE_ID_SIZE];
                strlcpy(id, target->hue[clicked - SCENE_ROOM_DEVICES_HUE_BASE], sizeof(id));
                is_removed = room_config_remove_hue(target, id);
            }
            if(is_removed) {
                scene_room_save(app);
                scene_room_devices_fill(app, scene);
            }
        }
        consumed = true;
    } else if(event->type == SceneManagerEventTypeBack) {
        scene_room_pop_location(app);
    }

    return consumed;
}

const Scene smart_home_scene_room_devices = {
    .enter_callback = scene_room_devices_on_enter,
    .exit_callback = scene_room_devices_on_exit,
    .event_callback = scene_room_devices_on_event,
    .data_size = sizeof(SmartHomeSceneRoom),
};
