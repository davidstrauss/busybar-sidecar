#include "room_draw.h"

#include <furi.h>
#include <gui/gui.h>
#include <gui/widget_i.h>
#include <gui/modules/label.h>
#include <font_registry/fonts.h>
#include <time/time.h>
#include <light_sensor/light_sensor.h>
#include <light_sensor/light_sensor_common.h>

#include <lvgl.h>

#define TAG "Room"

#define ROOM_APP_INPUT_QUEUE_SIZE (16U)
#define ROOM_APP_TICK_MS          (1000U / ROOM_DRAW_FPS)
#define ROOM_APP_ADJUST_IDLE_MS   (5000U)
#define ROOM_APP_KNOB_HOLD_MS     (1500U) // the knob's level wins over reported status
#define ROOM_APP_KNOB_FAST_MS     (120U)
#define ROOM_APP_STEP             (5)
#define ROOM_APP_STEP_FAST        (10)
#define ROOM_APP_LEVEL_MAX        (100)
#define ROOM_APP_TEXT_SIZE        (16)
#define ROOM_APP_KELVIN_STEP      (100)
#define ROOM_APP_KELVIN_STEP_FAST (300)
#define ROOM_APP_KELVIN_MIN       (2200U) // without colour temperatures in room.json
#define ROOM_APP_KELVIN_MAX       (6500U)
#define ROOM_APP_KELVIN_DEFAULT   (2700U)
#define ROOM_APP_HUE_STEP         (10)
#define ROOM_APP_HUE_STEP_FAST    (30)
#define ROOM_APP_DARK_LUX         (3.0f) // a very dim room: the front display goes off soon
#define ROOM_APP_LIGHT_LUX        (6.0f) // and comes back on in this much light
#define ROOM_APP_FRONT_FADE_MS    (3000U) // the front display fades out over this long
#define ROOM_APP_OPACITY_FULL     (255U)

#define ROOM_APP_FRONT_PIXELS (ROOM_DRAW_FRONT_W * ROOM_DRAW_FRONT_H * ROOM_DRAW_FRONT_BPP)
#define ROOM_APP_BACK_PIXELS  (ROOM_DRAW_BACK_W * ROOM_DRAW_BACK_H * ROOM_DRAW_BACK_BPP)

typedef struct {
    Widget* window;
    lv_obj_t* canvas;
    uint8_t* pixels; // shown
    uint8_t* scratch; // next frame, compared with what is shown
    size_t size;
} RoomAppScreen;

typedef struct {
    FuriEventLoop* event_loop;
    FuriMessageQueue* input_queue;
    FuriEventLoopTimer* tick_timer;
    Gui* gui;
    Time* time;
    LightSensor* light_sensor;

    RoomConfig config;
    RoomWorker* worker;
    RoomState state;
    volatile bool is_state_changed;

    size_t selected;
    bool is_color_part; // the colour half of a colour light, not its brightness
    RoomDrawMode mode;
    uint8_t level;
    RoomColor color;
    uint32_t frame;
    uint32_t last_input_tick;
    uint32_t last_knob_tick;
    bool is_dark; // the room is very dim
    bool is_front_off; // until the next input
    bool is_front_fading; // on its way off
    uint32_t front_fade_tick; // when it started fading

    RoomAppScreen front;
    RoomAppScreen back;
    Label* front_clock;
    Label* back_clock;
    Label* back_level;
    Label* back_color;
    char clock_text[ROOM_APP_TEXT_SIZE];
    char level_text[ROOM_APP_TEXT_SIZE];
    char color_text[ROOM_APP_TEXT_SIZE];
} RoomApp;

static uint32_t room_app_ms_since(uint32_t tick) {
    return (furi_get_tick() - tick) * 1000U / furi_kernel_get_tick_frequency();
}

// Worker thread: picked up by the next tick.
static void room_app_worker_callback(void* context) {
    RoomApp* instance = context;
    instance->is_state_changed = true;
}

