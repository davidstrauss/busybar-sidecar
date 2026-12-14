#include "../smart_home_settings_i.h"

#include <gui/modules/submenu.h>

// Menu of one kind of network device: find one, or forget the stored one.

typedef enum {
    SceneLanIndexFind,
    SceneLanIndexForget,
} SceneLanIndex;

typedef enum {
    SceneLanEventFind = AppEventSceneEventsStart,
    SceneLanEventForget,
} SceneLanEvent;

typedef struct {
    Submenu* submenus[GuiDisplayIdMax];
} SmartHomeSceneLan;

static void smart_home_scene_lan_item_callback(uint32_t index, void* context) {
    SmartHomeSettings* app = context;
    smart_home_settings_send_custom_event(
        app, (index == SceneLanIndexFind) ? SceneLanEventFind : SceneLanEventForget);
}

static void smart_home_scene_lan_fill(SmartHomeSettings* app, SmartHomeSceneLan* scene) {
    const SmartHomeLanKindInfo* info =
        smart_home_lan_get_kind_info(smart_home_lan_get_kind(app->lan));

    FuriString* host = furi_string_alloc();
    const bool is_stored = smart_home_lan_get_stored(app->lan, host);
    FuriString* forget_text = furi_string_alloc_printf("Forget %s", info->device_text);

    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            // The front display has room for one line: sub-labels go on the back only.
            const bool add_callback = display == GuiDisplayIdBack;
            submenu_reset(scene->submenus[display]);

            submenu_add_item(
                scene->submenus[display],
                info->find_text,
                (is_stored || !add_callback) ? NULL : "None set up yet",
                SceneLanIndexFind,
                add_callback ? smart_home_scene_lan_item_callback : NULL,
                app);

            if(is_stored) {
                submenu_add_item(
                    scene->submenus[display],
                    furi_string_get_cstr(forget_text),
                    add_callback ? furi_string_get_cstr(host) : NULL,
                    SceneLanIndexForget,
                    add_callback ? smart_home_scene_lan_item_callback : NULL,
                    app);
            }

            submenu_set_selected_item_index(scene->submenus[display], SceneLanIndexFind);
        }
    });

    furi_string_free(forget_text);
    furi_string_free(host);
}

static void smart_home_scene_lan_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLan* scene = scene_manager_get_scene_data(app->scene_manager, SceneIdLan);

    with_gui(app->gui, {
        scene->submenus[GuiDisplayIdFront] = submenu_alloc(app->front_scene_window);
        scene->submenus[GuiDisplayIdBack] = submenu_alloc(app->back_scene_window);
        widget_set_scrollbar_enabled(submenu_get_base(scene->submenus[GuiDisplayIdBack]), true);
    });

    smart_home_scene_lan_fill(app, scene);
}

static void smart_home_scene_lan_on_exit(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLan* scene = scene_manager_get_scene_data(app->scene_manager, SceneIdLan);

    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            submenu_free(scene->submenus[display]);
        }
    });
}

static bool smart_home_scene_lan_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLan* scene = scene_manager_get_scene_data(app->scene_manager, SceneIdLan);
    bool consumed = false;

    if(event->type == SceneManagerEventTypeCustom) {
        if(event->event == SceneLanEventFind) {
            if(smart_home_settings_check_wifi_connectivity(app)) {
                scene_manager_next_scene(app->scene_manager, SceneIdLanScan);
            }
            consumed = true;
        } else if(event->event == SceneLanEventForget) {
            if(!smart_home_lan_forget(app->lan)) {
                FURI_LOG_W("SmartHomeLan", "Forgetting failed");
            }
            smart_home_scene_lan_fill(app, scene);
            consumed = true;
        }
    } else if(event->type == SceneManagerEventTypeBack) {
        with_gui(app->gui, { nav_bar_pop_location(app->back_nav_bar); });
    }

    return consumed;
}

const Scene smart_home_scene_lan = {
    .enter_callback = smart_home_scene_lan_on_enter,
    .exit_callback = smart_home_scene_lan_on_exit,
    .event_callback = smart_home_scene_lan_on_event,
    .data_size = sizeof(SmartHomeSceneLan),
};
