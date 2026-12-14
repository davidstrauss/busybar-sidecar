#include "scene_room_view.h"

// The room screen's editor: its symbols, one symbol, and the devices of one
// symbol. Every change is saved at once; the room screen reads the file when
// it starts.

#define SCENE_ROOM_INDEX_ADD        (1000U)
#define SCENE_ROOM_INDEX_START_OVER (1001U)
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

static void scene_room_count_text(char* out, size_t size, const RoomTarget* target) {
    const size_t count = target->zone_count + target->hue_count;
    if(count == 0) {
        snprintf(out, size, "No devices");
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
            scene_room_count_text(text, sizeof(text), &config->targets[i]);
            scene_room_view_add(
                app,
                &scene->view,
                room_config_get_icon_label(config->targets[i].icon),
                text,
                i,
                scene_room_list_item_callback);
        }
        if(config->target_count < ROOM_CONFIG_TARGETS_MAX) {
            scene_room_view_add(
                app,
                &scene->view,
                "Add a symbol",
                NULL,
                SCENE_ROOM_INDEX_ADD,
                scene_room_list_item_callback);
        }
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

static void scene_room_open_target(SmartHomeSettings* app, size_t target) {
    smart_home_room_set_target(app->room, target);
    with_gui(app->gui, { nav_bar_push_location(app->back_nav_bar, "SYMBOL"); });
    scene_manager_next_scene(app->scene_manager, SceneIdRoomTarget);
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
            config->target_count = 1;
            config->targets[0].icon = RoomIconLamp;
            static const uint32_t kelvins[] = {2200, 2700, 3000, 3500, 4000, 5000, 6500};
            memcpy(config->kelvins, kelvins, sizeof(kelvins));
            config->kelvin_count = COUNT_OF(kelvins);
            config->idle_seconds = 30;
            scene_room_save(app);
            scene->is_broken = false;
            scene_room_list_fill(app, scene);
        } else if(clicked == SCENE_ROOM_INDEX_ADD) {
            if(config->target_count < ROOM_CONFIG_TARGETS_MAX) {
                memset(&config->targets[config->target_count], 0, sizeof(RoomTarget));
                config->targets[config->target_count].icon = RoomIconLamp;
                ++config->target_count;
                scene_room_save(app);
                scene_room_open_target(app, config->target_count - 1);
            }
        } else if(clicked < config->target_count) {
            scene_room_open_target(app, clicked);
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

// One symbol

typedef enum {
    SceneRoomTargetIndexSymbol,
    SceneRoomTargetIndexDevices,
    SceneRoomTargetIndexLeft,
    SceneRoomTargetIndexRight,
    SceneRoomTargetIndexRemove,
} SceneRoomTargetIndex;

static void scene_room_target_item_callback(uint32_t index, void* context) {
    scene_room_click(context, SceneIdRoomTarget, index);
}

static void scene_room_target_fill(SmartHomeSettings* app, SmartHomeSceneRoom* scene) {
    const RoomConfig* config = smart_home_room_get_config(app->room);
    const size_t index = smart_home_room_get_target(app->room);
    const RoomTarget* target = &config->targets[index];
    const uint32_t selected = scene_room_view_get_selected(&scene->view);
    char text[SCENE_ROOM_TEXT_SIZE];

    scene_room_view_begin_menu(app, &scene->view);
    scene_room_view_add(
        app,
        &scene->view,
        room_config_get_icon_label(target->icon),
        "Select for the next symbol",
        SceneRoomTargetIndexSymbol,
        scene_room_target_item_callback);
    scene_room_count_text(text, sizeof(text), target);
    scene_room_view_add(
        app,
        &scene->view,
        "Devices",
        text,
        SceneRoomTargetIndexDevices,
        scene_room_target_item_callback);
    if(index > 0) {
        scene_room_view_add(
            app,
            &scene->view,
            "Move left",
            NULL,
            SceneRoomTargetIndexLeft,
            scene_room_target_item_callback);
    }
    if(index + 1 < config->target_count) {
        scene_room_view_add(
            app,
            &scene->view,
            "Move right",
            NULL,
            SceneRoomTargetIndexRight,
            scene_room_target_item_callback);
    }
    if(config->target_count > 1) {
        scene_room_view_add(
            app,
            &scene->view,
            "Remove this symbol",
            NULL,
            SceneRoomTargetIndexRemove,
            scene_room_target_item_callback);
    }
    scene_room_view_end_menu(app, &scene->view, selected);
}

static void scene_room_target_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoom* scene = scene_room_data(app, SceneIdRoomTarget);
    memset(&scene->view, 0, sizeof(scene->view));
    scene_room_target_fill(app, scene);
}

static void scene_room_target_on_exit(void* context) {
    SmartHomeSettings* app = context;
    scene_room_view_clear(app, &scene_room_data(app, SceneIdRoomTarget)->view);
}

static void scene_room_target_move(SmartHomeSettings* app, size_t from, size_t to) {
    RoomConfig* config = smart_home_room_get_config(app->room);
    const RoomTarget moved = config->targets[from];
    config->targets[from] = config->targets[to];
    config->targets[to] = moved;
    smart_home_room_set_target(app->room, to);
    scene_room_save(app);
}

static bool scene_room_target_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoom* scene = scene_room_data(app, SceneIdRoomTarget);
    RoomConfig* config = smart_home_room_get_config(app->room);
    const size_t index = smart_home_room_get_target(app->room);
    RoomTarget* target = &config->targets[index];
    bool consumed = false;

    if((event->type == SceneManagerEventTypeCustom) && (event->event == SceneRoomEventClicked)) {
        switch(scene->clicked) {
        case SceneRoomTargetIndexSymbol:
            target->icon = (RoomIcon)((target->icon + 1) % RoomIconCount);
            scene_room_save(app);
            scene_room_target_fill(app, scene);
            break;
        case SceneRoomTargetIndexDevices:
            with_gui(app->gui, { nav_bar_push_location(app->back_nav_bar, "DEVICES"); });
            scene_manager_next_scene(app->scene_manager, SceneIdRoomDevices);
            break;
        case SceneRoomTargetIndexLeft:
            if(index > 0) {
                scene_room_target_move(app, index, index - 1);
                scene_room_target_fill(app, scene);
            }
            break;
        case SceneRoomTargetIndexRight:
            if(index + 1 < config->target_count) {
                scene_room_target_move(app, index, index + 1);
                scene_room_target_fill(app, scene);
            }
            break;
        case SceneRoomTargetIndexRemove:
            if(config->target_count > 1) {
                for(size_t i = index; i + 1 < config->target_count; ++i) {
                    config->targets[i] = config->targets[i + 1];
                }
                --config->target_count;
                scene_room_save(app);
                scene_room_pop_location(app);
                scene_manager_previous_scene(app->scene_manager);
            }
            break;
        default:
            break;
        }
        consumed = true;
    } else if(event->type == SceneManagerEventTypeBack) {
        scene_room_pop_location(app);
    }

    return consumed;
}