// GUI thread: hand the event to the app thread.
static bool room_app_input_callback(const InputEvent* event, void* context) {
    RoomApp* instance = context;
    const bool is_ours = (event->type == InputTypeShort) || (event->type == InputTypeRepeat) ||
                         ((event->type == InputTypeLong) && (event->key == InputKeyBack));
    const bool is_key = (event->key == InputKeyUp) || (event->key == InputKeyDown) ||
                        (event->key == InputKeyOk) || (event->key == InputKeyStart) ||
                        (event->key == InputKeyBack);

    if(is_ours && is_key) {
        furi_message_queue_put(instance->input_queue, event, 0);
    }
    return is_key;
}

static bool room_app_signal_callback(uint32_t signal, void* arg, void* context) {
    UNUSED(arg);
    RoomApp* instance = context;

    if(signal == FuriSignalExit) {
        furi_event_loop_stop(instance->event_loop);
        return true;
    }
    return signal == FuriSignalAboutToExit;
}

// Colour

static uint32_t room_app_kelvin_min(const RoomApp* instance) {
    const RoomConfig* config = &instance->config;
    return (config->kelvin_count > 0) ? config->kelvins[0] : ROOM_APP_KELVIN_MIN;
}

static uint32_t room_app_kelvin_max(const RoomApp* instance) {
    const RoomConfig* config = &instance->config;
    return (config->kelvin_count > 1) ? config->kelvins[config->kelvin_count - 1] :
                                        ROOM_APP_KELVIN_MAX;
}

static bool room_app_has_color(const RoomApp* instance, size_t index) {
    const RoomTargetState* target = &instance->state.targets[index];
    return target->is_known && room_draw_target_has_color(target);
}

// The colour a target shows, as the knob starts from it.
static RoomColor room_app_target_color(const RoomApp* instance, size_t index) {
    const RoomTargetState* target = &instance->state.targets[index];
    const bool is_hue = (target->is_hue && target->has_hue) || !target->has_kelvin;
    const uint32_t kelvin = (target->kelvin != 0) ? target->kelvin : ROOM_APP_KELVIN_DEFAULT;
    return (RoomColor){
        .is_hue = is_hue,
        .kelvin =
            (uint16_t)CLAMP(kelvin, room_app_kelvin_max(instance), room_app_kelvin_min(instance)),
        .hue = target->hue,
    };
}

// Whites run warm to cool, then the spectrum red through violet, then back to
// the warmest white; turning the other way goes back. A light that takes only
// one kind stays on it.
static void room_app_step_color(RoomApp* instance, int direction, bool is_fast) {
    const RoomTargetState* target = &instance->state.targets[instance->selected];
    RoomColor* color = &instance->color;
    const int low = (int)room_app_kelvin_min(instance);
    const int high = (int)room_app_kelvin_max(instance);

    if(!color->is_hue) {
        const int step = is_fast ? ROOM_APP_KELVIN_STEP_FAST : ROOM_APP_KELVIN_STEP;
        const int kelvin = (int)color->kelvin + direction * step;
        if((kelvin > high) && target->has_hue) {
            *color = (RoomColor){.is_hue = true, .kelvin = (uint16_t)high, .hue = 0};
        } else if((kelvin < low) && target->has_hue) {
            *color = (RoomColor){
                .is_hue = true,
                .kelvin = (uint16_t)low,
                .hue = (uint16_t)(ROOM_HUE_COUNT - ROOM_APP_HUE_STEP),
            };
        } else {
            color->kelvin = (uint16_t)CLAMP(kelvin, high, low);
        }
    } else {
        const int step = is_fast ? ROOM_APP_HUE_STEP_FAST : ROOM_APP_HUE_STEP;
        const int hue = (int)color->hue + direction * step;
        if((hue >= (int)ROOM_HUE_COUNT) && target->has_kelvin) {
            *color = (RoomColor){.is_hue = false, .kelvin = (uint16_t)low, .hue = color->hue};
        } else if((hue < 0) && target->has_kelvin) {
            *color = (RoomColor){.is_hue = false, .kelvin = (uint16_t)high, .hue = color->hue};
        } else {
            color->hue = (uint16_t)((hue + (int)ROOM_HUE_COUNT) % (int)ROOM_HUE_COUNT);
        }
    }
}

