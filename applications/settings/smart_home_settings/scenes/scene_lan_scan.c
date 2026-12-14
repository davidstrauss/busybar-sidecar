#include "../smart_home_settings_i.h"

#include <gui/modules/status_view.h>
#include <gui/modules/submenu.h>

// Searches the network. One device found is paired with at once; several are
// listed, and choosing one pairs with it.

typedef enum {
    SceneLanScanEventChosen = AppEventSceneEventsStart,
} SceneLanScanEvent;

typedef struct {
    StatusView* statuses[GuiDisplayIdMax];
    Submenu* submenus[GuiDisplayIdMax];
    _Atomic uint32_t chosen;
} SmartHomeSceneLanScan;

static Widget* smart_home_scene_lan_scan_window(SmartHomeSettings* app, GuiDisplayId display) {
    return (display == GuiDisplayIdFront) ? app->front_scene_window : app->back_scene_window;
}

static void smart_home_scene_lan_scan_clear(SmartHomeSettings* app, SmartHomeSceneLanScan* scene) {
    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            if(scene->statuses[display] != NULL) {
                status_view_free(scene->statuses[display]);
                scene->statuses[display] = NULL;
            }
            if(scene->submenus[display] != NULL) {
                submenu_free(scene->submenus[display]);
                scene->submenus[display] = NULL;
            }
        }
    });
}

static void smart_home_scene_lan_scan_show_status(
    SmartHomeSettings* app,
    SmartHomeSceneLanScan* scene,
    bool is_busy,
    const char* front_text,
    const char* back_text,
    const char* auxiliary_text) {
    static const char* const busy_icons[GuiDisplayIdMax] = {
        [GuiDisplayIdFront] = SHARED_ANIM_PATH("spinner_front_8x8.anim"),
        [GuiDisplayIdBack] = SHARED_ANIM_PATH("spinner_back_16x16.anim"),
    };
    static const char* const error_icons[GuiDisplayIdMax] = {
        [GuiDisplayIdFront] = SHARED_IMG_PATH("error_front_8x8.image"),
        [GuiDisplayIdBack] = SHARED_IMG_PATH("error_back_11x11.image"),
    };

    smart_home_scene_lan_scan_clear(app, scene);

    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            StatusView* status = status_view_alloc(smart_home_scene_lan_scan_window(app, display));
            status_view_set_icon(
                status, is_busy ? busy_icons[display] : error_icons[display], is_busy);
            status_view_set_primary_text(
                status, (display == GuiDisplayIdFront) ? front_text : back_text);
            scene->statuses[display] = status;
        }
        if(auxiliary_text != NULL) {
            status_view_set_auxiliary_text(scene->statuses[GuiDisplayIdBack], auxiliary_text);
        }
    });
}

static void smart_home_scene_lan_scan_item_callback(uint32_t index, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLanScan* scene =
        scene_manager_get_scene_data(app->scene_manager, SceneIdLanScan);
    scene->chosen = index;
    smart_home_settings_send_custom_event(app, SceneLanScanEventChosen);
}

static void smart_home_scene_lan_scan_show_found(
    SmartHomeSettings* app,
    SmartHomeSceneLanScan* scene,
    const WiimDiscovery* found) {
    smart_home_scene_lan_scan_clear(app, scene);

    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            const bool add_callback = display == GuiDisplayIdBack;
            Submenu* submenu = submenu_alloc(smart_home_scene_lan_scan_window(app, display));
            for(size_t i = 0; i < found->count; ++i) {
                submenu_add_item(
                    submenu,
                    found->players[i].name,
                    add_callback ? found->players[i].host : NULL,
                    i,
                    add_callback ? smart_home_scene_lan_scan_item_callback : NULL,
                    app);
            }
            widget_set_scrollbar_enabled(submenu_get_base(submenu), add_callback);
            scene->submenus[display] = submenu;
        }
    });
}

static void smart_home_scene_lan_scan_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLanScan* scene =
        scene_manager_get_scene_data(app->scene_manager, SceneIdLanScan);
    memset(scene, 0, sizeof(*scene));

    const SmartHomeLanKindInfo* info =
        smart_home_lan_get_kind_info(smart_home_lan_get_kind(app->lan));
    FuriString* text = furi_string_alloc_printf("Looking for a %s", info->device_text);

    smart_home_scene_lan_scan_show_status(
        app, scene, true, "Searching", furi_string_get_cstr(text), "On this Wi-Fi network");
    furi_string_free(text);

    smart_home_lan_start(app->lan, SmartHomeLanJobScan);
}

static void smart_home_scene_lan_scan_on_exit(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLanScan* scene =
        scene_manager_get_scene_data(app->scene_manager, SceneIdLanScan);

    smart_home_lan_cancel(app->lan);
    smart_home_scene_lan_scan_clear(app, scene);
}

static void
    smart_home_scene_lan_scan_on_done(SmartHomeSettings* app, SmartHomeSceneLanScan* scene) {
    FuriString* message = furi_string_alloc();
    bool is_ok = false;

    // A cancelled earlier job may still report; only the finished current one counts.
    if(smart_home_lan_get_step(app->lan, message, &is_ok) == SmartHomeLanStepDone) {
        const WiimDiscovery* found = smart_home_lan_get_found(app->lan);
        if(!is_ok) {
            smart_home_scene_lan_scan_show_status(
                app, scene, false, "Failed", furi_string_get_cstr(message), NULL);
        } else if(found->count == 0) {
            const SmartHomeLanKindInfo* info =
                smart_home_lan_get_kind_info(smart_home_lan_get_kind(app->lan));
            furi_string_printf(message, "No %s answered", info->device_text);
            smart_home_scene_lan_scan_show_status(
                app,
                scene,
                false,
                "None found",
                furi_string_get_cstr(message),
                "Is it on the same network?");
        } else if(found->count == 1) {
            smart_home_lan_choose(app->lan, 0);
            scene_manager_next_scene(app->scene_manager, SceneIdLanConnect);
        } else {
            smart_home_scene_lan_scan_show_found(app, scene, found);
        }
    }

    furi_string_free(message);
}

static bool smart_home_scene_lan_scan_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLanScan* scene =
        scene_manager_get_scene_data(app->scene_manager, SceneIdLanScan);
    bool consumed = false;

    if(event->type == SceneManagerEventTypeCustom) {
        if(event->event == AppEventLanDone) {
            smart_home_scene_lan_scan_on_done(app, scene);
            consumed = true;
        } else if(event->event == SceneLanScanEventChosen) {
            smart_home_lan_choose(app->lan, scene->chosen);
            scene_manager_next_scene(app->scene_manager, SceneIdLanConnect);
            consumed = true;
        }
    }

    return consumed;
}

const Scene smart_home_scene_lan_scan = {
    .enter_callback = smart_home_scene_lan_scan_on_enter,
    .exit_callback = smart_home_scene_lan_scan_on_exit,
    .event_callback = smart_home_scene_lan_scan_on_event,
    .data_size = sizeof(SmartHomeSceneLanScan),
};
