#include "scene_room_view.h"

#include <wifi/wifi_util.h>

// Room devices: one row for each symbol of the room screen, set to some
// devices or left unset (an unset symbol is not on the screen). Every change
// is saved at once; the room screen reads the file when it starts.

#define SCENE_ROOM_INDEX_START_OVER (1000U)
#define SCENE_ROOM_INDEX_FRONT_OFF  (1001U)
#define SCENE_ROOM_INDEX_WEB        (1002U)
#define SCENE_ROOM_TEXT_SIZE        (72)
#define SCENE_ROOM_IP_SIZE          (16)

typedef enum {
    SceneRoomEventClicked = AppEventSceneEventsStart,
    SceneRoomEventConfirmShown,
} SceneRoomEvent;

typedef struct {
    SceneRoomView view;
    _Atomic uint32_t clicked;
    bool is_broken; /**< Symbols: room.json cannot be read. */
    uint32_t device; /**< Remove: the device, as the devices menu numbers it. */
    FuriTimer* timer; /**< Remove: how long the confirmation shows. */
    bool is_confirming; /**< Remove: the confirmation is shown. */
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

// Where the web editor is: "http://192.168.1.20/room/", or why it cannot be
// reached.
static void scene_room_web_address(SmartHomeSettings* app, char* out, size_t size) {
    WifiInfo info;
    if((wifi_get_info(app->wifi, &info) != WifiStatusOk) || (info.state != WifiStateConnected) ||
       (info.ip_config.type != WifiIpTypeV4)) {
        snprintf(out, size, "Connect to Wi-Fi first");
        return;
    }
    char ip[SCENE_ROOM_IP_SIZE];
    wifi_format_ipv4(&info.ip_config.ip4.address, ip, sizeof(ip));
    snprintf(out, size, "http://%s/room/", ip);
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
    // Shown even when room.json is broken: the web page can replace it.
    // No detail on the right: the row scrolls to show all of the address.
    char address[SCENE_ROOM_TEXT_SIZE / 2];
    scene_room_web_address(app, address, sizeof(address));
    snprintf(text, sizeof(text), "Edit in a browser: %s", address);
    scene_room_view_add(
        app, &scene->view, text, NULL, SCENE_ROOM_INDEX_WEB, scene_room_list_item_callback);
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

// Devices of one symbol: the ones it has, each checked, then rows to add more.
// Selecting a device offers to remove it. A shade takes Lutron shades; a light
// takes Lutron and Hue lights.

#define SCENE_ROOM_DEVICES_ADD_LUTRON (1000U)
#define SCENE_ROOM_DEVICES_ADD_HUE    (1001U)
#define SCENE_ROOM_DEVICES_HUE_BASE   (100U)
#define SCENE_ROOM_DEVICE_TEXT_SIZE   (96)

static void scene_room_devices_item_callback(uint32_t index, void* context) {
    scene_room_click(context, SceneIdRoomDevices, index);
}

static bool scene_room_device_is_valid(const RoomTarget* target, uint32_t device) {
    return (device < target->zone_count) ||
           ((device >= SCENE_ROOM_DEVICES_HUE_BASE) &&
            (device - SCENE_ROOM_DEVICES_HUE_BASE < target->hue_count));
}

// "Sheers", or what it is when it has no name.
static void
    scene_room_device_name(char* out, size_t size, const RoomTarget* target, uint32_t device) {
    if(device < target->zone_count) {
        if(target->zone_names[device][0] != '\0') {
            strlcpy(out, target->zone_names[device], size);
        } else {
            snprintf(out, size, "Lutron zone %lu", target->zones[device]);
        }
    } else {
        const char* name = target->hue_names[device - SCENE_ROOM_DEVICES_HUE_BASE];
        strlcpy(out, (name[0] != '\0') ? name : "Hue light", size);
    }
}

// "Sheers · Main Suite › Bedroom · Lutron": enough to tell which device it is.
static void
    scene_room_device_text(char* out, size_t size, const RoomTarget* target, uint32_t device) {
    const bool is_lutron = (device < target->zone_count);
    const char* place = is_lutron ? target->zone_places[device] :
                                    target->hue_places[device - SCENE_ROOM_DEVICES_HUE_BASE];
    char name[ROOM_CONFIG_NAME_SIZE + 16];
    scene_room_device_name(name, sizeof(name), target, device);

    strlcpy(out, name, size);
    if(place[0] != '\0') {
        strlcat(out, " · ", size);
        strlcat(out, place, size);
    }
    strlcat(out, is_lutron ? " · Lutron" : " · Hue", size);
}

static void scene_room_devices_add_device(
    SmartHomeSettings* app,
    SmartHomeSceneRoom* scene,
    const RoomTarget* target,
    uint32_t device) {
    char text[SCENE_ROOM_DEVICE_TEXT_SIZE];
    char row[SCENE_ROOM_DEVICE_TEXT_SIZE + 8];
    scene_room_device_text(text, sizeof(text), target, device);
    snprintf(row, sizeof(row), SCENE_ROOM_CHECK " %s", text);
    // No detail on the right: the row scrolls to show all of it.
    scene_room_view_add(app, &scene->view, row, NULL, device, scene_room_devices_item_callback);
}

static void scene_room_devices_fill(SmartHomeSettings* app, SmartHomeSceneRoom* scene) {
    const RoomTarget* target = scene_room_target(app);
    const bool is_shade = smart_home_room_is_shade_target(app->room);
    const uint32_t selected = scene_room_view_get_selected(&scene->view);

    scene_room_view_begin_menu(app, &scene->view);
    for(size_t i = 0; i < target->zone_count; ++i) {
        scene_room_devices_add_device(app, scene, target, i);
    }
    for(size_t i = 0; i < target->hue_count; ++i) {
        scene_room_devices_add_device(app, scene, target, SCENE_ROOM_DEVICES_HUE_BASE + i);
    }

    scene_room_view_add(
        app,
        &scene->view,
        is_shade ? SCENE_ROOM_PLUS " Add a Lutron shade" : SCENE_ROOM_PLUS " Add a Lutron light",
        smart_home_room_is_paired(SmartHomeRoomSourceLutron) ? NULL : "Pair a processor first",
        SCENE_ROOM_DEVICES_ADD_LUTRON,
        scene_room_devices_item_callback);
    if(!is_shade) {
        scene_room_view_add(
            app,
            &scene->view,
            SCENE_ROOM_PLUS " Add a Hue light",
            smart_home_room_is_paired(SmartHomeRoomSourceHue) ? NULL : "Pair a bridge first",
            SCENE_ROOM_DEVICES_ADD_HUE,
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
        } else if(scene_room_device_is_valid(target, clicked)) {
            scene_room_data(app, SceneIdRoomRemove)->device = clicked;
            with_gui(app->gui, { nav_bar_push_location(app->back_nav_bar, "DEVICE"); });
            scene_manager_next_scene(app->scene_manager, SceneIdRoomRemove);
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

// One device of the symbol: remove it, then say so for a moment.

#define SCENE_ROOM_REMOVE_INDEX_CONFIRM (0U)
#define SCENE_ROOM_REMOVE_INDEX_DEVICE  (1U)
#define SCENE_ROOM_CONFIRM_MS           (1200U)

static void scene_room_remove_item_callback(uint32_t index, void* context) {
    scene_room_click(context, SceneIdRoomRemove, index);
}

static void scene_room_remove_timer_callback(void* context) {
    smart_home_settings_send_custom_event(context, SceneRoomEventConfirmShown);
}

static void scene_room_remove_fill(SmartHomeSettings* app, SmartHomeSceneRoom* scene) {
    const RoomTarget* target = scene_room_target(app);
    char confirm[SCENE_ROOM_TEXT_SIZE];
    char name[ROOM_CONFIG_NAME_SIZE + 16];
    char text[SCENE_ROOM_DEVICE_TEXT_SIZE];

    snprintf(confirm, sizeof(confirm), "Remove from %s", room_config_get_icon_label(target->icon));
    scene_room_device_name(name, sizeof(name), target, scene->device);
    scene_room_device_text(text, sizeof(text), target, scene->device);

    scene_room_view_begin_menu(app, &scene->view);
    scene_room_view_add(
        app,
        &scene->view,
        confirm,
        name,
        SCENE_ROOM_REMOVE_INDEX_CONFIRM,
        scene_room_remove_item_callback);
    // Which device this is, in full; selecting it does nothing.
    scene_room_view_add(
        app,
        &scene->view,
        text,
        NULL,
        SCENE_ROOM_REMOVE_INDEX_DEVICE,
        scene_room_remove_item_callback);
    scene_room_view_end_menu(app, &scene->view, SCENE_ROOM_REMOVE_INDEX_CONFIRM);
}

static void scene_room_remove_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoom* scene = scene_room_data(app, SceneIdRoomRemove);
    memset(&scene->view, 0, sizeof(scene->view));
    scene->is_confirming = false;
    scene->timer = furi_timer_alloc(scene_room_remove_timer_callback, FuriTimerTypeOnce, app);
    scene_room_remove_fill(app, scene);
}

static void scene_room_remove_on_exit(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoom* scene = scene_room_data(app, SceneIdRoomRemove);
    furi_timer_stop(scene->timer);
    furi_timer_free(scene->timer);
    scene->timer = NULL;
    scene_room_view_clear(app, &scene->view);
}

static void scene_room_remove_confirm(SmartHomeSettings* app, SmartHomeSceneRoom* scene) {
    RoomTarget* target = scene_room_target(app);
    const uint32_t device = scene->device;
    char text[SCENE_ROOM_TEXT_SIZE];
    bool is_removed = false;

    if(device < target->zone_count) {
        is_removed = room_config_remove_zone(target, target->zones[device]);
    } else if(scene_room_device_is_valid(target, device)) {
        char id[ROOM_CONFIG_HUE_ID_SIZE];
        strlcpy(id, target->hue[device - SCENE_ROOM_DEVICES_HUE_BASE], sizeof(id));
        is_removed = room_config_remove_hue(target, id);
    }

    if(is_removed && smart_home_room_save_config(app->room)) {
        snprintf(text, sizeof(text), "Removed from %s", room_config_get_icon_label(target->icon));
        scene_room_view_show_status(app, &scene->view, SceneRoomStatusDone, "Removed", text, NULL);
    } else {
        scene_room_view_show_status(
            app, &scene->view, SceneRoomStatusError, "Not saved", "Saving room.json failed", NULL);
    }
    scene->is_confirming = true;
    furi_timer_start(scene->timer, furi_ms_to_ticks(SCENE_ROOM_CONFIRM_MS));
}

static bool scene_room_remove_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneRoom* scene = scene_room_data(app, SceneIdRoomRemove);
    bool consumed = false;

    if(event->type == SceneManagerEventTypeCustom) {
        consumed = true;
        if(event->event == SceneRoomEventConfirmShown) {
            // Back to the symbol's devices, which no longer list it.
            scene->is_confirming = false;
            scene_room_pop_location(app);
            scene_manager_previous_scene(app->scene_manager);
        } else if(
            (event->event == SceneRoomEventClicked) && !scene->is_confirming &&
            (scene->clicked == SCENE_ROOM_REMOVE_INDEX_CONFIRM)) {
            scene_room_remove_confirm(app, scene);
        }
    } else if(event->type == SceneManagerEventTypeBack) {
        furi_timer_stop(scene->timer);
        scene_room_pop_location(app);
    }

    return consumed;
}

const Scene smart_home_scene_room_remove = {
    .enter_callback = scene_room_remove_on_enter,
    .exit_callback = scene_room_remove_on_exit,
    .event_callback = scene_room_remove_on_event,
    .data_size = sizeof(SmartHomeSceneRoom),
};