static const char* room_app_hue_name(uint16_t hue) {
    static const struct {
        uint16_t below;
        const char* name;
    } names[] = {
        {15, "Red"},
        {45, "Orange"},
        {70, "Yellow"},
        {165, "Green"},
        {200, "Cyan"},
        {255, "Blue"},
        {290, "Violet"},
        {340, "Pink"},
        {ROOM_HUE_COUNT, "Red"},
    };
    size_t i = 0;
    while((i < COUNT_OF(names) - 1) && (hue >= names[i].below)) {
        ++i;
    }
    return names[i].name;
}

static void room_app_format_color(const RoomColor* color, char* text, size_t size) {
    if(color->is_hue) {
        strlcpy(text, room_app_hue_name(color->hue), size);
    } else {
        snprintf(text, size, "%uK", color->kelvin);
    }
}

// Drawing

static void room_app_format_clock(RoomApp* instance) {
    TimeSettings settings;
    time_get_settings(instance->time, &settings);
    const LocalTime now = time_get_local_time(instance->time);

    if(settings.time_format == TimeSettingTimeFormat12h) {
        const uint8_t hour = (now.dt.hour % 12U == 0) ? 12U : (now.dt.hour % 12U);
        snprintf(
            instance->clock_text, sizeof(instance->clock_text), "%u:%02u", hour, now.dt.minute);
    } else {
        snprintf(
            instance->clock_text,
            sizeof(instance->clock_text),
            "%02u:%02u",
            now.dt.hour,
            now.dt.minute);
    }
}

static void room_app_present(RoomAppScreen* screen) {
    if(memcmp(screen->scratch, screen->pixels, screen->size) != 0) {
        memcpy(screen->pixels, screen->scratch, screen->size);
        lv_obj_invalidate(screen->canvas);
    }
}

// How bright the front display is drawn: full, fading, or 0 when off.
static uint32_t room_app_front_opacity(RoomApp* instance) {
    if(instance->is_front_off) {
        return 0;
    }
    if(!instance->is_front_fading) {
        return ROOM_APP_OPACITY_FULL;
    }
    const uint32_t elapsed =
        MIN(room_app_ms_since(instance->front_fade_tick), ROOM_APP_FRONT_FADE_MS);
    return ROOM_APP_OPACITY_FULL * (ROOM_APP_FRONT_FADE_MS - elapsed) / ROOM_APP_FRONT_FADE_MS;
}

static void room_app_layout_labels(RoomApp* instance) {
    const bool is_idle = (instance->mode == RoomDrawModeIdle);
    const RoomTargetState* target = &instance->state.targets[instance->selected];
    const bool has_level = !is_idle && target->is_known &&
                           (instance->state.link == RoomLinkOnline);

    const uint32_t opacity = room_app_front_opacity(instance);
    widget_set_visible(label_get_base(instance->front_clock), is_idle && (opacity > 0));
    widget_set_opacity(label_get_base(instance->front_clock), (uint8_t)opacity);
    widget_set_visible(label_get_base(instance->back_level), has_level);
    widget_set_visible(
        label_get_base(instance->back_color),
        has_level && room_draw_target_has_color(target) &&
            (instance->color.is_hue || (target->kelvin != 0) || instance->is_color_part));

    label_set_font(instance->back_clock, is_idle ? FONT_BUSY_REGULAR_14 : FONT_BUSY_REGULAR_9);
    widget_set_align(
        label_get_base(instance->back_clock), is_idle ? AlignCenter : AlignBottomLeft);
}

