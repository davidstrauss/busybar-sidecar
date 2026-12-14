#include "../smart_home_settings_i.h"

#include <gui/modules/status_view.h>

// Pairs with the chosen device, asking for its button when it needs that.

typedef struct {
    StatusView* statuses[GuiDisplayIdMax];
    SmartHomeLanStep shown_step;
} SmartHomeSceneLanConnect;

static void smart_home_scene_lan_connect_show(
    SmartHomeSettings* app,
    SmartHomeSceneLanConnect* scene,
    bool is_initial) {
    static const char* const busy_icons[GuiDisplayIdMax] = {
        [GuiDisplayIdFront] = SHARED_ANIM_PATH("spinner_front_8x8.anim"),
        [GuiDisplayIdBack] = SHARED_ANIM_PATH("spinner_back_16x16.anim"),
    };
    static const char* const ok_icons[GuiDisplayIdMax] = {
        [GuiDisplayIdFront] = SHARED_IMG_PATH("checkmark_front_8x8.image"),
        [GuiDisplayIdBack] = SHARED_IMG_PATH("checkmark_back_11x11.image"),
    };
    static const char* const error_icons[GuiDisplayIdMax] = {
        [GuiDisplayIdFront] = SHARED_IMG_PATH("error_front_8x8.image"),
        [GuiDisplayIdBack] = SHARED_IMG_PATH("error_back_11x11.image"),
    };

    const SmartHomeLanKindInfo* info =
        smart_home_lan_get_kind_info(smart_home_lan_get_kind(app->lan));
    const char* name = smart_home_lan_get_chosen_name(app->lan);

    FuriString* message = furi_string_alloc();
    FuriString* back_text = furi_string_alloc();
    bool is_ok = false;
    const SmartHomeLanStep step = is_initial ? SmartHomeLanStepWorking :
                                               smart_home_lan_get_step(app->lan, message, &is_ok);

    // Pairing starts as soon as the device is found: say it was found.
    const char* front_text = "Found it";
    const char* const* icons = busy_icons;
    const char* auxiliary_text = furi_string_empty(message) ? "Starting to pair" :
                                                              furi_string_get_cstr(message);
    furi_string_printf(back_text, "Found %s", name);

    if(step == SmartHomeLanStepSlow) {
        front_text = "Preparing";
        furi_string_set_str(back_text, "Preparing to pair");
        auxiliary_text = "Takes up to a minute or two";
    } else if(step == SmartHomeLanStepPressButton) {
        front_text = "Press button";
        furi_string_set_str(back_text, info->button_text ? info->button_text : name);
        auxiliary_text = info->button_time_text ? info->button_time_text : "";
    } else if(step == SmartHomeLanStepDone) {
        if(is_ok) {
            front_text = "Paired";
            icons = ok_icons;
            furi_string_printf(back_text, "Paired with %s", name);
            auxiliary_text = "";
        } else {
            front_text = "Failed";
            icons = error_icons;
            furi_string_set_str(back_text, "Pairing failed");
        }
    }

    const bool is_icon_changed = is_initial || (step != scene->shown_step);
    scene->shown_step = step;

    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            StatusView* status = scene->statuses[display];
            if(is_icon_changed) {
                status_view_set_icon(status, icons[display], icons == busy_icons);
            }
            status_view_set_primary_text(
                status,
                (display == GuiDisplayIdFront) ? front_text : furi_string_get_cstr(back_text));
        }
        status_view_set_auxiliary_text(scene->statuses[GuiDisplayIdBack], auxiliary_text);
    });

    furi_string_free(back_text);
    furi_string_free(message);
}

static void smart_home_scene_lan_connect_on_enter(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLanConnect* scene =
        scene_manager_get_scene_data(app->scene_manager, SceneIdLanConnect);

    with_gui(app->gui, {
        scene->statuses[GuiDisplayIdFront] = status_view_alloc(app->front_scene_window);
        scene->statuses[GuiDisplayIdBack] = status_view_alloc(app->back_scene_window);
    });

    smart_home_scene_lan_connect_show(app, scene, true);
    smart_home_lan_start(app->lan, SmartHomeLanJobConnect);
}

static void smart_home_scene_lan_connect_on_exit(void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLanConnect* scene =
        scene_manager_get_scene_data(app->scene_manager, SceneIdLanConnect);

    smart_home_lan_cancel(app->lan);

    with_gui(app->gui, {
        for(GuiDisplayId display = 0; display < GuiDisplayIdMax; display++) {
            status_view_free(scene->statuses[display]);
        }
    });
}

static bool smart_home_scene_lan_connect_on_event(const SceneManagerEvent* event, void* context) {
    SmartHomeSettings* app = context;
    SmartHomeSceneLanConnect* scene =
        scene_manager_get_scene_data(app->scene_manager, SceneIdLanConnect);
    bool consumed = false;

    if(event->type == SceneManagerEventTypeCustom) {
        if((event->event == AppEventLanProgress) || (event->event == AppEventLanDone)) {
            smart_home_scene_lan_connect_show(app, scene, false);
            consumed = true;
        }
    } else if(event->type == SceneManagerEventTypeBack) {
        // Back to the device menu, which shows the stored device; not to a new search.
        scene_manager_search_and_switch_to_previous_scene(app->scene_manager, SceneIdLan);
        consumed = true;
    }

    return consumed;
}

const Scene smart_home_scene_lan_connect = {
    .enter_callback = smart_home_scene_lan_connect_on_enter,
    .exit_callback = smart_home_scene_lan_connect_on_exit,
    .event_callback = smart_home_scene_lan_connect_on_event,
    .data_size = sizeof(SmartHomeSceneLanConnect),
};
