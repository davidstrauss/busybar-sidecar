#include "../system_settings.h"
#include <settings_helpers/gui_params.h>

#include <gui/modules/smenu.h>
#include <gui/modules/smenu_item_editable.h>

typedef enum {
    SceneEventLimitChanged = AppEventSceneEventsStart,
    SceneEventFullOnceChanged,
} SceneEvent;

typedef struct {
    SMenuItemEditable* limit;
    SMenuItemEditable* full_once;
} ChargingMenuItems;

typedef struct {
    SMenu* front;
    SMenu* back;
    ChargingMenuItems front_items;
    ChargingMenuItems back_items;

    int32_t limit_percent;
    bool is_full_once;
} SystemSettingsSceneChargingMenu;

static void system_settings_scene_charging_menu_limit_callback(SMenuItem* item) {
    furi_assert(item);

    SystemSettings* instance = widget_get_context((Widget*)item);
    SystemSettingsSceneChargingMenu* data =
        scene_manager_get_scene_data(instance->scene_manager, SceneIdChargingMenu);

    data->limit_percent = smenu_item_editable_get_value((SMenuItemEditable*)item);
    system_settings_send_custom_event(instance, SceneEventLimitChanged);
}

static void system_settings_scene_charging_menu_full_once_callback(SMenuItem* item) {
    furi_assert(item);

    SystemSettings* instance = widget_get_context((Widget*)item);
    SystemSettingsSceneChargingMenu* data =
        scene_manager_get_scene_data(instance->scene_manager, SceneIdChargingMenu);

    data->is_full_once = smenu_item_editable_get_value((SMenuItemEditable*)item);
    system_settings_send_custom_event(instance, SceneEventFullOnceChanged);
}

static void system_settings_scene_charging_menu_populate_smenu(
    SystemSettings* instance,
    const SystemSettingsSceneChargingMenu* data,
    SMenu* menu,
    ChargingMenuItems* items,
    bool install_handlers) {
    items->limit = smenu_item_editable_spinbox_alloc(
        (Widget*)menu,
        "%",
        POWER_CHARGE_LIMIT_MIN,
        POWER_CHARGE_LIMIT_MAX,
        POWER_CHARGE_LIMIT_STEP);
    smenu_item_editable_set_primary_text(items->limit, "Charge limit");
    smenu_item_editable_set_value(items->limit, data->limit_percent);

    items->full_once = smenu_item_editable_switch_alloc((Widget*)menu);
    smenu_item_editable_set_primary_text(items->full_once, "Charge to 100% once");
    smenu_item_editable_set_value(items->full_once, data->is_full_once);

    if(install_handlers) {
        smenu_item_set_callback(
            (SMenuItem*)items->limit, system_settings_scene_charging_menu_limit_callback);
        widget_set_context((Widget*)items->limit, instance);
        smenu_item_set_callback(
            (SMenuItem*)items->full_once, system_settings_scene_charging_menu_full_once_callback);
        widget_set_context((Widget*)items->full_once, instance);
    }
}

static void system_settings_scene_charging_menu_load(
    SystemSettings* instance,
    SystemSettingsSceneChargingMenu* data) {
    PowerChargeSettings settings;
    power_get_charge_settings(instance->power, &settings);
    data->limit_percent = settings.limit_percent;
    data->is_full_once = settings.is_full_once;
}

static void system_settings_scene_charging_menu_show(
    const SystemSettingsSceneChargingMenu* data,
    const ChargingMenuItems* items) {
    smenu_item_editable_set_value(items->limit, data->limit_percent);
    smenu_item_editable_set_value(items->full_once, data->is_full_once);
}

static void system_settings_scene_charging_menu_on_enter(void* context) {
    furi_assert(context);

    SystemSettings* instance = context;
    SystemSettingsSceneChargingMenu* data =
        scene_manager_get_scene_data(instance->scene_manager, SceneIdChargingMenu);

    system_settings_scene_charging_menu_load(instance, data);

    with_gui(instance->gui, {
        data->front = smenu_alloc(instance->front_scene_window, true);
        system_settings_scene_charging_menu_populate_smenu(
            instance, data, data->front, &data->front_items, true);

        data->back = smenu_alloc(instance->back_scene_window, false);
        system_settings_scene_charging_menu_populate_smenu(
            instance, data, data->back, &data->back_items, false);

        widget_set_scrollbar_enabled(smenu_get_base(data->front), true);
        widget_set_scrollbar_enabled(smenu_get_base(data->back), true);
    });
}

static void system_settings_scene_charging_menu_on_exit(void* context) {
    furi_assert(context);

    SystemSettings* instance = context;
    SystemSettingsSceneChargingMenu* data =
        scene_manager_get_scene_data(instance->scene_manager, SceneIdChargingMenu);

    with_gui(instance->gui, {
        smenu_free(data->front);
        smenu_free(data->back);
    });
}

static void system_settings_scene_charging_menu_refresh(
    SystemSettings* instance,
    SystemSettingsSceneChargingMenu* data) {
    system_settings_scene_charging_menu_load(instance, data);

    with_gui(instance->gui, {
        system_settings_scene_charging_menu_show(data, &data->front_items);
        system_settings_scene_charging_menu_show(data, &data->back_items);
    });
}

static bool
    system_settings_scene_charging_menu_on_event(const SceneManagerEvent* event, void* context) {
    furi_assert(context);

    SystemSettings* instance = context;
    SystemSettingsSceneChargingMenu* data =
        scene_manager_get_scene_data(instance->scene_manager, SceneIdChargingMenu);

    bool consumed = false;
    if(event->type == SceneManagerEventTypeCustom) {
        if(event->event == SceneEventLimitChanged) {
            power_set_charge_limit(instance->power, data->limit_percent);
            consumed = true;
        } else if(event->event == SceneEventFullOnceChanged) {
            power_set_charge_full_once(instance->power, data->is_full_once);
            consumed = true;
        }

        if(consumed) {
            // The service may refuse or cancel the override, so show what it actually holds
            system_settings_scene_charging_menu_refresh(instance, data);
        }
    } else if(event->type == SceneManagerEventTypeBack) {
        system_settings_pop_location(instance);
        consumed = scene_manager_previous_scene(instance->scene_manager);
    }

    return consumed;
}

const Scene system_settings_scene_charging_menu = {
    .enter_callback = system_settings_scene_charging_menu_on_enter,
    .exit_callback = system_settings_scene_charging_menu_on_exit,
    .event_callback = system_settings_scene_charging_menu_on_event,
    .data_size = sizeof(SystemSettingsSceneChargingMenu),
};