static void room_app_redraw(RoomApp* instance) {
    const RoomDrawScene scene = {
        .config = &instance->config,
        .state = &instance->state,
        .selected = instance->selected,
        .mode = instance->mode,
        .level = instance->level,
        .is_color_part = instance->is_color_part,
        .color = instance->color,
        .kelvin_min = room_app_kelvin_min(instance),
        .kelvin_max = room_app_kelvin_max(instance),
        .frame = instance->frame,
    };

    const uint32_t opacity = room_app_front_opacity(instance);
    room_draw_front(&scene, instance->front.scratch);
    if(opacity == 0) {
        memset(instance->front.scratch, 0, instance->front.size);
    } else if(opacity < ROOM_APP_OPACITY_FULL) {
        for(size_t i = 0; i < instance->front.size; ++i) {
            instance->front.scratch[i] =
                (uint8_t)((instance->front.scratch[i] * opacity) / ROOM_APP_OPACITY_FULL);
        }
    }
    room_draw_back(&scene, instance->back.scratch);

    char clock_text[ROOM_APP_TEXT_SIZE];
    char level_text[ROOM_APP_TEXT_SIZE];
    char color_text[ROOM_APP_TEXT_SIZE];
    strlcpy(clock_text, instance->clock_text, sizeof(clock_text));
    room_app_format_clock(instance);
    snprintf(level_text, sizeof(level_text), "%u%%", instance->level);
    room_app_format_color(&instance->color, color_text, sizeof(color_text));

    with_gui(instance->gui, {
        room_app_present(&instance->front);
        room_app_present(&instance->back);
        room_app_layout_labels(instance);

        if(strcmp(clock_text, instance->clock_text) != 0) {
            label_set_text(instance->front_clock, instance->clock_text);
            label_set_text(instance->back_clock, instance->clock_text);
        }
        if(strcmp(level_text, instance->level_text) != 0) {
            strlcpy(instance->level_text, level_text, sizeof(instance->level_text));
            label_set_text(instance->back_level, instance->level_text);
        }
        if(strcmp(color_text, instance->color_text) != 0) {
            strlcpy(instance->color_text, color_text, sizeof(instance->color_text));
            label_set_text(instance->back_color, instance->color_text);
        }
    });
}

// Behaviour

// The level the knob starts from: where a shade is going, if it is on its way.
static uint8_t room_app_target_level(RoomApp* instance, size_t index) {
    const RoomTargetState* target = &instance->state.targets[index];
    return target->has_goal ? target->goal_level : target->level;
}

static void room_app_follow_state(RoomApp* instance) {
    const bool is_knob_recent = room_app_ms_since(instance->last_knob_tick) <
                                ROOM_APP_KNOB_HOLD_MS;
    const bool is_held = (instance->mode == RoomDrawModeAdjust) && is_knob_recent;
    if(!is_held || instance->is_color_part) {
        instance->level = room_app_target_level(instance, instance->selected);
    }
    if(!is_held || !instance->is_color_part) {
        instance->color = room_app_target_color(instance, instance->selected);
    }
    if(!room_app_has_color(instance, instance->selected)) {
        instance->is_color_part = false;
    }
}

static void room_app_turn(RoomApp* instance, int direction) {
    if(instance->mode == RoomDrawModeSelect) {
        // One stop per target; a colour light's colour is reached by pressing
        // twice (see room_app_handle_input()).
        const int last = (int)instance->config.target_count - 1;
        instance->selected = (size_t)CLAMP((int)instance->selected + direction, last, 0);
        instance->is_color_part = false;
        instance->level = room_app_target_level(instance, instance->selected);
        instance->color = room_app_target_color(instance, instance->selected);
    } else if(instance->is_color_part) {
        const bool is_fast = room_app_ms_since(instance->last_knob_tick) < ROOM_APP_KNOB_FAST_MS;
        instance->last_knob_tick = furi_get_tick();
        room_app_step_color(instance, direction, is_fast);
        room_worker_set_color(instance->worker, instance->selected, &instance->color);
    } else if(instance->mode == RoomDrawModeAdjust) {
        const bool is_fast = room_app_ms_since(instance->last_knob_tick) < ROOM_APP_KNOB_FAST_MS;
        const int step = is_fast ? ROOM_APP_STEP_FAST : ROOM_APP_STEP;
        // A shade's level is how open it is: clockwise lowers it, closing it.
        const RoomIcon icon = instance->config.targets[instance->selected].icon;
        const bool is_shade = instance->state.targets[instance->selected].is_shade ||
                              (icon == RoomIconShadeLeft) || (icon == RoomIconShadeRight) ||
                              (icon == RoomIconShades);
        const int change = (is_shade ? -direction : direction) * step;
        const int level = CLAMP((int)instance->level + change, ROOM_APP_LEVEL_MAX, 0);

        instance->last_knob_tick = furi_get_tick();
        if(level != instance->level) {
            instance->level = (uint8_t)level;
            room_worker_set_level(instance->worker, instance->selected, instance->level);
        }
    }
}