const Scene smart_home_scene_room_target = {
    .enter_callback = scene_room_target_on_enter,
    .exit_callback = scene_room_target_on_exit,
    .event_callback = scene_room_target_on_event,
    .data_size = sizeof(SmartHomeSceneRoom),
};

// Devices of one symbol: add from a source, or select one to remove it.

#define SCENE_ROOM_DEVICES_ADD_LUTRON (1000U)
#define SCENE_ROOM_DEVICES_ADD_HUE    (1001U)
#define SCENE_ROOM_DEVICES_HUE_BASE   (100U)

static void scene_room_devices_item_callback(uint32_t index, void* context) {
    scene_room_click(context, SceneIdRoomDevices, index);
}

static void scene_room_devices_fill(SmartHomeSettings* app, SmartHomeSceneRoom* scene) {
    const RoomTarget* target = scene_room_target(app);
    const uint32_t selected = scene_room_view_get_selected(&scene->view);
    char text[SCENE_ROOM_TEXT_SIZE];

    scene_room_view_begin_menu(app, &scene->view);
    scene_room_view_add(
        app,
        &scene->view,
        "Add Lutron devices",
        smart_home_room_is_paired(SmartHomeRoomSourceLutron) ? NULL : "Pair a processor first",
        SCENE_ROOM_DEVICES_ADD_LUTRON,
        scene_room_devices_item_callback);
    scene_room_view_add(
        app,
        &scene->view,
        "Add Hue lights",
        smart_home_room_is_paired(SmartHomeRoomSourceHue) ? NULL : "Pair a bridge first",
        SCENE_ROOM_DEVICES_ADD_HUE,
        scene_room_devices_item_callback);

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