// Whether the front display should go off: soon in a very dim room, or after a
// while in any light, as set in Settings > Smart home > Room devices.
static bool room_app_is_front_due_off(RoomApp* instance, uint32_t idle_ms) {
    if(instance->config.front_off == RoomFrontOffNever) {
        return false;
    }

    LightSensorState light;
    furi_state_get(light_sensor_get_state(instance->light_sensor), &light);
    if(light.lux.mean < ROOM_APP_DARK_LUX) {
        instance->is_dark = true;
    } else if(light.lux.mean > ROOM_APP_LIGHT_LUX) {
        instance->is_dark = false;
    }

    if(instance->is_dark && (idle_ms > ROOM_CONFIG_FRONT_OFF_DARK_SECONDS * 1000U)) {
        return true;
    }
    return (instance->config.front_off == RoomFrontOffAlways) &&
           (idle_ms > ROOM_CONFIG_FRONT_OFF_SECONDS * 1000U);
}

static void room_app_handle_input(RoomApp* instance, const InputEvent* event) {
    const bool was_idle = (instance->mode == RoomDrawModeIdle);
    instance->last_input_tick = furi_get_tick();
    instance->is_front_off = false;
    instance->is_front_fading = false;

    if((event->type == InputTypeLong) && (event->key == InputKeyBack)) {
        furi_event_loop_stop(instance->event_loop);
    } else if(was_idle) {
        // The touch that wakes the screen does nothing else.
        instance->mode = RoomDrawModeSelect;
        room_app_follow_state(instance);
    } else if(event->key == InputKeyUp) {
        room_app_turn(instance, 1);
    } else if(event->key == InputKeyDown) {
        room_app_turn(instance, -1);
    } else if(event->type != InputTypeShort) {
        // Held buttons repeat only the knob.
    } else if(event->key == InputKeyOk) {
        // Pressed once: set the level. Pressed again on a colour light: set
        // its colour, and again its level, and so on. Back stops setting.
        if(instance->mode != RoomDrawModeAdjust) {
            instance->mode = RoomDrawModeAdjust;
            instance->is_color_part = false;
        } else if(room_app_has_color(instance, instance->selected)) {
            instance->is_color_part = !instance->is_color_part;
        } else {
            instance->mode = RoomDrawModeSelect;
        }
    } else if(event->key == InputKeyStart) {
        room_worker_press(instance->worker, instance->selected);
    } else if(event->key == InputKeyBack) {
        instance->mode = (instance->mode == RoomDrawModeAdjust) ? RoomDrawModeSelect :
                                                                  RoomDrawModeIdle;
    }
    // The colour is set only while adjusting.
    if(instance->mode != RoomDrawModeAdjust) {
        instance->is_color_part = false;
    }
}

static void room_app_input_queue_callback(FuriEventLoopObject* object, void* context) {
    RoomApp* instance = context;
    InputEvent event;

    while(furi_message_queue_get(object, &event, 0) == FuriStatusOk) {
        room_app_handle_input(instance, &event);
    }
    room_app_redraw(instance);
}

static void room_app_tick_callback(void* context) {
    RoomApp* instance = context;
    ++instance->frame;

    if(instance->is_state_changed) {
        instance->is_state_changed = false;
        room_worker_get_state(instance->worker, &instance->state);
    }
    room_app_follow_state(instance);

    const uint32_t idle_ms = room_app_ms_since(instance->last_input_tick);
    if((instance->mode == RoomDrawModeAdjust) && (idle_ms > ROOM_APP_ADJUST_IDLE_MS)) {
        instance->mode = RoomDrawModeSelect;
    }
    if((instance->mode != RoomDrawModeIdle) && (idle_ms > instance->config.idle_seconds * 1000U)) {
        instance->mode = RoomDrawModeIdle;
    }
    if(instance->mode != RoomDrawModeAdjust) {
        instance->is_color_part = false;
    }
    if(!instance->is_front_off && !instance->is_front_fading &&
       room_app_is_front_due_off(instance, idle_ms)) {
        instance->is_front_fading = true;
        instance->front_fade_tick = furi_get_tick();
    }
    if(instance->is_front_fading &&
       (room_app_ms_since(instance->front_fade_tick) >= ROOM_APP_FRONT_FADE_MS)) {
        // Off until the next input, which only wakes the screen.
        instance->is_front_fading = false;
        instance->is_front_off = true;
        instance->mode = RoomDrawModeIdle;
    }

    room_app_redraw(instance);
}

// Setup

static void room_app_screen_alloc(
    RoomAppScreen* screen,
    Widget* root,
    uint32_t width,
    uint32_t height,
    lv_color_format_t format,
    size_t size) {
    screen->size = size;
    screen->pixels = malloc(size);
    screen->scratch = malloc(size);
    memset(screen->pixels, 0, size);

    screen->window = widget_alloc(root);
    widget_set_pos(screen->window, 0, 0);
    widget_set_size(screen->window, (int32_t)width, (int32_t)height);
    widget_set_padding(screen->window, 0, 0, 0, 0);
    widget_set_scrollbar_enabled(screen->window, false);

    screen->canvas = lv_canvas_create(TO_LV_OBJ(screen->window));
    lv_canvas_set_buffer(screen->canvas, screen->pixels, (int32_t)width, (int32_t)height, format);
    lv_obj_set_pos(screen->canvas, 0, 0);
}

static void room_app_screen_free(RoomAppScreen* screen) {
    widget_free(screen->window);
    free(screen->scratch);
    free(screen->pixels);
}

static Label* room_app_label_alloc(Widget* parent, const char* font, Color color, Align align) {
    Label* label = label_alloc(parent);
    label_set_font(label, font);
    label_set_text_color(label, color);
    widget_set_align(label_get_base(label), align);
    label_set_text(label, "");
    return label;
}

static void room_app_gui_alloc(RoomApp* instance) {
    with_gui(instance->gui, {
        GuiLayer* layer = gui_get_layer(instance->gui, GuiLayerIdMain);
        gui_layer_add_input_callback(layer, room_app_input_callback, instance);

        room_app_screen_alloc(
            &instance->front,
            gui_layer_get_root_widget(layer, GuiDisplayIdFront),
            ROOM_DRAW_FRONT_W,
            ROOM_DRAW_FRONT_H,
            LV_COLOR_FORMAT_RGB888,
            ROOM_APP_FRONT_PIXELS);
        room_app_screen_alloc(
            &instance->back,
            gui_layer_get_root_widget(layer, GuiDisplayIdBack),
            ROOM_DRAW_BACK_W,
            ROOM_DRAW_BACK_H,
            LV_COLOR_FORMAT_L8,
            ROOM_APP_BACK_PIXELS);

        // A warm, dim clock for the dark.
        instance->front_clock = room_app_label_alloc(
            instance->front.window,
            FONT_BUSY_BOLD_10,
            (Color)COLOR_MAKE_RGB(150, 96, 44),
            AlignCenter);
        instance->back_clock = room_app_label_alloc(
            instance->back.window,
            FONT_BUSY_REGULAR_9,
            (Color)COLOR_MAKE_RGB(170, 170, 170),
            AlignBottomLeft);
        instance->back_level = room_app_label_alloc(
            instance->back.window,
            FONT_BUSY_BOLD_10,
            (Color)COLOR_MAKE_RGB(255, 255, 255),
            AlignBottomRight);
        // The selected light's colour, between the clock and the level.
        instance->back_color = room_app_label_alloc(
            instance->back.window,
            FONT_BUSY_REGULAR_9,
            (Color)COLOR_MAKE_RGB(170, 170, 170),
            AlignBottomMid);
        widget_set_padding(label_get_base(instance->back_color), 0, 0, 0, 2);
        widget_set_padding(label_get_base(instance->back_clock), 4, 0, 0, 2);
        widget_set_padding(label_get_base(instance->back_level), 0, 4, 0, 2);
    });
}

static void room_app_gui_free(RoomApp* instance) {
    with_gui(instance->gui, {
        GuiLayer* layer = gui_get_layer(instance->gui, GuiLayerIdMain);
        gui_layer_remove_input_callback(layer, room_app_input_callback);

        label_free(instance->front_clock);
        label_free(instance->back_clock);
        label_free(instance->back_level);
        label_free(instance->back_color);
        room_app_screen_free(&instance->front);
        room_app_screen_free(&instance->back);
    });
}

static RoomApp* room_app_alloc(void) {
    RoomApp* instance = malloc(sizeof(RoomApp));
    memset(instance, 0, sizeof(RoomApp));

    FuriString* error = furi_string_alloc();
    bool is_loaded = room_config_load(&instance->config, error);
    if(is_loaded) {
        room_config_arrange(&instance->config);
        if(instance->config.target_count == 0) {
            furi_string_set_str(error, "No room devices are set");
            is_loaded = false;
        }
    }
    if(!is_loaded) {
        FURI_LOG_E(TAG, "Room settings: %s", furi_string_get_cstr(error));
        free(instance);
        instance = NULL;
    }
    furi_string_free(error);

    if(instance != NULL) {
        instance->gui = furi_record_open(RECORD_GUI);
        instance->time = furi_record_open(RECORD_TIME);
        instance->light_sensor = furi_record_open(RECORD_LIGHT_SENSOR);
        instance->event_loop = furi_event_loop_alloc();
        instance->input_queue =
            furi_message_queue_alloc(ROOM_APP_INPUT_QUEUE_SIZE, sizeof(InputEvent));
        instance->last_input_tick = furi_get_tick();
        instance->mode = RoomDrawModeSelect;
        instance->state.link = RoomLinkConnecting;

        furi_event_loop_subscribe_message_queue(
            instance->event_loop,
            instance->input_queue,
            FuriEventLoopEventIn,
            room_app_input_queue_callback,
            instance);
        instance->tick_timer = furi_event_loop_timer_alloc(
            instance->event_loop, room_app_tick_callback, FuriEventLoopTimerTypePeriodic, instance);

        room_app_gui_alloc(instance);
        instance->worker =
            room_worker_alloc(&instance->config, room_app_worker_callback, instance);
        furi_event_loop_timer_start(instance->tick_timer, ROOM_APP_TICK_MS);
    }

    return instance;
}

static void room_app_free(RoomApp* instance) {
    room_worker_free(instance->worker);
    furi_event_loop_timer_stop(instance->tick_timer);
    furi_event_loop_timer_free(instance->tick_timer);
    room_app_gui_free(instance);

    furi_event_loop_unsubscribe(instance->event_loop, instance->input_queue);
    furi_message_queue_free(instance->input_queue);
    furi_event_loop_free(instance->event_loop);

    furi_record_close(RECORD_LIGHT_SENSOR);
    furi_record_close(RECORD_TIME);
    furi_record_close(RECORD_GUI);
    free(instance);
}

int32_t room_app(void* arg) {
    UNUSED(arg);

    RoomApp* instance = room_app_alloc();
    if(instance == NULL) {
        return -1;
    }

    FuriThread* thread = furi_thread_get_current();
    furi_thread_set_signal_callback(thread, room_app_signal_callback, instance);
    room_app_redraw(instance);
    furi_event_loop_run(instance->event_loop);
    furi_thread_set_signal_callback(thread, NULL, NULL);

    room_app_free(instance);
    return 0;
}
